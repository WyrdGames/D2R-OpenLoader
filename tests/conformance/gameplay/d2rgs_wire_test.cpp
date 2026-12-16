/* SPDX-License-Identifier: MIT
 * X6 Gameplay conformance: the d2rgs wire emitters of server_ref, byte for
 * byte. The envelope, refuse, manifest and facts encoders; the type 16
 * policy with its v1.1 extension block and the type 18 push, checked
 * against the vectors of docs/design/lua-ui-push.md section 6 and against a
 * reference receiver written from that document alone (sections 2.3, 2.6,
 * 3.3 to 3.6); the per-client ServerSession. */
#include "harness.h"

#include <openloader/server_ref/d2rgs.h>

#include <cmath>
#include <map>

using namespace conformance;
using namespace openloader::server_ref;
using namespace openloader::server_ref::d2rgs;

namespace {

/* ---- Fixtures --------------------------------------------------------------- */

/* RFC 8032 section 7.1 TEST 1: public test data. */
const char* const kTestSeedHex = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";
const char* const kTestFingerprint = "21fe31dfa154a261626bf854046fd2271b7bed4b6abe45aa58877ef47f9721b9";
const char* const kHudSha = "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1";
const char* const kHudSource = "return { title = \"HUD\" }\n";

/* lua-ui-push.md 6.1, 32 bytes per line. */
const char* const kPolicyVector[] = {
    "0200000014000000000000000700000000000000001000000000000001000000",
    "0000000032316665333164666131353461323631363236626638353430343666",
    "6432323731623762656434623661626534356161353838373765663437663937",
    "3231623900000000000000004000e8e2b7518d949ce0f0adfe158eb5083c0b82",
    "05e405aeedb8a958cb44325eb407aea59a05248453a79d610af33dbbff15cceb",
    "b29061e105fb9dc910ca136c810a030000006875645f6d61696e000000000000",
    "0000000000000000000000000000000000000000000000000000000000000000",
    "0000000000000000000000000000000000003062626561333762643631633766",
    "3038373064353137636332333637336466663834333363623361623466393064",
    "64613936303532636564653335643138653100000000000000004f4c50580100",
    "00008a000000010120000000d75a980182b10ab7d54bfed3c964073a0ee172f3",
    "daa62325af021a68f707511a0201180000000500000000000100000004000000",
    "00000000000000000000ff0140000000386e3358f90176161b2247ee2cb9589d",
    "dfbb7bdd6e281fc739994d019e3555380bcbb4a1666b1f1d71de3990168d0782",
    "f1258eeb6b83f5326c73515c43cebb0e",
};

/* lua-ui-push.md 6.2. */
const char* const kPushVector[] = {
    "4f4c555001010000070000000100000019000000000000006875645f6d61696e",
    "0000000000000000000000000000000000000000000000000000000000000000",
    "0000000000000000000000000000000000000000000000000bbea37bd61c7f08",
    "70d517cc23673dff8433cb3ab4f90dda96052cede35d18e11af1c33947f578fd",
    "5e8962de0e6d780978d151cae94f2a61bce01b1ace199beb5dd42e643334cb9d",
    "9b06f9fc6b9436aafb94f9d769417c683561a6dac4a4ef0b72657475726e207b",
    "207469746c65203d202248554422207d0a",
};

/* lua-ui-push.md 6.3, two halves. */
const char* const kScriptSignature[] = {
    "dcd6a60d32e6fa9b9a3fb5eb5a58952dc5ba07644ee6f0da6b21bd0b9d28b4f7",
    "60bf3df760066f7271db88ece93b41da86c71c9c58d7aa90ece1a50a8455f709",
};

template <size_t N>
Bytes fromHexLines(const char* const (&lines)[N]) {
    std::string all;
    for (const char* l : lines) all += l;
    Bytes out(all.size() / 2);
    CHECK(crypto::fromHex(all.c_str(), out.data(), out.size()));
    return out;
}

crypto::SecretSeed testSeed() {
    crypto::SecretSeed s {};
    CHECK(crypto::fromHex(kTestSeedHex, s.data(), s.size()));
    return s;
}

PolicyConfig vectorPolicy() {
    PolicyConfig p;
    p.flags = OL_POLICY_SIGNED;
    p.capabilities = OL_POLICY_CAP_UI_UPDATE;
    p.policyVersion = 7;
    p.factsVersion = 0;
    p.maxFrameSize = 4096;
    p.wireProfile = OL_WIRE_PROFILE_VANILLA;
    p.scripts.push_back({OL_SCRIPT_HOT_RELOAD | OL_SCRIPT_UI_SANDBOX, "hud_main", kHudSha});
    p.extension = true;
    LuaPolicy lua;
    lua.flags = OL_LUA_POLICY_WHITELIST | OL_LUA_POLICY_UI_PUSH;
    lua.maxModuleBytes = 65536;
    lua.maxTotalBytes = 262144;
    p.lua = lua;
    return p;
}

uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

/* ---- A reference receiver, written from lua-ui-push.md --------------------- */

struct ClientPolicy {
    bool ok = false;
    uint32_t flags = 0; /* OL_POLICY_* as computed by the client */
    uint64_t caps = 0;
    uint32_t policyVersion = 0;
    uint32_t state = OL_LUA_POLICY_NONE;
    bool hasKey = false;
    crypto::PublicKey key {};
    bool hasLua = false;
    uint32_t luaFlags = 0;
    uint32_t maxModule = OL_NET_UI_MODULE_MAX;
    bool hasUnlock = false;
    uint32_t unlockScope = 0;
    uint64_t notAfter = 0;
    std::vector<std::pair<std::string, std::string>> endpoints;
    std::vector<PolicyScript> scripts;
};

ClientPolicy receivePolicy(const Bytes& body, const std::vector<std::string>& trustedKeys) {
    ClientPolicy c;
    size_t len = body.size();
    if (len < 108) return c;
    const uint8_t* b = body.data();
    c.flags = rd32(b) & ~(OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED | OL_POLICY_EXT_PRESENT | OL_POLICY_EXT_VERIFIED);
    c.caps = rd64(b + 4);
    c.policyVersion = rd32(b + 12);
    uint32_t scriptCount = rd32(b + 28);
    std::string fp(reinterpret_cast<const char*>(b + 36), strnlen(reinterpret_cast<const char*>(b + 36), 72));
    size_t s = 108;
    bool legacyPresent = false;
    crypto::Signature legacy {};
    if (c.flags & OL_POLICY_SIGNED) {
        if (len < 110) return c;
        uint16_t sigLen = rd16(b + 108);
        if (len < 110u + sigLen) return c;
        if (sigLen == 64) {
            legacyPresent = true;
            std::memcpy(legacy.data(), b + 110, 64);
        }
        s = 110u + sigLen;
    }
    if ((uint64_t)scriptCount * 140 > len - s) return c;
    for (uint32_t i = 0; i < scriptCount; ++i) {
        const uint8_t* e = b + s + 140 * i;
        PolicyScript ps;
        ps.flags = rd32(e);
        ps.name.assign(reinterpret_cast<const char*>(e + 4), strnlen(reinterpret_cast<const char*>(e + 4), 64));
        ps.sha256Hex.assign(reinterpret_cast<const char*>(e + 68), strnlen(reinterpret_cast<const char*>(e + 68), 72));
        c.scripts.push_back(ps);
    }
    c.ok = true;
    size_t e = s + 140 * (size_t)scriptCount;
    if (len == e) return c; /* no block */
    /* 2.3: parse the block */
    if (len - e < 12 || std::memcmp(b + e, "OLPX", 4) != 0 || rd16(b + e + 4) != 1 || rd16(b + e + 6) != 0) return c;
    uint64_t recLen = rd32(b + e + 8);
    if (12 + recLen != len - e || 12 + recLen > OL_NET_POLICY_EXT_MAX) return c;
    std::map<uint16_t, std::pair<size_t, size_t>> recs; /* tag -> (value offset, length) */
    size_t pos = e + 12, sigTagAt = 0;
    bool sigLast = true;
    while (pos < len) {
        if (len - pos < 6) return c;
        uint16_t tag = rd16(b + pos);
        uint64_t l = rd32(b + pos + 2);
        if (l > len - pos - 6) return c;
        if (recs.count(tag)) return c;
        if (recs.count(OL_NET_POLICY_TLV_SIGNATURE)) sigLast = false;
        static const std::map<uint32_t, uint32_t> kLen = {{OL_NET_POLICY_TLV_SIGNING_KEY, 32},
                                                         {OL_NET_POLICY_TLV_LUA, 24},
                                                         {OL_NET_POLICY_TLV_ADMIN_UNLOCK, 32},
                                                         {OL_NET_POLICY_TLV_SIGNATURE, 64}};
        auto k = kLen.find(tag);
        if (k != kLen.end() && k->second != l) return c;
        if (tag == OL_NET_POLICY_TLV_SIGNATURE) sigTagAt = pos;
        recs[tag] = {pos + 6, (size_t)l};
        pos += 6 + (size_t)l;
    }
    if (!sigLast) return c;
    c.flags |= OL_POLICY_EXT_PRESENT;
    if (auto it = recs.find(OL_NET_POLICY_TLV_LUA); it != recs.end()) {
        c.hasLua = true;
        c.luaFlags = rd32(b + it->second.first);
        uint32_t mm = rd32(b + it->second.first + 4);
        c.maxModule = mm == 0 || mm > OL_NET_UI_MODULE_MAX ? OL_NET_UI_MODULE_MAX : mm;
    }
    if (auto it = recs.find(OL_NET_POLICY_TLV_ADMIN_UNLOCK); it != recs.end()) {
        c.hasUnlock = true;
        c.unlockScope = rd32(b + it->second.first);
        c.notAfter = rd64(b + it->second.first + 8);
    }
    if (auto it = recs.find(OL_NET_POLICY_TLV_ENDPOINTS); it != recs.end()) {
        const uint8_t* v = b + it->second.first;
        size_t vl = it->second.second, p = 2;
        uint16_t n = vl >= 2 ? rd16(v) : 0;
        for (uint16_t i = 0; i < n && p < vl; ++i) {
            uint8_t nl = v[p];
            std::string name(reinterpret_cast<const char*>(v + p + 1), nl);
            uint16_t ul = rd16(v + p + 1 + nl);
            std::string url(reinterpret_cast<const char*>(v + p + 3 + nl), ul);
            c.endpoints.push_back({name, url});
            p += 3u + nl + ul;
        }
        CHECK_EQ(p, vl);
    }
    /* 2.6 */
    auto key = recs.find(OL_NET_POLICY_TLV_SIGNING_KEY);
    if (key != recs.end()) {
        c.hasKey = true;
        std::memcpy(c.key.data(), b + key->second.first, 32);
    }
    auto kd = crypto::sha256(c.key.data(), 32);
    if (c.hasKey && crypto::toHex(kd.data(), 32) == fp) {
        if ((c.flags & OL_POLICY_SIGNED) && legacyPresent && crypto::ed25519Verify(c.key, b, 108, legacy))
            c.flags |= OL_POLICY_VERIFIED;
        if (sigTagAt != 0) {
            Bytes msg(OL_NET_POLICY_SIG_CONTEXT, OL_NET_POLICY_SIG_CONTEXT + 20);
            msg.insert(msg.end(), b, b + sigTagAt);
            crypto::Signature sig {};
            std::memcpy(sig.data(), b + recs[OL_NET_POLICY_TLV_SIGNATURE].first, 64);
            if (crypto::ed25519Verify(c.key, msg.data(), msg.size(), sig))
                c.flags |= OL_POLICY_EXT_VERIFIED | OL_POLICY_VERIFIED;
            else
                c.flags &= ~OL_POLICY_VERIFIED;
        }
    }
    bool pinned = false;
    for (const auto& k : trustedKeys) pinned = pinned || k == fp;
    if ((c.flags & OL_POLICY_VERIFIED) && pinned) c.flags |= OL_POLICY_KEY_TRUSTED;
    if (c.hasLua) {
        if (!(c.flags & OL_POLICY_EXT_VERIFIED))
            c.state = OL_LUA_POLICY_UNVERIFIED;
        else
            c.state = (c.flags & OL_POLICY_KEY_TRUSTED) ? OL_LUA_POLICY_TRUSTED : OL_LUA_POLICY_VERIFIED;
    }
    return c;
}

struct Admitted {
    uint8_t op = 0;
    std::string name;
    Bytes payload;
    bool listed = false;
    bool signedPush = false;
};

/* Sections 3.3 to 3.6 for complete updates, one join. */
struct PushReceiver {
    const ClientPolicy* policy = nullptr;
    bool allowUiPush = false;
    uint64_t now = 0;
    uint32_t lastAdmitted = 0;
    uint64_t dropped = 0;
    std::vector<Admitted> admitted;
    /* in flight */
    bool active = false;
    Bytes header;
    Bytes payload;

