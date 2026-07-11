cmake_minimum_required(VERSION 3.28)
project(onyx LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

include(FetchContent)
include(OnyxProto)

# --- System / brew dependencies (find_package) ---------------------------
# macOS ships its own sqlite3.h without sqlite3_load_extension() declared;
# prefer the brew keg (headers/lib built with extension loading enabled).
execute_process(
  COMMAND brew --prefix sqlite
  OUTPUT_VARIABLE BREW_SQLITE_PREFIX
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if(BREW_SQLITE_PREFIX)
  list(PREPEND CMAKE_PREFIX_PATH "${BREW_SQLITE_PREFIX}")
endif()

find_package(SQLite3 REQUIRED)
find_package(TaLib REQUIRED)
find_package(Protobuf CONFIG REQUIRED)
find_package(gRPC CONFIG REQUIRED)

# --- FetchContent dependencies (pinned tags) ------------------------------
FetchContent_Declare(
  cpr
  GIT_REPOSITORY https://github.com/libcpr/cpr.git
  GIT_TAG 1.10.5
)
FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
)
FetchContent_Declare(
  fmt
  GIT_REPOSITORY https://github.com/fmtlib/fmt.git
  GIT_TAG 11.2.0
)
FetchContent_Declare(
  CLI11
  GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
  GIT_TAG v2.4.2
)
FetchContent_Declare(
  tomlplusplus
  GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
  GIT_TAG v3.4.0
)
FetchContent_Declare(
  SQLiteCpp
  GIT_REPOSITORY https://github.com/SRombauts/SQLiteCpp.git
  GIT_TAG 3.3.1
)
set(SQLITECPP_INTERNAL_SQLITE OFF CACHE BOOL "" FORCE)
set(SQLITECPP_RUN_CPPLINT OFF CACHE BOOL "" FORCE)
set(SQLITECPP_RUN_CPPCHECK OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(cpr nlohmann_json fmt CLI11 tomlplusplus SQLiteCpp)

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
)

# --- onyx_core: business-logic library (no protobuf/grpc dependency) ------
add_library(
  onyx_core STATIC
  src/domain/date.cc
  src/domain/enums.cc
)
target_include_directories(onyx_core PUBLIC "${CMAKE_SOURCE_DIR}/include")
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
add_library(onyx_ipc STATIC src/ipc/onyx_service.cc)
target_include_directories(onyx_ipc PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(onyx_ipc PUBLIC onyx_core onyx_proto gRPC::grpc++)
target_compile_features(onyx_ipc PUBLIC cxx_std_23)

# --- onyx: CLI binary ------------------------------------------------------
add_executable(onyx src/cli/main.cpp)
target_link_libraries(onyx PRIVATE onyx_core onyx_ipc CLI11::CLI11)
target_compile_features(onyx PRIVATE cxx_std_23)

# --- Tests ------------------------------------------------------------------
enable_testing()
FetchContent_MakeAvailable(googletest)

add_executable(onyx_tests tests/date_test.cc)
target_link_libraries(onyx_tests PRIVATE onyx_core GTest::gtest_main)
target_compile_features(onyx_tests PRIVATE cxx_std_23)

include(GoogleTest)
gtest_discover_tests(onyx_tests)
