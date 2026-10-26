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
Box Edges wrappers, all checked bit-identical against direct library calls. `imc_frame_adopt` wraps a crxfast handle the
caller opened (a binding that loaded crxfast and sharplib itself checks `imc_linked_symbol` first: the facade must share
those instances). `imc_raw_read` is Magpie's RAW read in one call (window geometry, one decode from column 0, the Dark
Strip, read-noise variances, Frame Noise); the frame keeps the decoded read, so a later read inside it decodes nothing.
`imc_rate` / `imc_rerate` serve the RAW side through it (named values); the JPEG side and the blur meter return
`IMC_E_UNSUPPORTED`.
