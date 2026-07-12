cmake_minimum_required(VERSION 3.28)
project(onyx LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Toolchain floor (std::expected, std::chrono::year_month_day):
# macOS = AppleClang 16+ (Xcode 16); Linux = GCC 13+ (libstdc++ 13+) or Clang 17+.
# Sanitizers: the asan/ubsan presets are separate configs because Xcode clang
# rejects the combined flags; Linux toolchains may combine them in one config.
if((CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
   OR (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 17)
   OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
)
  message(
    FATAL_ERROR
      "Onyx requires C++23 (std::expected, std::chrono::year_month_day): "
      "AppleClang 16+ (Xcode 16), Clang 17+, or GCC 13+. Found "
      "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}."
  )
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

# Homebrew-specific hints below are gated on brew's presence so that configure
# on Linux (or any brew-less host) skips them and falls through to the
# standard search paths / FetchContent fallbacks.
find_program(HOMEBREW_EXECUTABLE brew)

include(FetchContent)
include(OnyxProto)

# --- System dependencies (find_package, source fallback) ------------------
# macOS ships its own sqlite3.h without sqlite3_load_extension() declared;
# prefer the brew keg (headers/lib built with extension loading enabled).
if(HOMEBREW_EXECUTABLE)
  execute_process(
    COMMAND "${HOMEBREW_EXECUTABLE}" --prefix sqlite
    OUTPUT_VARIABLE BREW_SQLITE_PREFIX
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
  )
  if(BREW_SQLITE_PREFIX)
    list(PREPEND CMAKE_PREFIX_PATH "${BREW_SQLITE_PREFIX}")
  endif()
endif()

find_package(SQLite3 REQUIRED)

find_package(TaLib QUIET)
if(NOT TaLib_FOUND)
  message(STATUS "ta-lib not found on the system - building v0.6.4 from source")
  set(BUILD_DEV_TOOLS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    talib
    GIT_REPOSITORY https://github.com/TA-Lib/ta-lib.git
    GIT_TAG v0.6.4
  )
  FetchContent_MakeAvailable(talib)
  add_library(TaLib::TaLib ALIAS ta-lib-static)
endif()

# gRPC + protobuf must come from the same provider: generated code from one
# protoc release does not compile against another release's libprotobuf. When
# the brew gRPC package is absent, both are built from gRPC's source tree
# (module providers) and codegen below must use the in-build protoc /
# grpc_cpp_plugin - never a system protoc that happens to be on PATH.
find_package(gRPC CONFIG QUIET)
if(gRPC_FOUND)
  find_package(Protobuf CONFIG REQUIRED)
  set(ONYX_PROTOC_TARGET protobuf::protoc)
  set(ONYX_GRPC_PLUGIN_TARGET gRPC::grpc_cpp_plugin)
  set(ONYX_PROTOBUF_LIB protobuf::libprotobuf)
  set(ONYX_GRPC_LIB gRPC::grpc++)
else()
  message(STATUS "gRPC not found on the system - building v1.74.1 from source (slow)")
  set(gRPC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_CSHARP_EXT OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_CSHARP_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_NODE_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_OBJECTIVE_C_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_PHP_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_PYTHON_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_BUILD_GRPC_RUBY_PLUGIN OFF CACHE BOOL "" FORCE)
  set(gRPC_INSTALL OFF CACHE BOOL "" FORCE)
  set(gRPC_PROTOBUF_PROVIDER module CACHE STRING "" FORCE)
  set(gRPC_ABSL_PROVIDER module CACHE STRING "" FORCE)
  # package, not module: cpr already vendors a 'zlib' target and two same-name
  # targets abort configure; the SDK zlib satisfies gRPC.
  set(gRPC_ZLIB_PROVIDER package CACHE STRING "" FORCE)
  set(ABSL_PROPAGATE_CXX_STD ON CACHE BOOL "" FORCE)
  set(protobuf_INSTALL OFF CACHE BOOL "" FORCE)
  set(protobuf_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    grpc
    GIT_REPOSITORY https://github.com/grpc/grpc.git
    GIT_TAG v1.74.1
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(grpc)
  set(ONYX_PROTOC_TARGET protoc)
  set(ONYX_GRPC_PLUGIN_TARGET grpc_cpp_plugin)
  set(ONYX_PROTOBUF_LIB libprotobuf)
  set(ONYX_GRPC_LIB grpc++)
endif()

# --- Third-party libraries: system packages first, FetchContent fallback --
# Every fallback resolves to the same target name as the system package, so
# consumers below never know which path was taken.
find_package(cpr CONFIG QUIET)
if(NOT cpr_FOUND)
  FetchContent_Declare(
    cpr
    GIT_REPOSITORY https://github.com/libcpr/cpr.git
    GIT_TAG 1.10.5
  )
  FetchContent_MakeAvailable(cpr)
endif()

find_package(nlohmann_json CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
  FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
  )
  FetchContent_MakeAvailable(nlohmann_json)
endif()

find_package(fmt CONFIG QUIET)
if(NOT fmt_FOUND)
  FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG 11.2.0
  )
  FetchContent_MakeAvailable(fmt)
endif()

find_package(CLI11 CONFIG QUIET)
if(NOT CLI11_FOUND)
  FetchContent_Declare(
    CLI11
    GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
    GIT_TAG v2.4.2
  )
  FetchContent_MakeAvailable(CLI11)
endif()

find_package(tomlplusplus CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
  FetchContent_Declare(
    tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG v3.4.0
  )
  FetchContent_MakeAvailable(tomlplusplus)
endif()

find_package(SQLiteCpp CONFIG QUIET)
if(NOT SQLiteCpp_FOUND)
  set(SQLITECPP_INTERNAL_SQLITE OFF CACHE BOOL "" FORCE)
  set(SQLITECPP_RUN_CPPLINT OFF CACHE BOOL "" FORCE)
  set(SQLITECPP_RUN_CPPCHECK OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    SQLiteCpp
    GIT_REPOSITORY https://github.com/SRombauts/SQLiteCpp.git
    GIT_TAG 3.3.1
  )
  FetchContent_MakeAvailable(SQLiteCpp)
endif()

find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
  )
  FetchContent_MakeAvailable(googletest)
endif()

# --- onyx_domain: header-only public contracts ----------------------------
add_library(onyx_domain INTERFACE)
target_include_directories(onyx_domain INTERFACE "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(onyx_domain INTERFACE nlohmann_json::nlohmann_json)
target_compile_features(onyx_domain INTERFACE cxx_std_23)

# --- onyx_proto: generated protobuf + gRPC stubs --------------------------
onyx_add_proto_library(
  onyx_proto
  PROTO "${CMAKE_SOURCE_DIR}/proto/onyx/v1/onyx.proto"
  IMPORT_DIR "${CMAKE_SOURCE_DIR}/proto"
  PROTOC_TARGET ${ONYX_PROTOC_TARGET}
  GRPC_PLUGIN_TARGET ${ONYX_GRPC_PLUGIN_TARGET}
  PROTOBUF_LIB ${ONYX_PROTOBUF_LIB}
  GRPC_LIB ${ONYX_GRPC_LIB}
)

# --- agent_proto: AgentService stubs, served by the Python sidecar --------
# agent.proto imports onyx/v1/onyx.proto, so its generated code references
# onyx.pb.h types and must link against onyx_proto.
onyx_add_proto_library(
  agent_proto
  PROTO "${CMAKE_SOURCE_DIR}/proto/onyx/v1/agent.proto"
  IMPORT_DIR "${CMAKE_SOURCE_DIR}/proto"
  IMPORT_PROTOS "${CMAKE_SOURCE_DIR}/proto/onyx/v1/onyx.proto"
  PROTOC_TARGET ${ONYX_PROTOC_TARGET}
  GRPC_PLUGIN_TARGET ${ONYX_GRPC_PLUGIN_TARGET}
  PROTOBUF_LIB ${ONYX_PROTOBUF_LIB}
  GRPC_LIB ${ONYX_GRPC_LIB}
)
target_link_libraries(agent_proto PUBLIC onyx_proto)

# --- onyx_core: business-logic library (no protobuf/grpc dependency) ------
add_library(
  onyx_core STATIC
  src/domain/date.cc
  src/domain/enums.cc
  src/data/store.cc
  src/data/provider/rate_limiter.cc
  src/data/provider/polygon_parsing.cc
  src/data/provider/polygon_provider.cc
  src/data/universe/universe.cc
  src/quant/indicators.cc
  src/quant/pivots.cc
  src/quant/signals.cc
  src/core/config.cc
  src/core/version.cc
  src/quant/levels/levels.cc
  src/quant/macro/macro.cc
  src/quant/scoring/scoring.cc
  src/pipeline/fetch.cc
  src/pipeline/stage1_screen.cc
  src/pipeline/analyze_symbol.cc
  src/pipeline/stage2_sentiment.cc
  src/pipeline/stage3_advisory.cc
  src/pipeline/outcome_eval.cc
  src/report/report.cc
)
target_include_directories(onyx_core PUBLIC "${CMAKE_SOURCE_DIR}/include")
# Internal headers (e.g. src/data/provider/polygon_parsing.h) are not part of
# libonyx's public interface, but onyx_tests includes them directly to
# exercise JSON parsing without HTTP.
target_include_directories(onyx_core PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(onyx_core PRIVATE ONYX_VERSION="0.1.0")
target_link_libraries(
  onyx_core
  PUBLIC onyx_domain
         TaLib::TaLib
         SQLite3::SQLite3
         cpr::cpr
         fmt::fmt
         tomlplusplus::tomlplusplus
         SQLiteCpp
)
target_compile_features(onyx_core PUBLIC cxx_std_23)

# --- onyx_ipc: the only target linking onyx_proto/gRPC --------------------
add_library(onyx_ipc STATIC src/ipc/onyx_service.cc src/ipc/proto_mappers.cc)
target_include_directories(onyx_ipc PUBLIC "${CMAKE_SOURCE_DIR}/include")
# src/ipc/onyx_service.h is an internal header, but the CLI (onyx) calls
# RunServer directly, so this include path must be exported publicly (unlike
# onyx_core's PRIVATE src include, which only onyx_tests reaches into).
target_include_directories(onyx_ipc PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(onyx_ipc PUBLIC onyx_core onyx_proto ${ONYX_GRPC_LIB})
target_compile_features(onyx_ipc PUBLIC cxx_std_23)

# --- onyx_agent: AgentService client + sidecar process management ----------
# Links agent_proto (and therefore proto/gRPC); onyx_core must not depend on
# it. Maps the domain-typed AgentGateway to/from proto over a UDS channel.
add_library(onyx_agent STATIC src/agent/grpc_agent_gateway.cc src/agent/sidecar_process.cc)
target_include_directories(onyx_agent PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(onyx_agent PUBLIC onyx_core agent_proto ${ONYX_GRPC_LIB})
target_compile_features(onyx_agent PUBLIC cxx_std_23)

# --- onyx_cli: interactive CLI flows (the research REPL) --------------------
# Streams over AgentService::ResearchChat with a background reader thread, so it
# links onyx_agent (proto/gRPC) and Threads.
find_package(Threads REQUIRED)
add_library(
  onyx_cli STATIC src/cli/research_repl.cc src/cli/postmortem_command.cc src/cli/audit_command.cc
)
target_include_directories(onyx_cli PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(onyx_cli PUBLIC onyx_agent Threads::Threads)
target_compile_features(onyx_cli PUBLIC cxx_std_23)

# --- onyx: CLI binary ------------------------------------------------------
add_executable(onyx src/cli/main.cpp)
target_link_libraries(onyx PRIVATE onyx_ipc onyx_cli CLI11::CLI11)
target_compile_features(onyx PRIVATE cxx_std_23)

# --- Tests ------------------------------------------------------------------
enable_testing()

add_executable(
  onyx_tests
  tests/date_test.cc
  tests/store_test.cc
  tests/rate_limiter_test.cc
  tests/polygon_parsing_test.cc
  tests/polygon_provider_test.cc
  tests/universe_test.cc
  tests/indicators_test.cc
  tests/pivots_test.cc
  tests/signals_test.cc
  tests/config_test.cc
  tests/levels_test.cc
  tests/macro_test.cc
  tests/scoring_test.cc
  tests/fetch_test.cc
  tests/stage1_test.cc
  tests/analyze_test.cc
  tests/stage2_test.cc
  tests/stage3_test.cc
  tests/report_test.cc
  tests/outcome_eval_test.cc
)
target_link_libraries(onyx_tests PRIVATE onyx_core GTest::gtest_main)
target_include_directories(onyx_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(
  onyx_tests PRIVATE ONYX_TEST_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures"
)
target_compile_features(onyx_tests PRIVATE cxx_std_23)

include(GoogleTest)
gtest_discover_tests(onyx_tests)

# onyx_ipc_tests links onyx_ipc (and therefore proto/gRPC) so the
# domain<->proto mapper tests live in their own binary; onyx_tests stays free
# of any proto dependency.
add_executable(
  onyx_ipc_tests
  tests/proto_mappers_test.cc
  tests/onyx_service_test.cc
  tests/start_server_test.cc
  tests/grpc_agent_gateway_test.cc
  tests/sidecar_process_test.cc
  tests/research_repl_test.cc
  tests/postmortem_command_test.cc
  tests/audit_command_test.cc
)
target_link_libraries(onyx_ipc_tests PRIVATE onyx_ipc onyx_cli GTest::gtest_main)
target_include_directories(onyx_ipc_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_features(onyx_ipc_tests PRIVATE cxx_std_23)
gtest_discover_tests(onyx_ipc_tests)

# --- Lint (optional) --------------------------------------------------------
# Brew's llvm keg is not on PATH by default; ask brew where it lives.
if(HOMEBREW_EXECUTABLE)
  execute_process(
    COMMAND "${HOMEBREW_EXECUTABLE}" --prefix llvm
    OUTPUT_VARIABLE BREW_LLVM_PREFIX
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
  )
endif()
find_program(CLANG_TIDY_EXE clang-tidy HINTS "${BREW_LLVM_PREFIX}/bin")
if(CLANG_TIDY_EXE)
  set(tidy_extra_args "")
  if(APPLE)
    # Brew's clang-tidy does not locate the Apple SDK implicitly the way Apple
    # clang does; pass the sysroot explicitly or every std header is "not found".
    execute_process(
      COMMAND xcrun --show-sdk-path
      OUTPUT_VARIABLE ONYX_SDK_PATH
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
    )
    if(ONYX_SDK_PATH)
      set(tidy_extra_args --extra-arg=-isysroot --extra-arg=${ONYX_SDK_PATH})
    endif()
  endif()
  file(
    GLOB_RECURSE ONYX_TIDY_SOURCES
    CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cc"
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/tests/*.cc"
  )
  add_custom_target(
    tidy
    COMMAND "${CLANG_TIDY_EXE}" -p "${CMAKE_BINARY_DIR}" ${tidy_extra_args} ${ONYX_TIDY_SOURCES}
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Running clang-tidy over first-party sources"
    VERBATIM
  )
else()
  message(WARNING "clang-tidy not found - the 'tidy' target is unavailable")
endif()
