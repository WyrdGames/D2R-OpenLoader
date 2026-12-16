/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: the server side of the 0xd0 wire (handshake, facts, policy,
 * pushed UI). See <openloader/server_ref/d2rgs.h>. */
#include <openloader/server_ref/d2rgs.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace openloader::server_ref::d2rgs {

namespace {

void putU8(Bytes& b, uint8_t v) { b.push_back(v); }
void putU16(Bytes& b, uint16_t v) {
    b.push_back((uint8_t)v);
    b.push_back((uint8_t)(v >> 8));
}
void putU32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
void putU64(Bytes& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
void putBytes(Bytes& b, const void* p, size_t n) {
    const auto* s = static_cast<const uint8_t*>(p);
    b.insert(b.end(), s, s + n);
}
void putPadded(Bytes& b, const std::string& s, size_t width) {
    size_t n = std::min(s.size(), width);
    putBytes(b, s.data(), n);
    b.insert(b.end(), width - n, 0);
}
void setU32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + i] = (uint8_t)(v >> (8 * i));
}
uint16_t getU16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t getU32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool nameChar(char c, bool allowDash) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           (allowDash && c == '-');
}

bool isLowerHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

} // namespace

/* ---- Envelope ---------------------------------------------------------------- */

Bytes encodeEnvelope(uint8_t type, const uint8_t* body, size_t bodyLength) {
    if (bodyLength > OL_NET_ENVELOPE_BODY_MAX || (bodyLength != 0 && body == nullptr)) return {};
    Bytes f;
    f.reserve(OL_NET_ENVELOPE_HEADER_SIZE + bodyLength);
    putU8(f, OL_NET_ENVELOPE_MESSAGE_ID);
    putU16(f, (uint16_t)(19 + bodyLength));
    putBytes(f, OL_NET_ENVELOPE_MAGIC, 4);
    putU8(f, OL_NET_ENVELOPE_VERSION);
    putU8(f, type);
    f.insert(f.end(), 10, 0);
    putU16(f, (uint16_t)bodyLength);
    if (bodyLength != 0) putBytes(f, body, bodyLength);
    return f;
}

bool parseEnvelope(const uint8_t* frame, size_t size, uint8_t* outType, const uint8_t** outBody,
                   uint16_t* outBodyLength) {
    if (frame == nullptr || size < OL_NET_ENVELOPE_HEADER_SIZE) return false;
    if (frame[0] != OL_NET_ENVELOPE_MESSAGE_ID || std::memcmp(frame + 3, OL_NET_ENVELOPE_MAGIC, 4) != 0 ||
        frame[7] != OL_NET_ENVELOPE_VERSION)
        return false;
    for (int i = 9; i < 19; ++i)
        if (frame[i] != 0) return false;
    uint16_t outer = getU16(frame + 1);
    uint16_t bodyLen = getU16(frame + 19);
    if (outer < 19 || bodyLen != outer - 19 || size != (size_t)OL_NET_ENVELOPE_HEADER_SIZE + bodyLen) return false;
    *outType = frame[8];
    *outBody = frame + OL_NET_ENVELOPE_HEADER_SIZE;
    *outBodyLength = bodyLen;
    return true;
}

crypto::Digest256 contractDigest(uint8_t wireProfile, uint32_t apiVersion) {
    uint8_t m[6] = {0x01, wireProfile, (uint8_t)apiVersion, (uint8_t)(apiVersion >> 8), (uint8_t)(apiVersion >> 16),
                    (uint8_t)(apiVersion >> 24)};
    return crypto::sha256(m, sizeof(m));
}

Bytes refuseBody(const std::string& group, const std::string& expectedHex, const std::string& actualHex) {
    std::string g = group.substr(0, 63), e = expectedHex.substr(0, 63), a = actualHex.substr(0, 63);
    Bytes b;
    putU8(b, OL_NET_REFUSE_MANIFEST_MISMATCH);
    putU8(b, (uint8_t)g.size());
    putU8(b, (uint8_t)e.size());
    putU8(b, (uint8_t)a.size());
    putBytes(b, g.data(), g.size());
    putBytes(b, e.data(), e.size());
    putBytes(b, a.data(), a.size());
    return b;
}

/* ---- Manifest ---------------------------------------------------------------- */

