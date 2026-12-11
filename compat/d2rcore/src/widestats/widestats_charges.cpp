/*
 * widestats_charges.cpp — §9: Charges and item properties (11 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_item_read.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <algorithm>
#include <cstdint>
#include <cstring>

using namespace ws;

struct ChargeResult {
    int32_t value;
    void*   list;
};

static ChargeResult find_charges_in(void* item, uint64_t key, uint8_t dc,
                                    int depth) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return {0, nullptr};
    void* list = unit_statList(item);
    if (!list || !is_extended(list)) return {0, nullptr};

    for (void* head : {sl_firstMod(list), sl_secondMod(list)}) {
        for (void* mod = head; mod; mod = sl_next(mod)) {
            if (!(sl_flags(mod) & g_ws.c_SlChargeHolder)) continue;
            auto* e = sl_base(mod).lookup(key);
            if (!e) continue;
            int32_t v = apply_fmin(mod, 204, e->value, dc);
            if (v != 0) return {v, mod};
        }
    }

    /* Recurse over the item's own (socket) inventory. */
    void* inv = fld<void*>(item, g_ws.f_unit_inventory);
    if (inv && depth < 8 && g_ws.fn_InventoryFirstItem &&
        !field_unbound(g_ws.f_inventory_tag) && g_ws.c_InventoryTag != 0 &&
        cfld<int32_t>(inv, g_ws.f_inventory_tag) == g_ws.c_InventoryTag) {
        for (void* ch = g_ws.fn_InventoryFirstItem(inv); ch;
             ch = g_ws.fn_InventoryNextItem(ch)) {
            if (unit_type(ch) != g_ws.c_UnitTypeItem) break;
            auto r = find_charges_in(ch, key, dc, depth + 1);
            if (r.value != 0) return r;
        }
    }
    return {0, nullptr};
}

static uint32_t charge_layer(uint32_t skillId, uint32_t level, int32_t shift,
                             int32_t mask) {
    return (skillId << shift) | (level & static_cast<uint32_t>(mask));
}

static ChargeResult find_charges(void* item, uint32_t skillId, uint32_t level,
                                 uint8_t dc) {
    int32_t shift = 0, mask = 0;
    if (!charge_split(dc, &shift, &mask)) return {0, nullptr};
    uint64_t key = make_key(204, charge_layer(skillId, level, shift, mask));
    return find_charges_in(item, key, dc, 0);
}

/* ── §9.1 item property reader ───────────────────────────────────────── */

/* Value-only groups of the wide item codec: {start, member count}. */
static int32_t value_group_size(uint32_t s) {
    if (s <= 3) return 1;
    switch (s) {
    case 17: case 48: case 50: case 52: return 2;
    case 54: case 57: return 3;
    default: return 0;
    }
}

static void weapon_fixup(void* item, uint32_t member) {
    uint8_t dc = unit_dataCtx(item);
    void* irow = g_ws.fn_ItemsRow(dc, unit_classId(item));
    if (!irow) return;
    int32_t typeId = cfld<int16_t>(irow, g_ws.f_itemsrow_itemType);
    if (!g_ws.fn_ItemTypeIs(dc, typeId, g_ws.c_ItemTypeWeapon)) return;
    bool throwable = g_ws.fn_ItemTypeIs(dc, typeId, g_ws.c_ItemTypeThrowable) != 0;
    struct Pair { uint32_t stat; intptr_t off; bool missile; };
    const Pair maxPairs[] = {{22, g_ws.f_itemsrow_maxDamage, false},
                             {24, g_ws.f_itemsrow_twoHandMaxDamage, false},
                             {160, g_ws.f_itemsrow_missileMaxDamage, true}};
    const Pair minPairs[] = {{21, g_ws.f_itemsrow_minDamage, false},
                             {23, g_ws.f_itemsrow_twoHandMinDamage, false},
                             {159, g_ws.f_itemsrow_missileMinDamage, true}};
    const Pair* pairs = member == 17 ? maxPairs : minPairs;
    void* list = unit_statList(item);
    for (int i = 0; i < 3; ++i) {
        if (pairs[i].missile && !throwable) continue;
        int32_t v = cfld<uint8_t>(irow, pairs[i].off);
        if (v != 0 && eff_read(list, pairs[i].stat, 0) < v)
            unit_set(item, pairs[i].stat, 0, v);
    }
}

