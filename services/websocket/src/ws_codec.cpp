/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/websocket/ws_codec.h>

#include <cstring>

namespace openloader::websocket::codec {

bool IsValidUtf8(const char* data, size_t size) noexcept {
    const auto* s = reinterpret_cast<const uint8_t*>(data);
    size_t i = 0;
    while (i < size) {
        const uint8_t c = s[i];
        if (c < 0x80) { ++i; continue; }
        size_t n = 0;
        uint32_t cp = 0;
        uint32_t min = 0;
        if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; min = 0x10000; }
        else return false;
        if (size - i <= n) return false; /* truncated sequence */
        for (size_t k = 1; k <= n; ++k) {
            const uint8_t cc = s[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

bool IsSendableCloseCode(uint32_t code) noexcept {
    if (code >= 3000 && code <= 4999) return true;
    if (code < 1000 || code > 1014) return false;
    return code != 1004 && code != 1005 && code != 1006;
}

std::vector<uint8_t> EncodeFrame(uint8_t opcode, bool fin, const void* data, size_t size, uint32_t maskKey) {
    std::vector<uint8_t> out;
    out.reserve(size + 14);
    out.push_back(static_cast<uint8_t>((fin ? 0x80 : 0x00) | (opcode & 0x0F)));
    if (size < 126) {
        out.push_back(static_cast<uint8_t>(0x80 | size));
    } else if (size <= 0xFFFF) {
        out.push_back(0x80 | 126);
        out.push_back(static_cast<uint8_t>(size >> 8));
        out.push_back(static_cast<uint8_t>(size));
    } else {
        out.push_back(0x80 | 127);
        const uint64_t s = size;
        for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(s >> shift));
    }
    const uint8_t mask[4] = {static_cast<uint8_t>(maskKey >> 24), static_cast<uint8_t>(maskKey >> 16),
                             static_cast<uint8_t>(maskKey >> 8), static_cast<uint8_t>(maskKey)};
    out.insert(out.end(), mask, mask + 4);
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) out.push_back(static_cast<uint8_t>(p[i] ^ mask[i & 3]));
    return out;
}

std::vector<uint8_t> EncodeClosePayload(uint16_t code, std::string_view reason) {
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>(code >> 8));
    out.push_back(static_cast<uint8_t>(code));
    const size_t n = reason.size() > 123 ? 123 : reason.size();
    out.insert(out.end(), reason.begin(), reason.begin() + static_cast<std::ptrdiff_t>(n));
    return out;
}

namespace {
inline uint32_t Rol(uint32_t v, int n) noexcept { return (v << n) | (v >> (32 - n)); }
} // namespace

void Sha1(const void* data, size_t size, uint8_t digest[20]) noexcept {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    const auto* msg = static_cast<const uint8_t*>(data);
    const uint64_t bitLen = static_cast<uint64_t>(size) * 8u;
    const size_t total = ((size + 9 + 63) / 64) * 64;
    uint8_t block[64];
    for (size_t off = 0; off < total; off += 64) {
        for (size_t i = 0; i < 64; ++i) {
            const size_t pos = off + i;
            uint8_t b = 0;
            if (pos < size) b = msg[pos];
            else if (pos == size) b = 0x80;
            else if (pos >= total - 8) b = static_cast<uint8_t>(bitLen >> (8 * (total - 1 - pos)));
            block[i] = b;
        }
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t{block[4 * i]} << 24) | (uint32_t{block[4 * i + 1]} << 16) |
                   (uint32_t{block[4 * i + 2]} << 8) | uint32_t{block[4 * i + 3]};
        for (int i = 16; i < 80; ++i) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            const uint32_t t = Rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = Rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    for (int i = 0; i < 5; ++i) {
        digest[4 * i] = static_cast<uint8_t>(h[i] >> 24);
        digest[4 * i + 1] = static_cast<uint8_t>(h[i] >> 16);
        digest[4 * i + 2] = static_cast<uint8_t>(h[i] >> 8);
        digest[4 * i + 3] = static_cast<uint8_t>(h[i]);
    }
}

std::string Base64(const uint8_t* data, size_t size) {
    static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < size; i += 3) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8) | data[i + 2];
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i + 1 == size) {
        const uint32_t v = uint32_t{data[i]} << 16;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == size) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

std::string AcceptKey(std::string_view key) {
    std::string s(key);
    s += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t digest[20];
    Sha1(s.data(), s.size(), digest);
    return Base64(digest, sizeof(digest));
}

