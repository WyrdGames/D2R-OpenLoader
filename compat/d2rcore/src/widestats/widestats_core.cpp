/*
 * widestats_core.cpp — Core logic: reads, mutations, attach/detach, op engine.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

namespace ws {

WsBindings g_ws{};

int32_t base_read(void* list, uint32_t s, uint32_t l) {
    if (!list) return 0;
    auto* e = sl_base(list).lookup(make_key(s, l));
    return e ? e->value : 0;
}

int32_t eff_read(void* list, uint32_t s, uint32_t l) {
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    auto* e = arr.lookup(make_key(s, l));
    return e ? e->value : 0;
}

int32_t apply_fmin(void* list, uint32_t s, int32_t value, uint8_t dataCtx) {
    if (!is_extended(list)) return value;
    void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
    if (!row) return value;
    if (!cfld<int32_t>(row, g_ws.f_isc_fMin)) return value;
    void* owner = sl_ownerUnit(list);
    if (!owner) return value;
    if (unit_type(owner) > g_ws.c_UnitTypeMonster) return value;
    int32_t minAccr = cfld<int32_t>(row, g_ws.f_isc_minAccr);
    if (value >= minAccr) return value;
    int32_t shift = cfld<uint8_t>(row, g_ws.f_isc_valShift);
    return minAccr << shift;
}

int32_t read_with_fmin(void* list, uint32_t s, uint32_t l, uint8_t dataCtx,
                       bool useEff) {
    if (s >= 32768) return 0;
    if (!list) return 0;
    if (!g_ws.fn_ItemStatCostRow(dataCtx, s)) return 0;
    int32_t v = useEff ? eff_read(list, s, l) : base_read(list, s, l);
    return apply_fmin(list, s, v, dataCtx);
}

void write_full_entry(void* list, uint32_t s, uint32_t l, int32_t value,
                      void* row, void* source, uint8_t /*dataCtx*/) {
    if (g_ws.layoutBlocker) return;
    WideVec& full = sl_full(list);
    uint64_t key = make_key(s, l);
    int64_t pos = full.find(key);
    int32_t old = 0;
    bool existed = (pos < full.count && full.data[pos].key == key);
    if (existed) old = full.data[pos].value;

    bool keep = cfld<int32_t>(row, g_ws.f_isc_keepZero) != 0;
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

    if (value > 0 && cfld<int32_t>(row, g_ws.f_isc_recomputeOnChange))
        sl_set_flags(list, sl_flags(list) | g_ws.c_SlNeedsRecompute);

    if (value != old && cfld<int32_t>(row, g_ws.f_isc_fCallback)) {
        auto cb = fld<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
            list, g_ws.f_sl_statChangeCb);
        if (cb) {
            void* ctx = fld<void*>(list, g_ws.f_sl_statChangeCbCtx);
            void* ownerU = sl_ownerUnit(list);
            cb(ctx, ownerU, source, key, old, value);
        }
    }
}

[[maybe_unused]] static int32_t percent_math(int32_t agg, int32_t input, uint32_t s) {
    if (stat_in_6_11(s)) {
        int64_t r = static_cast<int64_t>(agg) * input / 100;
        return static_cast<int32_t>(saturate32(static_cast<int64_t>(agg) + r));
    }
    if (agg > 1048576) {
        return agg / 100 * input + agg;
    }
    if (input > 65536) {
        return agg * (input / 100) + agg;
    }
    return agg + agg * input / 100;
}

void compute_op(void* list, uint32_t statId, uint32_t layer, uint8_t dataCtx) {
    void* row = g_ws.fn_ItemStatCostRow(dataCtx, statId);
    if (!row) return;

    int64_t agg = base_read(list, statId, layer);

    void* mod = sl_firstMod(list);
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
    mod = sl_secondMod(list);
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

    int32_t result = static_cast<int32_t>(stat_in_6_11(statId)
        ? saturate32(agg) : static_cast<int64_t>(static_cast<int32_t>(agg)));

    write_full_entry(list, statId, layer, result, row, sl_ownerUnit(list), dataCtx);

    for (int i = 0; i < 3; ++i) {
        intptr_t off = (i == 0) ? g_ws.f_isc_opStat1
                     : (i == 1) ? g_ws.f_isc_opStat2
                     :            g_ws.f_isc_opStat3;
        uint32_t target = static_cast<uint32_t>(cfld<int32_t>(row, off));
        if (target != 65535u) compute_op(list, target, 0, dataCtx);
    }
}

