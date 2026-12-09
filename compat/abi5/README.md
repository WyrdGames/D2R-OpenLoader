# compat/abi5

ABI 5 compatibility: everything of ABI 4 plus ServiceIds 22 to 24 (answered unsupported) and the
ABI 5 plugin probe. The adapter the core publishes is `Abi5Adapter`, which binds ABI 4 and ABI 5
plugins. Its SDK headers are the v0.4.0 copy in `third_party/d2rl_pluginsdk/abi5/`, used only for
the compile-time checks in `src/sdk_asserts.cpp` (the ABI 5 context has the ABI 4 layout, so the
ABI 4 query entry serves both).

| Piece | File |
|---|---|
| `Abi5Adapter`, `abi5::probePlugin` | `abi5_adapter.h` |
| `composeCompat`, `linkCompat`, `unlinkCompat`, `decomposeCompat` | `src/compose_compat.cpp` |

`composeCompat` publishes the `CompatAdapter`. `linkCompat` looks up `ServiceTableSource` and
`HostServices` (both must be published; otherwise `OL_ERR_INTERNAL`) and activates the query
entry. `unlinkCompat` deactivates it, which must happen after every plugin is unloaded.

No core-DLL ordinal surface is here; that belongs to `compat/d2rcore/` later.

## Tests

`compat/tests/`, ctest label `COMPAT`: `ol_compat_abi5_tests`.
