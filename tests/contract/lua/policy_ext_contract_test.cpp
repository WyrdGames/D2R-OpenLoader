/* SPDX-License-Identifier: MIT
 * Contract test (W2-L7): SHA-256, pure Ed25519 (RFC 8032 section 7.1 TEST 1..3),
 * the ServerPolicy extension block, its signatures and local trust, admin
 * unlock, ENDPOINTS, checkLuaScript and the v1 checkScript, against
 * docs/design/lua-ui-push.md sections 2 and 6.1 / 6.3. */
#include "lua_test_support.hpp"

using namespace lua_test;
using namespace openloader::olnet;

namespace {

PolicySnapshot snapshotOf(const Bytes& body, const ServerPolicyConfig& cfg) {
    PolicySnapshot s;
    uint32_t flags = olw_read_u32(body.data());
    size_t start = OLW_POLICY_FIXED_SIZE;
    if (flags & OL_POLICY_SIGNED) start += 2u + olw_read_u16(body.data() + OLW_POLICY_FIXED_SIZE);
    bool ok = buildPolicySnapshot(body.data(), body.size(), start, olw_read_u32(body.data() + 28), cfg, s);
    CHECK(ok);
    return s;
}

ServerPolicyConfig pinned() {
    ServerPolicyConfig c;
    c.trustedKeys.push_back(kTest1Fingerprint);
    return c;
}

const char* kHudSha = "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1";
const char* kOtherSha = "1111111111111111111111111111111111111111111111111111111111111111";

/* ---- primitives ----------------------------------------------------------- */

void test_sha256_known_answers() {
    CHECK(sha256Hex(Bytes()) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex(bytesOf("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256Hex(bytesOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    Bytes million(1000000, 'a');
    CHECK(sha256Hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    /* Incremental == one shot across odd chunk sizes. */
    Sha256 s;
    for (size_t i = 0; i < million.size(); i += 997) s.update(million.data() + i, std::min<size_t>(997, million.size() - i));
    uint8_t d[32];
    s.finish(d);
    CHECK(toHex(d, 32) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(sha256Hex(bytesOf(kHudSource)) == kHudSha);
}

void test_rfc8032_vectors() {
    struct V {
        const char *seed, *pub, *msg, *sig;
    };
    const V vs[] = {
        {kTest1Seed, kTest1Public, "",
         "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
        {kTest2Seed, "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
         "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
        {"c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
         "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
         "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
    };
    for (const V& v : vs) {
        Bytes pub = hex(v.pub), msg = hex(v.msg), sig = hex(v.sig);
        CHECK_EQ(pub.size(), 32u);
        CHECK_EQ(sig.size(), 64u);
        CHECK(ed25519Verify(sig.data(), pub.data(), msg.data(), msg.size()));
        /* Deterministic: the seed signs to exactly the RFC signature. */
        Signer s(v.seed);
        CHECK(bytesEqual(s.pub, pub.data(), 32));
        CHECK(s.sign(msg) == sig);
        /* Any flipped bit of signature, key or message fails. */
        Bytes bad = sig;
        bad[0] ^= 1;
        CHECK(!ed25519Verify(bad.data(), pub.data(), msg.data(), msg.size()));
        Bytes badMsg = msg;
        badMsg.push_back(0);
        CHECK(!ed25519Verify(sig.data(), pub.data(), badMsg.data(), badMsg.size()));
        Bytes badPub = pub;
        badPub[31] ^= 0x40;
        CHECK(!ed25519Verify(sig.data(), badPub.data(), msg.data(), msg.size()));
    }
    /* The fingerprint of section 6. */
    CHECK(Signer().fingerprint() == kTest1Fingerprint);
    /* Null inputs never verify. */
    Bytes pub = hex(kTest1Public);
    CHECK(!ed25519Verify(nullptr, pub.data(), nullptr, 0));
}

/* ---- section 6.1 ----------------------------------------------------------- */

void test_vector_61_bytes_match_doc() {
    auto blocks = docHexBlocks();
    CHECK_EQ(blocks.size(), 2u);
    if (blocks.size() < 1) return;
    CHECK_EQ(blocks[0].size(), 464u);
    Bytes built = buildPolicy(section61(), Signer());
    CHECK(built == blocks[0]);
    /* The offsets the doc names: E = 314, P = 394, recordsLength = 138. */
    CHECK(std::memcmp(blocks[0].data() + 314, "OLPX", 4) == 0);
    CHECK_EQ(olw_read_u32(blocks[0].data() + 314 + 8), 138u);
    CHECK_EQ(olw_read_u16(blocks[0].data() + 394), OL_NET_POLICY_TLV_SIGNATURE);
}

void test_vector_61_unpinned_is_verified() {
    Bytes body = docHexBlocks().at(0);
    PolicySnapshot s = snapshotOf(body, ServerPolicyConfig {});
    CHECK(s.extStatus == PolicyExtStatus::Parsed);
    CHECK_EQ(s.extOffset, 314u);
    CHECK_EQ(s.ext.signatureTagOffset, 394u);
    CHECK_EQ(s.trustFlags, OL_POLICY_VERIFIED | OL_POLICY_EXT_VERIFIED);
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_VERIFIED);
    CHECK_EQ(s.reportedFlags(0), OL_POLICY_PRESENT | OL_POLICY_SIGNED | OL_POLICY_VERIFIED | OL_POLICY_EXT_PRESENT |
                                     OL_POLICY_EXT_VERIFIED);
    ol_lua_policy lp {};
    s.fillLuaPolicy(&lp, 0);
    CHECK_EQ(lp.structSize, sizeof(ol_lua_policy));
    CHECK_EQ(lp.flags, OL_LUA_POLICY_WHITELIST | OL_LUA_POLICY_UI_PUSH);
    CHECK_EQ(lp.maxModuleBytes, 65536u);
    CHECK_EQ(lp.maxTotalBytes, 262144u);
    CHECK(bytesEqual(lp.signingKey, hex(kTest1Public).data(), 32));
    /* checkLuaScript: hud_main is OK, anything else is WHITELIST-denied. */
    std::string detail;
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, nullptr, 0, &detail), OL_OK);
    CHECK_EQ(checkLuaScript(&s, true, "other", kHudSha, nullptr, 0, &detail), OL_ERR_DENIED);
    CHECK(detail.find("rule=WHITELIST") != std::string::npos);
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kOtherSha, nullptr, 0, nullptr), OL_ERR_DENIED);
    /* Not joined: local rules only. */
    CHECK_EQ(checkLuaScript(&s, false, "other", kOtherSha, nullptr, 0, nullptr), OL_OK);
}

void test_vector_61_pinned_is_trusted() {
    Bytes body = docHexBlocks().at(0);
    PolicySnapshot s = snapshotOf(body, pinned());
    CHECK_EQ(s.trustFlags, OL_POLICY_VERIFIED | OL_POLICY_EXT_VERIFIED | OL_POLICY_KEY_TRUSTED);
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_TRUSTED);
    /* Pins compare case-insensitively; another fingerprint does not pin. */
    ServerPolicyConfig upper;
    std::string fp = kTest1Fingerprint;
    for (char& c : fp) c = (char)std::toupper((unsigned char)c);
    upper.trustedKeys.push_back(fp);
    CHECK_EQ(snapshotOf(body, upper).luaState(), OL_LUA_POLICY_TRUSTED);
    ServerPolicyConfig other;
    other.trustedKeys.push_back(std::string(64, 'a'));
    CHECK_EQ(snapshotOf(body, other).luaState(), OL_LUA_POLICY_VERIFIED);
    /* refreshKeyTrust follows the pins without re-verifying. */
    refreshKeyTrust(s, ServerPolicyConfig {});
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_VERIFIED);
    refreshKeyTrust(s, pinned());
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_TRUSTED);
}

void test_vector_63_script_signature() {
    const Bytes sig = hex("dcd6a60d32e6fa9b9a3fb5eb5a58952dc5ba07644ee6f0da6b21bd0b9d28b4f760bf3df760066f7271db88ece93b41da86c71c9c58d7aa90ece1a50a8455f709");
    uint8_t raw[32];
    CHECK(fromHex(kHudSha, raw, 32));
    uint8_t msg[kScriptSignedMessageSize];
    CHECK(scriptSignedMessage("hud_main", raw, msg));
    Bytes pub = hex(kTest1Public);
    CHECK(ed25519Verify(sig.data(), pub.data(), msg, sizeof(msg)));
    CHECK(Signer().sign(Bytes(msg, msg + sizeof(msg))) == sig);

    /* SIGNATURE_REQUIRED (with WHITELIST): the detached signature decides. */
    PolicySpec spec = section61();
    spec.luaFlags = OL_LUA_POLICY_WHITELIST | OL_LUA_POLICY_SIGNATURE_REQUIRED;
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), ServerPolicyConfig {});
    std::string detail;
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, sig.data(), 0, &detail), OL_OK);
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, nullptr, 0, &detail), OL_ERR_DENIED);
    CHECK(detail.find("rule=SIGNATURE_REQUIRED") != std::string::npos);
    Bytes bad = sig;
    bad[63] ^= 0x80;
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, bad.data(), 0, nullptr), OL_ERR_DENIED);
    /* A signature by another key never counts. */
    Bytes foreign = Signer(kTest2Seed).sign(Bytes(msg, msg + sizeof(msg)));
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, foreign.data(), 0, nullptr), OL_ERR_DENIED);
    /* SIGNATURE_REQUIRED without a key: denied (a restriction applies as sent). */
    spec.key = false;
    PolicySnapshot nokey = snapshotOf(buildPolicy(spec, Signer()), ServerPolicyConfig {});
    CHECK_EQ(checkLuaScript(&nokey, true, "hud_main", kHudSha, sig.data(), 0, nullptr), OL_ERR_DENIED);
}

