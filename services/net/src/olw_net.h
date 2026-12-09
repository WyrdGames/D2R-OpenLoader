/* SPDX-License-Identifier: MIT
 * D2RL net service: envelope dispatcher, handshake state machine, ServerPolicy,
 * Direct Join, wire profile and must-match settings.
 * Internal header for the services/net/ implementation. */
#pragma once

#include <openloader/net.h>
#include <openloader/host/backend/net.h>
#include "olw_wire.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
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
};

/* ---- ServerPolicy state ------------------------------------------------- */

struct PolicyState {
    ol_server_policy policy {};
    std::vector<ol_policy_script> scripts;
    bool present = false;
};

/* ---- Handshake result --------------------------------------------------- */

struct HandshakeState {
    ol_handshake_result result {};
    bool complete = false;
};

/* Policy flag bits a server may set on the wire. VERIFIED, KEY_TRUSTED and
 * ADMIN_UNLOCK are computed by the client (signature check, local key pins)
 * and are never copied from the wire; PRESENT is set by the client when a
 * policy has been accepted. */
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
    ol_result enumPolicyScripts(ol_policy_script* out, uint32_t capacity, uint32_t* outCount) const noexcept;
    ol_result getFactsStatus(ol_facts_status* out) const noexcept;

    /* Envelopes dropped as malformed or out of place (never ends a join). */
    [[nodiscard]] uint64_t envelopesDropped() const noexcept;
    /* Type 7 fragments discarded (duplicate, overlapping, out of range, wrong total). */
    [[nodiscard]] uint64_t fragmentsDiscarded() const noexcept;
    /* Complete manifests reassembled and validated / rejected as invalid D2EM. */
    [[nodiscard]] uint64_t manifestsReceived() const noexcept;
    [[nodiscard]] uint64_t manifestsRejected() const noexcept;

    using StateCallback = std::function<void(ol_join_state_t, ol_result)>;
    using PolicyCallback = std::function<void(const ol_server_policy&)>;
    using ProfileCallback = std::function<void(uint32_t)>;
    using FactCallback = std::function<void(const ol_fact&)>;
    using FactsFrameCallback = std::function<void(const uint8_t*, uint16_t)>;
    using ManifestCallback = std::function<void(const uint8_t*, uint32_t)>;

    void setStateCallback(StateCallback cb) noexcept;
    void setPolicyCallback(PolicyCallback cb) noexcept;
    void setProfileCallback(ProfileCallback cb) noexcept;
    void setFactCallback(FactCallback cb) noexcept;
    void setFactsFrameCallback(FactsFrameCallback cb) noexcept;
    void setManifestCallback(ManifestCallback cb) noexcept;

    void setNetBackend(const ol_net_backend* backend, void* userData) noexcept;
    void setManifest(std::vector<uint8_t> manifest) noexcept;

private:
    using Deferred = std::vector<std::function<void()>>;

    void defer(Deferred& work, std::function<void()> fn) noexcept;
    static void runDeferred(Deferred& work) noexcept;

    void setState(Deferred& work, ol_join_state_t newState, ol_result result) noexcept;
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

    /* backend */
    const ol_net_backend* netBackend_ = nullptr;
    void* netBackendUserData_ = nullptr;

    /* callbacks */
    StateCallback stateCallback_;
    PolicyCallback policyCallback_;
    ProfileCallback profileCallback_;
    FactCallback factCallback_;
    FactsFrameCallback factsFrameCallback_;
    ManifestCallback manifestCallback_;
};

}