bool parseManifest(const uint8_t* data, size_t size, Manifest* out) {
    *out = Manifest();
    if (data == nullptr || size < 10 || size > OL_NET_MANIFEST_MAX) return false;
    if (std::memcmp(data, OL_NET_MANIFEST_MAGIC, 4) != 0 || getU16(data + 4) != OL_NET_MANIFEST_VERSION) return false;
    uint64_t recordsLength = getU32(data + 6);
    if (10 + recordsLength != size) return false;
    std::set<uint16_t> seen;
    size_t pos = 10;
    while (pos < size) {
        if (size - pos < 6) return false;
        uint16_t tag = getU16(data + pos);
        uint64_t len = getU32(data + pos + 2);
        pos += 6;
        if (len > size - pos) return false;
        if (!seen.insert(tag).second) return false;
        const uint8_t* v = data + pos;
        switch (tag) {
        case OL_NET_TLV_VERSION:
            if (len != 12) return false;
            out->versionMajor = getU32(v);
            out->versionMinor = getU32(v + 4);
            out->versionBuild = getU32(v + 8);
            out->hasVersion = true;
            break;
        case OL_NET_TLV_MOD: {
            const void* nul = std::memchr(v, 0, len);
            if (nul == nullptr) return false;
            size_t nameLen = (size_t)(static_cast<const uint8_t*>(nul) - v);
            if (len != nameLen + 1 + 4) return false;
            out->modName.assign(reinterpret_cast<const char*>(v), nameLen);
            out->modId = getU32(v + nameLen + 1);
            out->hasMod = true;
            break;
        }
        case OL_NET_TLV_CLIENT_CAPS:
            if (len != 4) return false;
            out->clientCaps = getU32(v);
            break;
        case OL_NET_TLV_ENVIRONMENT:
            if (len != 32) return false;
            out->environment.emplace();
            std::memcpy(out->environment->data(), v, 32);
            break;
        case OL_NET_TLV_GROUPS: {
            size_t g = 0;
            while (g < len) {
                if (len - g < 2) return false;
                uint8_t id = v[g];
                uint8_t nameLen = v[g + 1];
                if (len - g - 2 < (size_t)nameLen + 32) return false;
                ManifestGroup grp;
                grp.name.assign(reinterpret_cast<const char*>(v + g + 2), nameLen);
                std::memcpy(grp.digest.data(), v + g + 2 + nameLen, 32);
                if (!out->groups.emplace(id, grp).second) return false;
                g += 2 + (size_t)nameLen + 32;
            }
            break;
        }
        default:
            break; /* unknown tags are skipped */
        }
        pos += (size_t)len;
    }
    return true;
}

Bytes encodeManifest(const Manifest& m) {
    Bytes rec;
    auto tlv = [&](uint16_t tag, const Bytes& value) {
        putU16(rec, tag);
        putU32(rec, (uint32_t)value.size());
        putBytes(rec, value.data(), value.size());
    };
    if (m.hasVersion) {
        Bytes v;
        putU32(v, m.versionMajor);
        putU32(v, m.versionMinor);
        putU32(v, m.versionBuild);
        tlv(OL_NET_TLV_VERSION, v);
    }
    if (m.hasMod) {
        Bytes v;
        putBytes(v, m.modName.data(), m.modName.size());
        putU8(v, 0);
        putU32(v, m.modId);
        tlv(OL_NET_TLV_MOD, v);
    }
    if (m.clientCaps) {
        Bytes v;
        putU32(v, *m.clientCaps);
        tlv(OL_NET_TLV_CLIENT_CAPS, v);
    }
    crypto::Sha256 env;
    for (uint8_t id = 1; id <= 7; ++id) {
        auto it = m.groups.find(id);
        crypto::Digest256 d {};
        if (it != m.groups.end()) d = it->second.digest;
        env.update(d.data(), d.size());
    }
    crypto::Digest256 envHash = m.environment ? *m.environment : env.finish();
    tlv(OL_NET_TLV_ENVIRONMENT, Bytes(envHash.begin(), envHash.end()));
    if (!m.groups.empty()) {
        Bytes v;
        for (const auto& [id, g] : m.groups) {
            putU8(v, id);
            putU8(v, (uint8_t)std::min<size_t>(g.name.size(), 255));
            putBytes(v, g.name.data(), std::min<size_t>(g.name.size(), 255));
            putBytes(v, g.digest.data(), 32);
        }
        tlv(OL_NET_TLV_GROUPS, v);
    }
    Bytes out;
    putBytes(out, OL_NET_MANIFEST_MAGIC, 4);
    putU16(out, OL_NET_MANIFEST_VERSION);
    putU32(out, (uint32_t)rec.size());
    putBytes(out, rec.data(), rec.size());
    return out;
}