/* ---- trust computation (section 2.6) ------------------------------------ */

void test_restrictions_apply_unverified() {
    /* Unsigned block: state UNVERIFIED, but WHITELIST and DISABLE still bite. */
    PolicySpec spec = section61();
    spec.extSignature = false;
    spec.flags = 0;
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK_EQ(s.trustFlags, 0u);
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_UNVERIFIED);
    CHECK_EQ(checkLuaScript(&s, true, "other", kHudSha, nullptr, 0, nullptr), OL_ERR_DENIED);
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", kHudSha, nullptr, 0, nullptr), OL_OK);
    spec.luaFlags = OL_LUA_POLICY_DISABLE;
    PolicySnapshot d = snapshotOf(buildPolicy(spec, Signer()), pinned());
    std::string detail;
    CHECK_EQ(checkLuaScript(&d, true, "hud_main", kHudSha, nullptr, 0, &detail), OL_ERR_DENIED);
    CHECK(detail.find("rule=DISABLE") != std::string::npos);
}

void test_legacy_only_is_verified_but_lua_unverified() {
    PolicySpec spec = section61();
    spec.extSignature = false;
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK_EQ(s.trustFlags, OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED);
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_UNVERIFIED); /* the Lua state needs EXT_VERIFIED */
}

void test_bad_ext_signature_clears_verified() {
    PolicySpec spec = section61();
    spec.corruptExtSignature = true;
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK_EQ(s.trustFlags, 0u); /* even though the legacy signature passed */
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_UNVERIFIED);
    /* Signed by another key than SIGNING_KEY: same result. */
    Signer other(kTest2Seed);
    PolicySpec spec2 = section61();
    spec2.extSigner = &other;
    CHECK_EQ(snapshotOf(buildPolicy(spec2, Signer()), pinned()).trustFlags, OL_POLICY_VERIFIED & 0u);
}

