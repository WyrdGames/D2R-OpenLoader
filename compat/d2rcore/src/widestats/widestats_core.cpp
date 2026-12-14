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

int32_t fmin_adjust(const void* row, void* list, int32_t value) {
    if (!is_extended(list)) return value;
    if (!isc_fmin(row)) return value;
    void* owner = sl_ownerUnit(list);
    if (!owner) return value;
    if (unit_type(owner) > g_ws.c_UnitTypeMonster) return value;
    int32_t minAccr = cfld<int32_t>(row, g_ws.f_isc_minAccr);
    if (value >= minAccr) return value;
    int32_t shift = cfld<uint8_t>(row, g_ws.f_isc_valShift);
    return minAccr << shift;
}

int32_t apply_fmin(void* list, uint32_t s, int32_t value, uint8_t dataCtx) {
    if (!is_extended(list)) return value;
    void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
    if (!row) return value;
    return fmin_adjust(row, list, value);
}

int32_t read_with_fmin(void* list, uint32_t s, uint32_t l, uint8_t dataCtx,
                       bool useEff) {
    if (s >= 32768 || !list) return 0;
    const void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
    if (!row) return 0;
    const WideVec& arr = (useEff && is_extended(list)) ? sl_full(list) : sl_base(list);
    const WideEntry* e = arr.lookup(make_key(s, l));
    return e ? fmin_adjust(row, list, e->value) : 0;
}

static void record_poison(void* player, void* from, uint64_t key) {
    void* ownerU = sl_ownerUnit(from);
    const int32_t srcId = ownerU ? static_cast<int32_t>(unit_id(ownerU)) : -1;
    PoisonBucket& bucket = sl_poison(player).ensure_bucket(srcId);
    const int32_t value = base_read(from, stat_of(key), layer_of(key));
    if (auto* found = bucket.entries.lookup(key)) {
        found->value = value;
    } else if (value != 0) {
        WideEntry& added = bucket.entries.insert_at(bucket.entries.find(key));
        added = {};
        added.key = key;
        added.value = value;
    }
}

// The list that takes a delta may stop it from going higher; the list it starts at is only skipped when disabled.
void propagate_delta(void* list, uint64_t key, int32_t delta, void* source,
                     void* poisonFrom, uint8_t dataCtx) {
    if (delta == 0 || (sl_flags(list) & g_ws.c_SlDisabledOrRemoved)) return;
    const uint32_t s = stat_of(key);
    const uint32_t l = layer_of(key);
    void* row = g_ws.fn_ItemStatCostRow(dataCtx, s);
    if (!row) return;
    const bool hasOp = isc_has_op_source(row) || isc_has_op_inputs(row);

    for (void* cur = is_extended(list) ? list : sl_parent(list); cur; cur = sl_parent(cur)) {
        if (poisonFrom && cur != poisonFrom && is_poison_stat(s) &&
            sl_ownerType(cur) == static_cast<uint32_t>(g_ws.c_UnitTypePlayer))
            record_poison(cur, poisonFrom, key);

        if (hasOp) {
            op_recompute(OpCtx{dataCtx}, cur, key, row, source);
        } else if (is_extended(cur)) {
            const int32_t sum = static_cast<int32_t>(
                static_cast<uint32_t>(eff_read(cur, s, l)) + static_cast<uint32_t>(delta));
            write_full_entry(cur, s, l, sum, row, source, dataCtx);
        }

        const uint32_t flags = sl_flags(cur);
        if (flags & g_ws.c_SlDisabledOrRemoved) break;
        if ((flags & g_ws.c_SlInactive) && is_damage_related(row)) break;
    }
}

static void queue_changed(void* list, uint64_t key, const void* row) {
    if (row && !stat_blocked_from_changed(stat_of(key)) && isc_queue_changed(row))
        sl_changed(list).insert(key);
}

static void push_stat_gain(void* unit, uint32_t s, int32_t delta) {
    void* hub = g_ws.fn_EventHub();
    void* queue = hub ? fld_ptr<uint8_t>(hub, g_ws.f_eventHub_statGain) : nullptr;
    if (!queue) return;
    const StatGainRecord gain{unit, s, delta};
    g_ws.fn_StatGainPush(queue, &gain);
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

    propagate_delta(list, key, delta, source, list, dataCtx);

    if (is_extended(list) &&
        sl_ownerType(list) == static_cast<uint32_t>(g_ws.c_UnitTypePlayer))
        queue_changed(list, key, g_ws.fn_ItemStatCostRow(dataCtx, s));

    return true;
}

