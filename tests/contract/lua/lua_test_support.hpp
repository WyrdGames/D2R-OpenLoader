/* SPDX-License-Identifier: MIT
 * Shared helpers of the W2-L7 contract suites (tests/contract/lua/).
 *
 *  - CHECK / CHECK_EQ are always active (never assert): they count every
 *    condition in every build type, -DNDEBUG included.
 *  - The test vectors of docs/design/lua-ui-push.md section 6 are read from the
 *    document itself at run time (OL_LUA_PUSH_DOC), so the suite and the doc can
 *    never disagree silently, and no byte array is embedded here.
 *  - Signing is test-only: the RFC 8032 section 7.1 TEST 1 key is public test
 *    data. The client code under test only ever verifies. */
#pragma once

#include "olw_crypto.h"
#include "olw_net.h"
#include "olw_policy_ext.h"
#include "olw_ui_push.h"
#include "olw_wire.h"

#include <monocypher-ed25519.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace lua_test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void check(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}

#define CHECK(expr) ::lua_test::check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(a, b) ::lua_test::check((a) == (b), #a " == " #b, __FILE__, __LINE__)

struct Case {
    const char* name;
    void (*fn)();
};

/* argv[1] = one case name (CTest runs each alone); no argument = every case. */
template <size_t N>
int runCases(const Case (&cases)[N], int argc, char** argv) {
    int ran = 0;
    for (const Case& c : cases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        c.fn();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "no such case: %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    std::printf("%d case(s), %d check(s), %d failure(s)\n", ran, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

/* ---- bytes ---------------------------------------------------------------- */

using Bytes = std::vector<uint8_t>;

inline Bytes hex(const std::string& h) {
    Bytes out(h.size() / 2);
    if (!openloader::olnet::fromHex(h, out.data(), out.size())) out.clear();
    return out;
}

inline Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }

inline void putU16(Bytes& b, uint16_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
inline void putU32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(v >> (8 * i))); }
inline void putU64(Bytes& b, uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back((uint8_t)(v >> (8 * i))); }
inline void putPadded(Bytes& b, const std::string& s, size_t n) {
    for (size_t i = 0; i < n; ++i) b.push_back(i < s.size() ? (uint8_t)s[i] : 0);
}
inline void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }

inline std::string sha256Hex(const Bytes& b) {
    uint8_t d[32];
    openloader::olnet::sha256(b.data(), b.size(), d);
    return openloader::olnet::toHex(d, 32);
}

/* ---- the design doc's vectors ---------------------------------------------- */

/* Every fenced hex dump ("0000  0200...") of the document, in order. */
inline std::vector<Bytes> docHexBlocks() {
    std::vector<Bytes> blocks;
    std::ifstream f(OL_LUA_PUSH_DOC);
    std::string line;
    Bytes cur;
    bool in = false;
    while (std::getline(f, line)) {
        if (line.rfind("```", 0) == 0) {
            if (in && !cur.empty()) blocks.push_back(cur);
            cur.clear();
            in = !in;
            continue;
        }
        if (!in || line.size() < 7 || line[4] != ' ' || line[5] != ' ') continue;
        Bytes part = hex(line.substr(6));
        if (part.empty()) continue;
        append(cur, part);
    }
    return blocks;
}

/* ---- test-only signer: RFC 8032 section 7.1 TEST 1 ------------------------- */

inline const char* kTest1Seed = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";
inline const char* kTest1Public = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
inline const char* kTest1Fingerprint = "21fe31dfa154a261626bf854046fd2271b7bed4b6abe45aa58877ef47f9721b9";
/* A second, unrelated key (RFC 8032 TEST 2) for "wrong key" cases. */
inline const char* kTest2Seed = "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb";