std::vector<Bytes> manifestFragments(const Bytes& manifest) {
    std::vector<Bytes> out;
    size_t off = 0;
    do {
        size_t n = std::min<size_t>(OL_NET_FRAGMENT_DATA_MAX, manifest.size() - off);
        Bytes b;
        putU32(b, (uint32_t)manifest.size());
        putU32(b, (uint32_t)off);
        putBytes(b, manifest.data() + off, n);
        out.push_back(std::move(b));
        off += n;
    } while (off < manifest.size());
    return out;
}

/* ---- Facts ------------------------------------------------------------------- */

Bytes encodeFactsBody(uint16_t factsVersion, uint32_t serverFrame, const std::vector<Fact>& facts) {
    if (facts.size() > kFactsPerFrameMax) return {};
    Bytes b;
    b.reserve(kFactsHeaderSize + kFactRecordSize * facts.size());
    putU16(b, factsVersion);
    putU32(b, serverFrame);
    putU16(b, (uint16_t)facts.size());
    for (const Fact& f : facts) {
        putU8(b, f.kind);
        putU8(b, f.unitType);
        putU32(b, f.unitId);
        putU32(b, f.key);
        putU16(b, f.layer);
        putU32(b, (uint32_t)f.value);
        putU32(b, f.frame);
    }
    return b;
}

std::vector<Bytes> encodeFactsBodies(uint16_t factsVersion, uint32_t serverFrame, const std::vector<Fact>& facts) {
    std::vector<Bytes> out;
    for (size_t i = 0; i < facts.size(); i += kFactsPerFrameMax) {
        size_t n = std::min(kFactsPerFrameMax, facts.size() - i);
        out.push_back(encodeFactsBody(factsVersion, serverFrame,
                                      std::vector<Fact>(facts.begin() + (ptrdiff_t)i,
                                                        facts.begin() + (ptrdiff_t)(i + n))));
    }
    return out;
}

/* ---- Policy ------------------------------------------------------------------ */