    void onBody(const Bytes& body) {
        if (body.size() < 184 || std::memcmp(body.data(), "OLUP", 4) != 0 || body[4] != 1 || body[5] < 1 ||
            body[5] > 4 || (rd16(body.data() + 6) & ~1u) != 0 || rd32(body.data() + 8) != policy->policyVersion) {
            ++dropped;
            return;
        }
        uint32_t updateId = rd32(body.data() + 12), total = rd32(body.data() + 16), off = rd32(body.data() + 20);
        size_t dataLen = body.size() - 184;
        if ((uint64_t)off + dataLen > total) {
            ++dropped;
            return;
        }
        if (off == 0) {
            if (updateId <= lastAdmitted) {
                ++dropped;
                return;
            }
            active = true;
            header.assign(body.begin(), body.begin() + 184);
            payload.clear();
        } else {
            /* everything but offset must match */
            Bytes h(body.begin(), body.begin() + 184);
            std::memset(h.data() + 20, 0, 4);
            Bytes mine = header;
            std::memset(mine.data() + 20, 0, 4);
            if (!active || h != mine || off != payload.size()) {
                active = false;
                ++dropped;
                return;
            }
        }
        payload.insert(payload.end(), body.begin() + 184, body.end());
        if (payload.size() == total) complete();
    }