struct Signer {
    uint8_t secret[64] {};
    uint8_t pub[32] {};
    explicit Signer(const char* seedHex = kTest1Seed) {
        Bytes seed = hex(seedHex);
        crypto_ed25519_key_pair(secret, pub, seed.data()); /* wipes the seed copy */
    }
    Bytes sign(const Bytes& msg) const {
        Bytes sig(64);
        crypto_ed25519_sign(sig.data(), secret, msg.data(), msg.size());
        return sig;
    }
    std::string fingerprint() const {
        uint8_t d[32];
        openloader::olnet::sha256(pub, 32, d);
        return openloader::olnet::toHex(d, 32);
    }
};

/* ---- type 16 builder (docs/design/lua-ui-push.md section 4) --------------- */

struct ScriptSpec {
    uint32_t flags;
    std::string name;
    std::string sha;
};

struct PolicySpec {
    uint32_t flags = OL_POLICY_SIGNED;
    uint64_t caps = OL_POLICY_CAP_UI_UPDATE | OL_POLICY_CAP_LUA;
    uint32_t version = 7;
    uint32_t wireProfile = OL_WIRE_PROFILE_VANILLA;
    std::vector<ScriptSpec> scripts;
    bool legacySignature = true;
    bool key = true;
    std::optional<std::string> fingerprint; /* default: the signer's */
    bool lua = true;
    uint32_t luaFlags = OL_LUA_POLICY_WHITELIST | OL_LUA_POLICY_UI_PUSH;
    uint32_t maxModule = 65536, maxTotal = 262144, budget = 0, memoryKiB = 0;
    bool unlock = false;
    uint32_t unlockScope = 0;
    uint64_t unlockNotAfter = 0;
    std::optional<Bytes> endpoints;
    std::vector<std::pair<uint16_t, Bytes>> extra; /* raw records before SIGNATURE */
    bool block = true;
    bool extSignature = true;
    bool corruptExtSignature = false;
    const Signer* extSigner = nullptr; /* default: the policy's signer */
};

inline ScriptSpec hudMain() {
    return {OL_SCRIPT_HOT_RELOAD | OL_SCRIPT_UI_SANDBOX, "hud_main",
            "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1"};
}
inline const char* kHudSource = "return { title = \"HUD\" }\n";

inline void record(Bytes& b, uint16_t tag, const Bytes& v) {
    putU16(b, tag);
    putU32(b, (uint32_t)v.size());
    append(b, v);
}

inline Bytes buildPolicy(const PolicySpec& s, const Signer& signer) {
    Bytes b;
    putU32(b, s.flags);
    putU64(b, s.caps);
    putU32(b, s.version);
    putU32(b, 0);    /* factsVersion */
    putU32(b, 4096); /* maxFrameSize */
    putU32(b, s.wireProfile);
    putU32(b, (uint32_t)s.scripts.size());
    putU32(b, 0);
    putPadded(b, s.key ? s.fingerprint.value_or(signer.fingerprint()) : std::string(), 72);
    if (s.flags & OL_POLICY_SIGNED) {
        putU16(b, 64);
        if (s.legacySignature) append(b, signer.sign(Bytes(b.begin(), b.begin() + 108)));
        else b.resize(b.size() + 64, 0);
    }
    for (const ScriptSpec& sc : s.scripts) {
        putU32(b, sc.flags);
        putPadded(b, sc.name, 64);
        putPadded(b, sc.sha, 72);
    }
    if (!s.block) return b;
    Bytes recs;
    if (s.key) record(recs, OL_NET_POLICY_TLV_SIGNING_KEY, Bytes(signer.pub, signer.pub + 32));
    if (s.lua) {
        Bytes v;
        putU32(v, s.luaFlags);
        putU32(v, s.maxModule);
        putU32(v, s.maxTotal);
        putU32(v, s.budget);
        putU32(v, s.memoryKiB);
        putU32(v, 0);
        record(recs, OL_NET_POLICY_TLV_LUA, v);
    }
    if (s.unlock) {
        Bytes v;
        putU32(v, s.unlockScope);
        putU32(v, 0);
        putU64(v, s.unlockNotAfter);
        for (int i = 0; i < 16; ++i) v.push_back((uint8_t)(0xA0 + i));
        record(recs, OL_NET_POLICY_TLV_ADMIN_UNLOCK, v);
    }
    if (s.endpoints) record(recs, OL_NET_POLICY_TLV_ENDPOINTS, *s.endpoints);
    for (const auto& [tag, v] : s.extra) record(recs, tag, v);
    const uint32_t recordsLength = (uint32_t)recs.size() + (s.extSignature ? 70u : 0u);
    b.push_back('O'); b.push_back('L'); b.push_back('P'); b.push_back('X');
    putU16(b, 1);
    putU16(b, 0);
    putU32(b, recordsLength);
    append(b, recs);
    if (s.extSignature) {
        Bytes msg = bytesOf(OL_NET_POLICY_SIG_CONTEXT);
        append(msg, b);
        Bytes sig = (s.extSigner ? *s.extSigner : signer).sign(msg);
        if (s.corruptExtSignature) sig[5] ^= 0x01;
        record(b, OL_NET_POLICY_TLV_SIGNATURE, sig);
    }
    return b;
}

