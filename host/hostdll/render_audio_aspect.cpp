// RC-03 setAspect on d2r-91923-clean: four function-entry hooks swap the game's 19:9 HD limit for the effective aspect.

#include "render_audio_aspect.hpp"

#include "host_internal.hpp"

#include "openloader/patching/patching.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <bit>
#include <cstring>
#include <mutex>

#pragma intrinsic(_ReturnAddress)

namespace olp::host {
namespace {

using PackedPointFn = uint64_t (*)(uint64_t point);
using PackedSizeFn = uint64_t (*)();
using DrawRectFn = void (*)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, const float* rgba, int32_t flag);
using UiRootFn = void (*)(void* ui);
using UiSetWidthFn = void (*)(void* ui, int32_t width);
using UiSetPositionFn = void (*)(void* ui, const int32_t* xy);
using GameBoolFn = bool (*)();
using VignetteSetupFn = void (*)(void* ctx, void* pass, void* list);

constexpr uint32_t kActiveBit = 0x80000000u;
constexpr uint32_t kCallRel32Size = 5;
constexpr uint32_t kVignetteConstantSize = 16;
constexpr size_t kSnapshotSize = 16;
constexpr ULONGLONG kDrainTimeoutMs = 2000;

enum HookKind : uint32_t { kMouseClamp, kDrawRect, kUiUpdateResolution, kVignetteSetup, kHookCount };

struct HookSite {
    const char* name;
    uint8_t* target = nullptr;
    uint8_t* retainedTarget = nullptr;  // target whose trampoline is retained in core/patching until process exit
    void* original = nullptr;           // written before Enable and never nulled, so late-resuming detours stay safe
    uint8_t snapshot[kSnapshotSize]{};
    bool installed = false;
};

struct GameSites {
    PackedSizeFn windowSize = nullptr;
    PackedSizeFn mouseViewport = nullptr;
    GameBoolFn isHdMode = nullptr;
    GameBoolFn uiHdSetting = nullptr;
    GameBoolFn uiCompactLayout = nullptr;
    GameBoolFn uiCompactSuppressed = nullptr;
    UiSetWidthFn uiSetWidth = nullptr;
    UiSetPositionFn uiSetPosition = nullptr;
    void* const* rootUi = nullptr;
    void* const* renderer = nullptr;
    const uint8_t* sidebarLeftReturn = nullptr;
    const uint8_t* sidebarRightReturn = nullptr;
    ptrdiff_t uiHdFlag = 0, uiPosition = 0, uiWidth = 0, uiScale = 0, uiScreenWidth = 0;
    ptrdiff_t renderWidth = 0, renderHeight = 0, vignetteDirty = 0;
    ptrdiff_t ctxRenderer = 0, passAllocator = 0, allocatorPage = 0, pageUsed = 0, pageCpuBase = 0;
};

struct CoreHooks {
    const ol_render_audio_core_hooks* hooks = nullptr;
    void* context = nullptr;
};

std::mutex g_mutex;  // prepare, install, remove, verify, bindCore and setAspect
GameSites g_sites;
HookSite g_hooks[kHookCount] = {{"mouse_clamp"}, {"draw_rect"}, {"ui_update_resolution"}, {"vignette_setup"}};
CoreHooks g_core;
std::atomic<bool> g_available{false};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_installFailed{false};
std::atomic<bool> g_shuttingDown{false};
std::atomic<bool> g_vignetteMismatchLogged{false};
// High word: the aspect's float bits; low word: kActiveBit | OL_ASPECT_PILLARBOX.
std::atomic<uint64_t> g_state{0};
// Bumped after every g_state change; the UI root and the vignette record the generation they last re-baked.
std::atomic<uint64_t> g_aspectGen{0};
std::atomic<uint64_t> g_appliedUiGen{0};
std::atomic<uint64_t> g_appliedVignetteGen{0};
// Threads inside a detour or pollAspectRefresh; waited on during teardown while trampolines remain retained until exit.
std::atomic<uint32_t> g_inFlightDetours{0};

struct InFlight {
    InFlight() noexcept { g_inFlightDetours.fetch_add(1); }
    ~InFlight() { g_inFlightDetours.fetch_sub(1); }
    InFlight(const InFlight&) = delete;
    InFlight& operator=(const InFlight&) = delete;
};

template <typename T>
T& at(void* object, ptrdiff_t offset) noexcept {
    return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + offset);
}