    void complete() {
        active = false;
        const uint8_t* h = header.data();
        uint8_t op = h[5];
        crypto::Digest256 sha {};
        std::memcpy(sha.data(), h + 88, 32);
        crypto::Digest256 zero {};
        if (!payload.empty() && crypto::sha256(payload.data(), payload.size()) != sha) {
            ++dropped;
            return;
        }
        if (payload.empty() && sha != zero) {
            ++dropped;
            return;
        }
        if (!allowUiPush || !(policy->caps & OL_POLICY_CAP_UI_UPDATE) || !policy->hasLua ||
            !(policy->luaFlags & OL_LUA_POLICY_UI_PUSH)) {
            ++dropped;
            return;
        }
        Admitted a;
        a.op = op;
        a.name.assign(reinterpret_cast<const char*>(h + 24), strnlen(reinterpret_cast<const char*>(h + 24), 64));
        a.payload = payload;
        if (op == OL_NET_UI_OP_MODULE || op == OL_NET_UI_OP_CONSTANTS) {
            crypto::Signature sig {};
            std::memcpy(sig.data(), h + 120, 64);
            /* the signed message, rebuilt from the header */
            Bytes msg(OL_NET_UI_PUSH_SIG_CONTEXT, OL_NET_UI_PUSH_SIG_CONTEXT + 20);
            msg.insert(msg.end(), h + 4, h + 20);  /* version, op, flags, policyVersion, updateId, totalLength */
            msg.insert(msg.end(), h + 24, h + 120); /* name, sha256 */
            a.signedPush = policy->hasKey && policy->state >= OL_LUA_POLICY_VERIFIED &&
                           crypto::ed25519Verify(policy->key, msg.data(), msg.size(), sig);
            if (!a.signedPush || policy->state != OL_LUA_POLICY_TRUSTED) {
                ++dropped;
                return;
            }
            std::string hex = crypto::toHex(sha.data(), 32);
            for (const auto& s : policy->scripts)
                if (s.name == a.name && s.sha256Hex == hex && (s.flags & OL_SCRIPT_UI_SANDBOX)) a.listed = true;
            bool unlocked = policy->hasUnlock && (policy->flags & OL_POLICY_ADMIN_UNLOCK) &&
                            now < policy->notAfter && (policy->unlockScope & OL_LUA_UNLOCK_UI_PUSH);
            if (!a.listed && !unlocked) {
                ++dropped;
                return;
            }
            if (op == OL_NET_UI_OP_MODULE && payload.size() > policy->maxModule) {
                ++dropped;
                return;
            }
        }
        lastAdmitted = rd32(h + 12);
        admitted.push_back(a);
    }
};

/* ---- Envelope, refuse, manifest, facts -------------------------------------- */

void test_envelope_layout() {
    Bytes body {1, 2, 3};
    Bytes f = encodeEnvelope(OL_NET_TYPE_FACTS, body);
    CHECK_EQ(f.size(), (size_t)24);
    CHECK_EQ(f[0], 0xd0);
    CHECK_EQ(rd16(f.data() + 1), 22u);
    CHECK(std::memcmp(f.data() + 3, "D2RL", 4) == 0);
    CHECK_EQ(f[7], 1);
    CHECK_EQ(f[8], OL_NET_TYPE_FACTS);
    for (int i = 9; i < 19; ++i) CHECK_EQ(f[i], 0);
    CHECK_EQ(rd16(f.data() + 19), 3u);
    uint8_t type = 0;
    const uint8_t* b = nullptr;
    uint16_t len = 0;
    CHECK(parseEnvelope(f.data(), f.size(), &type, &b, &len));
    CHECK(type == OL_NET_TYPE_FACTS && len == 3 && b[2] == 3);
    Bytes bad = f;
    bad[12] = 1;
    CHECK(!parseEnvelope(bad.data(), bad.size(), &type, &b, &len));
    bad = f;
    bad[7] = 2;
    CHECK(!parseEnvelope(bad.data(), bad.size(), &type, &b, &len));
    bad = f;
    bad.push_back(0);
    CHECK(!parseEnvelope(bad.data(), bad.size(), &type, &b, &len));
    Bytes maxBody(OL_NET_ENVELOPE_BODY_MAX);
    CHECK_EQ(encodeEnvelope(1, maxBody).size(), (size_t)OL_NET_ENVELOPE_BODY_MAX + 21);
    maxBody.push_back(0);
    CHECK(encodeEnvelope(1, maxBody).empty());
    CHECK_EQ(encodeEnvelope(OL_NET_TYPE_ACCEPT, nullptr, 0).size(), (size_t)21);
}

void test_refuse_and_contract() {
    std::string longHex(64, 'a');
    Bytes r = refuseBody("contract", longHex, "00ff");
    CHECK_EQ(r[0], OL_NET_REFUSE_MANIFEST_MISMATCH);
    CHECK(r[1] == 8 && r[2] == 63 && r[3] == 4);
    CHECK_EQ(r.size(), (size_t)(4 + 8 + 63 + 4));
    CHECK(std::memcmp(r.data() + 4, "contract", 8) == 0);
    /* the CONTRACT digest is SHA-256(0x01, profile, u32 LE api version) */
    uint8_t m[6] = {1, 1, (uint8_t)(OL_API_VERSION & 0xFFu), (uint8_t)((OL_API_VERSION >> 8) & 0xFFu),
                    (uint8_t)((OL_API_VERSION >> 16) & 0xFFu), (uint8_t)(OL_API_VERSION >> 24)};
    CHECK(contractDigest(1) == crypto::sha256(m, 6));
    CHECK(contractDigest(0) != contractDigest(1));
}

void test_manifest_codec() {
    Manifest m;
    m.hasVersion = true;
    m.versionMajor = 1;
    m.versionMinor = 2;
    m.versionBuild = 3;
    m.hasMod = true;
    m.modName = "conf_mod";
    m.modId = 5;
    m.clientCaps = OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA | OL_NET_CLIENT_CAP_UI_PUSH;
    m.groups[OL_NET_GROUP_CONTRACT] = {"contract", contractDigest(OL_WIRE_PROFILE_VANILLA)};
    m.groups[OL_NET_GROUP_MOD] = {"mod", crypto::sha256("x", 1)};
    Bytes enc = encodeManifest(m);
    Manifest back;
    CHECK(parseManifest(enc.data(), enc.size(), &back));
    CHECK(back.hasVersion && back.versionBuild == 3 && back.modName == "conf_mod" && back.modId == 5);
    CHECK(back.clientCaps && *back.clientCaps == 7u);
    CHECK(back.groups.size() == 2 && back.groups[OL_NET_GROUP_MOD].name == "mod");
    CHECK(back.environment.has_value());
    /* trailing byte, bad magic, duplicate tag */
    Bytes bad = enc;
    bad.push_back(0);
    CHECK(!parseManifest(bad.data(), bad.size(), &back));
    bad = enc;
    bad[0] = 'X';
    CHECK(!parseManifest(bad.data(), bad.size(), &back));
    /* fragments: 216 data bytes each, offsets contiguous */
    Manifest big = m;
    for (uint8_t id = 2; id <= 7; ++id) big.groups[id] = {std::string(40, 'g'), crypto::sha256(&id, 1)};
    Bytes benc = encodeManifest(big);
    auto frags = manifestFragments(benc);
    CHECK_EQ(frags.size(), (benc.size() + 215) / 216);
    size_t off = 0;
    for (const auto& f : frags) {
        CHECK_EQ(rd32(f.data()), (uint32_t)benc.size());
        CHECK_EQ(rd32(f.data() + 4), (uint32_t)off);
        CHECK(f.size() - 8 <= 216);
        off += f.size() - 8;
    }
    CHECK_EQ(off, benc.size());
}

void test_facts_encoding() {
    std::vector<Fact> facts;
    Fact f;
    f.kind = OL_FACT_HIT;
    f.unitType = OL_UNIT_MONSTER;
    f.unitId = 0x01020304;
    f.key = 0x0A0B0C0D;
    f.layer = 0x1122;
    f.value = -2;
    f.frame = 77;
    facts.push_back(f);
    Bytes b = encodeFactsBody(3, 900, facts);
    CHECK_EQ(b.size(), (size_t)28);
    CHECK_EQ(rd16(b.data()), 3u);
    CHECK_EQ(rd32(b.data() + 2), 900u);
    CHECK_EQ(rd16(b.data() + 6), 1u);
    const uint8_t* r = b.data() + 8;
    CHECK(r[0] == OL_FACT_HIT && r[1] == OL_UNIT_MONSTER);
    CHECK_EQ(rd32(r + 2), 0x01020304u);
    CHECK_EQ(rd32(r + 6), 0x0A0B0C0Du);
    CHECK_EQ(rd16(r + 10), 0x1122u);
    CHECK_EQ(rd32(r + 12), 0xFFFFFFFEu);
    CHECK_EQ(rd32(r + 16), 77u);
    std::vector<Fact> many(kFactsPerFrameMax + 5, f);
    auto bodies = encodeFactsBodies(1, 1, many);
    CHECK_EQ(bodies.size(), (size_t)2);
    CHECK(bodies[0].size() <= OL_NET_ENVELOPE_BODY_MAX);
    CHECK_EQ(rd16(bodies[1].data() + 6), 5u);
    CHECK(encodeFactsBody(1, 1, many).empty());
}

/* ---- Policy (type 16) ---------------------------------------------------------- */

void test_policy_vector_6_1() {
    crypto::SigningKey key(testSeed());
    CHECK(key.fingerprint() == kTestFingerprint);
    Bytes body;
    CHECK_EQ(buildPolicyBody(vectorPolicy(), &key, &body), OL_OK);
    Bytes want = fromHexLines(kPolicyVector);
    CHECK_EQ(want.size(), (size_t)464);
    CHECK_EQ(body.size(), want.size());
    CHECK(body == want);
    for (size_t i = 0; i < std::min(body.size(), want.size()); ++i)
        if (body[i] != want[i]) {
            std::fprintf(stderr, "policy vector differs first at byte %zu\n", i);
            break;
        }
}

void test_policy_receiver_trust() {
    Bytes body = fromHexLines(kPolicyVector);
    ClientPolicy unpinned = receivePolicy(body, {});
    CHECK(unpinned.ok);
    CHECK_EQ(unpinned.flags & (OL_POLICY_VERIFIED | OL_POLICY_EXT_PRESENT | OL_POLICY_EXT_VERIFIED),
             OL_POLICY_VERIFIED | OL_POLICY_EXT_PRESENT | OL_POLICY_EXT_VERIFIED);
    CHECK_EQ(unpinned.flags & OL_POLICY_KEY_TRUSTED, 0u);
    CHECK_EQ(unpinned.state, (uint32_t)OL_LUA_POLICY_VERIFIED);
    ClientPolicy pinned = receivePolicy(body, {kTestFingerprint});
    CHECK((pinned.flags & OL_POLICY_KEY_TRUSTED) != 0);
    CHECK_EQ(pinned.state, (uint32_t)OL_LUA_POLICY_TRUSTED);
    /* one flipped byte in the script list breaks only the extension signature */
    Bytes tampered = body;
    tampered[180] ^= 1;
    ClientPolicy t = receivePolicy(tampered, {kTestFingerprint});
    CHECK_EQ(t.flags & (OL_POLICY_VERIFIED | OL_POLICY_EXT_VERIFIED | OL_POLICY_KEY_TRUSTED), 0u);
    CHECK_EQ(t.state, (uint32_t)OL_LUA_POLICY_UNVERIFIED);
}

void test_policy_records_and_rules() {
    crypto::SigningKey key(testSeed());
    PolicyConfig p = vectorPolicy();
    p.flags |= OL_POLICY_ADMIN_UNLOCK | OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED; /* client bits are cleared */
    AdminUnlock u;
    u.scope = OL_LUA_UNLOCK_UI_PUSH;
    u.notAfter = 2000000000ull;
    u.nonce.fill(0x5A);
    p.unlock = u;
    p.endpoints.push_back({"chat", "wss://chat.example.invalid/ws"});
    p.endpoints.push_back({"stats.v2", "wss://stats.example.invalid"});
    Bytes body;
    CHECK_EQ(buildPolicyBody(p, &key, &body), OL_OK);
    CHECK_EQ(rd32(body.data()) & (OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED), 0u);
    CHECK_EQ(rd64(body.data() + 4),
             OL_POLICY_CAP_UI_UPDATE | OL_POLICY_CAP_LUA | OL_POLICY_CAP_ENDPOINTS);
    ClientPolicy c = receivePolicy(body, {kTestFingerprint});
    CHECK(c.ok && c.state == OL_LUA_POLICY_TRUSTED);
    CHECK(c.hasUnlock && c.unlockScope == OL_LUA_UNLOCK_UI_PUSH && c.notAfter == 2000000000ull);
    CHECK(c.endpoints.size() == 2 && c.endpoints[1].first == "stats.v2");
    /* the signature record is last and the block length matches */
    CHECK_EQ(rd16(body.data() + body.size() - 70), OL_NET_POLICY_TLV_SIGNATURE);

    PolicyConfig bad = vectorPolicy();
    bad.endpoints.push_back({"x", "https://not-wss.example.invalid"});
    CHECK_EQ(buildPolicyBody(bad, &key, &body), OL_ERR_INVALID_ARG);
    bad = vectorPolicy();
    bad.endpoints.push_back({"x", "wss://user@host.invalid"});
    CHECK_EQ(buildPolicyBody(bad, &key, &body), OL_ERR_INVALID_ARG);
    bad = vectorPolicy();
    bad.scripts[0].sha256Hex = "XYZ";
    CHECK_EQ(buildPolicyBody(bad, &key, &body), OL_ERR_INVALID_ARG);
    bad = vectorPolicy();
    CHECK_EQ(buildPolicyBody(bad, nullptr, &body), OL_ERR_INVALID_ARG); /* SIGNED without a key */
    bad.flags = 0;
    CHECK_EQ(buildPolicyBody(bad, nullptr, &body), OL_OK); /* unsigned: no key record, no signature */
    ClientPolicy u2 = receivePolicy(body, {kTestFingerprint});
    CHECK(u2.ok && !u2.hasKey && u2.state == OL_LUA_POLICY_UNVERIFIED);
    for (size_t i = 36; i < 108; ++i) CHECK_EQ(body[i], 0);
    /* a Wave 1 policy: no block at all */
    PolicyConfig v1;
    v1.factsVersion = 1;
    CHECK_EQ(buildPolicyBody(v1, nullptr, &body), OL_OK);
    CHECK_EQ(body.size(), (size_t)108);
}

void test_policy_dev_tools_capability() {
    PolicyConfig def;
    CHECK(!def.allowDevTools);
    Bytes body;
    CHECK_EQ(buildPolicyBody(def, nullptr, &body), OL_OK);
    CHECK_EQ(rd64(body.data() + 4) & OL_POLICY_CAP_DEV_TOOLS, UINT64_C(0));
    ClientPolicy defRx = receivePolicy(body, {});
    CHECK(defRx.ok);
    CHECK_EQ(defRx.caps & OL_POLICY_CAP_DEV_TOOLS, UINT64_C(0));

    PolicyConfig bareDev;
    bareDev.allowDevTools = true;
    CHECK_EQ(buildPolicyBody(bareDev, nullptr, &body), OL_OK);
    CHECK_EQ(rd64(body.data() + 4), OL_POLICY_CAP_DEV_TOOLS);

    crypto::SigningKey key(testSeed());
    PolicyConfig prod = vectorPolicy();
    prod.capabilities |= OL_POLICY_CAP_FACTS;
    prod.endpoints.push_back({"chat", "wss://chat.example.invalid/ws"});
    CHECK(!prod.allowDevTools);
    CHECK_EQ(buildPolicyBody(prod, &key, &body), OL_OK);
    const uint64_t expectedBase =
        OL_POLICY_CAP_FACTS | OL_POLICY_CAP_UI_UPDATE | OL_POLICY_CAP_LUA | OL_POLICY_CAP_ENDPOINTS;
    CHECK_EQ(rd64(body.data() + 4), expectedBase);
    CHECK_EQ(rd64(body.data() + 4) & OL_POLICY_CAP_DEV_TOOLS, UINT64_C(0));
    ClientPolicy prodRx = receivePolicy(body, {kTestFingerprint});
    CHECK(prodRx.ok && prodRx.state == OL_LUA_POLICY_TRUSTED);
    CHECK_EQ(prodRx.caps, expectedBase);

    PolicyConfig dev = prod;
    dev.allowDevTools = true;
    CHECK_EQ(buildPolicyBody(dev, &key, &body), OL_OK);
    CHECK_EQ(rd64(body.data() + 4), expectedBase | OL_POLICY_CAP_DEV_TOOLS);
    ClientPolicy devRx = receivePolicy(body, {kTestFingerprint});
    CHECK(devRx.ok && devRx.state == OL_LUA_POLICY_TRUSTED);
    CHECK_EQ(devRx.caps, expectedBase | OL_POLICY_CAP_DEV_TOOLS);
}

/* ---- Pushed UI (type 18) ------------------------------------------------------ */

UiUpdate hudUpdate() {
    UiUpdate u;
    u.op = OL_NET_UI_OP_MODULE;
    u.policyVersion = 7;
    u.updateId = 1;
    u.name = "hud_main";
    u.payload.assign(kHudSource, kHudSource + std::strlen(kHudSource));
    return u;
}

void test_push_vector_6_2() {
    crypto::SigningKey key(testSeed());
    std::vector<Bytes> bodies;
    CHECK_EQ(buildUiPushBodies(hudUpdate(), &key, &bodies), OL_OK);
    CHECK_EQ(bodies.size(), (size_t)1);
    Bytes want = fromHexLines(kPushVector);
    CHECK_EQ(want.size(), (size_t)209);
    CHECK(!bodies.empty() && bodies[0] == want);
    Bytes msg = uiPushSignedMessage(hudUpdate(), crypto::sha256(kHudSource, std::strlen(kHudSource)));
    CHECK_EQ(msg.size(), (size_t)132);
}

void test_push_admission() {
    crypto::SigningKey key(testSeed());
    Bytes policy = fromHexLines(kPolicyVector);
    Bytes push = fromHexLines(kPushVector);
    ClientPolicy trusted = receivePolicy(policy, {kTestFingerprint});
    ClientPolicy verifiedOnly = receivePolicy(policy, {});

    PushReceiver ok;
    ok.policy = &trusted;
    ok.allowUiPush = true;
    ok.onBody(push);
    CHECK(ok.admitted.size() == 1 && ok.admitted[0].listed && ok.admitted[0].signedPush);
    CHECK(ok.admitted.size() == 1 && ok.admitted[0].payload.size() == 25);
    ok.onBody(push); /* replay */
    CHECK_EQ(ok.admitted.size(), (size_t)1);

    PushReceiver notPinned;
    notPinned.policy = &verifiedOnly;
    notPinned.allowUiPush = true;
    notPinned.onBody(push);
    CHECK(notPinned.admitted.empty());

    PushReceiver optedOut;
    optedOut.policy = &trusted;
    optedOut.onBody(push);
    CHECK(optedOut.admitted.empty());

    Bytes unsignedPush = push;
    std::memset(unsignedPush.data() + 120, 0, 64);
    PushReceiver uns;
    uns.policy = &trusted;
    uns.allowUiPush = true;
    uns.onBody(unsignedPush);
    CHECK(uns.admitted.empty());

    /* a fragmented update, a constants table, and an unload */
    UiUpdate big = hudUpdate();
    big.updateId = 5;
    big.payload.assign(3000, ' ');
    std::memcpy(big.payload.data(), "return {}", 9);
    std::vector<Bytes> bodies;
    CHECK_EQ(buildUiPushBodies(big, &key, &bodies, 1000), OL_OK);
    CHECK_EQ(bodies.size(), (size_t)3);
    for (size_t i = 0; i < bodies.size(); ++i) CHECK_EQ(rd32(bodies[i].data() + 20), (uint32_t)(i * 1000));
    PushReceiver frag;
    frag.policy = &trusted;
    frag.allowUiPush = true;
    for (const auto& b : bodies) frag.onBody(b);
    /* not listed (its sha differs from the policy entry) and no unlock: dropped after reassembly */
    CHECK(frag.admitted.empty());
    CHECK_EQ(frag.dropped, 1u);

    Bytes constants;
    CHECK_EQ(ConstantsBuilder()
                 .addBool("show", true)
                 .addInt("max_rows", -12)
                 .addNumber("scale", 1.5)
                 .addString("title", "Server HUD")
                 .addColor("accent", 0xFF3366CCu)
                 .build(&constants),
             OL_OK);
    CHECK_EQ(rd32(constants.data()), 5u);
    CHECK(constants[4] == OL_NET_UI_CONST_BOOL && constants[5] == 4 && rd32(constants.data() + 8) == 1);
    UiUpdate cu;
    cu.op = OL_NET_UI_OP_CONSTANTS;
    cu.policyVersion = 7;
    cu.updateId = 6;
    cu.name = "hud_main";
    cu.payload = constants;
    CHECK_EQ(buildUiPushBodies(cu, &key, &bodies), OL_OK);
    CHECK_EQ(rd32(bodies[0].data() + 16), (uint32_t)constants.size());

    UiUpdate unload;
    unload.op = OL_NET_UI_OP_UNLOAD;
    unload.policyVersion = 7;
    unload.updateId = 2;
    unload.name = "hud_main";
    CHECK_EQ(buildUiPushBodies(unload, nullptr, &bodies), OL_OK);
    CHECK_EQ(bodies.size(), (size_t)1);
    CHECK_EQ(bodies[0].size(), (size_t)OL_NET_UI_PUSH_HEADER_SIZE);
    ok.onBody(bodies[0]);
    CHECK(ok.admitted.size() == 2 && ok.admitted[1].op == OL_NET_UI_OP_UNLOAD);

    /* the sender's own checks */
    UiUpdate bad = hudUpdate();
    bad.payload = {0x1b, 0x4c, 0x75, 0x61, 0};
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_INVALID_ARG); /* bytecode */
    bad = hudUpdate();
    bad.name = ".hidden";
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_INVALID_ARG);
    bad.name = "has-dash";
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_INVALID_ARG);
    bad = hudUpdate();
    bad.op = OL_NET_UI_OP_RESET;
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_INVALID_ARG); /* RESET carries no name or payload */
    bad.name.clear();
    bad.payload.clear();
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_OK);
    bad = hudUpdate();
    bad.flags = 2;
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_INVALID_ARG);
    bad = hudUpdate();
    bad.payload.assign(OL_NET_UI_MODULE_MAX + 1, 'x');
    CHECK_EQ(buildUiPushBodies(bad, &key, &bodies), OL_ERR_LIMIT);
    Bytes junk;
    CHECK_EQ(ConstantsBuilder().addInt("dup", 1).addInt("dup", 2).build(&junk), OL_ERR_INVALID_ARG);
    CHECK_EQ(ConstantsBuilder().addNumber("nan", std::nan("")).build(&junk), OL_ERR_INVALID_ARG);
    CHECK_EQ(ConstantsBuilder().addBool("bad.key", true).build(&junk), OL_ERR_INVALID_ARG);
    CHECK_EQ(ConstantsBuilder().addString("long", std::string(4097, 'x')).build(&junk), OL_ERR_INVALID_ARG);
}

