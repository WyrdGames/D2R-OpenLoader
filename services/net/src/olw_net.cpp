/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "olw_net.h"

#include "olw_crypto.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace openloader::olnet {

/* ---- MustMatchRegistry -------------------------------------------------- */

ol_result MustMatchRegistry::declare(const char* owner, const char* configKey) noexcept {
    if (owner == nullptr || configKey == nullptr) return OL_ERR_INVALID_ARG;
    if (owner[0] == '\0' || configKey[0] == '\0') return OL_ERR_INVALID_ARG;
    if (std::strlen(owner) >= sizeof(ol_must_match::owner) || std::strlen(configKey) >= sizeof(ol_must_match::key))
        return OL_ERR_INVALID_ARG;
    if (frozen_.load()) return OL_ERR_WRONG_PHASE;
    std::lock_guard lock(mutex_);
    if (frozen_.load()) return OL_ERR_WRONG_PHASE;
    for (const auto& e : entries_) {
        if (e.owner == owner && e.key == configKey) return OL_ERR_CONFLICT;
    }
    try {
        entries_.push_back({owner, configKey});
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

ol_result MustMatchRegistry::enumerate(ol_must_match* out, uint32_t capacity, uint32_t* outCount) const noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity != 0) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    uint32_t total = (uint32_t)entries_.size();
    uint32_t n = std::min(total, capacity);
    for (uint32_t i = 0; i < n; ++i) {
        std::memset(&out[i], 0, sizeof(ol_must_match));
        out[i].structSize = sizeof(ol_must_match);
        std::strncpy(out[i].owner, entries_[i].owner.c_str(), sizeof(out[i].owner) - 1);
        std::strncpy(out[i].key, entries_[i].key.c_str(), sizeof(out[i].key) - 1);
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

/* ---- ManifestBuilder ---------------------------------------------------- */

void ManifestBuilder::setVersion(uint32_t major, uint32_t minor, uint32_t build) noexcept {
    verMajor_ = major;
    verMinor_ = minor;
    verBuild_ = build;
}

void ManifestBuilder::setMod(const char* name, uint32_t modId) noexcept {
    if (name) {
        modName_ = name;
        modId_ = modId;
        hasMod_ = true;
    }
}

void ManifestBuilder::setGroupDigest(uint8_t groupId, const char* name, const uint8_t digest[32]) noexcept {
    if (name == nullptr || digest == nullptr) return;
    for (auto& g : groups_) {
        if (g.groupId == groupId) {
            g.name = name;
            std::memcpy(g.digest, digest, 32);
            return;
        }
    }
    GroupEntry ge;
    ge.groupId = groupId;
    ge.name = name;
    std::memcpy(ge.digest, digest, 32);
    groups_.push_back(ge);
}

void ManifestBuilder::setEnvironmentHash(const uint8_t hash[32]) noexcept {
    if (hash == nullptr) return;
    std::memcpy(envHash_, hash, 32);
    hasEnvHash_ = true;
}

std::vector<uint8_t> ManifestBuilder::build() const {
    std::vector<uint8_t> data;

    /* Header */
    data.resize(D2EM_HDR, 0);
    std::memcpy(data.data(), D2EM_MAGIC, 4);
    olw_write_u16(data.data() + 4, D2EM_VERSION);

    /* VERSION TLV */
    {
        size_t pos = data.size();
        data.resize(pos + D2EM_TLV_HDR + 12);
        olw_write_u16(data.data() + pos, D2EM_TAG_VERSION);
        olw_write_u32(data.data() + pos + 2, 12);
        olw_write_u32(data.data() + pos + D2EM_TLV_HDR, verMajor_);
        olw_write_u32(data.data() + pos + D2EM_TLV_HDR + 4, verMinor_);
        olw_write_u32(data.data() + pos + D2EM_TLV_HDR + 8, verBuild_);
    }

    /* MOD TLV */
    if (hasMod_) {
        uint32_t nameLen = (uint32_t)(modName_.size() + 1); /* NUL-terminated */
        uint32_t valLen = nameLen + 4;
        size_t pos = data.size();
        data.resize(pos + D2EM_TLV_HDR + valLen);
        olw_write_u16(data.data() + pos, D2EM_TAG_MOD);
        olw_write_u32(data.data() + pos + 2, valLen);
        std::memcpy(data.data() + pos + D2EM_TLV_HDR, modName_.c_str(), nameLen);
        olw_write_u32(data.data() + pos + D2EM_TLV_HDR + nameLen, modId_);
    }

    /* ENVIRONMENT TLV */
    if (hasEnvHash_) {
        size_t pos = data.size();
        data.resize(pos + D2EM_TLV_HDR + 32);
        olw_write_u16(data.data() + pos, D2EM_TAG_ENV);
        olw_write_u32(data.data() + pos + 2, 32);
        std::memcpy(data.data() + pos + D2EM_TLV_HDR, envHash_, 32);
    }

    /* CLIENT_CAPS TLV (v1.1, no digest group) */
    if (clientCaps_ != 0) {
        size_t pos = data.size();
        data.resize(pos + D2EM_TLV_HDR + 4);
        olw_write_u16(data.data() + pos, D2EM_TAG_CAPS);
        olw_write_u32(data.data() + pos + 2, 4);
        olw_write_u32(data.data() + pos + D2EM_TLV_HDR, clientCaps_);
    }

    /* GROUPS TLV */
    if (!groups_.empty()) {
        size_t tlvStart = data.size();
        data.resize(tlvStart + D2EM_TLV_HDR); /* placeholder for tag + length */
        olw_write_u16(data.data() + tlvStart, D2EM_TAG_GROUPS);

        for (const auto& g : groups_) {
            uint8_t nameLen = (uint8_t)std::min(g.name.size(), (size_t)63);
            size_t pos = data.size();
            data.resize(pos + 2 + nameLen + 32);
            data[pos] = g.groupId;
            data[pos + 1] = nameLen;
            std::memcpy(data.data() + pos + 2, g.name.c_str(), nameLen);
            std::memcpy(data.data() + pos + 2 + nameLen, g.digest, 32);
        }

        uint32_t groupsValueLen = (uint32_t)(data.size() - tlvStart - D2EM_TLV_HDR);
        olw_write_u32(data.data() + tlvStart + 2, groupsValueLen);
    }

    /* Finalize header */
    uint32_t recLen = (uint32_t)(data.size() - D2EM_HDR);
    olw_write_u32(data.data() + 6, recLen);

    return data;
}

/* ---- JoinSession -------------------------------------------------------- */

namespace {

/* Protocol errors (malformed handshake reply, profile echo mismatch). */
constexpr ol_result kProtocolError = OL_ERR_INTERNAL;

uint32_t groupIdFromName(const char* name) noexcept {
    static const char* const kNames[] = {"contract", "excel_code", "excel_table", "mod",
                                         "setting", "shared_plugin", "memory_patch"};
    for (uint32_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (std::strcmp(name, kNames[i]) == 0) return i + 1;
    }
    return 0;
}

}

JoinSession::JoinSession() = default;
JoinSession::~JoinSession() = default;

void JoinSession::defer(Deferred& work, std::function<void()> fn) noexcept {
    try {
        work.push_back(std::move(fn));
    } catch (...) {
        /* Out of memory: the notification is lost, state is still consistent. */
    }
}

void JoinSession::runDeferred(Deferred& work) noexcept {
    for (auto& fn : work) {
        if (fn) fn();
    }
    work.clear();
}

void JoinSession::setStateCallback(StateCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    stateCallback_ = std::move(cb);
}
void JoinSession::setPolicyCallback(PolicyCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    policyCallback_ = std::move(cb);
}
void JoinSession::setDevToolsPolicyCallback(DevToolsPolicyCallback cb) noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        devToolsPolicyCallback_ = std::move(cb);
        devToolsNotified_ = false;
        if (devToolsPolicyCallback_) notifyDevToolsPolicy(work);
    }
    runDeferred(work);
}
void JoinSession::setProfileCallback(ProfileCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    profileCallback_ = std::move(cb);
}
void JoinSession::setFactCallback(FactCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    factCallback_ = std::move(cb);
}
void JoinSession::setFactsFrameCallback(FactsFrameCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    factsFrameCallback_ = std::move(cb);
}
void JoinSession::setManifestCallback(ManifestCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    manifestCallback_ = std::move(cb);
}