void test_fingerprint_mismatch_stops() {
    PolicySpec spec = section61();
    spec.fingerprint = std::string(64, 'b');
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK_EQ(s.trustFlags, 0u);
    CHECK(s.trustNote != nullptr && std::string(s.trustNote) == "fingerprint_mismatch");
    /* Uppercase hex in keyFingerprint is not the canonical text: mismatch. */
    std::string up = kTest1Fingerprint;
    for (char& c : up) c = (char)std::toupper((unsigned char)c);
    spec.fingerprint = up;
    CHECK_EQ(snapshotOf(buildPolicy(spec, Signer()), pinned()).trustFlags, 0u);
}

void test_tampered_body_fails() {
    Bytes body = buildPolicy(section61(), Signer());
    /* A changed script entry is covered by the extension signature only. */
    Bytes t = body;
    t[180] ^= 0x01;
    PolicySnapshot s = snapshotOf(t, pinned());
    CHECK_EQ(s.trustFlags & OL_POLICY_EXT_VERIFIED, 0u);
    CHECK_EQ(s.trustFlags & OL_POLICY_VERIFIED, 0u);
    /* A changed LUA record too. */
    Bytes t2 = body;
    t2[314 + 12 + 38 + 6] ^= 0x10;
    CHECK_EQ(snapshotOf(t2, pinned()).luaState(), OL_LUA_POLICY_UNVERIFIED);
}

/* ---- block parsing (section 2.3) ------------------------------------------ */

