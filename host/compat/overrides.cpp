// PRIVATE. Startup-stage and UpdateWidget overrides of the private OpenLoaderCompatCore.dll (TITLE_STARTUP.md).

#include "overrides.hpp"

#include "compat_table.hpp"
#include "olp/compat_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
void* olp_stage_originals[OLP_COMPAT_STAGE_OVERRIDES] = {};
void ol_cr_session_boot_debug_policy(void);
void ol_cr_noname_apply_rotw_legacy_graphics_keybind(void);
void ol_cr_frontend_tick(void* main_menu);
void olp_stage_stub_0(void);
void olp_stage_stub_1(void);
void olp_stage_stub_2(void);
void olp_stage_stub_3(void);
void olp_stage_stub_4(void);
void olp_stage_stub_5(void);
void olp_stage_stub_6(void);
void olp_stage_stub_7(void);
void olp_stage_stub_8(void);
void olp_stage_stub_9(void);
void olp_stage_stub_10(void);
void olp_stage_stub_11(void);
void olp_stage_stub_12(void);
void olp_stage_stub_13(void);
void olp_stage_stub_14(void);
void olp_stage_stub_15(void);
void olp_stage_stub_16(void);
void olp_stage_stub_17(void);
void olp_stage_stub_18(void);
void olp_stage_stub_19(void);
void olp_stage_stub_20(void);
}

namespace olp::compat {
namespace {

struct Stage {
    uint16_t ordinal;
    const char* label;
    void (*stub)(void);
};

// Labels match the public noname group's log_init_stage labels.
constexpr Stage kStages[OLP_COMPAT_STAGE_OVERRIDES] = {
    {100, "MainInit", &olp_stage_stub_0},          {106, "UIExtensions", &olp_stage_stub_1},
    {144, "ConsoleAndPlugins", &olp_stage_stub_2}, {145, "MountArchives", &olp_stage_stub_3},
    {146, "CommonDataOverlay", &olp_stage_stub_4}, {147, "FrontendLaunchTask", &olp_stage_stub_5},
    {148, "PlatformServices", &olp_stage_stub_6},  {149, "NetworkInit", &olp_stage_stub_7},
    {150, "TaskManager", &olp_stage_stub_8},       {151, "JobSystem", &olp_stage_stub_9},
    {152, "HuffmanTables", &olp_stage_stub_10},    {153, "LanguageSettings", &olp_stage_stub_11},
    {154, "StartupAction", &olp_stage_stub_12},    {155, "InputEvents", &olp_stage_stub_13},
    {156, "UISystem", &olp_stage_stub_14},         {157, "SoundTables", &olp_stage_stub_15},
    {158, "UIPanels", &olp_stage_stub_16},         {162, "StringTables", &olp_stage_stub_17},
    {163, "GraphicsContext", &olp_stage_stub_18},  {164, "RenderContext", &olp_stage_stub_19},
    {204, "Shutdown", &olp_stage_stub_20},
};
constexpr uint32_t kMainInitIndex = 0;
constexpr uint32_t kMountArchivesIndex = 3;
static_assert(kStages[kMainInitIndex].ordinal == 100, "MainInit index");
static_assert(kStages[kMountArchivesIndex].ordinal == 145, "MountArchives index");
constexpr uint32_t kCommonDataOverlayIndex = 4;
static_assert(kStages[kCommonDataOverlayIndex].ordinal == 146, "CommonDataOverlay index");
constexpr uint32_t kRenderContextIndex = 19;
static_assert(kStages[kRenderContextIndex].ordinal == 164, "RenderContext index");
constexpr uint16_t kUpdateWidgetOrdinal = 1002;
constexpr uint16_t kKeyDownOrdinal = 159;
constexpr uint16_t kKeyUpOrdinal = 196;
// The game's key message carries the Windows virtual key as its low 16 bits at this offset (build 91923).
constexpr size_t kKeyMessageVirtualKey = 0x10;

using LabelFn = void (*)(const char*);
using UiThreadFn = void (*)(uint32_t);
using UiFrameFn = void (*)(void);
using FocusManagerGetFn = void* (*)(void);
using WidgetUpdateFn = void (*)(void*);
using KeyEventFn = bool (*)(uint32_t, uint32_t);
using KeyDownFn = uint32_t (*)(void*);
using KeyUpFn = intptr_t (*)(void*);

struct State {
    LabelFn stageLog = nullptr;
    LabelFn logInfo = nullptr;
    intptr_t archiveModeOffset = 0;
    int32_t archiveModeTact = 0;
    intptr_t modNameOffset = 0;

