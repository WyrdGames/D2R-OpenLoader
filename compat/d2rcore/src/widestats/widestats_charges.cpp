/*
 * widestats_charges.cpp — §9: Charges and item properties (11 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <algorithm>
#include <cstdint>
#include <cstring>

using namespace ws;

struct ChargeResult {
    int32_t value;
    void*   list;
};

static bool valid_charge_split(uint8_t dc) {
    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);
    return shift >= 1 && shift <= 8 && mask == ((1 << shift) - 1);
}

static ChargeResult find_charges(void* item, uint32_t skillId, uint32_t level,
                                 uint8_t dc) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return {0, nullptr};
    void* list = unit_statList(item);
    if (!list || !is_extended(list)) return {0, nullptr};

    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);
    uint32_t layer = (skillId << shift) | (level & static_cast<uint32_t>(mask));
    uint64_t key = make_key(204, layer);

    void* mod = sl_firstMod(list);
    while (mod) {
        if (sl_flags(mod) & SL_CHARGE_HOLDER) {
            auto* e = sl_base(mod).lookup(key);
            if (e) {
                int32_t v = apply_fmin(mod, 204, e->value, dc);
                if (v != 0) return {v, mod};
            }
        }
        mod = sl_next(mod);
    }
    mod = sl_secondMod(list);
    while (mod) {
        if (sl_flags(mod) & SL_CHARGE_HOLDER) {
            auto* e = sl_base(mod).lookup(key);
            if (e) {
                int32_t v = apply_fmin(mod, 204, e->value, dc);
                if (v != 0) return {v, mod};
            }
        }
        mod = sl_next(mod);
    }
    return {0, nullptr};
}

/* 1320 */ static void ReadWideItemProperties(void* item, void* list, void* r,
                                              uint32_t version) {
    (void)item; (void)list; (void)r; (void)version;
}

/* 1321 */ static int32_t AssignWideChargedProperty(uint8_t dc, void* /*u1*/,
                                                   void* host, void* item,
                                                   const void* p, int32_t /*u2*/,
                                                   int16_t statId, int32_t /*u3*/,
                                                   int32_t /*u4*/, int32_t stateId,
                                                   uint32_t listFlags) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    if (!p) return 0;
    if (!valid_charge_split(dc)) return 0;

    int32_t skillId = cfld<int32_t>(p, g_ws.f_prop_param);
    if (skillId < 0 || skillId >= 32768) return 0;
    void* srow = g_ws.fn_SkillRow(dc, skillId);
    if (!srow) return 0;

    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);

    int32_t lev = cfld<int32_t>(p, g_ws.f_prop_max);
    if (lev <= 0) {
        int32_t reqLvl = g_ws.fn_SkillReqLevel(dc, srow);
        int32_t ilvl = g_ws.fn_ItemLevel(item);
        int32_t d = ilvl - reqLvl;
        if (lev == 0) {
            int32_t cap = g_ws.fn_SkillMaxLevel(dc, srow);
            if (cap <= 0) cap = 20;
            lev = d <= -4 ? 1 : std::min(d / 4 + 1, cap);
        } else {
            int32_t span = 99 - reqLvl;
            if (span < 2) span = 1;
            int32_t step = span / (-lev);
            if (step < 1) step = 1;
            lev = std::max(d / step, 1);
        }
    }

    int32_t maxCharges = cfld<int32_t>(p, g_ws.f_prop_min);
    if (maxCharges == 0)
        maxCharges = 5;
    else if (maxCharges < 0)
        maxCharges = (-lev * maxCharges / 8) - maxCharges;
    maxCharges = std::clamp(maxCharges, 1, 255);

    uint32_t r = g_ws.fn_AdvanceItemSeed(item);
    if (!host) host = item;

    void* chargeList = g_ws.fn_FindStateListFlagged(host, stateId, listFlags);
    if (!chargeList) {
        chargeList = g_ws.fn_CreateStatList(listFlags, 0,
                                             g_ws.c_UnitTypeItem, unit_id(host));
        if (!chargeList) return 0;
        fld<int32_t>(chargeList, g_ws.f_sl_stateId) = stateId;
        attach_list(chargeList, unit_statList(host), host, true, dc);
    }

    int32_t current = static_cast<int32_t>(r % static_cast<uint32_t>(maxCharges - maxCharges / 8))
                      + maxCharges / 8 + 1;
    if (current > maxCharges) current = maxCharges;
    int32_t value = (maxCharges << 8) + current;
    uint32_t layer = (static_cast<uint32_t>(skillId) << shift) |
                     (static_cast<uint32_t>(lev) & static_cast<uint32_t>(mask));
    list_set(dc, chargeList, 204, layer, value, nullptr);
    return maxCharges;
}

