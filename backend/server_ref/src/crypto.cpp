/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref crypto: SHA-256, SHA-512 and Ed25519 (RFC 8032 section 5.1).
 *
 * The Ed25519 field and group code follows the public-domain TweetNaCl
 * structure (16 limbs of 16 bits in int64_t). Curve constants (d, 2d,
 * sqrt(-1) and the base point) are derived at first use from their
 * definitions instead of being typed in, so nothing here is a magic table. */
#include <openloader/server_ref/crypto.h>

#include <cstring>

namespace openloader::server_ref::crypto {

/* ---- SHA-256 ------------------------------------------------------------- */

namespace {

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr uint64_t kSha512K[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull,
};

inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
inline uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64u - n)); }

inline uint32_t be32At(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
inline uint64_t be64At(const uint8_t* p) { return ((uint64_t)be32At(p) << 32) | be32At(p + 4); }

} // namespace

Sha256::Sha256() noexcept
    : state_ {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u} {}

void Sha256::block(const uint8_t* p) noexcept {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = be32At(p + 4 * i);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + (rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25)) + ((e & f) ^ (~e & g)) + kSha256K[i] + w[i];
        uint32_t t2 = (rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(const void* data, size_t size) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    total_ += size;
    while (size > 0) {
        size_t take = 64 - used_ < size ? 64 - used_ : size;
        std::memcpy(buffer_ + used_, p, take);
        used_ += take;
        p += take;
        size -= take;
        if (used_ == 64) {
            block(buffer_);
            used_ = 0;
        }
    }
}

Digest256 Sha256::finish() noexcept {
    uint64_t bits = total_ * 8u;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (used_ != 56) update(&zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(len, 8);
    Digest256 out {};
    for (int i = 0; i < 8; ++i) {
        out[4 * i] = (uint8_t)(state_[i] >> 24);
        out[4 * i + 1] = (uint8_t)(state_[i] >> 16);
        out[4 * i + 2] = (uint8_t)(state_[i] >> 8);
        out[4 * i + 3] = (uint8_t)state_[i];
    }
    return out;
}

Sha512::Sha512() noexcept
    : state_ {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
              0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull} {}

void Sha512::block(const uint8_t* p) noexcept {
    uint64_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = be64At(p + 8 * i);
    for (int i = 16; i < 80; ++i) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint64_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 80; ++i) {
        uint64_t t1 = h + (rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41)) + ((e & f) ^ (~e & g)) + kSha512K[i] + w[i];
        uint64_t t2 = (rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha512::update(const void* data, size_t size) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    total_ += size;
    while (size > 0) {
        size_t take = 128 - used_ < size ? 128 - used_ : size;
        std::memcpy(buffer_ + used_, p, take);
        used_ += take;
        p += take;
        size -= take;
        if (used_ == 128) {
            block(buffer_);
            used_ = 0;
        }
    }
}

Digest512 Sha512::finish() noexcept {
    uint64_t bits = total_ * 8u;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (used_ != 112) update(&zero, 1);
    uint8_t len[16] {};
    for (int i = 0; i < 8; ++i) len[8 + i] = (uint8_t)(bits >> (56 - 8 * i));
    update(len, 16);
    Digest512 out {};
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 8; ++j) out[8 * i + j] = (uint8_t)(state_[i] >> (56 - 8 * j));
    return out;
}

Digest256 sha256(const void* data, size_t size) noexcept {
    Sha256 h;
    h.update(data, size);
    return h.finish();
}

Digest512 sha512(const void* data, size_t size) noexcept {
    Sha512 h;
    h.update(data, size);
    return h.finish();
}

std::string toHex(const uint8_t* data, size_t size) {
    static const char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out.push_back(kDigits[data[i] >> 4]);
        out.push_back(kDigits[data[i] & 15]);
    }
    return out;
}

