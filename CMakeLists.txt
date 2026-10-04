# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the magpie-image-viewer authors
cmake_minimum_required(VERSION 3.24)
project(imgcore VERSION 1.0.0 LANGUAGES C CXX)

add_library(imgcore INTERFACE)
add_library(imgcore::imgcore ALIAS imgcore)
target_include_directories(imgcore INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(imgcore INTERFACE cxx_std_17)
find_package(Threads REQUIRED)
target_link_libraries(imgcore INTERFACE Threads::Threads)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/imgcore_helpers.cmake")

option(IMGCORE_BUILD_TESTS "build the imgcore tests" ${PROJECT_IS_TOP_LEVEL})
if(IMGCORE_BUILD_TESTS)
  enable_testing()
  add_library(imgcore_c_header_test OBJECT tests/c_header_test.c)
  set_target_properties(imgcore_c_header_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_link_libraries(imgcore_c_header_test PRIVATE imgcore::imgcore)
  add_executable(imgcore_test tests/imgcore_test.cpp)
  imgcore_library_defaults(imgcore_test)
  imgcore_strict_fp(imgcore_test)
  add_test(NAME imgcore_test COMMAND imgcore_test)
endif()