/* 1322 */ static int32_t AssignWideChargedPropertyDirect(uint8_t dc, void* u1,
                                                         void* host, void* item,
                                                         const void* p,
                                                         int32_t statId,
                                                         int32_t /*u2*/,
                                                         int32_t stateId,
                                                         uint32_t listFlags) {
    return AssignWideChargedProperty(dc, u1, host, item, p, 0,
                                    static_cast<int16_t>(statId), 0, 0,
                                    stateId, listFlags) > 0 ? 1 : 0;
}

/* 1323 */ static int32_t SetWideItemCharges(void* item, uint32_t skillId,
                                            uint32_t level, int32_t current) {
    if (!item || skillId > 32767 || unit_type(item) != g_ws.c_UnitTypeItem)
        return 0;
    uint8_t dc = unit_dataCtx(item);
    if (!valid_charge_split(dc)) return 0;

    auto cr = find_charges(item, skillId, level, dc);
    if (cr.value == 0) return 0;
    int32_t mx = (cr.value >> 8) & 255;
    if (mx < 1 || mx > 255) return 0;
    current = std::clamp(current, 0, mx);
    int32_t nv = (cr.value & ~255) + current;
    if (nv == 0) return 0;

    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);
    uint32_t layer = (skillId << shift) | (level & static_cast<uint32_t>(mask));
    list_set(dc, cr.list, 204, layer, nv, item);
    return 1;
}

/* 1324 */ static int32_t FindWideItemCharges(void* item, uint32_t skillId,
                                             uint32_t level, uint32_t* outCur,
                                             void** outList) {
    if (outCur) *outCur = 0;
    if (outList) *outList = nullptr;
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    if (level < 1 || level > 63 || skillId > 32767) return 0;
    uint8_t dc = unit_dataCtx(item);
    if (!valid_charge_split(dc)) return 0;
    void* srow = g_ws.fn_SkillRow(dc, static_cast<int32_t>(skillId));
    if (!srow) return 0;

    auto cr = find_charges(item, skillId, level, dc);
    if (cr.value == 0) return 0;
    if (outCur) *outCur = static_cast<uint32_t>(cr.value & 255);
    if (outList) *outList = cr.list;
    return 1;
}

/* 1326 */ static int32_t HasWideItemCharges(void* item, int32_t* outAllFull) {
    if (outAllFull) *outAllFull = 1;
    if (!item) return 0;
    void* list = unit_statList(item);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    int32_t start = arr.find(lo);
    bool any = false;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        any = true;
        int32_t v = arr.data[i].value;
        int32_t cur = v & 255;
        int32_t mx = (v >> 8) & 255;
        if (cur < mx && outAllFull) *outAllFull = 0;
    }
    return any ? 1 : 0;
}

