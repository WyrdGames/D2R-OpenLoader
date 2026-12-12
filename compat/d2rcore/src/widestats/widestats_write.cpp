/*
 * widestats_write.cpp — §4: Write / list family (22 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <cstdint>
#include <vector>

using namespace ws;

/* 1246 */ static bool SetWideListStat(uint8_t dc, void* list, uint32_t s,
                                      int32_t value, uint32_t l) {
    if (s >= 32768 || !list) return false;
    return list_set(dc, list, s, l, value, nullptr);
}

/* 1247 */ static void SetWideListStatFromSource(uint8_t dc, void* list,
                                                uint32_t s, int32_t value,
                                                uint32_t l, void* source) {
    if (s >= 32768 || !list) return;
    list_set(dc, list, s, l, value, source);
}

/* 1248 */ static void AddWideListStat(uint8_t dc, void* list, uint32_t s,
                                      int32_t delta, uint32_t l) {
    if (s >= 32768 || !list || delta == 0) return;
    if (delta < 0 && is_extended(list) &&
        g_ws.fn_BlockStatDecrease(s, static_cast<int32_t>(sl_ownerType(list))))
        return;
    int32_t old = base_read(list, s, l);
    list_set(dc, list, s, l, old + delta, nullptr);
}

/* 1249 */ static bool SetWideUnitStat(void* u, uint32_t s, int32_t value,
                                      uint32_t l) {
    return unit_set(u, s, l, value);
}

/* 1250 */ static void AddWideUnitStat(void* u, uint32_t s, int32_t delta,
                                      uint32_t l) {
    unit_add(u, s, l, delta);
}

/* 1251 */ static void ClearWideListStats(uint8_t dc, void* list) {
    if (!list) return;
    WideVec& base = sl_base(list);
    while (base.count > 0) {
        uint32_t s = stat_of(base.data[0].key);
        uint32_t l = layer_of(base.data[0].key);
        list_set(dc, list, s, l, 0, nullptr);
    }
}

/* 1252 */ static void ClearWideTrackedStats(void* u) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list) return;
    uint32_t fl = sl_flags(list);
    fl &= ~g_ws.c_SlTracked;
    sl_set_flags(list, fl);
    if (!is_extended(list)) return;
    uint8_t dc = unit_dataCtx(u);
    void* mod = sl_firstMod(list);
    while (mod) {
        if (sl_flags(mod) & g_ws.c_SlTrackedMarker) {
            WideVec& base = sl_base(mod);
            while (base.count > 0) {
                uint32_t s = stat_of(base.data[0].key);
                uint32_t l = layer_of(base.data[0].key);
                list_set(dc, mod, s, l, 0, nullptr);
            }
            return;
        }
        mod = sl_next(mod);
    }
}

/* 1253 */ static void ClampWideUnitResources(void* u) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list) return;
    uint8_t dc = unit_dataCtx(u);
    static const uint32_t pairs[][2] = {{10, 11}, {8, 9}, {6, 7}};
    for (auto& p : pairs) {
        int32_t cur = read_with_fmin(list, p[0], 0, dc, true);
        int32_t mx  = read_with_fmin(list, p[1], 0, dc, true);
        if (mx - cur < 0) unit_add(u, p[0], 0, mx - cur);
    }
}

/* 1254 */ static void AttachWideStatList(void* parent, void* list,
                                         int32_t active) {
    if (!parent || !list) return;
    void* plist = unit_statList(parent);
    if (!plist) return;
    uint8_t dc = unit_dataCtx(parent);
    attach_list(list, plist, parent, active != 0, dc);
}

/* 1255 */ static void DetachWideStatList(uint8_t dc, void* list) {
    detach_list(dc, list);
}

/* 1256 */ static bool SuppressWideStateStats(void* u, int32_t stateId,
                                             int32_t suppress) {
    if (!u) return false;
    void* mod = g_ws.fn_FindStateList(u, stateId);
    if (!mod) return false;
    bool cur = (sl_flags(mod) & g_ws.c_SlDisabledOrRemoved) != 0;
    if (cur == (suppress != 0)) return false;
    uint8_t dc = unit_dataCtx(u);
    detach_list(dc, mod);
    uint32_t fl = sl_flags(mod);
    if (suppress) fl |= g_ws.c_SlDisabledOrRemoved;
    else fl &= ~g_ws.c_SlDisabledOrRemoved;
    sl_set_flags(mod, fl);
    attach_list(mod, unit_statList(u), u, true, dc);
    return true;
}