void test_block_rejections() {
    const Bytes good = buildPolicy(section61(), Signer());
    auto status = [](const Bytes& b, const char** why) {
        PolicyExtension ext;
        return parsePolicyExtension(b.data(), b.size(), 314, ext, why);
    };
    const char* why = nullptr;
    CHECK(status(good, &why) == PolicyExtStatus::Parsed);
    CHECK(status(Bytes(good.begin(), good.begin() + 314), &why) == PolicyExtStatus::Absent);

    Bytes b = good;
    b[314] = 'X';
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "bad_magic");
    b = good;
    b[318] = 2;
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "bad_version");
    b = good;
    b[320] = 1;
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "reserved_nonzero");
    b = good;
    b.push_back(0); /* trailing byte */
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "length_mismatch");
    b = Bytes(good.begin(), good.begin() + 320);
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "short_block");

    /* Duplicate tag, wrong length, unknown tags skipped, SIGNATURE not last. */
    PolicySpec dup = section61();
    Bytes luaRec(24, 0);
    dup.extra.push_back({OL_NET_POLICY_TLV_LUA, luaRec});
    PolicySnapshot sd = snapshotOf(buildPolicy(dup, Signer()), pinned());
    CHECK(sd.extStatus == PolicyExtStatus::Rejected && std::string(sd.extReason) == "duplicate_tag");
    CHECK_EQ(sd.luaState(), OL_LUA_POLICY_NONE); /* a bad block leaves the v1 policy only */

    PolicySpec len = section61();
    len.extra.push_back({OL_NET_POLICY_TLV_ADMIN_UNLOCK, Bytes(31, 0)});
    CHECK(std::string(snapshotOf(buildPolicy(len, Signer()), pinned()).extReason) == "bad_record_length");

    PolicySpec unk = section61();
    unk.extra.push_back({0x0150, Bytes(5, 7)});
    unk.extra.push_back({0x7777, Bytes()});
    PolicySnapshot su = snapshotOf(buildPolicy(unk, Signer()), pinned());
    CHECK(su.extStatus == PolicyExtStatus::Parsed);
    CHECK_EQ(su.luaState(), OL_LUA_POLICY_TRUSTED);

    PolicySpec dupUnk = section61();
    dupUnk.extra.push_back({0x0150, Bytes(1, 1)});
    dupUnk.extra.push_back({0x0150, Bytes(1, 2)});
    CHECK(snapshotOf(buildPolicy(dupUnk, Signer()), pinned()).extStatus == PolicyExtStatus::Rejected);

    PolicySpec notLast = section61();
    notLast.extSignature = false;
    notLast.extra.push_back({OL_NET_POLICY_TLV_SIGNATURE, Bytes(64, 1)});
    notLast.extra.push_back({0x0150, Bytes(1, 1)});
    CHECK(std::string(snapshotOf(buildPolicy(notLast, Signer()), pinned()).extReason) == "signature_not_last");

    /* A record that overruns recordsLength. */
    b = good;
    olw_write_u32(b.data() + 314 + 12 + 2, 0xFFFFFFF0u);
    CHECK(status(b, &why) == PolicyExtStatus::Rejected && std::string(why) == "truncated_record");

    /* Over 8192 bytes. */
    PolicySpec big = section61();
    big.extSignature = false;
    big.extra.push_back({0x0160, Bytes(8200, 0)});
    CHECK(std::string(snapshotOf(buildPolicy(big, Signer()), pinned()).extReason) == "too_large");
}

/* ---- admin unlock (section 2.6) ------------------------------------------- */

