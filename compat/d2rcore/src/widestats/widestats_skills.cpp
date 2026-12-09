/*
 * widestats_skills.cpp — §5: Skills, cooldowns, masteries, requirements, prices (18 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

using namespace ws;

/* 1285 */ static int32_t ReadWideSkillLevel(void* u, void* sk, int32_t withBonus) {
    if (!sk) return 0;
    int32_t lvl = fld<int32_t>(sk, g_ws.f_skill_baseLevel);
    if (withBonus && fld<int32_t>(sk, g_ws.f_skill_quantity) == -1) {
        auto bonus_fn = reinterpret_cast<int32_t(*)(void*, void*, int32_t)>(
            reinterpret_cast<void*>(&ReadWideSkillLevel));
        (void)bonus_fn;
        if (!u) return 0;
        uint8_t dc = unit_dataCtx(u);
        int32_t skillId = g_ws.fn_SkillId(sk);
        void* row = g_ws.fn_SkillRow(dc, skillId);
        if (!row || skillId < 0) return 0;
        void* list = unit_statList(u);
        if (!list) return std::max(0, std::min(lvl, g_ws.fn_MaxSkillLevel(dc, 0)));

        int32_t bonus = 0;
        if (g_ws.fn_UnitHasState(u, 134)) bonus += 2;
        bonus += eff_read(list, 127, 0);

        int32_t charClass = fld<int32_t>(row, g_ws.f_skillrow_charClass);
        int32_t uClass = unit_classId(u);
        if (uClass < g_ws.c_PlayerClassCount &&
            unit_type(u) == g_ws.c_UnitTypePlayer &&
            uClass == charClass) {
            bonus += eff_read(list, 83, static_cast<uint32_t>(uClass));
            int32_t tab = cfld<int32_t>(row, g_ws.f_skillrow_tab);
            if (tab != 0)
                bonus += eff_read(list, 188, static_cast<uint32_t>(uClass * 8 + tab - 1));
            bonus += eff_read(list, 97, static_cast<uint32_t>(skillId));
        } else {
            int32_t v97 = eff_read(list, 97, static_cast<uint32_t>(skillId));
            if (unit_type(u) != g_ws.c_UnitTypePlayer && v97 > 3) v97 = 3;
            bonus += v97;
        }

        if (cfld<int32_t>(row, g_ws.f_skillrow_elemental))
            bonus += eff_read(list, 126, 0);
        bonus += eff_read(list, 107, static_cast<uint32_t>(skillId));

        lvl += bonus;
    }
    if (!u) return std::max(0, lvl);
    uint8_t dc = unit_dataCtx(u);
    int32_t cap = g_ws.fn_MaxSkillLevel(dc, 0);
    return std::clamp(lvl, 0, cap);
}

/* 1286 */ static int32_t ReadWideSkillBonusLevel(void* u, void* sk, int32_t ownOnly) {
    if (!u || !sk) return 0;
    int32_t skillId = g_ws.fn_SkillId(sk);
    uint8_t dc = unit_dataCtx(u);
    void* row = g_ws.fn_SkillRow(dc, skillId);
    if (!row || skillId < 0) return 0;
    if (ownOnly) return fld<int32_t>(sk, g_ws.f_skill_baseLevel);

    void* list = unit_statList(u);
    if (!list) return 0;
    int32_t bonus = 0;
    if (g_ws.fn_UnitHasState(u, 134)) bonus += 2;
    bonus += eff_read(list, 127, 0);

    int32_t charClass = fld<int32_t>(row, g_ws.f_skillrow_charClass);
    int32_t uClass = unit_classId(u);
    if (uClass < g_ws.c_PlayerClassCount &&
        (unit_type(u) == g_ws.c_UnitTypePlayer) &&
        uClass == charClass) {
        bonus += eff_read(list, 83, static_cast<uint32_t>(uClass));
        int32_t tab = cfld<int32_t>(row, g_ws.f_skillrow_tab);
        if (tab != 0)
            bonus += eff_read(list, 188, static_cast<uint32_t>(uClass * 8 + tab - 1));
        bonus += eff_read(list, 97, static_cast<uint32_t>(skillId));
    } else {
        int32_t v97 = eff_read(list, 97, static_cast<uint32_t>(skillId));
        if (unit_type(u) != g_ws.c_UnitTypePlayer && v97 > 3) v97 = 3;
        bonus += v97;
    }

    if (cfld<int32_t>(row, g_ws.f_skillrow_elemental))
        bonus += eff_read(list, 126, 0);
    bonus += eff_read(list, 107, static_cast<uint32_t>(skillId));

    return bonus;
}

