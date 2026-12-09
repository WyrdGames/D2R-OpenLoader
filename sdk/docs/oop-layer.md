# OpenLoader C++20 OOP SDK Layer

Header-only C++20 wrappers over the frozen C ABI (`ol_*` functions and structs).
Include `<openloader/oop/openloader.hpp>` for the full layer, or individual headers
for specific parts.

## Headers

| Header | Contents |
|---|---|
| `oop/expected.hpp` | `openloader::Result`, `openloader::Expected<T>`, `openloader::ErrorCode` |
| `oop/core.hpp` | `openloader::Core`, RAII guards: `ScopedSubscription`, `ScopedWorker`, `ScopedCommand`, `ScopedService`, `ScopedLease` |
| `oop/hooks.hpp` | `openloader::Hooks`, `openloader::ScopedHook` |
| `oop/plugin.hpp` | `openloader::PluginBase`, `OL_DEFINE_PLUGIN()` macro |
| `oop/openloader.hpp` | Umbrella include |

## Expected and Result

`Expected<T>` holds either a value of type `T` or an `ErrorCode`. Check with `.ok()` or
`bool` conversion, then access `.value()` or `.error()`.

```cpp
auto caps = core.capabilities();
if (caps) {
    uint64_t bits = caps.value();
}
```

`Result` is `Expected<void>`: success or an error code, no value.

## RAII guards

Every resource that the C API creates (subscriptions, hooks, workers, commands, services,
leases) has a scoped guard that removes it on destruction:

- `ScopedSubscription` calls `unsubscribe` on destruction.
- `ScopedHook` calls `hooks->remove` on destruction.
- `ScopedWorker` calls `stopWorker` on destruction.
- `ScopedCommand` calls `unregisterCommand` on destruction.
- `ScopedService` calls `unpublishService` on destruction.
- `ScopedLease` calls `releaseService` on destruction.

All guards are move-only. A default-constructed guard is empty (`.valid()` returns false)
and its destructor does nothing.

## Plugin base class

Derive from `openloader::PluginBase`, implement `onLoad` and optionally `onUnload`, provide
a static `manifest()` method, and use the `OL_DEFINE_PLUGIN` macro:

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
        core.log(OL_LOG_INFO, "Loaded!");
        return OL_OK;
    }
};

OL_DEFINE_PLUGIN(MyPlugin)
```

## ABI compatibility

The OOP layer is header-only and compiles against the same frozen C ABI. It adds no new
ABI surface: plugins built with or without the OOP layer are binary compatible.