static void write_value_member(void* item, void* list, uint8_t dc, uint32_t m,
                               int32_t value) {
    if (m == 17 || m == 18) weapon_fixup(item, m);
    list_set(dc, list, m, 0, value, nullptr);
}

/* Decodes one modern stream; when apply is false nothing is written. */
static bool decode_modern(BitCur& c, void* item, void* list, uint8_t dc,
                          bool wide, bool apply) {
    int32_t rowCount = isc_row_count(dc);
    int32_t idBits = wide ? 16 : g_ws.c_ItemStatIdBits;
    uint32_t term = wide ? 65535u : static_cast<uint32_t>(g_ws.c_ItemStatTerminator);
    bool prevZero = false;
    for (;;) {
        uint32_t s = bitcur_read(c, idBits);
        if (c.err) return false;
        if (s == term) return true;
        if (s > 32767 || static_cast<int32_t>(s) >= rowCount) return false;
        if (s == 0 && prevZero) return false;
        prevZero = (s == 0);

        int32_t gsize = value_group_size(s);
        if (gsize > 0) {
            if (static_cast<int32_t>(s) + gsize - 1 >= rowCount) return false;
            for (int32_t k = 0; k < gsize; ++k) {
                uint32_t m = s + static_cast<uint32_t>(k);
                void* row = g_ws.fn_ItemStatCostRow(dc, m);
                if (!row) return false;
                int32_t bits = cfld<uint8_t>(row, g_ws.f_isc_saveBits);
                if (bits > 32) return false;
                uint32_t raw = bitcur_read(c, bits);
                if (c.err) return false;
                int32_t v = static_cast<int32_t>(
                    raw - static_cast<uint32_t>(cfld<int32_t>(row, g_ws.f_isc_saveAdd)));
                if (apply) write_value_member(item, list, dc, m, v);
            }
            if (s == 57 && apply) list_set(dc, list, 326, 0, 1, nullptr);
            continue;
        }

        void* row = g_ws.fn_ItemStatCostRow(dc, s);
        if (!row) return false;
        int32_t spb = cfld<int32_t>(row, g_ws.f_isc_saveParamBits);
        int32_t pw = (wide && spb >= 1) ? 32 : (spb < 1 ? 0 : spb);
        if (pw > 32) return false;
        uint32_t param = bitcur_read(c, pw);
        if (!wide) param &= 0xFFFFu;
        int32_t sb = cfld<uint8_t>(row, g_ws.f_isc_saveBits);
        if (sb > 32) return false;
        uint32_t raw = bitcur_read(c, sb);
        if (c.err) return false;
        int32_t vs = cfld<uint8_t>(row, g_ws.f_isc_valShift);
        if (vs > 31) return false;
        uint32_t v = (raw - static_cast<uint32_t>(cfld<int32_t>(row, g_ws.f_isc_saveAdd))) << vs;
        if (apply) list_set(dc, list, s, param, static_cast<int32_t>(v), nullptr);
    }
}

/* Legacy items: group decoding is game-owned (game.fn.ReadLegacyItemStatGroup)
 * and operates on the game reader object, so the cursor is synced to it
 * around every call. */
