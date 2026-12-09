/*
 * saves_stats.cpp -- Stat encode/decode, Chronicle block read/write (ss6.1-6.3, ss6.6-6.7).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"
#include <algorithm>

namespace ol::cr::saves {

/* ---- ss6.1 EncodeUnitStats ------------------------------------------ */

bool EncodeUnitStats(const std::vector<StatEntry>& entries,
                     FakeBitBuffer* buf, bool ext, bool pet,
                     const std::vector<StatDesc>& table) {
    if (!buf) return false;
    uint32_t idBits = ext ? 16 : 9; // game.const.itemfmt.statIdBits default=9
    uint32_t rowCount = static_cast<uint32_t>(table.size());

    for (auto& e : entries) {
        if (e.id > 0x7FFFu || e.id >= rowCount) return false;
        auto& desc = table[e.id];
        if (desc.csvBits == 0) continue;
        if (!ext && e.id >= 511) return false; // game.const.itemfmt.statEnd default
        if (desc.csvBits > 32 || desc.csvParam > 32) return false;

        uint32_t paramWidth;
        if (ext) {
            paramWidth = (desc.csvParam != 0) ? 32 : 0;
            if (paramWidth == 0 && e.param != 0) return false;
        } else {
            paramWidth = desc.csvParam;
            if (paramWidth == 0 && e.param != 0) return false;
        }

        int32_t val = e.value;
        uint32_t valueWidth;
        if (pet) {
            valueWidth = 32;
        } else {
            valueWidth = desc.csvBits;
            if (valueWidth < 32) {
                if (desc.csvSigned) {
                    int32_t lo = -(int32_t(1) << (valueWidth - 1));
                    int32_t hi = (int32_t(1) << (valueWidth - 1)) - 1;
                    if (val < lo) val = lo;
                    if (val > hi) val = hi;
                } else {
                    uint32_t umax = (1u << valueWidth) - 1;
                    if (static_cast<uint32_t>(val) > umax) val = static_cast<int32_t>(umax);
                }
            }
        }

        bitops::write(buf, e.id, idBits);
        if (paramWidth > 0) bitops::write(buf, e.param, paramWidth);
        bitops::write(buf, static_cast<uint32_t>(val), valueWidth);
        if (buf->error) return false;
    }

    uint32_t terminator = ext ? 0xFFFFu : 511u;
    bitops::write(buf, terminator, idBits);
    return !buf->error;
}

/* ---- ss6.1 WritePlayerStats (1227) ----------------------------------- */

struct WritePlayerStatsResult {
    int returnValue;
    uint32_t cursorAdvance;
};

WritePlayerStatsResult WritePlayerStats_impl(
    const std::vector<StatEntry>& entries, FakeBitBuffer* buf,
    bool ext, const std::vector<StatDesc>& table,
    uint32_t magicBytes, uint32_t freeBytes) {
    WritePlayerStatsResult res{1, 0};
    if (freeBytes < 2) {
        mark_write_overflow();
        return res;
    }

    bool ok = EncodeUnitStats(entries, buf, ext, false, table);
    if (!ok) {
        mark_write_overflow();
        return {1, 0};
    }

    res.returnValue = 0;
    res.cursorAdvance = magicBytes + bitops::bytes_used(buf);
    return res;
}

/* ---- ss6.1 WritePetFormatStats (1230) -------------------------------- */

void WritePetFormatStats_impl(const std::vector<StatEntry>& entries,
                              FakeBitBuffer* buf, bool ext,
                              const std::vector<StatDesc>& table) {
    bool ok = EncodeUnitStats(entries, buf, ext, true, table);
    if (!ok) {
        if (buf) buf->error = true;
        mark_write_overflow();
    }
}

/* ---- ss6.2 DecodeUnitStats ------------------------------------------ */

struct DecodeResult {
    bool ok;
    uint32_t consumed;
    std::vector<std::pair<uint32_t, int32_t>> decoded; // (id, value) for SetBaseStat
};

