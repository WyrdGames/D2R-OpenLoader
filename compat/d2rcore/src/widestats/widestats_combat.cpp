/*
 * widestats_combat.cpp — §7: Combat / missile (4 exports) + §8: Notifications (5 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace ws;

/* 1298 */ static int32_t AssignWideMissileDamage(void* /*owner*/, void* missile,
                                                 void* d, int32_t level) {
    if (!missile || unit_type(missile) != g_ws.c_UnitTypeMissile) return 0;
    if (!d) return 0;
    uint8_t dc = unit_dataCtx(missile);
    void* mlist = unit_statList(missile);
    if (!mlist) return 0;
    list_set(dc, mlist, 12, 0, level, nullptr);
    static const uint32_t stats1[] = {21, 22, 48, 49, 315};
    for (uint32_t s : stats1) {
        int32_t v = cfld<int32_t>(d, g_ws.f_dmg_stat_base + static_cast<intptr_t>(s) * 4);
        list_set(dc, mlist, s, 0, v, nullptr);
    }
    for (uint32_t s = 50; s <= 59; ++s) {
        int32_t v = cfld<int32_t>(d, g_ws.f_dmg_stat_base + static_cast<intptr_t>(s) * 4);
        list_set(dc, mlist, s, 0, v, nullptr);
    }
    list_set(dc, mlist, 326, 0,
             cfld<int32_t>(d, g_ws.f_dmg_stat_base + 326 * 4), nullptr);
    return 1;
}

static void log_line(const char* line) {
    if (!line) return;
    auto& rb = g_ws.ringBuf;
    int32_t pos = g_ws.ringPos;
    std::strncpy(rb[pos], line, 1023);
    rb[pos][1023] = '\0';
    for (int i = 0; rb[pos][i]; ++i)
        if (rb[pos][i] == '\r' || rb[pos][i] == '\n') rb[pos][i] = ' ';
    g_ws.fn_Log("Combat", "D2Game/Debug", rb[pos]);
    g_ws.ringPos = (pos + 1) % 128;
}

/* 1313 */ static void LogWideCrushingBlow(void* /*unused*/, void* attacker,
                                          void* defender, int32_t divisor,
                                          int32_t base, int32_t resistPct,
                                          int32_t dmg, int32_t fixedPoint) {
    if (base == 0 || g_ws.debugLevel == 0) return;
    int32_t dmgShown = fixedPoint ? (dmg >> 8) : dmg;
    int32_t baseShown = fixedPoint ? (base >> 8) : base;
    int32_t pct = divisor != 0 ? 100 / divisor : 0;

    char line1[1024];
    int len = std::snprintf(line1, sizeof(line1),
        "CRUSH: %p -> %p dmg=%d (%d%%)",
        attacker, defender, dmgShown, pct);
    if (resistPct != 0) {
        int32_t netPct = 100 - resistPct;
        const char* tag = netPct > 100 ? "(vuln)" : "(resist)";
        std::snprintf(line1 + len, sizeof(line1) - static_cast<size_t>(len),
            "[base=%d %d%% %s = %d]", baseShown, netPct, tag, dmgShown);
    }

    bool emitLine1 = (g_ws.debugLevel == 1 ||
                      (g_ws.debugLevel == 2 &&
                       (!attacker || unit_type(attacker) == g_ws.c_UnitTypePlayer)));
    if (emitLine1) log_line(line1);

    if (defender) {
        int32_t life = eff_read(unit_statList(defender), 6, 0);
        int32_t maxlife = eff_read(unit_statList(defender), 7, 0);
        char line2[256];
        const char* dead = (life >> 8) < 1 ? " [DEAD]" : "";
        std::snprintf(line2, sizeof(line2), "HP: %p: %d/%d%s",
            defender, life >> 8, maxlife >> 8, dead);
        bool emitLine2 = (g_ws.debugLevel == 1 ||
                          (g_ws.debugLevel == 2 &&
                           (!defender || unit_type(defender) == g_ws.c_UnitTypePlayer)));
        if (emitLine2) log_line(line2);
    }
}

