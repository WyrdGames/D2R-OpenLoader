/* SPDX-License-Identifier: MIT
 *
 * The reference gameplay plugin: one small plugin that uses every shape of
 * the X6 Gameplay API, in plain C, against any host that sets
 * OL_CAP_GAMEPLAY (a game server, server_ref, the in-process game).
 *
 *   EVENT     MONSTER_KILL counts kills per player; CLIENT_JOIN greets.
 *   DECISION  CHAT: rewrites a filtered word (MODIFY), swallows "/" commands
 *             (VETO). EXPERIENCE: +10 percent (MODIFY).
 *   REGISTRY  a state ("sample_rage") and a calc ("sample_double"), during load.
 *   QUERY     getStat for "/stats"; the host log line for each reward.
 *   ACTION    SEND_CHAT replies, SPAWN_ITEM every third kill, an automap
 *             marker where a monster died, APPLY_STATE "sample_rage".
 *   SAVES     the kill count follows the character (EV_SAVE / EV_LOAD).
 *
 * Every table it needs past the core gameplay table is optional: a host
 * that does not serve an area makes the feature quietly absent.
 * tests/contract/runner_server_ref/ loads this library into server_ref and
 * checks each behaviour above.
 */
#include <openloader/api.h>
#include <openloader/gameplay.h>
#include <openloader/gameplay/combat.h>
#include <openloader/gameplay/host.h>
#include <openloader/gameplay/items.h>
#include <openloader/gameplay/levelgen.h>
#include <openloader/gameplay/monsters.h>
#include <openloader/gameplay/registries.h>
#include <openloader/gameplay/saves.h>
#include <openloader/gameplay/stats.h>

#include <stdio.h>
#include <string.h>

#define SAMPLE_MAX_PLAYERS 64
#define SAMPLE_KILLS_PER_REWARD 3u
#define SAMPLE_FILTERED_WORD "darn"

static ol_plugin s_self;
static const ol_core_api* s_api;
static const ol_gameplay_api* s_gp;
static const ol_stats_api* s_stats;         /* optional */
static const ol_registries_api* s_reg;      /* optional */
static const ol_saves_api* s_saves;         /* optional */
static const ol_host_gameplay_api* s_host;  /* optional */
static uint32_t s_rageState;                /* runtime id of "sample_rage", 0 when not registered */

/* Kill counts per (game, player). Handlers run on the game's thread; one
 * game's players never touch another game's slots. */
typedef struct KillSlot {
    uint64_t game;
    uint32_t playerId;
    uint32_t kills;
} KillSlot;
static KillSlot s_kills[SAMPLE_MAX_PLAYERS];

static KillSlot* killSlot(ol_game game, uint32_t playerId, int create) {
    KillSlot* freeSlot = NULL;
    for (int i = 0; i < SAMPLE_MAX_PLAYERS; ++i) {
        if (s_kills[i].game == game.value && s_kills[i].playerId == playerId) return &s_kills[i];
        if (s_kills[i].game == 0 && freeSlot == NULL) freeSlot = &s_kills[i];
    }
    if (!create || freeSlot == NULL) return NULL;
    freeSlot->game = game.value;
    freeSlot->playerId = playerId;
    freeSlot->kills = 0;
    return freeSlot;
}

static void say(ol_game game, uint32_t playerId, const char* text) {
    ol_act_send_chat a;
    memset(&a, 0, sizeof(a));
    a.structSize = sizeof(a);
    a.actionId = OL_GAMEPLAY_ACT_SEND_CHAT;
    a.playerId = playerId;
    a.len = (uint32_t)strlen(text);
    if (a.len == 0 || a.len >= OL_GAMEPLAY_TEXT_MAX) return;
    memcpy(a.text, text, a.len);
    s_gp->submitAction(s_self, game, OL_GAMEPLAY_ACT_SEND_CHAT, &a);
}

