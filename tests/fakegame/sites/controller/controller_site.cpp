/* SPDX-License-Identifier: MIT
 * Fakegame controller sites.
 *
 * The "game" half: exported, non-inlined input routines (pointer, pad,
 * stock UI, skill slots, the stock world-action path and stock panel
 * navigation) that sites/controller/sites.list names for the controller
 * manifest section. The state is in-memory and deterministic.
 *
 * The "host" half: when the SDK headers are on the include path, an
 * ol_controller_backend wired to those routines
 * (ol_fakegame_controller_backend) and a small driver
 * (ol_fakegame_controller_*) that plays the game's input loop: it applies
 * the effective remaps, matches chords, switches the input mode and calls
 * the core hooks at each decision point, as a real host would.
 */
#include <stdint.h>

#if defined(_WIN32)
#define FG_CONTROLLER_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_CONTROLLER_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own input records (not SDK types).
struct FgPointer {
    uint32_t buttons; // bit n-1 = button n
    int32_t x, y;
    int32_t wheelTotal;
    uint32_t inside;
};

struct FgPad {
    uint32_t type;    // 0 none, 1 generic, 2 xbox, 3 playstation, 4 switch
    uint32_t buttons; // logical buttons held (after remaps)
    float lx, ly, rx, ry, lt, rt;
    uint64_t focusedWidget;
    uint32_t hoveredType, hoveredId;
};

struct FgUi {
    uint32_t primary;
    uint32_t reserved;
    uint64_t openMask;
    float scale;
    uint32_t blockReasons;
    uint32_t textFocus;
};

struct FgAction {
    uint32_t kind, flags, skillId;
    int32_t x, y;
    uint32_t targetType, targetId;
};

struct FgSkillSlot {
    uint32_t kind, index, skillId, charges;
};

namespace {

// Same values as OL_OK / OL_ERR_INVALID_ARG / OL_ERR_NOT_FOUND / OL_ERR_BUFFER_TOO_SMALL / OL_ERR_DENIED.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalid = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;
constexpr int32_t kSiteDenied = -101;

// The "server" refuses bindings of skills it does not know.
constexpr uint32_t kSiteMaxSkill = 400;

FgPointer g_pointer{};
FgPad g_pad{};
FgUi g_ui{};
FgAction g_lastAction{};
uint32_t g_actionCount = 0;

FgSkillSlot g_slots[] = {
    {1, 0, 0, 0},  // left: attack
    {2, 0, 36, 0}, // right: fire bolt
    {3, 0, 37, 0}, {3, 1, 40, 0}, {3, 2, 0, 0},
    {4, 0, 36, 0}, {4, 1, 0, 0},
    {5, 0, 0, 0},  {6, 0, 54, 12},
};

// Stock panel navigation: a 3x3 grid of widgets 101..109 in panel 100.
uint64_t gridStep(uint32_t direction, uint64_t from) {
    if (from < 101 || from > 109) return 101;
    const uint64_t i = from - 101;
    const uint64_t row = i / 3, col = i % 3;
    switch (direction) {
    case 1: return row > 0 ? from - 3 : 0;
    case 2: return row < 2 ? from + 3 : 0;
    case 3: return col > 0 ? from - 1 : 0;
    case 4: return col < 2 ? from + 1 : 0;
    default: return 0; // tabs: none in the fake panel
    }
}

} // namespace

FG_CONTROLLER_SITE int32_t controller_read_pointer(FgPointer* out) {
    if (out == nullptr) return kSiteInvalid;
    *out = g_pointer;
    return kSiteOk;
}

FG_CONTROLLER_SITE int32_t controller_read_pad(FgPad* out) {
    if (out == nullptr) return kSiteInvalid;
    *out = g_pad;
    return kSiteOk;
}

FG_CONTROLLER_SITE int32_t controller_read_ui(FgUi* out) {
    if (out == nullptr) return kSiteInvalid;
    *out = g_ui;
    return kSiteOk;
}