bool list_set(uint8_t dataCtx, void* list, uint32_t s, uint32_t l,
              int32_t value, void* source) {
    if (g_ws.layoutBlocker) return false;
    WideVec& base = sl_base(list);
    uint64_t key = make_key(s, l);
    int64_t pos = base.find(key);
    bool existed = (pos < base.count && base.data[pos].key == key);

    if (value == 0 && !existed) return false;
    int32_t oldValue = existed ? base.data[pos].value : 0;
    int32_t delta = static_cast<int32_t>(
        static_cast<uint32_t>(value) - static_cast<uint32_t>(oldValue));

    if (!existed) {
        auto& e = base.insert_at(pos);
        e.key = key;
        e.value = value;
        e.reserved = 0;
    } else {
        if (base.data[pos].value == value) return false;
        if (value == 0)
            base.remove_at(pos);
        else
            base.data[pos].value = value;
    }

    void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
    bool hasOp = row && (cfld<int32_t>(row, g_ws.f_isc_hasOpSource) ||
                         cfld<int32_t>(row, g_ws.f_isc_hasOpInputs));

    /* An extended list's own fullStats aggregates its base entries. */
    if (is_extended(list) && row) {
        if (hasOp) {
            compute_op(list, s, l, dataCtx);
        } else {
            int32_t pv = eff_read(list, s, l);
            write_full_entry(list, s, l,
                static_cast<int32_t>(static_cast<uint32_t>(pv) +
                                     static_cast<uint32_t>(delta)),
                row, source, dataCtx);
        }
    }

    void* parent = sl_parent(list);
    while (parent) {
        if (sl_flags(parent) & g_ws.c_SlDisabledOrRemoved) break;
        if ((sl_flags(parent) & g_ws.c_SlInactive) && row && is_damage_related(row))
            break;

        if (is_poison_stat(s) && sl_ownerType(parent) == static_cast<uint32_t>(g_ws.c_UnitTypePlayer)) {
            void* ownerU = sl_ownerUnit(list);
            int32_t srcId = ownerU ? static_cast<int32_t>(unit_id(ownerU)) : -1;
            PoisonSources& ps = sl_poison(parent);
            PoisonBucket& bucket = ps.ensure_bucket(srcId);
            auto* pe = bucket.entries.lookup(key);
            if (pe)
                pe->value = value;
            else if (value != 0) {
                int64_t pi = bucket.entries.find(key);
                auto& ne = bucket.entries.insert_at(pi);
                ne.key = key;
                ne.value = value;
                ne.reserved = 0;
            }
        }

        if (hasOp) {
            compute_op(parent, s, l, dataCtx);
        } else if (is_extended(parent)) {
            int32_t pv = eff_read(parent, s, l);
            int32_t nv = static_cast<int32_t>(
                static_cast<uint32_t>(pv) + static_cast<uint32_t>(delta));
            if (row) write_full_entry(parent, s, l, nv, row, source, dataCtx);
        }

        parent = sl_parent(parent);
    }

    if (is_extended(list) &&
        sl_ownerType(list) == static_cast<uint32_t>(g_ws.c_UnitTypePlayer) &&
        !stat_blocked_from_changed(s) &&
        row && cfld<int32_t>(row, g_ws.f_isc_queueChanged)) {
        sl_changed(list).insert(key);
    }

    return true;
}

bool unit_set(void* unit, uint32_t s, uint32_t l, int32_t value) {
    if (!unit) return false;
    void* list = unit_statList(unit);
    if (!list) return false;
    if (s >= 32768) return false;
    uint8_t dc = unit_dataCtx(unit);
    if (!g_ws.fn_ItemStatCostRow(dc, s)) return false;

    int32_t old = eff_read(list, s, l);
    if (value < old && g_ws.fn_BlockStatDecrease(s, unit_type(unit)))
        return false;

    bool r = list_set(dc, list, s, l, value, nullptr);

    if (r && unit_type(unit) == g_ws.c_UnitTypePlayer) {
        sl_changed(list).insert(make_key(s, l));
        if (value > old)
            g_ws.fn_StatGainPush(unit, s, value - old);
    }

    return r;
}