/* ---- EVENT ------------------------------------------------------------------ */

static int32_t OL_CALL onClientJoin(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_client_join* ev = (const ol_ev_client_join*)event;
    char line[96];
    (void)userData;
    (void)out;
    /* The join is still a decision here (another plugin may veto it), so the
     * greeting is an action: it applies only if the player is still there
     * at the next safe point. */
    snprintf(line, sizeof(line), "Welcome, %s. Type /kills or /stats.", ev->name);
    say(event->game, ev->playerId, line);
    return OL_DECISION_OBSERVE;
}

static int32_t OL_CALL onMonsterKill(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_monster_kill* ev = (const ol_ev_monster_kill*)event;
    KillSlot* slot;
    (void)userData;
    (void)out;
    if (ev->killer.type != OL_UNIT_PLAYER) return OL_DECISION_OBSERVE;
    slot = killSlot(event->game, ev->killer.id, 1);
    if (slot == NULL) return OL_DECISION_OBSERVE;
    ++slot->kills;

    {
        /* ACTION: mark the spot */
        ol_act_automap_marker m;
        memset(&m, 0, sizeof(m));
        m.structSize = sizeof(m);
        m.actionId = OL_GAMEPLAY_ACT_AUTOMAP_MARKER;
        m.areaId = ev->areaId;
        m.x = ev->x;
        m.y = ev->y;
        m.kind = OL_MARKER_CUSTOM;
        s_gp->submitAction(s_self, event->game, m.actionId, &m);
    }
    if (slot->kills % SAMPLE_KILLS_PER_REWARD == 0) {
        /* ACTION: a reward potion every third kill */
        ol_spawn_item si;
        memset(&si, 0, sizeof(si));
        si.structSize = sizeof(si);
        si.playerId = ev->killer.id;
        si.code = OL_ITEM_CODE('h', 'p', '1', ' ');
        si.quality = OL_QUALITY_NORMAL;
        si.ilvl = 1;
        s_gp->submitAction(s_self, event->game, OL_GAMEPLAY_ACT_SPAWN_ITEM, &si);
        if (s_host != NULL) s_host->gameLog(s_self, event->game, OL_LOG_INFO, "reward potion queued");
        if (s_rageState != 0) {
            ol_act_apply_state st;
            memset(&st, 0, sizeof(st));
            st.structSize = sizeof(st);
            st.actionId = OL_GAMEPLAY_ACT_APPLY_STATE;
            st.unit = ev->killer;
            st.stateId = s_rageState;
            st.frames = 5u * OL_GAME_FRAMES_PER_SECOND;
            s_gp->submitAction(s_self, event->game, st.actionId, &st);
        }
    }
    return OL_DECISION_OBSERVE;
}

/* ---- DECISION ---------------------------------------------------------------- */

static int32_t OL_CALL onChat(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_chat* ev = (const ol_ev_chat*)event;
    ol_chat_out* o = (ol_chat_out*)out;
    (void)userData;

    if (ev->len > 0 && ev->text[0] == '/') {
        char line[96];
        if (ev->len == 6 && memcmp(ev->text, "/kills", 6) == 0) {
            KillSlot* slot = killSlot(event->game, ev->playerId, 0);
            snprintf(line, sizeof(line), "You have %u kills.", slot ? slot->kills : 0u);
            say(event->game, ev->playerId, line);
        } else if (ev->len == 6 && memcmp(ev->text, "/stats", 6) == 0 && s_stats != NULL) {
            /* QUERY: stat 0 (strength in the game's numbering) */
            int32_t value = 0;
            ol_unit_ref me;
            me.type = OL_UNIT_PLAYER;
            me.id = ev->playerId;
            if (s_stats->getStat(s_self, event->game, me, 0, 0, &value) == OL_OK) {
                snprintf(line, sizeof(line), "Stat 0 is %d.", (int)value);
                say(event->game, ev->playerId, line);
            }
        }
        /* commands never reach the other players; the queued replies still apply */
        o->out.reason = 1;
        return OL_DECISION_VETO;
    }

    {
        /* MODIFY: star out the filtered word, in place, every occurrence */
        size_t wordLen = strlen(SAMPLE_FILTERED_WORD);
        int changed = 0;
        uint32_t i;
        memcpy(o->text, ev->text, ev->len);
        o->text[ev->len] = '\0';
        o->len = ev->len;
        for (i = 0; i + wordLen <= o->len; ++i) {
            if (memcmp(o->text + i, SAMPLE_FILTERED_WORD, wordLen) == 0) {
                memset(o->text + i, '*', wordLen);
                changed = 1;
            }
        }
        return changed ? OL_DECISION_MODIFY : OL_DECISION_OBSERVE;
    }
}

