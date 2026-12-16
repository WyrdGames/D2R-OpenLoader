/* SPDX-License-Identifier: LGPL-3.0-or-later
 * D2RL net service: envelope dispatcher, handshake state machine, ServerPolicy,
 * Direct Join, wire profile and must-match settings.
 * Internal header for the services/net/ implementation. */
#pragma once

#include <openloader/net.h>
#include <openloader/host/backend/net.h>
#include "olw_wire.h"
#include "olw_policy_ext.h"
#include "olw_ui_push.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::olnet {

/* ---- Must-match settings ------------------------------------------------ */

struct MustMatchEntry {
    std::string owner;
    std::string key;
};

class MustMatchRegistry {
public:
    ol_result declare(const char* owner, const char* configKey) noexcept;
    ol_result enumerate(ol_must_match* out, uint32_t capacity, uint32_t* outCount) const noexcept;

    void freeze() noexcept { frozen_.store(true); }
    [[nodiscard]] bool frozen() const noexcept { return frozen_.load(); }

private:
    mutable std::mutex mutex_;
    std::vector<MustMatchEntry> entries_;
    std::atomic<bool> frozen_ {false};
};

/* ---- Manifest builder --------------------------------------------------- */

class ManifestBuilder {
public:
    void setVersion(uint32_t major, uint32_t minor, uint32_t build) noexcept;
    void setMod(const char* name, uint32_t modId) noexcept;
    void setGroupDigest(uint8_t groupId, const char* name, const uint8_t digest[32]) noexcept;
    void setEnvironmentHash(const uint8_t hash[32]) noexcept;
    /* v1.1: the CLIENT_CAPS record (OL_NET_TLV_CLIENT_CAPS, u32); 0 = no record.
     * It belongs to no digest group. Use clientCapsFor(config). */
    void setClientCaps(uint32_t caps) noexcept { clientCaps_ = caps; }

    [[nodiscard]] std::vector<uint8_t> build() const;

private:
    struct GroupEntry {
        uint8_t groupId = 0;
        std::string name;
        uint8_t digest[32] {};
    };
    uint32_t verMajor_ = 0, verMinor_ = 0, verBuild_ = 0;
    std::string modName_;
    uint32_t modId_ = 0;
    bool hasMod_ = false;
    std::vector<GroupEntry> groups_;
    uint8_t envHash_[32] {};
    bool hasEnvHash_ = false;
    uint32_t clientCaps_ = 0;
};

/* ---- ServerPolicy state ------------------------------------------------- */

struct PolicyState {
    ol_server_policy policy {};
    std::vector<ol_policy_script> scripts;
    bool present = false;
    /* v1.1: the whole body, the extension block and the computed trust. */
    std::shared_ptr<const PolicySnapshot> snapshot;
};

/* ---- Handshake result --------------------------------------------------- */

struct HandshakeState {
    ol_handshake_result result {};
    bool complete = false;
};

/* Policy flag bits a server may set on the wire. VERIFIED, KEY_TRUSTED,
 * EXT_PRESENT and EXT_VERIFIED are computed by the client (signature checks,
 * local key pins) and are never copied from the wire; PRESENT is set by the
 * client when a policy has been accepted. ADMIN_UNLOCK is sent by the server
 * but reported only while the unlock is honoured (lua-ui-push.md 2.6). */
inline constexpr uint32_t kPolicyWireFlags = OL_POLICY_SIGNED;

/* ---- Join state machine ------------------------------------------------- */

/* Threading: every public entry point takes mutex_ only for its own state
 * changes. User callbacks and backend calls (connect/send/close) are queued
 * while the lock is held and run after it is released, so a callback may call
 * any getter (or requestJoin/leave) without deadlocking, and a host whose
 * connect() reports state synchronously does not re-enter a held lock. */
class JoinSession {
public:
    JoinSession();
    ~JoinSession();

    JoinSession(const JoinSession&) = delete;
    JoinSession& operator=(const JoinSession&) = delete;

    void requestJoin(const ol_direct_join_request* request) noexcept;
    void leave() noexcept;

    void onHostState(uint32_t hostState, int32_t hostResult) noexcept;
    void onEnvelope(const uint8_t* data, uint32_t size) noexcept;

