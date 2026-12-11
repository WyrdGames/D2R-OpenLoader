/*
 * widestats_wire.cpp — §10: Wire formats (9 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace ws;

/* D2RLoader-owned packet buffers are plain byte arrays; wrap them in a
 * BitCur so the same LSB-first helpers serve every format. */
static BitCur bytes_cur(const uint8_t* data, int32_t byteLen) {
    BitCur c{};
    c.buf = const_cast<uint8_t*>(data);
    c.bitLen = byteLen * 8;
    return c;
}

static void write_varuint(BitCur& b, uint32_t v) {
    if (v <= 255) { bitcur_write(b, 0, 1); bitcur_write(b, v, 8); }
    else if (v <= 65535) { bitcur_write(b, 1, 1); bitcur_write(b, 0, 1); bitcur_write(b, v, 16); }
    else { bitcur_write(b, 1, 1); bitcur_write(b, 1, 1); bitcur_write(b, v, 32); }
}

static uint32_t read_varuint(BitCur& b) {
    if (bitcur_read(b, 1) == 0) return bitcur_read(b, 8);
    if (bitcur_read(b, 1) == 0) return bitcur_read(b, 16);
    return bitcur_read(b, 32);
}

/* §10.1 encoder; returns the total length or 0. */
static int32_t encode_item_stat_pkt(uint8_t* buf, uint32_t unitId,
                                    uint8_t flag, uint32_t statId,
                                    int32_t value, uint32_t layer) {
    if (statId >= 32768) return 0;
    std::memset(buf, 0, 32);
    buf[0] = 62;
    BitCur bb = bytes_cur(buf + 2, 30);
    write_varuint(bb, unitId);
    bitcur_write(bb, flag & 1u, 1);
    bitcur_write(bb, statId, 16);
    write_varuint(bb, static_cast<uint32_t>(value));
    bitcur_write(bb, layer, 32);
    int32_t padBits = (8 - (bb.pos % 8)) % 8;
    bitcur_write(bb, 0, padBits);
    if (bb.err) return 0;
    int32_t total = 2 + bb.pos / 8;
    buf[1] = static_cast<uint8_t>(total);
    return total;
}

namespace ws {

int32_t send_item_stat(void* client, void* item, uint8_t flag, uint32_t statId,
                       int32_t value, uint32_t layer) {
    if (!client || !item) return 0;
    uint8_t buf[32];
    int32_t len = encode_item_stat_pkt(buf, unit_id(item), flag, statId, value, layer);
    if (len <= 0) return 0;
    return g_ws.fn_SendToClient(client, buf, len);
}

} // namespace ws

/* 1330 */ static int32_t SendWideItemStatUpdate(void* client, void* item,
                                                uint8_t flag, uint32_t statId,
                                                int32_t value, uint32_t layer) {
    return send_item_stat(client, item, flag, statId, value, layer);
}

/* 1331 */ static int32_t AssignAndSendWideItemStatUpdate(void* item, void* client,
                                                         int32_t flag,
                                                         uint32_t statId,
                                                         int32_t value,
                                                         uint32_t layer) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem || statId >= 32768)
        return 0;
    unit_set(item, statId, layer, value);
    if (client)
        return send_item_stat(client, item, static_cast<uint8_t>(flag != 0),
                              statId, value, layer);
    return 1;
}

static void* current_client() {
    return g_ws.var_CurrentClient ? *g_ws.var_CurrentClient : nullptr;
}