/* The section 6.1 policy, built field by field. */
inline PolicySpec section61() {
    PolicySpec s;
    s.scripts = {hudMain()};
    return s;
}

/* ---- type 18 builder ------------------------------------------------------- */

struct PushSpec {
    uint8_t op = OL_NET_UI_OP_MODULE;
    uint16_t flags = 0;
    uint32_t policyVersion = 7;
    uint32_t updateId = 1;
    std::string name = "hud_main";
    Bytes payload = bytesOf(kHudSource);
    bool sign = true;
    const Signer* signer = nullptr;
    std::optional<Bytes> sha; /* default: SHA-256 of payload (zero when empty) */
};

inline Bytes pushHeader(const PushSpec& p, const Signer& signer, uint32_t offset) {
    Bytes h;
    h.push_back('O'); h.push_back('L'); h.push_back('U'); h.push_back('P');
    h.push_back(1);
    h.push_back(p.op);
    putU16(h, p.flags);
    putU32(h, p.policyVersion);
    putU32(h, p.updateId);
    putU32(h, (uint32_t)p.payload.size());
    putU32(h, offset);
    putPadded(h, p.name, 64);
    Bytes sha(32, 0);
    if (p.sha) sha = *p.sha;
    else if (!p.payload.empty()) openloader::olnet::sha256(p.payload.data(), p.payload.size(), sha.data());
    append(h, sha);
    if (p.sign) {
        Bytes msg = bytesOf(OL_NET_UI_PUSH_SIG_CONTEXT);
        msg.push_back(1);
        msg.push_back(p.op);
        putU16(msg, p.flags);
        putU32(msg, p.policyVersion);
        putU32(msg, p.updateId);
        putU32(msg, (uint32_t)p.payload.size());
        putPadded(msg, p.name, 64);
        append(msg, sha);
        append(h, (p.signer ? *p.signer : signer).sign(msg));
    } else {
        h.resize(h.size() + 64, 0);
    }
    return h;
}

/* Fragments of at most `chunk` data bytes each (one fragment when chunk = 0). */
inline std::vector<Bytes> buildPush(const PushSpec& p, const Signer& signer, size_t chunk = 0) {
    std::vector<Bytes> out;
    if (chunk == 0) chunk = OL_NET_UI_PUSH_DATA_MAX;
    size_t off = 0;
    do {
        size_t n = std::min(chunk, p.payload.size() - off);
        Bytes body = pushHeader(p, signer, (uint32_t)off);
        body.insert(body.end(), p.payload.begin() + (ptrdiff_t)off, p.payload.begin() + (ptrdiff_t)(off + n));
        out.push_back(std::move(body));
        off += n;
    } while (off < p.payload.size());
    return out;
}

