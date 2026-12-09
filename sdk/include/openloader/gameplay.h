/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/gameplay.h> - Open API v1: the X6 Gameplay core contract
 * (OL_SERVICE_GAMEPLAY) [SG-01..03, SG-06].
 *
 * Host-neutral: the same plugin source builds and runs against the client
 * core with an in-process game, a reference server, or a standalone game
 * server on Linux. Therefore this header (and everything it includes) uses
 * only <stddef.h>, <stdint.h> and other OpenLoader headers: no platform
 * header, no engine type, no engine pointer. Games, units, items and players
 * are integers or integer handles; a stale one gives OL_ERR_NOT_FOUND or
 * OL_ERR_STALE_HANDLE, never a crash.
 *
 * Area headers <openloader/gameplay/...h> (stats, combat, registries, items,
 * stash, monsters, pets, world, host, levelgen, npc, saves) layer on this core
 * and use only the shapes defined here:
 *
 *   EVENT     notify: a handler sees a host copy and cannot change anything.
 *   DECISION  a priority-ordered chain over one decision point: each handler
 *             may OBSERVE, MODIFY the `out` struct (the host checks it and the
 *             next handler sees it) or VETO (later handlers are not called).
 *   REGISTRY  named entries a plugin registers (custom ids resolved by name).
 *   QUERY     a copy-out read into a struct the plugin owns.
 *   ACTION    a request queued now and applied by the host at its next safe
 *             point (at the latest the end of the game frame); OL_OK means
 *             queued, not done.
 *
 * Threading. Each game is owned by one thread (several games may run on
 * several threads). Handlers run on the owning thread of the event's game.
 * Queries and actions that name a game are allowed only on that game's
 * thread (inside a handler or a task posted for that game), else
 * OL_ERR_WRONG_THREAD. enumGames is ANY.
 *
 * Conventions follow the game server SDK this contract is aligned with:
 * size-first structs with the same layouts for the core events and views,
 * event ids 1..5 with the same meaning, the same handler return codes, unit
 * type numbers, 4CC item codes, fixed-point damage amounts (x256) with
 * whole-point life in views, per-plugin action caps and a per-plugin
 * deterministic random stream.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_H
#define OPENLOADER_SDK_GAMEPLAY_H

#include <openloader/api.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_GAMEPLAY_VERSION OL_MAKE_VERSION(1, 0)

/* ---- Shared game vocabulary (also used by client_world.h) ---------------- */

/* Unit types in the game's own order. */
#define OL_UNIT_PLAYER  0u
#define OL_UNIT_MONSTER 1u
#define OL_UNIT_OBJECT  2u
#define OL_UNIT_MISSILE 3u
#define OL_UNIT_ITEM    4u
#define OL_UNIT_TILE    5u
#define OL_UNIT_NONE    0xFFFFFFFFu /* "no unit" (no killer, no owner) */

#define OL_UNIT_MASK(type) (1u << (type)) /* for type filters */

/* A 4-character item code packed little-endian: OL_ITEM_CODE('h','p','1',' '). */
#define OL_ITEM_CODE(a, b, c, d)                                                           \
    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) | ((uint32_t)(uint8_t)(c) << 16) | \
     ((uint32_t)(uint8_t)(d) << 24))

/* Item qualities in the game's numbering; 0 = let the host roll (requests)
 * or unknown (views). */
#define OL_QUALITY_ROLL     0u
#define OL_QUALITY_LOW      1u
#define OL_QUALITY_NORMAL   2u
#define OL_QUALITY_SUPERIOR 3u
#define OL_QUALITY_MAGIC    4u
#define OL_QUALITY_SET      5u
#define OL_QUALITY_RARE     6u
#define OL_QUALITY_UNIQUE   7u
#define OL_QUALITY_CRAFTED  8u

#define OL_DIFFICULTY_NORMAL    0u
#define OL_DIFFICULTY_NIGHTMARE 1u
#define OL_DIFFICULTY_HELL      2u

#define OL_GAME_FRAMES_PER_SECOND 25u

