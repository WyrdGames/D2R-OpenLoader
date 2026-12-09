/* SPDX-License-Identifier: MIT
 * Contract tests for the client v1.1 controller service
 * (OL_SERVICE_CONTROLLER, <openloader/client/controller.h>).
 *
 * Covers IN-01..IN-10 and UI-05 through the plugin-facing table, driven by
 * the fakegame controller site's host backend
 * (tests/fakegame/sites/controller), plus structSize copy-in and copy-out,
 * chord matching, remap and hint merging, graceful degradation when the
 * backend is missing or partial, re-entrant callbacks, plugin unload and
 * thread checks.
 *
 * main(argc, argv): no argument runs every case; argv[1] runs one case by
 * name. CHECK is always active (it does not depend on NDEBUG).
 */
#include <openloader/controller/controller_service.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

/* ---- The fakegame site's host half (controller_site.cpp) ---------------- */

extern "C" {
extern const ol_controller_backend ol_fakegame_controller_backend;
void ol_fakegame_controller_reset(void);
void ol_fakegame_controller_set_bind_result(int32_t rc);
uint32_t ol_fakegame_controller_active_mask(void);
uint32_t ol_fakegame_controller_set_chords_calls(void);
uint32_t ol_fakegame_controller_chord_count(void);
uint32_t ol_fakegame_controller_chord_buttons(uint32_t index);
uint32_t ol_fakegame_controller_chord_hold(uint32_t index);
uint32_t ol_fakegame_controller_remap_count(void);
uint32_t ol_fakegame_controller_input_mode(void);
uint32_t ol_fakegame_controller_remap_of(uint32_t button, uint32_t context);
const char* ol_fakegame_controller_hint(uint32_t button, uint32_t context);
void ol_fakegame_controller_set_pad_type(uint32_t type);
void ol_fakegame_controller_set_sticks(float lx, float ly, float rx, float ry, float lt, float rt);
void ol_fakegame_controller_set_focus(uint64_t widget, uint32_t hoveredType, uint32_t hoveredId);
uint32_t ol_fakegame_controller_pad(uint32_t button, uint32_t down);
void ol_fakegame_controller_tick(uint32_t ms);
void ol_fakegame_controller_pointer(int32_t x, int32_t y, uint32_t buttons, int32_t wheel);
uint32_t ol_fakegame_controller_key(const ol_key_event* event);
uint32_t ol_fakegame_controller_world_action(const ol_controller_be_action* action, ol_controller_be_action* applied);
uint32_t ol_fakegame_controller_action_count(void);
uint64_t ol_fakegame_controller_navigate(uint32_t direction, uint64_t panel, uint64_t from);
uint32_t ol_fakegame_controller_interact(ol_unit_ref candidate, int32_t* score);
uint32_t ol_fakegame_controller_aim(uint32_t skillId, float sx, float sy, ol_unit_ref* target, int32_t* x, int32_t* y);
void ol_fakegame_controller_set_ui(uint32_t primary, uint64_t openMask, float scale, uint32_t blockReasons,
                                   uint32_t textFocus);
uint32_t ol_fakegame_controller_frame(void);
}

namespace {

using openloader::controller::ControllerService;
using openloader::controller::EventSink;
using openloader::controller::HandleBridge;
using openloader::controller::KeyHookBridge;

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}
#define CHECK(cond) check(static_cast<bool>(cond), #cond, __LINE__)

constexpr ol_plugin kPluginA{11};
constexpr ol_plugin kPluginB{22};

/* ---- A presentation.h key-hook chain standing in for ol_input_api ------- */

struct FakeKeyChain {
    struct Hook {
        uint64_t handle;
        uint64_t plugin;
        int32_t priority;
        ol_key_fn callback;
        void* userData;
    };
    std::vector<Hook> hooks;
    uint64_t next = 1;

    static ol_result Add(void* ctx, ol_plugin self, int32_t priority, ol_key_fn cb, void* ud,
                         ol_input_hook* out) noexcept {
        auto* chain = static_cast<FakeKeyChain*>(ctx);
        const uint64_t h = chain->next++;
        chain->hooks.push_back({h, self.value, priority, cb, ud});
        out->value = h;
        return OL_OK;
    }
    static bool Live(void* ctx, ol_input_hook hook) noexcept {
        auto* chain = static_cast<FakeKeyChain*>(ctx);
        for (const auto& h : chain->hooks) {
            if (h.handle == hook.value) return true;
        }
        return false;
    }
    /* ol_input_api.removeHook */
    bool Remove(uint64_t handle) {
        for (auto it = hooks.begin(); it != hooks.end(); ++it) {
            if (it->handle == handle) {
                hooks.erase(it);
                return true;
            }
        }
        return false;
    }
};

/* ---- Event and log recorders ------------------------------------------- */

struct Recorder {
    std::vector<std::vector<unsigned char>> events;
    std::vector<std::string> logs;

    static void Publish(void* ctx, const ol_event* e) noexcept {
        auto* r = static_cast<Recorder*>(ctx);
        const auto* bytes = reinterpret_cast<const unsigned char*>(e);
        r->events.emplace_back(bytes, bytes + e->structSize);
    }
    static void Log(void* ctx, const char* line) noexcept { static_cast<Recorder*>(ctx)->logs.emplace_back(line); }

    size_t Count(uint32_t id) const {
        size_t n = 0;
        for (const auto& e : events) {
            ol_event h{};
            std::memcpy(&h, e.data(), sizeof(h));
            n += h.eventId == id ? 1 : 0;
        }
        return n;
    }
    template <class T>
    bool Last(uint32_t id, T* out) const {
        for (auto it = events.rbegin(); it != events.rend(); ++it) {
            ol_event h{};
            std::memcpy(&h, it->data(), sizeof(h));
            if (h.eventId == id && it->size() == sizeof(T)) {
                std::memcpy(static_cast<void*>(out), it->data(), sizeof(T));
                return true;
            }
        }
        return false;
    }
};

/* One service bound to the fakegame backend, a key chain and recorders. */
struct Fixture {
    ControllerService svc;
    FakeKeyChain chain;
    Recorder rec;
    const ol_controller_api* api = nullptr;

    explicit Fixture(bool bind = true) {
        ol_fakegame_controller_reset();
        KeyHookBridge kb;
        kb.context = &chain;
        kb.addKeyHook = &FakeKeyChain::Add;
        kb.isLive = &FakeKeyChain::Live;
        svc.SetKeyHookBridge(&kb);
        EventSink sink;
        sink.context = &rec;
        sink.publish = &Recorder::Publish;
        svc.SetEventSink(&sink);
        svc.SetLogSink(&Recorder::Log, &rec);
        if (bind) svc.SetBackend(&ol_fakegame_controller_backend, nullptr);
        api = svc.Table();
    }
};

ol_controller_be_action MakeAction(uint32_t kind, int32_t x, int32_t y, ol_unit_ref target = {0, 0}) {
    ol_controller_be_action a{};
    a.structSize = sizeof(a);
    a.kind = kind;
    a.worldX = x;
    a.worldY = y;
    a.target = target;
    return a;
}

/* ---- Callbacks ------------------------------------------------------------ */

struct Calls {
    std::vector<int> order;
    int count = 0;
    uint32_t decision = OL_DECIDE_PASS;
    ol_world_action seen{};
    ol_world_action rewriteTo{};
    ol_unit target{};
};

uint32_t OL_CALL WorldActionCb(const ol_world_action* a, ol_world_action* rw, void* ud) noexcept {
    auto* c = static_cast<Calls*>(ud);
    ++c->count;
    c->seen = *a;
    c->order.push_back(c->decision == OL_DECIDE_PASS ? 0 : static_cast<int>(c->decision));
    if (c->decision == OL_DECIDE_HANDLED) *rw = c->rewriteTo;
    return c->decision;
}

struct Tagged {
    std::vector<int>* log;
    int tag;
    uint32_t decision;
};

uint32_t OL_CALL TaggedWorldActionCb(const ol_world_action*, ol_world_action*, void* ud) noexcept {
    auto* t = static_cast<Tagged*>(ud);
    t->log->push_back(t->tag);
    return t->decision;
}

void OL_CALL ChordCb(void* ud) noexcept { ++*static_cast<int*>(ud); }

uint32_t OL_CALL KeyCb(const ol_key_event* e, void* ud) noexcept {
    auto* seen = static_cast<std::vector<uint32_t>*>(ud);
    seen->push_back(e->key);
    return e->key == 'Q' ? OL_INPUT_CONSUME : OL_INPUT_PASS;
}

ol_chord_desc Chord(const char* name, uint32_t buttons, uint32_t holdMs, uint32_t contexts, int* counter) {
    ol_chord_desc d{};
    d.structSize = OL_CHORD_DESC_V1_SIZE;
    d.buttons = buttons;
    d.holdMs = holdMs;
    d.contexts = contexts;
    d.name = name;
    d.label = "Town portal";
    d.callback = ChordCb;
    d.userData = counter;
    return d;
}

ol_pad_remap_desc Remap(uint32_t from, uint32_t to, uint32_t contexts, int32_t priority) {
    ol_pad_remap_desc d{};
    d.structSize = OL_PAD_REMAP_DESC_V1_SIZE;
    d.from = from;
    d.to = to;
    d.contexts = contexts;
    d.priority = priority;
    return d;
}