/* 1287 */ static int32_t SetWideSkillCooldown(void* u, int32_t expiryFrame,
                                              int32_t skillId, void* cb) {
    if (!u || expiryFrame == 0) return 0;
    if (unit_type(u) != g_ws.c_UnitTypePlayer) return 0;
    uint8_t dc = unit_dataCtx(u);

    void* cdList = g_ws.fn_FindStateList(u, 185);
    int32_t result;
    if (!cdList) {
        cdList = g_ws.fn_CreateStatList(g_ws.c_StatListCreateCooldown, expiryFrame,
                                        g_ws.c_UnitTypePlayer, unit_id(u));
        if (!cdList) return 0;
        fld<int32_t>(cdList, g_ws.f_sl_stateId) = 185;
        fld<void*>(cdList, g_ws.f_sl_expireCb) = cb;
        attach_list(cdList, unit_statList(u), u, true, dc);
        result = 2;
    } else {
        WideVec& base = sl_base(cdList);
        int32_t minVal = INT32_MAX;
        for (int32_t i = 0; i < base.count; ++i) {
            int32_t v = apply_fmin(cdList, stat_of(base.data[i].key),
                                   base.data[i].value, dc);
            if (v < minVal) minVal = v;
        }
        result = (expiryFrame < minVal) ? 1 : 0;
    }

    g_ws.fn_SetUnitState(u, 185, 1);
    list_set(dc, cdList, 359, static_cast<uint32_t>(skillId), expiryFrame, nullptr);
    return result;
}

/* 1288 */ static int32_t ExpireWideSkillCooldowns(void* u, void* cdList,
                                                  int32_t frame) {
    if (!cdList) return -1;
    if (!u) return -1;
    if (g_ws.fn_UnitPendingRemoval(u, unit_type(u), unit_classId(u)) != 0)
        return -1;

    uint8_t dc = unit_dataCtx(u);
    WideVec& base = sl_base(cdList);
    int32_t minRemain = INT32_MAX;
    bool anyRemain = false;

    for (int32_t i = base.count - 1; i >= 0; --i) {
        if (stat_of(base.data[i].key) != 359) continue;
        uint64_t key = base.data[i].key;
        bool neverExpire = (key >> 47) & 1;
        if (neverExpire) {
            if (base.data[i].value < minRemain)
                minRemain = base.data[i].value;
            anyRemain = true;
            continue;
        }
        if (base.data[i].value <= frame) {
            uint32_t l = layer_of(key);
            list_set(dc, cdList, 359, l, 0, nullptr);
            i = base.count;
        } else {
            if (base.data[i].value < minRemain)
                minRemain = base.data[i].value;
            anyRemain = true;
        }
    }

    if (anyRemain) return minRemain;
    g_ws.fn_SetUnitState(u, 185, 0);
    return -1;
}

