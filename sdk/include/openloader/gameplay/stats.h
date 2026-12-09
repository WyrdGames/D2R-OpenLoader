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
 * <openloader/gameplay/stats.h> - Stats and states (area 1)
 * [ST-01..08].
 *
 * Stat reads and writes, stat-change and state-change events, timed-state
 * application and clearing, and stat enumeration.
 *
 * All stat amounts are int32_t. Layers are uint32_t (0 when not layered).
 * The stat id namespace is the game's own, extended by registries.h.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_STATS_H
#define OPENLOADER_SDK_GAMEPLAY_STATS_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STATS_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_STATS (OL_SERVICE_GAMEPLAY + 1u) /* 501 */

/* ---- Event ids (area 1 base = 256) --------------------------------------- */

#define OL_GAMEPLAY_EV_STAT_CHANGED  256u /* notify [ST-03] */
#define OL_GAMEPLAY_EV_STATE_CHANGED 257u /* notify [ST-04] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_SET_STAT    256u /* [ST-02] */
#define OL_GAMEPLAY_ACT_APPLY_STATE 257u /* [ST-06] */
#define OL_GAMEPLAY_ACT_CLEAR_STATE 258u /* [ST-07] */

/* ---- Events -------------------------------------------------------------- */

typedef struct ol_ev_stat_changed {
    ol_gameplay_event header; /* eventId = OL_GAMEPLAY_EV_STAT_CHANGED */
    ol_unit_ref unit;
    uint32_t statId;
    uint32_t layer;
    int32_t oldValue;
    int32_t newValue;
    uint32_t reserved;
} ol_ev_stat_changed;

#define OL_STATE_SET     0u
#define OL_STATE_RENEWED 1u
#define OL_STATE_CLEARED 2u

typedef struct ol_ev_state_changed {
    ol_gameplay_event header; /* eventId = OL_GAMEPLAY_EV_STATE_CHANGED */
    ol_unit_ref unit;
    uint32_t stateId;
    uint32_t change;       /* OL_STATE_SET / RENEWED / CLEARED */
    uint32_t endFrame;     /* 0 when cleared or permanent */
    uint32_t sourceSkill;
    uint32_t skillLevel;
    uint32_t reserved;
} ol_ev_state_changed;

/* ---- Action requests ----------------------------------------------------- */

typedef struct ol_act_set_stat {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_SET_STAT */
    ol_unit_ref unit;
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    uint32_t reserved;
} ol_act_set_stat;

typedef struct ol_act_apply_state {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_APPLY_STATE */
    ol_unit_ref unit;
    uint32_t stateId;
    uint32_t frames;      /* duration in game frames; 0 = permanent */
    uint32_t sourceSkill;
    uint32_t skillLevel;
    uint32_t reserved;
} ol_act_apply_state;

typedef struct ol_act_clear_state {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_CLEAR_STATE */
    ol_unit_ref unit;
    uint32_t stateId;
    uint32_t reserved;
} ol_act_clear_state;

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_stat_entry {
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    uint32_t reserved;
} ol_stat_entry;

typedef struct ol_state_view {
    uint32_t structSize;
    uint32_t stateId;
    uint32_t endFrame;
    uint32_t sourceSkill;
    uint32_t skillLevel;
    uint32_t flags;
    uint32_t reserved[2];
} ol_state_view;

/* ---- The stats table ----------------------------------------------------- */

typedef struct ol_stats_api {
    uint32_t structSize;
    uint32_t version; /* OL_STATS_VERSION */

    /* The game's thread. [ST-01] */
    ol_result (OL_CALL *getStat)(ol_plugin self, ol_game game, ol_unit_ref unit,
                                 uint32_t statId, uint32_t layer,
                                 int32_t* outValue) OL_NOEXCEPT_TYPE;

    /* The game's thread. All layers of one stat, oldest first. [ST-08] */
    ol_result (OL_CALL *enumStatLayers)(ol_plugin self, ol_game game, ol_unit_ref unit,
                                        uint32_t statId, ol_stat_entry* out,
                                        uint32_t capacity,
                                        uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. [ST-05] */
    ol_result (OL_CALL *getState)(ol_plugin self, ol_game game, ol_unit_ref unit,
                                  uint32_t stateId,
                                  ol_state_view* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Active states, in no guaranteed order. [ST-05] */
    ol_result (OL_CALL *enumStates)(ol_plugin self, ol_game game, ol_unit_ref unit,
                                    ol_state_view* out, uint32_t capacity,
                                    uint32_t* outCount) OL_NOEXCEPT_TYPE;
} ol_stats_api;

#define OL_STATS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_stats_api, enumStates) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_stat_changed) == 56u, "ol_ev_stat_changed");
OL_STATIC_ASSERT(sizeof(ol_ev_state_changed) == 56u, "ol_ev_state_changed");
OL_STATIC_ASSERT(sizeof(ol_act_set_stat) == 32u, "ol_act_set_stat");
OL_STATIC_ASSERT(sizeof(ol_act_apply_state) == 36u, "ol_act_apply_state");
OL_STATIC_ASSERT(sizeof(ol_act_clear_state) == 24u, "ol_act_clear_state");
OL_STATIC_ASSERT(sizeof(ol_stat_entry) == 16u, "ol_stat_entry");
OL_STATIC_ASSERT(sizeof(ol_state_view) == 32u, "ol_state_view");
OL_STATIC_ASSERT(OL_STATS_API_V1_SIZE == 40u, "ol_stats_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_STATS_H */
