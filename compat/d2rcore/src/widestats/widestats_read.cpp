/*
 * widestats_read.cpp — §3: Read family (25 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace ws;

/* 1241 */ int32_t ReadWideListStat(uint8_t dataCtx, void* list,
                                   uint32_t statId, uint32_t layer) {
    return read_with_fmin(list, statId, layer, dataCtx, false);
}

/* 1242 */ int32_t ReadWideUnitBaseStat(void* u, uint32_t statId, uint32_t l) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), statId, l, unit_dataCtx(u), false);
}

/* 1243 */ int32_t ReadWideUnitStat(void* u, uint32_t statId, uint32_t l) {
    if (!u) return 0;
    int32_t v = read_with_fmin(unit_statList(u), statId, l, unit_dataCtx(u), true);
    static int n = 0;
    if (unit_type(u) == 0 && n < 60 && statId >= 19 && statId <= 25) {
        ++n;
        char b[160];
        std::snprintf(b, sizeof b, "DIAG 1243 type %d stat %u layer %u -> %d", unit_type(u), statId, l, v);
        if (g_ws.logError) g_ws.logError(b);
    }
    return v;
}

/* 1244 */ int32_t ReadWideItemEventStat(void* u, uint32_t statId, uint32_t l) {
    int32_t v = u ? read_with_fmin(unit_statList(u), statId, l, unit_dataCtx(u), true) : 0;
    static int n = 0;
    if (u && n < 60 && statId != 96 && statId != 154 && statId != 91) {
        ++n;
        char b[160];
        std::snprintf(b, sizeof b, "DIAG 1244 type %d stat %u layer %u -> %d", unit_type(u), statId, l, v);
        if (g_ws.logError) g_ws.logError(b);
    }
    return v;
}

/* 1245 */ WideEntry* FindWideUnitStat(void* u, uint32_t statId, uint32_t l) {
    if (!u || statId >= 32768) return nullptr;
    void* list = unit_statList(u);
    if (!list) return nullptr;
    uint8_t dc = unit_dataCtx(u);
    if (!g_ws.fn_ItemStatCostRow(dc, statId)) return nullptr;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    return arr.lookup(make_key(statId, l));
}

/* 1264 */ int32_t ReadWideStatEntry(uint8_t dataCtx, void* list,
                                    const WideEntry* e) {
    if (!list || !e) return 0;
    uint32_t s = stat_of(e->key);
    if (s >= 32768) return 0;
    if (!g_ws.fn_ItemStatCostRow(dataCtx, s)) return 0;
    return apply_fmin(list, s, e->value, dataCtx);
}

/* 1267 */ int32_t ReadWideMaxDurability(void* item) {
    if (!item) return 0;
    void* list = unit_statList(item);
    if (!list) return 0;
    uint8_t dc = unit_dataCtx(item);
    int32_t bv = read_with_fmin(list, 73, 0, dc, false);
    if (bv == 0) return 0;
    return read_with_fmin(list, 73, 0, dc, true);
}

/* 1268 */ int32_t ReadWideMaxLife(void* u) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), 7, 0, unit_dataCtx(u), true);
}

/* 1269 */ int32_t ReadWideMaxMana(void* u) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), 9, 0, unit_dataCtx(u), true);
}

/* 1270 */ int32_t ReadWideMaxStamina(void* u) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), 11, 0, unit_dataCtx(u), true);
}

/* 1271 */ int32_t ReadWideItemDefense(void* u) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), 31, 0, unit_dataCtx(u), true);
}

/* 1274 */ int32_t ReadWidePoisonStat(PoisonBucket* b, uint32_t statId) {
    if (!b || statId >= 65536) return -1;
    auto* e = b->entries.lookup(make_key(statId, 0));
    return e ? e->value : -1;
}

/* 1275 */ int32_t ReadWideUnitStatContribution(void* u, uint32_t statId,
                                               uint32_t l) {
    if (!u) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    uint8_t dc = unit_dataCtx(u);
    int32_t e = read_with_fmin(list, statId, l, dc, true);
    int32_t b = read_with_fmin(list, statId, l, dc, false);
    return e - b;
}