void test_script_signature_6_3() {
    crypto::SigningKey key(testSeed());
    Bytes msg = scriptSignedMessage("hud_main", crypto::sha256(kHudSource, std::strlen(kHudSource)));
    CHECK_EQ(msg.size(), (size_t)116);
    crypto::Signature sig = key.sign(msg.data(), msg.size());
    Bytes want = fromHexLines(kScriptSignature);
    CHECK(Bytes(sig.begin(), sig.end()) == want);
    CHECK(crypto::ed25519Verify(key.publicKey(), msg.data(), msg.size(), sig));
}

/* ---- ServerSession -------------------------------------------------------------- */

struct Wire {
    std::vector<Bytes> out;
    ServerSession::Sink sink() {
        return [this](const Bytes& f) { out.push_back(f); };
    }
    uint8_t type(size_t i) const { return out.at(i)[8]; }
    Bytes body(size_t i) const { return Bytes(out.at(i).begin() + 21, out.at(i).end()); }
};

SessionConfig sessionConfig(bool withPolicy) {
    SessionConfig c;
    c.expected[OL_NET_GROUP_CONTRACT] = {"contract", contractDigest(OL_WIRE_PROFILE_VANILLA)};
    c.expected[OL_NET_GROUP_MOD] = {"mod", crypto::sha256("mod", 3)};
    if (withPolicy) {
        PolicyConfig p = vectorPolicy();
        p.factsVersion = 2;
        p.capabilities |= OL_POLICY_CAP_FACTS;
        c.policy = p;
        c.signingSeed = testSeed();
    }
    return c;
}

