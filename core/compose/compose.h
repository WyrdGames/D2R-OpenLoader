#pragma once

// How OpenLoaderCore.dll is composed from the MVP lanes (wired at M-MERGE).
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
//   3. compose steps in kComposeOrder: Boot, Runtime, Host, Compat. A step
//      that fails makes the attach fail: already composed lanes decompose in
//      reverse, the session is destroyed, OL_ERR_INTERNAL is returned.
//   4. ManifestStore::load (Runtime). Refusal is logged and the session goes
//      on without hooks (Capability::Hooks = Refused).
//   5. Attach-time hooks (Boot requests them through HookService while the
//      attach-time phase is open).
//   6. Plugin discovery and load (Host, with Compat for ABI 4/5 plugins).
//   7. Ready line [SP-01]; writeCallbacks; return OL_OK.
// Any C++ exception in 2..7 is caught in the attach entry and handled like a
// failed compose step (OL_ERR_INTERNAL, state fully rolled back).
//
// Detach (ol_host_detach), in this order:
//   1. If onShutdown was not called yet, run its work now.
//   2. Plugins unload in reverse load order (Host): for each owner,
//      ThreadQueues::cancelOwner, HookService::removeOwner, unload export.
//   3. ThreadQueues::shutdown; attach-time hooks removed.
//   4. decompose steps in reverse kComposeOrder; Registry destroyed.
//   5. No host service is called after this point. Return OL_OK.
//
// Callback dispatch (the functions in ol_core_callbacks, owned by M-L1):
//   onFrame:     enterCallback(Game) (skip on Mismatch), drain(Game), then
//                frame listeners.
//   onUiFrame:   enterCallback(Ui), drain(Ui), then UI listeners.
//   onGameCreate / onGameDestroy: enterCallback(Game), lifecycle events.
//   onShutdown:  stop accepting plugin posts, signal workers, run once.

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

// One pair per lane, defined in that lane's directory. Declared here so the
// attach entry can reference them; until M-MERGE links all four, only a TU
// that names them needs them.
int32_t composeBoot(ComposeContext& context) noexcept;
void decomposeBoot(ComposeContext& context) noexcept;
int32_t composeRuntime(ComposeContext& context) noexcept;
void decomposeRuntime(ComposeContext& context) noexcept;
int32_t composeHost(ComposeContext& context) noexcept;
void decomposeHost(ComposeContext& context) noexcept;
int32_t composeCompat(ComposeContext& context) noexcept;
void decomposeCompat(ComposeContext& context) noexcept;

struct ComposeStep {
    Lane lane;
    const char* name;
    ComposeFn compose;
    DecomposeFn decompose;
};

// The fixed order. Decompose runs it backwards.
inline constexpr ComposeStep kComposeOrder[] = {
    {Lane::Boot, "boot", &composeBoot, &decomposeBoot},
    {Lane::Runtime, "runtime", &composeRuntime, &decomposeRuntime},
    {Lane::Host, "host", &composeHost, &decomposeHost},
    {Lane::Compat, "compat", &composeCompat, &decomposeCompat},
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
    }
    return Lane::Boot;
}

} // namespace openloader::compose