ol_result buildPolicyBody(const PolicyConfig& c, const crypto::SigningKey* key, Bytes* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    out->clear();
    const uint32_t clientComputed = OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED | OL_POLICY_EXT_PRESENT |
                                    OL_POLICY_EXT_VERIFIED;
    uint32_t flags = c.flags & ~clientComputed;
    if ((flags & OL_POLICY_SIGNED) && key == nullptr) return OL_ERR_INVALID_ARG;
    for (const auto& s : c.scripts)
        if (s.name.empty() || s.name.size() > 63 || !isLowerHex64(s.sha256Hex)) return OL_ERR_INVALID_ARG;
    for (const auto& e : c.endpoints) {
        if (e.name.empty() || e.name.size() > 63 || e.url.size() < 7 || e.url.size() > 255 ||
            e.url.compare(0, 6, "wss://") != 0 || e.url.find('@') != std::string::npos)
            return OL_ERR_INVALID_ARG;
        for (char ch : e.name)
            if (!nameChar(ch, true)) return OL_ERR_INVALID_ARG;
    }
    if (c.endpoints.size() > OL_NET_POLICY_ENDPOINTS_MAX) return OL_ERR_LIMIT;

    bool ext = c.extension || c.lua || c.unlock || !c.endpoints.empty();
    uint64_t caps = c.capabilities;
    if (c.allowDevTools) caps |= OL_POLICY_CAP_DEV_TOOLS;
    if (ext && c.lua) caps |= OL_POLICY_CAP_LUA;
    if (ext && !c.endpoints.empty()) caps |= OL_POLICY_CAP_ENDPOINTS;

    Bytes& b = *out;
    putU32(b, flags);
    putU64(b, caps);
    putU32(b, c.policyVersion);
    putU32(b, c.factsVersion);
    putU32(b, c.maxFrameSize);
    putU32(b, c.wireProfile);
    putU32(b, (uint32_t)c.scripts.size());
    putU32(b, 0);
    putPadded(b, key ? key->fingerprint() : std::string(), 72);
    if (flags & OL_POLICY_SIGNED) {
        crypto::Signature sig = key->sign(b.data(), 108);
        putU16(b, (uint16_t)sig.size());
        putBytes(b, sig.data(), sig.size());
    }
    for (const auto& s : c.scripts) {
        putU32(b, s.flags);
        putPadded(b, s.name, 64);
        putPadded(b, s.sha256Hex, 72);
    }
    if (ext) {
        size_t blockStart = b.size();
        putBytes(b, OL_NET_POLICY_EXT_MAGIC, 4);
        putU16(b, OL_NET_POLICY_EXT_VERSION);
        putU16(b, 0);
        putU32(b, 0); /* recordsLength, set below */
        auto record = [&](uint16_t tag, const Bytes& v) {
            putU16(b, tag);
            putU32(b, (uint32_t)v.size());
            putBytes(b, v.data(), v.size());
        };
        if (key != nullptr && c.sendSigningKey) {
            const auto& pk = key->publicKey();
            record(OL_NET_POLICY_TLV_SIGNING_KEY, Bytes(pk.begin(), pk.end()));
        }
        if (c.lua) {
            Bytes v;
            putU32(v, c.lua->flags);
            putU32(v, c.lua->maxModuleBytes);
            putU32(v, c.lua->maxTotalBytes);
            putU32(v, c.lua->instructionBudget);
            putU32(v, c.lua->memoryKiB);
            putU32(v, 0);
            record(OL_NET_POLICY_TLV_LUA, v);
        }
        if (c.unlock) {
            Bytes v;
            putU32(v, c.unlock->scope);
            putU32(v, 0);
            putU64(v, c.unlock->notAfter);
            putBytes(v, c.unlock->nonce.data(), 16);
            record(OL_NET_POLICY_TLV_ADMIN_UNLOCK, v);
        }
        if (!c.endpoints.empty()) {
            Bytes v;
            putU16(v, (uint16_t)c.endpoints.size());
            for (const auto& e : c.endpoints) {
                putU8(v, (uint8_t)e.name.size());
                putBytes(v, e.name.data(), e.name.size());
                putU16(v, (uint16_t)e.url.size());
                putBytes(v, e.url.data(), e.url.size());
            }
            record(OL_NET_POLICY_TLV_ENDPOINTS, v);
        }
        bool sign = key != nullptr && c.signExtension;
        size_t recordsLength = b.size() - blockStart - OL_NET_POLICY_EXT_HEADER_SIZE +
                               (sign ? OL_NET_POLICY_TLV_HEADER_SIZE + OL_NET_POLICY_SIGNATURE_SIZE : 0);
        setU32(b, blockStart + 8, (uint32_t)recordsLength);
        if (sign) {
            size_t p = b.size();
            Bytes msg(OL_NET_POLICY_SIG_CONTEXT, OL_NET_POLICY_SIG_CONTEXT + OL_NET_POLICY_SIG_CONTEXT_SIZE);
            putBytes(msg, b.data(), p);
            crypto::Signature sig = key->sign(msg.data(), msg.size());
            record(OL_NET_POLICY_TLV_SIGNATURE, Bytes(sig.begin(), sig.end()));
        }
        if (b.size() - blockStart > OL_NET_POLICY_EXT_MAX) return OL_ERR_LIMIT;
    }
    if (b.size() > OL_NET_ENVELOPE_BODY_MAX) return OL_ERR_LIMIT;
    return OL_OK;
}

Bytes scriptSignedMessage(const std::string& name, const crypto::Digest256& scriptSha) {
    Bytes m(OL_LUA_SCRIPT_SIG_CONTEXT, OL_LUA_SCRIPT_SIG_CONTEXT + 20);
    putPadded(m, name, 64);
    putBytes(m, scriptSha.data(), scriptSha.size());
    return m;
}

/* ---- Pushed UI --------------------------------------------------------------- */

