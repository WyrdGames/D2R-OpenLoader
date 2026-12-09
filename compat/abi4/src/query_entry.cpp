#include <openloader_compat/abi4/query_entry.h>
#include <openloader_compat/abi4/query_target.h>

#include <atomic>

namespace openloader::internal::compat {

namespace {
std::atomic<RoutedAdapter*> g_target{nullptr};
}

void setQueryEntryTarget(RoutedAdapter* adapter) noexcept {
    g_target.store(adapter, std::memory_order_release);
}

D2RL::ServiceQueryResult __cdecl queryServiceEntry(const D2RL::PluginContext* context, D2RL::ServiceId serviceId,
                                                   uint32_t serviceVersion, const void** service) noexcept {
    if (service == nullptr) return D2RL::ServiceQueryResult::InvalidArgument;
    *service = nullptr;
    RoutedAdapter* target = g_target.load(std::memory_order_acquire);
    if (target == nullptr) return D2RL::ServiceQueryResult::Unavailable;
    const QueryResult result = target->query(context, static_cast<uint32_t>(serviceId), serviceVersion, service);
    return static_cast<D2RL::ServiceQueryResult>(static_cast<uint32_t>(result));
}

} // namespace openloader::internal::compat