static bool decode_legacy(void* reader, BitCur& c, void* item, void* list,
                          uint8_t dc, uint32_t version, bool apply) {
    if (!charge_split(dc, nullptr, nullptr) || !g_ws.fn_ReadLegacyItemStatGroup)
        return false;
    int32_t slots[8];
    for (uint32_t i = 0; i < 8; ++i)
        slots[i] = eff_read(unit_statList(item), 83, i);
    uint32_t term = static_cast<uint32_t>(g_ws.c_ItemStatTerminator);
    int32_t maxRec = g_ws.c_WideStatSectionMaxRecords > 0
        ? g_ws.c_WideStatSectionMaxRecords : 64;
    WideVec out{};
    for (int32_t i = 0; i < maxRec; ++i) out.insert_at(out.count);
    bool ok = false;
    for (;;) {
        uint32_t s = bitcur_read(c, g_ws.c_ItemStatIdBits);
        if (c.err) break;
        if (s == term) {
            if (apply && slots[0] > 0 && slots[1] == slots[0] && slots[2] == slots[0] &&
                slots[3] == slots[0] && slots[4] == slots[0]) {
                for (uint32_t k = 0; k < 8; ++k) list_set(dc, list, 83, k, 0, nullptr);
                list_set(dc, list, 127, 0, slots[0], nullptr);
            }
            ok = true;
            break;
        }
        bitcur_commit(reader, c);
        int32_t n = g_ws.fn_ReadLegacyItemStatGroup(reader, s, version, dc,
                                                    out.data, maxRec, slots);
        c = bitcur_load(reader);
        if (n < 0 || n > maxRec || c.err) break;
        bool group57 = false;
        for (int32_t k = 0; k < n; ++k) {
            uint32_t es = stat_of(out.data[k].key);
            if (es >= 32768) { n = -1; break; }
            if (es == 59) group57 = true;
            if (apply) {
                if (es == 17 || es == 18) weapon_fixup(item, es);
                list_set(dc, list, es, layer_of(out.data[k].key), out.data[k].value,
                         nullptr);
            }
        }
        if (n < 0) break;
        if (group57 && apply) list_set(dc, list, 326, 0, 1, nullptr);
    }
    out.free_mem();
    return ok;
}

static bool read_props(void* item, void* list, void* r, uint32_t version,
                       bool wide) {
    if (!item || !r || !list) return false;
    if (unit_type(item) != g_ws.c_UnitTypeItem) return false;
    BitCur start = bitcur_load(r);
    if (start.err) return false;
    if (fld<int32_t>(r, g_ws.f_bs_bitCursor) >= 8) return false;
    if (start.pos > start.bitLen) return false;
    uint8_t dc = unit_dataCtx(item);
    bool legacy = version < static_cast<uint32_t>(g_ws.c_LegacyItemVersionLimit);

    /* Legacy decoding hands the game reader to a game function, so it runs
     * on a scratch copy of the reader object. */
    alignas(16) unsigned char copy[256];
    if (legacy && (g_ws.c_BitStreamSize <= 0 ||
                   g_ws.c_BitStreamSize > static_cast<int32_t>(sizeof(copy))))
        return false;

    BitCur c = start;
    for (int pass = 0; pass < 2; ++pass) {
        c = start;
        bool ok;
        if (legacy) {
            std::memcpy(copy, r, static_cast<size_t>(g_ws.c_BitStreamSize));
            ok = decode_legacy(copy, c, item, list, dc, version, pass == 1);
        } else {
            ok = decode_modern(c, item, list, dc, wide, pass == 1);
        }
        if (!ok) return false;
    }
    bitcur_commit(r, c);
    return true;
}

/* 1320 */ static bool ReadWideItemProperties(void* item, void* list, void* r,
                                              uint32_t version) {
    if (read_props(item, list, r, version, ol::cr::tl_item_read.wide)) return true;
    if (r) fld<int32_t>(r, g_ws.f_bs_error) = 1;
    ol::cr::mark_item_failed();
    return false;
}

/* ── §9.2 / §9.4 property assignment ──────────────────────────────────── */

static int32_t property_level(uint8_t dc, void* item, int32_t skillId, int32_t lev) {
    if (lev > 0) return lev;
    int32_t req = g_ws.fn_SkillReqLevel(dc, skillId);
    if (req == INT32_MAX) req = 0;
    int32_t d = g_ws.fn_ItemLevel(item) - req;
    if (lev == 0) {
        int32_t cap = g_ws.fn_SkillMaxLevel(dc, skillId);
        if (cap <= 0) cap = 20;
        return d <= -4 ? 1 : std::min(d / 4 + 1, cap);
    }
    int32_t span = 99 - req;
    if (span < 2) span = 1;
    uint32_t neg = static_cast<uint32_t>(-lev);
    int32_t step = static_cast<uint32_t>(span) < neg
        ? 1 : static_cast<int32_t>(static_cast<uint32_t>(span) / neg);
    return std::max(d / step, 1);
}

static void* holder_list(uint8_t dc, void* host, int32_t stateId, uint32_t listFlags) {
    void* l = g_ws.fn_FindStateListFlagged(host, stateId, listFlags);
    if (l) return l;
    l = g_ws.fn_CreateStatList(listFlags, 0, g_ws.c_UnitTypeItem, unit_id(host));
    if (!l) return nullptr;
    attach_list(l, unit_statList(host), host, true, dc);
    fld<int32_t>(l, g_ws.f_sl_stateId) = stateId;
    return l;
}