int32_t lowWord(uint64_t packed) noexcept { return static_cast<int32_t>(static_cast<uint32_t>(packed)); }
int32_t highWord(uint64_t packed) noexcept { return static_cast<int32_t>(static_cast<uint32_t>(packed >> 32)); }
uint64_t packWords(int32_t low, int32_t high) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(high)) << 32) | static_cast<uint32_t>(low);
}
// The game multiplies in 32 bits.
int32_t mul32(int32_t a, int32_t b) noexcept {
    return static_cast<int32_t>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b));
}

uint64_t packState(const EffectiveAspect& a) noexcept {
    if (!a.active) return 0;
    return (static_cast<uint64_t>(std::bit_cast<uint32_t>(a.aspect)) << 32) | kActiveBit |
           (a.pillarbox ? OL_ASPECT_PILLARBOX : 0u);
}

EffectiveAspect unpackState(uint64_t packed) noexcept {
    EffectiveAspect a;
    if (!(packed & kActiveBit)) return a;
    a.active = true;
    a.aspect = std::bit_cast<float>(static_cast<uint32_t>(packed >> 32));
    a.pillarbox = (packed & OL_ASPECT_PILLARBOX) != 0;
    return a;
}

void resetSessionLocked() noexcept {
    bool active = false;
    for (HookSite& h : g_hooks) {
        // Keep retainedTarget and original intact until process exit so a thread preempted in a detour prologue
        // before incrementing g_inFlightDetours can still call through its disabled trampoline safely.
        if (h.installed) {
            active = true;
            continue;
        }
        h.target = nullptr;
        std::memset(h.snapshot, 0, sizeof h.snapshot);
    }
    if (!active && g_inFlightDetours.load(std::memory_order_acquire) == 0) g_sites = {};
    g_core = {};
    g_available.store(false, std::memory_order_release);
    g_installed.store(false, std::memory_order_release);
    g_installFailed.store(false, std::memory_order_release);
    g_vignetteMismatchLogged.store(false, std::memory_order_relaxed);
    g_state.store(0, std::memory_order_release);
    g_aspectGen.store(0, std::memory_order_release);
    g_appliedUiGen.store(0, std::memory_order_release);
    g_appliedVignetteGen.store(0, std::memory_order_release);
}

// Best-effort wait for already-counted calls to exit. Correctness does not depend on this proving pre-counter
// quiescence because disabled trampolines and HookSite::original are retained until process termination.
bool drainDetours() noexcept {
    const ULONGLONG start = GetTickCount64();
    for (uint32_t pass = 0;; ++pass) {
        if (g_inFlightDetours.load(std::memory_order_acquire) == 0) return true;
        if (GetTickCount64() - start >= kDrainTimeoutMs) return false;
        if (pass < 64) SwitchToThread();
        else Sleep(1);
    }
}

// Restores every installed entry via DisableHostInlineHook and waits for counted calls; trampolines and
// HookSite::original stay allocated and non-null until process exit so late-resuming threads never fault.
void teardownHooksLocked(uint32_t count) noexcept {
    for (uint32_t k = count; k-- > 0;) {
        HookSite& h = g_hooks[k];
        if (!h.installed) continue;
        const int rc = openloader::patching::DisableHostInlineHook(h.target);
        if (rc == 0) h.installed = false;
        else logf(OL_LOG_ERROR, "OLP-ASPECT %s hook not disabled (status %d); it stays on its trampoline", h.name, rc);
    }
    if (!drainDetours()) {
        logf(OL_LOG_WARN, "OLP-ASPECT a detour is still running after %llu ms; trampolines remain retained",
             static_cast<unsigned long long>(kDrainTimeoutMs));
    }
}

bool hookActive(EffectiveAspect& a) noexcept {
    a = currentAspect();
    return a.active && !g_shuttingDown.load();
}

// ---- detours ---------------------------------------------------------------------

