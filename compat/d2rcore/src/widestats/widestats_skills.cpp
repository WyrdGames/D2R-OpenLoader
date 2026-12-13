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

/* 1286 */ static int32_t ReadWideSkillBonusLevel(void* u, void* sk, bool storedOnly) {
    if (!u || !sk) return 0;
    const void* row = fld<void*>(sk, g_ws.f_skill_row);
    if (!row) return 0;
    const int32_t skillId = g_ws.fn_SkillId(sk);
    const uint8_t dc = unit_dataCtx(u);
    if (skillId < 0 || !g_ws.fn_SkillRow(dc, skillId)) return 0;
    int32_t bonus = fld<int32_t>(sk, g_ws.f_skill_bonusLevel);
    if (storedOnly) return bonus;

    void* list = unit_statList(u);
    auto stat = [&](uint32_t id, uint32_t layer) { return read_with_fmin(list, id, layer, dc, true); };
    if (g_ws.fn_UnitHasState(u, 134)) bonus += 2;
    bonus += stat(127, 0);

    const bool classMonster = unit_type(u) == g_ws.c_UnitTypeMonster &&
        (fld<uint32_t>(u, g_ws.f_unit_flags) & g_ws.c_UnitFlagPlayerClassMonster) != 0;
    const int32_t uClass = classMonster ? g_ws.fn_UnitPlayerClass(u) : unit_classId(u);
    const bool hasPlayerClass = uClass < g_ws.c_PlayerClassCount &&
        (classMonster || unit_type(u) == g_ws.c_UnitTypePlayer);
    const bool ownClass = hasPlayerClass && uClass == skillrow_charClass(row);

    if (ownClass) {
        bonus += stat(83, static_cast<uint32_t>(uClass));
        const void* desc = g_ws.fn_SkillDescRow(dc, skillId);
        const int32_t tab = desc ? cfld<int8_t>(desc, g_ws.f_skilldescrow_tab) : 0;
        if (tab != 0)
            bonus += stat(188, static_cast<uint32_t>(uClass * 8 + tab - 1));
    }
    int32_t oskill = stat(97, static_cast<uint32_t>(skillId));
    if (ownClass || (!hasPlayerClass && fld<int32_t>(sk, g_ws.f_skill_baseLevel) > 0))
        oskill = std::min(oskill, 3);
    bonus += oskill;

    const uint8_t element = cfld<uint8_t>(row, g_ws.f_skillrow_elemental);
    if (element) bonus += stat(126, element);
    return bonus + stat(107, static_cast<uint32_t>(skillId));
}