/* 1333 */ static void ReceiveWideItemStatPacket(const uint8_t* pkt) {
    if (!pkt) return;
    int32_t len = pkt[1];
    if (len < 2 || len > 32 || pkt[0] != 62) return;
    BitCur bb = bytes_cur(pkt + 2, len - 2);
    uint32_t unitId = read_varuint(bb);
    uint32_t flag = bitcur_read(bb, 1);
    uint32_t statId = bitcur_read(bb, 16);
    uint32_t value = read_varuint(bb);
    uint32_t layer = bitcur_read(bb, 32);
    if (bb.err || statId > 32767) return;
    int32_t leftover = bb.bitLen - bb.pos;
    if (leftover > 7 || bitcur_read(bb, leftover) != 0) return;

    void* item = g_ws.fn_FindUnit(unitId, g_ws.c_UnitTypeItem);
    if (!item) return;
    void* client = current_client();

    if (statId == 204) {
        if (!client) return;
        int32_t shift = 0, mask = 0;
        if (!charge_split(unit_dataCtx(item), &shift, &mask)) return;
        uint32_t skillId = layer >> shift;
        if (skillId >= 32768) return;
        set_item_charges(item, skillId, layer & static_cast<uint32_t>(mask),
                         static_cast<int32_t>(value & 255));
        return;
    }

    void* list = unit_statList(item);
    bool wasBroken = list && eff_read(list, 72, 0) < 1;
    if (flag) unit_set(item, statId, layer, static_cast<int32_t>(value));
    if (!client) return;

    if (statId == 72) {
        if (flag && list && (eff_read(list, 72, 0) < 1) != wasBroken)
            g_ws.fn_ItemAppearanceChanged(item);
    } else if (statId == 70) {
        void* idata = fld<void*>(item, g_ws.f_unit_itemData);
        if (value > 0 && idata &&
            (fld<uint32_t>(idata, g_ws.f_idata_flags) & g_ws.c_ItemStackNotifyFlag))
            g_ws.fn_ItemNotify(item, g_ws.c_ItemNotifyStackRefresh, 0);
    } else {
        g_ws.fn_ItemAppearanceChanged(item);
    }
}

/* ── Wide stat run (§10, shared by §10.4–§10.6) ───────────────────────── */

static bool row_send_widths(void* row, int32_t* sb, int32_t* spb) {
    *sb = cfld<uint8_t>(row, g_ws.f_isc_sendBits);
    *spb = cfld<uint8_t>(row, g_ws.f_isc_sendParamBits);
    return *sb >= 1 && *sb <= 32 && *spb >= 0 && *spb <= 32;
}

static bool decode_run(BitCur& c, uint8_t dc, std::vector<WideEntry>& out) {
    int32_t rowCount = isc_row_count(dc);
    for (;;) {
        uint32_t s = bitcur_read(c, 16);
        if (c.err) return false;
        if (s == 65535) return true;
        if (s >= 32768 || static_cast<int32_t>(s) >= rowCount) return false;
        void* row = g_ws.fn_ItemStatCostRow(dc, s);
        if (!row) return false;
        int32_t sb = 0, spb = 0;
        if (!row_send_widths(row, &sb, &spb)) return false;
        uint32_t layer = spb != 0 ? bitcur_read(c, 32) : 0;
        uint32_t raw = bitcur_read(c, sb);
        if (c.err) return false;
        if (sb < 32 && is_signed_stat(row) && (raw & (1u << (sb - 1))))
            raw |= ~0u << sb;
        if (static_cast<int32_t>(out.size()) >= g_ws.c_WideStatSectionMaxRecords)
            return false;
        out.push_back({make_key(s, layer), static_cast<int32_t>(raw), 0});
    }
}

static int32_t clamp_send(int32_t v, int32_t sb, bool isSigned) {
    if (sb >= 32) return v;
    if (isSigned) {
        int32_t lo = -(1 << (sb - 1));
        int32_t hi = (1 << (sb - 1)) - 1;
        return std::clamp(v, lo, hi);
    }
    if (v <= 0) return 0;
    uint32_t mx = (sb == 31) ? 0x7FFFFFFFu : ((1u << sb) - 1);
    return static_cast<uint32_t>(v) > mx ? static_cast<int32_t>(mx) : v;
}

/* ── §10.4 state-stat send ────────────────────────────────────────────── */