void JoinSession::setNetBackend(const ol_net_backend* backend, void* userData) noexcept {
    std::lock_guard lock(mutex_);
    netBackend_ = backend;
    netBackendUserData_ = userData;
}

void JoinSession::setManifest(std::vector<uint8_t> manifest) noexcept {
    std::lock_guard lock(mutex_);
    manifest_ = std::move(manifest);
}

bool JoinSession::connectedState() const noexcept {
    auto s = state_.load();
    return s == OL_JOIN_HANDSHAKE || s == OL_JOIN_ACCEPTED || s == OL_JOIN_ENTERING || s == OL_JOIN_IN_GAME;
}

void JoinSession::notifyDevToolsPolicy(Deferred& work) noexcept {
    if (!devToolsPolicyCallback_) return;
    const bool joined = joinedNow();
    const bool allowed =
        joined && policyState_.present && (policyState_.policy.capabilities & OL_POLICY_CAP_DEV_TOOLS) != 0;
    if (devToolsNotified_ && joined == lastDevToolsJoined_ && allowed == lastDevToolsAllowed_) return;
    try {
        DevToolsPolicyCallback cb = devToolsPolicyCallback_;
        devToolsNotified_ = true;
        lastDevToolsJoined_ = joined;
        lastDevToolsAllowed_ = allowed;
        defer(work, [cb = std::move(cb), joined, allowed] { cb(joined, allowed); });
    } catch (...) {
    }
}

void JoinSession::setState(Deferred& work, ol_join_state_t newState, ol_result result) noexcept {
    state_.store(newState);
    lastResult_ = result;
    notifyDevToolsPolicy(work);
    if (stateCallback_) {
        try {
            StateCallback cb = stateCallback_;
            defer(work, [cb = std::move(cb), newState, result] { cb(newState, result); });
        } catch (...) {
        }
    }
}

