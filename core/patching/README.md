# core/patching

Byte patches, inline hooks (with chaining), Mutation transactions and Diagnostics for plugins and `patches/*.json` files. It is a static library (`ol_patching`) with a small x64 length decoder and trampoline builder.

- `src/engine.cpp`: patch and hook ownership, teardown and restore.
- `src/hook_engine.cpp`, `src/x64_decode.cpp`: trampolines and instruction decoding.
- `src/mutation.cpp`, `src/diagnostics.cpp`, `src/memory_patches.cpp`: transactions, diagnostics and the JSON patch recipes.
- `tests/test_main.cpp`: unit tests on a synthetic image. `tests/reference_test.cpp`: differential tests of the decoder and trampoline builder against Zydis (fetched at configure time; switch off with `OPENLOADER_PATCHING_REFERENCE_TESTS=OFF`).

All tests use synthetic functions; no game image is read.

## Manifest hook service

`ol_patching_service` implements `HookService` (`openloader_internal/hook_service.h`) over this engine: manifest-named sites with chained links (before/after/replace, priority, exclusive), owner and chain queries, in-flight gates so removal waits for running calls, and inline, IAT and pointer-slot sites.

- `src/link_dispatch.asm`, `src/dispatch.cpp`: the per-link entry thunk and its gate.
- `src/site_chain.cpp`: chains per code address; ABI 4 `installInlineHook` hooks share the engine chain, and an exclusive manifest link refuses direct chained installs.
- `src/hook_service.cpp`, `src/patching_services.cpp`: the service, and Diagnostics (10) and Mutation (19) registered through the plugin host.
- The thunk forwards four register arguments and 16 stack argument slots; a hooked function with more stack arguments is not supported.
