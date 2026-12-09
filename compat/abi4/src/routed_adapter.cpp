#include <openloader_compat/abi4/routed_adapter.h>

namespace openloader::internal::compat {

bool RoutedAdapter::supportsAbi(uint32_t abi) const noexcept {
    return (abiMask_ & abiBit(abi)) != 0;
}

bool RoutedAdapter::bindPlugin(const PluginBinding& binding) noexcept {
    if (!supportsAbi(binding.abi)) return false;
    return bindings_.bind(binding);
}

void RoutedAdapter::unbindPlugin(const void* pluginContext) noexcept {
    bindings_.unbind(pluginContext);
}

bool RoutedAdapter::findBinding(const void* pluginContext, PluginBinding& out) const noexcept {
    return bindings_.find(pluginContext, out);
}

void RoutedAdapter::resetSession() noexcept {
    once_.reset();
}

void RoutedAdapter::setServiceTableSource(ServiceTableSource* source) noexcept {
    std::lock_guard lock(wiringMutex_);
    wiring_.source = source;
}

void RoutedAdapter::setUnsupportedLog(UnsupportedLogFn fn, void* user) noexcept {
    std::lock_guard lock(wiringMutex_);
    wiring_.logFn = fn;
    wiring_.logUser = user;
}

RoutedAdapter::Wiring RoutedAdapter::wiring() const noexcept {
    std::lock_guard lock(wiringMutex_);
    return wiring_;
}

QueryResult RoutedAdapter::query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                                 const void** service) noexcept {
    if (service == nullptr) return QueryResult::InvalidArgument;
    *service = nullptr;
    if (pluginContext == nullptr) return QueryResult::InvalidArgument;
    try {
        BoundPlugin plugin;
        if (!bindings_.copy(pluginContext, plugin)) return QueryResult::OwnerInactive;
        if (!isDefinedServiceId(plugin.abi, serviceId)) return QueryResult::UnknownService;
        const Wiring w = wiring();
        if (w.source == nullptr) return QueryResult::Unavailable;
        const QueryResult result = w.source->query(pluginContext, serviceId, version, service);
        if (result == QueryResult::Unavailable && w.logFn != nullptr && once_.first(plugin.pluginId, serviceId)) {
            char line[160];
            formatUnsupportedLine(line, sizeof(line), serviceId, plugin.pluginId);
            w.logFn(w.logUser, line);
        }
        return result;
    } catch (...) {
        *service = nullptr;
        return QueryResult::Unavailable;
    }
}

} // namespace openloader::internal::compat