void JoinSession::deferClose(Deferred& work) noexcept {
    if (netBackend_ == nullptr || netBackend_->close == nullptr) return;
    auto closeFn = netBackend_->close;
    void* ud = netBackendUserData_;
    defer(work, [closeFn, ud] { closeFn(ud); });
}

void JoinSession::failProtocol(Deferred& work, ol_result result) noexcept {
    if (state_.load() == OL_JOIN_HANDSHAKE) {
        handshake_.result.structSize = sizeof(ol_handshake_result);
        handshake_.result.outcome = OL_HANDSHAKE_FAILED;
        handshake_.complete = true;
    }
    accepted_ = false;
    notifyDevToolsPolicy(work);
    resetFragments();
    resetUiPush();
    deferClose(work);
    setState(work, OL_JOIN_FAILED, result);
}

void JoinSession::resetFragments() noexcept {
    fragmentBuf_.clear();
    fragmentHave_.clear();
    fragmentTotal_ = 0;
    fragmentReceived_ = 0;
}

void JoinSession::requestJoin(const ol_direct_join_request* request) noexcept {
    if (request == nullptr) return;
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        auto s = state_.load();
        if (s != OL_JOIN_IDLE && s != OL_JOIN_CLOSED && s != OL_JOIN_REFUSED && s != OL_JOIN_FAILED) return;

        ++generation_;
        offeredProfile_ = request->wireProfile;
        port_ = request->port;
        timeoutMs_ = request->timeoutMs;
        std::memset(host_, 0, sizeof(host_));
        if (request->host) std::strncpy(host_, request->host, sizeof(host_) - 1);

        accepted_ = false;
        handshake_ = {};
        policyState_ = {};
        resetUiPush();
        factsVersion_ = 0;
        factsLastFrame_ = 0;
        factsAccepted_ = 0;
        factsRejected_ = 0;
        resetFragments();
        wireProfile_.store(OL_WIRE_PROFILE_VANILLA);

        setState(work, OL_JOIN_CONNECTING, OL_OK);

        if (netBackend_ && netBackend_->connect) {
            auto connectFn = netBackend_->connect;
            void* ud = netBackendUserData_;
            uint64_t gen = generation_;
            /* host_ is copied: the closure runs after the lock is released. */
            std::string hostCopy;
            try {
                hostCopy = host_;
            } catch (...) {
            }
            uint32_t port = port_;
            uint32_t timeout = timeoutMs_;
            defer(work, [this, connectFn, ud, gen, hostCopy = std::move(hostCopy), port, timeout] {
                int32_t r = connectFn(hostCopy.c_str(), port, timeout, ud);
                if (r != OL_OK) connectFailed(gen, r);
            });
        }
    }
    runDeferred(work);
}

void JoinSession::connectFailed(uint64_t generation, int32_t result) noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        if (generation != generation_) return;
        if (state_.load() != OL_JOIN_CONNECTING) return;
        setState(work, OL_JOIN_FAILED, result);
    }
    runDeferred(work);
}

void JoinSession::leave() noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        auto s = state_.load();
        if (s == OL_JOIN_IDLE || s == OL_JOIN_CLOSED || s == OL_JOIN_REFUSED || s == OL_JOIN_FAILED) return;
        accepted_ = false;
        notifyDevToolsPolicy(work);
        resetFragments();
        resetUiPush();
        deferClose(work);
        setState(work, OL_JOIN_CLOSED, OL_OK);
    }
    runDeferred(work);
}

void JoinSession::onHostState(uint32_t hostState, int32_t hostResult) noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        auto s = state_.load();
        bool terminal = s == OL_JOIN_IDLE || s == OL_JOIN_CLOSED || s == OL_JOIN_REFUSED || s == OL_JOIN_FAILED;
        switch (hostState) {
        case OL_NET_STATE_IDLE:
            break;
        case OL_NET_STATE_CONNECTING:
            break; /* requestJoin already entered CONNECTING */
        case OL_NET_STATE_CONNECTED:
            if (s != OL_JOIN_CONNECTING) break;
            setState(work, OL_JOIN_HANDSHAKE, OL_OK);
            queueManifestFragments(work);
            break;
        case OL_NET_STATE_CLOSED:
        case OL_NET_STATE_FAILED:
            if (terminal) break;
            if (s == OL_JOIN_HANDSHAKE && !handshake_.complete) {
                handshake_.result.structSize = sizeof(ol_handshake_result);
                handshake_.result.outcome = OL_HANDSHAKE_FAILED;
                handshake_.complete = true;
            }
            accepted_ = false;
            notifyDevToolsPolicy(work);
            resetFragments();
            resetUiPush();
            setState(work, hostState == OL_NET_STATE_CLOSED ? OL_JOIN_CLOSED : OL_JOIN_FAILED, hostResult);
            break;
        default:
            break;
        }
    }
    runDeferred(work);
}

