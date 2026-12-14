#pragma once

// Plugin host, lifecycle fan-out and owner resolution: the M-L1 <-> M-L3 and
// M-L2 -> M-L3 contracts.
//
//  - LifecycleHub (published by M-L1, Boot): the callback dispatcher in
//    core/attach. After the thread latch and the queue drain (thread_queue.h)
//    it calls every registered LifecycleSink, in registration order, on the
//    thread of the host callback. M-L3 registers its sinks in the link phase
//    (core/compose/compose.h): Lifecycle 1 and Thread 13 events and the worker
//    shutdown signal [LH-14] are driven from here.
//  - PluginHost (published by M-L3, Host): M-L1 calls loadAll in attach step 6
//    and unloadAll in detach step 2.
//  - OwnerResolver (published by M-L3, Host): maps an SDK plugin context to its
//    owner, for M-L2's patching bridge (owner-scoped hooks, Mutation, ...) and
//    M-L7's routing.

#include <openloader_internal/registry.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace openloader::internal {

// Receives the host's core callbacks. All methods are called on the latched
// thread of their callback, never concurrently with each other for one role,
// and never after removeSink returned. Default bodies do nothing.
class LifecycleSink {
public:
    virtual ~LifecycleSink() = default;
    virtual void onFrame(uint64_t frameIndex) noexcept { (void)frameIndex; }
    virtual void onUiFrame(uint64_t frameIndex) noexcept { (void)frameIndex; }
    virtual void onGameCreate(uint32_t sessionId) noexcept { (void)sessionId; }
    virtual void onGameDestroy(uint32_t sessionId) noexcept { (void)sessionId; }
    // Once per session: the host's onShutdown, or detach step 1 when the host
    // never called it. Workers must be told to stop here [LH-14]; after it
    // returns the sink's owner posts no new game-thread tasks.
    virtual void onShutdown() noexcept {}
};

class LifecycleHub {
public:
    static constexpr ComponentId kComponentId = ComponentId::LifecycleHub;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~LifecycleHub() = default;

    // False when the sink is already registered or shutdown has begun.
    virtual bool addSink(LifecycleSink& sink) noexcept = 0;
    // Returns once the sink is not running and will not be called again.
    virtual void removeSink(LifecycleSink& sink) noexcept = 0;
    // True from the start of onShutdown (or detach) until the session ends.
    // Any thread; workers may poll it between units of work.
    [[nodiscard]] virtual bool shutdownRequested() const noexcept = 0;
};

class PluginHost {
public:
    static constexpr ComponentId kComponentId = ComponentId::PluginHost;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~PluginHost() = default;

    // Discovers and loads every plugin under the session's pluginDir in load
    // order. A plugin that fails follows the fault policy [LH-12] and does not
    // fail the attach: OL_OK. OL_ERR_INTERNAL only when the host itself cannot
    // run (the attach entry then rolls the session back).
    virtual int32_t loadAll() noexcept = 0;
    // The attach entry is about to return: the session leaves OL_PHASE_ATTACH.
    virtual void attachEnded() noexcept {}
    // Reverse load order; for each owner: cancel its queued tasks, remove its
    // hooks (waiting for in-flight calls), call its unload export. Idempotent.
    virtual void unloadAll() noexcept = 0;
    [[nodiscard]] virtual size_t loadedCount() const noexcept = 0;
    virtual int32_t readPluginResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
                                       size_t* outBytesRead) noexcept {
        (void)virtualPath;
        (void)buffer;
        (void)bufferCapacity;
        if (outBytesRead != nullptr) {
            *outBytesRead = 0;
        }
        return OL_ERR_UNAVAILABLE;
    }
    // Lock-free; any thread while attached.
    [[nodiscard]] virtual bool isCustomTownLevel(uint32_t /*levelId*/) const noexcept { return false; }
};

struct OwnerRef {
    OwnerToken token = kCoreOwner;
    std::string_view pluginId;   // valid while the owner record lives
    uint32_t abi = 0;
    bool nativeHooks = false;    // the plugin declared native hooks
};

class OwnerResolver {
public:
    static constexpr ComponentId kComponentId = ComponentId::OwnerResolver;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~OwnerResolver() = default;

    // The owner of an SDK plugin context, in any state. False when unknown.
    [[nodiscard]] virtual bool find(const void* pluginContext, OwnerRef& out) const noexcept = 0;
    // Takes a use of a loading or published owner (unloading owners fail);
    // the owner cannot finish unloading until releaseUse(use).
    [[nodiscard]] virtual bool acquireUse(const void* pluginContext, OwnerRef& out, uintptr_t& use) noexcept = 0;
    virtual void releaseUse(uintptr_t use) noexcept = 0;
};

} // namespace openloader::internal