uint64_t mouseClampDetour(uint64_t point) noexcept {
    const InFlight inFlight;
    const auto original = reinterpret_cast<PackedPointFn>(g_hooks[kMouseClamp].original);
    EffectiveAspect a;
    if (!hookActive(a) || !g_sites.isHdMode()) return original(point);
    // The game's HD path, with the effective aspect in place of 19/9.
    const uint64_t window = g_sites.windowSize();
    const uint64_t viewport = g_sites.mouseViewport();
    const int32_t winW = lowWord(window), winH = highWord(window);
    const int32_t viewW = lowWord(viewport), viewH = highWord(viewport);
    int32_t x = 0, y = 0;
    if (viewW != 0 && viewH != 0) {
        x = mul32(winW, lowWord(point) - (winW - viewW) / 2) / viewW;
        y = mul32(winH, highWord(point) - (winH - viewH) / 2) / viewH;
    }
    const MouseClampBounds bounds = mouseClampBounds(winW, winH, a.aspect);
    if (x < bounds.minX) x = bounds.minX;
    else if (bounds.maxX < x) x = bounds.maxX;
    return packWords(x, y);
}

void drawRectDetour(int32_t x0, int32_t y0, int32_t x1, int32_t y1, const float* rgba, int32_t flag) noexcept {
    const InFlight inFlight;
    const auto original = reinterpret_cast<DrawRectFn>(g_hooks[kDrawRect].original);
    EffectiveAspect a;
    if (hookActive(a)) {
        const auto* ret = static_cast<const uint8_t*>(_ReturnAddress());
        const bool left = ret == g_sites.sidebarLeftReturn;
        if ((left || ret == g_sites.sidebarRightReturn) && g_sites.isHdMode()) {
            const uint64_t window = g_sites.windowSize();
            const int32_t winW = lowWord(window), winH = highWord(window);
            const int32_t bar = sidebarWidth(winW, winH, a.aspect);
            if (bar <= 0) return;
            if (left) original(0, 0, bar, winH, rgba, flag);
            else original(winW - bar, 0, winW, winH, rgba, flag);
            return;
        }
    }
    original(x0, y0, x1, y1, rgba, flag);
}

void applyUiAspect(void* ui) noexcept {
    EffectiveAspect a;
    if (!hookActive(a) || at<uint8_t>(ui, g_sites.uiHdFlag) == 0) return;
    // The game's compact 4:3 layout keeps its own width.
    if (!g_sites.uiHdSetting() && g_sites.uiCompactLayout() && !g_sites.uiCompactSuppressed()) return;
    const float scale = at<float>(ui, g_sites.uiScale);
    if (!(scale > 0.0f)) return;
    const int32_t screenW = at<int32_t>(ui, g_sites.uiScreenWidth);
    const int32_t* position = &at<int32_t>(ui, g_sites.uiPosition);
    const int32_t width = at<int32_t>(ui, g_sites.uiWidth);
    const UiRootLayout stock = uiRootLayout(0, screenW, scale, kStockAspect, false);
    if (stock.width != width) return;
    const UiRootLayout want = uiRootLayout(position[0] - stock.posX, screenW, scale, a.aspect, a.pillarbox);
    if (want.width == width) return;
    const int32_t xy[2] = {want.posX, position[1]};
    g_sites.uiSetWidth(ui, want.width);
    g_sites.uiSetPosition(ui, xy);
}

void uiUpdateResolutionDetour(void* ui) noexcept {
    const InFlight inFlight;
    const uint64_t gen = g_aspectGen.load(std::memory_order_acquire);
    reinterpret_cast<UiRootFn>(g_hooks[kUiUpdateResolution].original)(ui);
    if (!ui) return;
    applyUiAspect(ui);
    g_appliedUiGen.store(gen, std::memory_order_release);
}