void test_admin_unlock_rules() {
    const uint64_t now = 1700000000;
    PolicySpec spec = section61();
    spec.flags |= OL_POLICY_ADMIN_UNLOCK;
    spec.unlock = true;
    spec.unlockScope = OL_LUA_UNLOCK_LOCAL_SCRIPTS | OL_LUA_UNLOCK_UI_PUSH;
    spec.unlockNotAfter = now + 60;
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK_EQ(s.honouredUnlockScope(now), OL_LUA_UNLOCK_LOCAL_SCRIPTS | OL_LUA_UNLOCK_UI_PUSH);
    CHECK(s.reportedFlags(now) & OL_POLICY_ADMIN_UNLOCK);
    CHECK_EQ(checkLuaScript(&s, true, "anything", kOtherSha, nullptr, now, nullptr), OL_OK);
    CHECK_EQ(checkScriptV1(&s, "anything", kOtherSha, now), OL_OK);
    /* It lapses at notAfter, re-checked at every use. */
    CHECK_EQ(s.honouredUnlockScope(now + 60), 0u);
    CHECK_EQ(s.reportedFlags(now + 60) & OL_POLICY_ADMIN_UNLOCK, 0u);
    CHECK_EQ(checkLuaScript(&s, true, "anything", kOtherSha, nullptr, now + 61, nullptr), OL_ERR_DENIED);
    CHECK_EQ(checkScriptV1(&s, "anything", kOtherSha, now + 61), OL_ERR_DENIED);
    /* Unpinned key: never honoured (a grant needs trust). */
    PolicySnapshot u = snapshotOf(buildPolicy(spec, Signer()), ServerPolicyConfig {});
    CHECK_EQ(u.honouredUnlockScope(now), 0u);
    CHECK_EQ(checkLuaScript(&u, true, "anything", kOtherSha, nullptr, now, nullptr), OL_ERR_DENIED);
    /* The flag alone never unlocks; the record without the flag neither. */
    PolicySpec noRec = spec;
    noRec.unlock = false;
    CHECK_EQ(snapshotOf(buildPolicy(noRec, Signer()), pinned()).honouredUnlockScope(now), 0u);
    PolicySpec noFlag = spec;
    noFlag.flags = OL_POLICY_SIGNED;
    CHECK_EQ(snapshotOf(buildPolicy(noFlag, Signer()), pinned()).honouredUnlockScope(now), 0u);
    /* Scope UI_PUSH only does not unlock local scripts. */
    PolicySpec uiOnly = spec;
    uiOnly.unlockScope = OL_LUA_UNLOCK_UI_PUSH;
    PolicySnapshot ui = snapshotOf(buildPolicy(uiOnly, Signer()), pinned());
    CHECK_EQ(checkLuaScript(&ui, true, "anything", kOtherSha, nullptr, now, nullptr), OL_ERR_DENIED);
    /* An unsigned (extension) policy with the flag and record: not honoured. */
    PolicySpec unsignedSpec = spec;
    unsignedSpec.extSignature = false;
    CHECK_EQ(snapshotOf(buildPolicy(unsignedSpec, Signer()), pinned()).honouredUnlockScope(now), 0u);
}

/* ---- ENDPOINTS (DC-1) ------------------------------------------------------- */

Bytes endpoints(const std::vector<std::pair<std::string, std::string>>& list) {
    Bytes b;
    putU16(b, (uint16_t)list.size());
    for (const auto& [n, u] : list) {
        b.push_back((uint8_t)n.size());
        append(b, bytesOf(n));
        putU16(b, (uint16_t)u.size());
        append(b, bytesOf(u));
    }
    return b;
}

void test_endpoints() {
    std::vector<PolicyEndpoint> out;
    Bytes ok = endpoints({{"chat", "wss://example.invalid/chat"}, {"trade.v2", "wss://h.example.invalid:9443/t?x=1"}});
    CHECK(parseEndpoints(ok.data(), ok.size(), out));
    CHECK_EQ(out.size(), 2u);
    CHECK(out[1].url == "wss://h.example.invalid:9443/t?x=1");
    auto bad = [&](const Bytes& b) {
        std::vector<PolicyEndpoint> o;
        return !parseEndpoints(b.data(), b.size(), o);
    };
    CHECK(bad(endpoints({{"chat", "ws://example.invalid/"}})));
    CHECK(bad(endpoints({{"chat", "https://example.invalid/"}})));
    CHECK(bad(endpoints({{"chat", "wss://user:pw@example.invalid/"}})));
    CHECK(bad(endpoints({{"chat", "wss:///nohost"}})));
    CHECK(bad(endpoints({{"bad name", "wss://example.invalid/"}})));
    CHECK(bad(endpoints({{"a", "wss://x.invalid/"}, {"a", "wss://y.invalid/"}})));
    CHECK(bad(endpoints({})));
    Bytes trailing = ok;
    trailing.push_back(0);
    CHECK(bad(trailing));
    std::vector<std::pair<std::string, std::string>> many;
    for (int i = 0; i < 17; ++i) many.push_back({"e" + std::to_string(i), "wss://x.invalid/"});
    CHECK(bad(endpoints(many)));

    /* In a block: a bad record is ignored, the block stands. */
    PolicySpec spec = section61();
    spec.endpoints = endpoints({{"chat", "ws://example.invalid/"}});
    PolicySnapshot s = snapshotOf(buildPolicy(spec, Signer()), pinned());
    CHECK(s.extStatus == PolicyExtStatus::Parsed);
    CHECK(s.ext.endpointsInvalid);
    CHECK(!s.ext.hasEndpoints);
    CHECK_EQ(s.luaState(), OL_LUA_POLICY_TRUSTED);
}