static int32_t OL_CALL onExperience(void* userData, const ol_gameplay_event* event, void* out) {
    ol_experience_out* o = (ol_experience_out*)out;
    (void)userData;
    (void)event;
    /* out already holds the amount so far (earlier handlers included) */
    o->amount += o->amount / 10u;
    return OL_DECISION_MODIFY;
}

/* ---- SAVES --------------------------------------------------------------------- */

static int32_t OL_CALL onSave(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_save* ev = (const ol_ev_save*)event;
    KillSlot* slot = killSlot(event->game, ev->playerId, 0);
    uint8_t blob[4];
    (void)userData;
    (void)out;
    if (s_saves == NULL || slot == NULL) return OL_DECISION_OBSERVE;
    blob[0] = (uint8_t)slot->kills;
    blob[1] = (uint8_t)(slot->kills >> 8);
    blob[2] = (uint8_t)(slot->kills >> 16);
    blob[3] = (uint8_t)(slot->kills >> 24);
    s_saves->setPluginData(s_self, event->game, ev->playerId, blob, sizeof(blob));
    return OL_DECISION_OBSERVE;
}

static int32_t OL_CALL onLoad(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_load* ev = (const ol_ev_load*)event;
    uint8_t blob[4];
    uint32_t size = 0;
    KillSlot* slot;
    (void)userData;
    (void)out;
    if (s_saves == NULL) return OL_DECISION_OBSERVE;
    if (s_saves->getPluginData(s_self, event->game, ev->playerId, blob, sizeof(blob), &size) != OL_OK ||
        size != sizeof(blob))
        return OL_DECISION_OBSERVE;
    slot = killSlot(event->game, ev->playerId, 1);
    if (slot != NULL)
        slot->kills = (uint32_t)blob[0] | ((uint32_t)blob[1] << 8) | ((uint32_t)blob[2] << 16) |
                      ((uint32_t)blob[3] << 24);
    return OL_DECISION_OBSERVE;
}

static int32_t OL_CALL onClientLeave(void* userData, const ol_gameplay_event* event, void* out) {
    const ol_ev_client_leave* ev = (const ol_ev_client_leave*)event;
    KillSlot* slot = killSlot(event->game, ev->playerId, 0);
    (void)userData;
    (void)out;
    if (slot != NULL) memset(slot, 0, sizeof(*slot)); /* EV_SAVE ran before this */
    return OL_DECISION_OBSERVE;
}

static int32_t OL_CALL onGameDestroy(void* userData, const ol_gameplay_event* event, void* out) {
    (void)userData;
    (void)out;
    for (int i = 0; i < SAMPLE_MAX_PLAYERS; ++i)
        if (s_kills[i].game == event->game.value) memset(&s_kills[i], 0, sizeof(s_kills[i]));
    return OL_DECISION_OBSERVE;
}

/* ---- REGISTRY ------------------------------------------------------------------- */

static int32_t OL_CALL sampleDouble(void* userData, ol_game game, ol_unit_ref unit, uint32_t skillId, uint32_t level) {
    (void)userData;
    (void)game;
    (void)unit;
    (void)skillId;
    return (int32_t)level * 2;
}