namespace {

bool validUiName(const std::string& n) {
    if (n.empty() || n.size() > OL_NET_UI_PUSH_NAME_MAX || n[0] == '.') return false;
    for (char c : n)
        if (!nameChar(c, false)) return false;
    return true;
}

} // namespace

Bytes uiPushSignedMessage(const UiUpdate& u, const crypto::Digest256& sha) {
    Bytes m(OL_NET_UI_PUSH_SIG_CONTEXT, OL_NET_UI_PUSH_SIG_CONTEXT + 20);
    putU8(m, OL_NET_UI_PUSH_VERSION);
    putU8(m, u.op);
    putU16(m, u.flags);
    putU32(m, u.policyVersion);
    putU32(m, u.updateId);
    putU32(m, (uint32_t)u.payload.size());
    putPadded(m, u.name, 64);
    putBytes(m, sha.data(), sha.size());
    return m;
}

ol_result buildUiPushBodies(const UiUpdate& u, const crypto::SigningKey* key, std::vector<Bytes>* out,
                            size_t maxData) {
    if (out == nullptr || maxData == 0 || maxData > OL_NET_UI_PUSH_DATA_MAX) return OL_ERR_INVALID_ARG;
    out->clear();
    if (u.op < OL_NET_UI_OP_MODULE || u.op > OL_NET_UI_OP_RESET || (u.flags & ~OL_NET_UI_FLAG_REPLACE) != 0)
        return OL_ERR_INVALID_ARG;
    if (u.op == OL_NET_UI_OP_RESET ? !u.name.empty() : !validUiName(u.name)) return OL_ERR_INVALID_ARG;
    bool carries = u.op == OL_NET_UI_OP_MODULE || u.op == OL_NET_UI_OP_CONSTANTS;
    if (!carries && !u.payload.empty()) return OL_ERR_INVALID_ARG;
    if (u.op == OL_NET_UI_OP_MODULE) {
        static const uint8_t kBinary[4] = {0x1b, 0x4c, 0x75, 0x61};
        if (u.payload.size() >= 4 && std::memcmp(u.payload.data(), kBinary, 4) == 0) return OL_ERR_INVALID_ARG;
        if (u.payload.size() > OL_NET_UI_MODULE_MAX) return OL_ERR_LIMIT;
    }
    if (u.op == OL_NET_UI_OP_CONSTANTS && u.payload.size() > OL_NET_UI_MAX_CONSTANTS_BYTES) return OL_ERR_LIMIT;

    crypto::Digest256 sha {};
    if (!u.payload.empty()) sha = crypto::sha256(u.payload.data(), u.payload.size());
    crypto::Signature sig {};
    if (key != nullptr) {
        Bytes msg = uiPushSignedMessage(u, sha);
        sig = key->sign(msg.data(), msg.size());
    }
    size_t off = 0;
    do {
        size_t n = std::min(maxData, u.payload.size() - off);
        Bytes b;
        b.reserve(OL_NET_UI_PUSH_HEADER_SIZE + n);
        putBytes(b, OL_NET_UI_PUSH_MAGIC, 4);
        putU8(b, OL_NET_UI_PUSH_VERSION);
        putU8(b, u.op);
        putU16(b, u.flags);
        putU32(b, u.policyVersion);
        putU32(b, u.updateId);
        putU32(b, (uint32_t)u.payload.size());
        putU32(b, (uint32_t)off);
        putPadded(b, u.name, 64);
        putBytes(b, sha.data(), 32);
        putBytes(b, sig.data(), 64);
        putBytes(b, u.payload.data() + off, n);
        out->push_back(std::move(b));
        off += n;
    } while (off < u.payload.size());
    return OL_OK;
}

ConstantsBuilder& ConstantsBuilder::addBool(const std::string& key, bool value) {
    entries_.push_back({OL_NET_UI_CONST_BOOL, key, Bytes {(uint8_t)(value ? 1 : 0)}, false});
    return *this;
}

ConstantsBuilder& ConstantsBuilder::addInt(const std::string& key, int64_t value) {
    Bytes v;
    putU64(v, (uint64_t)value);
    entries_.push_back({OL_NET_UI_CONST_INT, key, v, false});
    return *this;
}

ConstantsBuilder& ConstantsBuilder::addNumber(const std::string& key, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    Bytes v;
    putU64(v, bits);
    entries_.push_back({OL_NET_UI_CONST_NUMBER, key, v, !std::isfinite(value)});
    return *this;
}

