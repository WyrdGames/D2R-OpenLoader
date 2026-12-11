/*
 * widestats_ops_aggregate.cpp — Op engine: the aggregate of one stat key over a list and its modifiers.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

namespace ws {

static void add_modifiers(void* mod, void* row, uint32_t statId, uint32_t layer, int64_t& agg) {
    while (mod) {
        if (!(sl_flags(mod) & g_ws.c_SlDisabledOrRemoved)) {
            bool inactive = (sl_flags(mod) & g_ws.c_SlInactive) != 0;
            bool dmgRel = is_damage_related(row);
            if (!(inactive && dmgRel)) {
                int32_t mv = base_read(mod, statId, layer);
                if (stat_in_6_11(statId))
                    agg = saturate32(agg + mv);
                else
                    agg += mv;
            }
        }
        mod = sl_next(mod);
    }
}

int32_t op_aggregate(const OpCtx& ctx, void* list, uint64_t key) {
    const uint32_t statId = stat_of(key);
    const uint32_t layer = layer_of(key);
    void* row = g_ws.fn_ItemStatCostRow(list_dc(ctx, list), statId);
    if (!row) return 0;

    int64_t agg = base_read(list, statId, layer);
    add_modifiers(sl_firstMod(list), row, statId, layer, agg);
    add_modifiers(sl_secondMod(list), row, statId, layer, agg);

    return static_cast<int32_t>(stat_in_6_11(statId)
        ? saturate32(agg) : static_cast<int64_t>(static_cast<int32_t>(agg)));
}

} // namespace ws