/* Fixed point for damage amounts (and the decision structs that carry
 * them): value * 256. Gameplay VIEWS (unit, player) report life, mana and
 * stamina in WHOLE points, as the aligned server SDK does. Area headers keep
 * that split. client_world.h ol_unit_info.life is fixed point on purpose
 * (client precision); do not copy it into gameplay views. */
#define OL_FIXED_SHIFT 8
#define OL_FIXED_ONE   256
#define OL_TO_FIXED(whole)   ((int32_t)(whole) * OL_FIXED_ONE)
#define OL_FROM_FIXED(fixed) ((int32_t)(fixed) / OL_FIXED_ONE)

/* ---- Handles ------------------------------------------------------------- */

/* A game. The value is never reused within the host process, so it is also
 * the reuse-safe token: a game destroyed and a new one created at the same
 * engine slot get different values. */
OL_DEFINE_HANDLE(ol_game);
OL_DEFINE_HANDLE(ol_gameplay_sub); /* one gameplay subscription */

/* A unit inside one game: (type, id) as the game numbers them. */
typedef struct ol_unit_ref {
    uint32_t type; /* OL_UNIT_* */
    uint32_t id;
} ol_unit_ref;

/* ---- Shapes -------------------------------------------------------------- */

typedef enum ol_gameplay_shape {
    OL_SHAPE_EVENT = 1,
    OL_SHAPE_DECISION = 2,
    OL_SHAPE_REGISTRY = 3,
    OL_SHAPE_QUERY = 4,
    OL_SHAPE_ACTION = 5
} ol_gameplay_shape_t;

/* ol_gameplay_event.flags: what a handler of this event may do. */
#define OL_GAMEPLAY_EVF_MODIFY 0x1u
#define OL_GAMEPLAY_EVF_VETO   0x2u

/* The first member of every gameplay event payload. A host copy, valid only
 * during the handler; writing to it changes nothing. */
typedef struct ol_gameplay_event {
    uint32_t structSize; /* size of the whole payload as the host built it */
    uint32_t eventId;    /* OL_GAMEPLAY_EV_* or an area header's id */
    ol_game game;
    uint32_t frame;      /* the game's frame counter */
    uint32_t flags;      /* OL_GAMEPLAY_EVF_* */
} ol_gameplay_event;

/* The first member of every decision's `out` struct. reason is read only on
 * a veto: a code of the plugin's own, logged by the host (and shown as the
 * refusal reason where the host can). */
typedef struct ol_gameplay_out {
    uint32_t structSize;
    uint32_t reason;
} ol_gameplay_out;

/* What a handler returns. */
#define OL_DECISION_OBSERVE 0 /* no change: `out` is ignored */
#define OL_DECISION_MODIFY  1 /* take `out` (MODIFY events only) */
#define OL_DECISION_VETO    2 /* cancel (VETO events only); later handlers are skipped */

/* event: cast by event->eventId. out: the decision struct, NULL for notify
 * events. Both are host copies valid only during the call. */
typedef int32_t (OL_CALL *ol_gameplay_handler)(
    void* userData, const ol_gameplay_event* event, void* out) OL_NOEXCEPT_TYPE;

/* ---- Event ids ----------------------------------------------------------- */

/* 1..5: core events below (same ids and meaning as the aligned server SDK).
 * 6..14: reserved for that SDK's remaining v1.0 events (chat, item roll,
 *        monster spawn, monster kill, damage, skill cast, quest step, NPC
 *        interact, vendor stock); the area headers define their payloads
 *        under these ids so a bridge maps them one to one.
 * 15..255: reserved for this core.
 * 256 * n .. 256 * n + 255: area header n (OL_SERVICE_GAMEPLAY + n). */
#define OL_GAMEPLAY_EV_GAME_CREATE  1u /* notify */
#define OL_GAMEPLAY_EV_GAME_DESTROY 2u /* notify */
#define OL_GAMEPLAY_EV_GAME_FRAME   3u /* notify, once per game frame after its simulation */
#define OL_GAMEPLAY_EV_CLIENT_JOIN  4u /* veto: refuse the join */
#define OL_GAMEPLAY_EV_CLIENT_LEAVE 5u /* notify */

#define OL_GAME_HARDCORE  0x1u
#define OL_GAME_LADDER    0x2u
#define OL_GAME_EXPANSION 0x4u