/* 1285 */ static int32_t ReadWideSkillLevel(void* u, void* sk, int32_t withBonus,
                                            bool storedBonusOnly) {
    if (!u || !sk) return 0;
    int32_t lvl = fld<int32_t>(sk, g_ws.f_skill_baseLevel);
    if (withBonus && g_ws.fn_SkillOwnerItemId(sk) == -1)
        lvl += ReadWideSkillBonusLevel(u, sk, storedBonusOnly);
    return std::min(std::max(lvl, 0), g_ws.fn_MaxSkillLevel(unit_dataCtx(u), 0));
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
        for (int64_t i = 0; i < base.count; ++i) {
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

    for (int32_t i = static_cast<int32_t>(base.count) - 1; i >= 0; --i) {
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
            i = static_cast<int32_t>(base.count);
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

static void push_cooldown_report(const uint8_t rec[16]) {
    CooldownVec* vec = g_ws.var_CooldownReportVec;
    if (!vec || g_ws.layoutBlocker) return;
    try {
        if (vec->count >= capacity_size(vec->capacity))
            grow_storage(vec->data, vec->count, vec->capacity);
        std::memcpy(&vec->data[vec->count], rec, 16);
        ++vec->count;
    } catch (const std::bad_alloc&) {
    }
}

/* 1317 */ static void AppendWideClientCooldowns(uint8_t /*dc*/, void* u) {
    if (!u || g_ws.c_CooldownFrameDivisor <= 0) return;
    void* cdList = g_ws.fn_FindStateList(u, 185);
    if (!cdList) return;
    void* game = g_ws.fn_UnitGame(u);
    if (!game) return;
    int32_t curFrame = fld<int32_t>(game, g_ws.f_game_frame);
    WideVec& base = sl_base(cdList);
    for (int64_t i = 0; i < base.count; ++i) {
        if (stat_of(base.data[i].key) != 359) continue;
        uint8_t rec[16] = {};
        rec[0] = 1;
        uint32_t skillId = layer_of(base.data[i].key);
        std::memcpy(&rec[4], &skillId, 4);
        int32_t remaining = (base.data[i].value - curFrame) / g_ws.c_CooldownFrameDivisor;
        std::memcpy(&rec[8], &remaining, 4);
        push_cooldown_report(rec);
    }
}

/* 1318 */ static void AppendWideServerCooldowns(uint8_t /*dc*/, void* u,
                                                int32_t frame) {
    if (!u) return;
    void* cdList = g_ws.fn_FindStateList(u, 185);
    if (!cdList) return;
    WideVec& base = sl_base(cdList);
    for (int64_t i = 0; i < base.count; ++i) {
        if (stat_of(base.data[i].key) != 359) continue;
        uint8_t rec[16] = {};
        rec[0] = 1;
        uint32_t skillId = layer_of(base.data[i].key);
        std::memcpy(&rec[4], &skillId, 4);
        int32_t remaining = base.data[i].value - frame;
        std::memcpy(&rec[8], &remaining, 4);
        push_cooldown_report(rec);
    }
}

/* §5.5 mastery tables (D2RLoader constants). A zero entry is an invalid kind. */
static constexpr uint32_t masteryA[] = {345, 346, 347, 166, 206, 207, 203};
static constexpr uint32_t masteryB[] = {342, 343, 344, 0, 0, 0, 203, 209};

namespace ws {

int32_t mastery_scan(void* u, void* item, uint32_t statId, bool throwing,
                     int32_t* outMatched) {
    void* list = unit_statList(u);
    if (!list || statId == 0) return 0;
    uint8_t dc = unit_dataCtx(u);
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int32_t best = 0;
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        int32_t typeId = static_cast<int32_t>(layer_of(arr.data[i].key) & 16383);
        if (!g_ws.fn_IsWeapon(item)) continue;
        if (!g_ws.fn_ItemMatchesType(item, typeId)) continue;
        if (throwing && !g_ws.fn_ItemTypeIs(dc, typeId, g_ws.c_ItemTypeThrowable))
            continue;
        if (arr.data[i].value > best) best = arr.data[i].value;
        if (outMatched) *outMatched = 1;
    }
    return best;
}

} // namespace ws

/* 1289 */ static int32_t ReadWideWeaponMastery(void* u, void* item,
                                               void* /*sk*/, int32_t kind) {
    if (!u || !item) return 0;
    if (kind < 0 || kind > 6) return 0;
    return mastery_scan(u, item, masteryA[kind], false, nullptr);
}

/* 1290 */ static int32_t ReadWideThrowingMastery(void* u, void* item,
                                                 void* /*sk*/, int32_t kind,
                                                 int32_t* outMatched) {
    if (!u || !item) return 0;
    if (kind < 0 || kind > 7 || masteryB[kind] == 0) return 0;
    return mastery_scan(u, item, masteryB[kind], true, outMatched);
}

static void* hand_item(void* u, int32_t side) {
    void* inv = unit_inventory(u);
    return (inv && g_ws.fn_UnitHandItem) ? g_ws.fn_UnitHandItem(inv, side ? 5 : 4) : nullptr;
}

/* 1291 */ static int32_t ReadWidePassiveWeaponBonus(void* u, uint32_t statId) {
    if (!u || statId >= 65536) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    void* left = hand_item(u, 0);
    void* right = hand_item(u, 1);
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(statId, 0);
    uint64_t hi = make_key(statId + 1, 0);
    int32_t sum = 0;
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        int32_t hand = static_cast<int32_t>(l >> 14);
        int32_t typeId = static_cast<int32_t>(l & 16383);
        if (g_ws.fn_PassiveWeaponMatch(u, 0, left, right, hand, typeId))
            sum += arr.data[i].value;
    }
    return sum;
}

/* 1292 */ static int32_t ReadWidePassiveWeaponBlock(void* u) {
    if (!u) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    void* left = hand_item(u, 0);
    void* right = hand_item(u, 1);
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    int32_t result = eff_read(list, 348, 0);
    uint64_t lo = make_key(348, 0);
    uint64_t hi = make_key(349, 0);
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        uint32_t l = layer_of(arr.data[i].key);
        if (l == 0 || l >= 32768) continue;
        int32_t typeId = static_cast<int32_t>(l);
        bool match = (left && g_ws.fn_ItemMatchesType(left, typeId)) ||
                     (right && g_ws.fn_ItemMatchesType(right, typeId));
        if (match && arr.data[i].value > result) result = arr.data[i].value;
    }
    return result;
}