ConstantsBuilder& ConstantsBuilder::addString(const std::string& key, const std::string& value) {
    entries_.push_back({OL_NET_UI_CONST_STRING, key, Bytes(value.begin(), value.end()), value.size() > 4096});
    return *this;
}

ConstantsBuilder& ConstantsBuilder::addColor(const std::string& key, uint32_t argb) {
    Bytes v;
    putU32(v, argb);
    entries_.push_back({OL_NET_UI_CONST_COLOR, key, v, false});
    return *this;
}

ol_result ConstantsBuilder::build(Bytes* out) const {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    out->clear();
    if (entries_.size() > OL_NET_UI_CONST_MAX) return OL_ERR_LIMIT;
    std::set<std::string> keys;
    Bytes b;
    putU32(b, (uint32_t)entries_.size());
    for (const auto& e : entries_) {
        if (e.bad || e.key.empty() || e.key.size() > 63 || !keys.insert(e.key).second) return OL_ERR_INVALID_ARG;
        for (char c : e.key)
            if (!(nameChar(c, false) && c != '.')) return OL_ERR_INVALID_ARG;
        putU8(b, e.type);
        putU8(b, (uint8_t)e.key.size());
        putU16(b, 0);
        putU32(b, (uint32_t)e.value.size());
        putBytes(b, e.key.data(), e.key.size());
        putBytes(b, e.value.data(), e.value.size());
    }
    if (b.size() > OL_NET_UI_MAX_CONSTANTS_BYTES) return OL_ERR_LIMIT;
    *out = std::move(b);
    return OL_OK;
}

/* ---- Session ----------------------------------------------------------------- */

ServerSession::ServerSession(SessionConfig config, Sink sink) : config_(std::move(config)), sink_(std::move(sink)) {
    if (config_.signingSeed) key_ = std::make_unique<crypto::SigningKey>(*config_.signingSeed);
}

ServerSession::~ServerSession() = default;

void ServerSession::send(uint8_t type, const Bytes& body) {
    Bytes f = encodeEnvelope(type, body);
    if (!f.empty() && sink_) sink_(f);
}

void ServerSession::onFrame(const uint8_t* frame, size_t size) {
    uint8_t type = 0;
    const uint8_t* body = nullptr;
    uint16_t len = 0;
    if (!parseEnvelope(frame, size, &type, &body, &len)) {
        ++dropped_;
        return;
    }
    if (type == OL_NET_TYPE_MANIFEST && state_ == SessionState::Handshaking) {
        handleFragment(body, len);
        return;
    }
    ++dropped_; /* nothing else is read from a client by this layer */
}

void ServerSession::handleFragment(const uint8_t* body, uint16_t len) {
    if (len < OL_NET_FRAGMENT_HEADER_SIZE || len - OL_NET_FRAGMENT_HEADER_SIZE > OL_NET_FRAGMENT_DATA_MAX) {
        ++dropped_;
        return;
    }
    uint32_t total = getU32(body);
    uint32_t off = getU32(body + 4);
    uint32_t n = len - OL_NET_FRAGMENT_HEADER_SIZE;
    if (total == 0 || total > OL_NET_MANIFEST_MAX || (uint64_t)off + n > total) {
        ++dropped_;
        return;
    }
    if (total_ != total) { /* a new manifest starts over */
        total_ = total;
        received_ = 0;
        buffer_.assign(total, 0);
        have_.assign(total, 0);
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (have_[off + i]) continue; /* duplicates are discarded */
        have_[off + i] = 1;
        buffer_[off + i] = body[OL_NET_FRAGMENT_HEADER_SIZE + i];
        ++received_;
    }
    if (received_ == total_) complete();
}

