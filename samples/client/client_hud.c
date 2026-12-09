/* SPDX-License-Identifier: MIT
 *
 * The reference client overhaul HUD: one plain C plugin that shows how the
 * client v1.1 tables and the server's declared facts fit together.
 *
 *   BUFF TIMERS   OL_EVENT_FACT (net.h, envelope type 17) keeps a table of
 *                 the local player's states and cooldowns as the server
 *                 declared them; client_world.h's getStateTimer refines the
 *                 remaining time when the world table is served.
 *   OVERLAY       an OL_LAYER_HUD overlay draws the timers as bars;
 *                 ui_ext.h lists it in the settings (USER_TOGGLE).
 *   TOOLTIPS      strings_ui.h: skill tooltips gain a "Cooldown" line with
 *                 the declared cooldown; ui_ext.h: a hover-text provider on
 *                 the HUD's own panel name.
 *   STASH TAB     stash_ui.h: a "Loot" tab that shows a plugin page and
 *                 takes quick deposits.
 *   AUTOMAP       world_view.h: a marker follows every ranked monster the
 *                 client learns of (OL_EVENT_ENCOUNTER) until it is gone.
 *   CHAT FILTER   chat.h: incoming trade spam is dropped; "/hud" toggles
 *                 the overlay.
 *   CONTROLLER    controller.h: holding LB + RB for half a second toggles
 *                 the overlay too.
 *   UI PUSH       net.h type 18: a pushed update is logged by name.
 *
 * The only table it requires is the v1 overlay table (requiredCaps
 * OL_CAP_OVERLAY). Every v1.1 table is optional: a v1.0 core answers
 * OL_ERR_NOT_FOUND for ids 1000..1699 and that feature is simply absent.
 * No engine pointers: units, tabs, markers and hooks are handles.
 */
#include <openloader/api.h>
#include <openloader/client/client.h>
#include <openloader/client_world.h>
#include <openloader/gameplay.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <stdio.h>
#include <string.h>

#define HUD_ID "sample.client_hud"
#define HUD_MAX_TIMERS 16
#define HUD_MAX_MARKERS 32
#define HUD_CHORD_HOLD_MS 500u
#define HUD_LOOT_PAGE 1u
#define HUD_SPAM_PREFIX "WTS "

static ol_plugin s_self;
static const ol_core_api* s_api;
static const ol_overlay_api* s_overlay;
static const ol_world_api* s_world;         /* optional */
static const ol_ui_ext_api* s_uix;          /* optional, v1.1 */
static const ol_stash_ui_api* s_stash;      /* optional, v1.1 */
static const ol_strings_ui_api* s_strings;  /* optional, v1.1 */
static const ol_chat_api* s_chat;           /* optional, v1.1 */
static const ol_controller_api* s_pad;      /* optional, v1.1 */
static const ol_automap_api* s_automap;     /* optional, v1.1 */

static ol_overlay s_hudOverlay;
static int32_t s_hudVisible;

/* ---- Replicated buff timers ------------------------------------------------------ */

/* One declared timer of the local player. Everything here is touched on the
 * UI thread only (events are delivered there; the overlay draws there). */
typedef struct HudTimer {
    uint32_t kind;      /* OL_FACT_STATE_END or OL_FACT_COOLDOWN_END */
    uint32_t key;       /* stateId or skillId */
    uint32_t endFrame;  /* server frame */
    uint32_t total;     /* frames from the first fact to the end, for the bar */
} HudTimer;

static HudTimer s_timers[HUD_MAX_TIMERS];
static uint32_t s_serverFrame; /* newest frame a fact described */
static uint32_t s_localPlayerId;
static int32_t s_localPlayerKnown;

static void refreshLocalPlayer(void) {
    ol_unit player;
    ol_unit_info info;
    s_localPlayerKnown = 0;
    if (s_world == NULL || s_world->getLocalPlayer(s_self, &player) != OL_OK) return;
    memset(&info, 0, sizeof(info));
    info.structSize = sizeof(info);
    if (s_world->getUnitInfo(s_self, player, &info) != OL_OK) return;
    s_localPlayerId = info.id;
    s_localPlayerKnown = 1;
}

