/*
 * widestats_ops_write.cpp — Full-entry writes and the recompute pass of the op engine.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

namespace ws {

void write_full_entry(void* list, uint32_t s, uint32_t l, int32_t value,
                      void* row, void* source, uint8_t /*dataCtx*/) {
    if (g_ws.layoutBlocker) return;
    WideVec& full = sl_full(list);
    uint64_t key = make_key(s, l);
    int64_t pos = full.find(key);
    int32_t old = 0;
    bool existed = (pos < full.count && full.data[pos].key == key);
    if (existed) old = full.data[pos].value;

    bool keep = isc_keep_zero(row);
    if (value == 0 && !keep) {
        if (existed) full.remove_at(pos);
    } else {
        if (!existed) {
            auto& e = full.insert_at(pos);
            e.key = key;
            e.value = value;
            e.reserved = 0;
        } else {
            full.data[pos].value = value;
        }
    }

    if (value > 0 && isc_recompute_on_change(row))
        sl_set_flags(list, sl_flags(list) | g_ws.c_SlNeedsRecompute);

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

// Nothing calls the pass yet.
void op_recompute_pass(const OpCtx&, void*) {}

} // namespace ws
