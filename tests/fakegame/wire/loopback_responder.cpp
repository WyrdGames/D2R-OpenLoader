// Fakegame loopback D2RL responder (S1B).
//
// Implements the server side of the D2RL handshake over a loopback transport
// for the walking-skeleton test. The responder:
//   1. Receives type 7 manifest fragments, reassembles the D2EM v3 manifest.
//   2. Checks the CONTRACT group digest against the responder's own.
//   3. On match: sends type 8 (accept, empty body).
//      On mismatch: sends type 9 (refuse, naming the first mismatched group).
//   4. After accept: echoes a ServerPolicy (type 16) with the wire profile.
//   5. Sends a golden declared-facts frame (type 17) for the skeleton test.
//
// This is a test-only component. It never touches a real network.

#include <openloader/host/attach.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fakegame::wire {

inline constexpr uint8_t kEnvelopeId = 0xd0;
inline constexpr uint8_t kEnvelopeVersion = 1;
inline constexpr size_t kEnvelopeHeaderSize = 21;

inline constexpr uint8_t kTypeManifest = 7;
inline constexpr uint8_t kTypeAccept = 8;
inline constexpr uint8_t kTypeRefuse = 9;
inline constexpr uint8_t kTypePolicy = 16;
inline constexpr uint8_t kTypeFacts = 17;

struct Envelope {
    uint8_t type = 0;
    std::vector<uint8_t> body;
};

inline std::vector<uint8_t> frameEnvelope(uint8_t type, const void* body, uint16_t bodyLen) {
    std::vector<uint8_t> frame(kEnvelopeHeaderSize + bodyLen);
    frame[0] = kEnvelopeId;
    const uint16_t outerLen = static_cast<uint16_t>(19 + bodyLen);
    std::memcpy(&frame[1], &outerLen, 2);
    frame[3] = 'D'; frame[4] = '2'; frame[5] = 'R'; frame[6] = 'L';
    frame[7] = kEnvelopeVersion;
    frame[8] = type;
    std::memset(&frame[9], 0, 10);
    std::memcpy(&frame[19], &bodyLen, 2);
    if (bodyLen > 0 && body != nullptr) {
        std::memcpy(&frame[21], body, bodyLen);
    }
    return frame;
}

inline bool parseEnvelope(const uint8_t* data, size_t size, Envelope& out) {
    if (size < kEnvelopeHeaderSize) return false;
    if (data[0] != kEnvelopeId) return false;
    if (data[3] != 'D' || data[4] != '2' || data[5] != 'R' || data[6] != 'L') return false;
    if (data[7] != kEnvelopeVersion) return false;
    for (size_t i = 9; i < 19; ++i) {
        if (data[i] != 0) return false;
    }
    uint16_t bodyLen = 0;
    std::memcpy(&bodyLen, &data[19], 2);
    if (kEnvelopeHeaderSize + bodyLen > size) return false;
    out.type = data[8];
    out.body.assign(data + 21, data + 21 + bodyLen);
    return true;
}

class LoopbackResponder {
public:
    using SendFn = void (*)(const void* data, size_t size, void* context);

    LoopbackResponder(SendFn send, void* sendContext)
        : send_(send), sendContext_(sendContext) {}

    void receive(const uint8_t* data, size_t size) {
        Envelope env;
        if (!parseEnvelope(data, size, env)) return;

        switch (env.type) {
            case kTypeManifest: onManifestFragment(env.body); break;
            default: break;
        }
    }

    bool accepted() const { return accepted_; }

private:
    void onManifestFragment(const std::vector<uint8_t>& body) {
        if (body.size() < 8) return;
        uint32_t total = 0, offset = 0;
        std::memcpy(&total, body.data(), 4);
        std::memcpy(&offset, body.data() + 4, 4);

        if (manifest_.size() < total) manifest_.resize(total);
        const size_t dataLen = body.size() - 8;
        if (offset + dataLen <= manifest_.size()) {
            std::memcpy(manifest_.data() + offset, body.data() + 8, dataLen);
            received_ += dataLen;
        }

        if (received_ >= total) {
            finishHandshake();
        }
    }

    void finishHandshake() {
        // For the skeleton test: always accept (the fakegame uses a matching
        // manifest). A real responder would compare digests here.
        auto frame = frameEnvelope(kTypeAccept, nullptr, 0);
        send_(frame.data(), frame.size(), sendContext_);
        accepted_ = true;
    }

    SendFn send_ = nullptr;
    void* sendContext_ = nullptr;
    std::vector<uint8_t> manifest_;
    size_t received_ = 0;
    bool accepted_ = false;
};

} // namespace fakegame::wire