static HudTimer* findTimer(uint32_t kind, uint32_t key, int create) {
    HudTimer* freeSlot = NULL;
    for (int i = 0; i < HUD_MAX_TIMERS; ++i) {
        if (s_timers[i].kind == kind && s_timers[i].key == key) return &s_timers[i];
        if (s_timers[i].kind == 0 && freeSlot == NULL) freeSlot = &s_timers[i];
    }
    if (!create || freeSlot == NULL) return NULL;
    memset(freeSlot, 0, sizeof(*freeSlot));
    freeSlot->kind = kind;
    freeSlot->key = key;
    return freeSlot;
}

static void OL_CALL onFact(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_fact* f;
    (void)userData;
    if (event->structSize < sizeof(ol_event_fact)) return;
    f = &((const ol_event_fact*)event)->fact;
    if (f->frame > s_serverFrame) s_serverFrame = f->frame;
    if (f->kind != OL_FACT_STATE_END && f->kind != OL_FACT_COOLDOWN_END) return;
    if (f->unitType != OL_UNIT_PLAYER) return;
    if (!s_localPlayerKnown) refreshLocalPlayer();
    if (s_localPlayerKnown && f->unitId != s_localPlayerId) return;

    if (f->value == 0) { /* cleared, or the cooldown is ready */
        HudTimer* t = findTimer(f->kind, f->key, 0);
        if (t != NULL) memset(t, 0, sizeof(*t));
        return;
    }
    {
        HudTimer* t = findTimer(f->kind, f->key, 1);
        uint32_t end = (uint32_t)f->value;
        if (t == NULL) return; /* table full: the oldest stay */
        t->endFrame = end;
        t->total = end > f->frame ? end - f->frame : 1u;
    }
}

static uint32_t remainingFrames(const HudTimer* t) {
    /* Prefer the client world's timer: it is the declared value, advanced by
     * the client's own frame count between facts. */
    if (s_world != NULL && t->kind == OL_FACT_STATE_END) {
        ol_unit player;
        ol_timer_info info;
        memset(&info, 0, sizeof(info));
        info.structSize = sizeof(info);
        if (s_world->getLocalPlayer(s_self, &player) == OL_OK &&
            s_world->getStateTimer(s_self, player, t->key, &info) == OL_OK)
            return info.remainingFrames;
    }
    return t->endFrame > s_serverFrame ? t->endFrame - s_serverFrame : 0u;
}

/* ---- Overlay ---------------------------------------------------------------------- */

static void OL_CALL drawHud(const ol_draw_context* dc, void* userData) OL_NOEXCEPT {
    const ol_color back = OL_COLOR_ARGB(160, 16, 16, 24);
    const ol_color stateBar = OL_COLOR_ARGB(230, 90, 170, 255);
    const ol_color coolBar = OL_COLOR_ARGB(230, 255, 170, 60);
    const ol_color text = OL_COLOR_ARGB(255, 240, 240, 240);
    int32_t y = dc->viewportHeight / 3;
    const int32_t x = 16;
    const int32_t width = 180;
    (void)userData;
    if (!s_hudVisible) return;

    for (int i = 0; i < HUD_MAX_TIMERS; ++i) {
        const HudTimer* t = &s_timers[i];
        uint32_t left;
        int32_t fill;
        char label[64];
        ol_rect frame;
        ol_rect bar;
        if (t->kind == 0) continue;
        left = remainingFrames(t);
        if (left == 0) continue;
        fill = (int32_t)((uint64_t)width * (left < t->total ? left : t->total) / (t->total ? t->total : 1u));

        frame.x = x;
        frame.y = y;
        frame.width = width;
        frame.height = 18;
        bar = frame;
        bar.width = fill;
        dc->api->fillRect(dc, frame, back);
        dc->api->fillRect(dc, bar, t->kind == OL_FACT_STATE_END ? stateBar : coolBar);
        snprintf(label, sizeof(label), "%s %u  %u.%us", t->kind == OL_FACT_STATE_END ? "State" : "Skill", t->key,
                 left / OL_GAME_FRAMES_PER_SECOND, (left % OL_GAME_FRAMES_PER_SECOND) * 10u / OL_GAME_FRAMES_PER_SECOND);
        dc->api->drawText(dc, x + 4, y + 2, label, text, 0);
        y += 22;
    }
}