void ServerSession::complete() {
    Manifest m;
    bool ok = parseManifest(buffer_.data(), buffer_.size(), &m);
    buffer_.clear();
    have_.clear();
    total_ = received_ = 0;
    if (!ok) {
        ++dropped_;
        return;
    }
    manifest_ = m;
    clientCaps_ = m.clientCaps.value_or(0);
    for (const auto& [id, want] : config_.expected) {
        auto it = m.groups.find(id);
        crypto::Digest256 got {};
        if (it != m.groups.end()) got = it->second.digest;
        if (got != want.digest) {
            refusedGroup_ = want.name;
            send(OL_NET_TYPE_REFUSE, refuseBody(want.name, crypto::toHex(want.digest.data(), 32),
                                               crypto::toHex(got.data(), 32)));
            state_ = SessionState::Refused;
            return;
        }
    }
    /* Build the policy before the accept. A policy that cannot be built
     * (a configuration error) is not sent and not in effect: the join goes
     * ahead like a Wave 1 server without policy, so facts and pushes are
     * refused, and policyResult() says why. */
    Bytes policyBody;
    policyResult_ = OL_OK;
    if (config_.policy) {
        policyResult_ = buildPolicyBody(*config_.policy, key_.get(), &policyBody);
        if (policyResult_ != OL_OK) config_.policy.reset();
    }
    send(OL_NET_TYPE_ACCEPT, Bytes());
    state_ = SessionState::Joined;
    if (config_.policy) send(OL_NET_TYPE_SERVER_POLICY, policyBody);
}

ol_result ServerSession::sendPolicy(const PolicyConfig& policy) {
    if (state_ != SessionState::Joined) return OL_ERR_WRONG_PHASE;
    Bytes body;
    if (ol_result r = buildPolicyBody(policy, key_.get(), &body); r != OL_OK) return r; /* the previous policy stays */
    config_.policy = policy;
    policyResult_ = OL_OK;
    send(OL_NET_TYPE_SERVER_POLICY, body);
    return OL_OK;
}

ol_result ServerSession::sendFacts(uint32_t serverFrame, const std::vector<Fact>& facts) {
    if (state_ != SessionState::Joined) return OL_ERR_WRONG_PHASE;
    if (!config_.policy || config_.policy->factsVersion == 0) return OL_ERR_UNAVAILABLE;
    for (const Bytes& b : encodeFactsBodies((uint16_t)config_.policy->factsVersion, serverFrame, facts))
        send(OL_NET_TYPE_FACTS, b);
    return OL_OK;
}

ol_result ServerSession::pushUi(UiUpdate update, uint32_t* outUpdateId) {
    if (state_ != SessionState::Joined) return OL_ERR_WRONG_PHASE;
    const auto& p = config_.policy;
    if ((clientCaps_ & OL_NET_CLIENT_CAP_UI_PUSH) == 0 || !p || (p->capabilities & OL_POLICY_CAP_UI_UPDATE) == 0 ||
        !p->lua || (p->lua->flags & OL_LUA_POLICY_UI_PUSH) == 0)
        return OL_ERR_DENIED;
    update.policyVersion = p->policyVersion;
    update.updateId = nextUpdateId_;
    std::vector<Bytes> bodies;
    if (ol_result r = buildUiPushBodies(update, key_.get(), &bodies); r != OL_OK) return r;
    for (const Bytes& b : bodies) send(OL_NET_TYPE_UI_UPDATE, b);
    if (outUpdateId != nullptr) *outUpdateId = nextUpdateId_;
    ++nextUpdateId_;
    return OL_OK;
}

ol_result ServerSession::sendRaw(uint8_t type, const Bytes& body) {
    if (state_ != SessionState::Joined) return OL_ERR_WRONG_PHASE;
    if (body.size() > OL_NET_ENVELOPE_BODY_MAX) return OL_ERR_LIMIT;
    send(type, body);
    return OL_OK;
}

/* ---- Facts relay ------------------------------------------------------------- */

void FactsRelay::attach(ServerSession* session) {
    if (std::find(sessions_.begin(), sessions_.end(), session) == sessions_.end()) sessions_.push_back(session);
}

void FactsRelay::detach(ServerSession* session) {
    sessions_.erase(std::remove(sessions_.begin(), sessions_.end(), session), sessions_.end());
}

void FactsRelay::onFact(ol_game game, const Fact& fact) {
    if (game.value == game_.value) pending_.push_back(fact);
}

void FactsRelay::onFrameEnd(ol_game game, uint32_t frame) {
    if (game.value != game_.value || pending_.empty()) return;
    for (ServerSession* s : sessions_)
        if (s->state() == SessionState::Joined && s->sendFacts(frame, pending_) == OL_OK) sent_ += pending_.size();
    pending_.clear();
}

}
