/*
 * widestats_ops_recompute.cpp — Op engine: recompute of one stat key and its op targets.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

namespace ws {

int32_t op_recompute(const OpCtx& ctx, void* list, uint64_t key, void* row, void* source) {
    const int32_t agg = op_aggregate(ctx, list, key);
    write_full_entry(list, stat_of(key), layer_of(key), agg, row, source, ctx.dataCtx);

    for (int32_t i = 0; i < kIscOpStatCount; ++i) {
        const uint16_t target = isc_op_stat(row, i);
        if (target == kIscNoStat) continue;
        void* targetRow = g_ws.fn_ItemStatCostRow(list_dc(ctx, list), target);
        if (targetRow) op_recompute(ctx, list, make_key(target, 0), targetRow, source);
    }
    return agg;
}

} // namespace ws