static bool send_state_packet(void* unit, void* client, int32_t stateId,
                              uint8_t dc, int32_t rowCount) {
    int32_t utype = unit_type(unit);
    if (utype > g_ws.c_UnitTypeMaxForStateSend) return false;
    uint8_t pkt[256] = {};
    pkt[0] = 168;
    pkt[1] = static_cast<uint8_t>(utype);
    pkt[3] = static_cast<uint8_t>(stateId & 0xFF);
    pkt[4] = static_cast<uint8_t>((stateId >> 8) & 0xFF);
    uint32_t uid = unit_id(unit);
    std::memcpy(&pkt[5], &uid, 4);

    BitCur bb = bytes_cur(pkt + 9, 244);
    if (void* mod = g_ws.fn_FindStateList(unit, stateId)) {
        WideVec& base = sl_base(mod);
        for (int64_t i = 0; i < base.count; ++i) {
            uint32_t s = stat_of(base.data[i].key);
            if (s >= 32768 || static_cast<int32_t>(s) >= rowCount) return false;
            void* row = g_ws.fn_ItemStatCostRow(dc, s);
            if (!row) return false;
            int32_t sb = cfld<uint8_t>(row, g_ws.f_isc_sendBits);
            if (sb == 0) continue;
            int32_t spb = 0;
            if (!row_send_widths(row, &sb, &spb)) return false;
            bitcur_write(bb, s, 16);
            if (spb != 0) bitcur_write(bb, layer_of(base.data[i].key), 32);
            int32_t v = clamp_send(base.data[i].value, sb,
                                   is_signed_stat(row));
            bitcur_write(bb, static_cast<uint32_t>(v), sb);
        }
    }
    bitcur_write(bb, 0xFFFF, 16);
    if (bb.err) return false;
    int32_t length = (bb.pos + 7) / 8 + 9;
    pkt[2] = static_cast<uint8_t>(length);
    g_ws.fn_SendToClient(client, pkt, length);
    return true;
}

static bool state_bit(const uint32_t* words, int32_t stateId) {
    return (words[stateId / 32] >> (stateId % 32)) & 1u;
}

static int32_t send_state_stats(void* unit, void* client, bool all) {
    if (!unit || !client || gate_closed(Gate::StateSend)) return 0;
    void* list = unit_statList(unit);
    if (!list) return 0;
    uint8_t dc = unit_dataCtx(unit);
    int32_t n = g_ws.fn_StatesRowCount ? g_ws.fn_StatesRowCount(dc) : 0;
    int32_t rowCount = isc_row_count(dc);
    if (n <= 0 || rowCount <= 0 || n > 32768) return 0;
    const size_t words = static_cast<size_t>(n + 31) / 32;
    if (g_ws.c_StateBitsetMaxWords <= 0 ||
        words > static_cast<size_t>(g_ws.c_StateBitsetMaxWords))
        return 0;

    const uint32_t* active = cfld_ptr<uint32_t>(list, g_ws.f_sl_activeStates);
    if (!active) return 0;
    // The changed-state words follow the active-state words inline in the list.
    const uint32_t* visit = all ? active : active + words;

    for (int32_t stateId = 0; stateId < n; ++stateId) {
        if (!state_bit(visit, stateId)) continue;
        void* srow = g_ws.fn_StatesRow(dc, stateId);
        if (srow && (cfld<uint8_t>(srow, g_ws.f_statesrow_flags) & g_ws.c_StatesFlagNoSend)) continue;
        if (!state_bit(active, stateId)) {
            g_ws.fn_SendStateOff(client, unit_type(unit), unit_id(unit), stateId);
            continue;
        }
        if (!send_state_packet(unit, client, stateId, dc, rowCount)) return 0;
    }
    return 1;
}

/* 1334 */ static int32_t SendAllWideStateStats(void* unit, void* client) {
    return send_state_stats(unit, client, true);
}

/* 1335 */ static int32_t SendChangedWideStateStats(void* unit, void* client) {
    return send_state_stats(unit, client, false);
}