// §4.1: a list under the parent's list flips its inactive bit and moves only its damage-related entries.
static bool toggle_damage_stats(void* clist, void* plist, bool active, uint8_t dc) {
    const bool inactive = (sl_flags(clist) & g_ws.c_SlInactive) != 0;
    if (inactive != active) return false;
    uint32_t fl = sl_flags(clist);
    fl = active ? (fl & ~g_ws.c_SlInactive) : (fl | g_ws.c_SlInactive);
    sl_set_flags(clist, fl);
    propagate_entries(clist, plist, active ? 1 : -1, dc, EntryScope::DamageOnly);
    return true;
}

/* 1257 */ static void AttachWideUnitStats(void* parent, void* child,
                                          int32_t active) {
    if (!parent || !child) return;
    void* clist = unit_statList(child);
    if (!clist) return;
    uint8_t dc = unit_dataCtx(parent);

    // An item in a weapon-swap slot (the last two equipped body locations) is detached even without a parent list.
    if (unit_type(child) == g_ws.c_UnitTypeItem) {
        auto bloc = static_cast<uint8_t>(g_ws.fn_ItemBodyLocation(child));
        auto past_end = static_cast<uint8_t>(bloc - static_cast<uint8_t>(g_ws.c_EquippedBodyLocCount));
        if (past_end >= 0xFE) {
            detach_list(dc, clist);
            return;
        }
    }

    void* plist = unit_statList(parent);
    if (sl_unit(clist) == parent) {
        if (plist) toggle_damage_stats(clist, plist, active != 0, dc);
        return;
    }

    // The list's unit is set even when there is no parent list to attach to.
    if (plist) attach_list(clist, plist, parent, active != 0, dc);
    fld<void*>(clist, g_ws.f_sl_unit) = parent;
}

static void remove_modifier(uint8_t dc, void* mod) {
    detach_list(dc, mod);
    sl_set_flags(mod, sl_flags(mod) | g_ws.c_SlDisabledOrRemoved);
    g_ws.fn_FreeStatList(dc, mod);
}

/* 1258 */ static void RemoveWideDeathStats(void* u) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list || !is_extended(list)) return;
    uint8_t dc = unit_dataCtx(u);

restart:
    void* mod = sl_firstMod(list);
    while (mod) {
        void* nxt = sl_next(mod);
        uint32_t fl = sl_flags(mod);
        bool isItemOwned =
            sl_ownerType(mod) == static_cast<uint32_t>(g_ws.c_UnitTypeItem);
        bool hasDeathKeep = (fl & g_ws.c_SlDeathKeep) != 0;
        bool ext = is_extended(mod);
        int32_t stId = sl_stateId(mod);
        bool persists = g_ws.fn_StatePersistsOnDeath(u, stId) != 0;
        if (!isItemOwned && !hasDeathKeep && !ext && !persists) {
            remove_modifier(dc, mod);
            goto restart;
        }
        mod = nxt;
    }
}

/* 1259 */ static void ExpireWideUnitStats(void* u, int32_t frame,
                                          float elapsed) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list) return;
    uint8_t dc = unit_dataCtx(u);

    /* The successor is captured before a removal, so every modifier is
     * visited (and its remaining time decremented) exactly once. */
    void* mod = sl_firstMod(list);
    while (mod) {
        void* nxt = sl_next(mod);
        uint32_t fl = sl_flags(mod);
        bool remove = false;
        if (frame == 0) {
            if (fl & g_ws.c_SlTimed) {
                float& rt = sl_remainTime(mod);
                rt -= elapsed;
                if (rt <= 0.0f && !is_extended(mod)) {
                    remove = true;
                    if (fl & g_ws.c_SlCallbackExpire) {
                        auto cb = fld<int32_t(*)(void*, int32_t, void*)>(
                            mod, g_ws.f_sl_expireCb);
                        remove = cb && cb(sl_unit(mod), sl_stateId(mod), mod) != 0;
                    }
                }
            }
        } else if (sl_remainTime(mod) <= static_cast<float>(frame) && !is_extended(mod)) {
            auto cb = fld<int32_t(*)(void*, int32_t, void*)>(mod, g_ws.f_sl_expireCb);
            if ((fl & g_ws.c_SlCallbackExpire) && cb && sl_unit(mod))
                remove = cb(sl_unit(mod), sl_stateId(mod), mod) != 0;
            else
                remove = (fl & g_ws.c_SlTimed) != 0;
        }
        if (remove) remove_modifier(dc, mod);
        mod = nxt;
    }
}