/* CONSTANTS payload builder. */
struct ConstSpec {
    uint8_t type;
    std::string key;
    Bytes value;
};
inline Bytes buildConstants(const std::vector<ConstSpec>& list) {
    Bytes b;
    putU32(b, (uint32_t)list.size());
    for (const ConstSpec& c : list) {
        b.push_back(c.type);
        b.push_back((uint8_t)c.key.size());
        putU16(b, 0);
        putU32(b, (uint32_t)c.value.size());
        append(b, bytesOf(c.key));
        append(b, c.value);
    }
    return b;
}

/* ---- a JoinSession in the joined state ------------------------------------ */

struct Join {
    openloader::olnet::JoinSession session;
    std::vector<std::string> logs;
    std::vector<ol_event_ui_push> events;
    std::vector<Bytes> payloads;
    uint64_t unixNow = 1700000000;
    uint64_t monoMs = 1000;

    static int32_t OL_CALL setReceiver(ol_net_receive_fn, ol_net_state_fn, void*, void*) noexcept { return OL_OK; }
    static int32_t OL_CALL connect(const char*, uint32_t, uint32_t, void*) noexcept { return OL_OK; }
    static int32_t OL_CALL send(const void*, uint32_t, void*) noexcept { return OL_OK; }
    static int32_t OL_CALL close(void*) noexcept { return OL_OK; }
    static const ol_net_backend* backend() {
        static const ol_net_backend b = [] {
            ol_net_backend x {};
            x.structSize = OL_NET_BACKEND_V1_SIZE;
            x.setReceiver = setReceiver;
            x.connect = connect;
            x.send = send;
            x.close = close;
            return x;
        }();
        return &b;
    }

    explicit Join(bool allowUiPush = true, bool pin = true) {
        session.setNetBackend(backend(), this);
        session.setClocks([this] { return unixNow; }, [this] { return monoMs; });
        session.setLogCallback([this](const std::string& l) { logs.push_back(l); });
        session.setUiPushCallback([this](const ol_event_ui_push& e) {
            events.push_back(e);
            const uint8_t* p = static_cast<const uint8_t*>(e.payload);
            payloads.emplace_back(p, p + e.size);
        });
        configure(allowUiPush, pin);
        accept();
    }

    void configure(bool allowUiPush, bool pin) {
        openloader::olnet::ServerPolicyConfig cfg;
        cfg.allowUiPush = allowUiPush;
        if (pin) cfg.trustedKeys.push_back(kTest1Fingerprint);
        session.setServerPolicyConfig(cfg);
    }

    void accept() {
        ol_direct_join_request r {};
        r.structSize = sizeof(r);
        r.port = 4000;
        r.host = "127.0.0.1";
        r.wireProfile = OL_WIRE_PROFILE_VANILLA;
        session.requestJoin(&r);
        session.onHostState(OL_NET_STATE_CONNECTED, OL_OK);
        deliver(OL_NET_TYPE_ACCEPT, {});
    }

    void deliver(uint8_t type, const Bytes& body) {
        Bytes env(OLW_ENVELOPE_HDR + body.size());
        size_t n = olw_envelope_encode(type, body.empty() ? nullptr : body.data(), (uint16_t)body.size(), env.data(),
                                       env.size());
        env.resize(n);
        session.onEnvelope(env.data(), (uint32_t)env.size());
    }

    void policy(const Bytes& body) { deliver(OL_NET_TYPE_SERVER_POLICY, body); }
    void push(const std::vector<Bytes>& fragments) {
        for (const Bytes& f : fragments) deliver(OL_NET_TYPE_UI_UPDATE, f);
    }

    size_t logsContaining(const std::string& needle) const {
        size_t n = 0;
        for (const auto& l : logs) {
            if (l.find(needle) != std::string::npos) ++n;
        }
        return n;
    }
};

}