void applyVignetteAspect(void* ctx, void* pass) noexcept {
    EffectiveAspect a;
    if (!hookActive(a) || !g_sites.isHdMode()) return;
    void* renderer = at<void*>(ctx, g_sites.ctxRenderer);
    void* allocator = at<void*>(pass, g_sites.passAllocator);
    void* page = allocator ? at<void*>(allocator, g_sites.allocatorPage) : nullptr;
    if (!renderer || !page) return;
    const uint32_t used = at<uint32_t>(page, g_sites.pageUsed);
    auto* cpu = at<uint8_t*>(page, g_sites.pageCpuBase);
    if (!cpu || used < kVignetteConstantSize) return;
    // The constant the game just allocated last on this page; rewritten only when it holds what the game wrote.
    auto* constant = reinterpret_cast<float*>(cpu + used - kVignetteConstantSize);
    const float renderW = static_cast<float>(static_cast<uint64_t>(at<uint32_t>(renderer, g_sites.renderWidth)));
    const float renderH = static_cast<float>(static_cast<uint64_t>(at<uint32_t>(renderer, g_sites.renderHeight)));
    if (std::bit_cast<uint32_t>(constant[0]) != std::bit_cast<uint32_t>(renderW) ||
        std::bit_cast<uint32_t>(constant[1]) != std::bit_cast<uint32_t>(renderH) ||
        std::bit_cast<uint32_t>(constant[2]) != std::bit_cast<uint32_t>(kStockAspect)) {
        if (!g_vignetteMismatchLogged.exchange(true))
            logf(OL_LOG_WARN, "OLP-ASPECT vignette constant not found after the setup; the vignette keeps 19:9");
        return;
    }
    constant[2] = a.aspect;
}

// The game clears the dirty byte after this returns, so a change that lands mid-setup is re-marked by the next poll.
void vignetteSetupDetour(void* ctx, void* pass, void* list) noexcept {
    const InFlight inFlight;
    const uint64_t gen = g_aspectGen.load(std::memory_order_acquire);
    reinterpret_cast<VignetteSetupFn>(g_hooks[kVignetteSetup].original)(ctx, pass, list);
    if (!ctx || !pass) return;
    applyVignetteAspect(ctx, pass);
    g_appliedVignetteGen.store(gen, std::memory_order_release);
}

void* detourFor(uint32_t kind) noexcept {
    switch (kind) {
    case kMouseClamp: return reinterpret_cast<void*>(&mouseClampDetour);
    case kDrawRect: return reinterpret_cast<void*>(&drawRectDetour);
    case kUiUpdateResolution: return reinterpret_cast<void*>(&uiUpdateResolutionDetour);
    default: return reinterpret_cast<void*>(&vignetteSetupDetour);
    }
}

// ---- backend table ---------------------------------------------------------------