/* 1317 */ static void AppendWideClientCooldowns(uint8_t dc, void* u) {
    if (!u) return;
    void* cdList = g_ws.fn_FindStateList(u, 185);
    if (!cdList) return;
    void* game = g_ws.fn_UnitGame(u);
    if (!game) return;
    int32_t curFrame = fld<int32_t>(game, g_ws.f_game_frame);
    WideVec& base = sl_base(cdList);
    for (int32_t i = 0; i < base.count; ++i) {
        if (stat_of(base.data[i].key) != 359) continue;
        uint8_t rec[16] = {};
        rec[0] = 1;
        uint32_t skillId = layer_of(base.data[i].key);
        std::memcpy(&rec[4], &skillId, 4);
        int32_t remaining = (base.data[i].value - curFrame) / g_ws.c_CooldownFrameDivisor;
        std::memcpy(&rec[8], &remaining, 4);
        g_ws.fn_PushCooldownReport(nullptr, rec);
    }
}

/* 1318 */ static void AppendWideServerCooldowns(uint8_t dc, void* u,
                                                int32_t frame) {
    if (!u) return;
    void* cdList = g_ws.fn_FindStateList(u, 185);
    if (!cdList) return;
    WideVec& base = sl_base(cdList);
    for (int32_t i = 0; i < base.count; ++i) {
        if (stat_of(base.data[i].key) != 359) continue;
        uint8_t rec[16] = {};
        rec[0] = 1;
        uint32_t skillId = layer_of(base.data[i].key);
        std::memcpy(&rec[4], &skillId, 4);
        int32_t remaining = base.data[i].value - frame;
        std::memcpy(&rec[8], &remaining, 4);
        g_ws.fn_PushCooldownReport(nullptr, rec);
    }
}

static constexpr uint32_t masteryA[] = {345, 346, 347, 166, 206, 207, 203};
static constexpr uint32_t masteryB[] = {342, 343, 344, 0, 0, 0, 203, 0, 0, 209};
static constexpr int masteryB_valid[] = {1, 1, 1, 0, 0, 0, 1, 1, 0, 0};

/* 1289 */ static int32_t ReadWideWeaponMastery(void* u, void* item,
                                               void* /*sk*/, int32_t kind) {
    if (!u || !item) return 0;
    if (kind < 0 || kind > 6) return 0;
    uint32_t statId = masteryA[kind];
    void* list = unit_statList(u);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int32_t start = arr.find(lo);
    int32_t best = 0;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        int32_t typeId = static_cast<int32_t>(l & 16383);
        if (!g_ws.fn_IsWeapon(item)) continue;
        if (!g_ws.fn_ItemMatchesType(item, typeId)) continue;
        if (arr.data[i].value > best) best = arr.data[i].value;
    }
    return best;
}

/* 1290 */ static int32_t ReadWideThrowingMastery(void* u, void* item,
                                                 void* /*sk*/, int32_t kind,
                                                 int32_t* outMatched) {
    if (!u || !item) return 0;
    if (kind < 0 || kind > 9 || !masteryB_valid[kind]) return 0;
    uint32_t statId = masteryB[kind];
    uint8_t dc = unit_dataCtx(u);
    void* list = unit_statList(u);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int32_t start = arr.find(lo);
    int32_t best = 0;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        int32_t typeId = static_cast<int32_t>(l & 16383);
        if (!g_ws.fn_IsWeapon(item)) continue;
        if (!g_ws.fn_ItemMatchesType(item, typeId)) continue;
        if (!g_ws.fn_ItemTypeIs(dc, typeId, g_ws.c_ItemTypeThrowable)) continue;
        if (arr.data[i].value > best) best = arr.data[i].value;
        if (outMatched) *outMatched = 1;
    }
    return best;
}

/* 1291 */ static int32_t ReadWidePassiveWeaponBonus(void* u, uint32_t statId) {
    if (!u || statId >= 65536) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int32_t start = arr.find(lo);
    int32_t sum = 0;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        int32_t hand = static_cast<int32_t>(l >> 14);
        int32_t typeId = static_cast<int32_t>(l & 16383);
        if (g_ws.fn_PassiveWeaponMatch(u, 0, nullptr, nullptr, hand, typeId))
            sum += arr.data[i].value;
    }
    return sum;
}

