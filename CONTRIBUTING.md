# Contributing to imgcore

imgcore is header-only C and C++17 with a CMake build. It is licensed under LGPL-2.1-or-later; new source files start
with `SPDX-License-Identifier: LGPL-2.1-or-later` and `Copyright (c) 2026 the magpie-image-viewer authors`.

## Code style

C and C++ files are formatted by `clang-format` with the `.clang-format` in the repository root: 4 spaces, function
braces on their own line, 120 columns. Python files in `tools/` are formatted by `ruff format` (settings in
`pyproject.toml`). `.editorconfig` makes editors agree with both. The pinned versions are in `requirements-dev.txt`.
Set up once per clone:

```sh
python -m pip install -r requirements-dev.txt      # ruff and clang-format, pinned versions
python tools/install_hooks.py                      # sets core.hooksPath to tools/hooks
```

The pre-commit hook (`tools/hooks/pre-commit`) checks the staged files and blocks the commit when one is not
formatted; it prints the fix command (`clang-format -i <files>` or `ruff format <files>`). A tool it cannot find only
prints a warning. A change that only reformats goes in its own commit.

`.clang-format` is canonical here. sharplib and crxfast carry an identical copy, and their copy of the hook compares
it with `<root>/imgcore/.clang-format` (or `$IMGCORE_DIR`) and blocks the commit when they differ. Change the file
here first, then copy it over.

## Tests

```sh
cmake -S <root>/imgcore -B <build> -DCMAKE_BUILD_TYPE=Release
cmake --build <build> -j && ctest --test-dir <build> --output-on-failure
```

Run the tests also in a Debug build with `-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined` and in one with
`-DCMAKE_CXX_FLAGS=-fsanitize=thread`. Keep build folders outside the repository.

## Commits

One logical change per commit, a short imperative subject line, and a body that says what changed and why. Do not
commit build folders, local data or absolute paths from your machine.
