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
 * <openloader/gameplay/items.h> - Items and inventory (area 4)
 * [IT-03..10, IT-12..15, IT-21..23, IT-25, SG-19].
 *
 * Item view, item-roll decision (EV_ITEM_ROLL, id 7), drop override, item
 * use, cube recipes, runewords, equip/move veto, item property query,
 * spawn-item action, item level/stack rules, item requirements/creation/
 * affixes/flags and gambling. The EV_ITEM_ROLL payload (id 7) and the
 * spawn-item action struct are byte-exact with the aligned game server SDK.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_ITEMS_H
#define OPENLOADER_SDK_GAMEPLAY_ITEMS_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_ITEMS_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_ITEMS (OL_SERVICE_GAMEPLAY + 4u) /* 504 */

/* ---- Event ids ----------------------------------------------------------- */

/* id 7 is the aligned-SDK slot reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_ITEM_ROLL 7u /* decision (modify, veto) [IT-04] */

/* Area 4 base = 1024. */
#define OL_GAMEPLAY_EV_ITEM_DROP       1024u /* decision (modify, veto) [IT-05] */
#define OL_GAMEPLAY_EV_ITEM_USE        1025u /* decision (veto)         [IT-06] */
#define OL_GAMEPLAY_EV_CUBE_TRANSMUTE  1026u /* decision (modify, veto) [IT-07] */
#define OL_GAMEPLAY_EV_RUNEWORD_CHECK  1027u /* decision (modify)       [IT-08] */
#define OL_GAMEPLAY_EV_ITEM_EQUIP      1028u /* decision (veto)         [IT-09] */
#define OL_GAMEPLAY_EV_ITEM_MOVE       1029u /* decision (veto)         [IT-10] */
#define OL_GAMEPLAY_EV_ITEM_LEVEL      1030u /* decision (modify)       [IT-15] */
#define OL_GAMEPLAY_EV_ITEM_REQUIRE    1031u /* decision (modify)       [IT-21] */
#define OL_GAMEPLAY_EV_ITEM_CREATED    1032u /* notify                  [IT-22] */
#define OL_GAMEPLAY_EV_ITEM_AFFIX      1033u /* decision (modify)       [IT-23] */
#define OL_GAMEPLAY_EV_GAMBLE          1034u /* decision (modify)       [SG-19] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_SPAWN_ITEM 1024u /* [IT-14] */

/* ---- Item roll source kinds (d2rgs-aligned) ------------------------------ */

#define OL_ROLL_DROP   0u
#define OL_ROLL_VENDOR 1u
#define OL_ROLL_GAMBLE 2u
#define OL_ROLL_QUEST  3u
#define OL_ROLL_PLUGIN 4u

/* ---- Item flags ---------------------------------------------------------- */

#define OL_ITEMF_IDENTIFIED 0x10u
#define OL_ITEMF_SOCKETED   0x800u
#define OL_ITEMF_ETHEREAL   0x400000u

/* ---- Item locations ------------------------------------------------------ */

#define OL_ITEM_LOC_GROUND    0u
#define OL_ITEM_LOC_STORED    1u /* inventory, stash, cube, belt */
#define OL_ITEM_LOC_EQUIPPED  2u
#define OL_ITEM_LOC_CURSOR    3u
#define OL_ITEM_LOC_VENDOR    4u

/* ---- Item roll event (id 7, byte-exact with d2rgs_ev_item_roll) ---------- */

typedef struct ol_ev_item_roll {
    ol_gameplay_event header;
    ol_unit_ref source;    /* the dropper (monster or object), or OL_UNIT_NONE */
    uint32_t sourceKind;   /* OL_ROLL_* */
    uint32_t playerId;     /* the killer, buyer or receiver; 0 when none */
    uint32_t classId;      /* the item's row in the item table */
    uint32_t code;         /* OL_ITEM_CODE of the base item */
    uint32_t quality;      /* OL_QUALITY_LOW..OL_QUALITY_CRAFTED */
    uint32_t ilvl;
    uint32_t seed;         /* the item's start seed */
    uint32_t reserved;
} ol_ev_item_roll;

typedef struct ol_item_roll_out {
    ol_gameplay_out out;
    uint32_t quality; /* 1..8 */
    uint32_t ilvl;    /* 1..99 */
} ol_item_roll_out;

/* ---- Item view (byte-exact with d2rgs_item_view) ------------------------- */