ol_pad_hint_desc Hint(uint32_t button, const char* label, uint32_t contexts, int32_t priority) {
    ol_pad_hint_desc d{};
    d.structSize = OL_PAD_HINT_DESC_V1_SIZE;
    d.button = button;
    d.contexts = contexts;
    d.priority = priority;
    d.label = label;
    return d;
}

/* ======================================================================== */

void test_table_layout() {
    Fixture f;
    const ol_controller_api* t = f.api;
    CHECK(t->structSize == OL_CONTROLLER_API_V1_SIZE);
    CHECK(t->version == OL_CONTROLLER_VERSION);
    CHECK(t->version == OL_MAKE_VERSION(1, 1));
    CHECK(OL_STRUCT_HAS_FIELD(t, ol_controller_api, getStockUiState));
    CHECK(t->getPointerState && t->addKeyHookEx && t->addWorldActionHook && t->getSkillBinding &&
          t->setSkillBinding && t->enumSkillBindings && t->getControllerState && t->registerChord && t->addRemap &&
          t->setHint && t->addNavigationHook && t->addInteractHook && t->addAimHook && t->removeRule &&
          t->injectTestInput && t->getInputBlock && t->getStockUiState);
    CHECK(f.svc.CoreBound());
    /* No plugin rules yet: the host calls no decision point. */
    CHECK(ol_fakegame_controller_active_mask() == 0);
}

/* [IN-01] Pointer buttons 1..5, wheel, position, inside; structSize copy-out. */
void test_in01_pointer_state() {
    Fixture f;
    ol_fakegame_controller_pointer(320, 240, 0x1Fu, 120);
    ol_fakegame_controller_pointer(321, 241, 0x11u, -40);

    ol_pointer_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api->getPointerState(kPluginA, &s) == OL_OK);
    CHECK(s.structSize == sizeof(ol_pointer_state));
    CHECK(s.buttons == 0x11u); /* buttons 1 and 5 */
    CHECK(s.x == 321 && s.y == 241);
    CHECK(s.wheelTotal == 80);
    CHECK(s.inside == 1);

    /* An older, shorter caller struct: only the fields that fit, the rest untouched. */
    unsigned char buf[sizeof(ol_pointer_state) + 8];
    std::memset(buf, 0xAB, sizeof(buf));
    const uint32_t shortSize = static_cast<uint32_t>(offsetof(ol_pointer_state, y));
    std::memcpy(buf, &shortSize, sizeof(shortSize));
    CHECK(f.api->getPointerState(kPluginA, reinterpret_cast<ol_pointer_state*>(buf)) == OL_OK);
    uint32_t written = 0;
    std::memcpy(&written, buf, sizeof(written));
    CHECK(written == shortSize);
    int32_t x = 0;
    std::memcpy(&x, buf + offsetof(ol_pointer_state, x), sizeof(x));
    CHECK(x == 321);
    CHECK(buf[shortSize] == 0xAB && buf[sizeof(buf) - 1] == 0xAB);

    ol_pointer_state zero{};
    CHECK(f.api->getPointerState(kPluginA, &zero) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api->getPointerState(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

/* [IN-02] Key hooks that also see keys while a text field has focus. */
void test_in02_key_hook_in_text() {
    Fixture f;
    std::vector<uint32_t> textSeen;
    std::vector<uint32_t> plainSeen;

    ol_key_hook_desc d{};
    d.structSize = OL_KEY_HOOK_DESC_V1_SIZE;
    d.flags = OL_KEY_HOOK_IN_TEXT;
    d.priority = -5;
    d.callback = KeyCb;
    d.userData = &textSeen;
    ol_input_hook textHook{};
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &textHook) == OL_OK);
    CHECK(!OL_HANDLE_IS_NULL(textHook));
    /* It joined the shared presentation.h chain with its priority. */
    CHECK(f.chain.hooks.size() == 1 && f.chain.hooks[0].priority == -5);
    CHECK((ol_fakegame_controller_active_mask() & (1u << 1)) != 0);

    d.flags = 0;
    d.userData = &plainSeen;
    ol_input_hook plainHook{};
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &plainHook) == OL_OK);
    CHECK(f.svc.KeyTextHookCount() == 1);

    ol_key_event e{};
    e.structSize = sizeof(e);
    e.action = OL_KEY_DOWN;
    e.flags = OL_KEY_FLAG_TEXT_FOCUS;

    /* No text focus: the stock path (the v1 chain) handles keys. */
    e.key = 'A';
    CHECK(ol_fakegame_controller_key(&e) == OL_INPUT_PASS);
    CHECK(textSeen.empty());

    ol_fakegame_controller_set_ui(OL_STOCK_UI_NONE, 0, 1.0f, OL_BLOCK_TEXT_INPUT, 1);
    e.key = 'A';
    CHECK(ol_fakegame_controller_key(&e) == OL_INPUT_PASS);
    e.key = 'Q';
    CHECK(ol_fakegame_controller_key(&e) == OL_INPUT_CONSUME);
    CHECK(textSeen.size() == 2 && textSeen[0] == 'A' && textSeen[1] == 'Q');
    CHECK(plainSeen.empty()); /* without IN_TEXT a hook never sees text-focus keys */

    /* Removed with ol_input_api.removeHook: never called again, then forgotten. */
    CHECK(f.chain.Remove(textHook.value));
    e.key = 'B';
    CHECK(ol_fakegame_controller_key(&e) == OL_INPUT_PASS);
    CHECK(textSeen.size() == 2);
    CHECK(f.svc.KeyTextHookCount() == 0);
    CHECK((ol_fakegame_controller_active_mask() & (1u << 1)) == 0);

    /* Validation. */
    d.flags = 0x80;
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &plainHook) == OL_ERR_INVALID_ARG);
    d.flags = 0;
    d.structSize = OL_KEY_HOOK_DESC_V1_SIZE - 1;
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &plainHook) == OL_ERR_BAD_STRUCT_SIZE);
    d.structSize = OL_KEY_HOOK_DESC_V1_SIZE;
    d.callback = nullptr;
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &plainHook) == OL_ERR_INVALID_ARG);
    CHECK(f.api->addKeyHookEx(kPluginA, nullptr, &plainHook) == OL_ERR_INVALID_ARG);

    /* Without the shared chain the call degrades cleanly. */
    f.svc.SetKeyHookBridge(nullptr);
    d.callback = KeyCb;
    CHECK(f.api->addKeyHookEx(kPluginA, &d, &plainHook) == OL_ERR_UNSUPPORTED);
}

/* [IN-03] World actions: PASS, CONSUME, HANDLED rewrites, chain order. */
void test_in03_world_action() {
    Fixture f;
    Calls passer;
    ol_input_rule r1{};
    CHECK(f.api->addWorldActionHook(kPluginA, 10, WorldActionCb, &passer, &r1) == OL_OK);
    CHECK((ol_fakegame_controller_active_mask() & 1u) != 0);

    ol_controller_be_action applied{};
    const ol_controller_be_action move = MakeAction(OL_WORLD_ACTION_MOVE, 100, 200);
    CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_PASS);
    CHECK(passer.count == 1);
    CHECK(passer.seen.structSize == sizeof(ol_world_action));
    CHECK(passer.seen.kind == OL_WORLD_ACTION_MOVE && passer.seen.worldX == 100 && passer.seen.worldY == 200);
    CHECK(OL_HANDLE_IS_NULL(passer.seen.target));
    CHECK(applied.worldX == 100);

    /* A lower priority runs first; HANDLED stops the chain and rewrites. */
    Calls rewriter;
    rewriter.decision = OL_DECIDE_HANDLED;
    ol_input_rule r2{};
    CHECK(f.api->addWorldActionHook(kPluginB, -1, WorldActionCb, &rewriter, &r2) == OL_OK);
    const ol_controller_be_action attack = MakeAction(OL_WORLD_ACTION_ATTACK, 5, 6, ol_unit_ref{OL_UNIT_MONSTER, 2});
    rewriter.rewriteTo.structSize = sizeof(ol_world_action);
    rewriter.rewriteTo.kind = OL_WORLD_ACTION_CAST_RIGHT;
    rewriter.rewriteTo.skillId = 36;
    rewriter.rewriteTo.worldX = 7;
    rewriter.rewriteTo.worldY = 8;
    /* The target handle the plugin saw for (monster, 2), captured on a first pass. */
    rewriter.decision = OL_DECIDE_PASS;
    ol_fakegame_controller_world_action(&attack, &applied);
    const ol_unit monsterHandle = rewriter.seen.target;
    CHECK(!OL_HANDLE_IS_NULL(monsterHandle));
    CHECK(passer.seen.target.value == monsterHandle.value); /* stable for the same unit */
    rewriter.decision = OL_DECIDE_HANDLED;
    rewriter.rewriteTo.target = monsterHandle;
    const int passerBefore = passer.count;
    CHECK(ol_fakegame_controller_world_action(&attack, &applied) == OL_DECIDE_HANDLED);
    CHECK(passer.count == passerBefore); /* the chain stopped */
    CHECK(applied.kind == OL_WORLD_ACTION_CAST_RIGHT && applied.skillId == 36);
    CHECK(applied.worldX == 7 && applied.worldY == 8);
    CHECK(applied.target.type == OL_UNIT_MONSTER && applied.target.id == 2);

    /* An invalid rewrite counts as PASS with one log line. */
    const size_t logs = f.rec.logs.size();
    rewriter.rewriteTo.kind = 99;
    CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_PASS);
    CHECK(f.rec.logs.size() == logs + 1);
    CHECK(applied.kind == OL_WORLD_ACTION_MOVE);
    rewriter.rewriteTo.kind = OL_WORLD_ACTION_MOVE;
    rewriter.rewriteTo.target = ol_unit{0xDEAD};
    CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_PASS);
    CHECK(f.rec.logs.size() == logs + 2);

    /* CONSUME drops the action: nothing reaches the game. */
    rewriter.decision = OL_DECIDE_CONSUME;
    const uint32_t actions = ol_fakegame_controller_action_count();
    CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_CONSUME);
    CHECK(ol_fakegame_controller_action_count() == actions);

    /* An unknown decision is PASS plus a log line. */
    rewriter.decision = 7;
    CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_PASS);
    CHECK(f.rec.logs.size() == logs + 3);

    /* Equal priorities run in registration order. */
    CHECK(f.api->removeRule(kPluginA, r1) == OL_OK);
    CHECK(f.api->removeRule(kPluginB, r2) == OL_OK);
    CHECK((ol_fakegame_controller_active_mask() & 1u) == 0);
    std::vector<int> order;
    Tagged t1{&order, 1, OL_DECIDE_PASS}, t2{&order, 2, OL_DECIDE_PASS}, t3{&order, 3, OL_DECIDE_PASS};
    ol_input_rule a{}, b{}, c{};
    CHECK(f.api->addWorldActionHook(kPluginA, 0, TaggedWorldActionCb, &t1, &a) == OL_OK);
    CHECK(f.api->addWorldActionHook(kPluginB, 0, TaggedWorldActionCb, &t2, &b) == OL_OK);
    CHECK(f.api->addWorldActionHook(kPluginA, -3, TaggedWorldActionCb, &t3, &c) == OL_OK);
    ol_fakegame_controller_world_action(&move, &applied);
    CHECK(order.size() == 3 && order[0] == 3 && order[1] == 1 && order[2] == 2);

    CHECK(f.api->addWorldActionHook(kPluginA, 0, nullptr, nullptr, &a) == OL_ERR_INVALID_ARG);
    CHECK(f.api->addWorldActionHook(kPluginA, 0, TaggedWorldActionCb, &t1, nullptr) == OL_ERR_INVALID_ARG);
}

