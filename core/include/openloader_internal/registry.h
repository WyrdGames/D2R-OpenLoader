#pragma once

// Internal component registry and capability contract of OpenLoaderCore.dll.
//
// Every MVP lane (M-L1 boot/attach, M-L2 runtime/patching, M-L3 plugin host,
// M-L7 ABI 4/5 compat) compiles against this header alone. A lane publishes
// the interfaces it implements into the per-session Registry during its
// compose step (core/compose/compose.h) and looks up the interfaces of the
// other lanes there. No lane includes another lane's private headers.
//
// Rules:
//  - One Registry per attach session. It is created by the attach entry
//    before the first compose step and destroyed after the last decompose
//    step. Published pointers stay valid until the publisher withdraws them
//    in its decompose step (reverse compose order).
//  - publish/find/withdraw/setCapability/capability are thread-safe and
//    noexcept. find returns nullptr for an interface that is not published
//    or whose version is lower than the caller needs.
//  - Capabilities record why something is unavailable. Every capability
//    starts as Availability::NotSupplied. A lane that refuses or disables a
//    capability sets the reason; nothing is degraded silently.

#include <openloader/host/attach.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace openloader::internal {

// Plugin-owner identity used by every lane: the owner generation from the
// plugin host's owner registry (never reused). Zero is the core itself.
using OwnerToken = uint64_t;
inline constexpr OwnerToken kCoreOwner = 0;

// Interfaces exchanged between lanes. Values are stable within a build only.
enum class ComponentId : uint32_t {
    HostServices = 1,  // M-L1: HostServices (below)
    ThreadQueues = 2,  // M-L2: thread_queue.h
    ManifestStore = 3, // M-L2: hook_service.h
    HookService = 4,   // M-L2: hook_service.h
    ServiceTables = 5, // M-L3: compat_adapter.h ServiceTableSource
    CompatAdapter = 6, // M-L7: compat_adapter.h
    PluginHost = 7,    // M-L3: plugin_host.h (load/unload all plugins)
    LifecycleHub = 8,  // M-L1: plugin_host.h (callback fan-out to sinks)
    ServiceTableRegistrar = 9, // M-L3: compat_adapter.h (M-L2 registers 10, 19)
    OwnerResolver = 10, // M-L3: plugin_host.h (plugin context -> owner)
    PatchApi = 11,      // M-L2: patch_api.h (ABI 4 direct patch and hook slots)
    GameEvents = 12,    // M-L3: GameEventSink (below)
};

enum class Availability : uint8_t {
    Available = 0,
    NotSupplied = 1,    // the host did not supply it (null, or past structSize)
    Refused = 2,        // a check failed (bad manifest, hash mismatch, ...)
    Disabled = 3,       // switched off by configuration
    NotImplemented = 4, // outside the MVP cut
};

enum class Capability : uint16_t {
    HostLog = 1,
    HostPostToGameThread = 2,
    HostVfsRead = 3,
    HostGameSymbols = 4,
    Manifest = 16,      // a schema-v2 manifest loaded and every site verified
    Hooks = 17,         // hooks may be installed (needs Manifest)
    ImageHash = 18,     // host supplied an imageHash
    GameThread = 32,    // the game thread is known (latched on first callback)
    UiThread = 33,      // the UI thread is known
    // 256.. reserved for per-area host backends (S1B, additive).
};

// Strings the core copied out of ol_host_attach_info at attach. The views
// point into core-owned storage that lives for the whole session. An absent
// optional string is an empty view.
struct AttachSnapshot {
    uint32_t interfaceVersion = 0;
    uint32_t hostInfoSize = 0;     // the host's ol_host_attach_info::structSize
    uint32_t hostServicesSize = 0; // the host's ol_host_services::structSize
    uintptr_t moduleBase = 0;
    size_t moduleSize = 0;
    std::string_view imageKey;
    std::string_view imageHash; // empty or 64 lowercase hex digits
    std::string_view manifestPath;
    std::string_view configPath;
    std::string_view pluginDir;
};

