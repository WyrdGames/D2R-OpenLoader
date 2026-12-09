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

using namespace ws;

struct BitBuf {
    uint8_t* data;
    int32_t  byteLen;
    int32_t  bitPos;
    bool     error;
};

static void bw_init(BitBuf& b, uint8_t* data, int32_t byteLen) {
    b.data = data; b.byteLen = byteLen; b.bitPos = 0; b.error = false;
}

static void bw_write(BitBuf& b, uint32_t val, int32_t bits) {
    for (int32_t i = 0; i < bits; ++i) {
        int32_t byteIdx = b.bitPos / 8;
        int32_t bitIdx = b.bitPos % 8;
        if (byteIdx >= b.byteLen) { b.error = true; return; }
        if (bitIdx == 0) b.data[byteIdx] = 0;
        if (val & (1u << i)) b.data[byteIdx] |= static_cast<uint8_t>(1u << bitIdx);
        ++b.bitPos;
    }
}

static uint32_t br_read(BitBuf& b, int32_t bits) {
    uint32_t val = 0;
    for (int32_t i = 0; i < bits; ++i) {
        int32_t byteIdx = b.bitPos / 8;
        int32_t bitIdx = b.bitPos % 8;
        if (byteIdx >= b.byteLen) { b.error = true; return val; }
        if (b.data[byteIdx] & (1u << bitIdx)) val |= (1u << i);
        ++b.bitPos;
    }
    return val;
}

static void write_varuint(BitBuf& b, uint32_t v) {
    if (v <= 255) { bw_write(b, 0, 1); bw_write(b, v, 8); }
    else if (v <= 65535) { bw_write(b, 1, 1); bw_write(b, 0, 1); bw_write(b, v, 16); }
    else { bw_write(b, 1, 1); bw_write(b, 1, 1); bw_write(b, v, 32); }
}

static uint32_t read_varuint(BitBuf& b) {
    if (br_read(b, 1) == 0) return br_read(b, 8);
    if (br_read(b, 1) == 0) return br_read(b, 16);
    return br_read(b, 32);
}

static int32_t encode_item_stat_pkt(uint8_t* buf, uint32_t unitId,
                                    uint8_t flag, uint32_t statId,
                                    int32_t value, uint32_t layer) {
    if (statId >= 32768) return 0;
    std::memset(buf, 0, 32);
    buf[0] = 62;
    BitBuf bb;
    bw_init(bb, buf + 2, 30);
    write_varuint(bb, unitId);
    bw_write(bb, flag, 1);
    bw_write(bb, statId, 16);
    write_varuint(bb, static_cast<uint32_t>(value));
    bw_write(bb, layer, 32);
    int32_t padBits = (8 - (bb.bitPos % 8)) % 8;
    if (padBits) bw_write(bb, 0, padBits);
    if (bb.error) return 0;
    int32_t byteLen = (bb.bitPos + 7) / 8;
    int32_t total = 2 + byteLen;
    buf[1] = static_cast<uint8_t>(total);
    return total;
}

/* 1330 */ static int32_t SendWideItemStatUpdate(void* client, void* item,
                                                uint8_t flag, uint32_t statId,
                                                int32_t value, uint32_t layer) {
    if (!client || !item) return 0;
    uint8_t buf[32];
    int32_t len = encode_item_stat_pkt(buf, unit_id(item), flag, statId, value, layer);
    if (len <= 0) return 0;
    return g_ws.fn_SendToClient(client, buf, len);
}

/* 1331 */ static int32_t AssignAndSendWideItemStatUpdate(void* item, void* client,
                                                         int32_t flag,
                                                         uint32_t statId,
                                                         int32_t value,
                                                         uint32_t layer) {
    if (!item || unit_type(item) != g_ws.c_UnitTypeItem || statId >= 32768)
        return 0;
    unit_set(item, statId, layer, value);
    if (client) return SendWideItemStatUpdate(client, item, static_cast<uint8_t>(flag),
                                              statId, value, layer);
    return 1;
}

