/*
 * saves_sidecar.cpp -- Sidecar (.d2rl) encode, parse, and SHA-256 (ss2.4).
 *
 * Uses a minimal inline SHA-256 (no CNG, no external crypto).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"
#include <algorithm>
#include <cstring>

namespace ol::cr::saves {

/* ---- Minimal SHA-256 (Option A: zero CNG) ---------------------------- */

namespace {

static constexpr uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,
    0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,
    0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,
    0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
    0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,
    0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,
    0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
    0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2,
};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
inline uint32_t sig0(uint32_t x) { return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22); }
inline uint32_t sig1(uint32_t x) { return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25); }
inline uint32_t gam0(uint32_t x) { return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3); }
inline uint32_t gam1(uint32_t x) { return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10); }

struct Sha256Ctx {
    uint32_t h[8];
    uint64_t total;
    uint8_t  buf[64];
    size_t   bufLen;
};

void sha256_init(Sha256Ctx& c) {
    c.h[0]=0x6a09e667; c.h[1]=0xbb67ae85; c.h[2]=0x3c6ef372; c.h[3]=0xa54ff53a;
    c.h[4]=0x510e527f; c.h[5]=0x9b05688c; c.h[6]=0x1f83d9ab; c.h[7]=0x5be0cd19;
    c.total = 0; c.bufLen = 0;
}

void sha256_block(Sha256Ctx& c, const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = uint32_t(blk[i*4])<<24 | uint32_t(blk[i*4+1])<<16 |
               uint32_t(blk[i*4+2])<<8 | uint32_t(blk[i*4+3]);
    for (int i = 16; i < 64; ++i)
        w[i] = gam1(w[i-2]) + w[i-7] + gam0(w[i-15]) + w[i-16];
    uint32_t a=c.h[0],b=c.h[1],cc=c.h[2],d=c.h[3],
             e=c.h[4],f=c.h[5],g=c.h[6],hh=c.h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = hh + sig1(e) + ch(e,f,g) + K256[i] + w[i];
        uint32_t t2 = sig0(a) + maj(a,b,cc);
        hh=g; g=f; f=e; e=d+t1; d=cc; cc=b; b=a; a=t1+t2;
    }
    c.h[0]+=a; c.h[1]+=b; c.h[2]+=cc; c.h[3]+=d;
    c.h[4]+=e; c.h[5]+=f; c.h[6]+=g;  c.h[7]+=hh;
}

} // anon

std::vector<uint8_t> sha256(const uint8_t* data, size_t len) {
    Sha256Ctx c;
    sha256_init(c);
    /* The pad byte must be 0x80 per SHA-256. The internal helper above
       writes bytes, so we process blocks manually here. */
    c.total += len;
    const uint8_t* p = data;
    size_t remain = len;
    while (remain >= 64) { sha256_block(c, p); p += 64; remain -= 64; }
    std::memcpy(c.buf, p, remain);
    c.bufLen = remain;
    // Now finalize properly with 0x80 padding.
    c.buf[c.bufLen++] = 0x80;
    if (c.bufLen > 56) {
        std::memset(c.buf + c.bufLen, 0, 64 - c.bufLen);
        sha256_block(c, c.buf);
        c.bufLen = 0;
    }
    std::memset(c.buf + c.bufLen, 0, 56 - c.bufLen);
    uint64_t bits = len * 8;
    for (int i = 7; i >= 0; --i) {
        c.buf[56 + (7 - i)] = uint8_t(bits >> (i * 8));
    }
    sha256_block(c, c.buf);
    std::vector<uint8_t> out(32);
    for (int i = 0; i < 8; ++i) {
        out[i*4]   = uint8_t(c.h[i] >> 24);
        out[i*4+1] = uint8_t(c.h[i] >> 16);
        out[i*4+2] = uint8_t(c.h[i] >> 8);
        out[i*4+3] = uint8_t(c.h[i]);
    }
    return out;
}

/* ---- Identifier validation (ss0) ------------------------------------- */

bool validate_identifier(const std::string& s) {
    if (s.empty() || s.size() > 256) return false;
    char c0 = s[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') ||
          (c0 >= '0' && c0 <= '9') || c0 == '_'))
        return false;
    for (char ch : s) {
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.'))
            return false;
    }
    return true;
}

