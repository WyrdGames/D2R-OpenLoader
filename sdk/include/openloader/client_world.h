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
 * <openloader/client_world.h> - Open API v1: the client's view of the world.
 *
 * Three tables, driven through the host's data and unit backends:
 *   OL_SERVICE_DATA          data tables: copy-out reads, column metadata,
 *                            reversible row patches, custom text tables,
 *                            digests for the join manifest
 *   OL_SERVICE_WORLD         units, items, inventory grids, encounters and the
 *                            handle registry [WU-01..03, WU-06, WU-12..15,
 *                            NW-05], item queries [IT-18, IT-19]; the session
 *                            [WU-04, WU-05, UI-14]; state and cooldown timers
 *                            [WU-07, WU-08]; client gameplay events: hit
 *                            [CB-03], player death [CB-14], skill cost
 *                            [CB-11]
 *   OL_SERVICE_ITEM_ACTIONS  item interactions the local player requests
 *
 * This is what the local client knows, including when it is joined to a
 * remote server; it never needs a server thread. Authoritative rules live in
 * <openloader/gameplay.h>. Units are ol_unit handles from the handle
 * registry: never engine pointers, never reused within a session; a unit that
 * left the client's view gives OL_ERR_STALE_HANDLE.
 *
 * Threads: WORLD and ITEM_ACTIONS functions are UI-thread only (the client
 * snapshot is owned there; getSession also allows the game thread); DATA reads are ANY (copy-out snapshots); DATA
 * patches are allowed during OL_PHASE_ATTACH or on the game thread.
 */

#ifndef OPENLOADER_SDK_CLIENT_WORLD_H
#define OPENLOADER_SDK_CLIENT_WORLD_H

#include <openloader/api.h>
#include <openloader/gameplay.h> /* the shared vocabulary: OL_UNIT_*, OL_ITEM_CODE, OL_QUALITY_* */