bool fromHex(const char* hex, uint8_t* out, size_t outSize) noexcept {
    if (hex == nullptr || std::strlen(hex) != outSize * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < outSize; ++i) {
        int hi = nibble(hex[2 * i]);
        int lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}

/* ---- Ed25519 ------------------------------------------------------------- */

namespace {

struct Fe {
    int64_t v[16];
};

Fe feSmall(int64_t x) {
    Fe r {};
    r.v[0] = x;
    return r;
}

void carry(Fe& o) {
    for (int i = 0; i < 16; ++i) {
        o.v[i] += 65536;
        int64_t c = o.v[i] >> 16;
        if (i < 15)
            o.v[i + 1] += c - 1;
        else
            o.v[0] += 38 * (c - 1);
        o.v[i] -= c * 65536;
    }
}

/* Swap p and q when b == 1, branch-free. */
void select(Fe& p, Fe& q, int64_t b) {
    int64_t mask = ~(b - 1);
    for (int i = 0; i < 16; ++i) {
        int64_t t = mask & (p.v[i] ^ q.v[i]);
        p.v[i] ^= t;
        q.v[i] ^= t;
    }
}

void pack(uint8_t out[32], const Fe& n) {
    Fe t = n;
    Fe m {};
    carry(t);
    carry(t);
    carry(t);
    for (int j = 0; j < 2; ++j) {
        m.v[0] = t.v[0] - 0xffed;
        for (int i = 1; i < 15; ++i) {
            m.v[i] = t.v[i] - 0xffff - ((m.v[i - 1] >> 16) & 1);
            m.v[i - 1] &= 0xffff;
        }
        m.v[15] = t.v[15] - 0x7fff - ((m.v[14] >> 16) & 1);
        int64_t b = (m.v[15] >> 16) & 1;
        m.v[14] &= 0xffff;
        select(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) {
        out[2 * i] = (uint8_t)(t.v[i] & 0xff);
        out[2 * i + 1] = (uint8_t)((t.v[i] >> 8) & 0xff);
    }
}

void unpack(Fe& o, const uint8_t in[32]) {
    for (int i = 0; i < 16; ++i) o.v[i] = in[2 * i] + ((int64_t)in[2 * i + 1] << 8);
    o.v[15] &= 0x7fff;
}

bool feEqual(const Fe& a, const Fe& b) {
    uint8_t x[32], y[32];
    pack(x, a);
    pack(y, b);
    uint8_t diff = 0;
    for (int i = 0; i < 32; ++i) diff |= (uint8_t)(x[i] ^ y[i]);
    return diff == 0;
}

int parity(const Fe& a) {
    uint8_t d[32];
    pack(d, a);
    return d[0] & 1;
}

Fe add(const Fe& a, const Fe& b) {
    Fe o;
    for (int i = 0; i < 16; ++i) o.v[i] = a.v[i] + b.v[i];
    return o;
}

Fe sub(const Fe& a, const Fe& b) {
    Fe o;
    for (int i = 0; i < 16; ++i) o.v[i] = a.v[i] - b.v[i];
    return o;
}

Fe mul(const Fe& a, const Fe& b) {
    int64_t t[31] {};
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j) t[i + j] += a.v[i] * b.v[j];
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    Fe o;
    for (int i = 0; i < 16; ++i) o.v[i] = t[i];
    carry(o);
    carry(o);
    return o;
}

Fe square(const Fe& a) { return mul(a, a); }

/* a^e for a 255-bit little-endian exponent. */
Fe power(const Fe& a, const uint8_t e[32]) {
    Fe r = feSmall(1);
    for (int bit = 255; bit >= 0; --bit) {
        r = square(r);
        if ((e[bit / 8] >> (bit & 7)) & 1) r = mul(r, a);
    }
    return r;
}

Fe invert(const Fe& a) {
    /* p - 2 = 2^255 - 21 */
    uint8_t e[32];
    std::memset(e, 0xff, sizeof(e));
    e[0] = 0xeb;
    e[31] = 0x7f;
    return power(a, e);
}

Fe pow2523(const Fe& a) {
    /* (p - 5) / 8 = 2^252 - 3 */
    uint8_t e[32];
    std::memset(e, 0xff, sizeof(e));
    e[0] = 0xfd;
    e[31] = 0x0f;
    return power(a, e);
}

struct Point {
    Fe x, y, z, t; /* extended coordinates */
};

struct Curve {
    Fe d;
    Fe d2;
    Fe sqrtm1;
    Point base;
};

bool unpackNegated(Point& r, const uint8_t p[32], const Curve& c);

Curve makeCurve() {
    Curve c {};
    /* d = -121665 / 121666 */
    c.d = mul(sub(feSmall(0), feSmall(121665)), invert(feSmall(121666)));
    carry(c.d);
    c.d2 = add(c.d, c.d);
    carry(c.d2);
    /* sqrt(-1) = 2^((p - 1) / 4), (p - 1) / 4 = 2^253 - 5 */
    uint8_t e[32];
    std::memset(e, 0xff, sizeof(e));
    e[0] = 0xfb;
    e[31] = 0x1f;
    c.sqrtm1 = power(feSmall(2), e);
    /* The base point: y = 4/5 and the even x. unpackNegated returns -x of the
     * encoded sign, so encode the sign bit as 1 to get the even root. */
    Fe y = mul(feSmall(4), invert(feSmall(5)));
    uint8_t enc[32];
    pack(enc, y);
    enc[31] |= 0x80;
    unpackNegated(c.base, enc, c);
    return c;
}

const Curve& curve() {
    static const Curve c = makeCurve();
    return c;
}

void pointAdd(Point& p, const Point& q, const Curve& c) {
    Fe a = mul(sub(p.y, p.x), sub(q.y, q.x));
    Fe b = mul(add(p.x, p.y), add(q.x, q.y));
    Fe cc = mul(mul(p.t, q.t), c.d2);
    Fe d = mul(p.z, q.z);
    d = add(d, d);
    Fe e = sub(b, a);
    Fe f = sub(d, cc);
    Fe g = add(d, cc);
    Fe h = add(b, a);
    p.x = mul(e, f);
    p.y = mul(h, g);
    p.z = mul(g, f);
    p.t = mul(e, h);
}

void pointSwap(Point& p, Point& q, int64_t b) {
    select(p.x, q.x, b);
    select(p.y, q.y, b);
    select(p.z, q.z, b);
    select(p.t, q.t, b);
}

void pointPack(uint8_t r[32], const Point& p) {
    Fe zi = invert(p.z);
    Fe tx = mul(p.x, zi);
    Fe ty = mul(p.y, zi);
    pack(r, ty);
    r[31] = (uint8_t)(r[31] ^ (parity(tx) << 7));
}

Point scalarMult(Point q, const uint8_t s[32], const Curve& c) {
    Point p {feSmall(0), feSmall(1), feSmall(1), feSmall(0)};
    for (int i = 255; i >= 0; --i) {
        int64_t b = (s[i / 8] >> (i & 7)) & 1;
        pointSwap(p, q, b);
        pointAdd(q, p, c);
        Point pp = p;
        pointAdd(p, pp, c);
        pointSwap(p, q, b);
    }
    return p;
}

Point scalarBase(const uint8_t s[32], const Curve& c) { return scalarMult(c.base, s, c); }

bool unpackNegated(Point& r, const uint8_t p[32], const Curve& c) {
    r.z = feSmall(1);
    unpack(r.y, p);
    Fe num = square(r.y);
    Fe den = mul(num, c.d);
    num = sub(num, r.z);
    den = add(r.z, den);
    Fe den2 = square(den);
    Fe den4 = square(den2);
    Fe den6 = mul(den4, den2);
    Fe t = mul(mul(den6, num), den);
    t = pow2523(t);
    t = mul(mul(mul(t, num), den), den);
    r.x = mul(t, den);
    Fe chk = mul(square(r.x), den);
    if (!feEqual(chk, num)) r.x = mul(r.x, c.sqrtm1);
    chk = mul(square(r.x), den);
    if (!feEqual(chk, num)) return false;
    if (parity(r.x) == (p[31] >> 7)) r.x = sub(feSmall(0), r.x);
    r.t = mul(r.x, r.y);
    return true;
}

/* The group order L = 2^252 + 27742317777372353535851937790883648493, little endian. */
constexpr int64_t kOrder[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                0xa2, 0xde, 0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0,
                                0, 0, 0, 0, 0, 0, 0, 0, 0, 16};

void modOrder(uint8_t r[32], int64_t x[64]) {
    for (int i = 63; i >= 32; --i) {
        int64_t c = 0;
        int j = i - 32;
        for (; j < i - 12; ++j) {
            x[j] += c - 16 * x[i] * kOrder[j - (i - 32)];
            c = (x[j] + 128) >> 8;
            x[j] -= c * 256;
        }
        x[j] += c;
        x[i] = 0;
    }
    int64_t c = 0;
    for (int j = 0; j < 32; ++j) {
        x[j] += c - (x[31] >> 4) * kOrder[j];
        c = x[j] >> 8;
        x[j] &= 255;
    }
    for (int j = 0; j < 32; ++j) x[j] -= c * kOrder[j];
    for (int i = 0; i < 32; ++i) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

void reduce(uint8_t r[64]) {
    int64_t x[64];
    for (int i = 0; i < 64; ++i) x[i] = r[i];
    std::memset(r, 0, 64);
    modOrder(r, x);
}

/* S < L, compared as little-endian 256-bit numbers. */
bool scalarCanonical(const uint8_t s[32]) {
    for (int i = 31; i >= 0; --i) {
        if (s[i] < kOrder[i]) return true;
        if (s[i] > kOrder[i]) return false;
    }
    return false; /* equal to L */
}

void expandSeed(const SecretSeed& seed, uint8_t d[64]) {
    Digest512 h = sha512(seed.data(), seed.size());
    std::memcpy(d, h.data(), 64);
    d[0] &= 248;
    d[31] &= 127;
    d[31] |= 64;
}

} // namespace

PublicKey ed25519PublicKey(const SecretSeed& seed) noexcept {
    uint8_t d[64];
    expandSeed(seed, d);
    PublicKey pk {};
    pointPack(pk.data(), scalarBase(d, curve()));
    return pk;
}

Signature ed25519Sign(const SecretSeed& seed, const void* message, size_t size) noexcept {
    const Curve& c = curve();
    uint8_t d[64];
    expandSeed(seed, d);
    PublicKey pk {};
    pointPack(pk.data(), scalarBase(d, c));

    uint8_t r[64];
    {
        Sha512 h;
        h.update(d + 32, 32);
        h.update(message, size);
        Digest512 rd = h.finish();
        std::memcpy(r, rd.data(), 64);
    }
    reduce(r);
    Signature sig {};
    pointPack(sig.data(), scalarBase(r, c));

    uint8_t k[64];
    {
        Sha512 h;
        h.update(sig.data(), 32);
        h.update(pk.data(), 32);
        h.update(message, size);
        Digest512 kd = h.finish();
        std::memcpy(k, kd.data(), 64);
    }
    reduce(k);
    int64_t x[64] {};
    for (int i = 0; i < 32; ++i) x[i] = r[i];
    for (int i = 0; i < 32; ++i)
        for (int j = 0; j < 32; ++j) x[i + j] += (int64_t)k[i] * (int64_t)d[j];
    modOrder(sig.data() + 32, x);
    return sig;
}

bool ed25519Verify(const PublicKey& key, const void* message, size_t size, const Signature& sig) noexcept {
    const Curve& c = curve();
    if (!scalarCanonical(sig.data() + 32)) return false;
    Point q {};
    if (!unpackNegated(q, key.data(), c)) return false;
    uint8_t k[64];
    {
        Sha512 h;
        h.update(sig.data(), 32);
        h.update(key.data(), 32);
        h.update(message, size);
        Digest512 kd = h.finish();
        std::memcpy(k, kd.data(), 64);
    }
    reduce(k);
    Point p = scalarMult(q, k, c);
    Point sb = scalarBase(sig.data() + 32, c);
    pointAdd(p, sb, c);
    uint8_t t[32];
    pointPack(t, p);
    uint8_t diff = 0;
    for (int i = 0; i < 32; ++i) diff |= (uint8_t)(t[i] ^ sig[i]);
    return diff == 0;
}

SigningKey::SigningKey(const SecretSeed& seed) noexcept : seed_(seed), publicKey_(ed25519PublicKey(seed)) {}

std::string SigningKey::fingerprint() const {
    Digest256 d = sha256(publicKey_.data(), publicKey_.size());
    return toHex(d.data(), d.size());
}

Signature SigningKey::sign(const void* message, size_t size) const noexcept {
    return ed25519Sign(seed_, message, size);
}

}
