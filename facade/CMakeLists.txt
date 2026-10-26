# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the magpie-image-viewer authors
# The imgcore facade (libimgcore_facade): one shared library over crxfast and sharplib. A separate project, so the
# header-only imgcore stays free of them (they fetch imgcore; imgcore must not depend on them).
#
# Development: no pins. The siblings are used as checked out:
#   cmake -S facade -B <build> -DIMC_CRXFAST_DIR=<crxfast checkout> -DIMC_SHARPLIB_DIR=<sharplib checkout>
# (defaults: ../../crxfast and ../../sharplib next to the imgcore checkout). The commit of each sibling is printed
# at configure time. A release build instead fetches the pinned commits (IMC_FETCH_SIBLINGS=ON).
cmake_minimum_required(VERSION 3.24)
project(imgcore_facade VERSION 0.1.0 LANGUAGES C CXX)

set(IMGCORE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "imgcore checkout")
get_filename_component(IMGCORE_ROOT "${IMGCORE_ROOT}" ABSOLUTE)
set(FETCHCONTENT_SOURCE_DIR_IMGCORE "${IMGCORE_ROOT}" CACHE PATH "" FORCE)

option(IMC_FETCH_SIBLINGS "fetch the pinned crxfast and sharplib instead of using checkouts (release builds)" OFF)
option(IMC_BUILD_TESTS "build the facade tests" ON)
set(IMC_CRXFAST_DIR "${IMGCORE_ROOT}/../crxfast" CACHE PATH "crxfast checkout")
set(IMC_SHARPLIB_DIR "${IMGCORE_ROOT}/../sharplib" CACHE PATH "sharplib checkout")

include(FetchContent)
FetchContent_Declare(imgcore SOURCE_DIR "${IMGCORE_ROOT}")
FetchContent_MakeAvailable(imgcore)
include("${IMGCORE_ROOT}/cmake/imgcore_helpers.cmake")

set(CRXFAST_TOOLS OFF CACHE BOOL "" FORCE)
set(CRXFAST_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SHARP_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(SHARP_BUILD_TESTS OFF CACHE BOOL "" FORCE)

if(IMC_FETCH_SIBLINGS)
  message(FATAL_ERROR "IMC_FETCH_SIBLINGS: the pins are set at the first release (IMC_CRXFAST_TAG, IMC_SHARPLIB_TAG)")
endif()
foreach(sib crxfast sharplib)
  string(TOUPPER ${sib} SIB)
  if(NOT EXISTS "${IMC_${SIB}_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "${sib} checkout not found at ${IMC_${SIB}_DIR} (set IMC_${SIB}_DIR)")
  endif()
  execute_process(COMMAND git -C "${IMC_${SIB}_DIR}" describe --always --dirty
                  OUTPUT_VARIABLE IMC_${SIB}_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  message(STATUS "imgcore facade: ${sib} at ${IMC_${SIB}_REV} (${IMC_${SIB}_DIR})")
endforeach()
add_subdirectory("${IMC_CRXFAST_DIR}" crxfast)
add_subdirectory("${IMC_SHARPLIB_DIR}" sharplib)

add_library(imgcore_facade SHARED src/facade.cpp)
imgcore_library_defaults(imgcore_facade)
imgcore_strict_fp(imgcore_facade)
target_include_directories(imgcore_facade PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(imgcore_facade PRIVATE IMC_BUILD_DLL IMC_VERSION_STRING="${PROJECT_VERSION}")
target_link_libraries(imgcore_facade PRIVATE crxfast sharp)

if(IMC_BUILD_TESTS)
  enable_testing()
  add_executable(facade_test tests/facade_test.cpp)
  imgcore_library_defaults(facade_test)
  target_link_libraries(facade_test PRIVATE imgcore_facade crxfast sharp)
  add_test(NAME facade_test COMMAND facade_test)
endif()