/* [IN-04] Skill bindings: reads, sets through the game's request, enum. */
void test_in04_skill_bindings() {
    Fixture f;
    ol_skill_binding b{};
    b.structSize = sizeof(b);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_RIGHT, 0, &b) == OL_OK);
    CHECK(b.structSize == sizeof(ol_skill_binding));
    CHECK(b.slotKind == OL_SKILL_SLOT_RIGHT && b.index == 0 && b.skillId == 36);
    b.structSize = sizeof(b);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_SWAP_RIGHT, 0, &b) == OL_OK);
    CHECK(b.skillId == 54 && b.charges == 12);

    CHECK(f.api->setSkillBinding(kPluginA, OL_SKILL_SLOT_HOTKEY, 2, 52) == OL_OK);
    CHECK(f.rec.Count(OL_EVENT_SKILL_BINDING) == 1);
    b.structSize = sizeof(b);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_HOTKEY, 2, &b) == OL_OK);
    CHECK(b.skillId == 52);
    /* The server refuses a skill it does not know; nothing changes. */
    CHECK(f.api->setSkillBinding(kPluginA, OL_SKILL_SLOT_HOTKEY, 2, 9999) == OL_ERR_DENIED);
    CHECK(f.rec.Count(OL_EVENT_SKILL_BINDING) == 1);

    /* Slot validation. */
    CHECK(f.api->getSkillBinding(kPluginA, 0, 0, &b) == OL_ERR_INVALID_ARG);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_LEFT, 1, &b) == OL_ERR_INVALID_ARG);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_HOTKEY, 16, &b) == OL_ERR_INVALID_ARG);
    CHECK(f.api->setSkillBinding(kPluginA, 7, 0, 1) == OL_ERR_INVALID_ARG);
    CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_HOTKEY, 9, &b) == OL_ERR_NOT_FOUND);

    /* Enum: size query, short buffer, element stride from element 0. */
    uint32_t count = 0;
    CHECK(f.api->enumSkillBindings(kPluginA, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 9);
    ol_skill_binding all[16]{};
    all[0].structSize = sizeof(ol_skill_binding);
    CHECK(f.api->enumSkillBindings(kPluginA, all, 16, &count) == OL_OK);
    CHECK(count == 9);
    CHECK(all[1].slotKind == OL_SKILL_SLOT_RIGHT && all[1].skillId == 36);
    CHECK(all[8].structSize == sizeof(ol_skill_binding));
    ol_skill_binding few[3]{};
    few[0].structSize = sizeof(ol_skill_binding);
    CHECK(f.api->enumSkillBindings(kPluginA, few, 3, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 9 && few[2].slotKind == OL_SKILL_SLOT_HOTKEY);

    /* A shorter element (an older plugin): stride 16, four fields per entry. */
    struct Old {
        uint32_t structSize, slotKind, index, skillId;
    };
    Old old[9]{};
    old[0].structSize = sizeof(Old);
    CHECK(f.api->enumSkillBindings(kPluginA, reinterpret_cast<ol_skill_binding*>(old), 9, &count) == OL_OK);
    CHECK(old[1].structSize == sizeof(Old) && old[1].slotKind == OL_SKILL_SLOT_RIGHT && old[1].skillId == 36);
    CHECK(old[8].slotKind == OL_SKILL_SLOT_SWAP_RIGHT && old[8].skillId == 54);

    all[0].structSize = 0;
    CHECK(f.api->enumSkillBindings(kPluginA, all, 16, &count) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api->enumSkillBindings(kPluginA, nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    CHECK(f.api->enumSkillBindings(kPluginA, all, 16, nullptr) == OL_ERR_INVALID_ARG);
}

/* [IN-05] Controller state, focused element, input mode and its events. */
void test_in05_state_and_mode() {
    Fixture f;
    ol_fakegame_controller_set_pad_type(OL_PAD_TYPE_PLAYSTATION);
    ol_fakegame_controller_set_sticks(0.5f, -0.25f, 0.0f, 1.0f, 0.75f, 0.0f);
    ol_fakegame_controller_set_focus(105, OL_UNIT_MONSTER, 3);

    CHECK(ol_fakegame_controller_input_mode() == OL_INPUT_MODE_KBM);
    CHECK(ol_fakegame_controller_pad(OL_PAD_A, 1) == OL_PAD_A);
    CHECK(ol_fakegame_controller_input_mode() == OL_INPUT_MODE_CONTROLLER);
    ol_event_input_mode mode{};
    CHECK(f.rec.Last(OL_EVENT_INPUT_MODE, &mode));
    CHECK(mode.header.structSize == sizeof(ol_event_input_mode));
    CHECK(mode.mode == OL_INPUT_MODE_CONTROLLER && mode.previous == OL_INPUT_MODE_KBM);
    ol_event_pad_button pad{};
    CHECK(f.rec.Last(OL_EVENT_CONTROLLER_BUTTON, &pad));
    CHECK(pad.button == OL_PAD_A && pad.down == 1);

    ol_controller_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api->getControllerState(kPluginA, &s) == OL_OK);
    CHECK(s.structSize == sizeof(ol_controller_state));
    CHECK(s.inputMode == OL_INPUT_MODE_CONTROLLER && s.padType == OL_PAD_TYPE_PLAYSTATION);
    CHECK(s.buttons == OL_PAD_A);
    CHECK(s.leftX == 0.5f && s.leftY == -0.25f && s.rightY == 1.0f && s.leftTrigger == 0.75f);
    CHECK(!OL_HANDLE_IS_NULL(s.focused) && !OL_HANDLE_IS_NULL(s.hovered));
    const uint64_t focused = s.focused.value;
    const uint64_t hovered = s.hovered.value;
    s.structSize = sizeof(s);
    CHECK(f.api->getControllerState(kPluginA, &s) == OL_OK);
    CHECK(s.focused.value == focused && s.hovered.value == hovered); /* stable handles */

    /* Mouse activity switches back. */
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pointer(1, 1, 0, 0);
    CHECK(f.rec.Last(OL_EVENT_INPUT_MODE, &mode));
    CHECK(mode.mode == OL_INPUT_MODE_KBM && mode.previous == OL_INPUT_MODE_CONTROLLER);
    CHECK(f.rec.Count(OL_EVENT_INPUT_MODE) == 2);

    /* Short caller struct: fields past structSize stay untouched. */
    unsigned char buf[sizeof(ol_controller_state)];
    std::memset(buf, 0xCD, sizeof(buf));
    const uint32_t shortSize = static_cast<uint32_t>(offsetof(ol_controller_state, buttons));
    std::memcpy(buf, &shortSize, sizeof(shortSize));
    CHECK(f.api->getControllerState(kPluginA, reinterpret_cast<ol_controller_state*>(buf)) == OL_OK);
    CHECK(buf[shortSize] == 0xCD);
    uint32_t inputMode = 0;
    std::memcpy(&inputMode, buf + offsetof(ol_controller_state, inputMode), sizeof(inputMode));
    CHECK(inputMode == OL_INPUT_MODE_KBM);

    /* An unknown mode from the host is ignored with a log line. */
    const size_t logs = f.rec.logs.size();
    f.svc.OnInputModeChanged(9, OL_INPUT_MODE_KBM);
    CHECK(f.rec.Count(OL_EVENT_INPUT_MODE) == 2);
    CHECK(f.rec.logs.size() == logs + 1);
}

/* [IN-06] Chords: on press, after a hold, by context; names, user rebinding. */
void test_in06_chords() {
    Fixture f;
    int portal = 0, hold = 0, menu = 0;
    ol_chord_desc d = Chord("demo.portal", OL_PAD_LB | OL_PAD_A, 0, OL_PAD_CTX_WORLD, &portal);
    ol_input_rule r1{};
    CHECK(f.api->registerChord(kPluginA, &d, &r1) == OL_OK);
    ol_chord_desc h = Chord("demo.hold", OL_PAD_BACK, 500, OL_PAD_CTX_ALL, &hold);
    ol_input_rule r2{};
    CHECK(f.api->registerChord(kPluginA, &h, &r2) == OL_OK);
    ol_chord_desc m = Chord("demo.menu", OL_PAD_START | OL_PAD_Y, 0, OL_PAD_CTX_MENUS, &menu);
    ol_input_rule r3{};
    CHECK(f.api->registerChord(kPluginB, &m, &r3) == OL_OK);
    CHECK(ol_fakegame_controller_chord_count() == 3);

    /* LB then A: fires once on the press that completes the chord. */
    ol_fakegame_controller_pad(OL_PAD_LB, 1);
    CHECK(portal == 0);
    ol_fakegame_controller_pad(OL_PAD_A, 1);
    CHECK(portal == 1);
    ol_fakegame_controller_pad(OL_PAD_X, 1); /* still held: no repeat */
    CHECK(portal == 1);
    ol_fakegame_controller_pad(OL_PAD_X, 0);
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pad(OL_PAD_A, 1);
    CHECK(portal == 2);
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pad(OL_PAD_LB, 0);

    /* A hold chord needs holdMs. */
    ol_fakegame_controller_pad(OL_PAD_BACK, 1);
    ol_fakegame_controller_tick(200);
    CHECK(hold == 0);
    ol_fakegame_controller_tick(300);
    CHECK(hold == 1);
    ol_fakegame_controller_tick(1000);
    CHECK(hold == 1);
    ol_fakegame_controller_pad(OL_PAD_BACK, 0);

    /* Contexts: the menu chord only in menus, the portal chord only in the world. */
    ol_fakegame_controller_pad(OL_PAD_START, 1);
    ol_fakegame_controller_pad(OL_PAD_Y, 1);
    CHECK(menu == 0);
    ol_fakegame_controller_pad(OL_PAD_Y, 0);
    ol_fakegame_controller_pad(OL_PAD_START, 0);
    ol_fakegame_controller_set_ui(OL_STOCK_UI_OPTIONS, 1ull << OL_STOCK_UI_OPTIONS, 1.0f, OL_BLOCK_MENU, 0);
    ol_fakegame_controller_pad(OL_PAD_START, 1);
    ol_fakegame_controller_pad(OL_PAD_Y, 1);
    CHECK(menu == 1);
    ol_fakegame_controller_pad(OL_PAD_LB, 1);
    ol_fakegame_controller_pad(OL_PAD_A, 1);
    CHECK(portal == 2);
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pad(OL_PAD_LB, 0);
    ol_fakegame_controller_pad(OL_PAD_Y, 0);
    ol_fakegame_controller_pad(OL_PAD_START, 0);
    ol_fakegame_controller_set_ui(OL_STOCK_UI_NONE, 0, 1.0f, 0, 0);

    /* The user rebinds a chord by name in the settings. */
    f.svc.SetUserChordBinding("demo.portal", OL_PAD_RB | OL_PAD_B, 0);
    CHECK(ol_fakegame_controller_chord_buttons(0) == (OL_PAD_RB | OL_PAD_B));
    ol_fakegame_controller_pad(OL_PAD_LB, 1);
    ol_fakegame_controller_pad(OL_PAD_A, 1);
    CHECK(portal == 2);
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pad(OL_PAD_LB, 0);
    ol_fakegame_controller_pad(OL_PAD_RB, 1);
    ol_fakegame_controller_pad(OL_PAD_B, 1);
    CHECK(portal == 3);
    ol_fakegame_controller_pad(OL_PAD_B, 0);
    ol_fakegame_controller_pad(OL_PAD_RB, 0);
    f.svc.SetUserChordBinding("demo.portal", 0, 0);
    CHECK(ol_fakegame_controller_chord_buttons(0) == (OL_PAD_LB | OL_PAD_A));
    CHECK(ol_fakegame_controller_chord_hold(1) == 500);

    /* Names are unique across plugins; validation. */
    ol_input_rule dup{};
    ol_chord_desc again = Chord("demo.portal", OL_PAD_X, 0, OL_PAD_CTX_WORLD, &portal);
    CHECK(f.api->registerChord(kPluginB, &again, &dup) == OL_ERR_CONFLICT);
    ol_chord_desc bad = Chord("bad name", OL_PAD_X, 0, OL_PAD_CTX_WORLD, &portal);
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", 0, 0, OL_PAD_CTX_WORLD, &portal);
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", 1u << 16, 0, OL_PAD_CTX_WORLD, &portal);
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", OL_PAD_X, 0, 0, &portal);
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", OL_PAD_X, 0, 0x8, &portal);
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", OL_PAD_X, 0, OL_PAD_CTX_WORLD, &portal);
    bad.callback = nullptr;
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_INVALID_ARG);
    bad = Chord("ok.name", OL_PAD_X, 0, OL_PAD_CTX_WORLD, &portal);
    bad.structSize = OL_CHORD_DESC_V1_SIZE - 8;
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_ERR_BAD_STRUCT_SIZE);
    bad.structSize = OL_CHORD_DESC_V1_SIZE;
    bad.label = nullptr; /* no label is fine */
    CHECK(f.api->registerChord(kPluginA, &bad, &dup) == OL_OK);

    /* Removing a chord takes it out of the host's table; the old index never fires it. */
    CHECK(f.api->removeRule(kPluginA, r1) == OL_OK);
    CHECK(ol_fakegame_controller_chord_count() == 3);
    ol_fakegame_controller_pad(OL_PAD_LB, 1);
    ol_fakegame_controller_pad(OL_PAD_A, 1);
    CHECK(portal == 3);
    ol_fakegame_controller_pad(OL_PAD_A, 0);
    ol_fakegame_controller_pad(OL_PAD_LB, 0);
    f.svc.OnChordFired(99); /* out of range: ignored */
}