static bool any_charge_missing(void* list) {
    if (!list) return false;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        int32_t v = arr.data[i].value;
        if ((v & 255) < ((v >> 8) & 255)) return true;
    }
    return false;
}

static void* items_row(void* item) {
    return g_ws.fn_ItemsRow(unit_dataCtx(item), unit_classId(item));
}

static void* item_types_row(void* item) {
    void* irow = items_row(item);
    if (!irow) return nullptr;
    return g_ws.fn_ItemTypesRow(unit_dataCtx(item),
                                cfld<int16_t>(irow, g_ws.f_itemsrow_itemType));
}

/* §5.6 class test: item type, item data, repairable-class bit without the
 * excluded bit. */
static bool repair_class(void* item) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return false;
    void* idata = fld<void*>(item, g_ws.f_unit_itemData);
    if (!idata) return false;
    uint32_t fl = fld<uint32_t>(idata, g_ws.f_idata_flags);
    return (fl & g_ws.c_ItemRepairClassFlag) && !(fl & g_ws.c_ItemRepairExcludedFlag);
}

namespace ws {

bool item_uses_durability(void* item) {
    if (!item) return false;
    void* list = unit_statList(item);
    if (!list) return false;
    void* irow = items_row(item);
    if (!irow) return false;
    if (cfld<uint8_t>(irow, g_ws.f_itemsrow_noDurability)) return false;
    if (cfld<uint8_t>(irow, g_ws.f_itemsrow_durability) == 0) return false;
    uint8_t dc = unit_dataCtx(item);
    if (read_with_fmin(list, 73, 0, dc, false) == 0) return false;
    if (read_with_fmin(list, 73, 0, dc, true) == 0) return false;
    return eff_read(list, 152, 0) < 1;
}

} // namespace ws

/* 1293 */ static int32_t IsWideItemRepairable(void* item) {
    if (!repair_class(item)) return 0;
    if (any_charge_missing(unit_statList(item))) return 1;
    void* trow = item_types_row(item);
    if (trow && cfld<uint8_t>(trow, g_ws.f_itemtypesrow_repair)) {
        if (g_ws.fn_ItemIsSelfRepairing(item)) return 1;
        return item_uses_durability(item) ? 1 : 0;
    }
    return 0;
}

/* 1294 */ static int32_t WideItemUsesDurability(void* item) {
    return item_uses_durability(item) ? 1 : 0;
}

static int32_t affix_req(uint8_t dc, int32_t id, void* player) {
    if (id <= 0) return 0;
    void* row = g_ws.fn_AffixRow(dc, id);
    if (!row) return 0;
    uint8_t cls = cfld<uint8_t>(row, g_ws.f_affixrow_charClass);
    if (player && cls != 0xff && static_cast<int32_t>(cls) == unit_classId(player))
        return cfld<uint8_t>(row, g_ws.f_affixrow_classLevelReq);
    return cfld<uint8_t>(row, g_ws.f_affixrow_levelReq);
}