    void** panelManager = nullptr;
    void* mainMenuPanelVtable = nullptr;
    intptr_t widgetActive = 0;
    intptr_t widgetChildren = 0;
    intptr_t widgetChildCount = 0;
    size_t updateVslot = 0;
    UiThreadFn setUiThread = nullptr;
    UiFrameFn uiFrame = nullptr;
    FocusManagerGetFn focusManagerGet = nullptr;

    KeyEventFn keyEvent = nullptr;
    KeyDownFn keyDownNext = nullptr;
    KeyUpFn keyUpNext = nullptr;
};
State g;

void setError(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

bool lookup(const ol_cr_bindings_t* b, const char* name, ol_cr_binding_kind_t kind, ol_cr_binding_value_t& out) {
    ol_cr_binding_kind_t k{};
    return ol_cr_bindings_get(b, name, &k, &out) && k == kind;
}

size_t slotIndexFor(uint16_t ordinal) {
    for (size_t i = 0; i < kSlotCount; ++i)
        if (kSlots[i].ordinal == ordinal) return i;
    return kSlotCount;
}

bool childIsLive(const uint8_t* parent, const void* target) noexcept {
    void** children = *reinterpret_cast<void***>(const_cast<uint8_t*>(parent) + g.widgetChildren);
    const uint64_t count = *reinterpret_cast<const uint64_t*>(parent + g.widgetChildCount);
    if (!children || count == 0) return false;
    for (uint64_t i = 0; i < count; ++i) {
        if (children[i] == target) return true;
    }
    return false;
}

void updateWidget(void* widget) {
    try {
        if (!widget) return;
        auto* w = static_cast<uint8_t*>(widget);
        const bool isRoot = (g.panelManager && widget == *g.panelManager);
        if (isRoot && g.setUiThread) g.setUiThread(GetCurrentThreadId());
        void* const focusManager = (isRoot && g.focusManagerGet) ? g.focusManagerGet() : nullptr;
        bool uiFrameRan = false;
        if (w[g.widgetActive] == 1) {
            void** children = *reinterpret_cast<void***>(w + g.widgetChildren);
            const uint64_t count = *reinterpret_cast<const uint64_t*>(w + g.widgetChildCount);
            if (children && count) {
                std::vector<void*> snapshot(children, children + count);
                for (void* rawChild : snapshot) {
                    if (!rawChild || !childIsLive(w, rawChild)) continue;
                    auto* child = static_cast<uint8_t*>(rawChild);
                    if (child[g.widgetActive] != 1) continue;
                    void** vtable = *reinterpret_cast<void***>(child);
                    if (!vtable) continue;
                    const auto update = reinterpret_cast<WidgetUpdateFn>(vtable[g.updateVslot / sizeof(void*)]);
                    // Run UI frame before FocusManager::Update so widgets shown earlier keep controller focus.
                    if (isRoot && !uiFrameRan && focusManager && rawChild == focusManager && g.uiFrame) {
                        g.uiFrame();
                        uiFrameRan = true;
                    }
                    if (update) update(child);
                }
            }
        }
        if (g.mainMenuPanelVtable && *static_cast<void**>(widget) == g.mainMenuPanelVtable) ol_cr_frontend_tick(widget);
        if (isRoot && !uiFrameRan && g.uiFrame) g.uiFrame();
    } catch (...) {
    }
}

uint32_t virtualKeyOf(const void* message) {
    uint16_t vk;
    std::memcpy(&vk, static_cast<const uint8_t*>(message) + kKeyMessageVirtualKey, sizeof vk);
    return vk;
}

// A consumed key never reaches the game or the console binding; 1 is the handled result of the game's own handler.
uint32_t keyDown(void* message) {
    if (message && g.keyEvent(virtualKeyOf(message), 1)) return 1;
    return g.keyDownNext(message);
}

intptr_t keyUp(void* message) {
    if (message && g.keyEvent(virtualKeyOf(message), 0)) return 1;
    return g.keyUpNext(message);
}

bool installStages(const ol_cr_bindings_t* b, OverrideCounts& out, char* err, size_t cap) {
    ol_cr_binding_value_t v{};
    size_t present = 0;
    for (const Stage& s : kStages) {
        char name[32];
        std::snprintf(name, sizeof name, "host.stage.%u", static_cast<unsigned>(s.ordinal));
        present += lookup(b, name, OL_CR_BIND_FN, v) && v.fn ? 1u : 0u;
    }
    if (present == 0) return true;
    if (present != OLP_COMPAT_STAGE_OVERRIDES) {
        setError(err, cap, "startup-stage overrides: %zu of %u host.stage.* originals bound", present,
                 OLP_COMPAT_STAGE_OVERRIDES);
        return false;
    }
    ol_cr_binding_value_t mode{}, tact{};
    if (!lookup(b, "host.launch.archive_mode", OL_CR_BIND_FIELD, mode) ||
        !lookup(b, "host.launch.archive_mode_tact", OL_CR_BIND_CONST, tact) || mode.field <= 0) {
        setError(err, cap, "startup-stage overrides need host.launch.archive_mode and host.launch.archive_mode_tact");
        return false;
    }
    g.archiveModeOffset = mode.field;
    g.archiveModeTact = static_cast<int32_t>(tact.constant);
    ol_cr_binding_value_t modName{};
    if (lookup(b, "host.launch.mod_name", OL_CR_BIND_FIELD, modName) && modName.field > 0)
        g.modNameOffset = modName.field;
    g.stageLog = reinterpret_cast<LabelFn>(ol_cr_bindings_get_fn(b, "core.fn.log_init_stage"));
    g.logInfo = reinterpret_cast<LabelFn>(ol_cr_bindings_get_fn(b, "core.log.info"));

    size_t slots[OLP_COMPAT_STAGE_OVERRIDES];
    for (uint32_t i = 0; i < OLP_COMPAT_STAGE_OVERRIDES; ++i) {
        slots[i] = slotIndexFor(kStages[i].ordinal);
        if (slots[i] == kSlotCount) {
            setError(err, cap, "startup-stage override: ordinal %u has no thunk slot", kStages[i].ordinal);
            return false;
        }
    }
    for (uint32_t i = 0; i < OLP_COMPAT_STAGE_OVERRIDES; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "host.stage.%u", static_cast<unsigned>(kStages[i].ordinal));
        olp_stage_originals[i] = ol_cr_bindings_get_fn(b, name);
        olp_slots[slots[i]] = kStages[i].stub;
    }
    out.stages = OLP_COMPAT_STAGE_OVERRIDES;
    return true;
}

bool installWidget(const ol_cr_bindings_t* b, OverrideCounts& out, char* err, size_t cap) {
    ol_cr_binding_value_t vslot{};
    if (!lookup(b, "host.widget.update_vslot", OL_CR_BIND_CONST, vslot)) return true;
    ol_cr_binding_value_t pm{}, active{}, children{}, count{};
    if (!lookup(b, "game.var.panel_manager", OL_CR_BIND_VAR, pm) || !pm.var ||
        !lookup(b, "game.field.widget.active", OL_CR_BIND_FIELD, active) ||
        !lookup(b, "game.field.widget.children", OL_CR_BIND_FIELD, children) ||
        !lookup(b, "game.field.widget.children_count", OL_CR_BIND_FIELD, count) || vslot.constant <= 0 ||
        vslot.constant % static_cast<intptr_t>(sizeof(void*)) != 0) {
        setError(err, cap, "UpdateWidget override needs game.var.panel_manager and the game.field.widget.* offsets");
        return false;
    }
    const size_t slot = slotIndexFor(kUpdateWidgetOrdinal);
    if (slot == kSlotCount) {
        setError(err, cap, "UpdateWidget override: ordinal %u has no thunk slot", kUpdateWidgetOrdinal);
        return false;
    }
    g.panelManager = static_cast<void**>(pm.var);
    ol_cr_binding_value_t mainMenuVt{};
    g.mainMenuPanelVtable =
        lookup(b, "game.var.main_menu_panel_vtable", OL_CR_BIND_VAR, mainMenuVt) ? mainMenuVt.var : nullptr;
    g.widgetActive = active.field;
    g.widgetChildren = children.field;
    g.widgetChildCount = count.field;
    g.updateVslot = static_cast<size_t>(vslot.constant);
    g.setUiThread = reinterpret_cast<UiThreadFn>(ol_cr_bindings_get_fn(b, "core.thread.set_ui_thread"));
    g.uiFrame = reinterpret_cast<UiFrameFn>(ol_cr_bindings_get_fn(b, "core.lifecycle.ui_frame"));
    ol_cr_binding_value_t focusMgrGet{};
    g.focusManagerGet = (lookup(b, "game.fn.focus_manager_get", OL_CR_BIND_FN, focusMgrGet) && focusMgrGet.fn)
                            ? reinterpret_cast<FocusManagerGetFn>(focusMgrGet.fn)
                            : nullptr;
    olp_slots[slot] = reinterpret_cast<olp_slot_fn>(&updateWidget);
    out.widget = 1;
    return true;
}

// Chains to the registry's own export, which forwards to game.fn.key_down and key_up.
bool installKeys(const ol_cr_bindings_t* b, OverrideCounts& out, char* err, size_t cap) {
    g.keyEvent = reinterpret_cast<KeyEventFn>(ol_cr_bindings_get_fn(b, "core.input.key_event"));
    if (!g.keyEvent) return true;
    const size_t down = slotIndexFor(kKeyDownOrdinal);
    const size_t up = slotIndexFor(kKeyUpOrdinal);
    if (down == kSlotCount || up == kSlotCount) {
        setError(err, cap, "key override: ordinals %u and %u need thunk slots", kKeyDownOrdinal, kKeyUpOrdinal);
        return false;
    }
    g.keyDownNext = reinterpret_cast<KeyDownFn>(olp_slots[down]);
    g.keyUpNext = reinterpret_cast<KeyUpFn>(olp_slots[up]);
    olp_slots[down] = reinterpret_cast<olp_slot_fn>(&keyDown);
    olp_slots[up] = reinterpret_cast<olp_slot_fn>(&keyUp);
    out.keys = 2;
    return true;
}

}  // namespace

bool installOverrides(const ol_cr_bindings_t* bindings, OverrideCounts& out, char* err, size_t errCap) {
    out = {};
    return installStages(bindings, out, err, errCap) && installWidget(bindings, out, err, errCap) &&
           installKeys(bindings, out, err, errCap);
}

}  // namespace olp::compat

