/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * RFC 6455 client codec for the core's own WebSocket transport [NW-04].
 *
 * Pure functions and one incremental decoder; no sockets, no TLS, no
 * threads. A transport feeds received bytes to Decoder::Feed and frames
 * outgoing messages with EncodeFrame. Client frames are always masked;
 * server frames must not be. Fragments are joined before a message is
 * reported; a message past maxMessageBytes is a 1009 close, invalid UTF-8
 * text a 1007 close, every other protocol fault a 1002 close.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::websocket::codec {

enum Opcode : uint8_t {
    kContinuation = 0x0,
    kText = 0x1,
    kBinary = 0x2,
    kClose = 0x8,
    kPing = 0x9,
    kPong = 0xA,
};

/* Close codes this codec emits. */
constexpr uint16_t kCloseNormal = 1000;
constexpr uint16_t kCloseGoingAway = 1001;
constexpr uint16_t kCloseProtocol = 1002;
constexpr uint16_t kCloseInvalidData = 1007;
constexpr uint16_t kClosePolicy = 1008;
constexpr uint16_t kCloseTooBig = 1009;

/* RFC 3629 UTF-8: no overlongs, no surrogates, nothing past the last code point. */
bool IsValidUtf8(const char* data, size_t size) noexcept;

/* True for a close code a peer may send in a close frame (RFC 6455 7.4). */
bool IsSendableCloseCode(uint32_t code) noexcept;

/* One client frame: FIN bit, opcode, payload masked with maskKey. */
std::vector<uint8_t> EncodeFrame(uint8_t opcode, bool fin, const void* data, size_t size, uint32_t maskKey);

/* A close frame payload: code (big endian) + reason (<= 123 bytes). */
std::vector<uint8_t> EncodeClosePayload(uint16_t code, std::string_view reason);

/* Sec-WebSocket-Accept for a Sec-WebSocket-Key (base64(SHA-1(key + GUID))). */
std::string AcceptKey(std::string_view secWebSocketKey);

/* SHA-1 and base64 (exposed for the known-answer tests). */
void Sha1(const void* data, size_t size, uint8_t digest[20]) noexcept;
std::string Base64(const uint8_t* data, size_t size);

struct DecodedEvent {
    enum Kind : uint8_t { Message, Ping, Pong, Close, Error } kind = Message;
    bool isText = false;
    std::vector<uint8_t> payload; /* Message/Ping/Pong: data; Close: reason bytes */
    uint16_t closeCode = 0;       /* Close: the peer's code (1005 when none); Error: the code to close with */
};

class Decoder {
public:
    explicit Decoder(size_t maxMessageBytes) noexcept : max_(maxMessageBytes) {}

    /* Consume bytes; appends what completed to out. After an Error event the
     * decoder is failed and ignores further input (returns false). */
    bool Feed(const uint8_t* data, size_t size, std::vector<DecodedEvent>* out);

    bool failed() const noexcept { return failed_; }

private:
    bool Fail(uint16_t code, std::vector<DecodedEvent>* out);
    bool OnFrame(uint8_t opcode, bool fin, std::vector<uint8_t>&& payload, std::vector<DecodedEvent>* out);

    size_t max_;
    std::vector<uint8_t> buffer_;
    std::vector<uint8_t> message_;
    uint8_t messageOpcode_ = 0; /* 0 = no fragmented message open */
    bool failed_ = false;
};

} // namespace openloader::websocket::codec