/* Common guard of §9.2 step 1; returns the skill row or null. */
static void* property_guard(uint8_t dc, void* item, const void* p, int32_t statId) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return nullptr;
    if (!fld<void*>(item, g_ws.f_unit_itemData)) return nullptr;
    if (!p || statId < 0 || statId >= 32768) return nullptr;
    if (!charge_split(dc, nullptr, nullptr)) return nullptr;
    int32_t skillId = cfld<int32_t>(p, g_ws.f_prop_param);
    if (skillId < 0 || skillId >= 32768) return nullptr;
    return g_ws.fn_SkillRow(dc, skillId);
}

/* 1321 */ static int32_t AssignWideChargedProperty(uint8_t dc, void* /*u1*/,
                                                   void* host, void* item,
                                                   const void* p, int32_t /*u2*/,
                                                   int16_t statId, int32_t /*u3*/,
                                                   int32_t /*u4*/, int32_t stateId,
                                                   uint32_t listFlags) {
    void* srow = property_guard(dc, item, p, statId);
    if (!srow) return 0;
    int32_t shift = 0, mask = 0;
    charge_split(dc, &shift, &mask);
    int32_t skillId = cfld<int32_t>(p, g_ws.f_prop_param);
    int32_t lev = property_level(dc, item, skillId, cfld<int32_t>(p, g_ws.f_prop_max));

    int32_t maxCharges = cfld<int32_t>(p, g_ws.f_prop_min);
    if (maxCharges == 0) maxCharges = 5;
    else if (maxCharges < 0) maxCharges = (-lev * maxCharges / 8) - maxCharges;
    maxCharges = std::clamp(maxCharges, 1, 255);

    uint32_t r = 0;
    if (uint32_t* seed = g_ws.fn_AdvanceItemSeed(item)) {
        uint64_t next = static_cast<uint64_t>(seed[0]) * 0x6ac690c5ull + seed[1];
        seed[0] = static_cast<uint32_t>(next);
        seed[1] = static_cast<uint32_t>(next >> 32);
        r = seed[0];
    }
    if (!host) host = item;
    void* chargeList = holder_list(dc, host, stateId, listFlags);
    if (!chargeList) return 0;

    int32_t current = static_cast<int32_t>(
        r % static_cast<uint32_t>(maxCharges - maxCharges / 8)) + maxCharges / 8 + 1;
    uint32_t layer = charge_layer(static_cast<uint32_t>(skillId),
                                  static_cast<uint32_t>(lev), shift, mask);
    list_set(dc, chargeList, static_cast<uint32_t>(statId), layer,
             (maxCharges << 8) + current, nullptr);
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

namespace ws {

bool set_item_charges(void* item, uint32_t skillId, uint32_t level, int32_t current) {
    if (!item || skillId > 32767 || unit_type(item) != g_ws.c_UnitTypeItem)
        return false;
    uint8_t dc = unit_dataCtx(item);
    int32_t shift = 0, mask = 0;
    if (!charge_split(dc, &shift, &mask)) return false;
    auto cr = find_charges(item, skillId, level, dc);
    if (cr.value == 0) return false;
    int32_t mx = cr.value >> 8;
    if (mx < 1 || mx > 255) return false;
    int32_t nv = (cr.value & ~255) + std::clamp(current, 0, mx);
    if (nv == 0) return false;
    list_set(dc, cr.list, 204, charge_layer(skillId, level, shift, mask), nv, item);
    return true;
}

} // namespace ws

/* 1323 */ static int32_t SetWideItemCharges(void* item, uint32_t skillId,
                                            uint32_t level, int32_t current) {
    return set_item_charges(item, skillId, level, current) ? 1 : 0;
}

/* 1324 */ static int32_t FindWideItemCharges(void* item, uint32_t skillId,
                                             uint32_t level, uint32_t* outCur,
                                             void** outList) {
    if (outCur) *outCur = 0;
    if (outList) *outList = nullptr;
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    if (level < 1 || level > 63 || skillId > 32767) return 0;
    uint8_t dc = unit_dataCtx(item);
    if (!charge_split(dc, nullptr, nullptr)) return 0;
    if (!g_ws.fn_SkillRow(dc, static_cast<int32_t>(skillId))) return 0;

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
    bool any = false;
    for (int64_t i = arr.find(lo); i < arr.count && arr.data[i].key < hi; ++i) {
        any = true;
        int32_t v = arr.data[i].value;
        if ((v & 255) < ((v >> 8) & 255) && outAllFull) *outAllFull = 0;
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
    void* srow = property_guard(dc, item, p, statId);
    if (!srow) return 0;
    if (statId >= isc_row_count(dc)) return 0;
    void* row = g_ws.fn_ItemStatCostRow(dc, static_cast<uint32_t>(statId));
    if (!row) return 0;
    int32_t shift = 0, mask = 0;
    charge_split(dc, &shift, &mask);
    int32_t skillId = cfld<int32_t>(p, g_ws.f_prop_param);
    int32_t lev = property_level(dc, item, skillId, cfld<int32_t>(p, g_ws.f_prop_max));

    int32_t chance = cfld<int32_t>(p, g_ws.f_prop_min);
    if (chance <= 0) chance = 5;
    int32_t value = chance << cfld<uint8_t>(row, g_ws.f_isc_valShift);
    uint32_t layer = charge_layer(static_cast<uint32_t>(skillId),
                                  static_cast<uint32_t>(lev), shift, mask);

    if (!host) host = item;
    void* chargeList = holder_list(dc, host, stateId, listFlags);
    if (!chargeList) return 0;
    uint32_t s = static_cast<uint32_t>(statId);

    if (setMode == 0) {
        /* AddWideListStat semantics. */
        bool vetoed = value < 0 && is_extended(chargeList) &&
            g_ws.fn_BlockStatDecrease(s, static_cast<int32_t>(sl_ownerType(chargeList)));
        if (value != 0 && !vetoed)
            list_set(dc, chargeList, s, layer, base_read(chargeList, s, layer) + value,
                     nullptr);
        if (statId == 58) {
            auto* e = sl_base(chargeList).lookup(make_key(326, 0));
            list_set(dc, chargeList, 326, 0, e ? e->value + 1 : 1, nullptr);
        }
    } else {
        list_set(dc, chargeList, s, layer, value, nullptr);
        if (statId == 58 && read_with_fmin(chargeList, 326, 0, dc, false) == 0)
            list_set(dc, chargeList, 326, 0, 1, nullptr);
    }
    return chance;
}

static void remove_state_list(uint8_t dc, void* list) {
    if (is_extended(list)) return;
    detach_list(dc, list);
    sl_set_flags(list, sl_flags(list) | g_ws.c_SlDisabledOrRemoved);
    g_ws.fn_FreeStatList(dc, list);
}

/* §9.5 decrement. */
static bool decrement_charge(void* item, uint32_t skillId, uint32_t lvl,
                             void* client) {
    uint8_t dc = unit_dataCtx(item);
    int32_t shift = 0, mask = 0;
    if (!charge_split(dc, &shift, &mask)) return false;
    auto cr = find_charges(item, skillId, lvl, dc);
    if (cr.value == 0 || (cr.value & 255) < 1) return false;
    int32_t mx = cr.value >> 8;
    if (mx < 1 || mx > 255) return false;
    int32_t nv = (cr.value & ~255) + std::clamp((cr.value & 255) - 1, 0, mx);
    if (nv == 0) return false;
    uint32_t layer = charge_layer(skillId, lvl, shift, mask);
    list_set(dc, cr.list, 204, layer, nv, item);
    send_item_stat(client, item, 1, 204, nv, layer);
    return true;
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
                int32_t lvl = std::clamp(fld<int32_t>(sk, g_ws.f_skill_baseLevel), 0,
                                         g_ws.fn_MaxSkillLevel(dc, 0));
                return decrement_charge(item, static_cast<uint32_t>(skillId),
                                        static_cast<uint32_t>(lvl),
                                        g_ws.fn_UnitClient(u)) ? 1 : 0;
            }
        }
    }

    int32_t cost = g_ws.fn_SkillManaCost(dc, skillId, level);
    if (cost < 1) return 0;
    if (unit_type(u) != g_ws.c_UnitTypePlayer) return 1;
    void* list = unit_statList(u);
    if (!list) return 0;

    if (g_ws.fn_UnitHasState(u, g_ws.c_StateLifeForMana)) {
        void* sl = g_ws.fn_FindStateList(u, g_ws.c_StateLifeForMana);
        if (!sl) return 0;
        int32_t srcSkillId = g_ws.fn_StatListSkill(sl);
        if (cost <= read_with_fmin(list, 6, 0, dc, true)) {
            unit_add(u, 6, 0, -cost);
            void* srow = srcSkillId >= 0 ? g_ws.fn_SkillRow(dc, srcSkillId) : nullptr;
            int32_t floor = srow ? cfld<int32_t>(srow, g_ws.f_skillrow_lifeFloor) << 8 : 0;
            if (read_with_fmin(list, 6, 0, dc, true) < floor)
                remove_state_list(dc, sl);
            return 1;
        }
        remove_state_list(dc, sl);
        unit_set(u, 6, 0, 256);
        return 0;
    }

    if (read_with_fmin(list, 8, 0, dc, true) < cost) return 0;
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
    uint32_t cleared = flags & ~g_ws.c_SkillChargePending;
    if (guid == -1) {
        g_ws.fn_SetSkillFlags(sk, cleared);
        return;
    }
    uint8_t dc = unit_dataCtx(u);
    int32_t skillId = g_ws.fn_SkillId(sk);
    int32_t lvl = std::clamp(fld<int32_t>(sk, g_ws.f_skill_baseLevel), 0,
                             g_ws.fn_MaxSkillLevel(dc, 0));
    void* item = g_ws.fn_FindServerUnit(g_ws.fn_UnitGame(u), g_ws.c_UnitTypeItem,
                                        static_cast<uint32_t>(guid));
    uint32_t cur = 0;
    void* clist = nullptr;
    bool found = FindWideItemCharges(item, static_cast<uint32_t>(skillId),
                                     static_cast<uint32_t>(lvl), &cur, &clist) != 0;
    g_ws.fn_SetSkillFlags(sk, cleared);
    if (found && cur < 1)
        g_ws.fn_SetItemGrantedSkill(u, static_cast<uint32_t>(guid), skillId, lvl, 0, 1);
}