/* [IN-06] Remaps and suppression, merged by priority per button and context. */
void test_in06_remaps() {
    Fixture f;
    ol_input_rule lo{}, hi{}, sup{};
    ol_pad_remap_desc d = Remap(OL_PAD_A, OL_PAD_X, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &lo) == OL_OK);
    CHECK(ol_fakegame_controller_pad(OL_PAD_A, 1) == OL_PAD_X);
    ol_fakegame_controller_pad(OL_PAD_A, 0);

    /* A higher priority wins in the world; panels keep the lower one. */
    d = Remap(OL_PAD_A, OL_PAD_Y, OL_PAD_CTX_WORLD, 5);
    CHECK(f.api->addRemap(kPluginB, &d, &hi) == OL_OK);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_WORLD) == OL_PAD_Y);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_PANELS) == OL_PAD_X);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_MENUS) == OL_PAD_X);
    CHECK(ol_fakegame_controller_pad(OL_PAD_A, 1) == OL_PAD_Y);
    ol_fakegame_controller_pad(OL_PAD_A, 0);

    /* Equal priority: the newest record wins. Suppression (to = 0). */
    d = Remap(OL_PAD_A, 0, OL_PAD_CTX_WORLD, 5);
    CHECK(f.api->addRemap(kPluginA, &d, &sup) == OL_OK);
    CHECK(ol_fakegame_controller_pad(OL_PAD_A, 1) == 0);
    ol_controller_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api->getControllerState(kPluginA, &s) == OL_OK);
    CHECK(s.buttons == 0); /* the game never saw it */

    /* Removing a record restores what lies below. */
    CHECK(f.api->removeRule(kPluginA, sup) == OL_OK);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_WORLD) == OL_PAD_Y);
    CHECK(f.api->removeRule(kPluginB, hi) == OL_OK);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_WORLD) == OL_PAD_X);
    CHECK(ol_fakegame_controller_remap_count() == 1); /* contexts merged into one entry */
    CHECK(f.api->removeRule(kPluginA, lo) == OL_OK);
    CHECK(ol_fakegame_controller_remap_count() == 0);
    CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_WORLD) == OL_PAD_A);

    /* Validation. */
    ol_input_rule r{};
    d = Remap(OL_PAD_A | OL_PAD_B, OL_PAD_X, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Remap(OL_PAD_A, OL_PAD_X | OL_PAD_Y, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Remap(OL_PAD_A, OL_PAD_A, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Remap(OL_PAD_A, OL_PAD_B, 0, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Remap(1u << 20, OL_PAD_B, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Remap(OL_PAD_A, OL_PAD_B, OL_PAD_CTX_ALL, 0);
    d.structSize = OL_PAD_REMAP_DESC_V1_SIZE - 4;
    CHECK(f.api->addRemap(kPluginA, &d, &r) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api->addRemap(kPluginA, nullptr, &r) == OL_ERR_INVALID_ARG);
}

/* [IN-06] Button hints: labels by priority; "" hides the stock hint. */
void test_in06_hints() {
    Fixture f;
    CHECK(ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_WORLD) == nullptr);
    ol_input_rule a{}, b{}, c{};
    ol_pad_hint_desc d = Hint(OL_PAD_Y, "Loot", OL_PAD_CTX_WORLD | OL_PAD_CTX_PANELS, 0);
    CHECK(f.api->setHint(kPluginA, &d, &a) == OL_OK);
    const char* label = ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_WORLD);
    CHECK(label != nullptr && std::strcmp(label, "Loot") == 0);
    d = Hint(OL_PAD_Y, "Sort", OL_PAD_CTX_PANELS, 3);
    CHECK(f.api->setHint(kPluginB, &d, &b) == OL_OK);
    label = ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_PANELS);
    CHECK(label != nullptr && std::strcmp(label, "Sort") == 0);
    label = ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_WORLD);
    CHECK(label != nullptr && std::strcmp(label, "Loot") == 0);
    d = Hint(OL_PAD_Y, "", OL_PAD_CTX_WORLD, 9);
    CHECK(f.api->setHint(kPluginB, &d, &c) == OL_OK);
    label = ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_WORLD);
    CHECK(label != nullptr && label[0] == '\0');
    CHECK(f.api->removeRule(kPluginB, c) == OL_OK);
    label = ol_fakegame_controller_hint(OL_PAD_Y, OL_PAD_CTX_WORLD);
    CHECK(label != nullptr && std::strcmp(label, "Loot") == 0);

    ol_input_rule r{};
    d = Hint(OL_PAD_Y, nullptr, OL_PAD_CTX_WORLD, 0);
    CHECK(f.api->setHint(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    std::string longLabel(300, 'x');
    d = Hint(OL_PAD_Y, longLabel.c_str(), OL_PAD_CTX_WORLD, 0);
    CHECK(f.api->setHint(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Hint(OL_PAD_Y | OL_PAD_X, "x", OL_PAD_CTX_WORLD, 0);
    CHECK(f.api->setHint(kPluginA, &d, &r) == OL_ERR_INVALID_ARG);
    d = Hint(OL_PAD_Y, "x", OL_PAD_CTX_WORLD, 0);
    d.structSize = 8;
    CHECK(f.api->setHint(kPluginA, &d, &r) == OL_ERR_BAD_STRUCT_SIZE);
}

/* [IN-07] Panel navigation decisions. A widget bridge maps host ids. */
struct WidgetMap {
    static uint64_t ToHandle(void*, uint64_t hostId) noexcept { return hostId == 0 ? 0 : hostId + 5000; }
    static uint64_t ToHost(void*, uint64_t handle) noexcept { return handle > 5000 ? handle - 5000 : 0; }
};

struct NavPlan {
    uint32_t decision = OL_DECIDE_PASS;
    uint64_t target = 0;
    ol_nav_query seen{};
    int calls = 0;
};

uint32_t OL_CALL NavCb(const ol_nav_query* q, ol_widget* out, void* ud) noexcept {
    auto* p = static_cast<NavPlan*>(ud);
    ++p->calls;
    p->seen = *q;
    if (p->decision == OL_DECIDE_HANDLED) out->value = p->target;
    return p->decision;
}

void test_in07_navigation() {
    Fixture f;
    HandleBridge wb;
    wb.toHandle = &WidgetMap::ToHandle;
    wb.toHostKey = &WidgetMap::ToHost;
    f.svc.SetWidgetBridge(&wb);

    /* Stock: right from 101 goes to 102. */
    CHECK(ol_fakegame_controller_navigate(OL_NAV_RIGHT, 100, 101) == 102);

    NavPlan plan;
    ol_input_rule r{};
    CHECK(f.api->addNavigationHook(kPluginA, 0, NavCb, &plan, &r) == OL_OK);
    CHECK((ol_fakegame_controller_active_mask() & (1u << 2)) != 0);
    CHECK(ol_fakegame_controller_navigate(OL_NAV_DOWN, 100, 101) == 104);
    CHECK(plan.calls == 1);
    CHECK(plan.seen.structSize == sizeof(ol_nav_query) && plan.seen.direction == OL_NAV_DOWN);
    CHECK(plan.seen.panel.value == 5100 && plan.seen.from.value == 5101 && plan.seen.proposed.value == 5104);

    /* Wrap around: right from the last column goes to the first. */
    plan.decision = OL_DECIDE_HANDLED;
    plan.target = 5101 + 3;
    CHECK(ol_fakegame_controller_navigate(OL_NAV_RIGHT, 100, 106) == 104);

    /* Nowhere to go in stock, but the plugin moves focus. */
    plan.target = 5109;
    CHECK(ol_fakegame_controller_navigate(OL_NAV_UP, 100, 101) == 109);

    /* CONSUME is not allowed here: PASS plus a log line. */
    const size_t logs = f.rec.logs.size();
    plan.decision = OL_DECIDE_CONSUME;
    CHECK(ol_fakegame_controller_navigate(OL_NAV_RIGHT, 100, 101) == 102);
    CHECK(f.rec.logs.size() == logs + 1);
    /* HANDLED with a null or unknown target: PASS plus a log line. */
    plan.decision = OL_DECIDE_HANDLED;
    plan.target = 0;
    CHECK(ol_fakegame_controller_navigate(OL_NAV_RIGHT, 100, 101) == 102);
    plan.target = 42;
    CHECK(ol_fakegame_controller_navigate(OL_NAV_RIGHT, 100, 101) == 102);
    CHECK(f.rec.logs.size() == logs + 3);

    /* The focused element in the controller state uses the same handles. */
    ol_controller_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api->getControllerState(kPluginA, &s) == OL_OK);
    CHECK(s.focused.value == 5102);
}

/* [IN-08] Interact priority and aim. */
struct ScorePlan {
    uint32_t decision;
    int32_t score;
    ol_unit seen;
};

uint32_t OL_CALL InteractCb(const ol_interact_query* q, int32_t* out, void* ud) noexcept {
    auto* p = static_cast<ScorePlan*>(ud);
    p->seen = q->candidate;
    if (p->decision == OL_DECIDE_HANDLED) *out = q->score + p->score;
    return p->decision;
}

struct AimPlan {
    uint32_t decision = OL_DECIDE_PASS;
    bool toPosition = false;
    ol_unit unit{};
    ol_aim_query seen{};
};

uint32_t OL_CALL AimCb(const ol_aim_query* q, ol_unit* outTarget, int32_t* x, int32_t* y, void* ud) noexcept {
    auto* p = static_cast<AimPlan*>(ud);
    p->seen = *q;
    if (p->decision == OL_DECIDE_HANDLED) {
        if (p->toPosition) {
            *outTarget = ol_unit{0};
            *x = q->worldX + 10;
            *y = q->worldY - 10;
        } else {
            *outTarget = p->unit;
        }
    }
    return p->decision;
}

void test_in08_interact_and_aim() {
    Fixture f;
    ScorePlan sp{OL_DECIDE_HANDLED, 50, {}};
    ol_input_rule ri{};
    CHECK(f.api->addInteractHook(kPluginA, 0, InteractCb, &sp, &ri) == OL_OK);
    int32_t score = 10;
    const ol_unit_ref shrine{2, 77};
    CHECK(ol_fakegame_controller_interact(shrine, &score) == OL_DECIDE_HANDLED);
    CHECK(score == 60);
    CHECK(!OL_HANDLE_IS_NULL(sp.seen));
    sp.decision = OL_DECIDE_CONSUME; /* never pick this candidate */
    score = 10;
    CHECK(ol_fakegame_controller_interact(shrine, &score) == OL_DECIDE_CONSUME);
    CHECK(score == 10);
    sp.decision = OL_DECIDE_PASS;
    CHECK(ol_fakegame_controller_interact(shrine, &score) == OL_DECIDE_PASS);

    AimPlan ap;
    ol_input_rule ra{};
    CHECK(f.api->addAimHook(kPluginA, 0, AimCb, &ap, &ra) == OL_OK);
    CHECK((ol_fakegame_controller_active_mask() & ((1u << 3) | (1u << 4))) == ((1u << 3) | (1u << 4)));
    ol_unit_ref target{OL_UNIT_MONSTER, 2};
    int32_t x = 50, y = 60;
    CHECK(ol_fakegame_controller_aim(36, 0.5f, -0.5f, &target, &x, &y) == OL_DECIDE_PASS);
    CHECK(ap.seen.structSize == sizeof(ol_aim_query) && ap.seen.skillId == 36);
    CHECK(ap.seen.stickX == 0.5f && ap.seen.stickY == -0.5f && ap.seen.worldX == 50);
    CHECK(!OL_HANDLE_IS_NULL(ap.seen.proposed));

    /* Retarget to a position. */
    ap.decision = OL_DECIDE_HANDLED;
    ap.toPosition = true;
    CHECK(ol_fakegame_controller_aim(36, 0.5f, -0.5f, &target, &x, &y) == OL_DECIDE_HANDLED);
    CHECK(target.type == 0 && target.id == 0 && x == 60 && y == 50);

    /* Retarget to the unit the interact hook saw (the shrine). */
    ap.toPosition = false;
    ap.unit = sp.seen;
    target = ol_unit_ref{OL_UNIT_MONSTER, 2};
    CHECK(ol_fakegame_controller_aim(36, 0.0f, 0.0f, &target, &x, &y) == OL_DECIDE_HANDLED);
    CHECK(target.type == 2 && target.id == 77);

    /* A stale unit handle or CONSUME is PASS plus a log line. */
    const size_t logs = f.rec.logs.size();
    ap.unit = ol_unit{0xBEEF};
    CHECK(ol_fakegame_controller_aim(36, 0.0f, 0.0f, &target, &x, &y) == OL_DECIDE_PASS);
    ap.decision = OL_DECIDE_CONSUME;
    CHECK(ol_fakegame_controller_aim(36, 0.0f, 0.0f, &target, &x, &y) == OL_DECIDE_PASS);
    CHECK(f.rec.logs.size() == logs + 2);
}

/* [IN-09] Test input: off unless the loader settings allow it; queued to the next frame. */
void test_in09_test_input() {
    Fixture f;
    ol_test_input in{};
    in.structSize = OL_TEST_INPUT_V1_SIZE;
    in.kind = OL_TEST_INPUT_PAD;
    in.button = OL_PAD_A;
    in.down = 1;
    CHECK(f.api->injectTestInput(kPluginA, &in) == OL_ERR_DENIED);
    CHECK(ol_fakegame_controller_frame() == 0);

    f.svc.SetAllowTestInput(true);
    CHECK(f.api->injectTestInput(kPluginA, &in) == OL_OK);
    CHECK(ol_fakegame_controller_input_mode() == OL_INPUT_MODE_KBM); /* not yet: queued */
    CHECK(ol_fakegame_controller_frame() == 1);
    CHECK(ol_fakegame_controller_input_mode() == OL_INPUT_MODE_CONTROLLER);
    ol_event_pad_button pad{};
    CHECK(f.rec.Last(OL_EVENT_CONTROLLER_BUTTON, &pad));
    CHECK(pad.button == OL_PAD_A && pad.down == 1);

    /* A world action goes through the hooks like real input. */
    Calls c;
    ol_input_rule r{};
    CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &c, &r) == OL_OK);
    ol_test_input act{};
    act.structSize = OL_TEST_INPUT_V1_SIZE;
    act.kind = OL_TEST_INPUT_ACTION;
    act.action.structSize = sizeof(ol_world_action);
    act.action.kind = OL_WORLD_ACTION_INTERACT;
    act.action.worldX = 12;
    act.action.worldY = 34;
    CHECK(f.api->injectTestInput(kPluginA, &act) == OL_OK);
    ol_test_input wheel{};
    wheel.structSize = OL_TEST_INPUT_V1_SIZE;
    wheel.kind = OL_TEST_INPUT_WHEEL;
    wheel.x = 9;
    wheel.y = 9;
    wheel.wheel = 240;
    CHECK(f.api->injectTestInput(kPluginA, &wheel) == OL_OK);
    ol_test_input click{};
    click.structSize = OL_TEST_INPUT_V1_SIZE;
    click.kind = OL_TEST_INPUT_POINTER;
    click.button = 4;
    click.down = 1;
    click.x = 10;
    click.y = 11;
    CHECK(f.api->injectTestInput(kPluginA, &click) == OL_OK);
    CHECK(ol_fakegame_controller_frame() == 3);
    CHECK(c.count == 1 && c.seen.kind == OL_WORLD_ACTION_INTERACT && c.seen.worldX == 12);
    ol_pointer_state ps{};
    ps.structSize = sizeof(ps);
    CHECK(f.api->getPointerState(kPluginA, &ps) == OL_OK);
    CHECK(ps.wheelTotal == 240 && ps.buttons == (1u << 3) && ps.x == 10);

    /* Validation. */
    ol_test_input bad = in;
    bad.structSize = OL_TEST_INPUT_V1_SIZE - 1;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    bad = in;
    bad.kind = 77;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_INVALID_ARG);
    bad = in;
    bad.button = OL_PAD_A | OL_PAD_B;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_INVALID_ARG);
    bad = click;
    bad.button = 6;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_INVALID_ARG);
    bad = act;
    bad.action.structSize = 4;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    bad = act;
    bad.action.kind = 0;
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_INVALID_ARG);
    bad = act;
    bad.action.target = ol_unit{0x5151};
    CHECK(f.api->injectTestInput(kPluginA, &bad) == OL_ERR_STALE_HANDLE);
    CHECK(f.api->injectTestInput(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(ol_fakegame_controller_frame() == 0);

    f.svc.SetAllowTestInput(false);
    CHECK(f.api->injectTestInput(kPluginA, &in) == OL_ERR_DENIED);
}

/* [IN-10] Whether the UI blocks world input now. */
void test_in10_input_block() {
    Fixture f;
    uint32_t reasons = 0xFFFF;
    CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_OK);
    CHECK(reasons == 0);
    ol_fakegame_controller_set_ui(OL_STOCK_UI_STASH, 1ull << OL_STOCK_UI_STASH, 1.0f,
                                  OL_BLOCK_PANEL | OL_BLOCK_CURSOR_ITEM, 0);
    CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_OK);
    CHECK(reasons == (OL_BLOCK_PANEL | OL_BLOCK_CURSOR_ITEM));
    CHECK(f.api->getInputBlock(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

/* [UI-05] Which stock UI mode is open, the UI scale, and the change event. */
void test_ui05_stock_ui() {
    Fixture f;
    const uint64_t open = (1ull << OL_STOCK_UI_VENDOR) | (1ull << OL_STOCK_UI_INVENTORY);
    ol_fakegame_controller_set_ui(OL_STOCK_UI_VENDOR, open, 1.25f, OL_BLOCK_PANEL, 0);
    ol_event_stock_ui e{};
    CHECK(f.rec.Last(OL_EVENT_STOCK_UI_MODE, &e));
    CHECK(e.header.structSize == sizeof(ol_event_stock_ui));
    CHECK(e.state.structSize == sizeof(ol_stock_ui_state));
    CHECK(e.state.primary == OL_STOCK_UI_VENDOR && e.state.openMask == open && e.state.uiScale == 1.25f);

    ol_stock_ui_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api->getStockUiState(kPluginA, &s) == OL_OK);
    CHECK(s.structSize == sizeof(ol_stock_ui_state));
    CHECK(s.primary == OL_STOCK_UI_VENDOR && s.openMask == open && s.uiScale == 1.25f);

    /* A caller that knows only primary. */
    ol_stock_ui_state small{};
    small.structSize = static_cast<uint32_t>(offsetof(ol_stock_ui_state, openMask));
    small.uiScale = 9.0f;
    CHECK(f.api->getStockUiState(kPluginA, &small) == OL_OK);
    CHECK(small.structSize == offsetof(ol_stock_ui_state, openMask));
    CHECK(small.primary == OL_STOCK_UI_VENDOR && small.uiScale == 9.0f);

    /* A short state from the host still yields a full event. */
    ol_stock_ui_state shortState{};
    shortState.structSize = static_cast<uint32_t>(offsetof(ol_stock_ui_state, openMask));
    shortState.primary = OL_STOCK_UI_AUTOMAP;
    f.svc.OnStockUiChanged(&shortState);
    CHECK(f.rec.Last(OL_EVENT_STOCK_UI_MODE, &e));
    CHECK(e.state.primary == OL_STOCK_UI_AUTOMAP && e.state.openMask == 0);
    CHECK(f.api->getStockUiState(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

/* No backend, a partial backend, a failed bindCore, no service: clean OL_ERR_UNSUPPORTED. */
void test_graceful_degradation() {
    {
        Fixture f(false);
        CHECK(!f.svc.CoreBound());
        ol_pointer_state ps{};
        ps.structSize = sizeof(ps);
        CHECK(f.api->getPointerState(kPluginA, &ps) == OL_ERR_UNSUPPORTED);
        ol_skill_binding b{};
        b.structSize = sizeof(b);
        CHECK(f.api->getSkillBinding(kPluginA, OL_SKILL_SLOT_LEFT, 0, &b) == OL_ERR_UNSUPPORTED);
        CHECK(f.api->setSkillBinding(kPluginA, OL_SKILL_SLOT_LEFT, 0, 1) == OL_ERR_UNSUPPORTED);
        uint32_t n = 0;
        CHECK(f.api->enumSkillBindings(kPluginA, nullptr, 0, &n) == OL_ERR_UNSUPPORTED);
        ol_controller_state cs{};
        cs.structSize = sizeof(cs);
        CHECK(f.api->getControllerState(kPluginA, &cs) == OL_ERR_UNSUPPORTED);
        int counter = 0;
        ol_chord_desc c = Chord("x.y", OL_PAD_A, 0, OL_PAD_CTX_ALL, &counter);
        ol_input_rule r{};
        CHECK(f.api->registerChord(kPluginA, &c, &r) == OL_ERR_UNSUPPORTED);
        ol_pad_remap_desc rd = Remap(OL_PAD_A, OL_PAD_B, OL_PAD_CTX_ALL, 0);
        CHECK(f.api->addRemap(kPluginA, &rd, &r) == OL_ERR_UNSUPPORTED);
        ol_pad_hint_desc hd = Hint(OL_PAD_A, "a", OL_PAD_CTX_ALL, 0);
        CHECK(f.api->setHint(kPluginA, &hd, &r) == OL_ERR_UNSUPPORTED);
        Calls calls;
        CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &r) == OL_ERR_UNSUPPORTED);
        NavPlan np;
        CHECK(f.api->addNavigationHook(kPluginA, 0, NavCb, &np, &r) == OL_ERR_UNSUPPORTED);
        ScorePlan sp{OL_DECIDE_PASS, 0, {}};
        CHECK(f.api->addInteractHook(kPluginA, 0, InteractCb, &sp, &r) == OL_ERR_UNSUPPORTED);
        AimPlan ap;
        CHECK(f.api->addAimHook(kPluginA, 0, AimCb, &ap, &r) == OL_ERR_UNSUPPORTED);
        ol_key_hook_desc kd{};
        kd.structSize = OL_KEY_HOOK_DESC_V1_SIZE;
        kd.flags = OL_KEY_HOOK_IN_TEXT;
        kd.callback = KeyCb;
        ol_input_hook kh{};
        CHECK(f.api->addKeyHookEx(kPluginA, &kd, &kh) == OL_ERR_UNSUPPORTED);
        kd.flags = 0; /* a plain ex hook only needs the shared chain */
        CHECK(f.api->addKeyHookEx(kPluginA, &kd, &kh) == OL_OK);
        f.svc.SetAllowTestInput(true);
        ol_test_input ti{};
        ti.structSize = OL_TEST_INPUT_V1_SIZE;
        ti.kind = OL_TEST_INPUT_KEY;
        CHECK(f.api->injectTestInput(kPluginA, &ti) == OL_ERR_UNSUPPORTED);
        uint32_t reasons = 0;
        CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_ERR_UNSUPPORTED);
        ol_stock_ui_state su{};
        su.structSize = sizeof(su);
        CHECK(f.api->getStockUiState(kPluginA, &su) == OL_ERR_UNSUPPORTED);
        CHECK(f.api->removeRule(kPluginA, ol_input_rule{1}) == OL_ERR_STALE_HANDLE);
        CHECK(f.svc.RuleCount() == 0);
    }
    {
        /* A host that fills only the table up to getPointerState: later slots are NULL. */
        Fixture f(false);
        ol_controller_backend partial = ol_fakegame_controller_backend;
        partial.structSize = static_cast<uint32_t>(offsetof(ol_controller_backend, getSkillBinding));
        CHECK(f.svc.SetBackend(&partial, nullptr) == OL_OK);
        ol_pointer_state ps{};
        ps.structSize = sizeof(ps);
        CHECK(f.api->getPointerState(kPluginA, &ps) == OL_OK);
        ol_controller_state cs{};
        cs.structSize = sizeof(cs);
        CHECK(f.api->getControllerState(kPluginA, &cs) == OL_ERR_UNSUPPORTED);
        int counter = 0;
        ol_chord_desc c = Chord("x.y", OL_PAD_A, 0, OL_PAD_CTX_ALL, &counter);
        ol_input_rule r{};
        CHECK(f.api->registerChord(kPluginA, &c, &r) == OL_ERR_UNSUPPORTED);
        Calls calls;
        CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &r) == OL_OK); /* bindCore ran */

        ol_controller_backend tiny = ol_fakegame_controller_backend;
        tiny.structSize = 4;
        CHECK(f.svc.SetBackend(&tiny, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
        ol_controller_backend reserved = ol_fakegame_controller_backend;
        reserved.reserved = 1;
        CHECK(f.svc.SetBackend(&reserved, nullptr) == OL_ERR_INVALID_ARG);
    }
    {
        /* bindCore fails: getters still work, decision hooks are unavailable. */
        Fixture f(false);
        ol_fakegame_controller_set_bind_result(OL_ERR_INTERNAL);
        CHECK(f.svc.SetBackend(&ol_fakegame_controller_backend, nullptr) == OL_ERR_INTERNAL);
        CHECK(!f.svc.CoreBound());
        CHECK(f.rec.logs.size() == 1);
        uint32_t reasons = 1;
        CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_OK);
        Calls calls;
        ol_input_rule r{};
        CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &r) == OL_ERR_UNSUPPORTED);
        /* Remaps need no core hook. */
        ol_pad_remap_desc rd = Remap(OL_PAD_A, OL_PAD_B, OL_PAD_CTX_ALL, 0);
        CHECK(f.api->addRemap(kPluginA, &rd, &r) == OL_OK);
        CHECK(ol_fakegame_controller_remap_of(OL_PAD_A, OL_PAD_CTX_WORLD) == OL_PAD_B);
    }
    {
        /* Unbinding keeps the rules; the next backend receives them. */
        Fixture f;
        ol_pad_remap_desc rd = Remap(OL_PAD_X, OL_PAD_Y, OL_PAD_CTX_ALL, 0);
        ol_input_rule r{};
        CHECK(f.api->addRemap(kPluginA, &rd, &r) == OL_OK);
        CHECK(f.svc.SetBackend(nullptr, nullptr) == OL_OK);
        ol_fakegame_controller_reset();
        CHECK(ol_fakegame_controller_remap_count() == 0);
        CHECK(f.svc.SetBackend(&ol_fakegame_controller_backend, nullptr) == OL_OK);
        CHECK(ol_fakegame_controller_remap_count() == 1);
    }
    {
        /* The table outlives its service: calls answer OL_ERR_UNSUPPORTED. */
        ol_controller_api copy{};
        {
            ControllerService svc;
            copy = *svc.Table();
        }
        uint32_t reasons = 0;
        CHECK(copy.getInputBlock(kPluginA, &reasons) == OL_ERR_UNSUPPORTED);
        CHECK(copy.removeRule(kPluginA, ol_input_rule{1}) == OL_ERR_UNSUPPORTED);
    }
}