    [[nodiscard]] ol_join_state_t state() const noexcept { return state_.load(); }
    [[nodiscard]] uint32_t wireProfile() const noexcept { return wireProfile_.load(); }

    void getJoinStatus(ol_join_status* out) const noexcept;
    void getHandshakeResult(ol_handshake_result* out) const noexcept;
    void getServerPolicy(ol_server_policy* out) const noexcept;
    [[nodiscard]] bool serverAllowsDevTools() const noexcept;
    ol_result enumPolicyScripts(ol_policy_script* out, uint32_t capacity, uint32_t* outCount) const noexcept;
    ol_result getFactsStatus(ol_facts_status* out) const noexcept;

    /* ---- v1.1 (docs/design/lua-ui-push.md) ---- */

    /* The [server_policy] settings (allow_ui_push, trusted_keys). Changing the
     * pins recomputes KEY_TRUSTED of the policy in effect. */
    void setServerPolicyConfig(ServerPolicyConfig config) noexcept;
    /* Clocks: Unix seconds (unlock expiry) and a monotonic millisecond clock
     * (the 30 s reassembly timeout). Defaults use the system clocks. */
    void setClocks(std::function<uint64_t()> unixSeconds, std::function<uint64_t()> monotonicMs) noexcept;

    ol_result checkScript(const char* name, const char* sha256) const noexcept;
    ol_result getServerPolicyBody(void* buffer, size_t capacity, size_t* outSize) const noexcept;
    ol_result getLuaPolicy(ol_lua_policy* out) const noexcept;
    ol_result checkLuaScript(const char* name, const char* sha256, const uint8_t* signature,
                             std::string* detail = nullptr) const noexcept;
    ol_result getEndpoint(const char* name, char* buffer, size_t capacity, size_t* outLength) const noexcept;
    /* Drops an unfinished type 18 update older than 30 s (call it from a frame or
     * timer; every type 18 arrival also checks). */
    void pollUiPush() noexcept;

    [[nodiscard]] uint64_t policyExtRejected() const noexcept;
    [[nodiscard]] uint64_t uiPushDropped() const noexcept;
    [[nodiscard]] uint64_t uiPushAdmitted() const noexcept;
    [[nodiscard]] uint32_t uiPushReplayMark() const noexcept;
    [[nodiscard]] std::vector<UiPushHeld::Entry> uiPushHeld() const;

    /* Envelopes dropped as malformed or out of place (never ends a join). */
    [[nodiscard]] uint64_t envelopesDropped() const noexcept;
    /* Type 7 fragments discarded (duplicate, overlapping, out of range, wrong total). */
    [[nodiscard]] uint64_t fragmentsDiscarded() const noexcept;
    /* Complete manifests reassembled and validated / rejected as invalid D2EM. */
    [[nodiscard]] uint64_t manifestsReceived() const noexcept;
    [[nodiscard]] uint64_t manifestsRejected() const noexcept;

    using StateCallback = std::function<void(ol_join_state_t, ol_result)>;
    using PolicyCallback = std::function<void(const ol_server_policy&)>;
    using DevToolsPolicyCallback = std::function<void(bool joined, bool serverAllowsDevTools)>;
    using ProfileCallback = std::function<void(uint32_t)>;
    using FactCallback = std::function<void(const ol_fact&)>;
    using FactsFrameCallback = std::function<void(const uint8_t*, uint16_t)>;
    using ManifestCallback = std::function<void(const uint8_t*, uint32_t)>;
    /* An admitted, complete type 18 update (OL_EVENT_UI_PUSH); the payload in
     * the event is valid during the call. */
    using UiPushCallback = std::function<void(const ol_event_ui_push&)>;
    /* One structured line per dropped type 18, rejected block or trust stop. */
    using LogCallback = std::function<void(const std::string&)>;

    void setStateCallback(StateCallback cb) noexcept;
    void setPolicyCallback(PolicyCallback cb) noexcept;
    void setDevToolsPolicyCallback(DevToolsPolicyCallback cb) noexcept;
    void setProfileCallback(ProfileCallback cb) noexcept;
    void setFactCallback(FactCallback cb) noexcept;
    void setFactsFrameCallback(FactsFrameCallback cb) noexcept;
    void setManifestCallback(ManifestCallback cb) noexcept;
    void setUiPushCallback(UiPushCallback cb) noexcept;
    void setLogCallback(LogCallback cb) noexcept;