#define OL_NAME_MAX 32u /* bytes of a game or character name array, with its NUL */

typedef struct ol_ev_game_create {
    ol_gameplay_event header;
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t gameFlags;   /* OL_GAME_* */
    uint32_t mapSeed;
    uint32_t reserved;
    char name[OL_NAME_MAX];
} ol_ev_game_create;

#define OL_GAME_END_EMPTY    0u /* the last player left */
#define OL_GAME_END_SHUTDOWN 1u /* the host stops */
#define OL_GAME_END_ERROR    2u

typedef struct ol_ev_game_destroy {
    ol_gameplay_event header;
    uint32_t reason;      /* OL_GAME_END_* */
    uint32_t reserved;
} ol_ev_game_destroy;

typedef struct ol_ev_game_frame {
    ol_gameplay_event header; /* header.frame = the frame that just ran */
    uint32_t players;
    uint32_t reserved;
} ol_ev_game_frame;

#define OL_PLAYER_HARDCORE  0x1u
#define OL_PLAYER_EXPANSION 0x2u
#define OL_PLAYER_DEAD      0x4u

typedef struct ol_ev_client_join {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t classId;
    uint32_t level;
    uint32_t playerFlags; /* OL_PLAYER_* */
    char name[OL_NAME_MAX];
} ol_ev_client_join;

typedef struct ol_client_join_out {
    ol_gameplay_out out;  /* veto only */
} ol_client_join_out;

#define OL_LEAVE_QUIT   0u
#define OL_LEAVE_DROP   1u /* the connection was lost */
#define OL_LEAVE_KICK   2u /* the host removed the player */
#define OL_LEAVE_PLUGIN 3u /* a plugin action */

typedef struct ol_ev_client_leave {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t reason;      /* OL_LEAVE_* */
} ol_ev_client_leave;

/* ---- Views (QUERY shape) ------------------------------------------------- */

typedef struct ol_game_info {
    uint32_t structSize;
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t gameFlags;   /* OL_GAME_* */
    uint32_t mapSeed;
    uint32_t frame;
    uint32_t playerCount;
    char name[OL_NAME_MAX];
} ol_game_info;

#define OL_NO_PARTY 0xFFFFFFFFu

typedef struct ol_player_view {
    uint32_t structSize;
    uint32_t playerId;
    uint32_t classId;
    uint32_t level;
    uint32_t playerFlags; /* OL_PLAYER_* */
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t partyId;     /* OL_NO_PARTY when in none */
    uint32_t reserved;
    char name[OL_NAME_MAX];
} ol_player_view;

/* Directed relation flags, from one player toward another. */
#define OL_RELATION_SAME_PARTY 0x1u
#define OL_RELATION_LOOT       0x2u /* allowed to loot the other's corpse */
#define OL_RELATION_MUTE       0x4u
#define OL_RELATION_SQUELCH    0x8u
#define OL_RELATION_HOSTILE    0x10u
#define OL_RELATION_LEADER     0x20u /* the other player leads the shared party */

/* ---- Limits a host guarantees at least ----------------------------------- */

#define OL_GAMEPLAY_MAX_SUBSCRIPTIONS    64u /* per plugin */
#define OL_GAMEPLAY_MAX_ACTIONS_PER_CALL 16u /* per plugin per dispatch */
#define OL_GAMEPLAY_MAX_PENDING_ACTIONS  64u /* per plugin per game */
#define OL_GAMEPLAY_MAX_PENDING_SPAWNS   8u  /* of which spawning actions */

/* ---- The gameplay table -------------------------------------------------- */

