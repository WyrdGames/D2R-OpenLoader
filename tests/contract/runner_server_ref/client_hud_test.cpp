// SPDX-License-Identifier: MIT
//
// Loads samples/client (the reference client HUD) into a stub client core
// that serves the v1 overlay and world tables and the client v1.1 tables,
// then drives it the way a joined client would: declared facts in, the
// overlay drawn, a skill tooltip built, chat filtered, the chord and the
// "/hud" command toggling, automap markers following encounters, a type 18
// push logged. A second core serves only v1.0 tables: the sample must load
// and quietly do without the v1.1 parts.
// client_world.h and gameplay/combat.h (which the server_ref harness pulls
// in) both define a few OL_HIT_* / OL_ITEMF_* names with different values,
// so this client-side test keeps its own small check helpers.
#include <openloader/client/client.h>
#include <openloader/client_world.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <openloader/gameplay.h>

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <type_traits>
#include <string>
#include <vector>

#ifndef SAMPLE_CLIENT_HUD_PATH
#error "SAMPLE_CLIENT_HUD_PATH must name the built client HUD sample"
#endif

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (0)

template <typename A, typename B>
void checkEq(const A& a, const B& b, const char* ta, const char* tb, const char* file, int line) {
    if (a == b) return;
    if constexpr (std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
        std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s (%lld) != %s (%lld)\n", file, line, ta, (long long)a, tb,
                     (long long)b);
    else
        std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s != %s\n", file, line, ta, tb);
    ++g_failures;
}
#define CHECK_EQ(a, b) checkEq((a), (b), #a, #b, __FILE__, __LINE__)

struct Case {
    const char* name;
    void (*fn)();
};

constexpr uint64_t kSelf = 41;
constexpr uint32_t kPlayerId = 7;
constexpr uint64_t kPlayerUnit = 900;

// ---- the stub client core -------------------------------------------------------

struct Stub {
    bool serveV11 = true;
    std::vector<std::string> logs;
    std::map<uint32_t, std::vector<std::pair<ol_event_fn, void*>>> subs;
    std::vector<uint32_t> queried;

    ol_overlay_desc overlay {};
    std::string overlayName;
    int32_t overlayEnabled = 1;
    int overlayExtCalls = 0;
    std::string overlayExtLabel;
    ol_uix_hover_fn hover = nullptr;
    std::string hoverPanel;

    ol_stash_tab_desc tab {};
    std::string tabName, tabLabel;

    ol_skill_tooltip_fn tooltip = nullptr;

    ol_chat_filter_fn filter = nullptr;
    uint32_t filterMask = 0;
    ol_chat_command_fn command = nullptr;
    std::string commandName;

    ol_chord_desc chord {};
    std::string chordName;

    std::map<uint64_t, ol_automap_marker_desc> markers;
    uint64_t nextHandle = 100;
};

Stub g_stub;

// text sink over a std::string
struct Sink {
    std::string text;
    ol_uix_text_sink sink {};
    Sink() {
        sink.structSize = sizeof(sink);
        sink.maxBytes = 65536;
        sink.context = this;
        sink.append = [](void* c, const char* t, size_t n) noexcept -> ol_result {
            static_cast<Sink*>(c)->text.append(t, n == OL_TEXT_NUL_TERMINATED ? std::strlen(t) : n);
            return OL_OK;
        };
        sink.clear = [](void* c) noexcept -> ol_result {
            static_cast<Sink*>(c)->text.clear();
            return OL_OK;
        };
        sink.length = [](void* c) noexcept -> size_t { return static_cast<Sink*>(c)->text.size(); };
        sink.read = nullptr;
    }
};

ol_result OL_CALL stubAddOverlay(ol_plugin, const ol_overlay_desc* d, ol_overlay* out) noexcept {
    g_stub.overlay = *d;
    g_stub.overlayName = d->name ? d->name : "";
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}
ol_result OL_CALL stubSetOverlayEnabled(ol_plugin, ol_overlay, int32_t on) noexcept {
    g_stub.overlayEnabled = on;
    return OL_OK;
}