bool Decoder::Fail(uint16_t code, std::vector<DecodedEvent>* out) {
    failed_ = true;
    buffer_.clear();
    message_.clear();
    DecodedEvent ev;
    ev.kind = DecodedEvent::Error;
    ev.closeCode = code;
    out->push_back(std::move(ev));
    return false;
}

bool Decoder::Feed(const uint8_t* data, size_t size, std::vector<DecodedEvent>* out) {
    if (failed_ || out == nullptr) return false;
    if (size > 0 && data == nullptr) return Fail(kCloseProtocol, out);
    buffer_.insert(buffer_.end(), data, data + size);
    size_t pos = 0;
    for (;;) {
        const size_t avail = buffer_.size() - pos;
        if (avail < 2) break;
        const uint8_t b0 = buffer_[pos];
        const uint8_t b1 = buffer_[pos + 1];
        if ((b0 & 0x70) != 0) return Fail(kCloseProtocol, out);   /* RSV bits, no extensions */
        if ((b1 & 0x80) != 0) return Fail(kCloseProtocol, out);   /* server frames are unmasked */
        const bool fin = (b0 & 0x80) != 0;
        const uint8_t opcode = b0 & 0x0F;
        uint64_t len = b1 & 0x7F;
        size_t header = 2;
        if (len == 126) {
            if (avail < 4) break;
            len = (uint64_t{buffer_[pos + 2]} << 8) | buffer_[pos + 3];
            if (len < 126) return Fail(kCloseProtocol, out);
            header = 4;
        } else if (len == 127) {
            if (avail < 10) break;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | buffer_[pos + 2 + i];
            if ((len >> 63) != 0 || len <= 0xFFFF) return Fail(kCloseProtocol, out);
            header = 10;
        }
        const bool control = (opcode & 0x08) != 0;
        if (control && (!fin || len > 125)) return Fail(kCloseProtocol, out);
        const uint64_t pending = opcode == kContinuation ? message_.size() : 0;
        if (!control && len + pending > max_) return Fail(kCloseTooBig, out);
        if (avail - header < len) break;
        std::vector<uint8_t> payload(buffer_.begin() + static_cast<std::ptrdiff_t>(pos + header),
                                     buffer_.begin() + static_cast<std::ptrdiff_t>(pos + header + len));
        pos += header + static_cast<size_t>(len);
        if (!OnFrame(opcode, fin, std::move(payload), out)) return false;
    }
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(pos));
    return true;
}

bool Decoder::OnFrame(uint8_t opcode, bool fin, std::vector<uint8_t>&& payload, std::vector<DecodedEvent>* out) {
    switch (opcode) {
    case kText:
    case kBinary:
        if (messageOpcode_ != 0) return Fail(kCloseProtocol, out);
        message_ = std::move(payload);
        messageOpcode_ = opcode;
        break;
    case kContinuation:
        if (messageOpcode_ == 0) return Fail(kCloseProtocol, out);
        message_.insert(message_.end(), payload.begin(), payload.end());
        break;
    case kPing:
    case kPong: {
        DecodedEvent ev;
        ev.kind = opcode == kPing ? DecodedEvent::Ping : DecodedEvent::Pong;
        ev.payload = std::move(payload);
        out->push_back(std::move(ev));
        return true;
    }
    case kClose: {
        DecodedEvent ev;
        ev.kind = DecodedEvent::Close;
        if (payload.size() == 1) return Fail(kCloseProtocol, out);
        if (payload.empty()) {
            ev.closeCode = 1005;
        } else {
            ev.closeCode = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
            if (!IsSendableCloseCode(ev.closeCode)) return Fail(kCloseProtocol, out);
            ev.payload.assign(payload.begin() + 2, payload.end());
            if (!IsValidUtf8(reinterpret_cast<const char*>(ev.payload.data()), ev.payload.size()))
                return Fail(kCloseInvalidData, out);
        }
        out->push_back(std::move(ev));
        failed_ = true; /* nothing follows a close frame */
        return false;
    }
    default:
        return Fail(kCloseProtocol, out);
    }
    if (!fin) return true;
    DecodedEvent ev;
    ev.kind = DecodedEvent::Message;
    ev.isText = messageOpcode_ == kText;
    ev.payload = std::move(message_);
    message_.clear();
    messageOpcode_ = 0;
    if (ev.isText && !IsValidUtf8(reinterpret_cast<const char*>(ev.payload.data()), ev.payload.size()))
        return Fail(kCloseInvalidData, out);
    out->push_back(std::move(ev));
    return true;
}

} // namespace openloader::websocket::codec