typedef struct ol_gameplay_api {
    uint32_t structSize;
    uint32_t version; /* OL_GAMEPLAY_VERSION */

    /* During ol_plugin_load, or on a game thread (applies from that game's
     * next dispatch). Handlers run by priority (lower first), then plugin
     * load order, then subscription order. OL_ERR_CONFLICT for the same
     * (event, handler, userData) twice; OL_ERR_LIMIT past
     * OL_GAMEPLAY_MAX_SUBSCRIPTIONS; OL_ERR_NOT_FOUND for an id no area of
     * this host provides. */
    ol_result (OL_CALL *subscribe)(ol_plugin self, uint32_t eventId, int32_t priority, ol_gameplay_handler handler,
                                   void* userData, ol_gameplay_sub* outSubscription) OL_NOEXCEPT_TYPE;
    /* ANY. Returns once the handler is not running and will not run again. */
    ol_result (OL_CALL *unsubscribe)(ol_plugin self, ol_gameplay_sub subscription) OL_NOEXCEPT_TYPE;

    /* ANY. Live games, oldest first. Array copy-out (ol_game has no
     * structSize; plain array). */
    ol_result (OL_CALL *enumGames)(ol_plugin self, ol_game* out, uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* The game's thread. */
    ol_result (OL_CALL *getGameInfo)(ol_plugin self, ol_game game, ol_game_info* out) OL_NOEXCEPT_TYPE;
    /* The game's thread. Player ids in join order (plain uint32_t array). */
    ol_result (OL_CALL *enumPlayers)(ol_plugin self, ol_game game, uint32_t* outPlayerIds, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getPlayer)(ol_plugin self, ol_game game, uint32_t playerId, ol_player_view* out) OL_NOEXCEPT_TYPE;
    /* The game's thread. OL_RELATION_* from fromPlayer toward toPlayer. */
    ol_result (OL_CALL *getRelation)(ol_plugin self, ol_game game, uint32_t fromPlayer, uint32_t toPlayer,
                                     uint32_t* outFlags) OL_NOEXCEPT_TYPE;

    /* The game's thread. The next value of this plugin's own random stream
     * for this game: seeded from the game's seed and the plugin id, so it is
     * repeatable, and it never draws from the host's own streams. */
    ol_result (OL_CALL *nextRandom)(ol_plugin self, ol_game game, uint32_t* outValue) OL_NOEXCEPT_TYPE;

    /* The game's thread (ACTION shape). Queue the request (structSize first;
     * actionId and its struct come from an area header). Checked when queued
     * (OL_ERR_INVALID_ARG, OL_ERR_NOT_FOUND, OL_ERR_LIMIT); applied at the
     * next safe point. An action stays queued when the event that triggered
     * it is vetoed. */
    ol_result (OL_CALL *submitAction)(ol_plugin self, ol_game game, uint32_t actionId,
                                      const void* request) OL_NOEXCEPT_TYPE;
} ol_gameplay_api;

#define OL_GAMEPLAY_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_gameplay_api, submitAction) + sizeof(void (*)(void))))

/* Layout checks for both 64-bit data models (LP64 and LLP64 agree: no field
 * here is a `long`). */
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_game) == 8u, "ol_game");
OL_STATIC_ASSERT(sizeof(ol_unit_ref) == 8u, "ol_unit_ref");
OL_STATIC_ASSERT(sizeof(ol_gameplay_event) == 24u && offsetof(ol_gameplay_event, game) == 8u, "ol_gameplay_event");
OL_STATIC_ASSERT(sizeof(ol_gameplay_out) == 8u, "ol_gameplay_out");
OL_STATIC_ASSERT(sizeof(ol_ev_game_create) == 72u && offsetof(ol_ev_game_create, name) == 40u, "ol_ev_game_create");
OL_STATIC_ASSERT(sizeof(ol_ev_game_destroy) == 32u, "ol_ev_game_destroy");
OL_STATIC_ASSERT(sizeof(ol_ev_game_frame) == 32u, "ol_ev_game_frame");
OL_STATIC_ASSERT(sizeof(ol_ev_client_join) == 72u && sizeof(ol_client_join_out) == 8u, "ol_ev_client_join");
OL_STATIC_ASSERT(sizeof(ol_ev_client_leave) == 32u, "ol_ev_client_leave");
OL_STATIC_ASSERT(sizeof(ol_game_info) == 56u, "ol_game_info");
OL_STATIC_ASSERT(sizeof(ol_player_view) == 72u && offsetof(ol_player_view, name) == 40u, "ol_player_view");
OL_STATIC_ASSERT(OL_GAMEPLAY_API_V1_SIZE == 80u, "ol_gameplay_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_H */