void JoinSession::queueManifestFragments(Deferred& work) noexcept {
    if (manifest_.empty() || manifest_.size() > D2EM_MAX || !netBackend_ || !netBackend_->send) return;

    auto sendFn = netBackend_->send;
    void* ud = netBackendUserData_;
    std::vector<std::vector<uint8_t>> envelopes;
    try {
        uint32_t total = (uint32_t)manifest_.size();
        uint32_t offset = 0;
        while (offset < total) {
            uint16_t chunkLen = (uint16_t)std::min((uint32_t)OL_NET_FRAGMENT_DATA_MAX, total - offset);

            uint8_t fragBuf[OLW_FRAGMENT_HDR + OL_NET_FRAGMENT_DATA_MAX];
            size_t fragSize = olw_fragment_encode(total, offset, manifest_.data() + offset, chunkLen, fragBuf,
                                                  sizeof(fragBuf));

            std::vector<uint8_t> env(OLW_ENVELOPE_HDR + fragSize);
            size_t envSize = olw_envelope_encode(OL_NET_TYPE_MANIFEST, fragBuf, (uint16_t)fragSize, env.data(),
                                                 env.size());
            env.resize(envSize);
            envelopes.push_back(std::move(env));
            offset += chunkLen;
        }
    } catch (...) {
        return;
    }
    defer(work, [sendFn, ud, envelopes = std::move(envelopes)] {
        for (const auto& env : envelopes) sendFn(env.data(), (uint32_t)env.size(), ud);
    });
}

void JoinSession::onEnvelope(const uint8_t* data, uint32_t size) noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        olw_envelope env {};
        if (data == nullptr || olw_envelope_parse(data, size, &env) != OLW_PARSE_OK) {
            ++envelopesDropped_;
            return;
        }
        switch (env.type) {
        case OL_NET_TYPE_MANIFEST:
            handleFragment(work, env.body, env.bodyLen);
            break;
        case OL_NET_TYPE_ACCEPT:
            handleAccept(work, env.body, env.bodyLen);
            break;
        case OL_NET_TYPE_REFUSE:
            handleRefuse(work, env.body, env.bodyLen);
            break;
        case OL_NET_TYPE_SERVER_POLICY:
            handlePolicy(work, env.body, env.bodyLen);
            break;
        case OL_NET_TYPE_FACTS:
            handleFacts(work, env.body, env.bodyLen);
            break;
        case OL_NET_TYPE_UI_UPDATE:
            handleUiUpdate(work, env.body, env.bodyLen);
            break;
        default:
            break;
        }
    }
    runDeferred(work);
}