ol_result OL_CALL stubLocalPlayer(ol_plugin, ol_unit* out) noexcept {
    out->value = kPlayerUnit;
    return OL_OK;
}
ol_result OL_CALL stubUnitInfo(ol_plugin, ol_unit u, ol_unit_info* out) noexcept {
    if (u.value != kPlayerUnit) return OL_ERR_NOT_FOUND;
    out->type = OL_UNIT_PLAYER;
    out->id = kPlayerId;
    return OL_OK;
}
ol_result OL_CALL stubStateTimer(ol_plugin, ol_unit, uint32_t, ol_timer_info*) noexcept {
    return OL_ERR_NOT_FOUND; // the sample falls back to the facts it saw
}

ol_result OL_CALL stubSetOverlayExt(ol_plugin, ol_overlay, const ol_uix_overlay_ext* ext) noexcept {
    ++g_stub.overlayExtCalls;
    g_stub.overlayExtLabel = ext->settingsLabel ? ext->settingsLabel : "";
    return (ext->flags & OL_UIX_OVERLAY_USER_TOGGLE) ? OL_OK : OL_ERR_INVALID_ARG;
}
ol_result OL_CALL stubAddHover(ol_plugin, const char* panel, const char*, int32_t, ol_uix_hover_fn fn, void*,
                               ol_hover_provider* out) noexcept {
    g_stub.hover = fn;
    g_stub.hoverPanel = panel ? panel : "";
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

ol_result OL_CALL stubRegisterTab(ol_plugin, const ol_stash_tab_desc* d, ol_stash_tab* out) noexcept {
    g_stub.tab = *d;
    g_stub.tabName = d->name ? d->name : "";
    g_stub.tabLabel = d->label ? d->label : "";
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

ol_result OL_CALL stubAddTooltip(ol_plugin, int32_t, ol_skill_tooltip_fn fn, void*, ol_text_hook* out) noexcept {
    g_stub.tooltip = fn;
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

ol_result OL_CALL stubAddFilter(ol_plugin, uint32_t mask, int32_t, ol_chat_filter_fn fn, void*,
                                ol_chat_hook* out) noexcept {
    g_stub.filter = fn;
    g_stub.filterMask = mask;
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}
ol_result OL_CALL stubRegisterCommand(ol_plugin, const ol_chat_command_desc* d, ol_chat_hook* out) noexcept {
    g_stub.command = d->handler;
    g_stub.commandName = d->name ? d->name : "";
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

ol_result OL_CALL stubRegisterChord(ol_plugin, const ol_chord_desc* d, ol_input_rule* out) noexcept {
    g_stub.chord = *d;
    g_stub.chordName = d->name ? d->name : "";
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

ol_result OL_CALL stubAddMarker(ol_plugin, const ol_automap_marker_desc* d, ol_automap_marker* out) noexcept {
    out->value = ++g_stub.nextHandle;
    g_stub.markers[out->value] = *d;
    return OL_OK;
}
ol_result OL_CALL stubRemoveMarker(ol_plugin, ol_automap_marker m) noexcept {
    return g_stub.markers.erase(m.value) == 1 ? (ol_result)OL_OK : (ol_result)OL_ERR_STALE_HANDLE;
}

ol_overlay_api makeOverlay() {
    ol_overlay_api t {};
    t.structSize = sizeof(t);
    t.version = OL_OVERLAY_VERSION;
    t.addOverlay = stubAddOverlay;
    t.setOverlayEnabled = stubSetOverlayEnabled;
    return t;
}
ol_world_api makeWorld() {
    ol_world_api t {};
    t.structSize = sizeof(t);
    t.version = OL_WORLD_VERSION;
    t.getLocalPlayer = stubLocalPlayer;
    t.getUnitInfo = stubUnitInfo;
    t.getStateTimer = stubStateTimer;
    return t;
}
ol_ui_ext_api makeUix() {
    ol_ui_ext_api t {};
    t.structSize = sizeof(t);
    t.version = OL_UI_EXT_VERSION;
    t.setOverlayExt = stubSetOverlayExt;
    t.addHoverTextProvider = stubAddHover;
    return t;
}
ol_stash_ui_api makeStash() {
    ol_stash_ui_api t {};
    t.structSize = sizeof(t);
    t.version = OL_CLIENT_API_VERSION;
    t.registerTab = stubRegisterTab;
    return t;
}
ol_strings_ui_api makeStrings() {
    ol_strings_ui_api t {};
    t.structSize = sizeof(t);
    t.version = OL_STRINGS_UI_VERSION;
    t.addSkillTooltipListener = stubAddTooltip;
    return t;
}
ol_chat_api makeChat() {
    ol_chat_api t {};
    t.structSize = sizeof(t);
    t.version = OL_CHAT_VERSION;
    t.addFilter = stubAddFilter;
    t.registerCommand = stubRegisterCommand;
    return t;
}
ol_controller_api makePad() {
    ol_controller_api t {};
    t.structSize = sizeof(t);
    t.version = OL_CONTROLLER_VERSION;
    t.registerChord = stubRegisterChord;
    return t;
}
ol_automap_api makeAutomap() {
    ol_automap_api t {};
    t.structSize = sizeof(t);
    t.version = OL_CLIENT_API_VERSION;
    t.addMarker = stubAddMarker;
    t.removeMarker = stubRemoveMarker;
    return t;
}

const ol_overlay_api kOverlay = makeOverlay();
const ol_world_api kWorld = makeWorld();
const ol_ui_ext_api kUix = makeUix();
const ol_stash_ui_api kStash = makeStash();
const ol_strings_ui_api kStrings = makeStrings();
const ol_chat_api kChat = makeChat();
const ol_controller_api kPad = makePad();
const ol_automap_api kAutomap = makeAutomap();

ol_result OL_CALL coreQueryService(ol_plugin self, uint32_t id, uint32_t minVersion, const void** out) noexcept {
    CHECK_EQ(self.value, kSelf);
    g_stub.queried.push_back(id);
    *out = nullptr;
    const void* t = nullptr;
    uint32_t version = 0;
    switch (id) {
    case OL_SERVICE_OVERLAY: t = &kOverlay; version = kOverlay.version; break;
    case OL_SERVICE_WORLD: t = &kWorld; version = kWorld.version; break;
    case OL_SERVICE_UI_EXT: t = &kUix; version = kUix.version; break;
    case OL_SERVICE_STASH_UI: t = &kStash; version = kStash.version; break;
    case OL_SERVICE_STRINGS_UI: t = &kStrings; version = kStrings.version; break;
    case OL_SERVICE_CHAT: t = &kChat; version = kChat.version; break;
    case OL_SERVICE_CONTROLLER: t = &kPad; version = kPad.version; break;
    case OL_SERVICE_AUTOMAP: t = &kAutomap; version = kAutomap.version; break;
    default: return OL_ERR_NOT_FOUND;
    }
    if (id >= 1000 && id < 1700 && !g_stub.serveV11) return OL_ERR_NOT_FOUND; // a v1.0 core
    if (minVersion > version) return OL_ERR_UNSUPPORTED_VERSION;
    *out = t;
    return OL_OK;
}

ol_result OL_CALL coreSubscribe(ol_plugin, uint32_t eventId, uint32_t deliverOn, int32_t, ol_event_fn fn, void* ud,
                                ol_subscription* out) noexcept {
    CHECK_EQ(deliverOn, static_cast<uint32_t>(OL_THREAD_UI));
    g_stub.subs[eventId].emplace_back(fn, ud);
    out->value = ++g_stub.nextHandle;
    return OL_OK;
}

void OL_CALL coreLog(ol_plugin, int32_t, const char* text) noexcept { g_stub.logs.emplace_back(text); }

ol_core_api makeCore() {
    ol_core_api c {};
    c.structSize = sizeof(c);
    c.version = OL_API_VERSION;
    c.queryService = coreQueryService;
    c.subscribe = coreSubscribe;
    c.log = coreLog;
    return c;
}
const ol_core_api kCore = makeCore();

template <typename E>
void raise(uint32_t eventId, E& e) {
    e.header.structSize = sizeof(E);
    e.header.eventId = eventId;
    for (auto& [fn, ud] : g_stub.subs[eventId]) fn(&e.header, ud);
}

// ---- the overlay's draw calls ---------------------------------------------------

struct Drawn {
    std::vector<std::string> texts;
    std::vector<ol_rect> rects;
};
Drawn g_drawn;

ol_draw_api makeDraw() {
    ol_draw_api d {};
    d.structSize = sizeof(d);
    d.fillRect = [](const ol_draw_context*, ol_rect r, ol_color) noexcept { g_drawn.rects.push_back(r); };
    d.drawText = [](const ol_draw_context*, int32_t, int32_t, const char* t, ol_color, uint32_t) noexcept {
        g_drawn.texts.emplace_back(t);
    };
    return d;
}
const ol_draw_api kDraw = makeDraw();

void drawOnce() {
    g_drawn = Drawn {};
    ol_draw_context dc {};
    dc.structSize = sizeof(dc);
    dc.layer = OL_LAYER_HUD;
    dc.api = &kDraw;
    dc.viewportWidth = 1280;
    dc.viewportHeight = 720;
    if (g_stub.overlay.draw != nullptr && g_stub.overlayEnabled) g_stub.overlay.draw(&dc, g_stub.overlay.userData);
}

// ---- tooltip editor -------------------------------------------------------------

struct Editor {
    std::vector<std::string> lines {"Fire Bolt", "Mana Cost: 2"};
    ol_tooltip_editor ed {};
    Editor() {
        ed.structSize = sizeof(ed);
        ed.context = this;
        ed.count = [](void* c) noexcept -> uint32_t { return (uint32_t)static_cast<Editor*>(c)->lines.size(); };
        ed.insertLine = [](void* c, uint32_t i, const char* t, const ol_tooltip_line*) noexcept -> ol_result {
            auto& v = static_cast<Editor*>(c)->lines;
            if (i > v.size()) return OL_ERR_INVALID_ARG;
            v.insert(v.begin() + i, t);
            return OL_OK;
        };
    }
};

// ---- the plugin -----------------------------------------------------------------

struct Hud {
    void* lib = nullptr;
    void (*unload)(ol_plugin) = nullptr;
    ol_result loadResult = OL_ERR_INTERNAL;

    explicit Hud(bool v11) {
        g_stub = Stub {};
        g_stub.serveV11 = v11;
        lib = dlopen(SAMPLE_CLIENT_HUD_PATH, RTLD_NOW | RTLD_LOCAL);
        CHECK(lib != nullptr);
        if (lib == nullptr) return;
        auto query = reinterpret_cast<const ol_plugin_manifest* (*)()>(dlsym(lib, "ol_plugin_query"));
        auto load = reinterpret_cast<ol_result (*)(const ol_load_params*)>(dlsym(lib, "ol_plugin_load"));
        unload = reinterpret_cast<void (*)(ol_plugin)>(dlsym(lib, "ol_plugin_unload"));
        CHECK(query != nullptr && load != nullptr && unload != nullptr);
        if (query == nullptr || load == nullptr || unload == nullptr) return;
        const ol_plugin_manifest* m = query();
        CHECK(std::strcmp(m->id, "sample.client_hud") == 0);
        CHECK_EQ(m->requiredCaps, OL_CAP_OVERLAY);
        CHECK_EQ(m->apiVersion, static_cast<uint32_t>(OL_API_VERSION));
        ol_load_params p {};
        p.structSize = sizeof(p);
        p.apiVersion = OL_API_VERSION;
        p.self.value = kSelf;
        p.api = &kCore;
        p.phase = OL_PHASE_ATTACH;
        loadResult = load(&p);
    }
    ~Hud() {
        if (unload != nullptr) unload(ol_plugin {kSelf});
        if (lib != nullptr) dlclose(lib);
    }
    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;
};

ol_event_fact fact(uint32_t kind, uint32_t unitType, uint32_t unitId, uint32_t key, int32_t value, uint32_t frame) {
    ol_event_fact e {};
    e.fact.structSize = sizeof(ol_fact);
    e.fact.kind = kind;
    e.fact.unitType = unitType;
    e.fact.unitId = unitId;
    e.fact.key = key;
    e.fact.value = value;
    e.fact.frame = frame;
    return e;
}

bool drewText(const char* needle) {
    for (const auto& t : g_drawn.texts)
        if (t.find(needle) != std::string::npos) return true;
    return false;
}

// ---- cases ----------------------------------------------------------------------

void test_load_registers_every_feature() {
    Hud hud(true);
    CHECK_EQ(hud.loadResult, OL_OK);
    CHECK(g_stub.overlayName == "sample.client_hud.timers");
    CHECK_EQ(g_stub.overlay.layer, static_cast<uint32_t>(OL_LAYER_HUD));
    CHECK_EQ(g_stub.overlay.structSize, OL_OVERLAY_DESC_V1_SIZE);
    CHECK_EQ(g_stub.overlayExtCalls, 1);
    CHECK(g_stub.overlayExtLabel == "Buff timers");
    CHECK(g_stub.hover != nullptr && g_stub.hoverPanel == "sample.client_hud.timers");
    CHECK(g_stub.tabName == "sample.client_hud.loot" && g_stub.tabLabel == "Loot");
    CHECK((g_stub.tab.flags & OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT) != 0);
    CHECK_EQ(g_stub.tab.pageId, 1u);
    CHECK(g_stub.tooltip != nullptr);
    CHECK(g_stub.filter != nullptr);
    CHECK_EQ(g_stub.filterMask, OL_CHAT_DIR_INCOMING);
    CHECK(g_stub.command != nullptr && g_stub.commandName == "hud");
    CHECK_EQ(g_stub.chord.buttons, OL_PAD_LB | OL_PAD_RB);
    CHECK_EQ(g_stub.chord.holdMs, 500u);
    CHECK(g_stub.chord.callback != nullptr && g_stub.chordName == "sample.client_hud.toggle");
    for (uint32_t ev : {OL_EVENT_FACT, OL_EVENT_JOIN_STATE, OL_EVENT_UI_PUSH, OL_EVENT_ENCOUNTER, OL_EVENT_UNIT_REMOVED})
        CHECK_EQ(g_stub.subs[ev].size(), 1u);
    CHECK(!g_stub.logs.empty() && g_stub.logs.back() == "client HUD sample loaded");
}

void test_v10_core_loads_without_v11_tables() {
    Hud hud(false);
    CHECK_EQ(hud.loadResult, OL_OK);
    CHECK(g_stub.overlay.draw != nullptr);    // the v1 overlay still works
    CHECK_EQ(g_stub.overlayExtCalls, 0);      // nothing from ui_ext
    CHECK(g_stub.tabName.empty());
    CHECK(g_stub.tooltip == nullptr && g_stub.filter == nullptr && g_stub.chord.callback == nullptr);
    bool askedV11 = false;
    for (uint32_t id : g_stub.queried) askedV11 = askedV11 || (id >= 1000 && id < 1700);
    CHECK(askedV11); // it asked, and took NOT_FOUND quietly

    auto e = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId, 32, 1000, 900);
    raise(OL_EVENT_FACT, e);
    drawOnce();
    CHECK(drewText("State 32"));
}

void test_declared_timers_drive_the_overlay() {
    Hud hud(true);
    auto state = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId, 32, 1250, 1000);   // 10 s
    auto cool = fact(OL_FACT_COOLDOWN_END, OL_UNIT_PLAYER, kPlayerId, 62, 1050, 1000); // 2 s
    auto other = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId + 1, 33, 2000, 1000);
    auto monster = fact(OL_FACT_STATE_END, OL_UNIT_MONSTER, kPlayerId, 34, 2000, 1000);
    auto stat = fact(OL_FACT_STAT, OL_UNIT_PLAYER, kPlayerId, 0, 50, 1000);
    for (auto* e : {&state, &cool, &other, &monster, &stat}) raise(OL_EVENT_FACT, *e);
    drawOnce();
    CHECK(drewText("State 32  10.0s"));
    CHECK(drewText("Skill 62  2.0s"));
    CHECK(!drewText("State 33")); // another player's state
    CHECK(!drewText("State 34")); // a monster's state
    CHECK_EQ(g_drawn.texts.size(), 2u);
    CHECK_EQ(g_drawn.rects.size(), 4u); // frame + bar per timer
    if (g_drawn.rects.size() == 4) {
        CHECK_EQ(g_drawn.rects[0].width, 180);
        CHECK_EQ(g_drawn.rects[1].width, 180); // full at the first fact
    }

    // a later fact moves the server frame on: the bars shrink
    auto later = fact(OL_FACT_STAT, OL_UNIT_PLAYER, kPlayerId, 0, 50, 1125);
    raise(OL_EVENT_FACT, later);
    drawOnce();
    CHECK(drewText("State 32  5.0s"));
    CHECK(!drewText("Skill 62")); // ran out
    if (g_drawn.rects.size() == 2) CHECK_EQ(g_drawn.rects[1].width, 90);
    else CHECK_EQ(g_drawn.rects.size(), 2u);

    // cleared by the server
    auto cleared = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId, 32, 0, 1130);
    raise(OL_EVENT_FACT, cleared);
    drawOnce();
    CHECK(g_drawn.texts.empty());

    // a new join starts clean
    raise(OL_EVENT_FACT, state);
    ol_event_join_state js {};
    js.state = OL_JOIN_CLOSED;
    raise(OL_EVENT_JOIN_STATE, js);
    drawOnce();
    CHECK(g_drawn.texts.empty());

    // a short event is ignored
    ol_event_fact shortEvent = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId, 40, 5000, 1000);
    shortEvent.header.structSize = sizeof(ol_event);
    shortEvent.header.eventId = OL_EVENT_FACT;
    for (auto& [fn, ud] : g_stub.subs[OL_EVENT_FACT]) fn(&shortEvent.header, ud);
    drawOnce();
    CHECK(g_drawn.texts.empty());
}

