/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * <openloader/server_ref/d2rgs.h> - the server side of the OpenLoader wire,
 * as a d2rgs (or any game server) needs it. This is the reference for the
 * four d2rgs changes in docs/d2rgs/:
 *
 *   1. the 0xd0 "D2RL" envelope and the join handshake: reassembling the
 *      client's D2EM manifest (type 7), comparing digest groups, then accepting
 *      (type 8) or refusing (type 9);
 *   2. declared facts (type 17), see docs/design/facts-wire.md;
 *   3. ServerPolicy (type 16) with the v1.1 extension block (Lua policy,
 *      signing key, admin unlock, endpoints, signature), see
 *      docs/design/serverpolicy.md and docs/design/lua-ui-push.md;
 *   4. pushed Lua UI updates (type 18), signed, fragmented and gated on the
 *      client's CLIENT_CAPS.
 *
 * Everything here is plain bytes in, plain bytes out: no sockets, no game
 * types. The encoders are byte-exact with the test vectors in
 * docs/design/lua-ui-push.md section 6.
 */
#ifndef OPENLOADER_SERVER_REF_D2RGS_H
#define OPENLOADER_SERVER_REF_D2RGS_H

#include <openloader/api.h>
#include <openloader/net.h>
#include <openloader/server_ref/crypto.h>
#include <openloader/server_ref/server.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace openloader::server_ref::d2rgs {

using Bytes = std::vector<uint8_t>;

/* ---- 1. Envelope ----------------------------------------------------------- */

/* A whole 0xd0 frame (21-byte header + body). Empty when body > 65517. */
Bytes encodeEnvelope(uint8_t type, const uint8_t* body, size_t bodyLength);
inline Bytes encodeEnvelope(uint8_t type, const Bytes& body) { return encodeEnvelope(type, body.data(), body.size()); }

/* Validates a frame as a receiver does (d2rl-envelope.md, five checks).
 * On success *outBody points into frame. */
bool parseEnvelope(const uint8_t* frame, size_t size, uint8_t* outType, const uint8_t** outBody,
                   uint16_t* outBodyLength);

/* The CONTRACT group digest: SHA-256(0x01, profile, u32 LE apiVersion). */
crypto::Digest256 contractDigest(uint8_t wireProfile, uint32_t apiVersion = OL_API_VERSION);

/* Type 9 body. Strings are cut to 63 bytes. */
Bytes refuseBody(const std::string& group, const std::string& expectedHex, const std::string& actualHex);

/* ---- Manifest (type 7) ----------------------------------------------------- */

struct ManifestGroup {
    std::string name;
    crypto::Digest256 digest {};
};

struct Manifest {
    uint32_t versionMajor = 0, versionMinor = 0, versionBuild = 0;
    bool hasVersion = false;
    std::string modName;
    uint32_t modId = 0;
    bool hasMod = false;
    std::optional<uint32_t> clientCaps; /* CLIENT_CAPS (v1.1 clients) */
    std::optional<crypto::Digest256> environment;
    std::map<uint8_t, ManifestGroup> groups;
};

/* Parses a D2EM v3 manifest. Unknown tags are skipped; a duplicate tag, a
 * record that does not fit or trailing bytes fail. */
bool parseManifest(const uint8_t* data, size_t size, Manifest* out);
/* Encodes one (for tests and tools; a real client builds its own). The
 * ENVIRONMENT hash is computed from the groups (ids 1..7, empty = zeros). */
Bytes encodeManifest(const Manifest& manifest);
/* Splits a manifest into type 7 bodies (8-byte header + <= 216 bytes). */
std::vector<Bytes> manifestFragments(const Bytes& manifest);

/* ---- 2. Declared facts (type 17) ----------------------------------------- */

inline constexpr size_t kFactRecordSize = 20;
inline constexpr size_t kFactsHeaderSize = 8;
inline constexpr size_t kFactsPerFrameMax = (OL_NET_ENVELOPE_BODY_MAX - kFactsHeaderSize) / kFactRecordSize;

/* One type 17 body per call; facts.size() must be <= kFactsPerFrameMax. */
Bytes encodeFactsBody(uint16_t factsVersion, uint32_t serverFrame, const std::vector<Fact>& facts);
/* As many bodies as needed for any number of facts. */
std::vector<Bytes> encodeFactsBodies(uint16_t factsVersion, uint32_t serverFrame, const std::vector<Fact>& facts);

/* ---- 3. ServerPolicy (type 16) ------------------------------------------- */