/* ---- Re-entrancy ----------------------------------------------------------- */

struct Reentry {
    const ol_controller_api* api = nullptr;
    ol_input_rule self{};
    ol_input_rule victim{};
    ol_input_rule added{};
    int calls = 0;
    int victimCalls = 0;
    int chordCalls = 0;
    ol_result removeSelf = 1;
    ol_result removeVictim = 1;
    ol_result addResult = 1;
    ol_result queryResult = 1;
};

uint32_t OL_CALL VictimCb(const ol_world_action*, ol_world_action*, void* ud) noexcept {
    ++static_cast<Reentry*>(ud)->victimCalls;
    return OL_DECIDE_PASS;
}

/* Removes itself and a later link, registers a new rule, queries the service. */
uint32_t OL_CALL ReentrantCb(const ol_world_action*, ol_world_action*, void* ud) noexcept {
    auto* r = static_cast<Reentry*>(ud);
    ++r->calls;
    r->removeVictim = r->api->removeRule(kPluginA, r->victim);
    r->removeSelf = r->api->removeRule(kPluginA, r->self);
    r->addResult = r->api->addWorldActionHook(kPluginA, 100, VictimCb, r, &r->added);
    uint32_t reasons = 0;
    r->queryResult = r->api->getInputBlock(kPluginA, &reasons);
    return OL_DECIDE_PASS;
}