static int32_t level_req_sources(void* item, void* player, int depth) {
    uint8_t dc = unit_dataCtx(item);
    int32_t req = 0;
    void* idata = fld<void*>(item, g_ws.f_unit_itemData);
    int32_t q = idata ? fld<int32_t>(idata, g_ws.f_idata_quality) : -1;

    if (idata) {
        bool magic = q == g_ws.c_ItemQualityMagic;
        bool rare = q == g_ws.c_ItemQualityRare;
        bool crafted = q == g_ws.c_ItemQualityCrafted;
        int32_t n = magic ? 2 : (rare || crafted) ? 6 : 0;
        int32_t used = 0;
        if (n > 0) {
            const int32_t* affixes = cfld_ptr<int32_t>(idata, g_ws.f_idata_affixes);
            if (!affixes) n = 0;
            for (int32_t i = 0; i < n; ++i) {
                if (affixes[i] > 0) ++used;
                req = std::max(req, affix_req(dc, affixes[i], player));
            }
        }
        if (magic || rare)
            req = std::max(req, affix_req(dc, fld<int32_t>(idata, g_ws.f_idata_autoAffix),
                                          player));
        if (crafted) {
            int32_t c = std::min(10 + 3 * used, g_ws.fn_MaxCharLevel(dc, 0) - 1);
            req = std::max(req, c);
        }
        int32_t fi = fld<int32_t>(idata, g_ws.f_idata_fileIndex);
        if (q == g_ws.c_ItemQualitySet) {
            if (void* r = g_ws.fn_SetRow(dc, fi))
                req = std::max(req, static_cast<int32_t>(cfld<int16_t>(r, g_ws.f_setrow_levelReq)));
        } else if (q == g_ws.c_ItemQualityUnique) {
            if (void* r = g_ws.fn_UniqueRow(dc, fi))
                req = std::max(req, static_cast<int32_t>(cfld<int16_t>(r, g_ws.f_uniquerow_levelReq)));
        }
    }

    if (void* irow = items_row(item))
        req = std::max(req, static_cast<int32_t>(cfld<uint8_t>(irow, g_ws.f_itemsrow_levelReq)));

    /* Socketed children in the item's own inventory. */
    void* inv = fld<void*>(item, g_ws.f_unit_inventory);
    if (inv && depth < 8 && g_ws.fn_InventoryFirstItem &&
        !field_unbound(g_ws.f_inventory_tag) && g_ws.c_InventoryTag != 0 &&
        cfld<int32_t>(inv, g_ws.f_inventory_tag) == g_ws.c_InventoryTag) {
        for (void* ch = g_ws.fn_InventoryFirstItem(inv); ch;
             ch = g_ws.fn_InventoryNextItem(ch))
            req = std::max(req, level_req_sources(ch, player, depth + 1));
    }

    /* Skills granted by stats 107 and 97. */
    if (void* list = unit_statList(item)) {
        WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
        for (uint32_t st : {107u, 97u}) {
            uint64_t lo = make_key(st, 0);
            uint64_t hi = make_key(st + 1, 0);
            for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
                int32_t skillId = static_cast<int32_t>(layer_of(arr.data[i].key));
                void* srow = g_ws.fn_SkillRow(dc, skillId);
                if (!srow) continue;
                int32_t r = g_ws.fn_SkillReqLevel(dc, skillId);
                if (r == INT32_MAX) continue;
                if (st == 97) {
                    int32_t cls = skillrow_charClass(srow);
                    bool own = player && cls < g_ws.c_PlayerClassCount &&
                               cls == unit_classId(player);
                    if (!own) r += 6;
                }
                req = std::max(req, r);
            }
        }
    }
    return req;
}

/* 1295 */ static int32_t ReadWideItemLevelRequirement(void* item, void* player) {
    if (!item) return 0;
    int32_t req = level_req_sources(item, player, 0);
    if (void* list = unit_statList(item))
        req += eff_read(list, 92, 0);
    if (player) {
        int32_t pct = mastery_scan(player, item, masteryB[7], true, nullptr);
        req += req * pct / 100;
    }
    return std::max(req, 0);
}