/* 1327 */ static int32_t AssignWideTriggeredProperty(uint8_t dc, void* /*u1*/,
                                                     void* host, void* item,
                                                     const void* p,
                                                     int32_t setMode,
                                                     int16_t statId,
                                                     int32_t /*u3*/,
                                                     int32_t /*u4*/,
                                                     int32_t stateId,
                                                     uint32_t listFlags) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    if (!p) return 0;
    if (!valid_charge_split(dc)) return 0;

    int32_t skillId = cfld<int32_t>(p, g_ws.f_prop_param);
    if (skillId < 0 || skillId >= 32768) return 0;
    void* srow = g_ws.fn_SkillRow(dc, skillId);
    if (!srow) return 0;

    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);

    int32_t tlev = cfld<int32_t>(p, g_ws.f_prop_max);
    if (tlev <= 0) {
        int32_t reqLvl = g_ws.fn_SkillReqLevel(dc, srow);
        int32_t ilvl = g_ws.fn_ItemLevel(item);
        int32_t d = ilvl - reqLvl;
        if (tlev == 0) {
            int32_t cap = g_ws.fn_SkillMaxLevel(dc, srow);
            if (cap <= 0) cap = 20;
            tlev = d <= -4 ? 1 : std::min(d / 4 + 1, cap);
        } else {
            int32_t span = 99 - reqLvl;
            if (span < 2) span = 1;
            int32_t step = span / (-tlev);
            if (step < 1) step = 1;
            tlev = std::max(d / step, 1);
        }
    }

    int32_t chance = cfld<int32_t>(p, g_ws.f_prop_min);
    if (chance <= 0) chance = 5;

    void* row = g_ws.fn_ItemStatCostRow(dc, static_cast<uint32_t>(statId));
    if (!row) return 0;
    int32_t vs = cfld<int32_t>(row, g_ws.f_isc_valShift);
    int32_t value = chance << vs;

    uint32_t layer = (static_cast<uint32_t>(skillId) << shift) |
                     (static_cast<uint32_t>(tlev) & static_cast<uint32_t>(mask));

    if (!host) host = item;
    void* chargeList = g_ws.fn_FindStateListFlagged(host, stateId, listFlags);
    if (!chargeList) {
        chargeList = g_ws.fn_CreateStatList(listFlags, 0,
                                             g_ws.c_UnitTypeItem, unit_id(host));
        if (!chargeList) return 0;
        fld<int32_t>(chargeList, g_ws.f_sl_stateId) = stateId;
        attach_list(chargeList, unit_statList(host), host, true, dc);
    }

    if (setMode == 0) {
        int32_t old = base_read(chargeList, static_cast<uint32_t>(statId), layer);
        list_set(dc, chargeList, static_cast<uint32_t>(statId), layer,
                 old + value, nullptr);
        if (statId == 58) {
            int32_t v326 = base_read(chargeList, 326, 0);
            list_set(dc, chargeList, 326, 0, v326 == 0 ? 1 : v326 + 1, nullptr);
        }
    } else {
        list_set(dc, chargeList, static_cast<uint32_t>(statId), layer, value, nullptr);
        if (statId == 58) {
            int32_t v326 = read_with_fmin(chargeList, 326, 0, dc, true);
            if (v326 <= 0)
                list_set(dc, chargeList, 326, 0, 1, nullptr);
        }
    }

    return chance;
}

/* 1328 */ static int32_t ConsumeWideSkillResource(void* g, void* u,
                                                   int32_t skillId, int32_t level) {
    if (!g || !u) return 0;
    uint8_t dc = fld<uint8_t>(g, g_ws.f_game_dataCtx);

    if (unit_type(u) == g_ws.c_UnitTypePlayer) {
        void* sk = g_ws.fn_UnitUsedSkill(u);
        if (sk && g_ws.fn_SkillId(sk) == skillId) {
            int32_t guid = g_ws.fn_SkillOwnerItemId(sk);
            if (guid != -1) {
                void* item = g_ws.fn_FindServerUnit(g, g_ws.c_UnitTypeItem,
                                                    static_cast<uint32_t>(guid));
                if (!item) return 0;
                int32_t lvl = fld<int32_t>(sk, g_ws.f_skill_baseLevel);
                int32_t cap = g_ws.fn_MaxSkillLevel(dc, 0);
                lvl = std::clamp(lvl, 0, cap);

                auto cr = find_charges(item, static_cast<uint32_t>(skillId),
                                       static_cast<uint32_t>(lvl), dc);
                if (cr.value == 0) return 0;
                int32_t cur = cr.value & 255;
                if (cur < 1) return 0;
                int32_t mx = (cr.value >> 8) & 255;
                if (mx < 1 || mx > 255) return 0;
                int32_t newCur = std::clamp(cur - 1, 0, mx);
                int32_t nv = (cr.value & ~255) + newCur;
                if (nv == 0) return 0;

                int32_t shift = g_ws.fn_ChargeLayerShift(dc);
                int32_t mask = g_ws.fn_ChargeLayerMask(dc);
                uint32_t layer = (static_cast<uint32_t>(skillId) << shift) |
                                 (static_cast<uint32_t>(lvl) & static_cast<uint32_t>(mask));
                list_set(dc, cr.list, 204, layer, nv, item);
                return 1;
            }
        }
    }

    int32_t cost = g_ws.fn_SkillManaCost(dc, skillId, level);
    if (cost < 1) return 0;
    if (unit_type(u) != g_ws.c_UnitTypePlayer) return 1;

    void* list = unit_statList(u);
    if (!list) return 0;

    if (g_ws.fn_UnitHasState(u, g_ws.c_StateLifeForMana)) {
        int32_t life = read_with_fmin(list, 6, 0, dc, true);
        if (cost <= life) {
            unit_add(u, 6, 0, -cost);
            return 1;
        }
        return 0;
    }

    int32_t mana = read_with_fmin(list, 8, 0, dc, true);
    if (mana < cost) return 0;
    if (!g_ws.var_FreeSkillCost || !*g_ws.var_FreeSkillCost)
        unit_add(u, 8, 0, -cost);
    return 1;
}

