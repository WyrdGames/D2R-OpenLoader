/*
 * saves_format.cpp -- Pure save-format rules: versions, stash streams, the
 * .d2s checksum, character and item stat lists, and the Chronicle block.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

#include <unordered_map>

namespace ol::cr::saves {

bool version_accepted(uint32_t version, bool extendedEnabled) {
    if (version >= kOldestVersion && version <= kRetailVersion) return true;
    return version == kExtendedVersion && extendedEnabled;
}

uint32_t size_cap(uint32_t version) {
    return version == kExtendedVersion ? kExtendedSizeCap : kRetailSizeCap;
}

bool stash_stream_valid(const uint8_t* data, uint32_t len, bool extendedEnabled) {
    if (len == 0) return true;
    if (!data || len < 4) return false;
    if (rd32(data) != kSaveSignature) return true;
    if (len < kStashPageHeaderBytes) return false;
    if (rd32(data + 4) > kStashHeaderFormatMax) return false;
    if (!version_accepted(rd32(data + 8), extendedEnabled)) return false;
    if (rd32(data + 0x0C) > kStashGoldMax) return false;
    if (rd16(data + 0x10) != len) return false;
    return data[0x14] <= kStashKindMax;
}

uint32_t d2s_checksum(const uint8_t* data, size_t len) {
    uint32_t c = 0;
    for (size_t i = 0; i < len; ++i) {
        uint32_t b = (i >= 0x0C && i < 0x10) ? 0u : data[i];
        c = ((c << 1) | (c >> 31)) + b;
    }
    return c;
}

bool d2s_header_well_formed(const uint8_t* data, size_t len) {
    if (!data || len < kD2sHeaderBytes) return false;
    if (rd32(data) != kSaveSignature) return false;
    uint32_t v = rd32(data + 4);
    if (v != kRetailVersion && v != kExtendedVersion) return false;
    if (rd32(data + 8) != len) return false;
    return rd32(data + 0x0C) == d2s_checksum(data, len);
}

std::string d2s_name(const uint8_t* data, size_t len) {
    if (!data || len <= kD2sNameOffset) return {};
    size_t room = len - kD2sNameOffset;
    if (room > kD2sNameMax) room = kD2sNameMax;
    const char* p = reinterpret_cast<const char*>(data + kD2sNameOffset);
    size_t n = 0;
    while (n < room && p[n]) ++n;
    return std::string(p, n);
}

bool ends_with_d2s(const char* s) {
    if (!s) return false;
    size_t n = std::strlen(s);
    if (n < 4) return false;
    const char* e = s + n - 4;
    auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
    return e[0] == '.' && lower(e[1]) == 'd' && e[2] == '2' && lower(e[3]) == 's';
}

/* ---- BitSpan ---------------------------------------------------------- */

void BitSpan::put(uint32_t value, uint32_t width) {
    if (failed_ || width > 32 || pos_ + width > bits_) {
        failed_ = true;
        return;
    }
    for (uint32_t i = 0; i < width; ++i) {
        size_t p = pos_ + i;
        auto m = static_cast<uint8_t>(1u << (p % 8));
        if ((value >> i) & 1u) data_[p / 8] = static_cast<uint8_t>(data_[p / 8] | m);
        else data_[p / 8] = static_cast<uint8_t>(data_[p / 8] & ~m);
    }
    pos_ += width;
}

uint32_t BitSpan::get(uint32_t width) {
    if (failed_ || width > 32 || pos_ + width > bits_) {
        failed_ = true;
        return 0;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < width; ++i) {
        size_t p = pos_ + i;
        if (data_[p / 8] & (1u << (p % 8))) v |= 1u << i;
    }
    pos_ += width;
    return v;
}

/* ---- Value helpers ---------------------------------------------------- */

static int32_t sign_extend(uint32_t raw, int32_t width) {
    if (width <= 0 || width >= 32) return static_cast<int32_t>(raw);
    uint32_t m = 1u << (width - 1);
    raw &= (1u << width) - 1;
    return static_cast<int32_t>((raw ^ m) - m);
}

static uint32_t retail_layer(uint32_t raw, int32_t width) {
    return static_cast<uint32_t>(sign_extend(raw, width)) & 0xFFFFu;
}

static uint32_t saturate_csv(int32_t value, int32_t bits, bool isSigned) {
    if (bits >= 32) return static_cast<uint32_t>(value);
    if (isSigned) {
        int64_t lo = -(int64_t{1} << (bits - 1));
        int64_t hi = (int64_t{1} << (bits - 1)) - 1;
        int64_t v = value < lo ? lo : (value > hi ? hi : value);
        return static_cast<uint32_t>(v) & ((1u << bits) - 1);
    }
    int64_t hi = (int64_t{1} << bits) - 1;
    int64_t v = value < 0 ? 0 : (value > hi ? hi : value);
    return static_cast<uint32_t>(v);
}

/* ---- Character stat list ---------------------------------------------- */