/* 1260 */ static void VisitWideUnitStats(void* u, void* visitor) {
    if (!u || !visitor) return;
    auto tag = *static_cast<const uintptr_t*>(visitor);
    void* obj = (tag & 1u) ? reinterpret_cast<void*>(tag & ~uintptr_t{1}) : visitor;
    if (!obj) return;
    void** vtable = *static_cast<void***>(obj);
    if (!vtable) return;
    void* list = unit_statList(u);
    if (list) {
        auto visit = reinterpret_cast<void (*)(void*, const WideEntry*)>(vtable[1]);
        WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
        for (int64_t i = 0; i < arr.count; ++i)
            visit(obj, &arr.data[i]);
    }
    auto release = reinterpret_cast<void (*)(void*, int32_t)>(vtable[0]);
    release(obj, 0);
}

// Keys of the list's effective array (full when extended, else base) whose row recomputes on change.
static std::vector<uint64_t> recompute_keys(const OpCtx& ctx, void* list) {
    const WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    std::vector<uint64_t> keys;
    for (int64_t i = 0; i < arr.count; ++i) {
        const uint64_t k = arr.data[i].key;
        void* row = g_ws.fn_ItemStatCostRow(ctx.dataCtx, stat_of(k));
        if (row && isc_recompute_on_change(row)) keys.push_back(k);
    }
    return keys;
}

// Folds the list's recompute keys into its extended target, skipping keys the target already has.
/* 1261 */ static void RefreshWideTimeStats(void* u, void* list) {
    if (!u || !list) return;
    void* target = is_extended(list) ? list : sl_parent(list);
    if (!target || !is_extended(target)) return;
    const OpCtx ctx{unit_dataCtx(u)};
    for (const uint64_t k : recompute_keys(ctx, list)) {
        void* row = g_ws.fn_ItemStatCostRow(ctx.dataCtx, stat_of(k));
        if (!row) continue;
        if (!isc_has_op_source(row) && !isc_has_op_inputs(row)) continue;
        if (isc_op_stat(row, 0) == kIscNoStat) continue;
        if (sl_full(target).lookup(k)) continue;
        const int32_t agg = op_aggregate(ctx, target, k);
        write_full_entry(target, stat_of(k), layer_of(k), agg, row, nullptr, ctx.dataCtx);
    }
}

// Argument 2 is a unit whose list is the source; each by-time stat in its full array is aggregated and written, not recomputed.
/* 1262 */ static void RefreshWideTimeDependencies(void* owner, void* sourceUnit) {
    if (!owner || !sourceUnit) return;
    void* src = unit_statList(sourceUnit);
    if (!src) return;
    if (static_cast<uint32_t>(unit_type(owner)) > static_cast<uint32_t>(g_ws.c_UnitTypeMonster)) return;
    void* oList = unit_statList(owner);
    if (!oList || !is_extended(src)) return;
    WideVec& full = sl_full(src);
    const OpCtx ctx{unit_dataCtx(owner)};
    // Count and data are re-read each step: the owner's list may be the source's.
    for (int64_t i = 0; i < full.count; ++i) {
        void* row = g_ws.fn_ItemStatCostRow(ctx.dataCtx, stat_of(full.data[i].key));
        if (!row || (isc_op(row) & 0xfe) != 6) continue;
        for (int32_t j = 0; j < kIscOpStatCount; ++j) {
            const uint16_t t = isc_op_stat(row, j);
            if (t == kIscNoStat) break;
            void* tRow = g_ws.fn_ItemStatCostRow(ctx.dataCtx, t);
            if (!tRow) continue;
            const int32_t agg = op_aggregate(ctx, oList, make_key(t, 0));
            write_full_entry(oList, t, 0, agg, tRow, owner, ctx.dataCtx);
        }
    }
}

/* 1263 */ static void AddWideListStats(uint8_t dc, void* dst, void* src) {
    if (!dst || !src) return;
    WideVec& base = sl_base(src);
    for (int64_t i = 0; i < base.count; ++i) {
        if (base.data[i].value == 0) continue;
        uint32_t s = stat_of(base.data[i].key);
        uint32_t l = layer_of(base.data[i].key);
        AddWideListStat(dc, dst, s, base.data[i].value, l);
    }
}