/* ---- Little-endian helpers ------------------------------------------- */

namespace {

inline uint16_t rd16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
inline uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

inline void wr16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
inline void wr32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
inline void wr64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }

struct BufReader {
    const uint8_t* data;
    size_t len;
    size_t pos = 0;

    bool has(size_t n) const { return pos + n <= len; }
    bool done() const { return pos == len; }

    uint8_t  u8()  { uint8_t  v = data[pos]; pos += 1; return v; }
    uint16_t u16() { uint16_t v = rd16(data+pos); pos += 2; return v; }
    uint32_t u32() { uint32_t v = rd32(data+pos); pos += 4; return v; }
    uint64_t u64() { uint64_t v = rd64(data+pos); pos += 8; return v; }

    void bytes(uint8_t* out, size_t n) { std::memcpy(out, data+pos, n); pos += n; }

    bool read_string(std::string& out) {
        if (!has(4)) return false;
        uint32_t slen = u32();
        if (slen > 1024) return false;
        if (!has(slen)) return false;
        out.assign(reinterpret_cast<const char*>(data+pos), slen);
        pos += slen;
        return true;
    }
};

struct BufWriter {
    std::vector<uint8_t> buf;

    void u8(uint8_t v)   { buf.push_back(v); }
    void u16(uint16_t v) { size_t p=buf.size(); buf.resize(p+2); wr16(buf.data()+p, v); }
    void u32(uint32_t v) { size_t p=buf.size(); buf.resize(p+4); wr32(buf.data()+p, v); }
    void u64(uint64_t v) { size_t p=buf.size(); buf.resize(p+8); wr64(buf.data()+p, v); }

    void raw(const uint8_t* d, size_t n) { buf.insert(buf.end(), d, d+n); }

    void write_string(const std::string& s) {
        u32(static_cast<uint32_t>(s.size()));
        raw(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
};

bool all_zero(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) if (p[i] != 0) return false;
    return true;
}

} // anon

/* ---- Parse sidecar --------------------------------------------------- */