bool unit_set(void* unit, uint32_t s, uint32_t l, int32_t value) {
    if (!unit) return false;
    void* list = unit_statList(unit);
    if (!list) return false;
    if (s >= 32768) return false;
    uint8_t dc = unit_dataCtx(unit);
    const void* row = g_ws.fn_ItemStatCostRow(dc, s);

    const uint64_t key = make_key(s, l);
    // The old value is 0 for a stat with no row or no entry, with no minimum applied.
    const auto* entry = row ? (is_extended(list) ? sl_full(list) : sl_base(list)).lookup(key) : nullptr;
    const int32_t old = entry ? fmin_adjust(row, list, entry->value) : 0;
    if (value < old && g_ws.fn_BlockStatDecrease(s, unit_type(unit)))
        return false;

    if (!list_set(dc, list, s, l, value, nullptr)) return false;

    if (unit_type(unit) == g_ws.c_UnitTypePlayer) {
        queue_changed(list, key, row);
        if (value > old)
            push_stat_gain(unit, s, static_cast<int32_t>(
                static_cast<uint32_t>(value) - static_cast<uint32_t>(old)));
    }

    return true;
}

void unit_add(void* unit, uint32_t s, uint32_t l, int32_t delta) {
    if (g_ws.layoutBlocker || !unit || delta == 0 || s >= 32768) return;

    // A unit with no stat list still reports a gain.
    if (void* list = unit_statList(unit)) {
        if (delta < 0 && is_extended(list) &&
            g_ws.fn_BlockStatDecrease(s, static_cast<int32_t>(sl_ownerType(list))))
            return;
        // The delta goes onto the base value, so modifier bonuses never move into it.
        const int32_t sum = static_cast<int32_t>(
            static_cast<uint32_t>(base_read(list, s, l)) + static_cast<uint32_t>(delta));
        list_set(unit_dataCtx(unit), list, s, l, sum, nullptr);
    }

    if (delta > 0)
        push_stat_gain(unit, s, delta);
}

void propagate_entries(void* list, void* parent, int32_t sign,
                       uint8_t dataCtx, EntryScope scope) {
    // An extended list hands up its full stats (its own plus its modifiers'), a plain one its base stats.
    const bool extended = is_extended(list);
    WideVec& entries = extended ? sl_full(list) : sl_base(list);
    void* source = extended ? sl_ownerUnit(list) : nullptr;
    for (int64_t i = 0; i < entries.count; ++i) {
        const uint64_t key = entries.data[i].key;
        void* row = g_ws.fn_ItemStatCostRow(dataCtx, stat_of(key));
        if (!row) continue;
        const bool dmg = is_damage_related(row);
        if (scope == EntryScope::DamageOnly && !dmg) continue;
        if (scope == EntryScope::NonDamageOnly && dmg) continue;
        const int32_t v = static_cast<int32_t>(
            static_cast<uint32_t>(entries.data[i].value) * static_cast<uint32_t>(sign));
        propagate_delta(parent, key, v, source, nullptr, dataCtx);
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
    if (g_ws.layoutBlocker || !list || !parent || !is_extended(parent)) return;
    detach_list(dataCtx, list);

    if (list == parent || is_ancestor(list, parent)) return;

    // The marker is only ever set, never cleared, and does not depend on the list being disabled or inactive.
    if (sl_flags(list) & g_ws.c_SlHasDamage)
        sl_set_flags(parent, sl_flags(parent) | g_ws.c_SlParentHasDamage);

    bool disabled = (sl_flags(list) & g_ws.c_SlDisabledOrRemoved) != 0;
    void*& head = disabled ? sl_secondMod(parent) : sl_firstMod(parent);

    sl_next(list) = head;
    sl_prev(list) = nullptr;
    if (head) sl_prev(head) = list;
    head = list;

    fld<void*>(list, g_ws.f_sl_parent) = parent;
    fld<void*>(list, g_ws.f_sl_unit) = unit;

    if (!disabled) {
        op_recompute_pass(OpCtx{dataCtx}, list);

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

// A list with no parent still leaves its sibling chain, drops its unit and runs the callback.
void detach_list(uint8_t dataCtx, void* list) {
    if (g_ws.layoutBlocker || !list) return;
    void* const parent = sl_parent(list);
    void* const nx = sl_next(list);
    void* const pv = sl_prev(list);

    if (parent) {
        if (is_extended(parent)) {
            if (sl_firstMod(parent) == list) sl_firstMod(parent) = nx;
            if (sl_secondMod(parent) == list) sl_secondMod(parent) = nx;
        }
        fld<void*>(list, g_ws.f_sl_parent) = nullptr;
    }
    if (pv) sl_next(pv) = nx;
    if (nx) sl_prev(nx) = pv;

    void* const u = sl_unit(list);
    fld<void*>(list, g_ws.f_sl_unit) = nullptr;
    sl_next(list) = nullptr;
    sl_prev(list) = nullptr;

    if (sl_flags(list) & g_ws.c_SlDisabledOrRemoved) return;
    op_recompute_pass(OpCtx{dataCtx}, list);

    if (parent) {
        // An inactive list's damage entries left the parent when it went inactive.
        const bool inactive = (sl_flags(list) & g_ws.c_SlInactive) != 0;
        propagate_entries(list, parent, -1, dataCtx,
                          inactive ? EntryScope::NonDamageOnly : EntryScope::All);
    }

    auto removeCb = fld<void(*)(uint8_t, void*, int32_t, void*)>(
        list, g_ws.f_sl_removeCb);
    if (u && removeCb) removeCb(dataCtx, u, sl_stateId(list), list);
}

} // namespace ws