/* 1336 */ static void ReceiveWideStateStatPacket(const uint8_t* pkt) {
    if (!pkt || pkt[0] != 168) return;
    int32_t len = pkt[2];
    if (len < 11 || len > 253) return;
    int32_t utype = pkt[1];
    if (utype > g_ws.c_UnitTypeMaxForStateSend) return;
    int32_t stateId = static_cast<int32_t>(pkt[3]) | (static_cast<int32_t>(pkt[4]) << 8);
    if (stateId >= 32768) return;
    uint32_t uid;
    std::memcpy(&uid, &pkt[5], 4);
    void* unit = g_ws.fn_FindClientUnit(uid, utype);
    if (!unit) return;
    uint8_t dc = unit_dataCtx(unit);
    if (stateId >= g_ws.fn_StatesRowCount(dc)) return;

    BitCur bb = bytes_cur(pkt + 9, len - 9);
    std::vector<WideEntry> entries;
    if (!decode_run(bb, dc, entries)) return;
    int32_t leftover = bb.bitLen - bb.pos;
    if (leftover > 7 || bitcur_read(bb, leftover) != 0) return;

    g_ws.fn_ClientStateBegin(unit, stateId);

    void* mod = nullptr;
    bool created = false;
    for (size_t i = 0; i < entries.size(); ++i) {
        uint32_t s = stat_of(entries[i].key);
        int32_t old = 0;
        if (i == 0) {
            mod = g_ws.fn_FindStateList(unit, stateId);
            if (mod) {
                old = read_with_fmin(mod, s, layer_of(entries[i].key), dc, true);
            } else {
                mod = g_ws.fn_CreateStatList(0, 0, utype, uid);
                if (!mod) break;
                created = true;
                fld<int32_t>(mod, g_ws.f_sl_stateId) = stateId;
                attach_list(mod, unit_statList(unit), unit, true, dc);
            }
        }
        if (i != 0 || created) old = (s == 172) ? 4 : 0;
        uint64_t key = entries[i].key;
        if (!((key >> 47) & 1))
            list_set(dc, mod, s, layer_of(key), entries[i].value, nullptr);
        void* row = g_ws.fn_ItemStatCostRow(dc, s);
        if (s == 172)
            g_ws.fn_ClientAlignmentChanged(unit, old, static_cast<uint8_t>(entries[i].value));
        if (row && isc_client_refresh(row))
            g_ws.fn_ClientRefreshUnit(unit);
    }

    g_ws.fn_ClientStateEnd(unit, stateId);
}

/* ── §10.6 monster stat section ───────────────────────────────────────── */

static bool stream_pre(void* s, int32_t maxBitLen) {
    if (!s || !fld<uint8_t*>(s, g_ws.f_bs_buffer)) return false;
    if (fld<int32_t>(s, g_ws.f_bs_error)) return false;
    int32_t bitLen = fld<int32_t>(s, g_ws.f_bs_bitLen);
    int32_t byteCur = fld<int32_t>(s, g_ws.f_bs_byteCursor);
    int32_t bitCur = fld<int32_t>(s, g_ws.f_bs_bitCursor);
    if (bitLen < 0 || bitLen >= maxBitLen) return false;
    if (byteCur < 0 || byteCur >= g_ws.c_WideStatSectionMaxBytes) return false;
    if (bitCur < 0 || bitCur >= 8) return false;
    return byteCur * 8 + bitCur <= bitLen;
}

static void* monster_section_list(void* unit) {
    return g_ws.fn_FindModifierList(unit, 0, g_ws.c_StatListFlagMonsterSection);
}

/* Reads the section at c without applying it. */
static bool read_section(BitCur& c, uint8_t dc, std::vector<WideEntry>& out) {
    uint32_t present = bitcur_read(c, 1);
    if (c.err) return false;
    if (present && !decode_run(c, dc, out)) return false;
    int32_t leftover = c.bitLen - c.pos;
    if (leftover < 0 || leftover > 7) return false;
    return bitcur_read(c, leftover) == 0 && !c.err;
}