void sendManifest(ServerSession& s, const Manifest& m) {
    for (const Bytes& frag : manifestFragments(encodeManifest(m))) {
        Bytes f = encodeEnvelope(OL_NET_TYPE_MANIFEST, frag);
        s.onFrame(f.data(), f.size());
    }
}

Manifest clientManifest(uint32_t caps, uint8_t profile = OL_WIRE_PROFILE_VANILLA) {
    Manifest m;
    m.groups[OL_NET_GROUP_CONTRACT] = {"contract", contractDigest(profile)};
    m.groups[OL_NET_GROUP_MOD] = {"mod", crypto::sha256("mod", 3)};
    for (uint8_t id = 2; id <= 7; ++id)
        if (!m.groups.count(id)) m.groups[id] = {std::string(30, 'n'), crypto::sha256(&id, 1)};
    if (caps != 0) m.clientCaps = caps;
    return m;
}

void test_session_accept_policy_and_push() {
    Wire w;
    ServerSession s(sessionConfig(true), w.sink());
    uint32_t id = 0;
    CHECK_EQ(s.pushUi(hudUpdate(), &id), OL_ERR_WRONG_PHASE);
    CHECK_EQ(s.sendFacts(1, {}), OL_ERR_WRONG_PHASE);
    sendManifest(s, clientManifest(OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA | OL_NET_CLIENT_CAP_UI_PUSH));
    CHECK(s.state() == SessionState::Joined);
    CHECK_EQ(s.clientCaps(), 7u);
    CHECK_EQ(w.out.size(), (size_t)2);
    CHECK_EQ(w.type(0), OL_NET_TYPE_ACCEPT);
    CHECK_EQ(w.body(0).size(), (size_t)0);
    CHECK_EQ(w.type(1), OL_NET_TYPE_SERVER_POLICY);
    ClientPolicy c = receivePolicy(w.body(1), {kTestFingerprint});
    CHECK(c.ok && c.state == OL_LUA_POLICY_TRUSTED);
    CHECK_EQ(s.pushUi(hudUpdate(), &id), OL_OK);
    CHECK_EQ(id, 1u);
    CHECK_EQ(w.type(2), OL_NET_TYPE_UI_UPDATE);
    CHECK(w.body(2) == fromHexLines(kPushVector)); /* policyVersion 7, update 1: the vector again */
    CHECK_EQ(s.pushUi(hudUpdate(), &id), OL_OK);
    CHECK_EQ(id, 2u);
    PushReceiver r;
    r.policy = &c;
    r.allowUiPush = true;
    r.onBody(w.body(2));
    r.onBody(w.body(3));
    CHECK_EQ(r.admitted.size(), (size_t)2);
    Fact f;
    f.kind = OL_FACT_STAT;
    CHECK_EQ(s.sendFacts(10, {f}), OL_OK);
    CHECK_EQ(w.type(4), OL_NET_TYPE_FACTS);
    CHECK_EQ(rd16(w.body(4).data()), 2u);
    /* a later policy */
    PolicyConfig later = vectorPolicy();
    later.policyVersion = 8;
    CHECK_EQ(s.sendPolicy(later), OL_OK);
    CHECK_EQ(rd32(w.body(5).data() + 12), 8u);
    CHECK_EQ(s.pushUi(hudUpdate(), &id), OL_OK);
    CHECK_EQ(rd32(w.body(6).data() + 8), 8u);
}