/* ---- configuration ----------------------------------------------------------- */

void test_config_toml() {
    ServerPolicyConfig c;
    std::string err;
    CHECK(parseServerPolicyConfig("", c, &err));
    CHECK(!c.allowUiPush); /* off by default */
    CHECK(c.trustedKeys.empty());
    CHECK_EQ(clientCapsFor(c), OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA);

    const char* doc = "[server_policy]\nallow_ui_push = true\ntrusted_keys = [\n"
                      "    \"21FE31DFA154A261626BF854046FD2271B7BED4B6ABE45AA58877EF47F9721B9\",\n]\n";
    CHECK(parseServerPolicyConfig(doc, c, &err));
    CHECK(c.allowUiPush);
    CHECK_EQ(c.trustedKeys.size(), 1u);
    CHECK(c.trustedKeys[0] == kTest1Fingerprint);
    CHECK_EQ(clientCapsFor(c), OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA | OL_NET_CLIENT_CAP_UI_PUSH);

    ServerPolicyConfig keep = c;
    CHECK(!parseServerPolicyConfig("[server_policy]\nallow_ui_push = \"yes\"\n", c, &err));
    CHECK(c.allowUiPush == keep.allowUiPush && c.trustedKeys == keep.trustedKeys);
    CHECK(!parseServerPolicyConfig("[server_policy]\ntrusted_keys = [\"abc\"]\n", c, &err));
    CHECK(!parseServerPolicyConfig("[server_policy]\ntrusted_keys = \"x\"\n", c, &err));
    CHECK(!parseServerPolicyConfig("[server_policy\n", c, &err));
    CHECK(!err.empty());
}

/* ---- argument validation ---------------------------------------------------- */

void test_check_arguments() {
    PolicySnapshot s = snapshotOf(buildPolicy(section61(), Signer()), pinned());
    CHECK_EQ(checkLuaScript(&s, true, nullptr, kHudSha, nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", nullptr, nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    CHECK_EQ(checkLuaScript(&s, true, "", kHudSha, nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    std::string upper = kHudSha;
    upper[0] = 'A';
    CHECK_EQ(checkLuaScript(&s, true, "hud_main", "0BBEA37BD61C7F0870D517CC23673DFF8433CB3AB4F90DDA96052CEDE35D18E1", nullptr, 0, nullptr),
             OL_ERR_INVALID_ARG);
    CHECK_EQ(checkLuaScript(&s, true, std::string(64, 'n').c_str(), kHudSha, nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    CHECK_EQ(checkScriptV1(nullptr, "x", kHudSha, 0), OL_OK);
    CHECK_EQ(checkScriptV1(&s, "hud_main", kHudSha, 0), OL_OK);
    CHECK_EQ(checkScriptV1(&s, "x", kHudSha, 0), OL_ERR_DENIED);
}

}

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"sha256_known_answers", test_sha256_known_answers},
        {"rfc8032_vectors", test_rfc8032_vectors},
        {"vector_61_bytes_match_doc", test_vector_61_bytes_match_doc},
        {"vector_61_unpinned_is_verified", test_vector_61_unpinned_is_verified},
        {"vector_61_pinned_is_trusted", test_vector_61_pinned_is_trusted},
        {"vector_63_script_signature", test_vector_63_script_signature},
        {"restrictions_apply_unverified", test_restrictions_apply_unverified},
        {"legacy_only_is_verified_but_lua_unverified", test_legacy_only_is_verified_but_lua_unverified},
        {"bad_ext_signature_clears_verified", test_bad_ext_signature_clears_verified},
        {"fingerprint_mismatch_stops", test_fingerprint_mismatch_stops},
        {"tampered_body_fails", test_tampered_body_fails},
        {"block_rejections", test_block_rejections},
        {"admin_unlock_rules", test_admin_unlock_rules},
        {"endpoints", test_endpoints},
        {"config_toml", test_config_toml},
        {"check_arguments", test_check_arguments},
    };
    return runCases(cases, argc, argv);
}