/* 1276 */ int32_t ReadWideUnitAlignment(void* u) {
    if (!u) return 0;
    if (unit_type(u) > g_ws.c_UnitTypeMonster) return 2;
    void* list = unit_statList(u);
    if (!list || !is_extended(list)) return 0;
    void* modList = g_ws.fn_FindStateList(u, 105);
    if (!modList) return 0;
    uint8_t dc = unit_dataCtx(u);
    int32_t v = eff_read(modList, 172, 0);
    return apply_fmin(modList, 172, v, dc);
}

/* 1277 */ int32_t ReadWideUnitStatCallback(void* /*unused*/, void* u,
                                           uint32_t statId) {
    return ReadWideUnitStat(u, statId, 0);
}

/* 1278 */ int32_t ReadWideMaximumWeaponDamage(void* u, int32_t twoHand) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), twoHand ? 24u : 22u, 0,
                          unit_dataCtx(u), true);
}

/* 1279 */ int32_t ReadWideMinimumWeaponDamage(void* u, int32_t twoHand) {
    if (!u) return 0;
    return read_with_fmin(unit_statList(u), twoHand ? 23u : 21u, 0,
                          unit_dataCtx(u), true);
}

/* 1280 */ int32_t ReadWideChannelingTick(uint8_t dataCtx, void* list) {
    if (!list) return 0;
    return read_with_fmin(list, 363, 0, dataCtx, true);
}

/* 1281 */ int32_t ReadWideEffectiveStatZero(uint8_t dataCtx, void* list,
                                            uint32_t statId) {
    return read_with_fmin(list, statId, 0, dataCtx, true);
}

/* 1282 */ int32_t ReadWideEffectiveStat(uint8_t dataCtx, void* list,
                                        uint32_t statId, uint32_t l) {
    return read_with_fmin(list, statId, l, dataCtx, true);
}

/* 1314 */ int32_t ReadWideMonsterTypeBonus(uint8_t dataCtx, void* u,
                                           uint32_t statId, int32_t monType) {
    if (!u || statId >= 32768) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    int32_t sum = 0;
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int64_t start = arr.find(lo);
    for (int64_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        if (g_ws.fn_MonsterTypeIsA(dataCtx, static_cast<int32_t>(l), monType))
            sum += arr.data[i].value;
    }
    return sum;
}

/* 1272 */ int32_t CopyWideBaseStats(void* list, WideEntry* out, int32_t max) {
    if (!list || !out || max <= 0) return 0;
    WideVec& base = sl_base(list);
    int32_t n = base.count < max ? static_cast<int32_t>(base.count) : max;
    if (n > 0) std::memcpy(out, base.data, static_cast<size_t>(n) * sizeof(WideEntry));
    return n;
}

/* 1273 */ int32_t CopyWideListStat(void* list, uint32_t statId,
                                   WideEntry* out, int32_t max) {
    if (!list || !out || max <= 0) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int64_t start = arr.find(lo);
    int32_t n = 0;
    for (int64_t i = start; i < arr.count && arr.data[i].key < hi && n < max; ++i)
        out[n++] = arr.data[i];
    return n;
}

/* 1302 */ void VisitWideStatTableValue(void* /*ctx*/, const WideEntry* e) {
    if (!e) return;
    uint32_t s = stat_of(e->key);
    uint32_t l = layer_of(e->key);
    if (s >= 32768) return;
    void* row = g_ws.fn_ItemStatCostRow(0, s);
    if (!row) return;
    const char* name = cfld<const char*>(row, g_ws.f_isc_name);
    if (!name) return;
    if (!g_ws.fn_UiTextFilter(name)) return;
    int32_t shift = cfld<uint8_t>(row, g_ws.f_isc_valShift);
    int32_t raw = e->value >> shift;
    char buf[256];
    if (l == 0) {
        if (is_signed_stat(row))
            std::snprintf(buf, sizeof(buf), "%s %d", name, raw);
        else
            std::snprintf(buf, sizeof(buf), "%s %u", name, static_cast<uint32_t>(raw));
    } else {
        if (is_signed_stat(row))
            std::snprintf(buf, sizeof(buf), "%s (%u) %d", name, l, raw);
        else
            std::snprintf(buf, sizeof(buf), "%s (%u) %u", name, l,
                          static_cast<uint32_t>(raw));
    }
    g_ws.fn_UiTextOut(buf);
}