void test_skill_tooltip_and_hover_text() {
    Hud hud(true);
    ol_skill_tooltip_query q {};
    q.structSize = sizeof(q);
    q.skillId = 62;
    Editor none;
    CHECK_EQ(g_stub.tooltip(&q, &none.ed, nullptr), OL_DECIDE_PASS);
    CHECK_EQ(none.lines.size(), 2u); // no declared cooldown: unchanged

    auto cool = fact(OL_FACT_COOLDOWN_END, OL_UNIT_PLAYER, kPlayerId, 62, 1030, 1000);
    raise(OL_EVENT_FACT, cool);
    Editor ed;
    CHECK_EQ(g_stub.tooltip(&q, &ed.ed, nullptr), OL_DECIDE_PASS);
    CHECK_EQ(ed.lines.size(), 3u);
    if (ed.lines.size() == 3) CHECK(ed.lines[2] == "Cooldown: 1.2s (server)");

    Sink s;
    s.text = "stock";
    ol_uix_hover_query hq {};
    hq.structSize = sizeof(hq);
    CHECK_EQ(g_stub.hover(&hq, &s.sink, nullptr), OL_DECIDE_HANDLED);
    CHECK(s.text.find("LB + RB") != std::string::npos);
    CHECK(s.text.find("stock") == std::string::npos);
}

