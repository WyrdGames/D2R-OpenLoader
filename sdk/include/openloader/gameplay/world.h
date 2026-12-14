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
 * <openloader/gameplay/world.h> - Game world (area 8)
 * [AU-06, SG-07..16].
 *
 * Area queries, enter/exit events, town portal and waypoint decisions,
 * difficulty and timer queries, player position, terrain, monster density,
 * quest step events (EV_QUEST_STEP, id 12) and area ambient triggers. The
 * EV_QUEST_STEP payload is byte-exact with the aligned game server SDK.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_WORLD_H
#define OPENLOADER_SDK_GAMEPLAY_WORLD_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_WORLD_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_WORLD_GAMEPLAY (OL_SERVICE_GAMEPLAY + 8u) /* 508 */

/* ---- Event ids ----------------------------------------------------------- */

/* id 12 is the aligned-SDK slot reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_QUEST_STEP 12u /* notify [SG-16] */

/* Area 8 base = 2048. */
#define OL_GAMEPLAY_EV_AREA_ENTER     2048u /* notify            [SG-08] */
#define OL_GAMEPLAY_EV_AREA_EXIT      2049u /* notify            [SG-08] */
#define OL_GAMEPLAY_EV_TOWN_PORTAL    2050u /* decision (veto)   [SG-09] */
#define OL_GAMEPLAY_EV_WAYPOINT       2051u /* decision (veto)   [SG-10] */
#define OL_GAMEPLAY_EV_AREA_AMBIENT   2052u /* notify            [AU-06] */

/* ---- Quest step event (id 12, byte-exact with d2rgs_ev_quest_step) ------- */

typedef struct ol_ev_quest_step {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t questId;  /* quest record word */
    uint32_t bit;      /* 0..15 */
    uint32_t set;      /* 1 set, 0 cleared */
    uint32_t oldWord;
    uint32_t newWord;
} ol_ev_quest_step;

/* ---- Area events --------------------------------------------------------- */

typedef struct ol_ev_area_enter {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t areaId;
    uint32_t fromAreaId; /* 0 for game entry */
    uint32_t reserved;
} ol_ev_area_enter;

typedef struct ol_ev_area_exit {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t areaId;
    uint32_t toAreaId; /* 0 for game exit */
    uint32_t reserved;
} ol_ev_area_exit;

/* ---- Town portal --------------------------------------------------------- */

typedef struct ol_ev_town_portal {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t fromAreaId;
    uint32_t toAreaId;
    uint32_t reserved;
} ol_ev_town_portal;

typedef struct ol_town_portal_out {
    ol_gameplay_out out; /* veto only */
} ol_town_portal_out;

/* ---- Waypoint ------------------------------------------------------------ */

typedef struct ol_ev_waypoint {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t fromAreaId;
    uint32_t toAreaId;
    uint32_t reserved;
} ol_ev_waypoint;

typedef struct ol_waypoint_out {
    ol_gameplay_out out; /* veto only */
} ol_waypoint_out;

/* ---- Area ambient sound trigger ------------------------------------------ */

typedef struct ol_ev_area_ambient {
    ol_gameplay_event header;
    uint32_t areaId;
    uint32_t soundId;
    int32_t x;
    int32_t y;
} ol_ev_area_ambient;

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_area_info {
    uint32_t structSize;
    uint32_t areaId;
    uint32_t act;         /* 0..4 */
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t isTown;      /* 1 if this area is a town */
    uint32_t monsterLevel;
    uint32_t width;       /* subtiles */
    uint32_t height;
} ol_area_info;

typedef struct ol_game_timer {
    uint32_t structSize;
    uint32_t elapsedFrames;
    uint32_t expiryFrames;   /* 0 = no expiry */
    uint32_t reserved;
} ol_game_timer;

typedef struct ol_terrain_info {
    uint32_t structSize;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t flags;    /* walkable, etc., host-defined */
    uint32_t reserved;
} ol_terrain_info;

/* ---- The world table ----------------------------------------------------- */

typedef struct ol_world_api {
    uint32_t structSize;
    uint32_t version; /* OL_WORLD_VERSION */

    /* The game's thread. [SG-07] */
    ol_result (OL_CALL *getArea)(ol_plugin self, ol_game game, uint32_t areaId,
                                 ol_area_info* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Active areas. [SG-07] */
    ol_result (OL_CALL *enumAreas)(ol_plugin self, ol_game game,
                                   uint32_t* outAreaIds, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. [SG-11] */
    ol_result (OL_CALL *getDifficulty)(ol_plugin self, ol_game game,
                                       uint32_t* outDifficulty) OL_NOEXCEPT_TYPE;

    /* The game's thread. [SG-12] */
    ol_result (OL_CALL *getGameTimer)(ol_plugin self, ol_game game,
                                      ol_game_timer* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Player's position. [SG-13] */
    ol_result (OL_CALL *getPlayerPosition)(ol_plugin self, ol_game game,
                                           uint32_t playerId, uint32_t* outAreaId,
                                           int32_t* outX,
                                           int32_t* outY) OL_NOEXCEPT_TYPE;

    /* The game's thread. Monster count in an area. [SG-14] */
    ol_result (OL_CALL *getAreaMonsterCount)(ol_plugin self, ol_game game,
                                             uint32_t areaId,
                                             uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. Terrain at a subtile. [SG-15] */
    ol_result (OL_CALL *getTerrain)(ol_plugin self, ol_game game, uint32_t areaId,
                                    int32_t x, int32_t y,
                                    ol_terrain_info* out) OL_NOEXCEPT_TYPE;

    /* Any thread while attached. Sets *outIsTown to 1 if areaId is a stock or registered town level, 0 otherwise. */
    ol_result (OL_CALL *isTownLevel)(ol_plugin self, ol_game game, uint32_t areaId,
                                     uint8_t* outIsTown) OL_NOEXCEPT_TYPE;
} ol_world_api;

#define OL_WORLD_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_world_api, getTerrain) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_quest_step) == 48u, "ol_ev_quest_step");
OL_STATIC_ASSERT(sizeof(ol_ev_area_enter) == 40u, "ol_ev_area_enter");
OL_STATIC_ASSERT(sizeof(ol_ev_area_exit) == 40u, "ol_ev_area_exit");
OL_STATIC_ASSERT(sizeof(ol_ev_town_portal) == 40u, "ol_ev_town_portal");
OL_STATIC_ASSERT(sizeof(ol_town_portal_out) == 8u, "ol_town_portal_out");
OL_STATIC_ASSERT(sizeof(ol_ev_waypoint) == 40u, "ol_ev_waypoint");
OL_STATIC_ASSERT(sizeof(ol_waypoint_out) == 8u, "ol_waypoint_out");
OL_STATIC_ASSERT(sizeof(ol_ev_area_ambient) == 40u, "ol_ev_area_ambient");
OL_STATIC_ASSERT(sizeof(ol_area_info) == 32u, "ol_area_info");
OL_STATIC_ASSERT(sizeof(ol_game_timer) == 16u, "ol_game_timer");
OL_STATIC_ASSERT(sizeof(ol_terrain_info) == 24u, "ol_terrain_info");
OL_STATIC_ASSERT(OL_WORLD_API_V1_SIZE == 64u, "ol_world_api");
OL_STATIC_ASSERT(sizeof(ol_world_api) == 72u, "ol_world_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_WORLD_H */
