/*
 * widestats_ops_aggregate.cpp — Op engine: the aggregate of one stat key over a list and its modifiers.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

#include <cstdint>

namespace ws {

namespace {

inline int32_t wrap_add32(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

inline int32_t wrap_sub32(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
}

inline int32_t sat_add32(int32_t a, int32_t b) {
    return static_cast<int32_t>(saturate32(static_cast<int64_t>(a) + b));
}

inline int32_t add_stat(int32_t v, int32_t term, uint32_t s) {
    return stat_in_6_11(s) ? sat_add32(v, term) : wrap_add32(v, term);
}

inline int32_t clamp32(int64_t v) { return static_cast<int32_t>(saturate32(v)); }

// Shift counts wrap like the hardware shift the original uses.
inline int32_t sar32(int32_t v, uint32_t count) { return v >> (count & 31u); }
inline int64_t sar64(int64_t v, uint32_t count) { return v >> (count & 63u); }

// Unsigned multiply keeps the 32-bit wrap without signed-overflow UB.
inline int32_t mul32(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b));
}

// The entry of the list's effective array (full when extended, else base), or null.
const WideEntry* eff_find(void* list, uint64_t key) {
    const WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    return arr.lookup(key);
}

bool owner_is_item(void* owner) {
    return unit_type(owner) == g_ws.c_UnitTypeItem;
}

bool list_owner_above_monster(void* list) {
    return sl_ownerType(list) > static_cast<uint32_t>(g_ws.c_UnitTypeMonster);
}

// The list's unit exists and is a player or monster.
bool unit_is_player_or_monster(void* unit) {
    return unit && unit_type(unit) <= g_ws.c_UnitTypeMonster;
}

int32_t modifiers_sum(void* list, uint64_t key, int32_t v, const void* row) {
    const uint32_t s = stat_of(key);
    const bool dmgRel = is_damage_related(row);
    for (void* mod = sl_firstMod(list); mod; mod = sl_next(mod)) {
        if (dmgRel && (sl_flags(mod) & g_ws.c_SlInactive)) continue;
        const WideEntry* e = eff_find(mod, key);
        v = add_stat(v, e ? e->value : 0, s);
    }
    return v;
}

// Ops 1, 11, 13: the input is a percentage of a base (the item's own base for an item owner).
int32_t op_percent_input(const OpCtx& ctx, void* list, uint64_t key, const void* row,
                         const OpInput& in, int32_t v, int32_t& pctBase) {
    const uint32_t s = stat_of(key);
    void* owner = sl_ownerUnit(list);
    const bool ownerAboveMonster = !owner || unit_type(owner) > g_ws.c_UnitTypeMonster;
    const bool ownerIsItem = owner && owner_is_item(owner);
    if (in.op == 11 && ownerAboveMonster) return v;
    if (in.op == 13 && !ownerIsItem) return v;
    if (in.op != 11 && ownerIsItem) {
        pctBase = 0;
        void* ilist = unit_statList(owner);
        if (!ilist) return v;
        const WideEntry* found = sl_base(ilist).lookup(make_key(s, 0));
        if (!found) return v;
        pctBase = fmin_adjust(row, ilist, found->value);
    }
    if (owner && pctBase != 0) {
        const int32_t sv = op_aggregate(ctx, list, make_key(in.stat, 0));
        v = add_percent(v, sv, pctBase, s);
    }
    return v;
}

// The base points the op-2..5 term scales: the list's own effective value, or the unit's after the minimum.
bool op_base_value(const OpCtx& ctx, void* list, const OpInput& in, const void*& obRow, int32_t& bv) {
    if (in.opBase == kIscNoStat) return false;
    obRow = g_ws.fn_ItemStatCostRow(list_dc(ctx, list), in.opBase);
    if (!obRow) return false;
    if (in.op <= 3) {
        const WideEntry* e = eff_find(list, make_key(in.opBase, 0));
        bv = e ? e->value : 0;
        return true;
    }
    void* unit = sl_unit(list);
    void* ulist = unit_statList(unit);
    const void* r = g_ws.fn_ItemStatCostRow(unit_dataCtx(unit), in.opBase);
    bv = 0;
    if (ulist && r) {
        const WideEntry* e = eff_find(ulist, make_key(in.opBase, 0));
        if (e) bv = fmin_adjust(r, ulist, e->value);
    }
    return true;
}

// Ops 2..5: the input scaled by a base stat of the list or its unit.
int32_t op_scaled_input(const OpCtx& ctx, void* list, uint64_t key, const OpInput& in,
                        int32_t v, int32_t pctBase) {
    const uint32_t s = stat_of(key);
    if (in.op <= 3 && list_owner_above_monster(list)) return v;
    if (in.op >= 4 && !unit_is_player_or_monster(sl_unit(list))) return v;

    const void* obRow = nullptr;
    int32_t bv = 0;
    if (!op_base_value(ctx, list, in, obRow, bv)) return v;

    const int32_t m = sar32(bv, cfld<uint8_t>(obRow, g_ws.f_isc_valShift));
    if (m <= 0) return v;

    const int32_t sv = op_aggregate(ctx, list, make_key(in.stat, 0));
    const int32_t p = stat_in_6_11(s)
        ? clamp32(sar64(static_cast<int64_t>(sv) * m, in.param))
        : sar32(mul32(sv, m), in.param);
    if (in.op == 3 || in.op == 5) return add_percent_of(v, p, pctBase, s);
    return add_stat(v, p, s);
}

// Ops 6, 7: a time-of-day value of the input, flat (6) or as a percentage of the running value (7).
int32_t op_timed_input(const OpCtx& ctx, void* list, uint64_t key, const OpInput& in, int32_t v) {
    void* owner = sl_ownerUnit(list);
    if (!owner) return v;
    const int32_t sv = op_aggregate(ctx, list, make_key(in.stat, 0));
    if (sv == 0) return v;
    void* act = fld<void*>(owner, g_ws.f_unit_act);
    if (!act || !g_ws.fn_TimeOfDay || !g_ws.fn_TimeBasedStatValue) return v;

    int32_t time = 0;
    const int32_t day = g_ws.fn_TimeOfDay(act, &time);
    const int32_t p = g_ws.fn_TimeBasedStatValue(static_cast<uint32_t>(sv), day, time, nullptr, nullptr, nullptr);
    const uint32_t s = stat_of(key);
    return in.op == 7 ? add_percent_of(v, p, v, s) : add_stat(v, p, s);
}

// Ops 8, 9: a player's per-point gain (mana per energy, life or stamina per vitality) on points above the base.
int32_t op_charstats_input(const OpCtx& ctx, void* list, uint64_t key, const OpInput& in, int32_t v) {
    void* owner = sl_ownerUnit(list);
    if (!owner || unit_type(owner) != g_ws.c_UnitTypePlayer || !g_ws.fn_CharStatsRow) return v;
    const void* cs = g_ws.fn_CharStatsRow(unit_dataCtx(owner), unit_classId(owner));
    if (!cs) return v;

    const uint32_t s = stat_of(key);
    const int32_t sv = op_aggregate(ctx, list, make_key(in.stat, 0));
    const int32_t sb = base_read(list, in.stat, 0);
    const int32_t f = in.op == 8 ? cfld<uint8_t>(cs, g_ws.f_charstats_manaPerMagic)
                    : s == 11    ? cfld<uint8_t>(cs, g_ws.f_charstats_staminaPerVit)
                                 : cfld<uint8_t>(cs, g_ws.f_charstats_lifePerVit);
    const int32_t diff = wrap_sub32(sv, sb);
    if (stat_in_6_11(s))
        return sat_add32(v, clamp32(static_cast<int64_t>(f) * diff * 64));
    return wrap_add32(v, mul32(mul32(diff, f), 64));
}

} // namespace

int32_t op_aggregate(const OpCtx& ctx, void* list, uint64_t key) {
    const uint32_t s = stat_of(key);
    const void* row = g_ws.fn_ItemStatCostRow(list_dc(ctx, list), s);
    if (!row) return 0;

    const WideEntry* own = sl_base(list).lookup(key);
    int32_t v = modifiers_sum(list, key, own ? own->value : 0, row);
    if (!isc_has_op_inputs(row)) return v;

    // The base of ops 3, 5: the snapshot before any input, unless an item-owner op 1/13 replaces it.
    int32_t pctBase = v;
    for (int32_t i = 0; i < g_ws.c_IscOpInputsMax; ++i) {
        const OpInput in = isc_op_input(row, i);
        if (in.op == 0) break;
        switch (in.op) {
        case 1: case 11: case 13:
            v = op_percent_input(ctx, list, key, row, in, v, pctBase);
            break;
        case 2: case 3: case 4: case 5:
            v = op_scaled_input(ctx, list, key, in, v, pctBase);
            break;
        case 6: case 7:
            v = op_timed_input(ctx, list, key, in, v);
            break;
        case 8: case 9:
            v = op_charstats_input(ctx, list, key, in, v);
            break;
        default:
            break;
        }
    }
    return v;
}

int32_t add_percent(int32_t v, int32_t sv, int32_t base, uint32_t stat) {
    if (stat_in_6_11(stat))
        return sat_add32(v, clamp32(static_cast<int64_t>(sv) * base / 100));
    if (base > 0x100000)
        return wrap_add32(v, mul32(sv, base / 100));
    if (sv <= 0x10000)
        return wrap_add32(v, mul32(sv, base) / 100);
    return wrap_add32(v, mul32(static_cast<int32_t>(static_cast<uint32_t>(sv) / 100u), base));
}

int32_t add_percent_of(int32_t v, int32_t p, int32_t base, uint32_t stat) {
    if (stat_in_6_11(stat))
        return sat_add32(v, clamp32(static_cast<int64_t>(p) * base / 100));
    if (base > 0x100000)
        return wrap_add32(v, mul32(p, base / 100));
    if (p <= 0x10000)
        return wrap_add32(v, mul32(p, base) / 100);
    return wrap_add32(v, mul32(static_cast<int32_t>(static_cast<uint32_t>(p) / 100u), base));
}

} // namespace ws