int32_t OL_CALL beBindCore(const ol_render_audio_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (!hooks) return OL_ERR_INVALID_ARG;
    if (hooks->structSize < OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    std::lock_guard lock(g_mutex);
    g_core = {hooks, coreContext};
    return OL_OK;
}

int32_t OL_CALL beSetAspect(const ol_aspect_override* aspect, void*) noexcept {
    const int32_t rc = validateAspectOverride(aspect);
    if (rc != OL_OK) return rc;
    const EffectiveAspect want = effectiveAspect(aspect);
    CoreHooks notify;
    {
        std::lock_guard lock(g_mutex);
        if (g_shuttingDown.load() || g_installFailed.load(std::memory_order_acquire))
            return want.active ? OL_ERR_UNAVAILABLE : OL_OK;
        const uint64_t packed = packState(want);
        if (g_state.exchange(packed, std::memory_order_acq_rel) == packed) return OL_OK;
        // The UI thread's pollAspectRefresh asks the game to re-bake; nothing here writes game memory.
        g_aspectGen.fetch_add(1, std::memory_order_acq_rel);
        notify = g_core;
    }
    // Outside the lock: the core posts an event that a plugin may answer with another aspect.
    if (notify.hooks && OL_STRUCT_HAS_FIELD(notify.hooks, ol_render_audio_core_hooks, renderModeChanged) &&
        notify.hooks->renderModeChanged)
        notify.hooks->renderModeChanged(notify.context);
    return OL_OK;
}

constexpr ol_render_audio_backend kBackend = {
    .structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE,
    .bindCore = &beBindCore,
    .setAspect = &beSetAspect,
};

// ---- binding resolution ----------------------------------------------------------

class Resolver {
public:
    Resolver(const olp_bindings_t* table, uint8_t* base, size_t size) : table_(table), base_(base), size_(size) {}

    uint8_t* fn(const char* name) noexcept {
        const olp_binding_info_t* b = find(name, OL_CR_BIND_FN, OLP_SOURCE_RVA);
        return b && b->number && b->number + kSnapshotSize <= size_ ? base_ + b->number : fail(name);
    }
    void* const* var(const char* name) noexcept {
        const olp_binding_info_t* b = find(name, OL_CR_BIND_VAR, OLP_SOURCE_RVA);
        if (!b || !b->number || b->number + sizeof(void*) > size_) return reinterpret_cast<void* const*>(fail(name));
        return reinterpret_cast<void* const*>(base_ + b->number);
    }
    ptrdiff_t field(const char* name) noexcept {
        const olp_binding_info_t* b = find(name, OL_CR_BIND_FIELD, OLP_SOURCE_VALUE);
        const auto offset = b ? static_cast<int64_t>(b->number) : -1;
        if (offset < 0 || offset > INT32_MAX) {
            fail(name);
            return 0;
        }
        return static_cast<ptrdiff_t>(offset);
    }
    const uint8_t* returnSite(const char* name, const uint8_t* callee) noexcept {
        const olp_binding_info_t* b = find(name, OL_CR_BIND_CONST, OLP_SOURCE_VALUE);
        if (!b || b->number < kCallRel32Size || b->number > size_) return fail(name);
        const uint8_t* call = base_ + b->number - kCallRel32Size;
        int32_t rel = 0;
        std::memcpy(&rel, call + 1, sizeof rel);
        // The return address must follow a direct call to the hooked function.
        if (call[0] != 0xE8 || base_ + b->number + rel != callee) return fail(name);
        return base_ + b->number;
    }
    const char* missing() const noexcept { return missing_; }

private:
    const olp_binding_info_t* find(const char* name, ol_cr_binding_kind_t kind, olp_source_t source) noexcept {
        for (size_t i = 0; i < olp_bindings_count(table_); ++i) {
            if (!olp_bindings_at(table_, i, &info_) || std::strcmp(info_.name, name) != 0) continue;
            return info_.kind == kind && info_.source == source ? &info_ : nullptr;
        }
        return nullptr;
    }
    uint8_t* fail(const char* name) noexcept {
        if (!missing_) missing_ = name;
        return nullptr;
    }

    const olp_bindings_t* table_;
    uint8_t* base_;
    size_t size_;
    olp_binding_info_t info_{};
    const char* missing_ = nullptr;
};

}  // namespace

// ---- pure math -------------------------------------------------------------------