void unit_add(void* unit, uint32_t s, uint32_t l, int32_t delta) {
    if (!unit || delta == 0) return;
    void* list = unit_statList(unit);
    if (!list) return;
    if (s >= 32768) return;
    uint8_t dc = unit_dataCtx(unit);
    if (!g_ws.fn_ItemStatCostRow(dc, s)) return;

    int32_t old = eff_read(list, s, l);
    if (delta < 0 && g_ws.fn_BlockStatDecrease(s, unit_type(unit)))
        return;

    list_set(dc, list, s, l, old + delta, nullptr);

    if (delta > 0)
        g_ws.fn_StatGainPush(unit, s, delta);
}

void propagate_entries(void* list, void* parent, int32_t sign,
                       uint8_t dataCtx, EntryScope scope) {
    WideVec& base = sl_base(list);
    void* source = sl_ownerUnit(list);
    for (int64_t i = 0; i < base.count; ++i) {
        uint32_t s = stat_of(base.data[i].key);
        uint32_t l = layer_of(base.data[i].key);
        void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
        bool dmg = row && is_damage_related(row);
        if (scope == EntryScope::DamageOnly && !dmg) continue;
        if (scope == EntryScope::NonDamageOnly && dmg) continue;
        if ((sl_flags(list) & g_ws.c_SlSkipDamageRelated) && dmg) continue;
        int32_t v = base.data[i].value * sign;
        int32_t pv = eff_read(parent, s, l);
        if (row && (cfld<int32_t>(row, g_ws.f_isc_hasOpSource) ||
                    cfld<int32_t>(row, g_ws.f_isc_hasOpInputs))) {
            compute_op(parent, s, l, dataCtx);
        } else if (is_extended(parent)) {
            write_full_entry(parent, s, l, pv + v, row, source, dataCtx);
        }
    }
}

static bool is_ancestor(void* list, void* target) {
    void* p = sl_parent(target);
    while (p) {
        if (p == list) return true;
        p = sl_parent(p);
    }
    return false;
}

void attach_list(void* list, void* parent, void* unit, bool active,
                 uint8_t dataCtx) {
    if (g_ws.layoutBlocker) return;
    detach_list(dataCtx, list);

    if (is_ancestor(list, parent)) return;

    bool disabled = (sl_flags(list) & g_ws.c_SlDisabledOrRemoved) != 0;
    void*& head = disabled ? sl_secondMod(parent) : sl_firstMod(parent);

    sl_next(list) = head;
    sl_prev(list) = nullptr;
    if (head) sl_prev(head) = list;
    head = list;

    fld<void*>(list, g_ws.f_sl_parent) = parent;
    fld<void*>(list, g_ws.f_sl_unit) = unit;

    if (!disabled) {
        uint32_t fl = sl_flags(list);
        if (active)
            fl &= ~g_ws.c_SlInactive;
        else
            fl |= g_ws.c_SlInactive;
        sl_set_flags(list, fl);

        propagate_entries(list, parent, 1, dataCtx,
                          active ? EntryScope::All : EntryScope::NonDamageOnly);
    }
}

void detach_list(uint8_t dataCtx, void* list) {
    if (g_ws.layoutBlocker || !list) return;
    void* parent = sl_parent(list);
    if (!parent) return;

    void* nx = sl_next(list);
    void* pv = sl_prev(list);
    if (pv) sl_next(pv) = nx;
    if (nx) sl_prev(nx) = list;

    bool disabled = (sl_flags(list) & g_ws.c_SlDisabledOrRemoved) != 0;
    void*& head = disabled ? sl_secondMod(parent) : sl_firstMod(parent);
    if (head == list) head = nx;

    if (nx) sl_prev(nx) = pv;

    sl_next(list) = nullptr;
    sl_prev(list) = nullptr;
    fld<void*>(list, g_ws.f_sl_parent) = nullptr;
    void* const u = sl_unit(list);
    fld<void*>(list, g_ws.f_sl_unit) = nullptr;

    // An inactive list's damage entries left the parent when it went inactive.
    if (!disabled) {
        const bool inactive = (sl_flags(list) & g_ws.c_SlInactive) != 0;
        propagate_entries(list, parent, -1, dataCtx,
                          inactive ? EntryScope::NonDamageOnly : EntryScope::All);
    }

    auto removeCb = fld<void(*)(uint8_t, void*, int32_t, void*)>(
        list, g_ws.f_sl_removeCb);
    if (removeCb) {
        int32_t stId = sl_stateId(list);
        removeCb(dataCtx, u, stId, list);
    }
}

} // namespace ws