/* 1312 */ static uint64_t ApplyWideCrushingBlow(void* attacker, void* /*unused*/,
                                                void* defender, void* d) {
    if (!attacker || !defender || !d) return 0;
    int32_t dt = unit_type(defender);
    if (dt != g_ws.c_UnitTypePlayer && dt != g_ws.c_UnitTypeMonster) return 0;

    int32_t hp = eff_read(unit_statList(defender), 6, 0);
    int32_t divisor;
    if (dt == g_ws.c_UnitTypePlayer)
        divisor = g_ws.c_CrushingBlowPlayerDivisor;
    else
        divisor = g_ws.c_CrushingBlowMonsterDivisor;

    int32_t base = hp / divisor;
    int32_t resistPct = cfld<int32_t>(d, g_ws.f_dmg_physResist);
    int32_t dmg_val = base - base * resistPct / 100;
    if (cfld<int32_t>(d, g_ws.f_dmg_floorFlag) && dmg_val < 256)
        dmg_val = 256;

    int32_t newLife = hp - dmg_val;
    unit_set(defender, 6, 0, newLife);

    LogWideCrushingBlow(nullptr, attacker, defender, divisor, base,
                        resistPct, dmg_val, 1);
    return static_cast<uint64_t>(dmg_val);
}

/* 1299 */ static void OnWideClientStatChanged(void* /*ctx*/, void* unit,
                                              void* source, uint64_t key,
                                              int32_t /*oldValue*/, int32_t newValue) {
    if (!unit) return;
    uint32_t s = stat_of(key) & 0xFFFF;
    uint32_t l = layer_of(key);
    uint8_t dc = unit_dataCtx(unit);

    switch (s) {
    case 89:
        g_ws.fn_ClientSetLightRadius(unit, newValue);
        return;
    case 90:
        if (unit_type(unit) <= g_ws.c_UnitTypeMonster) {
            void* light = g_ws.fn_ClientUnitLight(unit);
            if (light) {
                int32_t c = newValue != 0 ? newValue : g_ws.c_DefaultLightColor;
                g_ws.fn_ClientSetLightColor(light, c >> 16, c >> 8);
            }
        }
        return;
    case 97:
    case 107: {
        if (unit_type(unit) != g_ws.c_UnitTypePlayer) return;
        void* srow = g_ws.fn_SkillRow(dc, static_cast<int32_t>(l));
        if (!srow) return;
        void* sk = g_ws.fn_FindUnitSkill(unit, static_cast<int32_t>(l), -1);
        if (newValue == 0) {
            if (sk) {
                int32_t bl = fld<int32_t>(sk, g_ws.f_skill_baseLevel);
                int32_t cap = g_ws.fn_MaxSkillLevel(dc, 0);
                bl = std::clamp(bl, 0, cap);
                if (bl < 1) {
                    void* list = unit_statList(unit);
                    int32_t charClass = cfld<int32_t>(srow, g_ws.f_skillrow_charClass);
                    int32_t own = (unit_classId(unit) == charClass)
                        ? eff_read(list, 107, l) : 0;
                    int32_t total = eff_read(list, 97, l) + own;
                    if (total < 1)
                        g_ws.fn_RemoveUnitSkill(unit, static_cast<int32_t>(l),
                                                g_ws.coreSourceTag, g_ws.c_RemoveSkillLine97);
                }
            }
        } else {
            if (!sk) {
                int32_t charClass = cfld<int32_t>(srow, g_ws.f_skillrow_charClass);
                if (s == 97 || unit_classId(unit) == charClass)
                    g_ws.fn_AddUnitSkill(unit, static_cast<int32_t>(l), 0, 0,
                                         g_ws.coreSourceTag, g_ws.c_AddSkillLine97);
            }
        }
        return;
    }
    case 203: case 209:
        if (!cfld<int32_t>(unit, g_ws.f_unit_clientFrozen))
            fld<int32_t>(unit, g_ws.f_unit_clientRefreshPending) = 1;
        return;
    case 204: {
        if (!source) return;
        if (unit_type(unit) != g_ws.c_UnitTypePlayer) return;
        int32_t shift = g_ws.fn_ChargeLayerShift(dc);
        int32_t mask = g_ws.fn_ChargeLayerMask(dc);
        if (shift < 1 || shift > 8 || mask != ((1 << shift) - 1)) return;
        int32_t skillId = static_cast<int32_t>(l >> shift);
        void* srow = g_ws.fn_SkillRow(dc, skillId);
        if (!srow) return;
        int32_t cur = eff_read(unit_statList(source), 204, l) & 255;
        int32_t charges, remove;
        if (cur == 0 || g_ws.fn_ItemOwner(source, 0) != unit) {
            charges = 0; remove = 1;
        } else {
            charges = cur; remove = 0;
        }
        g_ws.fn_SetItemGrantedSkill(unit, unit_id(source), skillId,
                                    static_cast<int32_t>(l & static_cast<uint32_t>(mask)),
                                    charges, remove);
        return;
    }
    default: return;
    }
}