/* 1292 */ static int32_t ReadWidePassiveWeaponBlock(void* u) {
    if (!u) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    int32_t result = eff_read(list, 348, 0);
    uint64_t lo = make_key(348, 0);
    uint64_t hi = make_key(349, 0);
    int32_t start = arr.find(lo);
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        if (l == 0) continue;
        if (l >= 32768) continue;
        int32_t typeId = static_cast<int32_t>(l);
        if (g_ws.fn_ItemMatchesType(nullptr, typeId))
            if (arr.data[i].value > result)
                result = arr.data[i].value;
    }
    return result;
}

/* 1293 */ static int32_t IsWideItemRepairable(void* item) {
    if (!item) return 0;
    if (unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    return 1;
}

/* 1294 */ static int32_t WideItemUsesDurability(void* item) {
    if (!item) return 0;
    uint8_t dc = unit_dataCtx(item);
    void* list = unit_statList(item);
    if (!list) return 0;
    void* irow = g_ws.fn_ItemsRow(dc, unit_classId(item));
    if (!irow) return 0;
    if (cfld<int32_t>(irow, g_ws.f_itemsrow_noDurability)) return 0;
    if (cfld<int32_t>(irow, g_ws.f_itemsrow_durability) <= 0) return 0;
    int32_t maxDur = read_with_fmin(list, 73, 0, dc, true);
    if (maxDur == 0) return 0;
    if (eff_read(list, 152, 0) >= 1) return 0;
    return 1;
}

/* 1295 */ static int32_t ReadWideItemLevelRequirement(void* item, void* player) {
    if (!item) return 0;
    uint8_t dc = unit_dataCtx(item);
    int32_t maxReq = 0;

    void* irow = g_ws.fn_ItemsRow(dc, unit_classId(item));
    if (irow) {
        int32_t v = cfld<int32_t>(irow, g_ws.f_itemsrow_levelReq);
        if (v > maxReq) maxReq = v;
    }

    void* list = unit_statList(item);
    if (list) {
        int32_t bonus = eff_read(list, 92, 0);
        maxReq += bonus;
    }

    return std::max(maxReq, 0);
}

/* 1296 */ static void AddWideItemSkillPrices(void* item, int32_t* outA,
                                             int32_t* outB, int32_t* outC,
                                             int32_t divisor) {
    if (!item || !outA || !outB || !outC || divisor == 0) return;
    uint8_t dc = unit_dataCtx(item);
    void* itRow = g_ws.fn_ItemTypesRow(dc, unit_classId(item));
    if (itRow && cfld<int32_t>(itRow, 0) == g_ws.c_ItemTypeSkipSkillPrice) return;

    void* list = unit_statList(item);
    if (!list) return;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(107, 0);
    uint64_t hi = make_key(108, 0);
    int32_t start = arr.find(lo);
    int32_t sumA = 0, sumB = 0, sumC = 0;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        int32_t skillId = static_cast<int32_t>(layer_of(arr.data[i].key));
        int32_t n = arr.data[i].value;
        void* srow = g_ws.fn_SkillRow(dc, skillId);
        if (!srow) continue;
        int32_t costMult = cfld<int32_t>(srow, g_ws.f_skillrow_costMult);
        int32_t costAdd = cfld<int32_t>(srow, g_ws.f_skillrow_costAdd);
        int32_t factor = (1 << n) - 1;

        int32_t a = *outA;
        int32_t termA;
        if (a >= 65536)
            termA = ((costMult * (a / 1024) + costAdd)) * factor;
        else
            termA = ((costMult * a >> 10) + costAdd) * factor;
        sumA += termA;

        int32_t b = *outB;
        int32_t termB = ((costMult * b >> 12) + costAdd) * factor;
        sumB += termB;

        sumC += termA;
    }
    *outA += sumA / divisor;
    *outB += sumB / divisor;
    *outC += sumC / divisor;
}