/* A chord callback that replaces the chord table from inside the dispatch. */
void OL_CALL ReentrantChordCb(void* ud) noexcept {
    auto* r = static_cast<Reentry*>(ud);
    ++r->chordCalls;
    r->removeSelf = r->api->removeRule(kPluginA, r->self);
    ol_chord_desc d{};
    d.structSize = OL_CHORD_DESC_V1_SIZE;
    d.buttons = OL_PAD_X;
    d.contexts = OL_PAD_CTX_ALL;
    d.name = "reentry.next";
    d.label = "";
    d.callback = ChordCb;
    d.userData = &r->victimCalls;
    r->addResult = r->api->registerChord(kPluginA, &d, &r->added);
}

/* A backend whose setChords calls back into the service (a host that reads
 * state or registers while it applies a table). */
struct ReentrantBackend {
    static ControllerService* svc;
    static int depth;
    static bool done;
    static int pushes;
    static ol_result inner;
    static int32_t OL_CALL SetChords(const ol_chord_desc* c, uint32_t n, void* ud) noexcept {
        ++pushes;
        const int32_t rc = ol_fakegame_controller_backend.setChords(c, n, ud);
        if (depth == 0 && !done && svc != nullptr) {
            ++depth;
            done = true;
            ol_pad_remap_desc rd = Remap(OL_PAD_DPAD_UP, OL_PAD_DPAD_DOWN, OL_PAD_CTX_ALL, 0);
            ol_input_rule r{};
            inner = svc->Table()->addRemap(ol_plugin{99}, &rd, &r);
            --depth;
        }
        return rc;
    }
};
ControllerService* ReentrantBackend::svc = nullptr;
int ReentrantBackend::depth = 0;
bool ReentrantBackend::done = false;
int ReentrantBackend::pushes = 0;
ol_result ReentrantBackend::inner = 1;