/* 1329 */ static void ClearWideDepletedItemSkill(void* u) {
    if (!u) return;
    void* sk = g_ws.fn_UnitUsedSkill(u);
    if (!sk) return;
    uint32_t flags = g_ws.fn_SkillFlags(sk);
    if (!(flags & g_ws.c_SkillChargePending)) return;
    int32_t guid = g_ws.fn_SkillOwnerItemId(sk);
    if (guid == -1) return;
    uint8_t dc = unit_dataCtx(u);
    int32_t skillId = g_ws.fn_SkillId(sk);
    int32_t lvl = fld<int32_t>(sk, g_ws.f_skill_baseLevel);
    int32_t cap = g_ws.fn_MaxSkillLevel(dc, 0);
    lvl = std::clamp(lvl, 0, cap);

    void* game = g_ws.fn_UnitGame(u);
    if (!game) return;
    void* item = g_ws.fn_FindServerUnit(game, g_ws.c_UnitTypeItem,
                                        static_cast<uint32_t>(guid));
    uint32_t cur = 0;
    void* clist = nullptr;
    FindWideItemCharges(item, static_cast<uint32_t>(skillId),
                        static_cast<uint32_t>(lvl), &cur, &clist);

    if (clist && cur < 1)
        g_ws.fn_SetItemGrantedSkill(u, static_cast<uint32_t>(guid),
                                    skillId, lvl, 0, 1);
}

/* 1332 */ static int32_t RefillWideItemCharges(void* g, void* u, void* item) {
    if (!g || !item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    uint8_t dc = fld<uint8_t>(g, g_ws.f_game_dataCtx);
    if (!valid_charge_split(dc)) return 0;

    void* list = unit_statList(item);
    if (!list || !is_extended(list)) return 0;

    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);

    WideVec& full = sl_full(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    int32_t start = full.find(lo);
    bool any = false;
    for (int32_t i = start; i < full.count && full.data[i].key < hi; ++i) {
        int32_t v = full.data[i].value;
        int32_t cur = v & 255;
        int32_t mx = (v >> 8) & 255;
        if (cur < mx) {
            uint32_t layer = layer_of(full.data[i].key);
            uint32_t sk = layer >> shift;
            uint32_t lv = layer & static_cast<uint32_t>(mask);
            SetWideItemCharges(item, sk, lv, mx);
            any = true;
        }
    }
    return any ? 1 : 0;
}

/* 1341 */ static void RenderWideItemStatList(void* a1, void* a2, void* a3,
                                             void* a4, void* item, void* a6,
                                             void* a7, void* a8, void* out) {
    if (!item) {
        if (out) fld<int32_t>(out, g_ws.f_statrenderout_done) = 0;
        return;
    }
}

void ws_register_charges(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1320, "ReadWideItemProperties", reinterpret_cast<void(*)(void)>(ReadWideItemProperties)},
        {1321, "AssignWideChargedProperty", reinterpret_cast<void(*)(void)>(AssignWideChargedProperty)},
        {1322, "AssignWideChargedPropertyDirect", reinterpret_cast<void(*)(void)>(AssignWideChargedPropertyDirect)},
        {1323, "SetWideItemCharges", reinterpret_cast<void(*)(void)>(SetWideItemCharges)},
        {1324, "FindWideItemCharges", reinterpret_cast<void(*)(void)>(FindWideItemCharges)},
        {1326, "HasWideItemCharges", reinterpret_cast<void(*)(void)>(HasWideItemCharges)},
        {1327, "AssignWideTriggeredProperty", reinterpret_cast<void(*)(void)>(AssignWideTriggeredProperty)},
        {1328, "ConsumeWideSkillResource", reinterpret_cast<void(*)(void)>(ConsumeWideSkillResource)},
        {1329, "ClearWideDepletedItemSkill", reinterpret_cast<void(*)(void)>(ClearWideDepletedItemSkill)},
        {1332, "RefillWideItemCharges", reinterpret_cast<void(*)(void)>(RefillWideItemCharges)},
        {1341, "RenderWideItemStatList", reinterpret_cast<void(*)(void)>(RenderWideItemStatList)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