DecodeResult DecodeUnitStats(const uint8_t* span, size_t spanLen,
                             bool ext, bool /*pet*/,
                             const std::vector<StatDesc>& /*table*/,
                             uint32_t magicByteCount,
                             const uint8_t* magicBytes) {
    DecodeResult res{false, 0, {}};
    if (spanLen < magicByteCount) return res;
    if (std::memcmp(span, magicBytes, magicByteCount) != 0) return res;

    (void)ext;

    res.ok = false;
    return res;
}

/* ---- ss6.3 WriteItemFormatStatList (1224) ----------------------------- */

void WriteItemFormatStatList_impl(const std::vector<StatEntry>& entries,
                                  FakeBitBuffer* buf, bool ext,
                                  const std::vector<StatDesc>& table) {
    if (!buf) {
        mark_write_overflow();
        return;
    }

    uint32_t rowCount = static_cast<uint32_t>(table.size());
    uint32_t idBits = ext ? 16 : 9;

    for (auto& e : entries) {
        if (e.id >= rowCount || e.id > 0x7FFFu) {
            buf->error = true;
            mark_write_overflow();
            return;
        }
        auto& desc = table[e.id];
        if (desc.saveBits == 0) continue;
        if (desc.valShift > 31) {
            buf->error = true;
            mark_write_overflow();
            return;
        }

        int32_t v = e.value >> desc.valShift;
        if (v == 0) continue;

        if (!ext && e.id >= 511) {
            buf->error = true;
            mark_write_overflow();
            return;
        }

        bitops::write(buf, e.id, idBits);

        if (desc.saveBits > 32) {
            buf->error = true;
            mark_write_overflow();
            return;
        }

        if (desc.saveParamBits != 0) {
            uint32_t pWidth = ext ? 32 : desc.saveParamBits;
            bitops::write(buf, e.param, pWidth);
        }

        uint32_t u = static_cast<uint32_t>(v + desc.saveAdd);
        if (desc.saveBits < 32) {
            uint32_t umax = (1u << desc.saveBits) - 1;
            if (u > umax) u = umax;
        }
        bitops::write(buf, u, desc.saveBits);

        if (buf->error) {
            mark_write_overflow();
            return;
        }
    }
    // No terminator written here (ss6.4 handles it).
}

/* ---- ss6.6 ReadSaveBlock (1105) -- Chronicle discoveries ------------- */

ChronicleReadResult ReadSaveBlock_impl(const uint8_t* data, size_t len,
                                       uint32_t headerBytes,
                                       uint32_t recordBytes,
                                       uint32_t magic,
                                       uint32_t version,
                                       uint32_t uniqueTableCount,
                                       uint32_t setTableCount) {
    ChronicleReadResult res;
    res.cursorAdvance = 0;

    if (len < headerBytes) return res;

    uint32_t fileMagic;
    std::memcpy(&fileMagic, data, 4);
    if (fileMagic != magic) return res;

    uint32_t fileVersion;
    std::memcpy(&fileVersion, data + 4, 4);
    if (fileVersion != version) return res;

    uint32_t uniqueCount, setCount, runewordCount;
    std::memcpy(&uniqueCount, data + 8, 4);
    std::memcpy(&setCount, data + 12, 4);
    std::memcpy(&runewordCount, data + 16, 4);

    uint32_t totalRecords = uniqueCount + setCount + runewordCount;
    size_t needed = headerBytes + static_cast<size_t>(totalRecords) * recordBytes;
    if (len < needed) return res;

    const uint8_t* rp = data + headerBytes;
    std::vector<ChronicleEntry> all;
    all.reserve(totalRecords);

    for (uint32_t i = 0; i < uniqueCount; ++i) {
        uint32_t id, tag, val;
        std::memcpy(&id, rp, 4);
        std::memcpy(&tag, rp + 4, 4);
        std::memcpy(&val, rp + 8, 4);
        if (id > 0xFFFF || id >= uniqueTableCount) return res;
        all.push_back({id, 0, tag, val});
        rp += recordBytes;
    }

    for (uint32_t i = 0; i < setCount; ++i) {
        uint32_t id, tag, val;
        std::memcpy(&id, rp, 4);
        std::memcpy(&tag, rp + 4, 4);
        std::memcpy(&val, rp + 8, 4);
        if (id > 0xFFFF || id >= setTableCount) return res;
        all.push_back({id, 1, tag, val});
        rp += recordBytes;
    }

    for (uint32_t i = 0; i < runewordCount; ++i) {
        uint32_t id, tag, val;
        std::memcpy(&id, rp, 4);
        std::memcpy(&tag, rp + 4, 4);
        std::memcpy(&val, rp + 8, 4);
        if (id > 0xFFFF) return res;
        all.push_back({id, 2, tag, val});
        rp += recordBytes;
    }

    res.list.entries = std::move(all);
    res.list.valid = true;
    res.cursorAdvance = static_cast<uint32_t>(needed);
    return res;
}