    void setNetBackend(const ol_net_backend* backend, void* userData) noexcept;
    void setManifest(std::vector<uint8_t> manifest) noexcept;

private:
    using Deferred = std::vector<std::function<void()>>;

    void defer(Deferred& work, std::function<void()> fn) noexcept;
    static void runDeferred(Deferred& work) noexcept;

    void setState(Deferred& work, ol_join_state_t newState, ol_result result) noexcept;
    void notifyDevToolsPolicy(Deferred& work) noexcept;
    void deferClose(Deferred& work) noexcept;
    void failProtocol(Deferred& work, ol_result result) noexcept;
    void queueManifestFragments(Deferred& work) noexcept;
    void connectFailed(uint64_t generation, int32_t result) noexcept;
    void resetFragments() noexcept;

    void handleFragment(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void handleAccept(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void handleRefuse(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void handlePolicy(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void handleFacts(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void handleUiUpdate(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept;
    void resetUiPush() noexcept;
    void dropUiPush(Deferred& work, const char* reason, uint32_t updateId, const char* name) noexcept;
    void log(Deferred& work, std::string line) noexcept;
    [[nodiscard]] bool joinedNow() const noexcept { return accepted_ && connectedState(); }
    [[nodiscard]] uint64_t nowUnix() const noexcept;
    [[nodiscard]] uint64_t nowMs() const noexcept;

    [[nodiscard]] bool connectedState() const noexcept;

    mutable std::mutex mutex_;
    std::atomic<ol_join_state_t> state_ {OL_JOIN_IDLE};
    std::atomic<uint32_t> wireProfile_ {OL_WIRE_PROFILE_VANILLA};
    ol_result lastResult_ = OL_OK;
    bool accepted_ = false;
    uint64_t generation_ = 0; /* bumped per requestJoin; stale deferred work checks it */

    uint32_t offeredProfile_ = OL_WIRE_PROFILE_VANILLA;
    uint32_t port_ = 0;
    char host_[256] {};
    uint32_t timeoutMs_ = 0;

    HandshakeState handshake_ {};
    PolicyState policyState_ {};

    /* facts */
    uint32_t factsVersion_ = 0;
    uint32_t factsLastFrame_ = 0;
    uint64_t factsAccepted_ = 0;
    uint64_t factsRejected_ = 0;

    /* fragment reassembly (type 7) */
    std::vector<uint8_t> fragmentBuf_;
    std::vector<uint8_t> fragmentHave_; /* one flag per byte */
    uint32_t fragmentTotal_ = 0;
    uint32_t fragmentReceived_ = 0;
    uint64_t fragmentsDiscarded_ = 0;
    uint64_t manifestsReceived_ = 0;
    uint64_t manifestsRejected_ = 0;

    uint64_t envelopesDropped_ = 0;

    /* manifest to send */
    std::vector<uint8_t> manifest_;

    /* v1.1: configuration, type 18 */
    ServerPolicyConfig policyConfig_ {};
    std::function<uint64_t()> unixClock_;
    std::function<uint64_t()> monoClock_;
    UiPushReassembler uiReassembler_ {};
    UiPushHeld uiHeld_ {};
    uint64_t policyExtRejected_ = 0;
    uint64_t uiPushDropped_ = 0;
    uint64_t uiPushAdmitted_ = 0;

    /* backend */
    const ol_net_backend* netBackend_ = nullptr;
    void* netBackendUserData_ = nullptr;

    /* callbacks */
    StateCallback stateCallback_;
    PolicyCallback policyCallback_;
    DevToolsPolicyCallback devToolsPolicyCallback_;
    bool lastDevToolsJoined_ = false;
    bool lastDevToolsAllowed_ = false;
    bool devToolsNotified_ = false;
    ProfileCallback profileCallback_;
    FactCallback factCallback_;
    FactsFrameCallback factsFrameCallback_;
    ManifestCallback manifestCallback_;
    UiPushCallback uiPushCallback_;
    LogCallback logCallback_;
};

}