void JoinSession::handleFragment(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept {
    if (!connectedState()) {
        ++envelopesDropped_;
        return;
    }
    olw_fragment frag {};
    if (olw_fragment_parse(body, bodyLen, &frag) != 0 || frag.total < D2EM_HDR || frag.dataLen == 0) {
        ++fragmentsDiscarded_;
        return;
    }

    if (fragmentTotal_ == 0) {
        try {
            fragmentBuf_.assign(frag.total, 0);
            fragmentHave_.assign(frag.total, 0);
        } catch (...) {
            resetFragments();
            ++fragmentsDiscarded_;
            return;
        }
        fragmentTotal_ = frag.total;
        fragmentReceived_ = 0;
    } else if (frag.total != fragmentTotal_) {
        ++fragmentsDiscarded_;
        return;
    }

    /* Duplicate or overlapping data is discarded whole: first copy wins. */
    for (uint32_t i = 0; i < frag.dataLen; ++i) {
        if (fragmentHave_[frag.offset + i]) {
            ++fragmentsDiscarded_;
            return;
        }
    }
    std::memcpy(fragmentBuf_.data() + frag.offset, frag.data, frag.dataLen);
    std::memset(fragmentHave_.data() + frag.offset, 1, frag.dataLen);
    fragmentReceived_ += frag.dataLen;

    if (fragmentReceived_ < fragmentTotal_) return;

    std::vector<uint8_t> complete = std::move(fragmentBuf_);
    resetFragments();
    if (d2em_iter_tlvs(complete.data(), complete.size(), nullptr, 0) < 0) {
        ++manifestsRejected_;
        return;
    }
    ++manifestsReceived_;
    if (manifestCallback_) {
        try {
            ManifestCallback cb = manifestCallback_;
            defer(work, [cb = std::move(cb), complete = std::move(complete)] {
                cb(complete.data(), (uint32_t)complete.size());
            });
        } catch (...) {
        }
    }
}

void JoinSession::handleAccept(Deferred& work, const uint8_t*, uint16_t bodyLen) noexcept {
    if (state_.load() != OL_JOIN_HANDSHAKE || handshake_.complete) {
        ++envelopesDropped_;
        return;
    }
    /* Type 8 has no body; anything else is a malformed handshake reply. */
    if (bodyLen != 0) {
        failProtocol(work, kProtocolError);
        return;
    }

    handshake_.result.structSize = sizeof(ol_handshake_result);
    handshake_.result.outcome = OL_HANDSHAKE_ACCEPTED;
    handshake_.complete = true;
    accepted_ = true;
    notifyDevToolsPolicy(work);
    resetUiPush(); /* the type 18 replay mark starts at 0 for each accept */

    uint32_t profile = offeredProfile_;
    wireProfile_.store(profile);
    if (profileCallback_) {
        try {
            ProfileCallback cb = profileCallback_;
            defer(work, [cb = std::move(cb), profile] { cb(profile); });
        } catch (...) {
        }
    }

    setState(work, OL_JOIN_ACCEPTED, OL_OK);
    setState(work, OL_JOIN_ENTERING, OL_OK);
    setState(work, OL_JOIN_IN_GAME, OL_OK);
}

void JoinSession::handleRefuse(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept {
    if (state_.load() != OL_JOIN_HANDSHAKE || handshake_.complete) {
        ++envelopesDropped_;
        return;
    }

    handshake_.result = {};
    handshake_.result.structSize = sizeof(ol_handshake_result);
    handshake_.result.outcome = OL_HANDSHAKE_REFUSED;

    olw_refuse ref {};
    if (olw_refuse_parse(body, bodyLen, &ref) == 0) {
        handshake_.result.refuseCode = ref.code;
        uint8_t gLen = std::min(ref.groupLen, (uint8_t)31);
        std::memcpy(handshake_.result.groupName, ref.group, gLen);
        uint8_t eLen = std::min(ref.expectedLen, (uint8_t)63);
        std::memcpy(handshake_.result.expected, ref.expected, eLen);
        uint8_t aLen = std::min(ref.actualLen, (uint8_t)63);
        std::memcpy(handshake_.result.actual, ref.actual, aLen);
        handshake_.result.group = groupIdFromName(handshake_.result.groupName);
    }
    handshake_.complete = true;
    resetFragments();
    deferClose(work);
    setState(work, OL_JOIN_REFUSED, OL_OK);
}

void JoinSession::handlePolicy(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept {
    /* ServerPolicy is only valid after the type 8 accept. */
    if (!accepted_ || !connectedState()) {
        ++envelopesDropped_;
        return;
    }

    olw_server_policy parsed {};
    if (olw_policy_parse(body, bodyLen, &parsed) != 0 || parsed.reserved != 0) {
        ++envelopesDropped_;
        return;
    }

    /* The echo must match the handshake-selected profile, else the join ends. */
    if (parsed.wireProfile != wireProfile_.load()) {
        failProtocol(work, kProtocolError);
        return;
    }

    /* Script list: bounds are checked before anything is stored. */
    size_t scriptStart = OLW_POLICY_FIXED_SIZE;
    if (parsed.flags & OL_POLICY_SIGNED) {
        if (bodyLen < OLW_POLICY_FIXED_SIZE + 2u) {
            ++envelopesDropped_;
            return;
        }
        uint16_t sigLen = olw_read_u16(body + OLW_POLICY_FIXED_SIZE);
        scriptStart = OLW_POLICY_FIXED_SIZE + 2u + (size_t)sigLen;
        if (scriptStart > bodyLen) {
            ++envelopesDropped_;
            return;
        }
    }
    size_t avail = (size_t)bodyLen - scriptStart;
    if ((uint64_t)parsed.scriptCount * OLW_POLICY_SCRIPT_ENTRY > (uint64_t)avail) {
        ++envelopesDropped_;
        return;
    }

    std::vector<ol_policy_script> scripts;
    try {
        scripts.reserve(parsed.scriptCount);
        for (uint32_t i = 0; i < parsed.scriptCount; ++i) {
            size_t off = scriptStart + (size_t)i * OLW_POLICY_SCRIPT_ENTRY;
            ol_policy_script script {};
            script.structSize = sizeof(ol_policy_script);
            script.flags = olw_read_u32(body + off);
            std::memcpy(script.name, body + off + 4, 64);
            script.name[63] = '\0';
            std::memcpy(script.sha256, body + off + 68, 72);
            script.sha256[71] = '\0';
            scripts.push_back(script);
        }
    } catch (...) {
        ++envelopesDropped_;
        return;
    }

    /* v1.1: the extension block, its signatures and the local trust. A bad
     * block is ignored (the v1 policy still applies) and never ends the join. */
    std::shared_ptr<PolicySnapshot> snapshot;
    try {
        snapshot = std::make_shared<PolicySnapshot>();
    } catch (...) {
        ++envelopesDropped_;
        return;
    }
    if (!buildPolicySnapshot(body, bodyLen, scriptStart, parsed.scriptCount, policyConfig_, *snapshot)) {
        ++envelopesDropped_;
        return;
    }
    if (snapshot->extStatus == PolicyExtStatus::Rejected) {
        ++policyExtRejected_;
        log(work, std::string("net.policy_ext rejected reason=") + (snapshot->extReason ? snapshot->extReason : "?") +
                      " policyVersion=" + std::to_string(parsed.policyVersion));
    } else if (snapshot->extStatus == PolicyExtStatus::Parsed && snapshot->ext.endpointsInvalid) {
        log(work, "net.policy_ext endpoints_ignored reason=endpoints_invalid policyVersion=" +
                      std::to_string(parsed.policyVersion));
    }
    if (snapshot->trustNote != nullptr) {
        log(work, std::string("net.policy_ext untrusted reason=") + snapshot->trustNote +
                      " policyVersion=" + std::to_string(parsed.policyVersion));
    }

    ol_server_policy policy {};
    policy.structSize = sizeof(ol_server_policy);
    /* Only wire-allowed bits are copied; VERIFIED / KEY_TRUSTED / EXT_* are
     * client-computed (signatures + local key pins) and ADMIN_UNLOCK is
     * reported only while honoured. */
    policy.flags = (parsed.flags & kPolicyWireFlags) | snapshot->reportedFlags(nowUnix());
    policy.capabilities = parsed.capabilities;
    policy.policyVersion = parsed.policyVersion;
    policy.factsVersion = parsed.factsVersion;
    policy.maxFrameSize = parsed.maxFrameSize;
    policy.wireProfile = parsed.wireProfile;
    policy.scriptCount = (uint32_t)scripts.size();
    policy.reserved = 0;
    std::memcpy(policy.keyFingerprint, parsed.keyFingerprint, sizeof(policy.keyFingerprint));
    policy.keyFingerprint[sizeof(policy.keyFingerprint) - 1] = '\0';

    policyState_.present = true;
    policyState_.policy = policy;
    policyState_.scripts = std::move(scripts);
    policyState_.snapshot = std::move(snapshot);
    factsVersion_ = parsed.factsVersion;

    /* Section 3.7: a new policy discards any unfinished update; held content
     * that no longer passes rules 3 and 4 is dropped from the accounting
     * (openloader-lua unloads it on OL_EVENT_SERVER_POLICY). */
    if (uiReassembler_.inFlight()) {
        uiReassembler_.discard();
        ++uiPushDropped_;
        log(work, "net.ui_push dropped reason=new_policy");
    }
    uiHeld_.revalidate(policyState_.snapshot.get(), joinedNow(), policyConfig_, nowUnix());
    notifyDevToolsPolicy(work);

    if (policyCallback_) {
        try {
            PolicyCallback cb = policyCallback_;
            defer(work, [cb = std::move(cb), policy] { cb(policy); });
        } catch (...) {
        }
    }
}

void JoinSession::handleFacts(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept {
    /* Every dropped facts frame is counted; a bad frame never ends the join. */
    if (state_.load() != OL_JOIN_IN_GAME || factsVersion_ == 0) {
        ++factsRejected_;
        return;
    }

    olw_facts_frame frame {};
    if (olw_facts_parse(body, bodyLen, factsVersion_, &frame) != OLW_FACTS_OK) {
        ++factsRejected_;
        return;
    }

    try {
        if (factsFrameCallback_) {
            FactsFrameCallback cb = factsFrameCallback_;
            std::vector<uint8_t> copy(body, body + bodyLen);
            defer(work, [cb = std::move(cb), copy = std::move(copy)] { cb(copy.data(), (uint16_t)copy.size()); });
        }
        if (factCallback_ && frame.recordCount > 0) {
            std::vector<ol_fact> facts;
            facts.reserve(frame.recordCount);
            for (uint16_t i = 0; i < frame.recordCount; ++i) {
                olw_fact_record rec {};
                olw_fact_decode(frame.records + (size_t)i * OLW_FACT_RECORD, &rec);
                ol_fact fact {};
                fact.structSize = sizeof(ol_fact);
                fact.kind = rec.kind;
                fact.unitType = rec.unitType;
                fact.unitId = rec.unitId;
                fact.key = rec.key;
                fact.layer = rec.layer;
                fact.value = rec.value;
                fact.frame = rec.frame;
                facts.push_back(fact);
            }
            FactCallback cb = factCallback_;
            defer(work, [cb = std::move(cb), facts = std::move(facts)] {
                for (const auto& f : facts) cb(f);
            });
        }
    } catch (...) {
        ++factsRejected_;
        return;
    }

    factsLastFrame_ = frame.serverFrame;
    ++factsAccepted_;
}

void JoinSession::getJoinStatus(ol_join_status* out) const noexcept {
    if (out == nullptr) return;
    std::lock_guard lock(mutex_);
    std::memset(out, 0, sizeof(ol_join_status));
    out->structSize = sizeof(ol_join_status);
    out->state = state_.load();
    out->lastResult = lastResult_;
    out->port = port_;
    static_assert(sizeof(out->host) == sizeof(host_), "host buffer sizes differ");
    std::memcpy(out->host, host_, sizeof(out->host));
    out->host[sizeof(out->host) - 1] = '\0';
}

void JoinSession::getHandshakeResult(ol_handshake_result* out) const noexcept {
    if (out == nullptr) return;
    std::lock_guard lock(mutex_);
    *out = handshake_.result;
    out->structSize = sizeof(ol_handshake_result);
}

void JoinSession::getServerPolicy(ol_server_policy* out) const noexcept {
    if (out == nullptr) return;
    std::lock_guard lock(mutex_);
    if (policyState_.present) {
        *out = policyState_.policy;
        /* ADMIN_UNLOCK lapses at notAfter: re-checked at every read. */
        if (policyState_.snapshot)
            out->flags = (out->flags & kPolicyWireFlags) | policyState_.snapshot->reportedFlags(nowUnix());
    } else {
        std::memset(out, 0, sizeof(ol_server_policy));
    }
    out->structSize = sizeof(ol_server_policy);
}

bool JoinSession::serverAllowsDevTools() const noexcept {
    std::lock_guard lock(mutex_);
    return joinedNow() && policyState_.present && (policyState_.policy.capabilities & OL_POLICY_CAP_DEV_TOOLS) != 0;
}

ol_result JoinSession::enumPolicyScripts(ol_policy_script* out, uint32_t capacity, uint32_t* outCount) const noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity != 0) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    uint32_t total = (uint32_t)policyState_.scripts.size();
    uint32_t n = std::min(total, capacity);
    for (uint32_t i = 0; i < n; ++i) out[i] = policyState_.scripts[i];
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result JoinSession::getFactsStatus(ol_facts_status* out) const noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    std::memset(out, 0, sizeof(ol_facts_status));
    out->structSize = sizeof(ol_facts_status);
    out->version = factsVersion_;
    out->flags = factsAccepted_ > 0 ? OL_FACTS_ACTIVE : 0;
    out->lastFrame = factsLastFrame_;
    out->framesAccepted = factsAccepted_;
    out->framesRejected = factsRejected_;
    return OL_OK;
}

uint64_t JoinSession::envelopesDropped() const noexcept {
    std::lock_guard lock(mutex_);
    return envelopesDropped_;
}

uint64_t JoinSession::fragmentsDiscarded() const noexcept {
    std::lock_guard lock(mutex_);
    return fragmentsDiscarded_;
}

uint64_t JoinSession::manifestsReceived() const noexcept {
    std::lock_guard lock(mutex_);
    return manifestsReceived_;
}

uint64_t JoinSession::manifestsRejected() const noexcept {
    std::lock_guard lock(mutex_);
    return manifestsRejected_;
}

/* ---- v1.1: configuration, policy extension, type 18 --------------------- */

void JoinSession::setServerPolicyConfig(ServerPolicyConfig config) noexcept {
    std::lock_guard lock(mutex_);
    policyConfig_ = std::move(config);
    if (policyState_.snapshot) {
        try {
            auto copy = std::make_shared<PolicySnapshot>(*policyState_.snapshot);
            refreshKeyTrust(*copy, policyConfig_);
            policyState_.policy.flags = (policyState_.policy.flags & kPolicyWireFlags) | copy->reportedFlags(nowUnix());
            policyState_.snapshot = std::move(copy);
        } catch (...) {
        }
    }
}

void JoinSession::setClocks(std::function<uint64_t()> unixSeconds, std::function<uint64_t()> monotonicMs) noexcept {
    std::lock_guard lock(mutex_);
    unixClock_ = std::move(unixSeconds);
    monoClock_ = std::move(monotonicMs);
}

void JoinSession::setUiPushCallback(UiPushCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    uiPushCallback_ = std::move(cb);
}

void JoinSession::setLogCallback(LogCallback cb) noexcept {
    std::lock_guard lock(mutex_);
    logCallback_ = std::move(cb);
}

uint64_t JoinSession::nowUnix() const noexcept {
    if (unixClock_) return unixClock_();
    return (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

uint64_t JoinSession::nowMs() const noexcept {
    if (monoClock_) return monoClock_();
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void JoinSession::log(Deferred& work, std::string line) noexcept {
    if (!logCallback_) return;
    try {
        LogCallback cb = logCallback_;
        defer(work, [cb = std::move(cb), line = std::move(line)] { cb(line); });
    } catch (...) {
    }
}

void JoinSession::resetUiPush() noexcept {
    uiReassembler_.resetJoin();
    uiHeld_.clear();
}

void JoinSession::dropUiPush(Deferred& work, const char* reason, uint32_t updateId, const char* name) noexcept {
    ++uiPushDropped_;
    try {
        std::string line = std::string("net.ui_push dropped reason=") + (reason ? reason : "?") +
                           " updateId=" + std::to_string(updateId);
        if (name != nullptr && name[0] != '\0') line += std::string(" name=") + std::string(name, strnlen(name, 63));
        log(work, std::move(line));
    } catch (...) {
    }
}

void JoinSession::handleUiUpdate(Deferred& work, const uint8_t* body, uint16_t bodyLen) noexcept {
    /* Joined state only: a type 18 outside an accepted join is dropped and
     * counted like any misplaced envelope. A bad type 18 never ends the join. */
    if (!joinedNow()) {
        ++envelopesDropped_;
        ++uiPushDropped_;
        return;
    }
    UiPushHeader h;
    const char* reason = nullptr;
    if (!parseUiPushHeader(body, bodyLen, h, &reason)) {
        dropUiPush(work, reason, 0, nullptr);
        return;
    }
    const PolicySnapshot* policy = policyState_.snapshot.get();
    if (policy == nullptr || h.policyVersion != policy->policyVersion) {
        dropUiPush(work, "policy_version", h.updateId, h.name);
        return;
    }
    const uint64_t ms = nowMs();
    if (uiReassembler_.expire(ms)) dropUiPush(work, "timeout", 0, nullptr);
    auto fed = uiReassembler_.feed(h, ms, &reason);
    if (fed == UiPushReassembler::Feed::Dropped) {
        dropUiPush(work, reason, h.updateId, h.name);
        return;
    }
    if (fed == UiPushReassembler::Feed::Incomplete) return;

    UiUpdate update = uiReassembler_.take();
    UiAdmission a = uiHeld_.admit(update, policy, joinedNow(), policyConfig_, nowUnix());
    if (!a.admitted) {
        /* Refused updates do not advance the replay mark. */
        dropUiPush(work, a.reason, update.header.updateId, update.header.name);
        return;
    }
    uiReassembler_.markAdmitted(update.header.updateId);
    uiHeld_.apply(update);
    ++uiPushAdmitted_;
    if (!uiPushCallback_) return;
    try {
        UiPushCallback cb = uiPushCallback_;
        auto shared = std::make_shared<UiUpdate>(std::move(update));
        const uint32_t flags = a.flags;
        defer(work, [cb = std::move(cb), shared, flags] {
            ol_event_ui_push ev {};
            ev.header.structSize = sizeof(ol_event_ui_push);
            ev.header.eventId = OL_EVENT_UI_PUSH;
            ev.op = shared->header.op;
            ev.updateId = shared->header.updateId;
            ev.flags = flags;
            ev.size = (uint32_t)shared->payload.size();
            ev.payload = shared->payload.empty() ? nullptr : shared->payload.data();
            std::memcpy(ev.name, shared->header.name, 64);
            ev.name[63] = '\0';
            std::memcpy(ev.sha256, shared->header.sha256, 32);
            cb(ev);
        });
    } catch (...) {
    }
}

void JoinSession::pollUiPush() noexcept {
    Deferred work;
    {
        std::lock_guard lock(mutex_);
        if (uiReassembler_.expire(nowMs())) dropUiPush(work, "timeout", 0, nullptr);
    }
    runDeferred(work);
}

ol_result JoinSession::checkScript(const char* name, const char* sha256) const noexcept {
    std::lock_guard lock(mutex_);
    return checkScriptV1(policyState_.snapshot.get(), name, sha256, nowUnix());
}

ol_result JoinSession::getServerPolicyBody(void* buffer, size_t capacity, size_t* outSize) const noexcept {
    if (outSize == nullptr || (buffer == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (!policyState_.snapshot) {
        *outSize = 0;
        return OL_ERR_NOT_FOUND;
    }
    const auto& body = policyState_.snapshot->body;
    *outSize = body.size();
    if (capacity < body.size()) return OL_ERR_BUFFER_TOO_SMALL;
    if (!body.empty()) std::memcpy(buffer, body.data(), body.size());
    return OL_OK;
}

ol_result JoinSession::getLuaPolicy(ol_lua_policy* out) const noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (!policyState_.snapshot) {
        std::memset(out, 0, sizeof(*out));
        out->structSize = sizeof(ol_lua_policy);
        out->state = OL_LUA_POLICY_NONE;
        return OL_OK;
    }
    policyState_.snapshot->fillLuaPolicy(out, nowUnix());
    return OL_OK;
}

ol_result JoinSession::checkLuaScript(const char* name, const char* sha256, const uint8_t* signature,
                                      std::string* detail) const noexcept {
    std::lock_guard lock(mutex_);
    return olnet::checkLuaScript(policyState_.snapshot.get(), joinedNow(), name, sha256, signature, nowUnix(),
                                 detail);
}

ol_result JoinSession::getEndpoint(const char* name, char* buffer, size_t capacity, size_t* outLength) const noexcept {
    if (name == nullptr || outLength == nullptr || (buffer == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    *outLength = 0;
    const PolicySnapshot* p = policyState_.snapshot.get();
    if (!joinedNow() || p == nullptr || p->extStatus != PolicyExtStatus::Parsed || !p->ext.hasEndpoints)
        return OL_ERR_NOT_FOUND;
    for (const PolicyEndpoint& e : p->ext.endpoints) {
        if (e.name != name) continue;
        *outLength = e.url.size();
        if (capacity < e.url.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buffer, e.url.c_str(), e.url.size() + 1);
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

uint64_t JoinSession::policyExtRejected() const noexcept {
    std::lock_guard lock(mutex_);
    return policyExtRejected_;
}

uint64_t JoinSession::uiPushDropped() const noexcept {
    std::lock_guard lock(mutex_);
    return uiPushDropped_;
}

uint64_t JoinSession::uiPushAdmitted() const noexcept {
    std::lock_guard lock(mutex_);
    return uiPushAdmitted_;
}

uint32_t JoinSession::uiPushReplayMark() const noexcept {
    std::lock_guard lock(mutex_);
    return uiReassembler_.replayMark();
}

std::vector<UiPushHeld::Entry> JoinSession::uiPushHeld() const {
    std::lock_guard lock(mutex_);
    return uiHeld_.entries();
}

}
