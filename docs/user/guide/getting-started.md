# Getting Started with OpenLoader Plugins

## What is OpenLoader?

OpenLoader is an open-source, host-agnostic plugin framework. A host process loads
`OpenLoaderCore.dll`, attaches it to a hosted image, and plugins interact through a
stable C ABI (`ol_*` functions and structs) or the optional C++20 OOP layer
(`openloader::` namespace).

Plugins never link against the core. Any host that provides the API tables can run the
same plugin binary: the core, a test host, or a game server.

## The host model

A host loads the core and calls `ol_host_attach` with:
- The hosted image's base address and size.
- A manifest path that maps named hook sites to image locations.
- A services table (logging, game-thread posting, VFS).

After attach, the host drives frame callbacks. Plugins load during attach (before the
image runs) and interact through the API tables the core provides.

For details on the host-attach interface, see `docs/integration/`.

## Install

1. Copy the `sdk/` directory to your project, or add it as a CMake subdirectory.
2. Point `CMAKE_PREFIX_PATH` at the `sdk/` directory.
3. Use `find_package(OpenLoader)` and `openloader_add_plugin()`.

See `sdk/docs/cmake-package.md` for details.

## Your first plugin

### C

```c
#include <openloader/api.h>

static ol_plugin s_self;
static const ol_core_api* s_api;

static const ol_plugin_manifest s_manifest = {
    .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
    .apiVersion = OL_API_VERSION,
    .id = "my_plugin",
    .name = "My Plugin",
    .version = "1.0.0",
};

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) {
    return &s_manifest;
}

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) {
    s_self = params->self;
    s_api = params->api;
    s_api->log(s_self, OL_LOG_INFO, "Hello!");
    return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) {
    (void)self;
}
```

### C++20

```cpp
#include <openloader/oop/openloader.hpp>

class MyPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "my_plugin",
            .name = "My Plugin",
            .version = "1.0.0",
        };
        return &m;
    }

    ol_result onLoad(openloader::Core& core) override {
        core.log(OL_LOG_INFO, "Hello!");
        return OL_OK;
    }
};

OL_DEFINE_PLUGIN(MyPlugin)
```

## Plugin manifest

Every plugin exports `ol_plugin_query`, which returns a static `ol_plugin_manifest`:

| Field | Meaning |
|---|---|
| `id` | Unique identifier, 1..63 chars of `[A-Za-z0-9_.-]` |
| `apiVersion` | `OL_API_VERSION` the plugin was built with |
| `flags` | Declared intents: `OL_PLUGIN_FLAG_HOOKS`, `_RESEARCH`, `_GAMEPLAY`, `_NETWORK` |
| `requiredCaps` | `OL_CAP_*` bits that must be present, else the plugin is skipped |
| `dependencies` | Other plugins this one requires or orders itself against |
| `priority` | Tie-break in the load order: lower loads first |

## Configuration: OpenLoader.toml

Each plugin has a table in `OpenLoader.toml`. Read with `configGetBool`, `configGetInt`,
`configGetFloat`, `configGetString`. Write to the plugin's own table with the
corresponding `configSet*` functions. The file is rewritten atomically and
`OL_EVENT_CONFIG_CHANGED` fires.

Loader-wide settings are in the `[loader]` table and are read-only to plugins
(`OL_CONFIG_LOADER`).

## Log lines

Use `core->log(self, level, text)` or `core.log(level, text)` in the OOP layer. Levels:
`OL_LOG_TRACE`, `OL_LOG_DEBUG`, `OL_LOG_INFO`, `OL_LOG_WARN`, `OL_LOG_ERROR`. Lines
carry the plugin id and may be rate-limited by the core.

## Archives and approval

Plugins may be distributed as archives. The core's approval mechanism prompts the user
before loading a new or changed plugin. The archive format and approval details are
host-specific.

## Disclaimers

OpenLoader is an **offline-only** modding framework. It is **not affiliated with** any
game publisher or platform holder. Using mods in online play may violate terms of service.
Plugin authors and users are responsible for compliance with applicable terms.

## The open/private split

OpenLoader's public repository contains the host-agnostic plugin framework, the MIT SDK,
and all tools. Host-specific runtime integration (image mapping, process setup) is
maintained separately and is not part of the open SDK.