// The host services as one interface. Implemented by M-L1 over the
// structSize-checked snapshot (attach_contract.h snapshotServices). Each call
// is safe whether or not the host supplied the service.
class HostServices {
public:
    static constexpr ComponentId kComponentId = ComponentId::HostServices;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~HostServices() = default;

    [[nodiscard]] virtual const AttachSnapshot& attach() const noexcept = 0;

    [[nodiscard]] virtual bool hasLogSink() const noexcept = 0;
    [[nodiscard]] virtual bool hasPostToGameThread() const noexcept = 0;
    [[nodiscard]] virtual bool hasVfsRead() const noexcept = 0;
    [[nodiscard]] virtual bool hasGameSymbols() const noexcept = 0;

    // To the host's log sink, else stderr. Never fails.
    virtual void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept = 0;
    // OL_ERR_UNAVAILABLE when the host has no such service.
    virtual int32_t postToGameThread(ol_task_fn task, void* taskContext) noexcept = 0;
    // OL_ERR_UNAVAILABLE when the host has no VFS; else the host's answer.
    virtual int32_t vfsRead(const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead) noexcept = 0;
    // An ol_symbol_status_t: OL_SYM_NOT_FOUND when the host has no resolver, else the host's answer.
    virtual int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept = 0;
};

// The game events of ol_core_callbacks. A true result consumes the event; the defaults ignore everything.
class GameEventSink {
public:
    static constexpr ComponentId kComponentId = ComponentId::GameEvents;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~GameEventSink() = default;

    virtual void onOverlayFrame() noexcept {}
    virtual bool onKeyEvent(uint32_t /*virtualKey*/, bool /*down*/) noexcept { return false; }
    virtual bool onUiMessage(void* /*nativeMessage*/) noexcept { return false; }
    virtual bool onItemGridEvent(const ol_item_grid_event& /*event*/) noexcept { return false; }
    virtual void onPluginPacket(uint32_t /*clientId*/, const uint8_t* /*packet*/, size_t /*size*/) noexcept {}
    virtual void* onSavedPageLoadBegin(void* /*game*/, void* /*player*/) noexcept { return nullptr; }
    virtual int32_t onSavedPagePlace(void* /*token*/, void* /*game*/, void* /*player*/, void** /*item*/, void** /*parentSlot*/) noexcept { return 0; }
    virtual int32_t onSavedPageLoadEnd(void* /*token*/, int32_t /*loadSucceeded*/) noexcept { return 0; }
    virtual int32_t onNativePageGridDimensions(uint32_t* /*width*/, uint32_t* /*height*/) noexcept { return 0; }
};

template <class T>
concept RegistryInterface = requires {
    { T::kComponentId } -> std::convertible_to<ComponentId>;
    { T::kInterfaceVersion } -> std::convertible_to<uint32_t>;
};

class Registry {
public:
    virtual ~Registry() = default;

    // False when `id` is already published or iface is null.
    virtual bool publish(ComponentId id, uint32_t version, void* iface) noexcept = 0;
    [[nodiscard]] virtual void* find(ComponentId id, uint32_t minVersion) const noexcept = 0;
    virtual void withdraw(ComponentId id) noexcept = 0;

    // `detail` must be a string literal or otherwise live for the session.
    virtual void setCapability(Capability capability, Availability availability, const char* detail) noexcept = 0;
    [[nodiscard]] virtual Availability capability(Capability capability) const noexcept = 0;
    [[nodiscard]] virtual const char* capabilityDetail(Capability capability) const noexcept = 0;

    template <RegistryInterface T>
    bool publishAs(T& impl) noexcept {
        return publish(T::kComponentId, T::kInterfaceVersion, static_cast<void*>(&impl));
    }

    template <RegistryInterface T>
    [[nodiscard]] T* findAs() const noexcept {
        return static_cast<T*>(find(T::kComponentId, T::kInterfaceVersion));
    }
};

[[nodiscard]] constexpr std::string_view availabilityName(Availability a) noexcept {
    switch (a) {
        case Availability::Available: return "available";
        case Availability::NotSupplied: return "not-supplied";
        case Availability::Refused: return "refused";
        case Availability::Disabled: return "disabled";
        case Availability::NotImplemented: return "not-implemented";
    }
    return "unknown";
}

} // namespace openloader::internal