/* 1332 */ static int32_t RefillWideItemCharges(void* g, void* u, void* item) {
    if (!g || !item || unit_type(item) != g_ws.c_UnitTypeItem) return 0;
    void* client = (u && unit_type(u) == g_ws.c_UnitTypePlayer)
        ? g_ws.fn_UnitClient(u) : nullptr;
    uint8_t dc = fld<uint8_t>(g, g_ws.f_game_dataCtx);
    int32_t shift = 0, mask = 0;
    if (!charge_split(dc, &shift, &mask)) return 0;
    void* list = unit_statList(item);
    if (!list || !is_extended(list)) return 0;

    /* Snapshot first: refilling rewrites the array being walked. */
    WideVec& full = sl_full(list);
    uint64_t lo = make_key(204, 0);
    uint64_t hi = make_key(205, 0);
    WideVec snap{};
    for (int64_t i = full.find(lo); i < full.count && full.data[i].key < hi; ++i)
        snap.insert_at(snap.count) = full.data[i];

    bool any = false;
    for (int64_t i = 0; i < snap.count; ++i) {
        int32_t v = snap.data[i].value;
        int32_t mx = (v >> 8) & 255;
        if ((v & 255) >= mx) continue;
        uint32_t layer = layer_of(snap.data[i].key);
        set_item_charges(item, layer >> shift, layer & static_cast<uint32_t>(mask), mx);
        any = true;
        send_item_stat(client, item, 1, 204, (v & ~255) | mx, layer);
    }
    snap.free_mem();
    return any ? 1 : 0;
}

/* 1341 */ static void RenderWideItemStatList(uint8_t dataCtx, char* text, int32_t capacity,
                                             void* unit, void* item, int32_t lineMode,
                                             int32_t* emitted, const void* props, void* out,
                                             uint8_t bullet) {
    if (!item) {
        if (out) fld<uint8_t>(out, g_ws.f_statrenderout_done) = 0;
        return;
    }
    render_item_stat_list({dataCtx, text, capacity, unit, item, lineMode != 0, emitted, props,
                           out, bullet != 0});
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