void test_session_push_gating() {
    {
        Wire w; /* the client did not opt in */
        ServerSession s(sessionConfig(true), w.sink());
        sendManifest(s, clientManifest(OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA));
        CHECK(s.state() == SessionState::Joined);
        CHECK_EQ(s.pushUi(hudUpdate()), OL_ERR_DENIED);
    }
    {
        Wire w; /* a Wave 1 client: no CLIENT_CAPS */
        ServerSession s(sessionConfig(true), w.sink());
        sendManifest(s, clientManifest(0));
        CHECK_EQ(s.clientCaps(), 0u);
        CHECK_EQ(s.pushUi(hudUpdate()), OL_ERR_DENIED);
    }
    {
        Wire w; /* a policy without UI_PUSH in its LUA record */
        SessionConfig c = sessionConfig(true);
        c.policy->lua->flags = OL_LUA_POLICY_WHITELIST;
        ServerSession s(c, w.sink());
        sendManifest(s, clientManifest(7));
        CHECK_EQ(s.pushUi(hudUpdate()), OL_ERR_DENIED);
    }
    {
        Wire w; /* no policy at all: no facts either */
        ServerSession s(sessionConfig(false), w.sink());
        sendManifest(s, clientManifest(7));
        CHECK_EQ(w.out.size(), (size_t)1);
        CHECK_EQ(s.pushUi(hudUpdate()), OL_ERR_DENIED);
        CHECK_EQ(s.sendFacts(1, {}), OL_ERR_UNAVAILABLE);
    }
}

