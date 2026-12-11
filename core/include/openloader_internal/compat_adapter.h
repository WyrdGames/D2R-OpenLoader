#pragma once

// ABI 4/5 compatibility seam (M-L7 <-> M-L3).
//
// PluginSDK plugins ask for services by numeric ServiceId through the SDK's
// query function. M-L7 (compat/abi4, compat/abi5) owns the routing: M-L3's
// PluginApi.queryService and M-L7's query entry both call CompatAdapter::query,
// which routes every query through routeServiceQuery below:
//   - every known ServiceId goes to the provider tables M-L3 publishes
//     (ServiceTableSource); an id the source does not serve (it is not enabled)
//     gets the documented unsupported answer: no table (*service = nullptr),
//     the SDK's Unavailable result, and one
//     `OL-UNSUPPORTED <id> plugin=<pluginId>` log line per (plugin, id) per
//     session;
//   - an id the plugin's ABI does not define gets UnknownService.
// docs/design/mvp-scope.md lists the sets; docs/user/compat/ (M-L7) is the
// user-facing matrix.
//
// Numeric values here equal the vendored MIT PluginSDK's values; M-L7 adds
// static_asserts against the SDK enums in compat/ (this header stays free of
// SDK includes so every lane compiles without the SDK).

#include <openloader_internal/registry.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace openloader::internal::compat {

enum class ServiceId : uint32_t {
    Lifecycle = 1,
    Resource = 2,
    CustomTable = 3,
    Panel = 4,
    Inventory = 5,
    Network = 6,
    Input = 7,
    DataTable = 8,
    SharedEvent = 9,
    Diagnostics = 10,
    GameRule = 11,
    Widget = 12,
    Thread = 13,
    Localization = 14,
    Item = 15,
    Http = 16,
    ItemInteraction = 17,
    Encounter = 18,
    Mutation = 19,
    Overlay = 20,
    PluginCommunication = 21,
    ChatCommand = 22, // ABI 5
    Combat = 23,      // ABI 5
    Stat = 24,        // ABI 5
};

// Same numbers as the SDK's service query result.
enum class QueryResult : uint32_t {
    Success = 0,
    InvalidArgument = 1,
    UnknownService = 2,
    UnsupportedVersion = 3,
    Unavailable = 4,
    OwnerInactive = 5,
};

// Ids the host enables at start (10 and 19 once their tables are registered).
inline constexpr std::array<uint32_t, 7> kMvpServiceIds{1, 2, 9, 10, 13, 19, 21};

[[nodiscard]] constexpr bool isMvpServiceId(uint32_t id) noexcept {
    for (const uint32_t mvp : kMvpServiceIds) {
        if (mvp == id) return true;
    }
    return false;
}

// ABI 4 defines 1..21; ABI 5 defines 1..24. Other ABIs define none here.
inline constexpr uint32_t kMaxAbi4ServiceId = 21;
inline constexpr uint32_t kMaxServiceId = 24;

[[nodiscard]] constexpr bool isDefinedServiceId(uint32_t abi, uint32_t id) noexcept {
    if (abi == 4) return id >= 1 && id <= kMaxAbi4ServiceId;
    if (abi == 5) return id >= 1 && id <= kMaxServiceId;
    return false;
}

// Any ServiceId ABI 4 or ABI 5 defines (1..24): the ids a ServiceTableRegistrar
// accepts. W1-L7 routes every defined id to the ServiceTableSource.
[[nodiscard]] constexpr bool isRegistrableServiceId(uint32_t id) noexcept {
    return id >= 1 && id <= kMaxServiceId;
}

inline constexpr std::string_view kUnsupportedTag = "OL-UNSUPPORTED";

// Writes "OL-UNSUPPORTED <id> plugin=<pluginId>" (NUL-terminated, truncated to
// fit). Returns the length without the NUL, or 0 when capacity is 0.
inline size_t formatUnsupportedLine(char* buffer, size_t capacity, uint32_t id, std::string_view pluginId) noexcept {
    if (buffer == nullptr || capacity == 0) return 0;
    std::array<char, 16> digits{};
    size_t nd = 0;
    uint32_t v = id;
    do {
        digits[nd++] = static_cast<char>('0' + v % 10u);
        v /= 10u;
    } while (v != 0 && nd < digits.size());
    size_t pos = 0;
    auto put = [&](char c) {
        if (pos + 1 < capacity) buffer[pos++] = c;
    };
    for (const char c : kUnsupportedTag) put(c);
    put(' ');
    while (nd > 0) put(digits[--nd]);
    for (const char c : std::string_view{" plugin="}) put(c);
    for (const char c : pluginId) put(c);
    buffer[pos] = '\0';
    return pos;
}