/* 1296 */ static void AddWideItemSkillPrices(void* item, int32_t* outA,
                                             int32_t* outB, int32_t* outC,
                                             int32_t divisor) {
    if (!item || !outA || !outB || !outC || divisor == 0) return;
    uint8_t dc = unit_dataCtx(item);
    void* trow = item_types_row(item);
    if (trow && cfld<uint8_t>(trow, g_ws.f_itemtypesrow_value) ==
                    g_ws.c_ItemTypeSkipSkillPrice)
        return;

    void* list = unit_statList(item);
    if (!list) return;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(107, 0);
    uint64_t hi = make_key(108, 0);
    int64_t sumA = 0, sumB = 0, sumC = 0;
    auto term = [](int64_t mult, int64_t in, int shiftBits, int64_t add) {
        int64_t scaled = in >= 65536 ? (in >> shiftBits) * mult
                                     : (mult * in) >> shiftBits;
        return scaled + add;
    };
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        int32_t skillId = static_cast<int32_t>(layer_of(arr.data[i].key));
        int64_t n = arr.data[i].value;
        void* srow = g_ws.fn_SkillRow(dc, skillId);
        if (!srow) continue;
        int64_t mult = cfld<int32_t>(srow, g_ws.f_skillrow_costMult);
        int64_t add = cfld<int32_t>(srow, g_ws.f_skillrow_costAdd);
        int64_t factor = 2 * n - 1;
        sumA += term(mult, *outA, 10, add) * factor;
        sumB += term(mult, *outB, 12, add) * factor;
        sumC += term(mult, *outC, 10, add) * factor;
    }
    *outA += static_cast<int32_t>(sumA / divisor);
    *outB += static_cast<int32_t>(sumB / divisor);
    *outC += static_cast<int32_t>(sumC / divisor);
}

/* 1297 */ static void AddWideItemPropertyPrices(void* item, int32_t* outA,
                                                int32_t* outB, int32_t* outC,
                                                uint32_t divisor) {
    if (!item || !outA || !outB || !outC || divisor == 0) return;
    void* list = unit_statList(item);
    if (!list || !is_extended(list)) return;
    uint8_t dc = unit_dataCtx(item);

    const int64_t ins[3] = {*outA, *outB, *outC};
    int64_t sums[3] = {0, 0, 0};
    WideVec& full = sl_full(list);
    for (int64_t i = 0; i < full.count; ++i) {
        uint32_t s = stat_of(full.data[i].key);
        if (s >= 32768u) continue;
        uint32_t l = layer_of(full.data[i].key);
        void* row = g_ws.fn_ItemStatCostRow(dc, s);
        if (!row) continue;
        int32_t eff = read_with_fmin(list, s, l, dc, true);
        int32_t base = read_with_fmin(list, s, l, dc, false);
        int32_t d = static_cast<int32_t>(static_cast<uint32_t>(eff) - static_cast<uint32_t>(base));
        if (d == 0) continue;
        uint8_t valShift = cfld<uint8_t>(row, g_ws.f_isc_valShift);
        int64_t v = valShift ? static_cast<int64_t>(d >> (valShift & 31)) : d;
        int32_t mode = cfld<uint8_t>(row, g_ws.f_isc_priceMode);
        int64_t mult = 0, add = 0, scaleB = 1024;
        if (mode >= 1 && mode <= 3) {
            uint32_t skillId = l;
            if (mode != 1) {
                int32_t shift = 0, mask = 0;
                if (!charge_split(dc, &shift, &mask)) continue;
                v = static_cast<int64_t>(l & static_cast<uint32_t>(mask));
                skillId = l >> shift;
            }
            if (skillId >= 32768u) continue;
            void* srow = g_ws.fn_SkillRow(dc, static_cast<int32_t>(skillId));
            if (!srow) continue;
            mult = cfld<int32_t>(srow, g_ws.f_skillrow_costMult);
            add = cfld<int32_t>(srow, g_ws.f_skillrow_costAdd);
            scaleB = 4096;
        } else {
            if (mode == 4) {
                if (!g_ws.fn_TimeBasedStatValue) continue;
                uint32_t period = 0;
                int32_t mn = 0, mx = 0;
                g_ws.fn_TimeBasedStatValue(static_cast<uint32_t>(v), 0, 0, &period, &mn, &mx);
                v = (static_cast<int64_t>(mn) + mx) / 2;
            }
            mult = cfld<int32_t>(row, g_ws.f_isc_priceMultiply);
            add = cfld<int32_t>(row, g_ws.f_isc_priceAdd);
        }
        const bool divideFirst = (ins[0] * v > 0xFFFF && mult != 0);
        const int64_t scales[3] = {1024, scaleB, 1024};
        for (int k = 0; k < 3; ++k) {
            int64_t iv = ins[k] * v;
            int64_t t = divideFirst ? (iv / scales[k]) * mult
                                    : (iv * mult) / scales[k];
            sums[k] += add + t;
        }
    }
    *outA = static_cast<int32_t>(static_cast<uint32_t>(*outA) +
                                 static_cast<uint32_t>(sums[0]) / divisor);
    *outB = static_cast<int32_t>(static_cast<uint32_t>(*outB) +
                                 static_cast<uint32_t>(sums[1]) / divisor);
    *outC = static_cast<int32_t>(static_cast<uint32_t>(*outC) +
                                 static_cast<uint32_t>(sums[2]) / divisor);
}