void test_session_refuse_and_garbage() {
    Wire w;
    ServerSession s(sessionConfig(true), w.sink());
    Bytes junk {0xd0, 1, 2};
    s.onFrame(junk.data(), junk.size());
    CHECK_EQ(s.framesDropped(), 1u);
    Bytes facts = encodeEnvelope(OL_NET_TYPE_FACTS, Bytes(8));
    s.onFrame(facts.data(), facts.size());
    CHECK_EQ(s.framesDropped(), 2u);
    CHECK(s.state() == SessionState::Handshaking);
    /* a fragment past the manifest maximum */
    Bytes frag(8 + 4);
    frag[0] = 0xFF;
    frag[1] = 0xFF;
    frag[2] = 0x01; /* total: above OL_NET_MANIFEST_MAX */
    Bytes f = encodeEnvelope(OL_NET_TYPE_MANIFEST, frag);
    s.onFrame(f.data(), f.size());
    CHECK_EQ(s.framesDropped(), 3u);
    /* the client offers another wire profile: CONTRACT differs */
    sendManifest(s, clientManifest(7, OL_WIRE_PROFILE_ALIGNED_VITALS));
    CHECK(s.state() == SessionState::Refused);
    CHECK(s.refusedGroup() == "contract");
    CHECK_EQ(w.out.size(), (size_t)1);
    CHECK_EQ(w.type(0), OL_NET_TYPE_REFUSE);
    Bytes body = w.body(0);
    CHECK(body[0] == OL_NET_REFUSE_MANIFEST_MISMATCH && body[1] == 8 && body[2] == 63 && body[3] == 63);
    std::string expected(reinterpret_cast<const char*>(body.data() + 12), 63);
    auto d = contractDigest(OL_WIRE_PROFILE_VANILLA);
    CHECK(expected == crypto::toHex(d.data(), 32).substr(0, 63));
    /* fragments may arrive out of order and twice */
    Wire w2;
    ServerSession s2(sessionConfig(false), w2.sink());
    auto frags = manifestFragments(encodeManifest(clientManifest(7)));
    CHECK(frags.size() >= 2);
    for (size_t i = frags.size(); i-- > 0;) {
        Bytes e = encodeEnvelope(OL_NET_TYPE_MANIFEST, frags[i]);
        s2.onFrame(e.data(), e.size());
        if (i == frags.size() - 1) s2.onFrame(e.data(), e.size());
    }
    CHECK(s2.state() == SessionState::Joined);
}

