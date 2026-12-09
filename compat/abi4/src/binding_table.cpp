#include <openloader_compat/abi4/binding_table.h>

namespace openloader::internal::compat {

bool BindingTable::bind(const PluginBinding& binding) noexcept {
    if (binding.pluginContext == nullptr) return false;
    try {
        std::unique_lock lock(mutex_);
        return entries_
            .try_emplace(binding.pluginContext, BoundPlugin{std::string(binding.pluginId), binding.abi, binding.owner})
            .second;
    } catch (...) {
        return false;
    }
}

void BindingTable::unbind(const void* pluginContext) noexcept {
    std::unique_lock lock(mutex_);
    entries_.erase(pluginContext);
}

bool BindingTable::find(const void* pluginContext, PluginBinding& out) const noexcept {
    std::shared_lock lock(mutex_);
    const auto it = entries_.find(pluginContext);
    if (it == entries_.end()) return false;
    out.pluginContext = pluginContext;
    out.pluginId = it->second.pluginId;
    out.abi = it->second.abi;
    out.owner = it->second.owner;
    return true;
}

bool BindingTable::copy(const void* pluginContext, BoundPlugin& out) const {
    std::shared_lock lock(mutex_);
    const auto it = entries_.find(pluginContext);
    if (it == entries_.end()) return false;
    out = it->second;
    return true;
}

size_t BindingTable::size() const noexcept {
    std::shared_lock lock(mutex_);
    return entries_.size();
}

} // namespace openloader::internal::compat
