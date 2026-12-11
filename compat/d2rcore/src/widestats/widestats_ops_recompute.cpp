/*
 * widestats_ops_recompute.cpp — Op engine: recompute of one stat key and its op targets.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

namespace ws {

namespace {

void write_key(const OpCtx& ctx, void* list, uint64_t key, int32_t value, void* row, void* source) {
    write_full_entry(list, stat_of(key), layer_of(key), value, row, source, ctx.dataCtx);
}

// Recomputes and writes a stat named by a row (op target or dependent); 0 when it has no row.
int32_t recompute_stat(const OpCtx& ctx, void* list, uint16_t stat, void* source) {
    void* row = g_ws.fn_ItemStatCostRow(list_dc(ctx, list), stat);
    if (!row) return 0;
    const uint64_t key = make_key(stat, 0);
    const int32_t value = op_recompute(ctx, list, key, row, source);
    write_key(ctx, list, key, value, row, source);
    return value;
}

const WideEntry* effective_entry(void* list, uint16_t stat) {
    const WideVec& entries = is_extended(list) ? sl_full(list) : sl_base(list);
    return entries.lookup(make_key(stat, 0));
}

bool is_player_or_monster(uint32_t unitType) {
    return unitType <= static_cast<uint32_t>(g_ws.c_UnitTypeMonster);
}

// Whether an op that gave a target a non-zero value leaves the source stat in this list's full array.
bool keeps_source(void* list, uint8_t op, uint16_t opBase) {
    switch (op) {
    case 0:
    case 8:
    case 9:
    case 10:
    case 11:
        return true;
    case 2:
    case 3: {
        if (opBase == kIscNoStat || !is_player_or_monster(sl_ownerType(list))) return true;
        const WideEntry* e = effective_entry(list, opBase);
        return !e || e->value < 1;
    }
    case 4:
    case 5: {
        void* unit = sl_unit(list);
        if (!unit || opBase == kIscNoStat) return true;
        if (!is_player_or_monster(static_cast<uint32_t>(unit_type(unit)))) return true;
        void* unitList = unit_statList(unit);
        void* baseRow = g_ws.fn_ItemStatCostRow(unit_dataCtx(unit), opBase);
        if (!unitList || !baseRow) return true;
        const WideEntry* e = effective_entry(unitList, opBase);
        return !e || fmin_adjust(baseRow, unitList, e->value) < 1;
    }
    case 6:
    case 7:
        return !is_player_or_monster(sl_ownerType(list));
    case 13:
        return sl_ownerType(list) != static_cast<uint32_t>(g_ws.c_UnitTypeItem);
    default:
        return false;
    }
}

} // namespace

// No depth guard: targets and dependents come from game rows, which do not form cycles.
int32_t op_recompute(const OpCtx& ctx, void* list, uint64_t key, void* row, void* source) {
    const int32_t agg = op_aggregate(ctx, list, key);
    if (!isc_has_op_source(row)) {
        write_key(ctx, list, key, agg, row, source);
        return agg;
    }
    if (agg == 0) write_key(ctx, list, key, 0, row, source);

    bool keep = true;
    for (int32_t i = 0; i < kIscOpStatCount; ++i) {
        const uint16_t target = isc_op_stat(row, i);
        if (target == kIscNoStat) break;
        if (recompute_stat(ctx, list, target, source) == 0) continue;
        // Parity: the op base is input record i of this row (paired with opStat i), not a row-level field.
        if (!keeps_source(list, isc_op(row), isc_op_input(row, i).opBase)) keep = false;
    }

    // Parity: a non-zero stat that is not kept is not written at all, so an older full entry stays.
    if (agg != 0 && keep) {
        write_key(ctx, list, key, agg, row, source);
        for (int32_t j = 0;; ++j) {
            const uint16_t dependent = isc_dependent(row, j);
            if (dependent == kIscNoStat) break;
            recompute_stat(ctx, list, dependent, source);
        }
    }
    return agg;
}

} // namespace ws