typedef struct ol_item_view {
    uint32_t structSize;
    uint32_t itemId;
    uint32_t classId;
    uint32_t code;      /* OL_ITEM_CODE */
    uint32_t quality;
    uint32_t ilvl;
    uint32_t itemFlags; /* OL_ITEMF_* */
    ol_unit_ref owner;  /* OL_UNIT_NONE on the ground */
    uint32_t location;  /* OL_ITEM_LOC_* */
    uint32_t reserved[2];
} ol_item_view;

/* ---- Spawn item action (byte-exact with d2rgs_spawn_item) ---------------- */

typedef struct ol_spawn_item {
    uint32_t structSize;
    uint32_t playerId;
    uint32_t code;    /* OL_ITEM_CODE of the base item */
    uint32_t quality; /* OL_QUALITY_ROLL or 1..8 */
    uint32_t ilvl;    /* 1..99 */
    uint32_t reserved;
} ol_spawn_item;

/* ---- Drop override ------------------------------------------------------- */

typedef struct ol_ev_item_drop {
    ol_gameplay_event header;
    ol_unit_ref source;
    uint32_t playerId;
    uint32_t treasureClass;
    uint32_t reserved;
} ol_ev_item_drop;

typedef struct ol_item_drop_out {
    ol_gameplay_out out;
    uint32_t treasureClass;
    uint32_t reserved;
} ol_item_drop_out;

/* ---- Item use ------------------------------------------------------------ */

typedef struct ol_ev_item_use {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t itemId;
    uint32_t code;
    uint32_t reserved;
} ol_ev_item_use;

typedef struct ol_item_use_out {
    ol_gameplay_out out; /* veto only */
} ol_item_use_out;

/* ---- Cube transmute ------------------------------------------------------ */

typedef struct ol_ev_cube_transmute {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t recipeId;
    uint32_t inputCount;
    uint32_t reserved;
} ol_ev_cube_transmute;

typedef struct ol_cube_transmute_out {
    ol_gameplay_out out;
    uint32_t recipeId;
    uint32_t reserved;
} ol_cube_transmute_out;

/* ---- Runeword check ------------------------------------------------------ */

typedef struct ol_ev_runeword_check {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t itemId;
    uint32_t runewordId;
    uint32_t reserved;
} ol_ev_runeword_check;

typedef struct ol_runeword_check_out {
    ol_gameplay_out out;
    uint32_t runewordId;
    uint32_t reserved;
} ol_runeword_check_out;

/* ---- Equip / move veto --------------------------------------------------- */

typedef struct ol_ev_item_equip {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t itemId;
    uint32_t bodyLoc;
    uint32_t reserved;
} ol_ev_item_equip;

typedef struct ol_item_equip_out {
    ol_gameplay_out out; /* veto only */
} ol_item_equip_out;

typedef struct ol_ev_item_move {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t itemId;
    uint32_t fromLoc; /* OL_ITEM_LOC_* */
    uint32_t toLoc;
} ol_ev_item_move;

typedef struct ol_item_move_out {
    ol_gameplay_out out; /* veto only */
} ol_item_move_out;

/* ---- Item level override ------------------------------------------------- */

typedef struct ol_ev_item_level {
    ol_gameplay_event header;
    uint32_t itemId;
    uint32_t classId;
    uint32_t ilvl;
    uint32_t reserved;
} ol_ev_item_level;

typedef struct ol_item_level_out {
    ol_gameplay_out out;
    uint32_t ilvl;
    uint32_t reserved;
} ol_item_level_out;

/* ---- Item requirements override ------------------------------------------ */

typedef struct ol_ev_item_require {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t itemId;
    uint32_t reqLevel;
    uint32_t reqStr;
    uint32_t reqDex;
    uint32_t reserved;
} ol_ev_item_require;

typedef struct ol_item_require_out {
    ol_gameplay_out out;
    uint32_t reqLevel;
    uint32_t reqStr;
    uint32_t reqDex;
    uint32_t reserved;
} ol_item_require_out;

/* ---- Item created (notify) ----------------------------------------------- */

typedef struct ol_ev_item_created {
    ol_gameplay_event header;
    uint32_t itemId;
    uint32_t classId;
    uint32_t code;
    uint32_t quality;
    uint32_t ilvl;
    uint32_t seed;
    uint32_t reserved;
} ol_ev_item_created;

/* ---- Item affix override ------------------------------------------------- */

typedef struct ol_ev_item_affix {
    ol_gameplay_event header;
    uint32_t itemId;
    uint32_t classId;
    uint32_t quality;
    uint32_t ilvl;
    uint32_t seed;
    uint32_t reserved;
} ol_ev_item_affix;