// Provider tables for the MVP ServiceIds and for every id registered through
// ServiceTableRegistrar. Implemented by M-L3 over its service registry (owner
// checks, version checks, OnQueried hooks included).
class ServiceTableSource {
public:
    static constexpr ComponentId kComponentId = ComponentId::ServiceTables;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ServiceTableSource() = default;

    // `pluginContext` is the SDK context pointer of the caller, opaque here.
    // *service is set (table or nullptr) on every path.
    virtual QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                              const void** service) noexcept = 0;
};

// M-L3 publishes this next to ServiceTableSource. Other lanes register the
// provider tables they own in the link phase (core/compose/compose.h); M-L2
// registers Diagnostics 10 and Mutation 19. Any id ABI 4 or 5 defines (1..24,
// isRegistrableServiceId) can be registered; ServiceTableSource then answers
// it. A table must stay valid until it is unregistered (decompose) and is
// answered only for its exact version.
class ServiceTableRegistrar {
public:
    static constexpr ComponentId kComponentId = ComponentId::ServiceTableRegistrar;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ServiceTableRegistrar() = default;

    // False for an id outside 1..24, a null table, or an id already registered
    // (or already answered by the host's own provider).
    virtual bool registerTable(uint32_t serviceId, uint32_t version, const void* table) noexcept = 0;
    virtual void unregisterTable(uint32_t serviceId) noexcept = 0;
};

// Remembers which (plugin, id) pairs were already logged this session.
class UnsupportedLogOnce {
public:
    // True the first time for this pair. Allocation failure counts as "seen"
    // so logging never throws.
    bool first(std::string_view pluginId, uint32_t id) noexcept {
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            return seen_.emplace(std::string(pluginId), id).second;
        } catch (...) {
            return false;
        }
    }

    void reset() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        seen_.clear();
    }

private:
    std::mutex mutex_;
    std::set<std::pair<std::string, uint32_t>> seen_;
};

using UnsupportedLogFn = void (*)(void* user, const char* line) noexcept;

// The routing rule, executable. M-L7's query entry calls this after it
// resolved the plugin's ABI and id; the seam contract tests call it too.
[[nodiscard]] inline QueryResult routeServiceQuery(ServiceTableSource* source, UnsupportedLogOnce& once,
                                                   UnsupportedLogFn logFn, void* logUser, const void* pluginContext,
                                                   std::string_view pluginId, uint32_t abi, uint32_t serviceId,
                                                   uint32_t version, const void** service) noexcept {
    if (service == nullptr) return QueryResult::InvalidArgument;
    *service = nullptr;
    if (pluginContext == nullptr) return QueryResult::InvalidArgument;
    if (!isDefinedServiceId(abi, serviceId)) return QueryResult::UnknownService;
    if (source == nullptr) return QueryResult::Unavailable;
    const QueryResult result = source->query(pluginContext, serviceId, version, service);
    if (result == QueryResult::Unavailable && logFn != nullptr && once.first(pluginId, serviceId)) {
        char line[160];
        formatUnsupportedLine(line, sizeof(line), serviceId, pluginId);
        logFn(logUser, line);
    }
    return result;
}

// One loaded ABI 4/5 plugin as M-L3 hands it to M-L7. pluginId points into
// the owner record and stays valid until unbindPlugin.
struct PluginBinding {
    const void* pluginContext = nullptr; // the SDK context the plugin received
    std::string_view pluginId;
    uint32_t abi = 0;                    // 4 or 5
    OwnerToken owner = kCoreOwner;
};

// Published by M-L7. The plugin host (M-L3) asks it which ABIs it can bind
// and hands it every ABI 4/5 plugin it loads.
class CompatAdapter {
public:
    static constexpr ComponentId kComponentId = ComponentId::CompatAdapter;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~CompatAdapter() = default;

    [[nodiscard]] virtual bool supportsAbi(uint32_t abi) const noexcept = 0;

    // M-L3 calls bindPlugin after it created a plugin's SDK context and before
    // the plugin's entry export runs, and unbindPlugin after the unload export
    // returned. While bound, M-L7's query entry resolves the context to the
    // binding and routes with routeServiceQuery. False: ABI not supported,
    // null context, or context already bound (the plugin is not loaded).
    virtual bool bindPlugin(const PluginBinding& binding) noexcept = 0;
    virtual void unbindPlugin(const void* pluginContext) noexcept = 0;
    // The binding of a context, for the query entry. False when not bound.
    [[nodiscard]] virtual bool findBinding(const void* pluginContext, PluginBinding& out) const noexcept = 0;
    // The one routing path of a service query (SDK entry and PluginApi.queryService); unbound contexts get OwnerInactive.
    [[nodiscard]] virtual QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                                            const void** service) noexcept = 0;
    // Session end: forget per-session state (the unsupported log set).
    virtual void resetSession() noexcept = 0;
};

} // namespace openloader::internal::compat