/* 1325 */ static int32_t ReadWideChargeRepairCost(void* item, int32_t mult) {
    if (!item) return 0;
    uint8_t dc = unit_dataCtx(item);
    int32_t shift = 0, mask = 0;
    if (!charge_split(dc, &shift, &mask)) return 0;

    void* list = unit_statList(item);
    if (!list) return 0;
    WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    int32_t total = 0;
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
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
        total += scaledBase * (mx - cur) / mx;
    }
    return total;
}

/* 1340 */ static int32_t ReadWideEquippedRepairCost(void* priceCtx, void* u,
                                                    int16_t mode, int32_t arg,
                                                    void* cbCtx,
                                                    void (*after)(void*, void*, void*)) {
    if (!u) return 0;
    void* inv = fld<void*>(u, g_ws.f_unit_inventory);
    if (!inv) return 0;
    int32_t total = 0;
    for (int32_t loc = 0; loc < g_ws.c_EquippedBodyLocCount; ++loc) {
        void* item = g_ws.fn_EquippedItemAt(inv, loc);
        if (!item) continue;
        void* ilist = unit_statList(item);
        if (!ilist) continue;
        uint8_t dc = unit_dataCtx(item);
        bool needs = false;
        if (repair_class(item) && item_uses_durability(item)) {
            int32_t dur = read_with_fmin(ilist, 72, 0, dc, true);
            int32_t maxdur = read_with_fmin(ilist, 73, 0, dc, true);
            if (dur != maxdur) needs = true;
        }
        if (!needs && g_ws.fn_StackRefillContext && g_ws.fn_StackRefillContext(item)) {
            if (void* irow = items_row(item)) {
                int32_t cap = std::min(cfld<int32_t>(irow, g_ws.f_itemsrow_maxStack) +
                                           eff_read(ilist, 254, 0),
                                       g_ws.c_MaxStackQuantity);
                if (eff_read(ilist, 70, 0) < cap) needs = true;
            }
        }
        if (!needs && any_charge_missing(ilist)) needs = true;
        if (needs) {
            total += g_ws.fn_ItemRepairCost(u, item, arg, cbCtx, static_cast<int32_t>(mode),
                                            g_ws.c_RepairPriceKind);
            if (after) after(priceCtx, item, u);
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
    int32_t lvl = ReadWideSkillLevel(u, sk, 1, false);
    if (lvl < 1) lvl = 1;

    int32_t lvlMana = cfld<int16_t>(srow, g_ws.f_skillrow_lvlMana);
    int32_t mana = cfld<int16_t>(srow, g_ws.f_skillrow_mana);
    int32_t manaShift = cfld<uint8_t>(srow, g_ws.f_skillrow_manaShift);
    int32_t cost = (lvlMana * (lvl - 1) + mana) << manaShift;

    int32_t sf = cfld<int16_t>(srow, g_ws.f_skillrow_serverFunc);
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