#ifdef __cplusplus
extern "C" {
#endif

#define OL_DATA_VERSION         OL_MAKE_VERSION(1, 0)
#define OL_WORLD_VERSION        OL_MAKE_VERSION(1, 0)
#define OL_ITEM_ACTIONS_VERSION OL_MAKE_VERSION(1, 0)

OL_DEFINE_HANDLE(ol_unit);        /* any client-side unit, items included */
OL_DEFINE_HANDLE(ol_table);       /* a data table or a custom table */
OL_DEFINE_HANDLE(ol_table_patch); /* one reversible row patch */
OL_DEFINE_HANDLE(ol_request);     /* one item-action request */

/* ---- Events (300..399) --------------------------------------------------- */

#define OL_EVENT_TABLES_LOADED  300u /* ol_event: data tables are readable (and patchable) */
#define OL_EVENT_UNIT_ADDED     301u /* ol_event_unit: a unit entered the client's view */
#define OL_EVENT_UNIT_REMOVED   302u /* ol_event_unit: the handle goes stale after delivery */
#define OL_EVENT_ENCOUNTER      303u /* ol_event_unit: a ranked monster became known */
#define OL_EVENT_AREA_CHANGED   304u /* ol_event_unit: the local player entered an area */
#define OL_EVENT_ITEM_REQUEST   305u /* ol_event_item_request: a request finished */
#define OL_EVENT_INVENTORY      306u /* ol_event_unit: an item of the local player moved */
#define OL_EVENT_SESSION        307u /* ol_event: a field of ol_session_info changed [WU-04, WU-05] */
#define OL_EVENT_STATE          308u /* ol_event_state: a state set or cleared [WU-07] */
#define OL_EVENT_COOLDOWN       309u /* ol_event_cooldown: a skill cooldown started or ended [WU-08] */
#define OL_EVENT_HIT            310u /* ol_event_hit: a hit the client saw [CB-03] */
#define OL_EVENT_PLAYER_DEATH   311u /* ol_event_player_death [CB-14] */
#define OL_EVENT_SKILL_COST     312u /* ol_event_skill_cost: a local skill use was paid [CB-11] */

/* Unit timers and costs come from what the client sees, refined by the
 * server's declared facts (net.h, envelope type 17) when the server sends
 * them: OL_TIMER_DECLARED marks a value the server declared. */
#define OL_TIMER_DECLARED 0x1u
#define OL_TIMER_INFINITE 0x2u /* no end (auras, passives) */
#define OL_TIMER_AURA     0x4u

typedef struct ol_event_unit {
    ol_event header;
    ol_unit unit;
    uint32_t type;       /* OL_UNIT_* */
    uint32_t id;
    uint32_t classId;
    uint32_t areaId;
    uint32_t flags;      /* OL_UNITF_* at the time of the event */
    uint32_t reserved;
} ol_event_unit;

typedef struct ol_event_item_request {
    ol_event header;
    ol_request request;
    ol_result result;    /* see ol_item_actions_api.submit */
    uint32_t reserved;
} ol_event_item_request;

typedef struct ol_event_state {
    ol_event header;
    ol_unit unit;
    uint32_t stateId;
    uint32_t set;        /* 1 set, 0 cleared */
    uint32_t endFrame;   /* game frame it ends; 0 = unknown or no end */
    uint32_t flags;      /* OL_TIMER_* */
} ol_event_state;

typedef struct ol_event_cooldown {
    ol_event header;
    ol_unit unit;
    uint32_t skillId;
    uint32_t endFrame;   /* 0 = the cooldown ended */
    uint32_t totalFrames;
    uint32_t flags;      /* OL_TIMER_* */
} ol_event_cooldown;

#define OL_HIT_CRITICAL       0x1u
#define OL_HIT_CRUSHING_BLOW  0x2u
#define OL_HIT_DEADLY_STRIKE  0x4u
#define OL_HIT_OPEN_WOUNDS    0x8u
#define OL_HIT_BLOCKED        0x10u
#define OL_HIT_KILL           0x20u
#define OL_HIT_DECLARED       0x40u /* the amounts came from declared facts */

typedef struct ol_event_hit {
    ol_event header;
    ol_unit attacker;    /* null when unknown */
    ol_unit target;
    uint32_t skillId;
    uint32_t flags;      /* OL_HIT_* */
    int32_t damage;      /* life lost, fixed point (OL_FIXED_ONE) */
    int32_t lifeBefore;  /* fixed point */
    int32_t lifeAfter;   /* fixed point */
    uint32_t damageTypes; /* bit per damage type, as the game numbers them */
} ol_event_hit;

#define OL_DEATH_LOCAL_PLAYER 0x1u
#define OL_DEATH_HARDCORE     0x2u
#define OL_DEATH_PVP          0x4u

typedef struct ol_event_player_death {
    ol_event header;
    ol_unit player;
    ol_unit killer;      /* null when unknown */
    uint32_t flags;      /* OL_DEATH_* */
    uint32_t areaId;
} ol_event_player_death;

#define OL_COST_PREDICTION_OFF 0x1u /* the client did not pay it locally (see setCostPrediction) */
#define OL_COST_DECLARED       0x2u /* declaredCost is set */

typedef struct ol_event_skill_cost {
    ol_event header;
    ol_unit unit;        /* the local player or a pet it controls */
    uint32_t skillId;
    uint32_t flags;      /* OL_COST_* */
    int32_t predictedCost; /* mana the client predicted, fixed point */
    int32_t declaredCost;  /* mana the server declared, fixed point */
} ol_event_skill_cost;

/* ---- Data tables --------------------------------------------------------- */

typedef enum ol_table_kind {
    OL_TABLE_COMPILED = 1, /* the game's binary data tables */
    OL_TABLE_TEXT = 2,     /* text tables loaded from the VFS (the active mod's included) */
    OL_TABLE_CUSTOM = 3    /* a plugin's custom text table */
} ol_table_kind_t;

#define OL_TABLE_FLAG_PATCHED 0x1u /* at least one row patch is applied */

typedef struct ol_table_info {
    uint32_t structSize;
    uint32_t kind;        /* OL_TABLE_* */
    uint32_t flags;       /* OL_TABLE_FLAG_* */
    uint32_t rowCount;
    uint32_t rowSize;     /* bytes per row; 0 for text tables */
    uint32_t columnCount;
    uint64_t revision;    /* changes whenever a row changes (patch, revert, reload) */
    char name[64];
} ol_table_info;

typedef enum ol_column_type {
    OL_COLUMN_INT8 = 1,
    OL_COLUMN_UINT8 = 2,
    OL_COLUMN_INT16 = 3,
    OL_COLUMN_UINT16 = 4,
    OL_COLUMN_INT32 = 5,
    OL_COLUMN_UINT32 = 6,
    OL_COLUMN_CODE4 = 7,   /* a packed 4CC (OL_ITEM_CODE) */
    OL_COLUMN_BIT = 8,     /* one bit: offset = byte, width = bit index */
    OL_COLUMN_TEXT = 9,    /* text tables and custom tables */
    OL_COLUMN_STRING_ID = 10 /* a localization id (presentation.h getString) */
} ol_column_type_t;

typedef struct ol_column_info {
    uint32_t structSize;
    uint32_t type;        /* OL_COLUMN_* */
    uint32_t index;
    uint32_t offset;      /* byte offset inside a row; 0 for text columns */
    uint32_t width;       /* bytes, or the bit index for OL_COLUMN_BIT */
    uint32_t reserved;
    char name[64];
} ol_column_info;

typedef struct ol_table_patch_desc {
    uint32_t structSize;
    uint32_t flags;       /* 0 */
    ol_table table;
    uint32_t row;
    uint32_t offset;      /* byte offset inside the row */
    uint32_t length;      /* 1..rowSize - offset */
    int32_t priority;     /* overlapping patches: the higher priority wins; ties, the later */
    const void* bytes;    /* length bytes, copied */
} ol_table_patch_desc;

typedef struct ol_data_api {
    uint32_t structSize;
    uint32_t version; /* OL_DATA_VERSION */

    /* ANY. By the table's file stem ("weapons", ...), case-insensitive.
     * OL_ERR_UNAVAILABLE before OL_EVENT_TABLES_LOADED. */
    ol_result (OL_CALL *findTable)(ol_plugin self, const char* name, ol_table* outTable) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getTableInfo)(ol_plugin self, ol_table table, ol_table_info* out) OL_NOEXCEPT_TYPE;
    /* ANY. Column metadata when the host knows the layout (OL_ERR_UNSUPPORTED
     * otherwise). By name or, with name NULL, by index. */
    ol_result (OL_CALL *getColumn)(ol_plugin self, ol_table table, const char* name, uint32_t index,
                                   ol_column_info* out) OL_NOEXCEPT_TYPE;
    /* ANY. Copy rows [firstRow, firstRow + rowCount) of a compiled table, as
     * one consistent snapshot, into buffer (capacity >= rowCount * rowSize).
     * outRevision (may be NULL) = the revision copied. */
    ol_result (OL_CALL *readRows)(ol_plugin self, ol_table table, uint32_t firstRow, uint32_t rowCount, void* buffer,
                                  size_t capacity, uint64_t* outRevision) OL_NOEXCEPT_TYPE;
    /* ANY. One numeric cell, widened. */
    ol_result (OL_CALL *readInt)(ol_plugin self, ol_table table, uint32_t row, uint32_t column,
                                 int64_t* outValue) OL_NOEXCEPT_TYPE;
    /* ANY. One cell as text (text tables, custom tables; numbers in decimal). */
    ol_result (OL_CALL *readText)(ol_plugin self, ol_table table, uint32_t row, uint32_t column, char* buffer,
                                  size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;
    /* ANY. The row whose key column (id, code or name, as the table defines)
     * equals key. */
    ol_result (OL_CALL *findRow)(ol_plugin self, ol_table table, const char* key, uint32_t* outRow) OL_NOEXCEPT_TYPE;

    /* OL_PHASE_ATTACH or the game thread. Apply a reversible byte patch to a
     * compiled row; the engine sees it at once. Overlaps resolve by priority;
     * reverting any patch restores what the remaining patches (or the
     * original) say. */
    ol_result (OL_CALL *patchRow)(ol_plugin self, const ol_table_patch_desc* desc, ol_table_patch* outPatch) OL_NOEXCEPT_TYPE;
    /* Same threads. Unload reverts every patch of the plugin. */
    ol_result (OL_CALL *revertPatch)(ol_plugin self, ol_table_patch patch) OL_NOEXCEPT_TYPE;

    /* ANY. Load a tab-separated text table from the VFS as a custom table
     * named "<pluginId>.<name>" (first line = column names). Reads are
     * revision-guarded like any table. */
    ol_result (OL_CALL *registerCustomTable)(ol_plugin self, const char* name, const char* virtualPath,
                                             ol_table* outTable) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *unregisterCustomTable)(ol_plugin self, ol_table table) OL_NOEXCEPT_TYPE;

    /* ANY. SHA-256 of a table's current content, as the join manifest uses it
     * (the content rules are in S1B's docs/design/d2em-manifest.md). */
    ol_result (OL_CALL *getTableDigest)(ol_plugin self, ol_table table, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE;
    /* ANY. The aggregate digest over every table the join manifest covers. */
    ol_result (OL_CALL *getDataDigest)(ol_plugin self, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE;
} ol_data_api;

/* ---- World: units --------------------------------------------------------- */

#define OL_UNITF_ALIVE        0x1u
#define OL_UNITF_IN_TOWN      0x2u
#define OL_UNITF_LOCAL_PLAYER 0x4u
#define OL_UNITF_HOVERED      0x8u
#define OL_UNITF_CHAMPION     0x10u
#define OL_UNITF_UNIQUE       0x20u
#define OL_UNITF_SUPERUNIQUE  0x40u
#define OL_UNITF_BOSS         0x80u
#define OL_UNITF_MINION       0x100u
#define OL_UNITF_PET          0x200u /* summon, mercenary or other owned unit */
#define OL_UNITF_MERCENARY    0x400u
#define OL_UNITF_TARGETABLE   0x800u

typedef struct ol_unit_info {
    uint32_t structSize;
    uint32_t type;        /* OL_UNIT_* */
    uint32_t id;
    uint32_t classId;
    uint32_t mode;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t flags;       /* OL_UNITF_* */
    int32_t life;         /* fixed point (OL_FIXED_ONE), as the client knows it. NOTE: the
                             gameplay.h views report life in whole points; this client
                             view keeps the client's finer precision on purpose. */
    int32_t maxLife;
    uint32_t level;
    ol_unit owner;        /* null when unowned or unknown */
} ol_unit_info;

/* Which stat value to read. */
#define OL_STAT_EFFECTIVE 0u /* after every modifier the client knows */
#define OL_STAT_BASE      1u /* the unit's own base value */

typedef struct ol_stat_entry {
    uint32_t structSize;
    uint32_t statId;
    uint32_t layer;
    int32_t value;
} ol_stat_entry;

typedef struct ol_area_info {
    uint32_t structSize;
    uint32_t areaId;
    uint32_t act;         /* 0-based */
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t areaLevel;   /* monster level of the area now (terror included) */
    uint32_t flags;       /* OL_AREA_* */
    uint32_t nameId;      /* localization id of the area name */
    uint32_t waypointIndex; /* UINT32_MAX when the area has no waypoint */
} ol_area_info;

#define OL_AREA_TOWN      0x1u
#define OL_AREA_TERROR    0x2u
#define OL_AREA_WAYPOINT  0x4u
#define OL_AREA_ACTIVE    0x8u /* the local player is in it */

/* ---- World: items and inventory ------------------------------------------ */

typedef enum ol_item_location {
    OL_ITEM_LOC_NONE = 0,
    OL_ITEM_LOC_GROUND = 1,
    OL_ITEM_LOC_INVENTORY = 2,
    OL_ITEM_LOC_EQUIPPED = 3,
    OL_ITEM_LOC_BELT = 4,
    OL_ITEM_LOC_CUBE = 5,
    OL_ITEM_LOC_STASH = 6,        /* personal stash */
    OL_ITEM_LOC_SHARED_STASH = 7, /* page = shared page index */
    OL_ITEM_LOC_CURSOR = 8,
    OL_ITEM_LOC_SOCKET = 9,       /* inside another item */
    OL_ITEM_LOC_VENDOR = 10,
    OL_ITEM_LOC_TRADE = 11,
    OL_ITEM_LOC_CUSTOM = 12       /* a plugin-defined page; page = its id */
} ol_item_location_t;

#define OL_ITEMF_IDENTIFIED   0x1u
#define OL_ITEMF_ETHEREAL     0x2u
#define OL_ITEMF_SOCKETED     0x4u
#define OL_ITEMF_RUNEWORD     0x8u
#define OL_ITEMF_PERSONALIZED 0x10u
#define OL_ITEMF_BROKEN       0x20u
#define OL_ITEMF_STACKABLE    0x40u
#define OL_ITEMF_QUEST        0x80u

/* [IT-18] */
typedef struct ol_item_info {
    uint32_t structSize;
    uint32_t id;
    uint32_t classId;
    uint32_t code;        /* OL_ITEM_CODE */
    uint32_t quality;     /* OL_QUALITY_* */
    uint32_t itemLevel;
    uint32_t flags;       /* OL_ITEMF_* */
    uint32_t location;    /* OL_ITEM_LOC_* */
    uint32_t page;        /* stash page, custom page id or equip slot */
    int32_t gridX;
    int32_t gridY;
    uint32_t width;       /* cells */
    uint32_t height;
    uint32_t sockets;     /* sockets the item has */
    uint32_t quantity;    /* stack size; 1 for unstackable */
    uint32_t reserved;
    ol_unit owner;        /* null on the ground */
} ol_item_info;

/* ---- World: session and timers ------------------------------------------- */

typedef enum ol_session_mode {
    OL_SESSION_FRONTEND = 0,      /* no game: menus, character select */
    OL_SESSION_SINGLE_PLAYER = 1, /* the game runs in this process, alone */
    OL_SESSION_HOST = 2,          /* the game runs in this process and others may join */
    OL_SESSION_JOINED = 3         /* joined to a game on another process or machine */
} ol_session_mode_t;

#define OL_SESSION_HARDCORE  0x1u /* [UI-14] */
#define OL_SESSION_EXPANSION 0x2u
#define OL_SESSION_LADDER    0x4u
#define OL_SESSION_IN_TOWN   0x8u
#define OL_SESSION_LOADING   0x10u

typedef struct ol_session_info {
    uint32_t structSize;
    uint32_t mode;        /* OL_SESSION_* mode [WU-04] */
    uint32_t flags;       /* OL_SESSION_* flags */
    uint32_t frame;       /* the client's game frame [WU-05] */
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t act;         /* 0-based */
    uint32_t areaId;      /* the local player's area */
    uint32_t areaLevel;   /* that area's monster level */
    uint32_t playerCount;
    uint32_t reserved;
} ol_session_info;

/* A state's or a cooldown's timer. Frames are game frames
 * (OL_GAME_FRAMES_PER_SECOND). */
typedef struct ol_timer_info {
    uint32_t structSize;
    uint32_t id;          /* stateId or skillId */
    uint32_t remainingFrames;
    uint32_t totalFrames; /* 0 = unknown */
    uint32_t sourceSkill; /* states: the skill that applied it; 0 = unknown */
    uint32_t flags;       /* OL_TIMER_* */
} ol_timer_info;

#define OL_GRID_MAX_ROWS 32u

/* Occupancy of one container grid: bit x of rows[y] is set when cell (x, y)
 * holds an item. */
typedef struct ol_grid_info {
    uint32_t structSize;
    uint32_t width;       /* <= 64 */
    uint32_t height;      /* <= OL_GRID_MAX_ROWS */
    uint32_t reserved;
    uint64_t rows[OL_GRID_MAX_ROWS];
} ol_grid_info;

typedef struct ol_world_api {
    uint32_t structSize;
    uint32_t version; /* OL_WORLD_VERSION */

    /* -- handle registry ------------------------------------------------- */

    /* The local player; OL_ERR_UNAVAILABLE outside a game. */
    ol_result (OL_CALL *getLocalPlayer)(ol_plugin self, ol_unit* outUnit) OL_NOEXCEPT_TYPE;
    /* The handle for a unit the client knows by (type, id). */
    ol_result (OL_CALL *resolveUnit)(ol_plugin self, uint32_t type, uint32_t id, ol_unit* outUnit) OL_NOEXCEPT_TYPE;
    /* The unit under the pointer; OL_ERR_NOT_FOUND when none. */
    ol_result (OL_CALL *getHoveredUnit)(ol_plugin self, ol_unit* outUnit) OL_NOEXCEPT_TYPE;
    /* Units in the client's view whose type is in typeMask (OL_UNIT_MASK),
     * nearest to the local player first. Plain array copy-out. */
    ol_result (OL_CALL *enumUnits)(ol_plugin self, uint32_t typeMask, ol_unit* out, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* -- unit queries ----------------------------------------------------- */

    ol_result (OL_CALL *getUnitInfo)(ol_plugin self, ol_unit unit, ol_unit_info* out) OL_NOEXCEPT_TYPE;
    /* Display name (localized; players: the character name). */
    ol_result (OL_CALL *getUnitName)(ol_plugin self, ol_unit unit, char* buffer, size_t capacity,
                                     size_t* outLength) OL_NOEXCEPT_TYPE;
    /* which = OL_STAT_EFFECTIVE or OL_STAT_BASE. OL_ERR_NOT_FOUND when the
     * unit does not have the stat. */
    ol_result (OL_CALL *getStat)(ol_plugin self, ol_unit unit, uint32_t statId, uint32_t layer, uint32_t which,
                                 int32_t* outValue) OL_NOEXCEPT_TYPE;
    /* Every stat the client knows for the unit, sorted by (statId, layer). */
    ol_result (OL_CALL *enumStats)(ol_plugin self, ol_unit unit, uint32_t which, ol_stat_entry* out,
                                   uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *hasState)(ol_plugin self, ol_unit unit, uint32_t stateId, int32_t* outHas) OL_NOEXCEPT_TYPE;
    /* Active state ids, ascending. Plain array copy-out. */
    ol_result (OL_CALL *enumStates)(ol_plugin self, ol_unit unit, uint32_t* out, uint32_t capacity,
                                    uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* OL_ERR_NOT_FOUND for an area the client has no data for. */
    ol_result (OL_CALL *getAreaInfo)(ol_plugin self, uint32_t areaId, ol_area_info* out) OL_NOEXCEPT_TYPE;

    /* -- items [IT-18, IT-19] -------------------------------------------- */

    ol_result (OL_CALL *getItemInfo)(ol_plugin self, ol_unit item, ol_item_info* out) OL_NOEXCEPT_TYPE;
    /* Full display name as the game shows it (quality, affixes, runeword,
     * personalization), without color escapes when plain is nonzero. */
    ol_result (OL_CALL *getItemName)(ol_plugin self, ol_unit item, int32_t plain, char* buffer, size_t capacity,
                                     size_t* outLength) OL_NOEXCEPT_TYPE;
    /* Items socketed into item, in socket order. Plain array copy-out. */
    ol_result (OL_CALL *enumSocketed)(ol_plugin self, ol_unit item, ol_unit* out, uint32_t capacity,
                                      uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* -- inventory --------------------------------------------------------- */

    /* Items owner holds at location (OL_ITEM_LOC_*; NONE = everywhere) on
     * page (ignored where pages do not apply). Plain array copy-out. */
    ol_result (OL_CALL *enumItems)(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page, ol_unit* out,
                                   uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getGrid)(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                                 ol_grid_info* out) OL_NOEXCEPT_TYPE;
    /* The first free (x, y), row-major, that fits width x height cells;
     * OL_ERR_NOT_FOUND when none. */
    ol_result (OL_CALL *findFreeCell)(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page, uint32_t width,
                                      uint32_t height, int32_t* outX, int32_t* outY) OL_NOEXCEPT_TYPE;

    /* -- session [WU-04, WU-05, UI-14] ------------------------------------- */

    /* UI or game thread. Filled outside a game too (mode FRONTEND). */
    ol_result (OL_CALL *getSession)(ol_plugin self, ol_session_info* out) OL_NOEXCEPT_TYPE;

    /* -- timers [WU-07, WU-08] -------------------------------------------- */

    /* OL_ERR_NOT_FOUND when the unit does not have the state. */
    ol_result (OL_CALL *getStateTimer)(ol_plugin self, ol_unit unit, uint32_t stateId, ol_timer_info* out) OL_NOEXCEPT_TYPE;
    /* OL_ERR_NOT_FOUND when the skill is not cooling down. */
    ol_result (OL_CALL *getCooldown)(ol_plugin self, ol_unit unit, uint32_t skillId, ol_timer_info* out) OL_NOEXCEPT_TYPE;

    /* -- skill cost [CB-11] ------------------------------------------------ */

    /* Turn the client's local mana prediction for skillId (0 = every skill)
     * off (enabled 0) or back on. Off: the client does not deduct the cost
     * itself and shows the server's value instead, so a server-side cost
     * rule does not make the globe bounce. Reverted when the plugin unloads;
     * when several plugins turn it off, it stays off until all turned it on. */
    ol_result (OL_CALL *setCostPrediction)(ol_plugin self, uint32_t skillId, int32_t enabled) OL_NOEXCEPT_TYPE;
} ol_world_api;

/* ---- Item interactions --------------------------------------------------- */

typedef enum ol_item_action {
    OL_ITEM_ACTION_PICK_UP = 1,     /* ground or container -> cursor */
    OL_ITEM_ACTION_PLACE = 2,       /* cursor -> location/page/x/y */
    OL_ITEM_ACTION_MOVE = 3,        /* item -> location/page/x/y, through the cursor */
    OL_ITEM_ACTION_USE = 4,         /* use or drink */
    OL_ITEM_ACTION_DROP = 5,        /* cursor -> ground */
    OL_ITEM_ACTION_EQUIP = 6,       /* page = equip slot */
    OL_ITEM_ACTION_TO_BELT = 7,
    OL_ITEM_ACTION_INSERT = 8,      /* cursor item into target's socket */
    OL_ITEM_ACTION_TRANSMUTE = 9    /* the open cube */
} ol_item_action_t;

typedef struct ol_item_request_desc {
    uint32_t structSize;
    uint32_t action;      /* OL_ITEM_ACTION_* */
    ol_unit item;         /* null for PLACE/DROP/TRANSMUTE (the cursor or the cube) */
    ol_unit target;       /* INSERT: the item receiving it; else null */
    uint32_t location;    /* OL_ITEM_LOC_* destination */
    uint32_t page;
    int32_t x;
    int32_t y;
    uint32_t timeoutMs;   /* 0 = the core's default */
    uint32_t reserved;
} ol_item_request_desc;

typedef struct ol_item_actions_api {
    uint32_t structSize;
    uint32_t version; /* OL_ITEM_ACTIONS_VERSION */

    /* Send the request as the local player would (the server stays
     * authoritative). OL_OK = sent; OL_EVENT_ITEM_REQUEST reports the end:
     * OL_OK when the client saw the change, OL_ERR_TIMEOUT when it did not
     * within the timeout, OL_ERR_DENIED when the host refused it locally
     * (busy cursor, closed panel). */
    ol_result (OL_CALL *submit)(ol_plugin self, const ol_item_request_desc* desc, ol_request* outRequest) OL_NOEXCEPT_TYPE;
} ol_item_actions_api;

/* ---- v1 sizes ------------------------------------------------------------ */

#define OL_TABLE_PATCH_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_table_patch_desc, bytes) + sizeof(const void*)))
#define OL_ITEM_REQUEST_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_item_request_desc, reserved) + sizeof(uint32_t)))
#define OL_DATA_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_data_api, getDataDigest) + sizeof(void (*)(void))))
#define OL_WORLD_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_world_api, setCostPrediction) + sizeof(void (*)(void))))
#define OL_ITEM_ACTIONS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_item_actions_api, submit) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_event_unit) == 56u, "ol_event_unit v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_item_request) == 40u, "ol_event_item_request v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_state) == 48u, "ol_event_state v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_cooldown) == 48u, "ol_event_cooldown v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_hit) == 64u, "ol_event_hit v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_player_death) == 48u, "ol_event_player_death v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_skill_cost) == 48u, "ol_event_skill_cost v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_session_info) == 40u, "ol_session_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_timer_info) == 24u, "ol_timer_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_table_info) == 96u, "ol_table_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_column_info) == 88u, "ol_column_info v1 layout changed");
OL_STATIC_ASSERT(OL_TABLE_PATCH_DESC_V1_SIZE == 40u, "ol_table_patch_desc v1 layout changed");
OL_STATIC_ASSERT(OL_DATA_API_V1_SIZE == 112u, "ol_data_api v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_unit_info) == 56u, "ol_unit_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stat_entry) == 16u, "ol_stat_entry v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_area_info) == 32u, "ol_area_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_item_info) == 72u, "ol_item_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_grid_info) == 272u, "ol_grid_info v1 layout changed");
OL_STATIC_ASSERT(OL_WORLD_API_V1_SIZE == 176u,"ol_world_api v1 layout changed");
OL_STATIC_ASSERT(OL_ITEM_REQUEST_DESC_V1_SIZE == 48u, "ol_item_request_desc v1 layout changed");
OL_STATIC_ASSERT(OL_ITEM_ACTIONS_API_V1_SIZE == 16u, "ol_item_actions_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_WORLD_H */