bool encode_unit_stats(const std::vector<BaseStat>& stats, const StatSink& sink,
                       bool wide, bool rawValues,
                       void (*put)(void* w, uint32_t v, uint32_t bits), void* writer) {
    uint32_t idBits = wide ? kWideStatIdBits : kRetailStatIdBits;
    for (const BaseStat& s : stats) {
        if (s.stat >= kStatIdCaptureLimit) return false;
        StatColumns c = sink.columns(sink.ctx, s.stat);
        if (!c.present) return false;
        if (c.csvBits == 0) continue;
        if (!wide && s.stat > kRetailStatEnd - 1) return false;
        if (c.csvBits < 0 || c.csvBits > 32 || c.csvParam < 0 || c.csvParam > 32) return false;
        uint32_t paramBits = 0;
        if (c.csvParam == 0) {
            if (s.layer != 0) return false;
        } else if (wide) {
            paramBits = 32;
        } else {
            paramBits = static_cast<uint32_t>(c.csvParam);
            uint32_t mask = paramBits >= 32 ? 0xFFFFFFFFu : ((1u << paramBits) - 1);
            if (retail_layer(s.layer & mask, c.csvParam) != s.layer) return false;
        }
        uint32_t valueBits = rawValues ? 32u : static_cast<uint32_t>(c.csvBits);
        uint32_t value = rawValues ? static_cast<uint32_t>(s.value)
                                   : saturate_csv(s.value, c.csvBits, c.csvSigned);
        if (sink.record_id) sink.record_id(s.stat);
        put(writer, s.stat, idBits);
        if (paramBits) put(writer, s.layer, paramBits);
        put(writer, value, valueBits);
    }
    put(writer, wide ? kWideStatEnd : kRetailStatEnd, idBits);
    return true;
}

bool decode_unit_stats(const uint8_t* data, size_t len, const StatSink& sink,
                       bool wide, bool rawValues, std::vector<BaseStat>* out,
                       size_t* consumed) {
    out->clear();
    if (!data || len < 2 || data[0] != 'g' || data[1] != 'f') return false;
    BitSpan in(data + 2, len - 2);
    uint32_t idBits = wide ? kWideStatIdBits : kRetailStatIdBits;
    uint32_t end = wide ? kWideStatEnd : kRetailStatEnd;
    for (;;) {
        uint32_t id = in.get(idBits);
        if (in.failed()) return false;
        if (id == end) break;
        if (id >= kStatIdCaptureLimit) return false;
        StatColumns c = sink.columns(sink.ctx, id);
        if (!c.present || c.csvBits < 1 || c.csvBits > 32 || c.csvParam < 0 || c.csvParam > 32)
            return false;
        uint32_t layer = 0;
        if (c.csvParam != 0) {
            uint32_t raw = in.get(wide ? 32u : static_cast<uint32_t>(c.csvParam));
            layer = wide ? raw : retail_layer(raw, c.csvParam);
        }
        uint32_t valueBits = rawValues ? 32u : static_cast<uint32_t>(c.csvBits);
        uint32_t raw = in.get(valueBits);
        if (in.failed()) return false;
        int32_t value = (valueBits < 32 && c.csvSigned) ? sign_extend(raw, static_cast<int32_t>(valueBits))
                                                       : static_cast<int32_t>(raw);
        out->push_back({id, layer, value});
    }
    *consumed = 2 + in.bytes_used();
    return true;
}

/* ---- Item stat list --------------------------------------------------- */

struct StatGroup {
    uint32_t head;
    uint32_t followers[2];
    uint32_t count;
};

static constexpr StatGroup kStatGroups[] = {
    {17, {18, 0}, 1}, {48, {49, 0}, 1}, {50, {51, 0}, 1},
    {52, {53, 0}, 1}, {54, {55, 56}, 2}, {57, {58, 59}, 2},
};
static constexpr uint32_t kIdOnlyStat = 326;

static const StatGroup* group_of(uint32_t stat) {
    for (const StatGroup& gr : kStatGroups)
        if (gr.head == stat) return &gr;
    return nullptr;
}

static uint32_t save_value(int32_t shifted, const StatColumns& c) {
    uint32_t u = static_cast<uint32_t>(shifted) + static_cast<uint32_t>(c.saveAdd);
    if (c.saveBits < 32) {
        uint32_t max = (1u << c.saveBits) - 1;
        if (u > max) u = max;
    }
    return u;
}