/* 1338 */ static int32_t AppendWideMonsterStatSection(void* unit, void* w) {
    if (!unit || !w) return 0;
    if (!stream_pre(w, g_ws.c_WideStatSectionMaxBits + g_ws.c_WideStatSectionWriterMargin))
        return 0;
    uint8_t dc = unit_dataCtx(unit);
    int32_t rowCount = isc_row_count(dc);

    struct Inc { uint32_t s; uint32_t l; int32_t v; int32_t sb; int32_t spb; };
    std::vector<Inc> inc;
    if (void* list = monster_section_list(unit)) {
        WideVec& base = sl_base(list);
        for (int64_t i = 0; i < base.count; ++i) {
            uint32_t s = stat_of(base.data[i].key);
            uint32_t l = layer_of(base.data[i].key);
            if (s >= 32768 || static_cast<int32_t>(s) >= rowCount) return 0;
            void* row = g_ws.fn_ItemStatCostRow(dc, s);
            if (!row) return 0;
            int32_t sb = cfld<uint8_t>(row, g_ws.f_isc_sendBits);
            if (!isc_send_other(row) || sb == 0) continue;
            int32_t spb = cfld<uint8_t>(row, g_ws.f_isc_sendParamBits);
            if (sb > 32 || sb < 0 || spb > 32 || spb < 0) return 0;
            if (l != 0 && spb == 0) return 0;
            inc.push_back({s, l, base.data[i].value, sb, spb});
        }
    }

    BitCur c = bitcur_load(w);
    int64_t size = 1;
    if (!inc.empty()) {
        for (auto& e : inc) size += 16 + (e.spb != 0 ? 32 : 0) + e.sb;
        size += 16;
    }
    if (size > c.bitLen - c.pos || c.pos + size > g_ws.c_WideStatSectionMaxBits)
        return 0;

    bitcur_write(c, inc.empty() ? 0u : 1u, 1);
    for (auto& e : inc) {
        bitcur_write(c, e.s, 16);
        if (e.spb != 0) bitcur_write(c, e.l, 32);
        bitcur_write(c, static_cast<uint32_t>(e.v), e.sb);
    }
    if (!inc.empty()) bitcur_write(c, 0xFFFF, 16);
    if (c.err) return 0;
    bitcur_commit(w, c);
    return 1;
}

/* 1339 */ static int32_t ReadWideMonsterStatSection(void* unit, void* r) {
    if (!unit || !r) return 0;
    if (!stream_pre(r, g_ws.c_WideStatSectionMaxBits)) return 0;
    uint8_t dc = unit_dataCtx(unit);
    BitCur c = bitcur_load(r);
    std::vector<WideEntry> entries;
    if (!read_section(c, dc, entries)) return 0;

    if (!entries.empty()) {
        int32_t rowCount = isc_row_count(dc);
        for (auto& e : entries) {
            uint32_t s = stat_of(e.key);
            if (s >= 32768 || static_cast<int32_t>(s) >= rowCount) return 0;
        }
        void* list = monster_section_list(unit);
        if (!list) {
            list = g_ws.fn_CreateStatList(g_ws.c_StatListCreateMonsterSection, 0,
                                          unit_type(unit), unit_id(unit));
            if (!list) return 0;
        }
        if (!sl_parent(list)) {
            fld<int32_t>(list, g_ws.f_sl_stateId) = 0;
            attach_list(list, unit_statList(unit), unit, true, dc);
        }
        for (auto& e : entries) {
            uint64_t key = e.key & 0x7FFFFFFFFFFFull;
            list_set(dc, list, stat_of(key), layer_of(key), e.value, nullptr);
        }
    }
    bitcur_commit(r, c);
    return 1;
}

/* ── §10.7 monster spawn validation ───────────────────────────────────── */

/* Reads the spawn header the way the game does; false on any overrun. */
static bool skip_spawn_header(BitCur& c, const uint8_t* counts) {
    bitcur_read(c, 4);
    if (bitcur_read(c, 1)) {
        if (!counts) return false;
        for (int32_t i = 0; i < 16; ++i) {
            const uint32_t n = counts[i];
            int32_t width = 1;
            if (n > 2) {
                width = 0;
                for (uint32_t v = n - 1; v; v >>= 1) ++width;
            }
            bitcur_read(c, width);
        }
    }
    if (bitcur_read(c, 1)) {
        uint32_t flags = 0;
        for (int32_t i = 0; i < 7; ++i) flags |= bitcur_read(c, 1) << i;
        if (flags & 4) bitcur_read(c, 16);
        int32_t reads = 0;
        while (reads < 10 && bitcur_read(c, 8) != 0 && !c.err) ++reads;
        if (reads == 10) return false;
        bitcur_read(c, 16);
        if (bitcur_read(c, 1)) bitcur_read(c, 32);
    }
    if (bitcur_read(c, 1)) {
        bitcur_read(c, 2);
        bitcur_read(c, 2);
        bitcur_read(c, 4);
        bitcur_read(c, 1);
    }
    if (bitcur_read(c, 1)) bitcur_read(c, 31);
    return !c.err;
}