FG_CONTROLLER_SITE int32_t controller_skill_get(uint32_t kind, uint32_t index, FgSkillSlot* out) {
    for (const auto& s : g_slots) {
        if (s.kind == kind && s.index == index) {
            *out = s;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_CONTROLLER_SITE int32_t controller_skill_set(uint32_t kind, uint32_t index, uint32_t skillId) {
    if (skillId > kSiteMaxSkill) return kSiteDenied;
    for (auto& s : g_slots) {
        if (s.kind == kind && s.index == index) {
            s.skillId = skillId;
            s.charges = 0;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_CONTROLLER_SITE int32_t controller_skill_enum(FgSkillSlot* out, uint32_t capacity, uint32_t* outCount) {
    const uint32_t total = static_cast<uint32_t>(sizeof(g_slots) / sizeof(g_slots[0]));
    for (uint32_t i = 0; i < total && i < capacity && out != nullptr; ++i) out[i] = g_slots[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_CONTROLLER_SITE int32_t controller_apply_action(const FgAction* action) {
    if (action == nullptr || action->kind == 0 || action->kind > 6) return kSiteInvalid;
    g_lastAction = *action;
    ++g_actionCount;
    return kSiteOk;
}

FG_CONTROLLER_SITE uint64_t controller_nav_propose(uint32_t direction, uint64_t from) {
    return gridStep(direction, from);
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/controller.h>)
#include <openloader/host/backend/controller.h>

#include <cstring>
#include <string>
#include <vector>

static_assert(kSiteOk == OL_OK && kSiteInvalid == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL && kSiteDenied == OL_ERR_DENIED,
              "fakegame site codes follow the Open API codes");

namespace {

struct HostChord {
    uint32_t buttons;
    uint32_t holdMs;
    uint32_t contexts;
    std::string name;
    bool fired;
    uint32_t heldMs;
};

struct HostRule {
    uint32_t from, to, contexts;
    std::string label;
};

struct Host {
    const ol_controller_core_hooks* hooks = nullptr;
    void* core = nullptr;
    int32_t bindResult = OL_OK;
    uint32_t activeMask = 0;
    uint32_t setActiveCalls = 0;
    uint32_t setChordsCalls = 0;
    uint32_t inputMode = OL_INPUT_MODE_KBM;
    std::vector<HostChord> chords;
    std::vector<HostRule> remaps;
    std::vector<HostRule> hints;
    std::vector<ol_test_input> queue;
    std::vector<ol_controller_be_action> queueActions;
};

Host g_host;

bool hookOn(uint32_t bit) { return g_host.hooks != nullptr && (g_host.activeMask & bit) != 0; }

uint32_t currentContext() {
    switch (g_ui.primary) {
    case OL_STOCK_UI_NONE: return OL_PAD_CTX_WORLD;
    case OL_STOCK_UI_OPTIONS:
    case OL_STOCK_UI_DIALOG: return OL_PAD_CTX_MENUS;
    default: return OL_PAD_CTX_PANELS;
    }
}

void setMode(uint32_t mode) {
    if (g_host.inputMode == mode) return;
    const uint32_t previous = g_host.inputMode;
    g_host.inputMode = mode;
    if (g_host.hooks != nullptr) g_host.hooks->inputModeChanged(mode, previous, g_host.core);
}

/* Chords that fire on press (holdMs 0) or after a hold (tick). The table can
 * be replaced by a chord callback, so iterate by index on a fresh size. */
void matchChords(uint32_t elapsedMs, bool onPress) {
    const uint32_t ctx = currentContext();
    for (size_t i = 0; i < g_host.chords.size(); ++i) {
        HostChord& c = g_host.chords[i];
        const bool held = (g_pad.buttons & c.buttons) == c.buttons && (c.contexts & ctx) != 0;
        if (!held) {
            c.fired = false;
            c.heldMs = 0;
            continue;
        }
        if (c.fired) continue;
        if (!onPress) c.heldMs += elapsedMs;
        if (c.heldMs >= c.holdMs) {
            c.fired = true;
            if (g_host.hooks != nullptr) g_host.hooks->chordFired(static_cast<uint32_t>(i), g_host.core);
        }
    }
}

uint32_t applyRemap(uint32_t button) {
    const uint32_t ctx = currentContext();
    for (const auto& r : g_host.remaps) {
        if (r.from == button && (r.contexts & ctx) != 0) return r.to;
    }
    return button;
}

/* ---- backend ---- */

int32_t OL_CALL beBindCore(const ol_controller_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (hooks == nullptr || hooks->structSize < OL_CONTROLLER_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (g_host.bindResult != OL_OK) return g_host.bindResult;
    g_host.hooks = hooks;
    g_host.core = coreContext;
    return OL_OK;
}

int32_t OL_CALL beSetActiveHooks(uint32_t mask, void*) noexcept {
    g_host.activeMask = mask;
    ++g_host.setActiveCalls;
    return OL_OK;
}

int32_t OL_CALL beGetPointerState(ol_pointer_state* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_pointer_state)) return OL_ERR_BAD_STRUCT_SIZE;
    FgPointer p{};
    controller_read_pointer(&p);
    out->buttons = p.buttons;
    out->x = p.x;
    out->y = p.y;
    out->wheelTotal = p.wheelTotal;
    out->inside = p.inside;
    return OL_OK;
}

void fillBinding(const FgSkillSlot& s, ol_skill_binding* out) {
    out->structSize = sizeof(ol_skill_binding);
    out->slotKind = s.kind;
    out->index = s.index;
    out->skillId = s.skillId;
    out->charges = s.charges;
    out->reserved = 0;
}

int32_t OL_CALL beGetSkillBinding(uint32_t kind, uint32_t index, ol_skill_binding* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    FgSkillSlot s{};
    const int32_t rc = controller_skill_get(kind, index, &s);
    if (rc != OL_OK) return rc;
    fillBinding(s, out);
    return OL_OK;
}

int32_t OL_CALL beSetSkillBinding(uint32_t kind, uint32_t index, uint32_t skillId, void*) noexcept {
    const int32_t rc = controller_skill_set(kind, index, skillId);
    if (rc == OL_OK && g_host.hooks != nullptr) g_host.hooks->skillBindingChanged(g_host.core);
    return rc;
}

int32_t OL_CALL beEnumSkillBindings(ol_skill_binding* out, uint32_t capacity, uint32_t* outCount, void*) noexcept {
    if (outCount == nullptr || (capacity > 0 && out == nullptr)) return OL_ERR_INVALID_ARG;
    FgSkillSlot slots[32];
    uint32_t total = 0;
    controller_skill_enum(slots, 32, &total);
    for (uint32_t i = 0; i < total && i < capacity; ++i) fillBinding(slots[i], &out[i]);
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL beGetControllerState(ol_controller_be_state* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_controller_be_state)) return OL_ERR_BAD_STRUCT_SIZE;
    FgPad p{};
    controller_read_pad(&p);
    out->inputMode = g_host.inputMode;
    out->padType = p.type;
    out->buttons = p.buttons;
    out->leftX = p.lx;
    out->leftY = p.ly;
    out->rightX = p.rx;
    out->rightY = p.ry;
    out->leftTrigger = p.lt;
    out->rightTrigger = p.rt;
    out->focusedWidget = p.focusedWidget;
    out->hovered.type = p.hoveredType;
    out->hovered.id = p.hoveredId;
    return OL_OK;
}

int32_t OL_CALL beSetChords(const ol_chord_desc* chords, uint32_t count, void*) noexcept {
    ++g_host.setChordsCalls;
    std::vector<HostChord> next;
    for (uint32_t i = 0; i < count; ++i) {
        HostChord c{chords[i].buttons, chords[i].holdMs, chords[i].contexts,
                    chords[i].name != nullptr ? chords[i].name : "", false, 0};
        // Keep the press state of a chord that survives the replacement.
        for (const auto& old : g_host.chords) {
            if (old.name == c.name && old.buttons == c.buttons) {
                c.fired = old.fired;
                c.heldMs = old.heldMs;
            }
        }
        next.push_back(c);
    }
    g_host.chords.swap(next);
    return OL_OK;
}

int32_t copyRules(const ol_controller_be_rule* rules, uint32_t count, std::vector<HostRule>& out) {
    out.clear();
    for (uint32_t i = 0; i < count; ++i) {
        out.push_back({rules[i].from, rules[i].to, rules[i].contexts,
                       rules[i].hintLabel != nullptr ? rules[i].hintLabel : ""});
    }
    return OL_OK;
}

int32_t OL_CALL beSetRemaps(const ol_controller_be_rule* rules, uint32_t count, void*) noexcept {
    return copyRules(rules, count, g_host.remaps);
}

int32_t OL_CALL beSetHints(const ol_controller_be_rule* rules, uint32_t count, void*) noexcept {
    return copyRules(rules, count, g_host.hints);
}

int32_t OL_CALL beInjectTestInput(const ol_test_input* input, const ol_controller_be_action* action, void*) noexcept {
    if (input == nullptr) return OL_ERR_INVALID_ARG;
    g_host.queue.push_back(*input);
    ol_controller_be_action a{};
    if (action != nullptr) a = *action;
    g_host.queueActions.push_back(a);
    return OL_OK;
}

int32_t OL_CALL beGetInputBlock(uint32_t* outReasons, void*) noexcept {
    if (outReasons == nullptr) return OL_ERR_INVALID_ARG;
    FgUi ui{};
    controller_read_ui(&ui);
    *outReasons = ui.blockReasons;
    return OL_OK;
}

int32_t OL_CALL beGetStockUiState(ol_stock_ui_state* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_stock_ui_state)) return OL_ERR_BAD_STRUCT_SIZE;
    FgUi ui{};
    controller_read_ui(&ui);
    out->primary = ui.primary;
    out->openMask = ui.openMask;
    out->uiScale = ui.scale;
    out->reserved = 0;
    return OL_OK;
}

} // namespace

extern "C" const ol_controller_backend ol_fakegame_controller_backend = {
    OL_CONTROLLER_BACKEND_V1_SIZE,
    0,
    beBindCore,
    beSetActiveHooks,
    beGetPointerState,
    beGetSkillBinding,
    beSetSkillBinding,
    beEnumSkillBindings,
    beGetControllerState,
    beSetChords,
    beSetRemaps,
    beSetHints,
    beInjectTestInput,
    beGetInputBlock,
    beGetStockUiState,
};

/* ---- The driver: the game's input loop as a host would run it ---- */

extern "C" void ol_fakegame_controller_reset(void) {
    g_host = Host{};
    g_pointer = FgPointer{0, 0, 0, 0, 1};
    g_pad = FgPad{};
    g_pad.type = 2;
    g_ui = FgUi{};
    g_ui.scale = 1.0f;
    g_lastAction = FgAction{};
    g_actionCount = 0;
    const FgSkillSlot initial[] = {
        {1, 0, 0, 0}, {2, 0, 36, 0}, {3, 0, 37, 0}, {3, 1, 40, 0}, {3, 2, 0, 0},
        {4, 0, 36, 0}, {4, 1, 0, 0}, {5, 0, 0, 0}, {6, 0, 54, 12},
    };
    static_assert(sizeof(initial) == sizeof(g_slots), "the reset table matches the slot table");
    std::memcpy(g_slots, initial, sizeof(g_slots));
}

extern "C" void ol_fakegame_controller_set_bind_result(int32_t rc) { g_host.bindResult = rc; }
extern "C" uint32_t ol_fakegame_controller_active_mask(void) { return g_host.activeMask; }
extern "C" uint32_t ol_fakegame_controller_set_active_calls(void) { return g_host.setActiveCalls; }
extern "C" uint32_t ol_fakegame_controller_set_chords_calls(void) { return g_host.setChordsCalls; }
extern "C" uint32_t ol_fakegame_controller_chord_count(void) { return static_cast<uint32_t>(g_host.chords.size()); }
extern "C" uint32_t ol_fakegame_controller_chord_buttons(uint32_t index) {
    return index < g_host.chords.size() ? g_host.chords[index].buttons : 0;
}
extern "C" uint32_t ol_fakegame_controller_chord_hold(uint32_t index) {
    return index < g_host.chords.size() ? g_host.chords[index].holdMs : 0;
}
extern "C" uint32_t ol_fakegame_controller_remap_count(void) { return static_cast<uint32_t>(g_host.remaps.size()); }
extern "C" uint32_t ol_fakegame_controller_input_mode(void) { return g_host.inputMode; }

/* The effective remap target of a button in a context; the button itself when none applies. */
extern "C" uint32_t ol_fakegame_controller_remap_of(uint32_t button, uint32_t context) {
    for (const auto& r : g_host.remaps) {
        if (r.from == button && (r.contexts & context) != 0) return r.to;
    }
    return button;
}

/* The hint label for a button in a context; NULL when the stock hint shows. */
extern "C" const char* ol_fakegame_controller_hint(uint32_t button, uint32_t context) {
    for (const auto& r : g_host.hints) {
        if (r.from == button && (r.contexts & context) != 0) return r.label.c_str();
    }
    return nullptr;
}

extern "C" void ol_fakegame_controller_set_pad_type(uint32_t type) { g_pad.type = type; }
extern "C" void ol_fakegame_controller_set_sticks(float lx, float ly, float rx, float ry, float lt, float rt) {
    g_pad.lx = lx;
    g_pad.ly = ly;
    g_pad.rx = rx;
    g_pad.ry = ry;
    g_pad.lt = lt;
    g_pad.rt = rt;
}
extern "C" void ol_fakegame_controller_set_focus(uint64_t widget, uint32_t hoveredType, uint32_t hoveredId) {
    g_pad.focusedWidget = widget;
    g_pad.hoveredType = hoveredType;
    g_pad.hoveredId = hoveredId;
}

/* A physical pad button. Returns the logical button that reached the game
 * (0 = suppressed by a remap). */
extern "C" uint32_t ol_fakegame_controller_pad(uint32_t button, uint32_t down) {
    setMode(OL_INPUT_MODE_CONTROLLER);
    const uint32_t logical = applyRemap(button);
    if (logical == 0) return 0;
    if (down != 0) {
        g_pad.buttons |= logical;
    } else {
        g_pad.buttons &= ~logical;
    }
    if (g_host.hooks != nullptr) g_host.hooks->padButton(logical, down != 0 ? 1u : 0u, g_host.core);
    matchChords(0, true);
    return logical;
}

extern "C" void ol_fakegame_controller_tick(uint32_t ms) { matchChords(ms, false); }

/* Mouse or keyboard activity: back to KBM mode. */
extern "C" void ol_fakegame_controller_pointer(int32_t x, int32_t y, uint32_t buttons, int32_t wheel) {
    setMode(OL_INPUT_MODE_KBM);
    g_pointer.x = x;
    g_pointer.y = y;
    g_pointer.buttons = buttons;
    g_pointer.wheelTotal += wheel;
}

/* A key. With a text field focused the stock game holds the key back; the
 * IN_TEXT hooks see it first. Returns OL_INPUT_CONSUME when a hook took it. */
extern "C" uint32_t ol_fakegame_controller_key(const ol_key_event* event) {
    setMode(OL_INPUT_MODE_KBM);
    if (g_ui.textFocus != 0 && hookOn(1u << 1)) return g_host.hooks->keyInText(event, g_host.core);
    return OL_INPUT_PASS;
}

/* The stock world-action path. Returns the decision; *applied receives what
 * reached the game (unchanged when consumed). */
extern "C" uint32_t ol_fakegame_controller_world_action(const ol_controller_be_action* action,
                                                        ol_controller_be_action* applied) {
    ol_controller_be_action go = *action;
    uint32_t decision = OL_DECIDE_PASS;
    if (hookOn(1u << 0)) {
        ol_controller_be_action rewrite = *action;
        decision = g_host.hooks->worldAction(action, &rewrite, g_host.core);
        if (decision == OL_DECIDE_CONSUME) return decision;
        if (decision == OL_DECIDE_HANDLED) go = rewrite;
    }
    const FgAction a{go.kind, go.flags, go.skillId, go.worldX, go.worldY, go.target.type, go.target.id};
    controller_apply_action(&a);
    if (applied != nullptr) *applied = go;
    return decision;
}

extern "C" uint32_t ol_fakegame_controller_action_count(void) { return g_actionCount; }

/* Panel navigation: returns the widget focus moves to. */
extern "C" uint64_t ol_fakegame_controller_navigate(uint32_t direction, uint64_t panel, uint64_t from) {
    const uint64_t proposed = controller_nav_propose(direction, from);
    uint64_t target = proposed;
    if (hookOn(1u << 2)) {
        uint64_t out = proposed;
        if (g_host.hooks->navigate(direction, panel, from, proposed, &out, g_host.core) == OL_DECIDE_HANDLED)
            target = out;
    }
    if (target != 0) g_pad.focusedWidget = target;
    return target;
}

/* Interact scoring: returns the decision; *score is updated on HANDLED. */
extern "C" uint32_t ol_fakegame_controller_interact(ol_unit_ref candidate, int32_t* score) {
    if (!hookOn(1u << 3)) return OL_DECIDE_PASS;
    int32_t out = *score;
    const uint32_t d = g_host.hooks->interactScore(candidate, *score, &out, g_host.core);
    if (d == OL_DECIDE_HANDLED) *score = out;
    return d;
}

extern "C" uint32_t ol_fakegame_controller_aim(uint32_t skillId, float sx, float sy, ol_unit_ref* target, int32_t* x,
                                               int32_t* y) {
    if (!hookOn(1u << 4)) return OL_DECIDE_PASS;
    ol_unit_ref t = *target;
    int32_t ox = *x, oy = *y;
    const uint32_t d = g_host.hooks->aim(skillId, sx, sy, *target, *x, *y, &t, &ox, &oy, g_host.core);
    if (d == OL_DECIDE_HANDLED) {
        *target = t;
        *x = ox;
        *y = oy;
    }
    return d;
}

/* The stock UI changed (a panel opened, the scale moved, a text box took focus). */
extern "C" void ol_fakegame_controller_set_ui(uint32_t primary, uint64_t openMask, float scale, uint32_t blockReasons,
                                              uint32_t textFocus) {
    g_ui.primary = primary;
    g_ui.openMask = openMask;
    g_ui.scale = scale;
    g_ui.blockReasons = blockReasons;
    g_ui.textFocus = textFocus;
    if (g_host.hooks != nullptr) {
        ol_stock_ui_state s{};
        s.structSize = sizeof(s);
        s.primary = primary;
        s.openMask = openMask;
        s.uiScale = scale;
        g_host.hooks->stockUiChanged(&s, g_host.core);
    }
}

/* The next input frame: queued test input runs through the same paths as real input. */
extern "C" uint32_t ol_fakegame_controller_frame(void) {
    std::vector<ol_test_input> queue;
    std::vector<ol_controller_be_action> actions;
    queue.swap(g_host.queue);
    actions.swap(g_host.queueActions);
    for (size_t i = 0; i < queue.size(); ++i) {
        const ol_test_input& in = queue[i];
        switch (in.kind) {
        case OL_TEST_INPUT_KEY: {
            ol_key_event e{};
            e.structSize = sizeof(e);
            e.action = in.down != 0 ? OL_KEY_DOWN : OL_KEY_UP;
            e.key = in.key;
            ol_fakegame_controller_key(&e);
            break;
        }
        case OL_TEST_INPUT_POINTER: {
            uint32_t buttons = g_pointer.buttons;
            if (in.button != 0) {
                const uint32_t bit = 1u << (in.button - 1);
                buttons = in.down != 0 ? (buttons | bit) : (buttons & ~bit);
            }
            ol_fakegame_controller_pointer(in.x, in.y, buttons, 0);
            break;
        }
        case OL_TEST_INPUT_WHEEL:
            ol_fakegame_controller_pointer(in.x, in.y, g_pointer.buttons, in.wheel);
            break;
        case OL_TEST_INPUT_PAD:
            ol_fakegame_controller_pad(in.button, in.down);
            break;
        case OL_TEST_INPUT_ACTION:
            ol_fakegame_controller_world_action(&actions[i], nullptr);
            break;
        default:
            break;
        }
    }
    return static_cast<uint32_t>(queue.size());
}

#endif
#endif