/* 1265 */ static void VisitWideQueuedStat(void* u, void* ctx, uint32_t statId,
                                           void (*cb)(void*, uint32_t, int32_t, void*, int32_t)) {
    if (!u || !cb) return;
    void* list = unit_statList(u);
    if (!list) return;
    uint64_t key = make_key(statId, 0);
    if (!sl_changed(list).contains(key)) return;
    int32_t v = base_read(list, statId, 0);
    auto* e = sl_base(list).lookup(key);
    if (!e) return;
    cb(u, statId, v, ctx, 0);
}

/* 1266 */ static void VisitWideChangedStats(void* u, void* ctx,
                                            void (*cb)(void*, uint32_t, int32_t, void*, int32_t)) {
    if (!u || !cb) return;
    void* list = unit_statList(u);
    if (!list) return;
    KeySet& changed = sl_changed(list);
    for (int64_t i = 0; i < changed.count; ++i) {
        uint32_t s = stat_of(changed.keys[i]);
        int32_t v = base_read(list, s, 0);
        cb(u, s, v, ctx, 0);
    }
}

// 1283/1284: a list whose unit is `u` toggles when the unit's list is extended; any other list takes the 1257 path.
static bool set_unit_damage_stats(void* u, void* child, bool active) {
    if (!u || !child) return false;
    void* clist = unit_statList(child);
    if (!clist) return false;
    if (sl_unit(clist) != u) {
        AttachWideUnitStats(u, child, active);
        return false;
    }
    void* plist = unit_statList(u);
    if (!plist || !is_extended(plist)) return false;
    return toggle_damage_stats(clist, plist, active, unit_dataCtx(u));
}

/* 1283 */ static bool PublishWideUnitDamageStats(void* u, void* child) {
    return set_unit_damage_stats(u, child, true);
}

/* 1284 */ static bool UnpublishWideUnitDamageStats(void* u, void* child) {
    return set_unit_damage_stats(u, child, false);
}

void ws_register_write(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1246, "SetWideListStat", reinterpret_cast<void(*)(void)>(SetWideListStat)},
        {1247, "SetWideListStatFromSource", reinterpret_cast<void(*)(void)>(SetWideListStatFromSource)},
        {1248, "AddWideListStat", reinterpret_cast<void(*)(void)>(AddWideListStat)},
        {1249, "SetWideUnitStat", reinterpret_cast<void(*)(void)>(SetWideUnitStat)},
        {1250, "AddWideUnitStat", reinterpret_cast<void(*)(void)>(AddWideUnitStat)},
        {1251, "ClearWideListStats", reinterpret_cast<void(*)(void)>(ClearWideListStats)},
        {1252, "ClearWideTrackedStats", reinterpret_cast<void(*)(void)>(ClearWideTrackedStats)},
        {1253, "ClampWideUnitResources", reinterpret_cast<void(*)(void)>(ClampWideUnitResources)},
        {1254, "AttachWideStatList", reinterpret_cast<void(*)(void)>(AttachWideStatList)},
        {1255, "DetachWideStatList", reinterpret_cast<void(*)(void)>(DetachWideStatList)},
        {1256, "SuppressWideStateStats", reinterpret_cast<void(*)(void)>(SuppressWideStateStats)},
        {1257, "AttachWideUnitStats", reinterpret_cast<void(*)(void)>(AttachWideUnitStats)},
        {1258, "RemoveWideDeathStats", reinterpret_cast<void(*)(void)>(RemoveWideDeathStats)},
        {1259, "ExpireWideUnitStats", reinterpret_cast<void(*)(void)>(ExpireWideUnitStats)},
        {1260, "VisitWideUnitStats", reinterpret_cast<void(*)(void)>(VisitWideUnitStats)},
        {1261, "RefreshWideTimeStats", reinterpret_cast<void(*)(void)>(RefreshWideTimeStats)},
        {1262, "RefreshWideTimeDependencies", reinterpret_cast<void(*)(void)>(RefreshWideTimeDependencies)},
        {1263, "AddWideListStats", reinterpret_cast<void(*)(void)>(AddWideListStats)},
        {1265, "VisitWideQueuedStat", reinterpret_cast<void(*)(void)>(VisitWideQueuedStat)},
        {1266, "VisitWideChangedStats", reinterpret_cast<void(*)(void)>(VisitWideChangedStats)},
        {1283, "PublishWideUnitDamageStats", reinterpret_cast<void(*)(void)>(PublishWideUnitDamageStats)},
        {1284, "UnpublishWideUnitDamageStats", reinterpret_cast<void(*)(void)>(UnpublishWideUnitDamageStats)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
