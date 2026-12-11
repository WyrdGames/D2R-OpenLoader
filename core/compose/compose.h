#pragma once

// How OpenLoaderCore.dll is composed from the MVP lanes (core/compose/CMakeLists.txt).
//
// The DLL has one attach entry (M-L1, core/attach). Everything else joins it
// through this header: each lane implements one compose/decompose pair, which
// publishes its interfaces into the session Registry and withdraws them.
// No lane calls another lane's code except through Registry lookups.
//
// Attach (ol_host_attach), in this order:
//   1. checkAttachInputs (attach_contract.h); on failure: clearCallbacks,
//      return the status. Nothing else has happened.
//   2. Copy the attach strings and snapshotServices into the session; create
//      the Registry; set host capabilities.
//   3. compose steps in kComposeOrder: Boot, Runtime, Host, Compat. Each lane
//      only creates and publishes its own interfaces here. Then link steps in
//      the same order: each lane looks up other lanes' interfaces and
//      registers with them (M-L2 registers tables 10/19 with the
//      ServiceTableRegistrar, M-L3 adds its LifecycleSink to the LifecycleHub
//      and serves the PluginApi patch slots through M-L2's PatchApi).
//      A failing compose or link step makes the attach fail: already composed
//      lanes decompose in reverse, the session is destroyed, OL_ERR_INTERNAL
//      is returned.
//   4. ManifestStore::load (Runtime). Refusal is logged and the session goes
//      on without hooks (Capability::Hooks = Refused).
//   5. Attach-time hooks (Boot requests them through HookService while the
//      attach-time phase is open).
//   6. PluginHost::loadAll (Host; ABI 4/5 plugins bound through CompatAdapter).
//   7. Ready line [SP-01]; PluginHost::attachEnded (OL_PHASE_RUNNING);
//      writeCallbacks; return OL_OK.
// Any C++ exception in 2..7 is caught in the attach entry and handled like a
// failed compose step (OL_ERR_INTERNAL, state fully rolled back).
//
// Detach (ol_host_detach), in this order:
//   1. If onShutdown was not called yet, run its work now.
//   2. PluginHost::unloadAll: reverse load order; for each owner
//      ThreadQueues::cancelOwner, HookService::removeOwner, unload export,
//      CompatAdapter::unbindPlugin.
//   3. ThreadQueues::shutdown; attach-time hooks removed.
//   4. unlink steps, then decompose steps, each in reverse kComposeOrder;
//      Registry destroyed.
//   5. No host service is called after this point. Return OL_OK.
//
// Callback dispatch (the functions in ol_core_callbacks, owned by M-L1):
//   onFrame:     enterCallback(Game) (skip on Mismatch), drain(Game), then
//                every LifecycleSink::onFrame.
//   onUiFrame:   enterCallback(Ui), drain(Ui), then LifecycleSink::onUiFrame.
//   onGameCreate / onGameDestroy: enterCallback(Game), then the sinks.
//   onShutdown:  once; shutdownRequested() becomes true, then every
//                LifecycleSink::onShutdown (workers stop [LH-14]).

#include <openloader_internal/registry.h>

#include <cstdint>

namespace openloader::compose {

enum class Lane : uint8_t {
    Boot = 1,    // M-L1: core/attach, core/boot
    Runtime = 2, // M-L2: core/runtime, core/patching
    Host = 3,    // M-L3: core/host, services/host, services/runtime
    Compat = 7,  // M-L7: compat/abi4, compat/abi5
};

struct ComposeContext {
    internal::Registry& registry;
    const internal::AttachSnapshot& attach;
};

// Returns OL_OK or an ol_status error. Must not throw.
using ComposeFn = int32_t (*)(ComposeContext& context) noexcept;
// Undoes compose. Must not fail and must not throw.
using DecomposeFn = void (*)(ComposeContext& context) noexcept;
// Link: resolve other lanes' interfaces and register with them. Unlink undoes
// it. Same rules as compose/decompose.
using LinkFn = int32_t (*)(ComposeContext& context) noexcept;
using UnlinkFn = void (*)(ComposeContext& context) noexcept;

// One set per lane, defined in that lane's directory; OpenLoaderCore links all four.
int32_t composeBoot(ComposeContext& context) noexcept;
void decomposeBoot(ComposeContext& context) noexcept;
int32_t linkBoot(ComposeContext& context) noexcept;
void unlinkBoot(ComposeContext& context) noexcept;
int32_t composeRuntime(ComposeContext& context) noexcept;
void decomposeRuntime(ComposeContext& context) noexcept;
int32_t linkRuntime(ComposeContext& context) noexcept;
void unlinkRuntime(ComposeContext& context) noexcept;
int32_t composeHost(ComposeContext& context) noexcept;
void decomposeHost(ComposeContext& context) noexcept;
int32_t linkHost(ComposeContext& context) noexcept;
void unlinkHost(ComposeContext& context) noexcept;
int32_t composeCompat(ComposeContext& context) noexcept;
void decomposeCompat(ComposeContext& context) noexcept;
int32_t linkCompat(ComposeContext& context) noexcept;
void unlinkCompat(ComposeContext& context) noexcept;

struct ComposeStep {
    Lane lane;
    const char* name;
    ComposeFn compose;
    DecomposeFn decompose;
    LinkFn link;
    UnlinkFn unlink;
};

// The fixed order. Decompose runs it backwards.
inline constexpr ComposeStep kComposeOrder[] = {
    {Lane::Boot, "boot", &composeBoot, &decomposeBoot, &linkBoot, &unlinkBoot},
    {Lane::Runtime, "runtime", &composeRuntime, &decomposeRuntime, &linkRuntime, &unlinkRuntime},
    {Lane::Host, "host", &composeHost, &decomposeHost, &linkHost, &unlinkHost},
    {Lane::Compat, "compat", &composeCompat, &decomposeCompat, &linkCompat, &unlinkCompat},
};

// Which lane publishes which interface (checked by the seam tests).
[[nodiscard]] constexpr Lane publisherOf(internal::ComponentId id) noexcept {
    switch (id) {
        case internal::ComponentId::HostServices: return Lane::Boot;
        case internal::ComponentId::ThreadQueues: return Lane::Runtime;
        case internal::ComponentId::ManifestStore: return Lane::Runtime;
        case internal::ComponentId::HookService: return Lane::Runtime;
        case internal::ComponentId::ServiceTables: return Lane::Host;
        case internal::ComponentId::CompatAdapter: return Lane::Compat;
        case internal::ComponentId::PluginHost: return Lane::Host;
        case internal::ComponentId::LifecycleHub: return Lane::Boot;
        case internal::ComponentId::ServiceTableRegistrar: return Lane::Host;
        case internal::ComponentId::OwnerResolver: return Lane::Host;
        case internal::ComponentId::PatchApi: return Lane::Runtime;
        case internal::ComponentId::GameEvents: return Lane::Host;
    }
    return Lane::Boot;
}

} // namespace openloader::compose
