#[[
Locates the TA-Lib technical analysis library (https://ta-lib.org).

ta-lib 0.6.x (current Homebrew formula) changed layout relative to the
legacy 0.4.x series:
  0.4.x: <prefix>/include/ta-lib/ta_libc.h, libta_lib.{a,dylib}
  0.6.x: <prefix>/include/ta_libc.h,        libta-lib.{a,dylib}
This module searches both header locations and both library names so either
version links.

Defines:
  TaLib::TaLib      - imported target
  TaLib_FOUND
  TaLib_INCLUDE_DIRS
  TaLib_LIBRARIES
#]]

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PC_TaLib QUIET ta-lib)
endif()

execute_process(
  COMMAND brew --prefix ta-lib
  OUTPUT_VARIABLE BREW_TA_LIB_PREFIX
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)

find_path(
  TaLib_INCLUDE_DIR
  NAMES ta_libc.h
  PATHS ${PC_TaLib_INCLUDE_DIRS} ${BREW_TA_LIB_PREFIX}/include /opt/homebrew/include
        /usr/local/include
  PATH_SUFFIXES ta-lib
)

find_library(
  TaLib_LIBRARY
  NAMES ta-lib ta_lib
  PATHS ${PC_TaLib_LIBRARY_DIRS} ${BREW_TA_LIB_PREFIX}/lib /opt/homebrew/lib /usr/local/lib
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(TaLib REQUIRED_VARS TaLib_LIBRARY TaLib_INCLUDE_DIR)

if(TaLib_FOUND AND NOT TARGET TaLib::TaLib)
  add_library(TaLib::TaLib UNKNOWN IMPORTED)
  set_target_properties(
    TaLib::TaLib
    PROPERTIES IMPORTED_LOCATION "${TaLib_LIBRARY}"
               INTERFACE_INCLUDE_DIRECTORIES "${TaLib_INCLUDE_DIR}"
  )
endif()

mark_as_advanced(TaLib_INCLUDE_DIR TaLib_LIBRARY)
