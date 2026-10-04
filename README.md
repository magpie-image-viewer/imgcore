# imgcore

imgcore is the small header-only C and C++ core shared by sharplib and crxfast. It holds the C image types
(`ic_image`, `ic_box`, `ic_status`, pixel and layout enums) that cross the libraries' C ABI, a C++ layer on top of them
(errors and `api_guard`, `Box`, `ImageView<T>`, a persistent thread pool, CPU instruction-set detection), and CMake
helpers that keep floating point strict so scalar, vector and numpy results agree bit for bit.
The licence is LGPL-2.1-or-later.

## Use

imgcore has no git submodule and no install step. A consumer pulls it with CMake `FetchContent`, pinned to a commit:

```cmake
include(FetchContent)
set(IMGCORE_GIT_TAG "<40-hex commit>" CACHE STRING "imgcore commit to build against")
FetchContent_Declare(imgcore
  GIT_REPOSITORY https://github.com/magpie-image-viewer/imgcore.git
  GIT_TAG ${IMGCORE_GIT_TAG})
FetchContent_MakeAvailable(imgcore)

imgcore_library_defaults(mylib)   # C++17, hidden symbols, PIC, links imgcore::imgcore
imgcore_strict_fp(mylib)          # -ffp-contract=off (GCC, Clang), /fp:precise (MSVC)
```

To build against a local checkout, configure with `-DFETCHCONTENT_SOURCE_DIR_IMGCORE=<root>/imgcore`.

## Tests

```sh
cmake -S <root>/imgcore -B <build> -DCMAKE_BUILD_TYPE=Release
cmake --build <build> -j && ctest --test-dir <build> --output-on-failure
```

## Formatting

C and C++ files are formatted with `clang-format` using the `.clang-format` in this repository, which is the canonical
copy: sharplib and crxfast carry an identical copy. See `CONTRIBUTING.md`.
