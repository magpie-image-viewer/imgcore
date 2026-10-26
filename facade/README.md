# imgcore facade

One shared library (`libimgcore_facade`) over crxfast and sharplib: the endpoint a Python runner loads. Calls are
coarse and work on owned, reference-counted buffers, so a binding does not shuttle pixel arrays between libraries.
The header is `include/imgcore/facade.h`. ABI 0 is unstable until the first release.

A separate CMake project, so header-only imgcore does not depend on the libraries (they fetch imgcore).

```sh
cmake -S facade -B <build> -DIMC_CRXFAST_DIR=<crxfast checkout> -DIMC_SHARPLIB_DIR=<sharplib checkout>
cmake --build <build> -j
IMC_TEST_CR3=<a CR3 file> <build>/facade_test
```

Development builds use the checkouts as they are (the configure step prints each commit); nothing is pinned. A
release build fetches pinned commits.

Done: version and ABI checks, owned buffers, open and info, decode into an owned buffer, the dark strip variance and
Box Edges wrappers, all checked bit-identical against direct library calls. Declared, not implemented: `imc_rate`,
`imc_rerate` (they return `IMC_E_UNSUPPORTED`).