void test_facts_relay_from_server() {
    World world;
    world.start();
    Wire w;
    ServerSession s(sessionConfig(true), w.sink());
    sendManifest(s, clientManifest(7));
    size_t before = w.out.size();
    FactsRelay relay(world.game);
    relay.attach(&s);
    world.server.addObserver(&relay);
    CHECK_EQ(world.server.setStat(world.game, world.playerRef(), 3, 0, 25), OL_OK);
    CHECK_EQ(world.server.applyState(world.game, world.playerRef(), 11, 4), OL_OK);
    CHECK_EQ(w.out.size(), before); /* nothing before the frame ends */
    CHECK_EQ(world.server.stepFrame(world.game), OL_OK);
    CHECK_EQ(w.out.size(), before + 1);
    Bytes body = w.body(before);
    CHECK_EQ(rd16(body.data()), 2u);
    CHECK_EQ(rd32(body.data() + 2), 1u);
    CHECK_EQ(rd16(body.data() + 6), 2u);
    CHECK(body[8] == OL_FACT_STAT && body[28] == OL_FACT_STATE_END);
    CHECK_EQ(rd32(body.data() + 28 + 12), 4u); /* end frame */
    CHECK_EQ(relay.factsSent(), 2u);
    world.server.stepFrame(world.game, 4); /* the state ends: one more fact */
    CHECK_EQ(w.out.size(), before + 2);
    Bytes end = w.body(before + 1);
    CHECK(end[8] == OL_FACT_STATE_END && rd32(end.data() + 8 + 12) == 0);

    /* a state without an end frame declares nothing (no sentinel value);
     * clearing it declares 0 like any other state */
    CHECK_EQ(world.server.applyState(world.game, world.playerRef(), 12, 0), OL_OK);
    CHECK_EQ(world.server.stepFrame(world.game), OL_OK);
    CHECK_EQ(w.out.size(), before + 2);
    CHECK_EQ(world.server.clearState(world.game, world.playerRef(), 12), OL_OK);
    CHECK_EQ(world.server.stepFrame(world.game), OL_OK);
    CHECK_EQ(w.out.size(), before + 3);
    Bytes cleared = w.body(before + 2);
    CHECK_EQ(rd16(cleared.data() + 6), 1u);
    CHECK(cleared[8] == OL_FACT_STATE_END && rd32(cleared.data() + 8 + 6) == 12u &&
          rd32(cleared.data() + 8 + 12) == 0);
    world.server.removeObserver(&relay);
}

void test_session_policy_build_failure() {
    /* OL_POLICY_SIGNED without a signing key cannot be built */
    SessionConfig c = sessionConfig(true);
    c.policy->flags |= OL_POLICY_SIGNED;
    c.signingSeed.reset();
    Wire w;
    ServerSession s(c, w.sink());
    sendManifest(s, clientManifest(OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA | OL_NET_CLIENT_CAP_UI_PUSH));
    CHECK(s.state() == SessionState::Joined);
    CHECK_EQ(s.policyResult(), OL_ERR_INVALID_ARG);
    CHECK_EQ(w.out.size(), 1u); /* the accept, and no type 16 */
    if (!w.out.empty()) CHECK_EQ(w.out[0][8], OL_NET_TYPE_ACCEPT);
    CHECK_EQ(s.sendFacts(1, {}), OL_ERR_UNAVAILABLE);
    UiUpdate u;
    u.name = "hud_theme";
    u.payload = {'x'};
    CHECK_EQ(s.pushUi(u), OL_ERR_DENIED);

    /* a later policy that fails keeps none in effect; one that builds is sent */
    PolicyConfig bad = vectorPolicy(); /* OL_POLICY_SIGNED, still no key */
    CHECK_EQ(s.sendPolicy(bad), OL_ERR_INVALID_ARG);
    CHECK_EQ(w.out.size(), 1u);
    PolicyConfig good = vectorPolicy();
    good.factsVersion = 2;
    good.capabilities |= OL_POLICY_CAP_FACTS;
    good.flags = 0;          /* no key in this session: unsigned, no extension */
    good.extension = false;
    good.lua.reset();
    CHECK_EQ(s.sendPolicy(good), OL_OK);
    CHECK_EQ(s.policyResult(), OL_OK);
    CHECK_EQ(w.out.size(), 2u);
    if (w.out.size() == 2) CHECK_EQ(w.out[1][8], OL_NET_TYPE_SERVER_POLICY);
    CHECK_EQ(s.sendFacts(1, {}), OL_OK);
}

const Case kCases[] = {
    {"envelope_layout", test_envelope_layout},
    {"session_policy_build_failure", test_session_policy_build_failure},
    {"refuse_and_contract", test_refuse_and_contract},
    {"manifest_codec", test_manifest_codec},
    {"facts_encoding", test_facts_encoding},
    {"policy_vector_6_1", test_policy_vector_6_1},
    {"policy_receiver_trust", test_policy_receiver_trust},
    {"policy_records_and_rules", test_policy_records_and_rules},
    {"policy_dev_tools_capability", test_policy_dev_tools_capability},
    {"push_vector_6_2", test_push_vector_6_2},
    {"push_admission", test_push_admission},
    {"script_signature_6_3", test_script_signature_6_3},
    {"session_accept_policy_and_push", test_session_accept_policy_and_push},
    {"session_push_gating", test_session_push_gating},
    {"session_refuse_and_garbage", test_session_refuse_and_garbage},
    {"facts_relay_from_server", test_facts_relay_from_server},
};

} // namespace

int main(int argc, char** argv) { return runCases(kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv); }