void test_reentrant_callbacks() {
    {
        Fixture f;
        Reentry r;
        r.api = f.api;
        CHECK(f.api->addWorldActionHook(kPluginA, 0, ReentrantCb, &r, &r.self) == OL_OK);
        CHECK(f.api->addWorldActionHook(kPluginA, 5, VictimCb, &r, &r.victim) == OL_OK);
        const ol_controller_be_action move = MakeAction(OL_WORLD_ACTION_MOVE, 1, 2);
        ol_controller_be_action applied{};
        CHECK(ol_fakegame_controller_world_action(&move, &applied) == OL_DECIDE_PASS);
        CHECK(r.calls == 1);
        CHECK(r.removeSelf == OL_OK && r.removeVictim == OL_OK && r.addResult == OL_OK && r.queryResult == OL_OK);
        CHECK(r.victimCalls == 0); /* removed during the dispatch: never runs */
        CHECK(f.svc.RuleCount() == 1);
        ol_fakegame_controller_world_action(&move, &applied);
        CHECK(r.calls == 1 && r.victimCalls == 1); /* the rule added during the dispatch runs next time */
    }
    {
        Fixture f;
        Reentry r;
        r.api = f.api;
        ol_chord_desc d = Chord("reentry.first", OL_PAD_A, 0, OL_PAD_CTX_ALL, nullptr);
        d.callback = ReentrantChordCb;
        d.userData = &r;
        CHECK(f.api->registerChord(kPluginA, &d, &r.self) == OL_OK);
        ol_fakegame_controller_pad(OL_PAD_A, 1);
        CHECK(r.chordCalls == 1 && r.removeSelf == OL_OK && r.addResult == OL_OK);
        CHECK(ol_fakegame_controller_chord_count() == 1);
        ol_fakegame_controller_pad(OL_PAD_A, 0);
        ol_fakegame_controller_pad(OL_PAD_X, 1);
        CHECK(r.victimCalls == 1); /* the new chord, at index 0 now */
        CHECK(r.chordCalls == 1);
    }
    {
        Fixture f(false);
        ol_controller_backend be = ol_fakegame_controller_backend;
        be.setChords = &ReentrantBackend::SetChords;
        ReentrantBackend::svc = &f.svc;
        ReentrantBackend::pushes = 0;
        ReentrantBackend::done = false;
        CHECK(f.svc.SetBackend(&be, nullptr) == OL_OK);
        CHECK(ReentrantBackend::inner == OL_OK);
        /* The rule added from inside the push reached the host on the follow-up push. */
        CHECK(ol_fakegame_controller_remap_of(OL_PAD_DPAD_UP, OL_PAD_CTX_WORLD) == OL_PAD_DPAD_DOWN);
        CHECK(ReentrantBackend::pushes == 2);
        ReentrantBackend::svc = nullptr;
    }
}

