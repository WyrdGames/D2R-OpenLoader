// PRIVATE. RC-03 setAspect backend: the game's 19:9 HD limit at the mouse clamp, black sidebars, UI root width and vignette.
#pragma once

#include "olp/bindings.h"

#include <openloader/host/backend/render_audio.h>

#include <cstddef>
#include <cstdint>

namespace olp::host {

// The game's own float 19/9 (0x40071c72) and HD UI layout height.
inline constexpr float kStockAspect = 19.0f / 9.0f;
inline constexpr int32_t kUiLogicalHeight = 2160;

struct EffectiveAspect {
    bool active = false;  // false = stock handling
    float aspect = kStockAspect;
    bool pillarbox = false;
};

struct MouseClampBounds {
    int32_t minX = 0;
    int32_t maxX = 0;
};

struct UiRootLayout {
    int32_t logicalWidth = 0;  // window width in UI units
    int32_t width = 0;         // the root's clamped width
    int32_t posX = 0;          // the root's x, centred in the window
};

// ---- pure math, in the game's float and integer order ----------------------

// Null or 0/0 is stock; the caller validated the ratio and flags.
EffectiveAspect effectiveAspect(const ol_aspect_override* aspect) noexcept;
// OL_OK, or OL_ERR_INVALID_ARG / OL_ERR_BAD_STRUCT_SIZE for what setAspect refuses.
int32_t validateAspectOverride(const ol_aspect_override* aspect) noexcept;
MouseClampBounds mouseClampBounds(int32_t winW, int32_t winH, float aspect) noexcept;
// <= 0 means no black bars.
int32_t sidebarWidth(int32_t winW, int32_t winH, float aspect) noexcept;
// safeX is the root x before centring; scale is screen height / kUiLogicalHeight.
UiRootLayout uiRootLayout(int32_t safeX, int32_t screenW, float scale, float aspect, bool pillarbox) noexcept;

// ---- backend and hooks ----------------------------------------------------------

// Resolves the host.render_audio.* sites and snapshots them; unavailable (no snapshots) when any is missing.
void prepareAspectHooks(const olp_bindings_t* table, uint8_t* base, size_t imageSize) noexcept;
// False when unavailable or when a hook failed; after a failure setAspect refuses every non-stock aspect.
bool installAspectHooks() noexcept;
// Restores the entries and waits for counted detours; trampolines and call-through pointers stay retained until exit.
void removeAspectHooks() noexcept;
// UI thread, every UI frame: asks the game to re-bake the UI root and vignette until both saw the latest aspect.
void pollAspectRefresh() noexcept;
// Counts every prepared site, then forgets the session (retaining disabled trampolines for any late-resuming thread).
void verifyAspectSites(uint32_t& checked, uint32_t& restored) noexcept;
// Null when the sites are unavailable.
const ol_render_audio_backend* renderAudioAspectBackend() noexcept;
EffectiveAspect currentAspect() noexcept;
// Test hook: invokes the mouse-clamp detour entry directly (simulates a thread preempted before InFlight++).
uint64_t invokeMouseClampDetourForTest(uint64_t point) noexcept;

}  // namespace olp::host