/* 1300 */ static void OnWideClientMonsterStatChanged(void* /*ctx*/, void* unit,
                                                     void* /*source*/, uint64_t key,
                                                     int32_t /*oldValue*/,
                                                     int32_t newValue) {
    uint32_t s = (key >> 32) & 0xFFFF;
    if (s != 367) return;
    if (!unit) return;
    if (!g_ws.fn_MonsterStatGate(unit, g_ws.c_MonsterStatKey)) return;
    g_ws.fn_SetClientMonsterValue(unit, g_ws.fn_ConvertMonsterValue(newValue));
}

/* 1301 */ static void OnWideServerStatChanged(void* /*ctx*/, void* unit,
                                              void* source, uint64_t key,
                                              int32_t /*oldValue*/, int32_t newValue) {
    if (!unit) return;
    uint32_t s = (key >> 32) & 0xFFFF;
    uint32_t l = layer_of(key);
    uint8_t dc = unit_dataCtx(unit);
    void* row = g_ws.fn_ItemStatCostRow(dc, s);

    if (row && cfld<int32_t>(row, g_ws.f_isc_itemEvent) >= 0) {
        if (newValue == 0) {
            void* list = unit_statList(unit);
            if (list) {
                EffectRecord* cur = sl_effects(list);
                while (cur) {
                    EffectRecord* nxt = cur->next;
                    if (cur->kind == 2 && cur->ownerKey == reinterpret_cast<uint64_t>(source)) {
                        if (cur->state & EFFECT_DISPATCHING)
                            cur->state |= EFFECT_PENDING_DELETE;
                        else {
                            if (cur->prev) cur->prev->next = cur->next;
                            else sl_effects(list) = cur->next;
                            if (cur->next) cur->next->prev = cur->prev;
                            g_ws.fn_Free(cur);
                        }
                    }
                    cur = nxt;
                }
            }
        }
    }

    switch (s) {
    case 97: case 107: {
        void* srow = g_ws.fn_SkillRow(dc, static_cast<int32_t>(l));
        if (!srow) return;
        void* client = g_ws.fn_UnitClient(unit);
        if (newValue > 0 && !g_ws.fn_FindUnitSkill(unit, static_cast<int32_t>(l), -1))
            g_ws.fn_AddUnitSkill(unit, static_cast<int32_t>(l), 0, 0,
                                 g_ws.coreSourceTag, g_ws.c_AddSkillLine97);
        else if (newValue == 0) {
            void* list = unit_statList(unit);
            int32_t charClass = cfld<int32_t>(srow, g_ws.f_skillrow_charClass);
            int32_t own = (unit_classId(unit) == charClass)
                ? eff_read(list, 107, l) : 0;
            int32_t total = eff_read(list, 97, l) + own;
            if (total < 1)
                g_ws.fn_RemoveUnitSkill(unit, static_cast<int32_t>(l),
                                        g_ws.coreSourceTag, g_ws.c_RemoveSkillLine97);
        }
        if (client)
            g_ws.fn_SendSkillSync(client, unit, static_cast<int32_t>(l));
        return;
    }
    case 83: case 188:
        g_ws.fn_RecalcUnitSkills(unit);
        return;
    case 126: case 127:
        g_ws.fn_RecalcSkillBonuses(unit);
        return;
    default:
        if (row) {
            int32_t ls = cfld<int32_t>(row, g_ws.f_isc_linkedState);
            if (ls > 0)
                g_ws.fn_SetUnitState(unit, ls, newValue != 0 ? 1 : 0);
        }
        return;
    }
}