SidecarParseResult parse_sidecar(const uint8_t* data, size_t len) {
    SidecarParseResult result;
    result.error = SidecarError::kNoData;

    if (!data || len == 0) return result;

    if (len < sizeof(SidecarHeader)) {
        result.error = SidecarError::kTruncatedHeader;
        return result;
    }

    SidecarHeader hdr;
    std::memcpy(&hdr, data, sizeof(hdr));

    if (hdr.magic != kSidecarMagic) {
        result.error = SidecarError::kBadMagic;
        return result;
    }

    if (hdr.containerVersion == 1) {
        result.error = SidecarError::kUnsupportedVersion;
        return result;
    }
    if (hdr.containerVersion != 2) {
        result.error = SidecarError::kUnsupportedVersion;
        return result;
    }

    if (hdr.headerSize != 44) {
        result.error = SidecarError::kTruncatedHeader;
        return result;
    }

    if (hdr.bodyLength > kSidecarMaxBody) {
        result.error = SidecarError::kBodyLengthOverLimit;
        return result;
    }

    if (len != 44u + hdr.bodyLength) {
        result.error = SidecarError::kFileLengthMismatch;
        return result;
    }

    const uint8_t* bodyData = data + 44;
    auto digest = sha256(bodyData, hdr.bodyLength);
    if (std::memcmp(digest.data(), hdr.bodyDigest, 32) != 0) {
        result.error = SidecarError::kDigestMismatch;
        return result;
    }

    BufReader r{bodyData, hdr.bodyLength};

    auto& rec = result.body.record;

    if (!r.has(4)) { result.error = SidecarError::kStructuralError; return result; }
    rec.schema = r.u32();
    if (rec.schema >= 2) { result.error = SidecarError::kInvalidField; return result; }

    if (!r.has(4)) { result.error = SidecarError::kStructuralError; return result; }
    rec.reserved0 = r.u32();
    if (rec.reserved0 != 0) { result.error = SidecarError::kStructuralError; return result; }

    if (!r.has(4+4+32+16+8+8+8+32+4+4+8+4+4+8+8+4+4+64+64)) {
        result.error = SidecarError::kStructuralError; return result;
    }
    rec.d2sChecksum = r.u32();
    rec.d2sSize = r.u32();
    r.bytes(rec.d2sSha256, 32);
    r.bytes(rec.recordId, 16);
    rec.createdAt = r.u64();
    rec.updatedAt = r.u64();
    rec.revision = r.u64();
    r.bytes(rec.previousSidecarSha256, 32);
    rec.historyFlags = r.u32();
    if (rec.historyFlags > 7) { result.error = SidecarError::kInvalidField; return result; }
    rec.reserved1 = r.u32();
    if (rec.reserved1 != 0) { result.error = SidecarError::kStructuralError; return result; }
    rec.observationMask = r.u64();
    if (rec.observationMask > 63) { result.error = SidecarError::kInvalidField; return result; }
    rec.observationCount = r.u32();
    rec.reserved2 = r.u32();
    if (rec.reserved2 != 0) { result.error = SidecarError::kStructuralError; return result; }
    rec.firstObservedAt = r.u64();
    rec.lastObservedAt = r.u64();
    rec.sealMode = r.u32();
    if (rec.sealMode > 1) { result.error = SidecarError::kStructuralError; return result; }
    rec.reserved3 = r.u32();
    if (rec.reserved3 != 0) { result.error = SidecarError::kStructuralError; return result; }
    r.bytes(rec.sealBlockA, 64);
    r.bytes(rec.sealBlockB, 64);

    if (!r.read_string(rec.gameVersion)) { result.error = SidecarError::kStructuralError; return result; }
    if (!r.read_string(rec.gameBuild)) { result.error = SidecarError::kStructuralError; return result; }

    /* Environment section */
    if (rec.schema == 1) {
        ModBlock mb;
        if (!r.has(4+4)) { result.error = SidecarError::kStructuralError; return result; }
        mb.modPresent = r.u32();
        if (mb.modPresent > 1) { result.error = SidecarError::kInvalidField; return result; }
        mb.dataBuild = r.u32();
        if (!r.read_string(mb.modId)) { result.error = SidecarError::kStructuralError; return result; }
        if (!validate_identifier(mb.modId)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(mb.modName)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(mb.modAuthor)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(mb.modDescription)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(mb.modVersion)) { result.error = SidecarError::kStructuralError; return result; }
        result.body.mod = std::move(mb);
    }

    /* Plugin list */
    if (!r.has(4)) { result.error = SidecarError::kStructuralError; return result; }
    uint32_t pluginCount = r.u32();
    if (pluginCount > 256) { result.error = SidecarError::kInvalidField; return result; }
    result.body.plugins.resize(pluginCount);
    for (uint32_t i = 0; i < pluginCount; ++i) {
        auto& pe = result.body.plugins[i];
        if (!r.has(4+4+4+4+4+4+32)) { result.error = SidecarError::kStructuralError; return result; }
        pe.entryKind = r.u32();
        if (pe.entryKind < 1 || pe.entryKind > 2) { result.error = SidecarError::kInvalidField; return result; }
        pe.source = r.u32();
        if (pe.source < 1 || pe.source > 3) { result.error = SidecarError::kInvalidField; return result; }
        pe.abiVersion = r.u32();
        pe.pluginFlags = r.u32();
        pe.hasDigest = r.u32();
        if (pe.hasDigest > 1) { result.error = SidecarError::kInvalidField; return result; }
        pe.reserved = r.u32();
        if (pe.reserved != 0) { result.error = SidecarError::kStructuralError; return result; }
        r.bytes(pe.binaryDigest, 32);
        if (pe.hasDigest == 0 && !all_zero(pe.binaryDigest, 32)) {
            result.error = SidecarError::kStructuralError;
            return result;
        }
        if (!r.read_string(pe.id)) { result.error = SidecarError::kStructuralError; return result; }
        if (!validate_identifier(pe.id)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(pe.name)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(pe.fileName)) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(pe.version)) { result.error = SidecarError::kStructuralError; return result; }
    }

    /* Stat-encoding list */
    if (!r.has(4)) { result.error = SidecarError::kStructuralError; return result; }
    uint32_t statCount = r.u32();
    if (statCount > 32768) { result.error = SidecarError::kInvalidField; return result; }
    result.body.stats.resize(statCount);
    for (uint32_t i = 0; i < statCount; ++i) {
        auto& se = result.body.stats[i];
        if (!r.has(4+1+1+1+1+4+4+1+1+2)) { result.error = SidecarError::kStructuralError; return result; }
        se.statId = r.u32();
        se.descA = r.u8();
        se.section = r.u8();
        if (se.section > 1) { result.error = SidecarError::kInvalidField; return result; }
        se.descB = r.u8();
        se.descC = r.u8();
        se.descD = r.u32();
        se.descE = r.u32();
        se.descF = r.u8();
        se.descG = r.u8();
        uint8_t res[2];
        r.bytes(res, 2);
        if (res[0] != 0 || res[1] != 0) { result.error = SidecarError::kStructuralError; return result; }
        if (!r.read_string(se.statName)) { result.error = SidecarError::kStructuralError; return result; }
        if (!validate_identifier(se.statName)) { result.error = SidecarError::kStructuralError; return result; }
    }

    if (!r.done()) {
        result.error = SidecarError::kStructuralError;
        return result;
    }

    result.error = SidecarError::kNone;
    return result;
}

