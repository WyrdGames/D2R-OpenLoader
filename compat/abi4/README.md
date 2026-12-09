# compat/abi4

ABI 4 compatibility for the plugin host. Compiled against the v0.3.0 PluginSDK in
`third_party/d2rl_pluginsdk/`. The user-facing summary is `docs/user/compat/compat-matrix.md`.

| Piece | File | Role |
|---|---|---|
| `BindingTable` | `binding_table.h` | loaded plugins by SDK context pointer |
| `RoutedAdapter` | `routed_adapter.h` | `CompatAdapter` over the table; `query()` applies `routeServiceQuery` |
| `Abi4Adapter` | `abi4_adapter.h` | `RoutedAdapter` for ABI 4 only |
| `queryServiceEntry` | `query_entry.h` | the SDK's `QueryServiceFn`; store it in `PluginApi::queryService` |
| `setQueryEntryTarget` | `query_target.h` | which adapter the entry asks (one per process) |
| `probePlugin` | `plugin_probe.h` | manifest ABI, exports, plugin info of a DLL |

## For the plugin host (M-L3)

1. Per plugin: `probePlugin` (or your own probe), then build the SDK context with
   `api.queryService = &queryServiceEntry`.
2. `CompatAdapter::bindPlugin({context, id, abi, owner})` before the plugin's load export;
   `unbindPlugin(context)` after its unload export returned. A query from the load or unload
   export is routed; a query after the unbind gets `OwnerInactive`.
3. The adapter is wired in the Compat lane's link step (`compat/abi5/src/compose_compat.cpp`):
   `ServiceTableSource` for the MVP ids, `HostServices::log` for the `OL-UNSUPPORTED` line.

The adapter copies the plugin id at bind time, so the host's string may go away.

## Tests

`compat/tests/`, ctest label `COMPAT`: `ol_compat_abi4_tests`.