/* Convention 8: everything a plugin registered goes when it unloads. */
void test_plugin_unload() {
    Fixture f;
    int count = 0;
    Calls calls;
    ol_input_rule r{};
    ol_chord_desc c = Chord("unload.a", OL_PAD_A, 0, OL_PAD_CTX_ALL, &count);
    CHECK(f.api->registerChord(kPluginA, &c, &r) == OL_OK);
    ol_pad_remap_desc rd = Remap(OL_PAD_B, OL_PAD_X, OL_PAD_CTX_ALL, 0);
    CHECK(f.api->addRemap(kPluginA, &rd, &r) == OL_OK);
    CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &r) == OL_OK);
    ol_key_hook_desc kd{};
    kd.structSize = OL_KEY_HOOK_DESC_V1_SIZE;
    kd.flags = OL_KEY_HOOK_IN_TEXT;
    kd.callback = KeyCb;
    ol_input_hook kh{};
    CHECK(f.api->addKeyHookEx(kPluginA, &kd, &kh) == OL_OK);
    ol_input_rule keep{};
    ol_chord_desc cb = Chord("unload.b", OL_PAD_Y, 0, OL_PAD_CTX_ALL, &count);
    CHECK(f.api->registerChord(kPluginB, &cb, &keep) == OL_OK);
    CHECK(ol_fakegame_controller_active_mask() == ((1u << 0) | (1u << 1)));

    f.svc.OnPluginUnload(kPluginA);
    CHECK(f.svc.RuleCount() == 1);
    CHECK(f.svc.KeyTextHookCount() == 0);
    CHECK(ol_fakegame_controller_active_mask() == 0);
    CHECK(ol_fakegame_controller_chord_count() == 1);
    CHECK(ol_fakegame_controller_remap_count() == 0);
    /* The name is free again. */
    CHECK(f.api->registerChord(kPluginB, &c, &r) == OL_OK);
}

/* Ownership and handles: other plugins cannot remove a rule; handles are never reused. */
void test_rule_ownership_and_handles() {
    Fixture f;
    Calls calls;
    ol_input_rule a{}, b{};
    CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &a) == OL_OK);
    CHECK(f.api->removeRule(kPluginB, a) == OL_ERR_DENIED);
    CHECK(f.api->removeRule(kPluginA, ol_input_rule{0}) == OL_ERR_INVALID_ARG);
    CHECK(f.api->removeRule(kPluginA, a) == OL_OK);
    CHECK(f.api->removeRule(kPluginA, a) == OL_ERR_STALE_HANDLE);
    CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &b) == OL_OK);
    CHECK(b.value != a.value);
    CHECK(f.api->addWorldActionHook(ol_plugin{0}, 0, WorldActionCb, &calls, &b) == OL_ERR_INVALID_ARG);

    /* The per-plugin cap. */
    ol_input_rule r{};
    ol_result last = OL_OK;
    for (uint32_t i = 0; i < openloader::controller::kMaxRulesPerPlugin + 1 && last == OL_OK; ++i)
        last = f.api->addWorldActionHook(kPluginB, 0, WorldActionCb, &calls, &r);
    CHECK(last == OL_ERR_LIMIT);
    f.svc.OnPluginUnload(kPluginB);
    CHECK(f.svc.RuleCount() == 1);
}

/* Convention 6: UI-thread calls from another thread change nothing. */
void test_wrong_thread() {
    Fixture f;
    std::thread other([] {});
    const std::thread::id otherId = other.get_id();
    other.join();
    f.svc.BindUiThread(otherId);
    uint32_t reasons = 0;
    CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_ERR_WRONG_THREAD);
    Calls calls;
    ol_input_rule r{};
    CHECK(f.api->addWorldActionHook(kPluginA, 0, WorldActionCb, &calls, &r) == OL_ERR_WRONG_THREAD);
    CHECK(f.svc.RuleCount() == 0);
    f.svc.BindUiThread(std::this_thread::get_id());
    CHECK(f.api->getInputBlock(kPluginA, &reasons) == OL_OK);
    ol_result fromWorker = OL_OK;
    std::thread worker([&] { fromWorker = f.api->getInputBlock(kPluginA, &reasons); });
    worker.join();
    CHECK(fromWorker == OL_ERR_WRONG_THREAD);
}

/* Layout of the structs this lane copies across the ABI (64-bit). */
void test_struct_sizes() {
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
    CHECK(OL_CONTROLLER_API_V1_SIZE == 144u);
    CHECK(OL_CONTROLLER_BACKEND_V1_SIZE == 112u);
    CHECK(OL_CONTROLLER_CORE_HOOKS_V1_SIZE == 88u);
    CHECK(sizeof(ol_world_action) == 32u && sizeof(ol_controller_be_action) == 32u);
    CHECK(sizeof(ol_controller_state) == 56u && sizeof(ol_controller_be_state) == 56u);
    CHECK(OL_TEST_INPUT_V1_SIZE == 64u);
#endif
    CHECK(OL_CHORD_DESC_V1_SIZE <= sizeof(ol_chord_desc));
    CHECK(OL_PAD_HINT_DESC_V1_SIZE <= sizeof(ol_pad_hint_desc));
    CHECK(OL_KEY_HOOK_DESC_V1_SIZE <= sizeof(ol_key_hook_desc));
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"in01_pointer_state", test_in01_pointer_state},
    {"in02_key_hook_in_text", test_in02_key_hook_in_text},
    {"in03_world_action", test_in03_world_action},
    {"in04_skill_bindings", test_in04_skill_bindings},
    {"in05_state_and_mode", test_in05_state_and_mode},
    {"in06_chords", test_in06_chords},
    {"in06_remaps", test_in06_remaps},
    {"in06_hints", test_in06_hints},
    {"in07_navigation", test_in07_navigation},
    {"in08_interact_and_aim", test_in08_interact_and_aim},
    {"in09_test_input", test_in09_test_input},
    {"in10_input_block", test_in10_input_block},
    {"ui05_stock_ui", test_ui05_stock_ui},
    {"graceful_degradation", test_graceful_degradation},
    {"reentrant_callbacks", test_reentrant_callbacks},
    {"plugin_unload", test_plugin_unload},
    {"rule_ownership_and_handles", test_rule_ownership_and_handles},
    {"wrong_thread", test_wrong_thread},
    {"struct_sizes", test_struct_sizes},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int failedBefore = g_failed;
        c.fn();
        ++ran;
        std::fprintf(stderr, "%s %s\n", g_failed == failedBefore ? "PASS" : "FAIL", c.name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "no case named %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    std::fprintf(stderr, "controller contract: %d cases, %d checks passed, %d failed\n", ran, g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