struct ContribEntry {
    int32_t stateId;
    int32_t value;
};

/* 1356 */ void AppendWideUnitStatContributions(void* u, uint32_t statId,
                                               void* outVec) {
    if (!u || !outVec) return;
    void* list = unit_statList(u);
    if (!list) return;
    auto& vec = *static_cast<std::vector<ContribEntry>*>(outVec);
    void* mod = sl_firstMod(list);
    while (mod) {
        int32_t v = base_read(mod, statId, 0);
        if (v != 0) {
            vec.push_back({sl_stateId(mod), v});
        }
        mod = sl_next(mod);
    }
    mod = sl_secondMod(list);
    while (mod) {
        int32_t v = base_read(mod, statId, 0);
        if (v != 0) {
            vec.push_back({sl_stateId(mod), v});
        }
        mod = sl_next(mod);
    }
}

void ws_register_read(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1241, "ReadWideListStat", reinterpret_cast<void(*)(void)>(ReadWideListStat)},
        {1242, "ReadWideUnitBaseStat", reinterpret_cast<void(*)(void)>(ReadWideUnitBaseStat)},
        {1243, "ReadWideUnitStat", reinterpret_cast<void(*)(void)>(ReadWideUnitStat)},
        {1244, "ReadWideItemEventStat", reinterpret_cast<void(*)(void)>(ReadWideItemEventStat)},
        {1245, "FindWideUnitStat", reinterpret_cast<void(*)(void)>(FindWideUnitStat)},
        {1264, "ReadWideStatEntry", reinterpret_cast<void(*)(void)>(ReadWideStatEntry)},
        {1267, "ReadWideMaxDurability", reinterpret_cast<void(*)(void)>(ReadWideMaxDurability)},
        {1268, "ReadWideMaxLife", reinterpret_cast<void(*)(void)>(ReadWideMaxLife)},
        {1269, "ReadWideMaxMana", reinterpret_cast<void(*)(void)>(ReadWideMaxMana)},
        {1270, "ReadWideMaxStamina", reinterpret_cast<void(*)(void)>(ReadWideMaxStamina)},
        {1271, "ReadWideItemDefense", reinterpret_cast<void(*)(void)>(ReadWideItemDefense)},
        {1272, "CopyWideBaseStats", reinterpret_cast<void(*)(void)>(CopyWideBaseStats)},
        {1273, "CopyWideListStat", reinterpret_cast<void(*)(void)>(CopyWideListStat)},
        {1274, "ReadWidePoisonStat", reinterpret_cast<void(*)(void)>(ReadWidePoisonStat)},
        {1275, "ReadWideUnitStatContribution", reinterpret_cast<void(*)(void)>(ReadWideUnitStatContribution)},
        {1276, "ReadWideUnitAlignment", reinterpret_cast<void(*)(void)>(ReadWideUnitAlignment)},
        {1277, "ReadWideUnitStatCallback", reinterpret_cast<void(*)(void)>(ReadWideUnitStatCallback)},
        {1278, "ReadWideMaximumWeaponDamage", reinterpret_cast<void(*)(void)>(ReadWideMaximumWeaponDamage)},
        {1279, "ReadWideMinimumWeaponDamage", reinterpret_cast<void(*)(void)>(ReadWideMinimumWeaponDamage)},
        {1280, "ReadWideChannelingTick", reinterpret_cast<void(*)(void)>(ReadWideChannelingTick)},
        {1281, "ReadWideEffectiveStatZero", reinterpret_cast<void(*)(void)>(ReadWideEffectiveStatZero)},
        {1282, "ReadWideEffectiveStat", reinterpret_cast<void(*)(void)>(ReadWideEffectiveStat)},
        {1302, "VisitWideStatTableValue", reinterpret_cast<void(*)(void)>(VisitWideStatTableValue)},
        {1314, "ReadWideMonsterTypeBonus", reinterpret_cast<void(*)(void)>(ReadWideMonsterTypeBonus)},
        {1356, "AppendWideUnitStatContributions", reinterpret_cast<void(*)(void)>(AppendWideUnitStatContributions)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