/* ---- Encode sidecar -------------------------------------------------- */

SidecarEncodeResult encode_sidecar(const SidecarBody& body) {
    SidecarEncodeResult result;
    BufWriter w;

    auto& rec = body.record;

    w.u32(rec.schema);
    w.u32(rec.reserved0);
    w.u32(rec.d2sChecksum);
    w.u32(rec.d2sSize);
    w.raw(rec.d2sSha256, 32);
    w.raw(rec.recordId, 16);
    w.u64(rec.createdAt);
    w.u64(rec.updatedAt);
    w.u64(rec.revision);
    w.raw(rec.previousSidecarSha256, 32);
    w.u32(rec.historyFlags);
    w.u32(rec.reserved1);
    w.u64(rec.observationMask);
    w.u32(rec.observationCount);
    w.u32(rec.reserved2);
    w.u64(rec.firstObservedAt);
    w.u64(rec.lastObservedAt);
    w.u32(rec.sealMode);
    w.u32(rec.reserved3);
    w.raw(rec.sealBlockA, 64);
    w.raw(rec.sealBlockB, 64);
    w.write_string(rec.gameVersion);
    w.write_string(rec.gameBuild);

    if (rec.schema == 1 && body.mod.has_value()) {
        auto& mb = *body.mod;
        w.u32(mb.modPresent);
        w.u32(mb.dataBuild);
        w.write_string(mb.modId);
        w.write_string(mb.modName);
        w.write_string(mb.modAuthor);
        w.write_string(mb.modDescription);
        w.write_string(mb.modVersion);
    }

    w.u32(static_cast<uint32_t>(body.plugins.size()));
    for (auto& pe : body.plugins) {
        w.u32(pe.entryKind);
        w.u32(pe.source);
        w.u32(pe.abiVersion);
        w.u32(pe.pluginFlags);
        w.u32(pe.hasDigest);
        w.u32(pe.reserved);
        w.raw(pe.binaryDigest, 32);
        w.write_string(pe.id);
        w.write_string(pe.name);
        w.write_string(pe.fileName);
        w.write_string(pe.version);
    }

    w.u32(static_cast<uint32_t>(body.stats.size()));
    for (auto& se : body.stats) {
        w.u32(se.statId);
        w.u8(se.descA);
        w.u8(se.section);
        w.u8(se.descB);
        w.u8(se.descC);
        w.u32(se.descD);
        w.u32(se.descE);
        w.u8(se.descF);
        w.u8(se.descG);
        w.u8(0);
        w.u8(0);
        w.write_string(se.statName);
    }

    if (w.buf.size() > kSidecarMaxBody) return result;

    auto digest = sha256(w.buf.data(), w.buf.size());

    std::vector<uint8_t> out;
    out.resize(44 + w.buf.size());
    uint8_t* h = out.data();

    wr32(h + 0, kSidecarMagic);
    wr16(h + 4, kSidecarContainerVersion);
    wr16(h + 6, kSidecarHeaderSize);
    wr32(h + 8, static_cast<uint32_t>(w.buf.size()));
    std::memcpy(h + 12, digest.data(), 32);
    std::memcpy(h + 44, w.buf.data(), w.buf.size());

    result.ok = true;
    result.bytes = std::move(out);
    return result;
}

} // namespace ol::cr::saves
