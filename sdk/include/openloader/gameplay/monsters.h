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
 * <openloader/gameplay/monsters.h> - Monster AI and spawning (area 6)
 * [AI-01..07].
 *
 * Monster spawn/kill events (EV_MONSTER_SPAWN id 8, EV_MONSTER_KILL id 9),
 * spawn-monster action, unit view query, and monster AI behaviour. The
 * event payloads for ids 8 and 9, the spawn action struct and the unit
 * view are byte-exact with the aligned game server SDK.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_MONSTERS_H
#define OPENLOADER_SDK_GAMEPLAY_MONSTERS_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_MONSTERS_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_MONSTERS (OL_SERVICE_GAMEPLAY + 6u) /* 506 */

/* ---- Event ids ----------------------------------------------------------- */

/* ids 8 and 9 are the aligned-SDK slots reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_MONSTER_SPAWN 8u /* notify [AI-03] */
#define OL_GAMEPLAY_EV_MONSTER_KILL  9u /* notify [AI-04] */

/* Area 6 base = 1536. */
#define OL_GAMEPLAY_EV_MONSTER_AI 1536u /* decision (modify) [AI-07] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_SPAWN_MONSTER 1536u /* [AI-05] */

/* ---- Spawn kinds (d2rgs-aligned) ----------------------------------------- */

#define OL_SPAWN_PRESET 0u
#define OL_SPAWN_RANDOM 1u
#define OL_SPAWN_MINION 2u
#define OL_SPAWN_SUMMON 3u
#define OL_SPAWN_PLUGIN 4u

/* ---- Monster flags (d2rgs-aligned) --------------------------------------- */

#define OL_MONSTER_CHAMPION    0x1u
#define OL_MONSTER_UNIQUE      0x2u
#define OL_MONSTER_SUPERUNIQUE 0x4u
#define OL_MONSTER_MINION      0x8u

/* ---- Unit flags ---------------------------------------------------------- */

#define OL_UNITF_ALIVE   0x1u
#define OL_UNITF_IN_TOWN 0x2u

/* ---- Monster spawn event (id 8, byte-exact with d2rgs_ev_monster_spawn) -- */

typedef struct ol_ev_monster_spawn {
    ol_gameplay_event header;
    ol_unit_ref monster;
    uint32_t classId;      /* monstats row */
    uint32_t level;        /* the final monster level */
    uint32_t areaId;       /* levels row */
    int32_t x;
    int32_t y;             /* subtiles */
    uint32_t spawnKind;    /* OL_SPAWN_* */
    uint32_t monsterFlags; /* OL_MONSTER_* */
    uint32_t reserved;
} ol_ev_monster_spawn;

/* ---- Monster kill event (id 9, byte-exact with d2rgs_ev_monster_kill) ---- */

typedef struct ol_ev_monster_kill {
    ol_gameplay_event header;
    ol_unit_ref monster;
    ol_unit_ref killer; /* OL_UNIT_NONE when nothing killed it */
    uint32_t classId;
    uint32_t level;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t reserved;
} ol_ev_monster_kill;

/* ---- Unit view (byte-exact with d2rgs_unit_view) ------------------------- */

typedef struct ol_unit_view {
    uint32_t structSize;
    uint32_t type;      /* OL_UNIT_* */
    uint32_t id;
    uint32_t classId;
    uint32_t mode;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    int32_t life;       /* whole points */
    int32_t maxLife;    /* whole points */
    ol_unit_ref owner;  /* OL_UNIT_NONE when unowned */
    uint32_t unitFlags; /* OL_UNITF_* */
    uint32_t reserved[3];
} ol_unit_view;

/* ---- Spawn monster action (byte-exact with d2rgs_spawn_monster) ---------- */

typedef struct ol_spawn_monster {
    uint32_t structSize;
    uint32_t classId;
    uint32_t playerId;     /* near this player (0 = use x, y) */
    int32_t x;
    int32_t y;
    uint32_t monsterFlags; /* OL_MONSTER_CHAMPION or OL_MONSTER_UNIQUE, or 0 */
} ol_spawn_monster;

/* ---- Monster AI event ---------------------------------------------------- */

#define OL_AI_IDLE   0u
#define OL_AI_CHASE  1u
#define OL_AI_ATTACK 2u
#define OL_AI_FLEE   3u
#define OL_AI_PATROL 4u

typedef struct ol_ev_monster_ai {
    ol_gameplay_event header;
    ol_unit_ref monster;
    uint32_t aiId;      /* the monster's AI function id [AI-01] */
    uint32_t state;     /* OL_AI_* the host chose */
    ol_unit_ref target; /* OL_UNIT_NONE when none */
    uint32_t reserved;
} ol_ev_monster_ai;

typedef struct ol_monster_ai_out {
    ol_gameplay_out out;
    uint32_t state;     /* OL_AI_*: override */
    uint32_t reserved;
} ol_monster_ai_out;

/* ---- The monsters table -------------------------------------------------- */

typedef struct ol_monsters_api {
    uint32_t structSize;
    uint32_t version; /* OL_MONSTERS_VERSION */

    /* The game's thread. [AI-06] */
    ol_result (OL_CALL *getUnit)(ol_plugin self, ol_game game,
                                 ol_unit_ref unit,
                                 ol_unit_view* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Units of one type in an area. [AI-02, AI-06] */
    ol_result (OL_CALL *enumUnits)(ol_plugin self, ol_game game,
                                   uint32_t areaId, uint32_t typeMask,
                                   ol_unit_ref* out, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;
} ol_monsters_api;

#define OL_MONSTERS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_monsters_api, enumUnits) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_monster_spawn) == 64u && offsetof(ol_ev_monster_spawn, classId) == 32u,
                 "ol_ev_monster_spawn");
OL_STATIC_ASSERT(sizeof(ol_ev_monster_kill) == 64u, "ol_ev_monster_kill");
OL_STATIC_ASSERT(sizeof(ol_unit_view) == 64u, "ol_unit_view");
OL_STATIC_ASSERT(sizeof(ol_spawn_monster) == 24u, "ol_spawn_monster");
OL_STATIC_ASSERT(sizeof(ol_ev_monster_ai) == 56u, "ol_ev_monster_ai");
OL_STATIC_ASSERT(sizeof(ol_monster_ai_out) == 16u, "ol_monster_ai_out");
OL_STATIC_ASSERT(OL_MONSTERS_API_V1_SIZE == 24u, "ol_monsters_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_MONSTERS_H */