/* The unit's data context from the local player, else the launch parameters. */
static bool spawn_data_ctx(uint8_t& dc) {
    if (void* player = g_ws.fn_PlayerByIndex(g_ws.fn_LocalPlayerIndex())) {
        dc = unit_dataCtx(player);
        return true;
    }
    if (const void* launch = g_ws.fn_LaunchParameters()) {
        dc = cfld<uint8_t>(launch, g_ws.f_launch_dataCtx);
        return true;
    }
    return false;
}

/* 1337 */ static int32_t ValidateWideMonsterSpawnPacket(const uint8_t* pkt) {
    if (!pkt || pkt[0] != static_cast<uint8_t>(g_ws.c_MonsterSpawnPacketId))
        return 0;
    const int32_t totalLen = pkt[g_ws.c_MonsterSpawnLengthOffset];
    if (totalLen < g_ws.c_MonsterSpawnMinLength ||
        totalLen > g_ws.c_MonsterSpawnMaxLength) return 0;
    if (g_ws.c_MonsterSpawnHeaderStart >= totalLen) return 0;

    uint8_t dc = 0;
    if (!spawn_data_ctx(dc)) return 0;

    const int32_t width = g_ws.c_MonsterSpawnClassWidth;
    if (width < 1 || width > 4) return 0;
    uint32_t raw = 0;
    for (int32_t i = 0; i < width; ++i)
        raw |= static_cast<uint32_t>(pkt[g_ws.c_MonsterSpawnClassOffset + i]) << (8 * i);
    // The class is a signed field of the packet's width.
    const int32_t shift = 32 - 8 * width;
    const int32_t monClass = static_cast<int32_t>(raw << shift) >> shift;
    if (monClass < 0 ||
        static_cast<uint64_t>(monClass) >= static_cast<uint64_t>(table_row_count(dc, g_ws.f_dt_monStatsCount)))
        return 0;

    const uint8_t* counts = nullptr;
    if (void* m2 = g_ws.fn_MonStats2RowOfClass(dc, monClass))
        counts = cfld_ptr<uint8_t>(m2, g_ws.f_monstats2row_componentCounts);

    BitCur c = bytes_cur(pkt + g_ws.c_MonsterSpawnHeaderStart, totalLen - g_ws.c_MonsterSpawnHeaderStart);
    if (!skip_spawn_header(c, counts)) return 0;
    if (c.bitLen >= g_ws.c_WideStatSectionMaxBits || c.pos / 8 >= g_ws.c_WideStatSectionMaxBytes)
        return 0;

    std::vector<WideEntry> entries;
    return read_section(c, dc, entries) ? 1 : 0;
}

void ws_register_wire(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1330, "SendWideItemStatUpdate", reinterpret_cast<void(*)(void)>(SendWideItemStatUpdate)},
        {1331, "AssignAndSendWideItemStatUpdate", reinterpret_cast<void(*)(void)>(AssignAndSendWideItemStatUpdate)},
        {1333, "ReceiveWideItemStatPacket", reinterpret_cast<void(*)(void)>(ReceiveWideItemStatPacket)},
        {1334, "SendAllWideStateStats", reinterpret_cast<void(*)(void)>(SendAllWideStateStats)},
        {1335, "SendChangedWideStateStats", reinterpret_cast<void(*)(void)>(SendChangedWideStateStats)},
        {1336, "ReceiveWideStateStatPacket", reinterpret_cast<void(*)(void)>(ReceiveWideStateStatPacket)},
        {1337, "ValidateWideMonsterSpawnPacket", reinterpret_cast<void(*)(void)>(ValidateWideMonsterSpawnPacket)},
        {1338, "AppendWideMonsterStatSection", reinterpret_cast<void(*)(void)>(AppendWideMonsterStatSection)},
        {1339, "ReadWideMonsterStatSection", reinterpret_cast<void(*)(void)>(ReadWideMonsterStatSection)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