void test_chat_filter_and_command() {
    Hud hud(true);
    Sink rewrite;
    ol_chat_message m {};
    m.structSize = sizeof(m);
    m.direction = OL_CHAT_DIR_INCOMING;
    m.channel = OL_CHAT_CH_SAY;
    m.text = "WTS shiny ring";
    CHECK_EQ(g_stub.filter(&m, &rewrite.sink, nullptr), OL_DECIDE_CONSUME);
    m.text = "hello there";
    CHECK_EQ(g_stub.filter(&m, &rewrite.sink, nullptr), OL_DECIDE_PASS);
    m.channel = OL_CHAT_CH_PARTY;
    m.text = "WTS but in party";
    CHECK_EQ(g_stub.filter(&m, &rewrite.sink, nullptr), OL_DECIDE_PASS);
    m.channel = OL_CHAT_CH_SAY;
    m.text = nullptr;
    CHECK_EQ(g_stub.filter(&m, &rewrite.sink, nullptr), OL_DECIDE_PASS);
    CHECK(rewrite.text.empty());

    Sink reply;
    CHECK_EQ(g_stub.command("", &reply.sink, nullptr), OL_DECIDE_HANDLED);
    CHECK(reply.text == "HUD hidden.");
    CHECK_EQ(g_stub.overlayEnabled, 0);
    reply.text.clear();
    CHECK_EQ(g_stub.command("", &reply.sink, nullptr), OL_DECIDE_HANDLED);
    CHECK(reply.text == "HUD shown.");
    CHECK_EQ(g_stub.overlayEnabled, 1);
}

