/* SPDX-License-Identifier: MIT */
#include "olw_net.h"

#include <algorithm>
#include <cstring>

namespace openloader::olnet {

/* ---- MustMatchRegistry -------------------------------------------------- */

ol_result MustMatchRegistry::declare(const char* owner, const char* configKey) noexcept {
    if (owner == nullptr || configKey == nullptr) return OL_ERR_INVALID_ARG;
    if (frozen_.load()) return OL_ERR_WRONG_PHASE;
    std::lock_guard lock(mutex_);
    if (frozen_.load()) return OL_ERR_WRONG_PHASE;
    for (const auto& e : entries_) {
        if (e.owner == owner && e.key == configKey) return OL_ERR_CONFLICT;
    }
    entries_.push_back({owner, configKey});
    return OL_OK;
}

ol_result MustMatchRegistry::enumerate(ol_must_match* out, uint32_t capacity, uint32_t* outCount) const noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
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

JoinSession::JoinSession() = default;
JoinSession::~JoinSession() = default;

void JoinSession::setNetBackend(const ol_net_backend* backend, void* userData) noexcept {
    std::lock_guard lock(mutex_);
    netBackend_ = backend;
    netBackendUserData_ = userData;
}

void JoinSession::setManifest(std::vector<uint8_t> manifest) noexcept {
    std::lock_guard lock(mutex_);
    manifest_ = std::move(manifest);
}

void JoinSession::setState(ol_join_state_t newState, ol_result result) noexcept {
    state_.store(newState);
    if (stateCallback_) stateCallback_(newState, result);
}

void JoinSession::requestJoin(const ol_direct_join_request* request) noexcept {
    if (request == nullptr) return;
    std::lock_guard lock(mutex_);
    if (state_.load() != OL_JOIN_IDLE && state_.load() != OL_JOIN_CLOSED &&
        state_.load() != OL_JOIN_REFUSED && state_.load() != OL_JOIN_FAILED) {
        return;
    }

    offeredProfile_ = request->wireProfile;
    port_ = request->port;
    timeoutMs_ = request->timeoutMs;
    std::memset(host_, 0, sizeof(host_));
    if (request->host) std::strncpy(host_, request->host, sizeof(host_) - 1);

    handshake_ = {};
    policyState_ = {};
    factsVersion_ = 0;
    factsLastFrame_ = 0;
    factsAccepted_ = 0;
    factsRejected_ = 0;
    fragmentBuf_.clear();
    fragmentTotal_ = 0;
    fragmentReceived_ = 0;

    setState(OL_JOIN_CONNECTING, OL_OK);

    if (netBackend_ && netBackend_->connect) {
        int32_t r = netBackend_->connect(host_, port_, timeoutMs_, netBackendUserData_);
        if (r != OL_OK) {
            setState(OL_JOIN_FAILED, r);
        }
    }
}

void JoinSession::leave() noexcept {
    std::lock_guard lock(mutex_);
    auto s = state_.load();
    if (s == OL_JOIN_IDLE || s == OL_JOIN_CLOSED || s == OL_JOIN_REFUSED || s == OL_JOIN_FAILED) return;
    if (netBackend_ && netBackend_->close) netBackend_->close(netBackendUserData_);
    setState(OL_JOIN_CLOSED, OL_OK);
}

void JoinSession::onHostState(uint32_t hostState, int32_t hostResult) noexcept {
    std::lock_guard lock(mutex_);
    switch (hostState) {
    case OL_NET_STATE_IDLE:
        break;
    case OL_NET_STATE_CONNECTING:
        setState(OL_JOIN_CONNECTING, OL_OK);
        break;
    case OL_NET_STATE_CONNECTED:
        setState(OL_JOIN_HANDSHAKE, OL_OK);
        sendManifestFragments();
        break;
    case OL_NET_STATE_CLOSED:
        setState(OL_JOIN_CLOSED, hostResult);
        break;
    case OL_NET_STATE_FAILED:
        setState(OL_JOIN_FAILED, hostResult);
        break;
    }
}

void JoinSession::sendManifestFragments() noexcept {
    if (manifest_.empty() || !netBackend_ || !netBackend_->send) return;

    uint32_t total = (uint32_t)manifest_.size();
    uint32_t offset = 0;

    while (offset < total) {
        uint16_t chunkLen = (uint16_t)std::min((uint32_t)OL_NET_FRAGMENT_DATA_MAX, total - offset);

        uint8_t fragBuf[OLW_FRAGMENT_HDR + OL_NET_FRAGMENT_DATA_MAX];
        size_t fragSize = olw_fragment_encode(total, offset, manifest_.data() + offset, chunkLen, fragBuf, sizeof(fragBuf));

        uint8_t envBuf[OLW_ENVELOPE_HDR + OLW_FRAGMENT_HDR + OL_NET_FRAGMENT_DATA_MAX];
        size_t envSize = olw_envelope_encode(OL_NET_TYPE_MANIFEST, fragBuf, (uint16_t)fragSize, envBuf, sizeof(envBuf));

        netBackend_->send(envBuf, (uint32_t)envSize, netBackendUserData_);
        offset += chunkLen;
    }
}

void JoinSession::onEnvelope(const uint8_t* data, uint32_t size) noexcept {
    olw_envelope env {};
    if (olw_envelope_parse(data, size, &env) != OLW_PARSE_OK) return;

    std::lock_guard lock(mutex_);
    switch (env.type) {
    case OL_NET_TYPE_ACCEPT:
        handleAccept(env.body, env.bodyLen);
        break;
    case OL_NET_TYPE_REFUSE:
        handleRefuse(env.body, env.bodyLen);
        break;
    case OL_NET_TYPE_SERVER_POLICY:
        handlePolicy(env.body, env.bodyLen);
        break;
    case OL_NET_TYPE_FACTS:
        handleFacts(env.body, env.bodyLen);
        break;
    default:
        break;
    }
}

void JoinSession::handleAccept(const uint8_t*, uint16_t) noexcept {
    if (state_.load() != OL_JOIN_HANDSHAKE) return;

    handshake_.result.structSize = sizeof(ol_handshake_result);
    handshake_.result.outcome = OL_HANDSHAKE_ACCEPTED;
    handshake_.complete = true;

    wireProfile_.store(offeredProfile_);
    if (profileCallback_) profileCallback_(offeredProfile_);

    setState(OL_JOIN_ACCEPTED, OL_OK);
    setState(OL_JOIN_ENTERING, OL_OK);
    setState(OL_JOIN_IN_GAME, OL_OK);
}

void JoinSession::handleRefuse(const uint8_t* body, uint16_t bodyLen) noexcept {
    if (state_.load() != OL_JOIN_HANDSHAKE) return;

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
    }
    handshake_.complete = true;