/* 1333 */ static void ReceiveWideItemStatPacket(const uint8_t* pkt) {
    if (!pkt) return;
    int32_t len = pkt[1];
    if (len < 2 || len > 32) return;
    if (pkt[0] != 62) return;
    BitBuf bb;
    bw_init(bb, const_cast<uint8_t*>(pkt + 2), len - 2);
    uint32_t unitId = read_varuint(bb);
    uint32_t flag = br_read(bb, 1);
    uint32_t statId = br_read(bb, 16);
    uint32_t value = read_varuint(bb);
    uint32_t layer = br_read(bb, 32);
    if (bb.error) return;
    int32_t leftover = (len - 2) * 8 - bb.bitPos;
    if (leftover > 7) return;
    for (int32_t i = 0; i < leftover; ++i)
        if (br_read(bb, 1) != 0) return;
    if (statId > 32767) return;

    void* item = g_ws.fn_FindUnit(unitId, g_ws.c_UnitTypeItem);
    if (!item) return;

    if (statId == 204) {
        return;
    }

    if (flag) unit_set(item, statId, layer, static_cast<int32_t>(value));

    if (statId == 72 && flag) g_ws.fn_ItemAppearanceChanged(item);
    else if (statId == 70 && value > 0) g_ws.fn_ItemNotify(item, g_ws.c_ItemNotifyStackRefresh, 0);
    else g_ws.fn_ItemAppearanceChanged(item);
}

/* 1334 */ static int32_t SendAllWideStateStats(void* unit, void* client) {
    if (!unit || !client) return 0;
    void* list = unit_statList(unit);
    if (!list) return 0;
    uint8_t dc = unit_dataCtx(unit);
    int32_t utype = unit_type(unit);
    uint32_t uid = unit_id(unit);

    void* activeStates = fld<void*>(list, g_ws.f_sl_activeStates);
    if (!activeStates) return 0;

    int32_t statesCount = 256;
    for (int32_t stateId = 0; stateId < statesCount; ++stateId) {
        if (!g_ws.fn_StateBitsetTest(activeStates, stateId)) continue;
        void* srow = g_ws.fn_StatesRow(dc, stateId);
        if (srow && cfld<int32_t>(srow, g_ws.f_statesrow_noSend)) continue;

        void* mod = g_ws.fn_FindStateList(unit, stateId);
        if (!mod) {
            g_ws.fn_SendStateOff(client, utype, uid, stateId);
            continue;
        }

        if (utype > g_ws.c_UnitTypeMaxForStateSend) return 0;

        uint8_t pkt[256] = {};
        pkt[0] = 168;
        pkt[1] = static_cast<uint8_t>(utype);
        pkt[3] = static_cast<uint8_t>(stateId & 0xFF);
        pkt[4] = static_cast<uint8_t>((stateId >> 8) & 0xFF);
        std::memcpy(&pkt[5], &uid, 4);

        BitBuf bb;
        bw_init(bb, pkt + 9, 244);
        WideVec& base = sl_base(mod);
        for (int32_t i = 0; i < base.count; ++i) {
            uint32_t s = stat_of(base.data[i].key);
            if (s >= 32768) return 0;
            void* row = g_ws.fn_ItemStatCostRow(dc, s);
            if (!row) return 0;
            int32_t sb = cfld<int32_t>(row, g_ws.f_isc_sendBits);
            if (sb == 0) continue;
            int32_t spb = cfld<int32_t>(row, g_ws.f_isc_sendParamBits);
            bw_write(bb, s, 16);
            if (spb != 0) bw_write(bb, layer_of(base.data[i].key), 32);
            int32_t v = base.data[i].value;
            if (sb < 32) {
                if (cfld<int32_t>(row, g_ws.f_isc_Signed)) {
                    int32_t lo = -(1 << (sb - 1));
                    int32_t hi = (1 << (sb - 1)) - 1;
                    v = std::clamp(v, lo, hi);
                } else {
                    if (v <= 0) v = 0;
                    else if (v > ((1 << sb) - 1)) v = (1 << sb) - 1;
                }
            }
            bw_write(bb, static_cast<uint32_t>(v), sb);
        }
        bw_write(bb, 0xFFFF, 16);
        if (bb.error) return 0;

        int32_t totalBits = bb.bitPos;
        int32_t totalBytes = (totalBits + 7) / 8 + 9;
        pkt[2] = static_cast<uint8_t>(totalBytes);
        g_ws.fn_SendToClient(client, pkt, totalBytes);
    }
    return 1;
}