static void setHudVisible(int32_t visible) {
    s_hudVisible = visible;
    if (s_overlay != NULL && s_hudOverlay.value != 0) s_overlay->setOverlayEnabled(s_self, s_hudOverlay, visible);
}

/* ---- Tooltips --------------------------------------------------------------------- */

static uint32_t OL_CALL onSkillTooltip(const ol_skill_tooltip_query* query, const ol_tooltip_editor* lines,
                                       void* userData) OL_NOEXCEPT {
    const HudTimer* t = findTimer(OL_FACT_COOLDOWN_END, query->skillId, 0);
    char text[64];
    uint32_t left;
    (void)userData;
    if (t == NULL) return OL_DECIDE_PASS;
    left = remainingFrames(t);
    if (left == 0) return OL_DECIDE_PASS;
    snprintf(text, sizeof(text), "Cooldown: %u.%us (server)", left / OL_GAME_FRAMES_PER_SECOND,
             (left % OL_GAME_FRAMES_PER_SECOND) * 10u / OL_GAME_FRAMES_PER_SECOND);
    lines->insertLine(lines->context, lines->count(lines->context), text, NULL);
    return OL_DECIDE_PASS; /* other plugins may add lines too */
}

static uint32_t OL_CALL onHoverText(const ol_uix_hover_query* query, const ol_uix_text_sink* text,
                                    void* userData) OL_NOEXCEPT {
    static const char kHelp[] = "Declared timers. Hold LB + RB or type /hud to hide.";
    (void)query;
    (void)userData;
    text->clear(text->context);
    text->append(text->context, kHelp, sizeof(kHelp) - 1);
    return OL_DECIDE_HANDLED;
}

/* ---- Automap markers -------------------------------------------------------------- */

typedef struct HudMarker {
    uint64_t unit;
    ol_automap_marker marker;
} HudMarker;

static HudMarker s_markers[HUD_MAX_MARKERS];

static void OL_CALL onEncounter(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_event_unit* e = (const ol_event_unit*)event;
    ol_automap_marker_desc desc;
    (void)userData;
    if (s_automap == NULL || event->structSize < sizeof(ol_event_unit)) return;
    for (int i = 0; i < HUD_MAX_MARKERS; ++i) {
        if (s_markers[i].unit != 0) continue;
        memset(&desc, 0, sizeof(desc));
        desc.structSize = sizeof(desc);
        desc.flags = OL_MARKER_FLAG_FOLLOW_UNIT | OL_MARKER_FLAG_FIXED_SIZE;
        desc.shape = OL_MARKER_RING;
        desc.areaId = e->areaId;
        desc.unit = e->unit;
        desc.color = OL_COLOR_ARGB(255, 255, 210, 60);
        desc.size = 9;
        if (s_automap->addMarker(s_self, &desc, &s_markers[i].marker) == OL_OK) s_markers[i].unit = e->unit.value;
        return;
    }
}

static void OL_CALL onUnitRemoved(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_event_unit* e = (const ol_event_unit*)event;
    (void)userData;
    if (s_automap == NULL || event->structSize < sizeof(ol_event_unit)) return;
    for (int i = 0; i < HUD_MAX_MARKERS; ++i) {
        if (s_markers[i].unit != e->unit.value) continue;
        s_automap->removeMarker(s_self, s_markers[i].marker);
        memset(&s_markers[i], 0, sizeof(s_markers[i]));
    }
}

/* ---- Chat ------------------------------------------------------------------------- */