struct PolicyScript {
    uint32_t flags = 0;          /* OL_SCRIPT_* */
    std::string name;            /* <= 63 bytes */
    std::string sha256Hex;       /* 64 lowercase hex digits */
};

struct LuaPolicy {
    uint32_t flags = 0;          /* OL_LUA_POLICY_* */
    uint32_t maxModuleBytes = 0;
    uint32_t maxTotalBytes = 0;
    uint32_t instructionBudget = 0;
    uint32_t memoryKiB = 0;
};

struct AdminUnlock {
    uint32_t scope = 0;          /* OL_LUA_UNLOCK_* */
    uint64_t notAfter = 0;       /* Unix seconds */
    std::array<uint8_t, 16> nonce {};
};

struct Endpoint {
    std::string name;            /* 1..63 of [A-Za-z0-9_.-] */
    std::string url;             /* wss://..., 1..255 bytes, no userinfo */
};

struct PolicyConfig {
    uint32_t flags = 0;          /* OL_POLICY_SIGNED, OL_POLICY_ADMIN_UNLOCK; client-computed bits are cleared */
    uint64_t capabilities = 0;   /* OL_POLICY_CAP_*; LUA, ENDPOINTS and DEV_TOOLS are added from the fields below */
    uint32_t policyVersion = 1;
    uint32_t factsVersion = 0;   /* 0 = no facts */
    uint32_t maxFrameSize = 4096;
    uint32_t wireProfile = OL_WIRE_PROFILE_VANILLA;
    bool allowDevTools = false;  /* dev-server opt-in; ORs OL_POLICY_CAP_DEV_TOOLS (default OFF) */
    std::vector<PolicyScript> scripts;

    /* The v1.1 extension block. It is sent when any of these is set. */
    bool extension = false;
    bool sendSigningKey = true;  /* SIGNING_KEY record (needs a key) */
    std::optional<LuaPolicy> lua;
    std::optional<AdminUnlock> unlock;
    std::vector<Endpoint> endpoints;
    bool signExtension = true;   /* SIGNATURE record (needs a key) */
};

/* Builds the type 16 body. key may be null (then nothing is signed and no
 * key is sent; OL_POLICY_SIGNED in flags is then OL_ERR_INVALID_ARG). */
ol_result buildPolicyBody(const PolicyConfig& config, const crypto::SigningKey* key, Bytes* out);

/* The message a detached local-script signature covers (for
 * OL_LUA_POLICY_SIGNATURE_REQUIRED, lua-ui-push.md 2.7): "openloader.script.v1"
 * || name NUL-padded to 64 || SHA-256 of the script (raw). A server operator
 * signs approved scripts with the policy key and ships the .sig files. */
Bytes scriptSignedMessage(const std::string& name, const crypto::Digest256& scriptSha);

/* ---- 4. Pushed UI (type 18) ---------------------------------------------- */

struct UiUpdate {
    uint8_t op = OL_NET_UI_OP_MODULE;
    uint16_t flags = 0;          /* OL_NET_UI_FLAG_REPLACE */
    uint32_t policyVersion = 1;
    uint32_t updateId = 1;
    std::string name;            /* 1..63 of [A-Za-z0-9_.], not starting with '.'; empty for RESET */
    Bytes payload;               /* MODULE: Lua source; CONSTANTS: ConstantsBuilder output */
};

/* The 132-byte message the push signature covers (lua-ui-push.md 3.4). */
Bytes uiPushSignedMessage(const UiUpdate& update, const crypto::Digest256& payloadSha);

/* Type 18 bodies for one update, in order; maxData bounds each fragment's
 * data (<= OL_NET_UI_PUSH_DATA_MAX). key null = unsigned (all-zero signature). */
ol_result buildUiPushBodies(const UiUpdate& update, const crypto::SigningKey* key, std::vector<Bytes>* out,
                            size_t maxData = OL_NET_UI_PUSH_DATA_MAX);

class ConstantsBuilder {
public:
    ConstantsBuilder& addBool(const std::string& key, bool value);
    ConstantsBuilder& addInt(const std::string& key, int64_t value);
    ConstantsBuilder& addNumber(const std::string& key, double value);
    ConstantsBuilder& addString(const std::string& key, const std::string& value);
    ConstantsBuilder& addColor(const std::string& key, uint32_t argb);
    /* OL_ERR_INVALID_ARG on a bad or duplicate key, NaN/infinite number,
     * long string; OL_ERR_LIMIT above 1024 entries or 65536 bytes. */
    ol_result build(Bytes* out) const;

private:
    struct Entry {
        uint8_t type;
        std::string key;
        Bytes value;
        bool bad;
    };
    std::vector<Entry> entries_;
};