/* 1335 */ static int32_t SendChangedWideStateStats(void* unit, void* client) {
    if (!unit || !client) return 0;
    void* list = unit_statList(unit);
    if (!list) return 0;

    void* changedStates = fld<void*>(list, g_ws.f_sl_changedStates);
    void* activeStates = fld<void*>(list, g_ws.f_sl_activeStates);
    if (!changedStates) return 0;

    uint8_t dc = unit_dataCtx(unit);
    int32_t utype = unit_type(unit);
    uint32_t uid = unit_id(unit);
    int32_t statesCount = 256;
    for (int32_t stateId = 0; stateId < statesCount; ++stateId) {
        if (!g_ws.fn_StateBitsetTest(changedStates, stateId)) continue;
        void* srow = g_ws.fn_StatesRow(dc, stateId);
        if (srow && cfld<int32_t>(srow, g_ws.f_statesrow_noSend)) continue;

        bool active = g_ws.fn_StateBitsetTest(activeStates, stateId) != 0;
        if (!active) {
            g_ws.fn_SendStateOff(client, utype, uid, stateId);
            continue;
        }

        if (utype > g_ws.c_UnitTypeMaxForStateSend) return 0;

        void* mod = g_ws.fn_FindStateList(unit, stateId);
        uint8_t pkt[256] = {};
        pkt[0] = 168;
        pkt[1] = static_cast<uint8_t>(utype);
        pkt[3] = static_cast<uint8_t>(stateId & 0xFF);
        pkt[4] = static_cast<uint8_t>((stateId >> 8) & 0xFF);
        std::memcpy(&pkt[5], &uid, 4);

        BitBuf bb;
        bw_init(bb, pkt + 9, 244);
        if (mod) {
            WideVec& base = sl_base(mod);
            for (int32_t i = 0; i < base.count; ++i) {
                uint32_t s = stat_of(base.data[i].key);
                if (s >= 32768) return 0;
                void* row = g_ws.fn_ItemStatCostRow(dc, s);
                if (!row) return 0;
                int32_t sb = cfld<int32_t>(row, g_ws.f_isc_sendBits);
                if (sb == 0) continue;
                int32_t spb = cfld<int32_t>(row, g_ws.f_isc_sendParamBits);
                bw_write(bb, s, 16);
                if (spb != 0) bw_write(bb, layer_of(base.data[i].key), 32);
                int32_t v = base.data[i].value;
                if (sb < 32) {
                    if (cfld<int32_t>(row, g_ws.f_isc_Signed)) {
                        int32_t lo = -(1 << (sb - 1));
                        int32_t hi = (1 << (sb - 1)) - 1;
                        v = std::clamp(v, lo, hi);
                    } else {
                        if (v <= 0) v = 0;
                        else if (v > ((1 << sb) - 1)) v = (1 << sb) - 1;
                    }
                }
                bw_write(bb, static_cast<uint32_t>(v), sb);
            }
        }
        bw_write(bb, 0xFFFF, 16);
        if (bb.error) return 0;
        int32_t totalBits = bb.bitPos;
        int32_t totalBytes = (totalBits + 7) / 8 + 9;
        pkt[2] = static_cast<uint8_t>(totalBytes);
        g_ws.fn_SendToClient(client, pkt, totalBytes);
    }
    return 1;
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
    BitBuf bb;
    bw_init(bb, const_cast<uint8_t*>(pkt + 9), len - 9);

    struct Entry { uint32_t statId; uint32_t layer; int32_t value; };
    Entry entries[512];
    int32_t entryCount = 0;

    while (!bb.error) {
        uint32_t s = br_read(bb, 16);
        if (bb.error) return;
        if (s == 0xFFFF) break;
        if (s >= 32768) return;
        void* row = g_ws.fn_ItemStatCostRow(dc, s);
        if (!row) return;
        int32_t spb = cfld<int32_t>(row, g_ws.f_isc_sendParamBits);
        uint32_t layer = 0;
        if (spb != 0) layer = br_read(bb, 32);
        int32_t sb = cfld<int32_t>(row, g_ws.f_isc_sendBits);
        if (sb < 1 || sb > 32) return;
        uint32_t raw = br_read(bb, sb);
        int32_t value = static_cast<int32_t>(raw);
        if (sb < 32 && cfld<int32_t>(row, g_ws.f_isc_Signed)) {
            if (raw & (1u << (sb - 1)))
                value |= static_cast<int32_t>(~0u << sb);
        }
        if (entryCount < 512) entries[entryCount++] = {s, layer, value};
    }

    int32_t leftover = (len - 9) * 8 - bb.bitPos;
    if (leftover > 7) return;
    for (int32_t i = 0; i < leftover; ++i)
        if (br_read(bb, 1) != 0) return;

    g_ws.fn_ClientStateBegin(unit, stateId);

    void* mod = nullptr;
    for (int32_t i = 0; i < entryCount; ++i) {
        if (i == 0) {
            mod = g_ws.fn_FindStateList(unit, stateId);
            if (!mod) {
                mod = g_ws.fn_CreateStatList(0, 0, utype, uid);
                if (!mod) break;
                fld<int32_t>(mod, g_ws.f_sl_stateId) = stateId;
                attach_list(mod, unit_statList(unit), unit, true, dc);
            }
        }
        uint64_t key = make_key(entries[i].statId, entries[i].layer);
        if (!((key >> 47) & 1))
            list_set(dc, mod, entries[i].statId, entries[i].layer,
                     entries[i].value, nullptr);

        if (entries[i].statId == 172) {
            int32_t old = (i == 0 && mod) ? eff_read(mod, 172, 0) : 4;
            g_ws.fn_ClientAlignmentChanged(unit, old, static_cast<uint8_t>(entries[i].value));
            void* row = g_ws.fn_ItemStatCostRow(dc, 172);
            if (row && cfld<int32_t>(row, g_ws.f_isc_clientRefresh))
                g_ws.fn_ClientRefreshUnit(unit);
        } else {
            void* row = g_ws.fn_ItemStatCostRow(dc, entries[i].statId);
            if (row && cfld<int32_t>(row, g_ws.f_isc_clientRefresh))
                g_ws.fn_ClientRefreshUnit(unit);
        }
    }

    g_ws.fn_ClientStateEnd(unit, stateId);
}

/* 1337 */ static int32_t ValidateWideMonsterSpawnPacket(const uint8_t* pkt) {
    if (!pkt || pkt[0] != static_cast<uint8_t>(g_ws.c_MonsterSpawnPacketId))
        return 0;
    int32_t totalLen = pkt[g_ws.c_MonsterSpawnLengthOffset];
    if (totalLen < g_ws.c_MonsterSpawnMinLength ||
        totalLen > g_ws.c_MonsterSpawnMaxLength) return 0;
    return 1;
}

/* 1338 */ static int32_t AppendWideMonsterStatSection(void* unit, void* w) {
    if (!unit || !w) return 0;
    return 1;
}

/* 1339 */ static int32_t ReadWideMonsterStatSection(void* unit, void* r) {
    if (!unit || !r) return 0;
    return 1;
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
