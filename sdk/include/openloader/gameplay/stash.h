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
 * <openloader/gameplay/stash.h> - Stash (area 5)
 * [SH-02..04, SH-07..11].
 *
 * Server-side stash contents, page management, item transfer between
 * personal and shared stash, and stash gold.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_STASH_H
#define OPENLOADER_SDK_GAMEPLAY_STASH_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STASH_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_STASH (OL_SERVICE_GAMEPLAY + 5u) /* 505 */

/* ---- Stash kinds --------------------------------------------------------- */

#define OL_STASH_PERSONAL 0u
#define OL_STASH_SHARED   1u

/* ---- Event ids (area 5 base = 1280) -------------------------------------- */

#define OL_GAMEPLAY_EV_STASH_CHANGED 1280u /* notify [SH-02] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_STASH_MOVE     1280u /* [SH-04] */
#define OL_GAMEPLAY_ACT_STASH_TRANSFER 1281u /* [SH-09] */
#define OL_GAMEPLAY_ACT_STASH_GOLD     1282u /* [SH-11] */

/* ---- Events -------------------------------------------------------------- */

#define OL_STASH_ITEM_ADDED   0u
#define OL_STASH_ITEM_REMOVED 1u
#define OL_STASH_ITEM_MOVED   2u

typedef struct ol_ev_stash_changed {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t stashKind; /* OL_STASH_* */
    uint32_t page;
    uint32_t change;    /* OL_STASH_ITEM_* */
    uint32_t itemId;
    uint32_t reserved;
} ol_ev_stash_changed;

/* ---- Action requests ----------------------------------------------------- */

typedef struct ol_act_stash_move {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_STASH_MOVE */
    uint32_t playerId;
    uint32_t itemId;
    uint32_t toPage;
    uint32_t toX;
    uint32_t toY;
    uint32_t reserved;
} ol_act_stash_move;

typedef struct ol_act_stash_transfer {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_STASH_TRANSFER */
    uint32_t playerId;
    uint32_t itemId;
    uint32_t fromKind; /* OL_STASH_* */
    uint32_t toKind;
    uint32_t reserved[2];
} ol_act_stash_transfer;

typedef struct ol_act_stash_gold {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_STASH_GOLD */
    uint32_t playerId;
    uint32_t stashKind;
    int32_t amount; /* positive = deposit, negative = withdraw */
    uint32_t reserved;
} ol_act_stash_gold;

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_stash_info {
    uint32_t structSize;
    uint32_t stashKind;
    uint32_t pages;
    uint32_t width;
    uint32_t height;
    uint32_t gold;
    uint32_t reserved[2];
} ol_stash_info;

typedef struct ol_stash_slot {
    uint32_t itemId; /* 0 = empty */
    uint32_t x;
    uint32_t y;
    uint32_t reserved;
} ol_stash_slot;

/* ---- The stash table ----------------------------------------------------- */

typedef struct ol_stash_api {
    uint32_t structSize;
    uint32_t version; /* OL_STASH_VERSION */

    /* The game's thread. [SH-03, SH-07, SH-08] */
    ol_result (OL_CALL *getStashInfo)(ol_plugin self, ol_game game,
                                      uint32_t playerId, uint32_t stashKind,
                                      ol_stash_info* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Items on one page. [SH-02] */
    ol_result (OL_CALL *enumStashPage)(ol_plugin self, ol_game game,
                                       uint32_t playerId, uint32_t stashKind,
                                       uint32_t page, ol_stash_slot* out,
                                       uint32_t capacity,
                                       uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. Stash gold amount. [SH-11] */
    ol_result (OL_CALL *getStashGold)(ol_plugin self, ol_game game,
                                      uint32_t playerId, uint32_t stashKind,
                                      uint32_t* outGold) OL_NOEXCEPT_TYPE;

    /* The game's thread. Total pages available. [SH-10] */
    ol_result (OL_CALL *getStashPages)(ol_plugin self, ol_game game,
                                       uint32_t playerId, uint32_t stashKind,
                                       uint32_t* outPages) OL_NOEXCEPT_TYPE;
} ol_stash_api;

#define OL_STASH_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_stash_api, getStashPages) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_stash_changed) == 48u, "ol_ev_stash_changed");
OL_STATIC_ASSERT(sizeof(ol_act_stash_move) == 32u, "ol_act_stash_move");
OL_STATIC_ASSERT(sizeof(ol_act_stash_transfer) == 32u, "ol_act_stash_transfer");
OL_STATIC_ASSERT(sizeof(ol_act_stash_gold) == 24u, "ol_act_stash_gold");
OL_STATIC_ASSERT(sizeof(ol_stash_info) == 32u, "ol_stash_info");
OL_STATIC_ASSERT(sizeof(ol_stash_slot) == 16u, "ol_stash_slot");
OL_STATIC_ASSERT(OL_STASH_API_V1_SIZE == 40u, "ol_stash_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_STASH_H */
