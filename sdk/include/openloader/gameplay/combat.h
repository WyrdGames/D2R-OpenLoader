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
 * <openloader/gameplay/combat.h> - Combat, damage, skills and death (area 2)
 * [CB-01..02, CB-07..10, CB-12..13, CB-15..19, SG-17].
 *
 * Damage pipeline decisions (EV_DAMAGE, id 10), skill cast decisions
 * (EV_SKILL_CAST, id 11), experience awards, regeneration, hit and kill
 * effects, skill cost / cooldown / usability / damage formulas, missile
 * collision, and player death rules. Payloads for event ids 10 and 11 are
 * byte-exact with the aligned game server SDK (d2rgs_sdk.h).
 *
 * Damage amounts are fixed point (x256) as in the core: OL_FIXED_SHIFT,
 * OL_TO_FIXED, OL_FROM_FIXED. Views report life in whole points.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_COMBAT_H
#define OPENLOADER_SDK_GAMEPLAY_COMBAT_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_COMBAT_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_COMBAT (OL_SERVICE_GAMEPLAY + 2u) /* 502 */

/* ---- Damage types (d2rgs-aligned) ---------------------------------------- */

#define OL_DMG_PHYSICAL  0u
#define OL_DMG_FIRE      1u
#define OL_DMG_LIGHTNING 2u
#define OL_DMG_MAGIC     3u
#define OL_DMG_COLD      4u
#define OL_DMG_POISON    5u
#define OL_DMG_TYPES     8u /* array length; 6 and 7 are reserved and zero */
#define OL_DMG_MAX       0x3FFFFFFF

/* ---- Event ids ----------------------------------------------------------- */

/* ids 10 and 11 are the aligned-SDK slots reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_DAMAGE         10u /* decision (modify, veto) [CB-01] */
#define OL_GAMEPLAY_EV_SKILL_CAST     11u /* decision (veto)         [CB-12] */

/* Area 2 base = 512. */
#define OL_GAMEPLAY_EV_EXPERIENCE     512u /* decision (modify) [CB-02] */
#define OL_GAMEPLAY_EV_REGEN          513u /* decision (modify) [CB-07] */
#define OL_GAMEPLAY_EV_HIT_EFFECT     514u /* notify            [CB-09] */
#define OL_GAMEPLAY_EV_KILL_EFFECT    515u /* notify            [CB-10] */
#define OL_GAMEPLAY_EV_SKILL_COST     516u /* decision (modify) [CB-15] */
#define OL_GAMEPLAY_EV_SKILL_COOLDOWN 517u /* decision (modify) [CB-16] */
#define OL_GAMEPLAY_EV_SKILL_DAMAGE   518u /* decision (modify) [CB-17] */
#define OL_GAMEPLAY_EV_SKILL_CAN_USE  519u /* decision (veto)   [CB-18] */
#define OL_GAMEPLAY_EV_PLAYER_DEATH   520u /* decision (veto)   [SG-17] */

/* ---- damage_flags (d2rgs-aligned) ---------------------------------------- */

#define OL_DAMAGE_MISSILE  0x1u
#define OL_DAMAGE_CRITICAL 0x2u

/* ---- Damage event (id 10, byte-exact with d2rgs_ev_damage) --------------- */

typedef struct ol_ev_damage {
    ol_gameplay_event header;
    ol_unit_ref attacker; /* OL_UNIT_NONE for damage without a source */
    ol_unit_ref defender;
    uint32_t skillId;
    uint32_t damageFlags; /* OL_DAMAGE_* */
    int32_t amount[OL_DMG_TYPES];
} ol_ev_damage;

typedef struct ol_damage_out {
    ol_gameplay_out out;
    int32_t amount[OL_DMG_TYPES];
} ol_damage_out;

/* ---- Skill cast event (id 11, byte-exact with d2rgs_ev_skill_cast) ------- */

typedef struct ol_ev_skill_cast {
    ol_gameplay_event header;
    ol_unit_ref caster;
    ol_unit_ref target; /* OL_UNIT_NONE for a ground target */
    uint32_t skillId;
    uint32_t level;
    int32_t x;
    int32_t y;
} ol_ev_skill_cast;

typedef struct ol_skill_cast_out {
    ol_gameplay_out out; /* veto only */
} ol_skill_cast_out;

/* ---- Experience award (area event) --------------------------------------- */

typedef struct ol_ev_experience {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t baseAmount;
    uint32_t level;
    uint32_t partySize;
    ol_unit_ref source; /* the killed unit, or OL_UNIT_NONE */
    uint32_t reserved;
} ol_ev_experience;

