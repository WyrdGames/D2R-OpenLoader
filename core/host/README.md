# core/host

The host side of the loader: plugin discovery, manifest and ABI checks, load order, owner lifecycle (publish, quiesce, finalize), the service registry, logging, console commands and the plugin API table. It builds the static library `ol_core` and does not depend on any game image; the host process hands it a module base, a manifest path and a services table.

- `src/` and `include/openloader/core/`: the core, registries and plugin API.
- `tests/`: unit tests (`unit_tests.cpp`) and plugin scenarios (`plugin_tests.cpp`) that load the ABI 4 fixture plugins from `compat/tests/abi4/fixtures/`.
- Hooks go through the seam `HookService`; the service providers link in from `services/`. Attach order and plugin ordering are in `plugin_order.h` and `host_session.h`.

The scenario tests copy fixture DLLs at run time. Wine 9.0 lacks `CopyFile2`, so those scenarios fail under Wine 9.0 and pass on Windows.