/* §7.4 snapshot serialisation (D2RLoader format). */
static bool snapshot_write(Snapshot* out, const WideVec& tmp) {
    size_t need = 4 + static_cast<size_t>(tmp.count) * 16;
    auto* buf = static_cast<uint8_t*>(std::malloc(need));
    if (!buf) return false;
    uint32_t n = static_cast<uint32_t>(tmp.count);
    std::memcpy(buf, &n, 4);
    for (int32_t i = 0; i < tmp.count; ++i) {
        uint8_t* r = buf + 4 + static_cast<size_t>(i) * 16;
        uint32_t s = stat_of(tmp.data[i].key);
        uint32_t l = layer_of(tmp.data[i].key);
        int64_t v = tmp.data[i].value;
        std::memcpy(r, &s, 4);
        std::memcpy(r + 4, &l, 4);
        std::memcpy(r + 8, &v, 8);
    }
    std::free(out->data);
    out->data = buf;
    out->size = static_cast<int32_t>(need);
    return true;
}

struct SnapRec {
    uint32_t statId;
    uint32_t param;
    int64_t  value;
};

static bool snapshot_read(const Snapshot* in, std::vector<SnapRec>& out) {
    if (!in || !in->data || in->size < 4) return false;
    uint32_t n = 0;
    std::memcpy(&n, in->data, 4);
    if (static_cast<uint64_t>(in->size) != 4 + static_cast<uint64_t>(n) * 16)
        return false;
    out.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* r = in->data + 4 + static_cast<size_t>(i) * 16;
        std::memcpy(&out[i].statId, r, 4);
        std::memcpy(&out[i].param, r + 4, 4);
        std::memcpy(&out[i].value, r + 8, 8);
        if (i > 0 && (out[i - 1].statId > out[i].statId ||
                      (out[i - 1].statId == out[i].statId &&
                       out[i - 1].param >= out[i].param)))
            return false;
    }
    return true;
}

/* 1315 */ static int32_t CaptureWideStatSnapshot(void* g, Snapshot* out,
                                                  uint64_t selector) {
    if (!g || !out) return 0;
    uint8_t dc = fld<uint8_t>(g, g_ws.f_game_dataCtx);
    int32_t frame = fld<int32_t>(g, g_ws.f_game_frame);
    WideVec tmp{};
    int32_t ok = g_ws.fn_CollectStatSnapshot(dc, selector, frame, 1, &tmp);
    int32_t result = 0;
    if (ok) {
        std::sort(tmp.data, tmp.data + tmp.count,
                  [](const WideEntry& x, const WideEntry& y) { return x.key < y.key; });
        result = snapshot_write(out, tmp) ? 1 : 0;
    }
    tmp.free_mem();
    return result;
}