    setState(OL_JOIN_REFUSED, OL_OK);
}

void JoinSession::handlePolicy(const uint8_t* body, uint16_t bodyLen) noexcept {
    olw_server_policy parsed {};
    if (olw_policy_parse(body, bodyLen, &parsed) != 0) return;

    if (parsed.wireProfile != wireProfile_.load()) {
        setState(OL_JOIN_FAILED, OL_ERR_INTERNAL);
        return;
    }

    policyState_.present = true;
    policyState_.policy.structSize = sizeof(ol_server_policy);
    policyState_.policy.flags = parsed.flags | OL_POLICY_PRESENT;
    policyState_.policy.capabilities = parsed.capabilities;
    policyState_.policy.policyVersion = parsed.policyVersion;
    policyState_.policy.factsVersion = parsed.factsVersion;
    policyState_.policy.maxFrameSize = parsed.maxFrameSize;
    policyState_.policy.wireProfile = parsed.wireProfile;
    policyState_.policy.scriptCount = parsed.scriptCount;
    std::memcpy(policyState_.policy.keyFingerprint, parsed.keyFingerprint, 72);

    factsVersion_ = (uint16_t)parsed.factsVersion;

    /* Parse script entries if present */
    policyState_.scripts.clear();
    if (parsed.scriptCount > 0) {
        size_t scriptStart = OLW_POLICY_FIXED_SIZE;
        if (parsed.flags & OL_POLICY_SIGNED) {
            if (bodyLen < OLW_POLICY_FIXED_SIZE + 2) return;
            uint16_t sigLen = olw_read_u16(body + OLW_POLICY_FIXED_SIZE);
            scriptStart = OLW_POLICY_FIXED_SIZE + 2 + sigLen;
        }
        for (uint32_t i = 0; i < parsed.scriptCount; ++i) {
            size_t off = scriptStart + (size_t)i * OLW_POLICY_SCRIPT_ENTRY;
            if (off + OLW_POLICY_SCRIPT_ENTRY > bodyLen) break;
            ol_policy_script script {};
            script.structSize = sizeof(ol_policy_script);
            script.flags = olw_read_u32(body + off);
            std::memcpy(script.name, body + off + 4, 64);
            std::memcpy(script.sha256, body + off + 68, 72);
            policyState_.scripts.push_back(script);
        }
    }

    if (policyCallback_) policyCallback_(policyState_.policy);
}

void JoinSession::handleFacts(const uint8_t* body, uint16_t bodyLen) noexcept {
    if (state_.load() != OL_JOIN_IN_GAME) return;
    if (factsVersion_ == 0) return;

    if (factsFrameCallback_) factsFrameCallback_(body, bodyLen);

    olw_facts_frame frame {};
    olw_facts_parse_result r = olw_facts_parse(body, bodyLen, factsVersion_, &frame);
    if (r != OLW_FACTS_OK) {
        ++factsRejected_;
        return;
    }

    if (factCallback_) {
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
            factCallback_(fact);
        }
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
    out->port = port_;
    std::strncpy(out->host, host_, sizeof(out->host) - 1);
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
    } else {
        std::memset(out, 0, sizeof(ol_server_policy));
    }
    out->structSize = sizeof(ol_server_policy);
}

ol_result JoinSession::enumPolicyScripts(ol_policy_script* out, uint32_t capacity, uint32_t* outCount) const noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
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

}
