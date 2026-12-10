/*
 * widestats_effect_callbacks.cpp — §2.6: the effect-callback table.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <utility>

namespace ws {
namespace {

constexpr int32_t kLastIndex = 0x28;

// Indices whose wide behaviour is not reconstructed yet; each fails closed.
constexpr bool is_wide_index(int32_t i) {
    return (i >= 6 && i <= 21) || i == 28 || i == 30 || i == 31;
}

enum class SkillEvent { GetHit, HitOrAttack, Death };

constexpr int32_t kEventThirdChance = 6;
constexpr uint32_t kProcRange = 100;
constexpr uint32_t kRollMask = 0x7f;
constexpr uint32_t kKnockbackBase = 0x40;
constexpr uint32_t kKnockbackLow = 0x20;
constexpr uint32_t kKnockbackHigh = 0x80;
constexpr uint32_t kMonsterTypeNoHowl = 0xc;
constexpr uint32_t kLevelStat = 12;
constexpr int32_t kHowlArgA = 0x82;
constexpr int32_t kHowlArgB = 0x14;
constexpr int32_t kHowlArgC = 0x14;
constexpr int32_t kMaxSkillId = 0x7fff;

void log_once(std::atomic<bool>& logged, const char* line) {
    if (!logged.exchange(true) && g_ws.logError) g_ws.logError(line);
}

// The game's table stores 32-bit owner parameters, so a wide value cannot reach it.
template <int32_t N>
int32_t forward_to_game(void* game, int32_t event, void* unit, void* target, void* hit,
                        uint64_t ownerParam, int32_t a, int32_t b, ParamBlock* params) {
    if ((ownerParam >> 32) != 0) return 0;
    using GameEntry = int32_t (*)(void*, int32_t, void*, void*, void*, int32_t, int32_t, int32_t,
                                  ParamBlock*);
    void* const* table = g_ws.var_GameEffectTable;
    if (!table) {
        static std::atomic<bool> logged{false};
        log_once(logged, "Wide stats: game.var.EffectCallbackTable is not bound. Forwarded effect callbacks do nothing and return 0.");
        return 0;
    }
    auto entry = reinterpret_cast<GameEntry>(table[N]);
    if (!entry) return 0;
    return entry(game, event, unit, target, hit, static_cast<int32_t>(ownerParam), a, b, params);
}

template <int32_t N>
int32_t fail_closed(void*, int32_t, void*, void*, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    static std::atomic<bool> logged{false};
    char line[160];
    std::snprintf(line, sizeof(line),
                  "Wide stats: effect callback %d has no wide implementation yet. "
                  "Calls to it do nothing and return 0.", static_cast<int>(N));
    log_once(logged, line);
    return 0;
}


// The owner parameter keeps the stat id in bits 32..47 and the layer in its low dword.
uint32_t owner_stat_id(uint64_t ownerParam) { return static_cast<uint32_t>(ownerParam >> 32) & 0xffff; }
uint32_t owner_layer(uint64_t ownerParam) { return static_cast<uint32_t>(ownerParam); }

int32_t unit_stat(void* unit, uint32_t statId, uint32_t layer) {
    return read_with_fmin(unit_statList(unit), statId, layer, unit_dataCtx(unit), true);
}

bool is_monster(void* unit) { return unit_type(unit) == g_ws.c_UnitTypeMonster; }

uint8_t game_dataCtx(void* game) { return fld<uint8_t>(game, g_ws.f_game_dataCtx); }

// The unit's seed pair steps the way the game steps it; the result is the new low dword.
uint32_t advance_unit_seed(void* unit) {
    auto* pair = fld_ptr<uint8_t>(unit, g_ws.f_unit_seed);
    if (!pair) return 0;
    const uint64_t lo = fld<uint32_t>(pair, g_ws.f_seed_lo);
    const uint64_t hi = fld<uint32_t>(pair, g_ws.f_seed_hi);
    const uint64_t next = lo * g_ws.c_SeedMultiplier + hi;
    fld<uint32_t>(pair, g_ws.f_seed_lo) = static_cast<uint32_t>(next);
    fld<uint32_t>(pair, g_ws.f_seed_hi) = static_cast<uint32_t>(next >> 32);
    return static_cast<uint32_t>(next);
}

struct LayerSplit {
    uint32_t shift;
    uint32_t mask;
};

// Skill id and level share a stat layer; the game keeps the split as {shift, mask} in its data tables.
bool read_layer_split(void* game, LayerSplit& out) {
    void* tables = g_ws.fn_DataTables(game_dataCtx(game));
    if (!tables) return false;
    const auto* word = cfld_ptr<uint32_t>(tables, g_ws.f_dt_layerShiftWord);
    if (!word) return false;
    const uint32_t shift = word[0];
    const uint32_t mask = word[1];
    if (shift - 1 > 7 || mask != (0xFFFFFFFFu >> (32 - shift))) return false;
    out = {shift, mask};
    return true;
}

template <int32_t N>
bool blocked(const char* blocker) {
    if (!blocker) return false;
    static std::atomic<bool> logged{false};
    char line[192];
    std::snprintf(line, sizeof(line),
                  "Wide stats: effect callback %d is disabled: %s is not bound. "
                  "Calls to it do nothing and return 0.", static_cast<int>(N), blocker);
    log_once(logged, line);
    return true;
}

template <int32_t N, SkillEvent Event>
int32_t skill_on_event(void* game, int32_t, void* unit, void* target, void* hit, uint64_t ownerParam,
                       int32_t, int32_t, ParamBlock*) {
    if (blocked<N>(g_ws.effectBlockers.skillOnEvent)) return 0;
    if (!game || !unit) return 0;
    const int32_t chance = unit_stat(unit, owner_stat_id(ownerParam), owner_layer(ownerParam));
    if (chance < 1) return 0;
    LayerSplit split{};
    if (!read_layer_split(game, split)) return 0;

    if (Event == SkillEvent::GetHit) {
        if (!hit || !(cfld<uint32_t>(hit, g_ws.f_dmg_eventFlags) & g_ws.c_HitEventFlagGetHit)) return 0;
    } else if (Event == SkillEvent::HitOrAttack) {
        if (hit && !(cfld<uint32_t>(hit, g_ws.f_dmg_flags) & g_ws.c_HitFlagOnAttackSkill)) return 0;
    }
    const uint32_t roll = advance_unit_seed(unit) % kProcRange;
    if (roll >= static_cast<uint32_t>(chance)) return 0;

    const uint32_t skillId = owner_layer(ownerParam) >> split.shift;
    if (skillId > static_cast<uint32_t>(kMaxSkillId)) return 0;
    const int32_t level = static_cast<int32_t>(split.mask & owner_layer(ownerParam));
    void* row = g_ws.fn_GetSkillRecord(game_dataCtx(game), static_cast<int32_t>(skillId));
    if (!row) return 0;

    const bool onAttack = Event == SkillEvent::HitOrAttack;
    const bool targetCasts = (cfld<uint32_t>(row, g_ws.f_skillrow_flags) & g_ws.c_SkillFlagTargetCasts) != 0;
    if (onAttack && !target && targetCasts) return 1;

    // A skill flagged "target casts" runs from the struck unit at itself.
    void* caster = onAttack && targetCasts ? target : unit;
    const int32_t castArg = onAttack && !targetCasts ? 1 : 0;
    fld<uint32_t>(caster, g_ws.f_unit_flags2) |= g_ws.c_UnitFlagCastingEffect;
    if (target) {
        g_ws.fn_CastSkillAtUnit(caster, static_cast<int32_t>(skillId), level, target, castArg);
    } else {
        g_ws.fn_CastSkillAtPos(caster, static_cast<int32_t>(skillId), level,
                               g_ws.fn_UnitPosX(caster), g_ws.fn_UnitPosY(caster), castArg);
    }
    fld<uint32_t>(caster, g_ws.f_unit_flags2) &= ~g_ws.c_UnitFlagCastingEffect;
    return 1;
}

int32_t knockback(void* game, int32_t, void* unit, void* target, void* hit, uint64_t ownerParam,
                  int32_t, int32_t, ParamBlock*) {
    if (blocked<7>(g_ws.effectBlockers.knockback)) return 0;
    if (!game || !unit || !target || !hit) return 0;
    if (unit_stat(unit, owner_stat_id(ownerParam), owner_layer(ownerParam)) < 1) return 0;

    uint32_t threshold = kKnockbackBase;
    if (is_monster(target)) {
        if (void* row = g_ws.fn_MonStats2RowOfClass(game_dataCtx(game), unit_classId(target))) {
            const uint32_t flags = cfld<uint32_t>(row, g_ws.f_monstats2row_flags);
            if (flags & g_ws.c_MonStats2FlagKnockbackLow) threshold = kKnockbackLow;
            else if (flags & g_ws.c_MonStats2FlagKnockbackHigh) threshold = kKnockbackHigh;
        }
    }
    if ((advance_unit_seed(unit) & kRollMask) >= threshold) return 0;
    fld<uint16_t>(hit, g_ws.f_dmg_eventFlags) |= static_cast<uint16_t>(g_ws.c_HitEventFlagKnockback);
    return 1;
}

int32_t howl(void* game, int32_t, void* unit, void* target, void*, uint64_t ownerParam,
             int32_t, int32_t, ParamBlock*) {
    if (blocked<8>(g_ws.effectBlockers.howl)) return 0;
    if (!game || !unit || !target || !is_monster(target)) return 0;
    if (g_ws.fn_MonsterHasTypeFlags(target, kMonsterTypeNoHowl) & 0xff) return 0;
    const int32_t chance = unit_stat(unit, owner_stat_id(ownerParam), owner_layer(ownerParam));
    if (chance < 1) return 0;
    if ((advance_unit_seed(unit) & kRollMask) >= static_cast<uint32_t>(chance)) return 0;
    g_ws.fn_ApplyItemHowl(game, unit, target, kHowlArgA, kHowlArgB, kHowlArgC);
    return 1;
}

int32_t stupidity(void* game, int32_t event, void* unit, void* target, void*, uint64_t ownerParam,
                  int32_t, int32_t b, ParamBlock*) {
    if (blocked<9>(g_ws.effectBlockers.stupidity)) return 0;
    if (!game || !unit || !target || !is_monster(target)) return 0;
    const int32_t perLevel = unit_stat(unit, owner_stat_id(ownerParam), owner_layer(ownerParam));
    if (perLevel == 0) return 0;

    const uint32_t unitLevel = static_cast<uint32_t>(unit_stat(unit, kLevelStat, 0));
    const uint32_t targetLevel = static_cast<uint32_t>(unit_stat(target, kLevelStat, 0));
    const uint32_t raw = ((unitLevel + static_cast<uint32_t>(perLevel) * 4 - targetLevel) * 5) + 0x1e;
    int32_t chance = static_cast<int32_t>(raw);
    if (event == kEventThirdChance && chance > 0) chance = static_cast<int32_t>(raw / 3);
    chance = chance < 2 ? 1 : (chance < 99 ? chance : 99);

    const uint32_t roll = advance_unit_seed(unit) % kProcRange;
    const uint32_t margin = static_cast<uint32_t>(chance) - roll;
    if (static_cast<uint32_t>(chance) <= roll) return 0;

    const uint32_t duration = (((margin * 0xcd) & 0xffff) >> 10) + 1;
    const int32_t savedCastId = fld<int32_t>(unit, g_ws.f_unit_castId);
    fld<int32_t>(unit, g_ws.f_unit_castId) = b;
    g_ws.fn_ApplyItemStupidity(game, unit, target, static_cast<int32_t>(duration & 0xff));
    fld<int32_t>(unit, g_ws.f_unit_castId) = savedCastId;
    return 1;
}

template <int32_t N>
constexpr EffectCallbackFn entry_for() {
    if constexpr (N == 0) return nullptr;
    else if constexpr (N == 7) return &knockback;
    else if constexpr (N == 8) return &howl;
    else if constexpr (N == 9) return &stupidity;
    else if constexpr (N == 20) return &skill_on_event<20, SkillEvent::HitOrAttack>;
    else if constexpr (N == 21) return &skill_on_event<21, SkillEvent::GetHit>;
    else if constexpr (N == 30) return &skill_on_event<30, SkillEvent::Death>;
    else if constexpr (is_wide_index(N)) return &fail_closed<N>;
    else return &forward_to_game<N>;
}

struct Required {
    const char* name;
    ol_cr_binding_kind_t kind;
};

const char* first_missing(const ol_cr_bindings_t* bindings, std::initializer_list<Required> list) {
    for (const Required& r : list)
        if (!ol_cr_bindings_is_bound(bindings, r.name, r.kind)) return r.name;
    return nullptr;
}

template <std::size_t... I>
constexpr std::array<EffectCallbackFn, sizeof...(I)> make_table(std::index_sequence<I...>) {
    return {{entry_for<static_cast<int32_t>(I)>()...}};
}

constexpr auto kTable = make_table(std::make_index_sequence<kLastIndex + 1>{});

} // namespace

void resolve_effect_blockers(const ol_cr_bindings_t* b) {
    // Every callback rolls on the unit's seed.
    auto withSeed = [&](std::initializer_list<Required> own) -> const char* {
        if (const char* m = first_missing(b, own)) return m;
        return first_missing(b, {{"game.field.unit.seed", OL_CR_BIND_FIELD}, {"game.field.seed_pair.lo", OL_CR_BIND_FIELD},
                                 {"game.field.seed_pair.hi", OL_CR_BIND_FIELD}, {"game.const.seed_multiplier", OL_CR_BIND_CONST}});
    };
    g_ws.effectBlockers.skillOnEvent = withSeed({
        {"game.field.Game.dataCtx", OL_CR_BIND_FIELD}, {"game.fn.get_data_tables", OL_CR_BIND_FN},
        {"game.field.data_tables.layer_shift_word", OL_CR_BIND_FIELD}, {"game.fn.get_skill_record", OL_CR_BIND_FN},
        {"game.fn.CastSkillAtUnit", OL_CR_BIND_FN}, {"game.fn.CastSkillAtPos", OL_CR_BIND_FN}, {"game.fn.UnitPosX", OL_CR_BIND_FN},
        {"game.fn.UnitPosY", OL_CR_BIND_FN}, {"game.field.unit.flags2", OL_CR_BIND_FIELD}, {"game.field.SkillRow.flags", OL_CR_BIND_FIELD},
        {"game.field.DamageBlock.flags", OL_CR_BIND_FIELD}, {"game.field.DamageBlock.eventFlags", OL_CR_BIND_FIELD},
        {"game.const.HitFlagOnAttackSkill", OL_CR_BIND_CONST}, {"game.const.HitEventFlagGetHit", OL_CR_BIND_CONST},
        {"game.const.SkillFlagTargetCasts", OL_CR_BIND_CONST}, {"game.const.UnitFlagCastingEffect", OL_CR_BIND_CONST}});
    g_ws.effectBlockers.knockback = withSeed({
        {"game.field.Game.dataCtx", OL_CR_BIND_FIELD}, {"game.field.Unit.type", OL_CR_BIND_FIELD}, {"game.field.Unit.classId", OL_CR_BIND_FIELD},
        {"game.const.UnitTypeMonster", OL_CR_BIND_CONST}, {"game.fn.MonStats2RowOfClass", OL_CR_BIND_FN},
        {"game.field.MonStats2Row.flags", OL_CR_BIND_FIELD}, {"game.field.DamageBlock.eventFlags", OL_CR_BIND_FIELD},
        {"game.const.HitEventFlagKnockback", OL_CR_BIND_CONST}, {"game.const.MonStats2FlagKnockbackLow", OL_CR_BIND_CONST},
        {"game.const.MonStats2FlagKnockbackHigh", OL_CR_BIND_CONST}});
    g_ws.effectBlockers.howl = withSeed({
        {"game.field.Unit.type", OL_CR_BIND_FIELD}, {"game.const.UnitTypeMonster", OL_CR_BIND_CONST},
        {"game.fn.monster_has_type_flags", OL_CR_BIND_FN}, {"game.fn.ApplyItemHowl", OL_CR_BIND_FN}});
    g_ws.effectBlockers.stupidity = withSeed({
        {"game.field.Unit.type", OL_CR_BIND_FIELD}, {"game.const.UnitTypeMonster", OL_CR_BIND_CONST},
        {"game.field.unit_cast_id", OL_CR_BIND_FIELD}, {"game.fn.ApplyItemStupidity", OL_CR_BIND_FN}});
}

EffectCallbackFn effect_callback(int32_t index) {
    if (static_cast<uint32_t>(index) > static_cast<uint32_t>(kLastIndex)) return nullptr;
    return kTable[static_cast<std::size_t>(index)];
}

} // namespace ws