bool encode_item_stats(const std::vector<BaseStat>& stats, const StatSink& sink,
                       bool wide,
                       void (*put)(void* w, uint32_t v, uint32_t bits), void* writer) {
    uint32_t idBits = wide ? kWideStatIdBits : kRetailStatIdBits;
    std::unordered_map<uint32_t, int32_t> grouped;
    for (const BaseStat& s : stats) {
        if (s.stat >= kStatIdCaptureLimit) return false;
        StatColumns c = sink.columns(sink.ctx, s.stat);
        if (!c.present) return false;
        if (c.saveBits == 0) continue;
        if (c.saveBits < 0 || c.saveBits > 32 || c.valShift < 0 || c.valShift > 31) return false;
        if (!wide && s.stat > kRetailStatEnd - 1) return false;
        if (s.layer != 0 && c.saveParamBits == 0) return false;
        int32_t v = s.value >> c.valShift;
        if (v == 0) continue;
        auto seen = grouped.find(s.stat);
        if (seen != grouped.end() && seen->second == v) continue;
        if (sink.record_id) sink.record_id(s.stat);
        put(writer, s.stat, idBits);
        if (s.stat == kIdOnlyStat) continue;
        const StatGroup* gr = group_of(s.stat);
        if (!gr && c.saveParamBits != 0) {
            if (c.saveParamBits < 0 || c.saveParamBits > 32) return false;
            uint32_t width = wide ? 32u : static_cast<uint32_t>(c.saveParamBits);
            if (width < 32 && s.layer >= (1u << width)) return false;
            put(writer, s.layer, width);
        }
        put(writer, save_value(v, c), static_cast<uint32_t>(c.saveBits));
        if (!gr) continue;
        for (uint32_t i = 0; i < gr->count; ++i) {
            uint32_t f = gr->followers[i];
            StatColumns fc = sink.columns(sink.ctx, f);
            if (!fc.present || fc.saveBits < 0 || fc.saveBits > 32 || fc.valShift < 0 || fc.valShift > 31)
                return false;
            int32_t raw = 0;
            for (const BaseStat& o : stats)
                if (o.stat == f && o.layer == 0) { raw = o.value; break; }
            int32_t fv = raw >> fc.valShift;
            grouped[f] = fv;
            put(writer, save_value(fv, fc), static_cast<uint32_t>(fc.saveBits));
        }
    }
    return true;
}

/* ---- Chronicle block -------------------------------------------------- */

static bool discovery_valid(const Discovery& d, uint8_t category, const ChronicleLimits& lim,
                            bool reading) {
    if (d.category != category) return false;
    if (category == kChronicleRunewords) {
        if (d.id >= 0x10000u || !lim.runewordValid || !lim.runewordValid(d.id)) return false;
        return reading ? (d.tag == 0 || d.tag == kChronicleZeroTag) : d.tag == 0;
    }
    int64_t rows = category == kChronicleSets ? lim.setRows : lim.uniqueRows;
    return d.id <= 0xFFFFu && rows >= 0 && static_cast<int64_t>(d.id) < rows;
}

ChronicleWriteStats write_chronicle(const std::vector<Discovery> lists[3],
                                    const ChronicleLimits& limits,
                                    uint8_t* out, size_t room) {
    ChronicleWriteStats st{};
    size_t capacity = room < kChronicleHeaderBytes
                          ? 0 : (room - kChronicleHeaderBytes) / kChronicleRecordBytes;
    uint16_t counts[3] = {0, 0, 0};
    for (uint8_t cat = 0; cat < 3; ++cat) {
        for (const Discovery& d : lists[cat]) {
            if (!discovery_valid(d, cat, limits, false)) {
                st.skipped = true;
                continue;
            }
            if (counts[cat] == 0xFFFF || st.written == capacity) {
                st.truncated = true;
                continue;
            }
            uint8_t* r = out + kChronicleHeaderBytes + st.written * kChronicleRecordBytes;
            uint16_t tag = cat == kChronicleRunewords ? 0 : (d.tag == 0 ? kChronicleZeroTag : d.tag);
            wr32(r, d.id);
            wr16(r + 4, tag);
            wr32(r + 6, d.value);
            ++counts[cat];
            ++st.written;
        }
    }
    std::memset(out, 0, kChronicleHeaderBytes);
    wr32(out, kChronicleMagic);
    wr16(out + 4, kChronicleVersion);
    wr16(out + 6, counts[kChronicleSets]);
    wr16(out + 8, counts[kChronicleUniques]);
    wr16(out + 10, counts[kChronicleRunewords]);
    return st;
}

bool read_chronicle(const uint8_t* data, size_t len, const ChronicleLimits& limits,
                    std::vector<Discovery>* out, size_t* consumed) {
    out->clear();
    if (!data || len < kChronicleHeaderBytes) return false;
    if (rd32(data) != kChronicleMagic || rd16(data + 4) != kChronicleVersion) return false;
    uint16_t counts[3] = {rd16(data + 6), rd16(data + 8), rd16(data + 10)};
    size_t total = size_t{counts[0]} + counts[1] + counts[2];
    size_t need = kChronicleHeaderBytes + total * kChronicleRecordBytes;
    if (len < need) return false;
    const uint8_t* r = data + kChronicleHeaderBytes;
    std::vector<Discovery> list;
    list.reserve(total);
    for (uint8_t cat = 0; cat < 3; ++cat) {
        for (uint16_t i = 0; i < counts[cat]; ++i, r += kChronicleRecordBytes) {
            Discovery d{cat, rd32(r), rd16(r + 4), rd32(r + 6)};
            if (!discovery_valid(d, cat, limits, true)) return false;
            if (cat == kChronicleRunewords && d.tag == kChronicleZeroTag) d.tag = 0;
            list.push_back(d);
        }
    }
    *out = std::move(list);
    *consumed = need;
    return true;
}

} // namespace ol::cr::saves