typedef struct ol_experience_out {
    ol_gameplay_out out;
    uint32_t amount;
    uint32_t reserved;
} ol_experience_out;

/* ---- Regeneration -------------------------------------------------------- */

#define OL_REGEN_LIFE    0u
#define OL_REGEN_MANA    1u
#define OL_REGEN_STAMINA 2u

typedef struct ol_ev_regen {
    ol_gameplay_event header;
    ol_unit_ref unit;
    uint32_t kind;   /* OL_REGEN_* */
    int32_t amount;  /* fixed point (x256) per frame */
    uint32_t reserved;
} ol_ev_regen;

typedef struct ol_regen_out {
    ol_gameplay_out out;
    int32_t amount;
    uint32_t reserved;
} ol_regen_out;

/* ---- Hit and kill effects (notify) --------------------------------------- */

#define OL_HIT_CRUSHING_BLOW 0x1u
#define OL_HIT_OPEN_WOUNDS   0x2u
#define OL_HIT_DEADLY_STRIKE 0x4u
#define OL_HIT_LEECH         0x8u
#define OL_HIT_KNOCKBACK     0x10u
#define OL_HIT_FREEZE        0x20u
#define OL_HIT_COLD          0x40u
#define OL_HIT_STUN          0x80u

typedef struct ol_ev_hit_effect {
    ol_gameplay_event header;
    ol_unit_ref attacker;
    ol_unit_ref defender;
    uint32_t skillId;
    uint32_t effectFlags; /* OL_HIT_* */
    int32_t totalDamage;  /* fixed point, after mitigation */
    uint32_t reserved;
} ol_ev_hit_effect;

typedef struct ol_ev_kill_effect {
    ol_gameplay_event header;
    ol_unit_ref killer;   /* OL_UNIT_NONE when nothing killed it */
    ol_unit_ref victim;
    uint32_t skillId;
    uint32_t reserved;
} ol_ev_kill_effect;

/* ---- Skill cost ---------------------------------------------------------- */

typedef struct ol_ev_skill_cost {
    ol_gameplay_event header;
    ol_unit_ref caster;
    uint32_t skillId;
    uint32_t level;
    int32_t manaCost;      /* fixed point */
    uint32_t cooldownFrames;
    uint32_t cooldownGroup;
    uint32_t reserved;
} ol_ev_skill_cost;

typedef struct ol_skill_cost_out {
    ol_gameplay_out out;
    int32_t manaCost;
    uint32_t cooldownFrames;
    uint32_t cooldownGroup;
    uint32_t reserved;
} ol_skill_cost_out;

/* ---- Skill cooldown query ------------------------------------------------ */

typedef struct ol_ev_skill_cooldown {
    ol_gameplay_event header;
    ol_unit_ref caster;
    uint32_t skillId;
    uint32_t level;
    uint32_t cooldownFrames; /* the base cooldown */
    uint32_t reserved;
} ol_ev_skill_cooldown;

typedef struct ol_skill_cooldown_out {
    ol_gameplay_out out;
    uint32_t cooldownFrames;
    uint32_t reserved;
} ol_skill_cooldown_out;

/* ---- Skill damage formulas ----------------------------------------------- */

typedef struct ol_ev_skill_damage {
    ol_gameplay_event header;
    ol_unit_ref caster;
    uint32_t skillId;
    uint32_t level;
    int32_t minDamage[OL_DMG_TYPES];
    int32_t maxDamage[OL_DMG_TYPES];
} ol_ev_skill_damage;

typedef struct ol_skill_damage_out {
    ol_gameplay_out out;
    int32_t minDamage[OL_DMG_TYPES];
    int32_t maxDamage[OL_DMG_TYPES];
} ol_skill_damage_out;

/* ---- Skill usability ----------------------------------------------------- */

typedef struct ol_ev_skill_can_use {
    ol_gameplay_event header;
    ol_unit_ref caster;
    uint32_t skillId;
    uint32_t level;
    uint32_t reserved;
} ol_ev_skill_can_use;

typedef struct ol_skill_can_use_out {
    ol_gameplay_out out; /* veto only: the skill use is refused */
} ol_skill_can_use_out;

/* ---- Player death -------------------------------------------------------- */

#define OL_DEATH_NORMAL   0u
#define OL_DEATH_HARDCORE 1u /* permanent: the character cannot rejoin */

