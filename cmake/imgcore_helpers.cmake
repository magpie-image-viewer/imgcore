# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the magpie-image-viewer authors
# imgcore_strict_fp(<target>): every product is rounded (no FMA contraction), so the scalar and vector paths and
# the numpy references agree bit for bit.
function(imgcore_strict_fp target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /fp:precise)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")  # clang-cl maps /fp:precise to -ffp-contract=on
      target_compile_options(${target} PRIVATE /clang:-ffp-contract=off)
    endif()
  else()
    target_compile_options(${target} PRIVATE -ffp-contract=off)
  endif()
endfunction()

# imgcore_library_defaults(<target>): C++17, hidden symbols (each library gets its own copy of imgcore's inline
# state: last-error slot and thread pool), position-independent code.
function(imgcore_library_defaults target)
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON)
  target_link_libraries(${target} PRIVATE imgcore::imgcore)
endfunction()
