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
 * <openloader/gameplay/npc.h> - NPCs and vendors (area 11)
 * [NV-01..08].
 *
 * NPC interact and vendor stock decisions (EV_NPC_INTERACT id 13,
 * EV_VENDOR_STOCK id 14), NPC info and dialog queries, vendor buy/sell
 * and repair actions, vendor price decisions, and NPC quest association.
 * Event payloads for ids 13 and 14 are byte-exact with the aligned
 * game server SDK.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_NPC_H
#define OPENLOADER_SDK_GAMEPLAY_NPC_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_NPC_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_NPC (OL_SERVICE_GAMEPLAY + 11u) /* 511 */

/* ---- NPC interaction kinds (d2rgs-aligned) ------------------------------- */

#define OL_NPC_OPEN   0u /* the player opens the NPC (talk / menu) */
#define OL_NPC_DIALOG 1u /* a dialog choice */
#define OL_NPC_CLOSE  2u /* cannot be vetoed; a veto of CLOSE is a fault */

/* ---- Event ids ----------------------------------------------------------- */

/* ids 13 and 14 are the aligned-SDK slots reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_NPC_INTERACT  13u /* decision (veto) [NV-01] */
#define OL_GAMEPLAY_EV_VENDOR_STOCK  14u /* decision (modify) [NV-02] */

/* Area 11 base = 2816. */
#define OL_GAMEPLAY_EV_VENDOR_PRICE 2816u /* decision (modify) [NV-06] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_VENDOR_BUY    2816u /* [NV-05] */
#define OL_GAMEPLAY_ACT_VENDOR_SELL   2817u /* [NV-05] */
#define OL_GAMEPLAY_ACT_NPC_REPAIR    2818u /* [NV-08] */

/* ---- NPC interact event (id 13, byte-exact with d2rgs_ev_npc_interact) --- */

typedef struct ol_ev_npc_interact {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t npcClass;
    ol_unit_ref npc;
    uint32_t kind;    /* OL_NPC_* */
    uint32_t message; /* DIALOG: the message id */
} ol_ev_npc_interact;

typedef struct ol_npc_interact_out {
    ol_gameplay_out out; /* veto only */
} ol_npc_interact_out;

/* ---- Vendor stock event (id 14, byte-exact with d2rgs_ev_vendor_stock) --- */

typedef struct ol_ev_vendor_stock {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t npcClass;
    ol_unit_ref npc;
    uint32_t gamble;   /* 1 for the gamble window */
    uint32_t maxIlvl;  /* the server's item level cap */
    uint32_t offers;   /* the server's offer count (gamble) or 0 */
    uint32_t reserved;
} ol_ev_vendor_stock;

typedef struct ol_vendor_stock_out {
    ol_gameplay_out out;
    uint32_t maxIlvl; /* 1..99 */
    uint32_t offers;  /* 0..64 */
} ol_vendor_stock_out;

/* ---- Vendor price -------------------------------------------------------- */

typedef struct ol_ev_vendor_price {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t npcClass;
    uint32_t itemId;
    uint32_t isBuy;    /* 1 = buy price, 0 = sell price */
    int32_t price;
    uint32_t reserved;
} ol_ev_vendor_price;

typedef struct ol_vendor_price_out {
    ol_gameplay_out out;
    int32_t price;
    uint32_t reserved;
} ol_vendor_price_out;

/* ---- Action requests ----------------------------------------------------- */

typedef struct ol_act_vendor_buy {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_VENDOR_BUY */
    uint32_t playerId;
    uint32_t npcClass;
    uint32_t itemId;
    uint32_t reserved;
} ol_act_vendor_buy;

typedef struct ol_act_vendor_sell {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_VENDOR_SELL */
    uint32_t playerId;
    uint32_t npcClass;
    uint32_t itemId;
    uint32_t reserved;
} ol_act_vendor_sell;

typedef struct ol_act_npc_repair {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_NPC_REPAIR */
    uint32_t playerId;
    uint32_t npcClass;
    uint32_t itemId;   /* 0 = repair all */
    uint32_t reserved;
} ol_act_npc_repair;

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_npc_info {
    uint32_t structSize;
    ol_unit_ref npc;
    uint32_t npcClass;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t questId;  /* associated quest; 0 when none */
    uint32_t reserved;
} ol_npc_info;

/* ---- The NPC table ------------------------------------------------------- */

typedef struct ol_npc_api {
    uint32_t structSize;
    uint32_t version; /* OL_NPC_VERSION */

    /* The game's thread. [NV-04] */
    ol_result (OL_CALL *getNpcInfo)(ol_plugin self, ol_game game,
                                    ol_unit_ref npc,
                                    ol_npc_info* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. [NV-03] */
    ol_result (OL_CALL *getNpcDialog)(ol_plugin self, ol_game game,
                                      ol_unit_ref npc, uint32_t messageId,
                                      char* buffer, size_t capacity,
                                      size_t* outLength) OL_NOEXCEPT_TYPE;

    /* The game's thread. NPCs in an area. [NV-04] */
    ol_result (OL_CALL *enumNpcs)(ol_plugin self, ol_game game,
                                  uint32_t areaId,
                                  ol_unit_ref* out, uint32_t capacity,
                                  uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. The quest this NPC is associated with. [NV-07] */
    ol_result (OL_CALL *getNpcQuest)(ol_plugin self, ol_game game,
                                     ol_unit_ref npc,
                                     uint32_t* outQuestId) OL_NOEXCEPT_TYPE;
} ol_npc_api;

#define OL_NPC_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_npc_api, getNpcQuest) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_npc_interact) == 48u && sizeof(ol_npc_interact_out) == 8u, "ol_ev_npc_interact");
OL_STATIC_ASSERT(sizeof(ol_ev_vendor_stock) == 56u && sizeof(ol_vendor_stock_out) == 16u, "ol_ev_vendor_stock");
OL_STATIC_ASSERT(sizeof(ol_ev_vendor_price) == 48u, "ol_ev_vendor_price");
OL_STATIC_ASSERT(sizeof(ol_vendor_price_out) == 16u, "ol_vendor_price_out");
OL_STATIC_ASSERT(sizeof(ol_act_vendor_buy) == 24u, "ol_act_vendor_buy");
OL_STATIC_ASSERT(sizeof(ol_act_vendor_sell) == 24u, "ol_act_vendor_sell");
OL_STATIC_ASSERT(sizeof(ol_act_npc_repair) == 24u, "ol_act_npc_repair");
OL_STATIC_ASSERT(sizeof(ol_npc_info) == 36u, "ol_npc_info");
OL_STATIC_ASSERT(OL_NPC_API_V1_SIZE == 40u, "ol_npc_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_NPC_H */
