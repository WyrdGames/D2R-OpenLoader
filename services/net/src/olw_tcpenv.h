/* SPDX-License-Identifier: LGPL-3.0-or-later
 * TCP/IP environment handshake: the client manifest, host-side verification and the client's view of the reply. */
#pragma once

#include <openloader/net.h>
#include "olw_wire.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::olnet {

// An inner packet is an envelope without its 3-byte (id, outer length) prefix; the plugin channel adds that prefix.
inline constexpr size_t kTcpEnvInnerHeader = OLW_ENVELOPE_HDR - 3u;
inline constexpr size_t kTcpEnvInnerMax = kTcpEnvInnerHeader + OLW_FRAGMENT_HDR + OLW_FRAGMENT_DATA_MAX;
static_assert(kTcpEnvInnerMax == 242u, "a type 7 inner packet is at most 242 bytes");

inline constexpr uint32_t kTcpEnvProtocolVersion = 1u;
inline constexpr size_t kTcpEnvManifestMax = D2EM_MAX;
inline constexpr size_t kTcpEnvMaxClients = 32u;
inline constexpr uint64_t kTcpEnvReassemblyTimeoutNs = 30ull * 1000ull * 1000ull * 1000ull;
inline constexpr size_t kTcpEnvRefuseHexMax = 16u;
inline constexpr const char* kTcpEnvGroupContract = "contract";
inline constexpr const char* kTcpEnvGroupMod = "mod";

using TcpEnvDigest = std::array<uint8_t, 32>;

// modName empty means vanilla; the other strings are compared after canonicalisation.
struct TcpEnvIdentity {
    std::string gameBuild;
    std::string modName;
    std::string modSaveDir;
    std::string modInfoDigest;
};

// SHA-256 of kTcpEnvProtocolVersion and gameBuild, each u32 LE length-prefixed.
TcpEnvDigest tcpEnvContractDigest(const TcpEnvIdentity& identity) noexcept;
// SHA-256 of modName, modSaveDir (both ASCII-lowercased) and modInfoDigest (lowercase hex), each u32 LE length-prefixed.
TcpEnvDigest tcpEnvModDigest(const TcpEnvIdentity& identity) noexcept;
// SHA-256 of the contract digest followed by the mod digest (the ENVIRONMENT record).
TcpEnvDigest tcpEnvEnvironmentDigest(const TcpEnvIdentity& identity) noexcept;

struct TcpEnvInner {
    uint8_t type = 0;
    const uint8_t* body = nullptr;
    uint16_t bodyLen = 0;
};

// Accepts exactly one "D2RL" v1 inner packet with zero reserved bytes and a body that fills the rest of the buffer.
bool parseTcpEnvInner(const uint8_t* inner, size_t size, TcpEnvInner* out) noexcept;
std::vector<uint8_t> encodeTcpEnvInner(uint8_t type, const uint8_t* body, uint16_t bodyLen);

// Client side: the D2EM v3 manifest (VERSION, MOD unless vanilla, GROUPS contract + mod, ENVIRONMENT) and its type 7 fragments.
class TcpEnvClientManifest {
public:
    explicit TcpEnvClientManifest(const TcpEnvIdentity& identity);

    [[nodiscard]] const std::vector<uint8_t>& manifest() const noexcept { return manifest_; }
    // Type 7 inner packets in offset order, each at most kTcpEnvInnerMax bytes.
    [[nodiscard]] std::vector<std::vector<uint8_t>> fragments() const;

private:
    std::vector<uint8_t> manifest_;
};

// Host side: per-client reassembly of type 7 fragments and the comparison against the host identity. Thread-safe.
class TcpEnvHostVerifier {
public:
    enum class Verdict : uint8_t { None, Match, Refuse };

    struct FragmentResult {
        Verdict verdict = Verdict::None;
        std::vector<uint8_t> replyPacket; // type 8 or type 9 inner packet; set only when this fragment decided the verdict
        std::string detail;
    };

    explicit TcpEnvHostVerifier(const TcpEnvIdentity& host);

    // inner is a whole type 7 inner packet; nowNs is a monotonic clock.
    FragmentResult onFragment(uint32_t clientId, const uint8_t* inner, size_t size, uint64_t nowNs);

    [[nodiscard]] Verdict verdict(uint32_t clientId) const;
    [[nodiscard]] std::string detail(uint32_t clientId) const;
    void forgetClient(uint32_t clientId);
    void reset();

private:
    struct Client {
        std::vector<uint8_t> buffer;
        std::vector<uint8_t> have;
        uint32_t total = 0;
        uint32_t received = 0;
        uint64_t startedNs = 0;
        Verdict verdict = Verdict::None;
        std::string detail;
    };

    TcpEnvDigest contract_ {};
    TcpEnvDigest mod_ {};
    mutable std::mutex mutex_;
    std::unordered_map<uint32_t, Client> clients_;
};

// Client side: a host reply (type 8 Accept or type 9 Refuse).
struct TcpEnvClientReply {
    enum class Kind : uint8_t { Accept, Refuse };

    Kind kind = Kind::Accept;
    uint8_t refuseCode = 0;
    std::string group;
    std::string expected;
    std::string actual;

    // False for any other type or a malformed body.
    static bool parse(const uint8_t* inner, size_t size, TcpEnvClientReply* out);
    // One log line, e.g. "refused code=0x12 group=mod expected=<hex> actual=<hex>".
    [[nodiscard]] std::string logLine() const;
};

}