typedef struct ol_ev_player_death {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t deathKind; /* OL_DEATH_* */
    ol_unit_ref killer; /* OL_UNIT_NONE when no killer */
    uint32_t reserved;
} ol_ev_player_death;

typedef struct ol_player_death_out {
    ol_gameplay_out out; /* veto only: the death is prevented */
} ol_player_death_out;

/* ---- Queries ------------------------------------------------------------- */

typedef struct ol_skill_info {
    uint32_t structSize;
    uint32_t skillId;
    uint32_t baseLevel;
    uint32_t totalLevel; /* with +skill items */
    uint32_t reserved;
} ol_skill_info;

/* ---- The combat table ---------------------------------------------------- */

typedef struct ol_combat_api {
    uint32_t structSize;
    uint32_t version; /* OL_COMBAT_VERSION */

    /* The game's thread. [CB-13] */
    ol_result (OL_CALL *getSkillLevel)(ol_plugin self, ol_game game,
                                       ol_unit_ref unit, uint32_t skillId,
                                       ol_skill_info* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Remaining cooldown in frames; 0 = ready. [CB-16] */
    ol_result (OL_CALL *getCooldown)(ol_plugin self, ol_game game,
                                     ol_unit_ref unit, uint32_t skillId,
                                     uint32_t* outFrames) OL_NOEXCEPT_TYPE;

    /* The game's thread. Named rule constant. [CB-08] */
    ol_result (OL_CALL *getRuleConstant)(ol_plugin self, ol_game game,
                                         const char* name,
                                         int32_t* outValue) OL_NOEXCEPT_TYPE;

    /* The game's thread. Missile collision type for a class. [CB-19] */
    ol_result (OL_CALL *getMissileCollision)(ol_plugin self, ol_game game,
                                             uint32_t missileClassId,
                                             uint32_t* outCollideType) OL_NOEXCEPT_TYPE;
} ol_combat_api;

#define OL_COMBAT_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_combat_api, getMissileCollision) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_damage) == 80u && offsetof(ol_ev_damage, amount) == 48u, "ol_ev_damage");
OL_STATIC_ASSERT(sizeof(ol_damage_out) == 40u, "ol_damage_out");
OL_STATIC_ASSERT(sizeof(ol_ev_skill_cast) == 56u && sizeof(ol_skill_cast_out) == 8u, "ol_ev_skill_cast");
OL_STATIC_ASSERT(sizeof(ol_ev_experience) == 56u, "ol_ev_experience");
OL_STATIC_ASSERT(sizeof(ol_experience_out) == 16u, "ol_experience_out");
OL_STATIC_ASSERT(sizeof(ol_ev_regen) == 48u, "ol_ev_regen");
OL_STATIC_ASSERT(sizeof(ol_regen_out) == 16u, "ol_regen_out");
OL_STATIC_ASSERT(sizeof(ol_ev_hit_effect) == 56u, "ol_ev_hit_effect");
OL_STATIC_ASSERT(sizeof(ol_ev_kill_effect) == 48u, "ol_ev_kill_effect");
OL_STATIC_ASSERT(sizeof(ol_ev_skill_cost) == 56u, "ol_ev_skill_cost");
OL_STATIC_ASSERT(sizeof(ol_skill_cost_out) == 24u, "ol_skill_cost_out");
OL_STATIC_ASSERT(sizeof(ol_ev_skill_cooldown) == 48u, "ol_ev_skill_cooldown");
OL_STATIC_ASSERT(sizeof(ol_skill_cooldown_out) == 16u, "ol_skill_cooldown_out");
OL_STATIC_ASSERT(sizeof(ol_ev_skill_damage) == 104u, "ol_ev_skill_damage");
OL_STATIC_ASSERT(sizeof(ol_skill_damage_out) == 72u, "ol_skill_damage_out");
OL_STATIC_ASSERT(sizeof(ol_ev_skill_can_use) == 48u, "ol_ev_skill_can_use");
OL_STATIC_ASSERT(sizeof(ol_skill_can_use_out) == 8u, "ol_skill_can_use_out");
OL_STATIC_ASSERT(sizeof(ol_ev_player_death) == 48u, "ol_ev_player_death");
OL_STATIC_ASSERT(sizeof(ol_player_death_out) == 8u, "ol_player_death_out");
OL_STATIC_ASSERT(sizeof(ol_skill_info) == 20u, "ol_skill_info");
OL_STATIC_ASSERT(OL_COMBAT_API_V1_SIZE == 40u, "ol_combat_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_COMBAT_H */
