# core/patching

Byte patches, inline hooks (with chaining), Mutation transactions and Diagnostics for plugins and `patches/*.json` files. It is a static library (`ol_patching`) with a small x64 length decoder and trampoline builder.

- `src/engine.cpp`: patch and hook ownership, teardown and restore.
- `src/hook_engine.cpp`, `src/x64_decode.cpp`: trampolines and instruction decoding.
- `src/mutation.cpp`, `src/diagnostics.cpp`, `src/memory_patches.cpp`: transactions, diagnostics and the JSON patch recipes.
- `tests/test_main.cpp`: unit tests on a synthetic image. `tests/reference_test.cpp`: differential tests of the decoder and trampoline builder against Zydis (fetched at configure time; switch off with `OPENLOADER_PATCHING_REFERENCE_TESTS=OFF`).

All tests use synthetic functions; no game image is read.
