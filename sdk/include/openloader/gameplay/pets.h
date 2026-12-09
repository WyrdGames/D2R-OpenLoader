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
 * <openloader/gameplay/pets.h> - Pets and summons (area 7)
 * [PS-01..08].
 *
 * Hirelings and summoned-unit queries, summon creation and death/
 * resurrection actions, pet damage and AI decisions.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_PETS_H
#define OPENLOADER_SDK_GAMEPLAY_PETS_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_PETS_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_PETS (OL_SERVICE_GAMEPLAY + 7u) /* 507 */

/* ---- Pet kinds ----------------------------------------------------------- */

#define OL_PET_HIRELING 0u
#define OL_PET_SUMMON   1u
#define OL_PET_REVIVE   2u

/* ---- Event ids (area 7 base = 1792) -------------------------------------- */

#define OL_GAMEPLAY_EV_PET_DAMAGE     1792u /* decision (modify, veto) [PS-06] */
#define OL_GAMEPLAY_EV_PET_AI         1793u /* decision (modify)       [PS-07] */
#define OL_GAMEPLAY_EV_PET_DEATH      1794u /* notify                  [PS-08] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_SUMMON_CREATE    1792u /* [PS-04] */
#define OL_GAMEPLAY_ACT_PET_RESURRECT    1793u /* [PS-08] */

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_pet_view {
    uint32_t structSize;
    ol_unit_ref pet;
    uint32_t petKind;   /* OL_PET_* */
    uint32_t classId;
    uint32_t level;
    uint32_t skillId;   /* summoning skill; 0 for hirelings */
    uint32_t areaId;
    int32_t x;
    int32_t y;
    int32_t life;       /* whole points */
    int32_t maxLife;    /* whole points */
    uint32_t reserved;
} ol_pet_view;

typedef struct ol_hireling_view {
    uint32_t structSize;
    ol_unit_ref hireling;
    uint32_t classId;   /* hireling type */
    uint32_t level;
    uint32_t areaId;
    int32_t x;
    int32_t y;
    int32_t life;       /* whole points */
    int32_t maxLife;
    uint32_t experience;
    uint32_t reserved;
} ol_hireling_view;

/* ---- Events -------------------------------------------------------------- */

typedef struct ol_ev_pet_damage {
    ol_gameplay_event header;
    ol_unit_ref pet;
    ol_unit_ref other;   /* attacker or defender, as the pet's role */
    uint32_t skillId;
    uint32_t damageFlags;
    int32_t amount;      /* fixed point (x256) */
    uint32_t reserved;
} ol_ev_pet_damage;

typedef struct ol_pet_damage_out {
    ol_gameplay_out out;
    int32_t amount;
    uint32_t reserved;
} ol_pet_damage_out;

typedef struct ol_ev_pet_ai {
    ol_gameplay_event header;
    ol_unit_ref pet;
    uint32_t state;    /* OL_AI_* from monsters.h */
    uint32_t reserved;
    ol_unit_ref target;
} ol_ev_pet_ai;

typedef struct ol_pet_ai_out {
    ol_gameplay_out out;
    uint32_t state;
    uint32_t reserved;
} ol_pet_ai_out;

typedef struct ol_ev_pet_death {
    ol_gameplay_event header;
    ol_unit_ref pet;
    uint32_t petKind;
    uint32_t playerId;
    ol_unit_ref killer; /* OL_UNIT_NONE when no killer */
} ol_ev_pet_death;

/* ---- Action requests ----------------------------------------------------- */

typedef struct ol_act_summon_create {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_SUMMON_CREATE */
    uint32_t playerId;
    uint32_t classId;
    uint32_t skillId;
    uint32_t skillLevel;
    int32_t x;
    int32_t y;
} ol_act_summon_create;

typedef struct ol_act_pet_resurrect {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_PET_RESURRECT */
    uint32_t playerId;
    ol_unit_ref pet;
    uint32_t reserved;
} ol_act_pet_resurrect;

/* ---- The pets table ------------------------------------------------------ */

typedef struct ol_pets_api {
    uint32_t structSize;
    uint32_t version; /* OL_PETS_VERSION */

    /* The game's thread. [PS-01] */
    ol_result (OL_CALL *getHireling)(ol_plugin self, ol_game game,
                                     uint32_t playerId,
                                     ol_hireling_view* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Stats of a hireling. [PS-02] */
    ol_result (OL_CALL *getHirelingStat)(ol_plugin self, ol_game game,
                                         uint32_t playerId,
                                         uint32_t statId, uint32_t layer,
                                         int32_t* outValue) OL_NOEXCEPT_TYPE;

    /* The game's thread. Items equipped by the hireling. [PS-03] */
    ol_result (OL_CALL *enumHirelingItems)(ol_plugin self, ol_game game,
                                           uint32_t playerId,
                                           uint32_t* outItemIds,
                                           uint32_t capacity,
                                           uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* The game's thread. Summons owned by a player. [PS-05] */
    ol_result (OL_CALL *enumSummons)(ol_plugin self, ol_game game,
                                     uint32_t playerId,
                                     ol_pet_view* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
} ol_pets_api;

#define OL_PETS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_pets_api, enumSummons) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_pet_view) == 52u, "ol_pet_view");
OL_STATIC_ASSERT(sizeof(ol_hireling_view) == 48u, "ol_hireling_view");
OL_STATIC_ASSERT(sizeof(ol_ev_pet_damage) == 56u, "ol_ev_pet_damage");
OL_STATIC_ASSERT(sizeof(ol_pet_damage_out) == 16u, "ol_pet_damage_out");
OL_STATIC_ASSERT(sizeof(ol_ev_pet_ai) == 48u, "ol_ev_pet_ai");
OL_STATIC_ASSERT(sizeof(ol_pet_ai_out) == 16u, "ol_pet_ai_out");
OL_STATIC_ASSERT(sizeof(ol_ev_pet_death) == 48u, "ol_ev_pet_death");
OL_STATIC_ASSERT(sizeof(ol_act_summon_create) == 32u, "ol_act_summon_create");
OL_STATIC_ASSERT(sizeof(ol_act_pet_resurrect) == 24u, "ol_act_pet_resurrect");
OL_STATIC_ASSERT(OL_PETS_API_V1_SIZE == 40u, "ol_pets_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_PETS_H */