/* 1316 */ static void DrawWideStatSnapshotComparison(void* /*ctx*/,
                                                     Snapshot* before,
                                                     Snapshot* after) {
    std::vector<SnapRec> a, b;
    if (!snapshot_read(before, a) || !snapshot_read(after, b)) {
        g_ws.fn_UiTextOut("Unable to read stat snapshot.");
        return;
    }
    size_t i = 0, j = 0;
    char line[160];
    while (i < a.size() || j < b.size()) {
        SnapRec r{};
        int64_t oldV = 0, newV = 0;
        bool takeA = j >= b.size() ||
            (i < a.size() && (a[i].statId < b[j].statId ||
                              (a[i].statId == b[j].statId && a[i].param <= b[j].param)));
        bool takeB = i >= a.size() ||
            (j < b.size() && (b[j].statId < a[i].statId ||
                              (b[j].statId == a[i].statId && b[j].param <= a[i].param)));
        if (takeA) { r = a[i]; oldV = a[i].value; ++i; }
        if (takeB) { r = b[j]; newV = b[j].value; ++j; }
        if (oldV != newV)
            std::snprintf(line, sizeof(line), "Stat %u StatParam %u: %lld -> %lld",
                          r.statId, r.param, static_cast<long long>(oldV),
                          static_cast<long long>(newV));
        else
            std::snprintf(line, sizeof(line), "Stat %u StatParam %u: %lld",
                          r.statId, r.param, static_cast<long long>(newV));
        g_ws.fn_UiTextOut(line);
    }
}

/* 1319 */ static int32_t AppendWideItemStatReport(void* /*ctx*/, void* item,
                                                   char* buf, size_t bufSize) {
    if (!item || !buf || bufSize == 0) return 0;
    size_t pos = 0;
    while (pos < bufSize && buf[pos] != '\0') ++pos;
    if (pos >= bufSize) return 0;

    std::string report;
    void* list = unit_statList(item);
    if (list) {
        uint8_t dc = unit_dataCtx(item);
        WideVec& arr = is_extended(list) ? sl_full(list) : sl_base(list);
        char line[160];
        for (int32_t i = 0; i < arr.count; ++i) {
            uint32_t s = stat_of(arr.data[i].key);
            uint32_t l = layer_of(arr.data[i].key);
            void* row = g_ws.fn_ItemStatCostRow(dc, s);
            const char* name = row ? cfld<const char*>(row, g_ws.f_isc_name) : nullptr;
            int32_t v = arr.data[i].value >> (row ? cfld<uint8_t>(row, g_ws.f_isc_valShift) : 0);
            if (l != 0)
                std::snprintf(line, sizeof(line), "%s (%u) %d",
                              name ? name : "?", l, v);
            else
                std::snprintf(line, sizeof(line), "%s %d", name ? name : "?", v);
            if (!report.empty()) report += '\n';
            report += line;
        }
    }

    size_t room = bufSize - pos - 1;
    size_t n = std::min(room, report.size());
    std::memcpy(buf + pos, report.data(), n);
    buf[pos + n] = '\0';
    return n == report.size() ? 1 : 0;
}

void ws_register_combat(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1298, "AssignWideMissileDamage", reinterpret_cast<void(*)(void)>(AssignWideMissileDamage)},
        {1299, "OnWideClientStatChanged", reinterpret_cast<void(*)(void)>(OnWideClientStatChanged)},
        {1300, "OnWideClientMonsterStatChanged", reinterpret_cast<void(*)(void)>(OnWideClientMonsterStatChanged)},
        {1301, "OnWideServerStatChanged", reinterpret_cast<void(*)(void)>(OnWideServerStatChanged)},
        {1312, "ApplyWideCrushingBlow", reinterpret_cast<void(*)(void)>(ApplyWideCrushingBlow)},
        {1313, "LogWideCrushingBlow", reinterpret_cast<void(*)(void)>(LogWideCrushingBlow)},
        {1315, "CaptureWideStatSnapshot", reinterpret_cast<void(*)(void)>(CaptureWideStatSnapshot)},
        {1316, "DrawWideStatSnapshotComparison", reinterpret_cast<void(*)(void)>(DrawWideStatSnapshotComparison)},
        {1319, "AppendWideItemStatReport", reinterpret_cast<void(*)(void)>(AppendWideItemStatReport)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