void test_controller_chord_toggles() {
    Hud hud(true);
    auto state = fact(OL_FACT_STATE_END, OL_UNIT_PLAYER, kPlayerId, 32, 1250, 1000);
    raise(OL_EVENT_FACT, state);
    g_stub.chord.callback(g_stub.chord.userData);
    CHECK_EQ(g_stub.overlayEnabled, 0);
    drawOnce();
    CHECK(g_drawn.texts.empty());
    g_stub.chord.callback(g_stub.chord.userData);
    CHECK_EQ(g_stub.overlayEnabled, 1);
    drawOnce();
    CHECK(drewText("State 32"));
}

void test_automap_markers_follow_encounters() {
    Hud hud(true);
    ol_event_unit e {};
    e.unit.value = 5001;
    e.type = OL_UNIT_MONSTER;
    e.areaId = 8;
    raise(OL_EVENT_ENCOUNTER, e);
    CHECK_EQ(g_stub.markers.size(), 1u);
    if (!g_stub.markers.empty()) {
        const auto& d = g_stub.markers.begin()->second;
        CHECK_EQ(d.unit.value, 5001u);
        CHECK_EQ(d.areaId, 8u);
        CHECK((d.flags & OL_MARKER_FLAG_FOLLOW_UNIT) != 0);
        CHECK_EQ(d.shape, static_cast<uint32_t>(OL_MARKER_RING));
    }
    ol_event_unit other {};
    other.unit.value = 5002;
    raise(OL_EVENT_UNIT_REMOVED, other); // not marked: nothing happens
    CHECK_EQ(g_stub.markers.size(), 1u);
    raise(OL_EVENT_UNIT_REMOVED, e);
    CHECK(g_stub.markers.empty());

    // the marker table is bounded
    for (uint64_t u = 1; u <= 40; ++u) {
        ol_event_unit x {};
        x.unit.value = 6000 + u;
        raise(OL_EVENT_ENCOUNTER, x);
    }
    CHECK_EQ(g_stub.markers.size(), 32u);
}

