# core/host

The host side of the loader: plugin discovery, manifest and ABI checks, load order, owner lifecycle (publish, quiesce, finalize), the service registry, logging, console commands and the plugin API table. It builds the static library `ol_core` and does not depend on any game image; the host process hands it a module base, a manifest path and a services table.

- `src/` and `include/openloader/core/`: the core, registries and plugin API.
- `tests/`: unit tests (`unit_tests.cpp`) and plugin scenarios (`plugin_tests.cpp`) that load the ABI 4 fixture plugins from `compat/tests/abi4/fixtures/`, the Open API fixture plugins built from `tests/open_fixture.cpp`, and the built `openloader-lua` and `openloader-menu` DLLs.
- Two plugin kinds load from the same folders. A DLL with the PluginSDK manifest resource (0x03e9) is an ABI 2..5 plugin. A DLL without it whose export table names `ol_plugin_query` is an Open API v1 plugin: the core calls `ol_plugin_query`, checks the manifest (`ValidateOpenManifest`), then calls `ol_plugin_load` with the `ol_core_api` table of its `api::OlSession` (`core/api`). The export table is read from a resource-only mapping, so no plugin code runs before that. Any other DLL is refused as an old alpha plugin.
- Hooks go through the seam `HookService`; the service providers link in from `services/`. Attach order and plugin ordering are in `plugin_order.h` and `host_session.h`.

The scenario tests copy fixture DLLs at run time. Wine 9.0 lacks `CopyFile2`, so those scenarios fail under Wine 9.0 and pass on Windows.
