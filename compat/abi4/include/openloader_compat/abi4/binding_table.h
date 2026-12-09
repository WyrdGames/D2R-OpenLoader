#pragma once

#include <openloader_internal/compat_adapter.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace openloader::internal::compat {

// A binding with its own copy of the plugin id.
struct BoundPlugin {
    std::string pluginId;
    uint32_t abi = 0;
    OwnerToken owner = kCoreOwner;
};

// The loaded plugins of one session, keyed by the SDK context pointer.
class BindingTable {
public:
    // False for a null context, a context already bound, or allocation failure.
    [[nodiscard]] bool bind(const PluginBinding& binding) noexcept;
    void unbind(const void* pluginContext) noexcept;
    // pluginId in `out` points into the table and stays valid until unbind.
    [[nodiscard]] bool find(const void* pluginContext, PluginBinding& out) const noexcept;
    // Owned copy for callers that must outlive a concurrent unbind.
    [[nodiscard]] bool copy(const void* pluginContext, BoundPlugin& out) const;
    [[nodiscard]] size_t size() const noexcept;

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<const void*, BoundPlugin> entries_;
};

} // namespace openloader::internal::compat