/* ---- ss6.7 WriteSaveBlock (1104) -- Chronicle discoveries ------------ */

ChronicleWriteResult WriteSaveBlock_impl(const ChronicleSet& uniqueSet,
                                         const ChronicleSet& setSet,
                                         const ChronicleSet& runewordSet,
                                         uint32_t capacity,
                                         uint32_t headerBytes,
                                         uint32_t recordBytes,
                                         uint32_t magic,
                                         uint32_t version,
                                         uint32_t zeroTag,
                                         uint32_t uniqueTableCount,
                                         uint32_t setTableCount) {
    ChronicleWriteResult res{0, 0, {}};
    if (capacity < headerBytes) return res;
    uint32_t recCap = (capacity - headerBytes) / recordBytes;

    std::vector<uint8_t> out(capacity, 0);
    uint8_t* wp = out.data() + headerBytes;
    uint32_t uCount = 0, sCount = 0, rCount = 0;
    uint32_t used = 0;

    for (auto& e : uniqueSet.entries) {
        if (e.category != 0) continue;
        if (e.id > 0xFFFF || e.id >= uniqueTableCount) continue;
        if (uCount >= 0xFFFF || used >= recCap) break;
        uint32_t wtag = (e.tag == 0) ? zeroTag : e.tag;
        std::memcpy(wp, &e.id, 4);
        std::memcpy(wp + 4, &wtag, 4);
        std::memcpy(wp + 8, &e.value, 4);
        wp += recordBytes;
        ++uCount; ++used;
    }

    for (auto& e : setSet.entries) {
        if (e.category != 1) continue;
        if (e.id > 0xFFFF || e.id >= setTableCount) continue;
        if (sCount >= 0xFFFF || used >= recCap) break;
        uint32_t wtag = (e.tag == 0) ? zeroTag : e.tag;
        std::memcpy(wp, &e.id, 4);
        std::memcpy(wp + 4, &wtag, 4);
        std::memcpy(wp + 8, &e.value, 4);
        wp += recordBytes;
        ++sCount; ++used;
    }

    for (auto& e : runewordSet.entries) {
        if (e.category != 2) continue;
        if (e.id >= 0x10000) continue;
        if (e.tag != 0) continue;
        if (rCount >= 0xFFFF || used >= recCap) break;
        uint32_t wtag = 0;
        std::memcpy(wp, &e.id, 4);
        std::memcpy(wp + 4, &wtag, 4);
        std::memcpy(wp + 8, &e.value, 4);
        wp += recordBytes;
        ++rCount; ++used;
    }

    std::memcpy(out.data(), &magic, 4);
    std::memcpy(out.data() + 4, &version, 4);
    std::memcpy(out.data() + 8, &uCount, 4);
    std::memcpy(out.data() + 12, &sCount, 4);
    std::memcpy(out.data() + 16, &rCount, 4);

    res.returnValue = 1;
    res.cursorAdvance = headerBytes + used * recordBytes;
    res.written.assign(out.begin(), out.begin() + res.cursorAdvance);
    return res;
}

} // namespace ol::cr::saves