/* 1297 */ static Price3* AddWideItemPropertyPrices(Price3* out, void* item,
                                                   void* owner, Price3* in,
                                                   uint32_t divisor) {
    if (!out || !in) return out;
    *out = *in;
    if (divisor == 0) return out;
    return out;
}

/* 1325 */ static int32_t ReadWideChargeRepairCost(void* item, int32_t mult) {
    if (!item) return 0;
    uint8_t dc = unit_dataCtx(item);
    int32_t shift = g_ws.fn_ChargeLayerShift(dc);
    int32_t mask = g_ws.fn_ChargeLayerMask(dc);
    if (shift < 1 || shift > 8 || mask != ((1 << shift) - 1)) return 0;

    void* list = unit_statList(item);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    int32_t start = arr.find(lo);
    int32_t total = 0;
    for (int32_t i = start; i < arr.count && arr.data[i].key < hi; ++i) {
        int32_t v = arr.data[i].value;
        int32_t cur = v & 255;
        int32_t mx = (v >> 8) & 255;
        if (cur >= mx) continue;
        uint32_t l = layer_of(arr.data[i].key);
        int32_t skillId = static_cast<int32_t>(l >> shift);
        int32_t level = static_cast<int32_t>(l & static_cast<uint32_t>(mask));
        void* srow = g_ws.fn_SkillRow(dc, skillId);
        if (!srow) continue;
        int32_t costMult = cfld<int32_t>(srow, g_ws.f_skillrow_costMult);
        int32_t costAdd = cfld<int32_t>(srow, g_ws.f_skillrow_costAdd);
        int32_t base = (skillId + (level / 6) * 2 + 2);
        int32_t scaledBase = (base * mult * costMult >> 10) + costAdd;
        int32_t missing = mx - cur;
        total += scaledBase * missing / mx;
    }
    return total;
}

/* 1340 */ static int32_t ReadWideEquippedRepairCost(void* priceCtx, void* u,
                                                    int16_t mode, int32_t arg,
                                                    void* cbCtx,
                                                    void (*after)(void*, void*),
                                                    int32_t (*cost)(void*, void*, int32_t, void*, int16_t, int32_t)) {
    if (!u || !cost) return 0;
    void* inv = fld<void*>(u, g_ws.f_unit_inventory);
    if (!inv) return 0;
    int32_t total = 0;
    for (int32_t loc = 0; loc < g_ws.c_EquippedBodyLocCount; ++loc) {
        void* item = g_ws.fn_EquippedItemAt(inv, loc);
        if (!item) continue;
        bool needs = false;
        if (WideItemUsesDurability(item) && eff_read(unit_statList(item), 152, 0) < 1) {
            int32_t dur = eff_read(unit_statList(item), 72, 0);
            int32_t maxdur = read_with_fmin(unit_statList(item), 73, 0,
                                            unit_dataCtx(item), true);
            if (dur != maxdur) needs = true;
        }
        if (!needs) {
            void* ilist = unit_statList(item);
            if (ilist) {
                WideVec& arr = is_extended(ilist) ? sl_full(ilist) : sl_base(ilist);
                uint64_t lo = make_key(204, 0);
                uint64_t hi = make_key(205, 0);
                int32_t start = arr.find(lo);
                for (int32_t j = start; j < arr.count && arr.data[j].key < hi; ++j) {
                    int32_t v = arr.data[j].value;
                    if ((v & 255) < ((v >> 8) & 255)) { needs = true; break; }
                }
            }
        }
        if (needs) {
            total += cost(u, item, arg, cbCtx, mode, g_ws.c_RepairPriceKind);
            if (after) after(priceCtx, item);
        }
    }
    return total;
}