/* ---- The per-client session ---------------------------------------------- */

struct SessionConfig {
    /* The server's own group digests; the client's must match each of them.
     * The CONTRACT group (1) is required (wire-profiles.md). */
    std::map<uint8_t, ManifestGroup> expected;
    /* Sent after the accept. nullopt = a Wave 1 server without policy. */
    std::optional<PolicyConfig> policy;
    /* The policy and push signing key (32-byte seed); nullopt = unsigned. */
    std::optional<crypto::SecretSeed> signingSeed;
};

enum class SessionState { Handshaking, Joined, Refused };

/* One connected client. Feed it every 0xd0 frame from that client; it hands
 * the frames to send to the sink. Not thread-safe: one session, one thread. */
class ServerSession {
public:
    using Sink = std::function<void(const Bytes& frame)>;

    ServerSession(SessionConfig config, Sink sink);
    ~ServerSession();
    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    /* Handles one frame from the client. Malformed frames are dropped and
     * counted, never fatal. */
    void onFrame(const uint8_t* frame, size_t size);

    [[nodiscard]] SessionState state() const noexcept { return state_; }
    [[nodiscard]] uint32_t clientCaps() const noexcept { return clientCaps_; }
    [[nodiscard]] const Manifest& manifest() const noexcept { return manifest_; }
    [[nodiscard]] uint64_t framesDropped() const noexcept { return dropped_; }
    [[nodiscard]] std::string refusedGroup() const { return refusedGroup_; }
    /* OL_OK, or why the configured policy could not be built at the accept
     * (then no policy is in effect: sendFacts answers OL_ERR_UNAVAILABLE and
     * pushUi OL_ERR_DENIED until sendPolicy succeeds). */
    [[nodiscard]] ol_result policyResult() const noexcept { return policyResult_; }

    /* Type 17, when joined and the policy has factsVersion != 0 (else
     * OL_ERR_UNAVAILABLE / OL_ERR_WRONG_PHASE). Splits large sets. */
    ol_result sendFacts(uint32_t serverFrame, const std::vector<Fact>& facts);
    /* Type 18. OL_ERR_WRONG_PHASE before the accept; OL_ERR_DENIED when the
     * client did not advertise UI_PUSH, the policy lacks UI_UPDATE or a LUA
     * record with UI_PUSH; OL_ERR_INVALID_ARG on a bad update (its
     * policyVersion is set from the policy). updateId is assigned here,
     * increasing per session; *outUpdateId gets it. */
    ol_result pushUi(UiUpdate update, uint32_t* outUpdateId = nullptr);
    /* Sends a later policy (a new type 16). OL_ERR_WRONG_PHASE before accept;
     * a policy that cannot be built is not sent and the one in effect stays. */
    ol_result sendPolicy(const PolicyConfig& policy);
    /* A plugin channel frame (types 1..5) or any other joined-state type. */
    ol_result sendRaw(uint8_t type, const Bytes& body);

private:
    void handleFragment(const uint8_t* body, uint16_t length);
    void complete();
    void send(uint8_t type, const Bytes& body);

    SessionConfig config_;
    Sink sink_;
    std::unique_ptr<crypto::SigningKey> key_;
    SessionState state_ = SessionState::Handshaking;
    Bytes buffer_;
    std::vector<uint8_t> have_;
    uint32_t total_ = 0;
    uint32_t received_ = 0;
    Manifest manifest_;
    uint32_t clientCaps_ = 0;
    uint64_t dropped_ = 0;
    std::string refusedGroup_;
    ol_result policyResult_ = OL_OK;
    uint32_t nextUpdateId_ = 1;
};

/* Relays a game's declared facts to sessions: collects Observer::onFact
 * during a frame and sends one type 17 set per session at onFrameEnd. */
class FactsRelay : public Observer {
public:
    explicit FactsRelay(ol_game game) : game_(game) {}
    void attach(ServerSession* session);
    void detach(ServerSession* session);
    void onFact(ol_game game, const Fact& fact) override;
    void onFrameEnd(ol_game game, uint32_t frame) override;
    [[nodiscard]] uint64_t factsSent() const noexcept { return sent_; }

private:
    ol_game game_;
    std::vector<ServerSession*> sessions_;
    std::vector<Fact> pending_;
    uint64_t sent_ = 0;
};

}

#endif