typedef struct ol_item_affix_out {
    ol_gameplay_out out;
    uint32_t seed;
    uint32_t reserved;
} ol_item_affix_out;

/* ---- Gamble -------------------------------------------------------------- */

typedef struct ol_ev_gamble {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t maxIlvl;
    uint32_t offers;
    uint32_t reserved;
} ol_ev_gamble;

typedef struct ol_gamble_out {
    ol_gameplay_out out;
    uint32_t maxIlvl; /* 1..99 */
    uint32_t offers;  /* 0..64 */
} ol_gamble_out;

/* ---- Item property entry ------------------------------------------------- */

typedef struct ol_item_property {
    uint32_t propertyId;
    int32_t param;
    int32_t min;
    int32_t max;
} ol_item_property;

/* ---- The items table ----------------------------------------------------- */

typedef struct ol_items_api {
    uint32_t structSize;
    uint32_t version; /* OL_ITEMS_VERSION */

    /* The game's thread. [IT-03] */
    ol_result (OL_CALL *getItem)(ol_plugin self, ol_game game, uint32_t itemId,
                                 ol_item_view* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Items owned by a unit. [IT-03] */
    ol_result (OL_CALL *enumItems)(ol_plugin self, ol_game game, ol_unit_ref owner,
                                   uint32_t* outItemIds, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. Stat-driven properties of an item. [IT-12] */
    ol_result (OL_CALL *getItemProperties)(ol_plugin self, ol_game game,
                                           uint32_t itemId,
                                           ol_item_property* out,
                                           uint32_t capacity,
                                           uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. Item flags word. [IT-25] */
    ol_result (OL_CALL *getItemFlags)(ol_plugin self, ol_game game,
                                      uint32_t itemId,
                                      uint32_t* outFlags) OL_NOEXCEPT_TYPE;
} ol_items_api;

#define OL_ITEMS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_items_api, getItemFlags) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_item_roll) == 64u && sizeof(ol_item_roll_out) == 16u, "ol_ev_item_roll");
OL_STATIC_ASSERT(sizeof(ol_item_view) == 48u, "ol_item_view");
OL_STATIC_ASSERT(sizeof(ol_spawn_item) == 24u, "ol_spawn_item");
OL_STATIC_ASSERT(sizeof(ol_ev_item_drop) == 48u, "ol_ev_item_drop");
OL_STATIC_ASSERT(sizeof(ol_item_drop_out) == 16u, "ol_item_drop_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_use) == 40u, "ol_ev_item_use");
OL_STATIC_ASSERT(sizeof(ol_item_use_out) == 8u, "ol_item_use_out");
OL_STATIC_ASSERT(sizeof(ol_ev_cube_transmute) == 40u, "ol_ev_cube_transmute");
OL_STATIC_ASSERT(sizeof(ol_cube_transmute_out) == 16u, "ol_cube_transmute_out");
OL_STATIC_ASSERT(sizeof(ol_ev_runeword_check) == 40u, "ol_ev_runeword_check");
OL_STATIC_ASSERT(sizeof(ol_runeword_check_out) == 16u, "ol_runeword_check_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_equip) == 40u, "ol_ev_item_equip");
OL_STATIC_ASSERT(sizeof(ol_item_equip_out) == 8u, "ol_item_equip_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_move) == 40u, "ol_ev_item_move");
OL_STATIC_ASSERT(sizeof(ol_item_move_out) == 8u, "ol_item_move_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_level) == 40u, "ol_ev_item_level");
OL_STATIC_ASSERT(sizeof(ol_item_level_out) == 16u, "ol_item_level_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_require) == 48u, "ol_ev_item_require");
OL_STATIC_ASSERT(sizeof(ol_item_require_out) == 24u, "ol_item_require_out");
OL_STATIC_ASSERT(sizeof(ol_ev_item_created) == 56u, "ol_ev_item_created");
OL_STATIC_ASSERT(sizeof(ol_ev_item_affix) == 48u, "ol_ev_item_affix");
OL_STATIC_ASSERT(sizeof(ol_item_affix_out) == 16u, "ol_item_affix_out");
OL_STATIC_ASSERT(sizeof(ol_ev_gamble) == 40u, "ol_ev_gamble");
OL_STATIC_ASSERT(sizeof(ol_gamble_out) == 16u, "ol_gamble_out");
OL_STATIC_ASSERT(sizeof(ol_item_property) == 16u, "ol_item_property");
OL_STATIC_ASSERT(OL_ITEMS_API_V1_SIZE == 40u, "ol_items_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_ITEMS_H */