static uint32_t OL_CALL filterSpam(const ol_chat_message* message, const ol_uix_text_sink* rewrite,
                                   void* userData) OL_NOEXCEPT {
    (void)rewrite;
    (void)userData;
    if (message->channel == OL_CHAT_CH_SAY && message->text != NULL &&
        strncmp(message->text, HUD_SPAM_PREFIX, sizeof(HUD_SPAM_PREFIX) - 1) == 0)
        return OL_DECIDE_CONSUME;
    return OL_DECIDE_PASS;
}

static uint32_t OL_CALL onHudCommand(const char* args, const ol_uix_text_sink* reply, void* userData) OL_NOEXCEPT {
    const char* answer;
    (void)args;
    (void)userData;
    setHudVisible(!s_hudVisible);
    answer = s_hudVisible ? "HUD shown." : "HUD hidden.";
    reply->append(reply->context, answer, OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

/* ---- Controller chord ------------------------------------------------------------- */

static void OL_CALL onChord(void* userData) OL_NOEXCEPT {
    (void)userData;
    setHudVisible(!s_hudVisible);
}

/* ---- Type 18 UI push -------------------------------------------------------------- */

static void OL_CALL onUiPush(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_event_ui_push* e = (const ol_event_ui_push*)event;
    char line[128];
    (void)userData;
    if (event->structSize < sizeof(ol_event_ui_push)) return;
    snprintf(line, sizeof(line), "server UI update %u for '%.64s' (%u bytes%s)", e->updateId, e->name, e->size,
             (e->flags & OL_UI_PUSH_SIGNED) ? ", signed" : "");
    s_api->log(s_self, OL_LOG_INFO, line);
}

static void OL_CALL onJoinState(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_event_join_state* e = (const ol_event_join_state*)event;
    (void)userData;
    if (event->structSize < sizeof(ol_event_join_state)) return;
    if (e->state == OL_JOIN_IN_GAME || e->state == OL_JOIN_CLOSED) {
        memset(s_timers, 0, sizeof(s_timers)); /* timers belong to one join */
        s_serverFrame = 0;
        s_localPlayerKnown = 0;
    }
}

/* ---- Plugin entry points --------------------------------------------------------- */

static const ol_plugin_manifest s_manifest = {
    .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
    .apiVersion = OL_API_VERSION, /* 1.0: a v1.0 core still loads it, without the v1.1 parts */
    .id = HUD_ID,
    .name = "Client HUD Sample",
    .version = "1.1.0",
    .flags = OL_PLUGIN_FLAG_NETWORK,
    .priority = 0,
    .requiredCaps = OL_CAP_OVERLAY,
    .dependencies = NULL,
    .dependencyCount = 0,
    .reserved = 0,
};

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) { return &s_manifest; }

static const void* optionalTable(uint32_t serviceId, uint32_t version) {
    const void* table = NULL;
    return s_api->queryService(s_self, serviceId, version, &table) == OL_OK ? table : NULL;
}

static void subscribeUi(uint32_t eventId, ol_event_fn callback) {
    ol_subscription sub;
    s_api->subscribe(s_self, eventId, OL_THREAD_UI, 0, callback, NULL, &sub);
}

static void setUpOverlay(void) {
    ol_overlay_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
    desc.layer = OL_LAYER_HUD;
    desc.name = HUD_ID ".timers";
    desc.draw = drawHud;
    if (s_overlay->addOverlay(s_self, &desc, &s_hudOverlay) != OL_OK) return;
    if (s_uix != NULL) {
        ol_uix_overlay_ext ext;
        ol_hover_provider provider;
        memset(&ext, 0, sizeof(ext));
        ext.structSize = sizeof(ext);
        ext.flags = OL_UIX_OVERLAY_USER_TOGGLE;
        ext.settingsLabel = "Buff timers";
        s_uix->setOverlayExt(s_self, s_hudOverlay, &ext);
        s_uix->addHoverTextProvider(s_self, HUD_ID ".timers", NULL, 0, onHoverText, NULL, &provider);
    }
}

static void setUpStashTab(void) {
    ol_stash_tab_desc desc;
    ol_stash_tab tab;
    if (s_stash == NULL) return;
    memset(&desc, 0, sizeof(desc));
    desc.structSize = sizeof(desc);
    desc.flags = OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT;
    desc.name = HUD_ID ".loot";
    desc.label = "Loot";
    desc.pageId = HUD_LOOT_PAGE;
    desc.order = 0;
    desc.depositHighlight = OL_COLOR_ARGB(200, 60, 200, 90);
    s_stash->registerTab(s_self, &desc, &tab);
}

static void setUpChat(void) {
    ol_chat_hook hook;
    ol_chat_command_desc cmd;
    if (s_chat == NULL) return;
    s_chat->addFilter(s_self, OL_CHAT_DIR_INCOMING, 0, filterSpam, NULL, &hook);
    memset(&cmd, 0, sizeof(cmd));
    cmd.structSize = sizeof(cmd);
    cmd.name = "hud";
    cmd.help = "Show or hide the buff timers.";
    cmd.handler = onHudCommand;
    s_chat->registerCommand(s_self, &cmd, &hook);
}

static void setUpChord(void) {
    ol_chord_desc chord;
    ol_input_rule rule;
    if (s_pad == NULL) return;
    memset(&chord, 0, sizeof(chord));
    chord.structSize = sizeof(chord);
    chord.buttons = OL_PAD_LB | OL_PAD_RB;
    chord.holdMs = HUD_CHORD_HOLD_MS;
    chord.contexts = OL_PAD_CTX_WORLD;
    chord.name = HUD_ID ".toggle";
    chord.label = "Toggle buff timers";
    chord.callback = onChord;
    s_pad->registerChord(s_self, &chord, &rule);
}

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) {
    ol_result r;
    ol_text_hook textHook;
    s_self = params->self;
    s_api = params->api;
    memset(s_timers, 0, sizeof(s_timers));
    memset(s_markers, 0, sizeof(s_markers));
    s_serverFrame = 0;
    s_localPlayerKnown = 0;
    s_hudOverlay.value = 0;
    s_hudVisible = 1;

    r = s_api->queryService(s_self, OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION, (const void**)&s_overlay);
    if (r != OL_OK) return r;
    s_world = (const ol_world_api*)optionalTable(OL_SERVICE_WORLD, OL_WORLD_VERSION);
    s_uix = (const ol_ui_ext_api*)optionalTable(OL_SERVICE_UI_EXT, OL_CLIENT_API_VERSION);
    s_stash = (const ol_stash_ui_api*)optionalTable(OL_SERVICE_STASH_UI, OL_CLIENT_API_VERSION);
    s_strings = (const ol_strings_ui_api*)optionalTable(OL_SERVICE_STRINGS_UI, OL_CLIENT_API_VERSION);
    s_chat = (const ol_chat_api*)optionalTable(OL_SERVICE_CHAT, OL_CLIENT_API_VERSION);
    s_pad = (const ol_controller_api*)optionalTable(OL_SERVICE_CONTROLLER, OL_CLIENT_API_VERSION);
    s_automap = (const ol_automap_api*)optionalTable(OL_SERVICE_AUTOMAP, OL_CLIENT_API_VERSION);

    subscribeUi(OL_EVENT_FACT, onFact);
    subscribeUi(OL_EVENT_JOIN_STATE, onJoinState);
    subscribeUi(OL_EVENT_UI_PUSH, onUiPush);
    subscribeUi(OL_EVENT_ENCOUNTER, onEncounter);
    subscribeUi(OL_EVENT_UNIT_REMOVED, onUnitRemoved);

    setUpOverlay();
    if (s_strings != NULL) s_strings->addSkillTooltipListener(s_self, 0, onSkillTooltip, NULL, &textHook);
    setUpStashTab();
    setUpChat();
    setUpChord();

    s_api->log(s_self, OL_LOG_INFO, "client HUD sample loaded");
    return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) {
    /* The core removes overlays, tabs, hooks, markers and subscriptions in
     * reverse order; nothing here outlives the plugin. */
    (void)self;
    s_overlay = NULL;
}
