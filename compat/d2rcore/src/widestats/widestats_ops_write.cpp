/*
 * widestats_ops_write.cpp — Full-entry writes and the recompute pass of the op engine.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

#include <vector>

namespace ws {

void write_full_entry(void* list, uint32_t s, uint32_t l, int32_t value,
                      void* row, void* source, uint8_t /*dataCtx*/) {
    if (g_ws.layoutBlocker) return;
    WideVec& full = sl_full(list);
    uint64_t key = make_key(s, l);
    int64_t pos = full.find(key);
    const bool existed = (pos < full.count && full.data[pos].key == key);
    // A zero for an absent entry changes nothing, even for a keep-zero row.
    if (value == 0 && !existed) return;
    const int32_t old = existed ? full.data[pos].value : 0;

    if (value == 0 && !isc_keep_zero(row)) {
        full.remove_at(pos);
    } else {
        if (!existed) {
            auto& e = full.insert_at(pos);
            e.key = key;
            e.value = value;
            e.reserved = 0;
        } else {
            full.data[pos].value = value;
        }
        if (isc_recompute_on_change(row))
            sl_set_flags(list, sl_flags(list) | g_ws.c_SlNeedsRecompute);
    }

    if (value != old && isc_fcallback(row)) {
        auto cb = fld<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
            list, g_ws.f_sl_statChangeCb);
        if (cb) {
            void* ctx = fld<void*>(list, g_ws.f_sl_statChangeCbCtx);
            void* ownerU = sl_ownerUnit(list);
            cb(ctx, ownerU, source, key, old, value);
        }
    }
}

void op_recompute_pass(const OpCtx& ctx, void* list) {
    if (g_ws.layoutBlocker) return;
    const uint32_t both = g_ws.c_SlExtended | g_ws.c_SlNeedsRecompute;
    if ((sl_flags(list) & both) != both) return;

    // Collect first: each recompute writes the array being walked.
    struct Pending { uint64_t key; void* row; };
    std::vector<Pending> pending;
    const WideVec& full = sl_full(list);
    for (int64_t i = 0; i < full.count; ++i) {
        const uint64_t key = full.data[i].key;
        void* row = g_ws.fn_ItemStatCostRow(ctx.dataCtx, stat_of(key));
        if (row && isc_recompute_on_change(row)) pending.push_back({key, row});
    }

    // The flag stays set: nothing in this pass clears it.
    for (const Pending& p : pending) op_recompute(ctx, list, p.key, p.row, nullptr);
}

} // namespace ws