void test_ui_push_is_logged() {
    Hud hud(true);
    ol_event_ui_push e {};
    e.updateId = 3;
    e.size = 12;
    e.flags = OL_UI_PUSH_LISTED | OL_UI_PUSH_SIGNED;
    std::strcpy(e.name, "hud_theme");
    raise(OL_EVENT_UI_PUSH, e);
    CHECK(!g_stub.logs.empty() && g_stub.logs.back() == "server UI update 3 for 'hud_theme' (12 bytes, signed)");
}

const Case kCases[] = {
    {"load_registers_every_feature", test_load_registers_every_feature},
    {"v10_core_loads_without_v11_tables", test_v10_core_loads_without_v11_tables},
    {"declared_timers_drive_the_overlay", test_declared_timers_drive_the_overlay},
    {"skill_tooltip_and_hover_text", test_skill_tooltip_and_hover_text},
    {"chat_filter_and_command", test_chat_filter_and_command},
    {"controller_chord_toggles", test_controller_chord_toggles},
    {"automap_markers_follow_encounters", test_automap_markers_follow_encounters},
    {"ui_push_is_logged", test_ui_push_is_logged},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        int before = g_failures;
        c.fn();
        ++ran;
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", c.name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "no test case named %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    return g_failures == 0 ? 0 : 1;
}