/* ---- Plugin entry points --------------------------------------------------------- */

static const ol_plugin_manifest s_manifest = {
    .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
    .apiVersion = OL_API_VERSION,
    .id = "sample.gameplay",
    .name = "Gameplay Sample",
    .version = "1.1.0",
    .flags = OL_PLUGIN_FLAG_GAMEPLAY,
    .priority = 0,
    .requiredCaps = OL_CAP_GAMEPLAY, /* nothing to do without an authoritative game */
    .dependencies = NULL,
    .dependencyCount = 0,
    .reserved = 0,
};

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) { return &s_manifest; }

static const void* optionalTable(uint32_t serviceId, uint32_t version) {
    const void* table = NULL;
    return s_api->queryService(s_self, serviceId, version, &table) == OL_OK ? table : NULL;
}

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) {
    ol_gameplay_sub sub;
    ol_result r;
    s_self = params->self;
    s_api = params->api;
    memset(s_kills, 0, sizeof(s_kills));
    s_rageState = 0;

    r = s_api->queryService(s_self, OL_SERVICE_GAMEPLAY, OL_GAMEPLAY_VERSION, (const void**)&s_gp);
    if (r != OL_OK) return r;
    s_stats = (const ol_stats_api*)optionalTable(OL_SERVICE_STATS, OL_STATS_VERSION);
    s_reg = (const ol_registries_api*)optionalTable(OL_SERVICE_REGISTRIES, OL_REGISTRIES_VERSION);
    s_saves = (const ol_saves_api*)optionalTable(OL_SERVICE_SAVES, OL_SAVES_VERSION);
    s_host = (const ol_host_gameplay_api*)optionalTable(OL_SERVICE_HOST_GAMEPLAY, OL_HOST_GAMEPLAY_VERSION);

    /* EVENT and DECISION subscriptions. The host removes them all at unload. */
    if ((r = s_gp->subscribe(s_self, OL_GAMEPLAY_EV_CLIENT_JOIN, 0, onClientJoin, NULL, &sub)) != OL_OK) return r;
    if ((r = s_gp->subscribe(s_self, OL_GAMEPLAY_EV_CLIENT_LEAVE, 0, onClientLeave, NULL, &sub)) != OL_OK) return r;
    if ((r = s_gp->subscribe(s_self, OL_GAMEPLAY_EV_GAME_DESTROY, 0, onGameDestroy, NULL, &sub)) != OL_OK) return r;
    if ((r = s_gp->subscribe(s_self, OL_GAMEPLAY_EV_CHAT, 0, onChat, NULL, &sub)) != OL_OK) return r;
    /* areas 2, 6, 12: optional */
    s_gp->subscribe(s_self, OL_GAMEPLAY_EV_EXPERIENCE, 0, onExperience, NULL, &sub);
    s_gp->subscribe(s_self, OL_GAMEPLAY_EV_MONSTER_KILL, 0, onMonsterKill, NULL, &sub);
    if (s_saves != NULL) {
        s_gp->subscribe(s_self, OL_GAMEPLAY_EV_SAVE, 0, onSave, NULL, &sub);
        s_gp->subscribe(s_self, OL_GAMEPLAY_EV_LOAD, 0, onLoad, NULL, &sub);
    }

    /* REGISTRY: only during load */
    if (s_reg != NULL) {
        ol_registration reg;
        uint32_t calcId = 0;
        if (s_reg->registerState(s_self, "sample_rage", &s_rageState, &reg) != OL_OK) s_rageState = 0;
        s_reg->registerCalcCode(s_self, "sample_double", sampleDouble, NULL, &calcId, &reg);
    }
    s_api->log(s_self, OL_LOG_INFO, "gameplay sample loaded");
    return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) {
    (void)self;
    s_gp = NULL;
}