int32_t validateAspectOverride(const ol_aspect_override* aspect) noexcept {
    if (!aspect) return OL_OK;
    if (aspect->structSize < OL_ASPECT_OVERRIDE_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (aspect->reserved != 0 || (aspect->flags & ~OL_ASPECT_PILLARBOX) != 0) return OL_ERR_INVALID_ARG;
    if ((aspect->numerator == 0) != (aspect->denominator == 0)) return OL_ERR_INVALID_ARG;
    if (aspect->numerator != 0) {
        const double ratio = static_cast<double>(aspect->numerator) / static_cast<double>(aspect->denominator);
        if (ratio < 0.25 || ratio > 8.0) return OL_ERR_INVALID_ARG;
    }
    return OL_OK;
}

EffectiveAspect effectiveAspect(const ol_aspect_override* aspect) noexcept {
    EffectiveAspect a;
    if (!aspect || aspect->numerator == 0 || aspect->denominator == 0) return a;
    a.active = true;
    a.aspect = static_cast<float>(aspect->numerator) / static_cast<float>(aspect->denominator);
    a.pillarbox = (aspect->flags & OL_ASPECT_PILLARBOX) != 0;
    return a;
}

MouseClampBounds mouseClampBounds(int32_t winW, int32_t winH, float aspect) noexcept {
    const float span = static_cast<float>(winH) * aspect;
    const float left = (static_cast<float>(winW) - span) * 0.5f;
    return {static_cast<int32_t>(left), static_cast<int32_t>(left + span)};
}

int32_t sidebarWidth(int32_t winW, int32_t winH, float aspect) noexcept {
    return (winW - static_cast<int32_t>(static_cast<float>(winH) * aspect)) / 2;
}

UiRootLayout uiRootLayout(int32_t safeX, int32_t screenW, float scale, float aspect, bool pillarbox) noexcept {
    UiRootLayout out;
    out.logicalWidth = static_cast<int32_t>(static_cast<float>(screenW) / scale + 0.5f);
    const auto capFor = [](float a) {
        return static_cast<int32_t>(static_cast<float>(kUiLogicalHeight) * a + 0.5f);
    };
    int32_t cap = capFor(aspect);
    if (pillarbox && cap > capFor(kStockAspect)) cap = capFor(kStockAspect);
    out.width = out.logicalWidth > cap ? cap : out.logicalWidth;
    out.posX = safeX - static_cast<int32_t>(static_cast<float>(out.logicalWidth - out.width) * scale * -0.5f);
    return out;
}

// ---- lifecycle -------------------------------------------------------------------

void prepareAspectHooks(const olp_bindings_t* table, uint8_t* base, size_t imageSize) noexcept {
    std::lock_guard lock(g_mutex);
    resetSessionLocked();
    g_shuttingDown.store(false, std::memory_order_release);
    if (!table || !base || imageSize == 0) return;
    Resolver r(table, base, imageSize);
    uint8_t* targets[kHookCount] = {r.fn("host.render_audio.mouse_clamp"), r.fn("host.render_audio.draw_rect"),
                                    r.fn("host.render_audio.ui_update_resolution"),
                                    r.fn("host.render_audio.vignette_setup")};
    GameSites s;
    s.windowSize = reinterpret_cast<PackedSizeFn>(r.fn("host.render_audio.window_size"));
    s.mouseViewport = reinterpret_cast<PackedSizeFn>(r.fn("host.render_audio.mouse_viewport"));
    s.isHdMode = reinterpret_cast<GameBoolFn>(r.fn("game.fn.ui_show_modifier_hints"));
    s.uiHdSetting = reinterpret_cast<GameBoolFn>(r.fn("host.render_audio.ui_hd_setting"));
    s.uiCompactLayout = reinterpret_cast<GameBoolFn>(r.fn("host.render_audio.ui_compact_layout"));
    s.uiCompactSuppressed = reinterpret_cast<GameBoolFn>(r.fn("host.render_audio.ui_compact_suppressed"));
    s.uiSetWidth = reinterpret_cast<UiSetWidthFn>(r.fn("host.render_audio.ui_set_width"));
    s.uiSetPosition = reinterpret_cast<UiSetPositionFn>(r.fn("host.render_audio.ui_set_position"));
    s.rootUi = r.var("game.var.root_ui");
    s.renderer = r.var("host.render_audio.renderer");
    s.uiHdFlag = r.field("host.render_audio.ui.hd_flag");
    s.uiPosition = r.field("host.render_audio.ui.position");
    s.uiWidth = r.field("host.render_audio.ui.width");
    s.uiScale = r.field("host.render_audio.ui.scale");
    s.uiScreenWidth = r.field("host.render_audio.ui.screen_width");
    s.renderWidth = r.field("host.render_audio.renderer.render_width");
    s.renderHeight = r.field("host.render_audio.renderer.render_height");
    s.vignetteDirty = r.field("host.render_audio.renderer.vignette_dirty");
    s.ctxRenderer = r.field("host.render_audio.vignette.ctx_renderer");
    s.passAllocator = r.field("host.render_audio.vignette.pass_allocator");
    s.allocatorPage = r.field("host.render_audio.vignette.allocator_page");
    s.pageUsed = r.field("host.render_audio.vignette.page_used");
    s.pageCpuBase = r.field("host.render_audio.vignette.page_cpu_base");
    if (targets[kDrawRect]) {
        s.sidebarLeftReturn = r.returnSite("host.render_audio.sidebar_left_return", targets[kDrawRect]);
        s.sidebarRightReturn = r.returnSite("host.render_audio.sidebar_right_return", targets[kDrawRect]);
    }
    if (r.missing()) {
        logf(OL_LOG_INFO, "OLP-ASPECT setAspect unavailable: %s is not a usable binding", r.missing());
        return;
    }
    g_sites = s;
    for (uint32_t k = 0; k < kHookCount; ++k) {
        g_hooks[k].target = targets[k];
        std::memcpy(g_hooks[k].snapshot, targets[k], kSnapshotSize);
    }
    g_available.store(true, std::memory_order_release);
}

bool installAspectHooks() noexcept {
    CoreHooks notify;
    {
        std::lock_guard lock(g_mutex);
        if (!g_available.load(std::memory_order_acquire) || g_shuttingDown.load()) return false;
        if (g_installed.load(std::memory_order_acquire)) return true;
        if (g_installFailed.load(std::memory_order_acquire)) return false;
        uint32_t k = 0;
        for (; k < kHookCount; ++k) {
            HookSite& h = g_hooks[k];
            int rc = 0;
            if (h.retainedTarget == h.target && h.original != nullptr) {
                rc = openloader::patching::EnableHostInlineHook(h.target);
            } else {
                // InstallHostInlineHook writes *original in hooks::Create before hooks::Enable patches the entry.
                rc = openloader::patching::InstallHostInlineHook(h.target, detourFor(k), &h.original);
                if (rc == 0) h.retainedTarget = h.target;
            }
            if (rc != 0) {
                logf(OL_LOG_ERROR, "OLP-ASPECT %s hook failed (status %d); setAspect stays on stock", h.name, rc);
                break;
            }
            h.installed = true;
        }
        if (k == kHookCount) {
            g_installed.store(true, std::memory_order_release);
            logf(OL_LOG_INFO, "OLP-ASPECT hooks installed: mouse_clamp draw_rect ui_update_resolution vignette_setup");
            return true;
        }
        g_installFailed.store(true, std::memory_order_release);
        teardownHooksLocked(k);
        if (g_state.exchange(0, std::memory_order_acq_rel) == 0) return false;
        g_aspectGen.fetch_add(1, std::memory_order_acq_rel);
        notify = g_core;
    }
    // An aspect accepted before the install is dropped; the core learns that the render mode changed.
    if (notify.hooks && OL_STRUCT_HAS_FIELD(notify.hooks, ol_render_audio_core_hooks, renderModeChanged) &&
        notify.hooks->renderModeChanged)
        notify.hooks->renderModeChanged(notify.context);
    return false;
}

void removeAspectHooks() noexcept {
    std::lock_guard lock(g_mutex);
    g_shuttingDown.store(true);
    g_state.store(0, std::memory_order_release);
    teardownHooksLocked(kHookCount);
    g_installed.store(false, std::memory_order_release);
}

void pollAspectRefresh() noexcept {
    const InFlight inFlight;
    if (!g_installed.load(std::memory_order_acquire) || g_shuttingDown.load()) return;
    const uint64_t gen = g_aspectGen.load(std::memory_order_acquire);
    if (g_appliedUiGen.load(std::memory_order_acquire) != gen)
        if (void* ui = *g_sites.rootUi) at<int32_t>(ui, g_sites.uiScreenWidth) = 0;
    if (g_appliedVignetteGen.load(std::memory_order_acquire) != gen)
        if (void* renderer = *g_sites.renderer) at<uint8_t>(renderer, g_sites.vignetteDirty) = 1;
}

void verifyAspectSites(uint32_t& checked, uint32_t& restored) noexcept {
    std::lock_guard lock(g_mutex);
    for (const HookSite& h : g_hooks) {
        if (!h.target) continue;
        ++checked;
        if (std::memcmp(h.snapshot, h.target, kSnapshotSize) == 0) ++restored;
        else logf(OL_LOG_ERROR, "site host.render_audio.%s differs from its pre-attach bytes after detach", h.name);
    }
    resetSessionLocked();
}

const ol_render_audio_backend* renderAudioAspectBackend() noexcept {
    return g_available.load(std::memory_order_acquire) ? &kBackend : nullptr;
}

EffectiveAspect currentAspect() noexcept {
    return unpackState(g_state.load(std::memory_order_acquire));
}

uint64_t invokeMouseClampDetourForTest(uint64_t point) noexcept {
    return mouseClampDetour(point);
}

}  // namespace olp::host