extern "C" void olp_stage_enter(uint32_t index, void* firstArg) noexcept {
    using namespace olp::compat;
    if (index >= OLP_COMPAT_STAGE_OVERRIDES) return;
    if (g.stageLog) g.stageLog(kStages[index].label);
    // The public MainInit wrapper is bypassed here, so run its boot debug policy.
    if (index == kMainInitIndex) ol_cr_session_boot_debug_policy();
    if (index == kCommonDataOverlayIndex && firstArg && g.modNameOffset && g.logInfo) {
        const char* mod = reinterpret_cast<const char*>(static_cast<uint8_t*>(firstArg) + g.modNameOffset);
        char line[160];
        std::snprintf(line, sizeof line, "CommonDataOverlay: launch mod \"%.64s\"", mod);
        g.logInfo(line);
    }
    if (index != kMountArchivesIndex || !firstArg) return;
    auto* mode = reinterpret_cast<int32_t*>(static_cast<uint8_t*>(firstArg) + g.archiveModeOffset);
    if (*mode != 0) return;
    *mode = g.archiveModeTact;
    if (g.logInfo) g.logInfo("MountArchives: launch archive mode 0 (auto) set to the app-id backed TACT mount");
}

extern "C" void olp_stage_exit(uint32_t index) noexcept {
    using namespace olp::compat;
    if (index == kRenderContextIndex) ol_cr_noname_apply_rotw_legacy_graphics_keybind();
}