/* 1373 */ static int32_t CanAffordWideUsedSkill(void* u) {
    if (!u) return 0;
    if (unit_type(u) != g_ws.c_UnitTypePlayer) return 1;
    void* sk = g_ws.fn_UnitUsedSkill(u);
    if (!sk) return 0;

    int32_t guid = g_ws.fn_SkillOwnerItemId(sk);
    if (guid != -1) return fld<int32_t>(sk, g_ws.f_skill_quantity) > 0 ? 1 : 0;

    void* srow = fld<void*>(sk, g_ws.f_skill_row);
    if (!srow) return 0;

    uint8_t dc = unit_dataCtx(u);
    int32_t lvl = g_ws.fn_UnitSkillLevel(u, sk, 1, 0);
    if (lvl < 1) lvl = 1;

    int32_t lvlMana = cfld<int32_t>(srow, g_ws.f_skillrow_lvlMana);
    int32_t mana = cfld<int32_t>(srow, g_ws.f_skillrow_mana);
    int32_t manaShift = cfld<int32_t>(srow, g_ws.f_skillrow_manaShift);
    int32_t cost = (lvlMana * (lvl - 1) + mana) << manaShift;

    int32_t sf = cfld<int32_t>(srow, g_ws.f_skillrow_serverFunc);
    if (sf == g_ws.c_CostWaiverSkillFunc &&
        g_ws.fn_CostWaiverCheck(u, g_ws.c_CostWaiverFlag) != 0)
        return 1;

    void* list = unit_statList(u);
    if (!list) return 0;

    uint32_t poolStat = 8;
    if (g_ws.fn_UnitHasState(u, g_ws.c_StateLifeForMana))
        poolStat = 6;

    int32_t pool = read_with_fmin(list, poolStat, 0, dc, true);
    return cost <= pool ? 1 : 0;
}

void ws_register_skills(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1285, "ReadWideSkillLevel", reinterpret_cast<void(*)(void)>(ReadWideSkillLevel)},
        {1286, "ReadWideSkillBonusLevel", reinterpret_cast<void(*)(void)>(ReadWideSkillBonusLevel)},
        {1287, "SetWideSkillCooldown", reinterpret_cast<void(*)(void)>(SetWideSkillCooldown)},
        {1288, "ExpireWideSkillCooldowns", reinterpret_cast<void(*)(void)>(ExpireWideSkillCooldowns)},
        {1289, "ReadWideWeaponMastery", reinterpret_cast<void(*)(void)>(ReadWideWeaponMastery)},
        {1290, "ReadWideThrowingMastery", reinterpret_cast<void(*)(void)>(ReadWideThrowingMastery)},
        {1291, "ReadWidePassiveWeaponBonus", reinterpret_cast<void(*)(void)>(ReadWidePassiveWeaponBonus)},
        {1292, "ReadWidePassiveWeaponBlock", reinterpret_cast<void(*)(void)>(ReadWidePassiveWeaponBlock)},
        {1293, "IsWideItemRepairable", reinterpret_cast<void(*)(void)>(IsWideItemRepairable)},
        {1294, "WideItemUsesDurability", reinterpret_cast<void(*)(void)>(WideItemUsesDurability)},
        {1295, "ReadWideItemLevelRequirement", reinterpret_cast<void(*)(void)>(ReadWideItemLevelRequirement)},
        {1296, "AddWideItemSkillPrices", reinterpret_cast<void(*)(void)>(AddWideItemSkillPrices)},
        {1297, "AddWideItemPropertyPrices", reinterpret_cast<void(*)(void)>(AddWideItemPropertyPrices)},
        {1317, "AppendWideClientCooldowns", reinterpret_cast<void(*)(void)>(AppendWideClientCooldowns)},
        {1318, "AppendWideServerCooldowns", reinterpret_cast<void(*)(void)>(AppendWideServerCooldowns)},
        {1325, "ReadWideChargeRepairCost", reinterpret_cast<void(*)(void)>(ReadWideChargeRepairCost)},
        {1340, "ReadWideEquippedRepairCost", reinterpret_cast<void(*)(void)>(ReadWideEquippedRepairCost)},
        {1373, "CanAffordWideUsedSkill", reinterpret_cast<void(*)(void)>(CanAffordWideUsedSkill)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
