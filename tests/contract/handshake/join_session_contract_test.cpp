/* SPDX-License-Identifier: MIT
 * Contract test: JoinSession (handshake state machine, ServerPolicy, facts,
 * type 7 reassembly, callback re-entrancy), ManifestBuilder and
 * MustMatchRegistry from services/net/.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/net/src \
 *       join_session_contract_test.cpp services/net/src/olw_net.cpp -o join_session_test
 */
#include "olw_net.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

using openloader::olnet::JoinSession;
using openloader::olnet::ManifestBuilder;
using openloader::olnet::MustMatchRegistry;

namespace {

/* ---- Fake host net backend ---------------------------------------------- */

struct FakeHost {
    JoinSession* session = nullptr;
    bool syncConnect = false;   /* report CONNECTED from inside connect() */
    int32_t connectResult = OL_OK;
    int connectCalls = 0;
    int closeCalls = 0;
    std::string lastHost;
    uint32_t lastPort = 0;
    std::vector<std::vector<uint8_t>> sent;
};

int32_t OL_CALL fakeSetReceiver(ol_net_receive_fn, ol_net_state_fn, void*, void*) noexcept { return OL_OK; }

int32_t OL_CALL fakeConnect(const char* host, uint32_t port, uint32_t, void* ud) noexcept {
    auto* h = static_cast<FakeHost*>(ud);
    ++h->connectCalls;
    h->lastHost = host ? host : "";
    h->lastPort = port;
    if (h->connectResult != OL_OK) return h->connectResult;
    if (h->syncConnect && h->session) h->session->onHostState(OL_NET_STATE_CONNECTED, OL_OK);
    return OL_OK;
}

int32_t OL_CALL fakeSend(const void* data, uint32_t size, void* ud) noexcept {
    auto* h = static_cast<FakeHost*>(ud);
    const auto* p = static_cast<const uint8_t*>(data);
    h->sent.emplace_back(p, p + size);
    return OL_OK;
}

int32_t OL_CALL fakeClose(void* ud) noexcept {
    ++static_cast<FakeHost*>(ud)->closeCalls;
    return OL_OK;
}

ol_net_backend makeBackend() {
    ol_net_backend b {};
    b.structSize = OL_NET_BACKEND_V1_SIZE;
    b.setReceiver = fakeSetReceiver;
    b.connect = fakeConnect;
    b.send = fakeSend;
    b.close = fakeClose;
    return b;
}

const ol_net_backend kBackend = makeBackend();

/* ---- Envelope builders -------------------------------------------------- */

std::vector<uint8_t> envelope(uint8_t type, const std::vector<uint8_t>& body) {
    std::vector<uint8_t> out(OLW_ENVELOPE_HDR + body.size());
    size_t n = olw_envelope_encode(type, body.empty() ? nullptr : body.data(), (uint16_t)body.size(), out.data(),
                                   out.size());
    out.resize(n);
    return out;
}

void deliver(JoinSession& s, uint8_t type, const std::vector<uint8_t>& body) {
    auto env = envelope(type, body);
    s.onEnvelope(env.data(), (uint32_t)env.size());
}

std::vector<uint8_t> policyBody(uint32_t flags, uint32_t wireProfile, uint32_t factsVersion = 0,
                                uint32_t scriptCount = 0, uint32_t reserved = 0) {
    olw_server_policy p {};
    p.flags = flags;
    p.capabilities = OL_POLICY_CAP_FACTS;
    p.policyVersion = 3;
    p.factsVersion = factsVersion;
    p.maxFrameSize = 4096;
    p.wireProfile = wireProfile;
    p.scriptCount = scriptCount;
    p.reserved = reserved;
    std::memcpy(p.keyFingerprint, "abcdef", 6);
    std::vector<uint8_t> body(OLW_POLICY_FIXED_SIZE);
    olw_policy_encode(&p, body.data(), body.size());
    return body;
}

void appendScript(std::vector<uint8_t>& body, uint32_t flags, const char* name, const char* sha) {
    size_t pos = body.size();
    body.resize(pos + OLW_POLICY_SCRIPT_ENTRY, 0);
    olw_write_u32(body.data() + pos, flags);
    std::memcpy(body.data() + pos + 4, name, std::strlen(name));
    std::memcpy(body.data() + pos + 68, sha, std::strlen(sha));
}

std::vector<uint8_t> factsBody(uint16_t version, uint32_t serverFrame, const std::vector<olw_fact_record>& recs) {
    std::vector<uint8_t> body(OLW_FACTS_HDR + recs.size() * OLW_FACT_RECORD);
    olw_facts_encode_header(version, serverFrame, (uint16_t)recs.size(), body.data(), body.size());
    for (size_t i = 0; i < recs.size(); ++i) olw_fact_encode(&recs[i], body.data() + OLW_FACTS_HDR + i * OLW_FACT_RECORD);
    return body;
}

std::vector<uint8_t> fragmentBody(uint32_t total, uint32_t offset, const uint8_t* data, uint16_t len) {
    std::vector<uint8_t> body(OLW_FRAGMENT_HDR + len);
    olw_fragment_encode(total, offset, data, len, body.data(), body.size());
    return body;
}

std::vector<uint8_t> sampleManifest(size_t groupCount = 7) {
    ManifestBuilder mb;
    mb.setVersion(1, 2, 3);
    mb.setMod("sample_mod", 42);
    uint8_t env[32];
    std::memset(env, 0xEE, 32);
    mb.setEnvironmentHash(env);
    static const char* names[] = {"contract", "excel_code", "excel_table", "mod",
                                  "setting", "shared_plugin", "memory_patch"};
    for (size_t i = 0; i < groupCount; ++i) {
        uint8_t d[32];
        std::memset(d, (int)(0x10 + i), 32);
        mb.setGroupDigest((uint8_t)(i + 1), names[i], d);
    }
    return mb.build();
}

ol_direct_join_request joinRequest(uint32_t profile = OL_WIRE_PROFILE_ALIGNED_VITALS) {
    ol_direct_join_request r {};
    r.structSize = sizeof(r);
    r.port = 4000;
    r.host = "127.0.0.1";
    r.wireProfile = profile;
    return r;
}

struct Fixture {
    FakeHost host;
    JoinSession session;
    Fixture() {
        host.session = &session;
        session.setNetBackend(&kBackend, &host);
    }
    void toHandshake(uint32_t profile = OL_WIRE_PROFILE_ALIGNED_VITALS) {
        auto r = joinRequest(profile);
        session.requestJoin(&r);
        session.onHostState(OL_NET_STATE_CONNECTED, OL_OK);
    }
    void toInGame(uint32_t profile = OL_WIRE_PROFILE_ALIGNED_VITALS) {
        toHandshake(profile);
        deliver(session, OL_NET_TYPE_ACCEPT, {});
    }
};

/* ---- Handshake flow ----------------------------------------------------- */

void test_join_happy_path() {
    Fixture f;
    auto manifest = sampleManifest();
    f.session.setManifest(manifest);
    std::vector<ol_join_state_t> states;
    uint32_t profileSeen = 0xFFFFFFFFu;
    f.session.setStateCallback([&](ol_join_state_t s, ol_result) { states.push_back(s); });
    f.session.setProfileCallback([&](uint32_t p) { profileSeen = p; });

    auto r = joinRequest();
    f.session.requestJoin(&r);
    CHECK_EQ(f.session.state(), OL_JOIN_CONNECTING);
    CHECK_EQ(f.host.connectCalls, 1);
    CHECK(f.host.lastHost == "127.0.0.1");
    CHECK_EQ(f.host.lastPort, 4000u);

    f.session.onHostState(OL_NET_STATE_CONNECTED, OL_OK);
    CHECK_EQ(f.session.state(), OL_JOIN_HANDSHAKE);

    /* Manifest went out as type 7 fragments; reassembling them gives it back. */
    size_t expectFrags = (manifest.size() + OL_NET_FRAGMENT_DATA_MAX - 1) / OL_NET_FRAGMENT_DATA_MAX;
    CHECK_EQ(f.host.sent.size(), expectFrags);
    std::vector<uint8_t> rebuilt(manifest.size(), 0);
    for (const auto& e : f.host.sent) {
        olw_envelope env {};
        CHECK_EQ(olw_envelope_parse(e.data(), e.size(), &env), OLW_PARSE_OK);
        CHECK_EQ(env.type, OL_NET_TYPE_MANIFEST);
        olw_fragment frag {};
        CHECK_EQ(olw_fragment_parse(env.body, env.bodyLen, &frag), 0);
        CHECK_EQ(frag.total, manifest.size());
        std::memcpy(rebuilt.data() + frag.offset, frag.data, frag.dataLen);
    }
    CHECK(rebuilt == manifest);

    deliver(f.session, OL_NET_TYPE_ACCEPT, {});
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
    CHECK_EQ(f.session.wireProfile(), (uint32_t)OL_WIRE_PROFILE_ALIGNED_VITALS);
    CHECK_EQ(profileSeen, (uint32_t)OL_WIRE_PROFILE_ALIGNED_VITALS);

    ol_handshake_result hr {};
    f.session.getHandshakeResult(&hr);
    CHECK_EQ(hr.outcome, (uint32_t)OL_HANDSHAKE_ACCEPTED);

    std::vector<ol_join_state_t> expect = {OL_JOIN_CONNECTING, OL_JOIN_HANDSHAKE, OL_JOIN_ACCEPTED,
                                           OL_JOIN_ENTERING, OL_JOIN_IN_GAME};
    CHECK(states == expect);

    ol_join_status js {};
    f.session.getJoinStatus(&js);
    CHECK_EQ(js.state, (uint32_t)OL_JOIN_IN_GAME);
    CHECK_EQ(js.port, 4000u);
    CHECK(std::strcmp(js.host, "127.0.0.1") == 0);
}

void test_sync_connect_does_not_deadlock() {
    /* The host reports CONNECTED from inside connect(): no lock may be held. */
    Fixture f;
    f.host.syncConnect = true;
    f.session.setManifest(sampleManifest(1));
    auto r = joinRequest();
    f.session.requestJoin(&r);
    CHECK_EQ(f.session.state(), OL_JOIN_HANDSHAKE);
    CHECK_EQ(f.host.sent.size(), 1u);
}

void test_connect_failure() {
    Fixture f;
    f.host.connectResult = OL_ERR_UNAVAILABLE;
    auto r = joinRequest();
    f.session.requestJoin(&r);
    CHECK_EQ(f.session.state(), OL_JOIN_FAILED);
    ol_join_status js {};
    f.session.getJoinStatus(&js);
    CHECK_EQ(js.lastResult, OL_ERR_UNAVAILABLE);
}

void test_accept_nonempty_body_fails() {
    Fixture f;
    f.toHandshake();
    deliver(f.session, OL_NET_TYPE_ACCEPT, {0x01});
    CHECK_EQ(f.session.state(), OL_JOIN_FAILED);
    CHECK_EQ(f.host.closeCalls, 1);
    ol_handshake_result hr {};
    f.session.getHandshakeResult(&hr);
    CHECK_EQ(hr.outcome, (uint32_t)OL_HANDSHAKE_FAILED);
    CHECK_EQ(f.session.wireProfile(), (uint32_t)OL_WIRE_PROFILE_VANILLA);
}

void test_accept_outside_handshake_dropped() {
    Fixture f;
    auto r = joinRequest();
    f.session.requestJoin(&r); /* CONNECTING, not yet HANDSHAKE */
    deliver(f.session, OL_NET_TYPE_ACCEPT, {});
    CHECK_EQ(f.session.state(), OL_JOIN_CONNECTING);
    CHECK_EQ(f.session.envelopesDropped(), 1u);

    /* A second accept after the first is dropped too. */
    f.session.onHostState(OL_NET_STATE_CONNECTED, OL_OK);
    deliver(f.session, OL_NET_TYPE_ACCEPT, {});
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
    deliver(f.session, OL_NET_TYPE_ACCEPT, {});
    CHECK_EQ(f.session.envelopesDropped(), 2u);
}

void test_refuse() {
    Fixture f;
    f.toHandshake();
    std::vector<uint8_t> body = {OL_NET_REFUSE_MANIFEST_MISMATCH, 8, 2, 2};
    for (char c : std::string("contract")) body.push_back((uint8_t)c);
    for (char c : std::string("aabb")) body.push_back((uint8_t)c);
    deliver(f.session, OL_NET_TYPE_REFUSE, body);
    CHECK_EQ(f.session.state(), OL_JOIN_REFUSED);
    CHECK_EQ(f.host.closeCalls, 1);
    ol_handshake_result hr {};
    f.session.getHandshakeResult(&hr);
    CHECK_EQ(hr.outcome, (uint32_t)OL_HANDSHAKE_REFUSED);
    CHECK_EQ(hr.refuseCode, OL_NET_REFUSE_MANIFEST_MISMATCH);
    CHECK_EQ(hr.group, OL_NET_GROUP_CONTRACT);
    CHECK(std::strcmp(hr.groupName, "contract") == 0);
    CHECK(std::strcmp(hr.expected, "aa") == 0);
    CHECK(std::strcmp(hr.actual, "bb") == 0);
}

void test_closed_during_handshake() {
    Fixture f;
    f.toHandshake();
    f.session.onHostState(OL_NET_STATE_CLOSED, OL_ERR_TIMEOUT);
    CHECK_EQ(f.session.state(), OL_JOIN_CLOSED);
    ol_handshake_result hr {};
    f.session.getHandshakeResult(&hr);
    CHECK_EQ(hr.outcome, (uint32_t)OL_HANDSHAKE_FAILED);
    /* A refusal stays a refusal when the transport closes afterwards. */
    Fixture g;
    g.toHandshake();
    deliver(g.session, OL_NET_TYPE_REFUSE, {0x12, 0, 0, 0});
    g.session.onHostState(OL_NET_STATE_CLOSED, OL_OK);
    CHECK_EQ(g.session.state(), OL_JOIN_REFUSED);
}

void test_leave_closes_backend() {
    Fixture f;
    f.toInGame();
    f.session.leave();
    CHECK_EQ(f.session.state(), OL_JOIN_CLOSED);
    CHECK_EQ(f.host.closeCalls, 1);
    f.session.leave(); /* no-op once closed */
    CHECK_EQ(f.host.closeCalls, 1);
    /* Rejoin is allowed and resets state. */
    f.toHandshake(OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(f.session.state(), OL_JOIN_HANDSHAKE);
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.flags, 0u);
}

void test_malformed_envelope_counted() {
    Fixture f;
    f.toInGame();
    auto env = envelope(OL_NET_TYPE_ACCEPT, {});
    env.push_back(0); /* trailing byte */
    f.session.onEnvelope(env.data(), (uint32_t)env.size());
    CHECK_EQ(f.session.envelopesDropped(), 1u);
    f.session.onEnvelope(nullptr, 0);
    CHECK_EQ(f.session.envelopesDropped(), 2u);
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
}

/* ---- ServerPolicy -------------------------------------------------------- */

void test_policy_before_accept_rejected() {
    Fixture f;
    f.toHandshake();
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_VANILLA, 1));
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.flags & OL_POLICY_PRESENT, 0u);
    CHECK_EQ(f.session.envelopesDropped(), 1u);
    CHECK_EQ(f.session.state(), OL_JOIN_HANDSHAKE);
    ol_facts_status fs {};
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.version, 0u);
}

void test_policy_strips_client_only_flags() {
    const uint32_t forged = OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED | OL_POLICY_ADMIN_UNLOCK;
    {
        Fixture f;
        f.toInGame();
        deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(forged, OL_WIRE_PROFILE_ALIGNED_VITALS));
        ol_server_policy p {};
        f.session.getServerPolicy(&p);
        CHECK_EQ(p.flags, OL_POLICY_PRESENT);
        CHECK_EQ(p.flags & forged, 0u);
    }
    {
        /* Signed (empty signature) plus forged bits: only SIGNED survives. */
        Fixture f;
        f.toInGame();
        auto body = policyBody(forged | OL_POLICY_SIGNED | 0xFFFFFF00u, OL_WIRE_PROFILE_ALIGNED_VITALS);
        body.push_back(0);
        body.push_back(0); /* sigLen = 0 */
        ol_server_policy seen {};
        f.session.setPolicyCallback([&](const ol_server_policy& p) { seen = p; });
        deliver(f.session, OL_NET_TYPE_SERVER_POLICY, body);
        ol_server_policy p {};
        f.session.getServerPolicy(&p);
        CHECK_EQ(p.flags, OL_POLICY_PRESENT | OL_POLICY_SIGNED);
        CHECK_EQ(seen.flags, OL_POLICY_PRESENT | OL_POLICY_SIGNED);
    }
}

void test_policy_reserved_nonzero_rejected() {
    Fixture f;
    f.toInGame();
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 1, 0, 7));
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.flags, 0u);
    CHECK_EQ(f.session.envelopesDropped(), 1u);
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
}

void test_policy_profile_mismatch_disconnects() {
    Fixture f;
    f.toInGame(OL_WIRE_PROFILE_ALIGNED_VITALS);
    std::vector<ol_join_state_t> states;
    f.session.setStateCallback([&](ol_join_state_t s, ol_result) { states.push_back(s); });
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_VANILLA));
    CHECK_EQ(f.session.state(), OL_JOIN_FAILED);
    CHECK_EQ(f.host.closeCalls, 1);
    CHECK_EQ(states.size(), 1u);
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.flags, 0u);
}

void test_policy_facts_version_full_width() {
    Fixture f;
    f.toInGame();
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 0x10001u));
    ol_facts_status fs {};
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.version, 0x10001u);
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.factsVersion, 0x10001u);
    /* A version-1 frame would match a 16-bit truncation; it must be rejected. */
    olw_fact_record rec {1, 0, 7, 9, 0, 100, 5};
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 10, {rec}));
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.framesAccepted, 0u);
    CHECK_EQ(fs.framesRejected, 1u);
}

void test_policy_scripts() {
    Fixture f;
    f.toInGame();
    auto body = policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 0, 2);
    appendScript(body, OL_SCRIPT_HOT_RELOAD, "ui.main", "00ff");
    appendScript(body, OL_SCRIPT_UI_SANDBOX, "ui.hud", "11ee");
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, body);
    uint32_t count = 0;
    CHECK_EQ(f.session.enumPolicyScripts(nullptr, 0, &count), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(count, 2u);
    ol_policy_script s[2] {};
    CHECK_EQ(f.session.enumPolicyScripts(s, 2, &count), OL_OK);
    CHECK(std::strcmp(s[0].name, "ui.main") == 0);
    CHECK(std::strcmp(s[1].sha256, "11ee") == 0);
    CHECK_EQ(s[1].flags, OL_SCRIPT_UI_SANDBOX);
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.scriptCount, 2u);
}

void test_policy_script_count_out_of_bounds() {
    Fixture f;
    f.toInGame();
    auto body = policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 0, 3);
    appendScript(body, 0, "a", "b"); /* only one of three present */
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, body);
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 0, 0xFFFFFFFFu));
    /* Signature length past the end of the body. */
    auto signedBody = policyBody(OL_POLICY_SIGNED, OL_WIRE_PROFILE_ALIGNED_VITALS);
    signedBody.push_back(0xFF);
    signedBody.push_back(0x00);
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, signedBody);
    ol_server_policy p {};
    f.session.getServerPolicy(&p);
    CHECK_EQ(p.flags, 0u);
    CHECK_EQ(f.session.envelopesDropped(), 3u);
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
}

/* ---- Facts --------------------------------------------------------------- */

void test_facts_applied() {
    Fixture f;
    f.toInGame();
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 1));
    std::vector<ol_fact> facts;
    int frames = 0;
    f.session.setFactCallback([&](const ol_fact& fa) { facts.push_back(fa); });
    f.session.setFactsFrameCallback([&](const uint8_t*, uint16_t len) {
        ++frames;
        CHECK_EQ(len, OLW_FACTS_HDR + 2 * OLW_FACT_RECORD);
    });
    olw_fact_record a {OL_FACT_STATE_END, 1, 100, 55, 0, 900, 40};
    olw_fact_record b {OL_FACT_DEATH, 1, 100, 0, 2, 77, 41};
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 1234, {a, b}));
    CHECK_EQ(frames, 1);
    CHECK_EQ(facts.size(), 2u);
    if (facts.size() == 2) {
        CHECK_EQ(facts[0].kind, (uint32_t)OL_FACT_STATE_END);
        CHECK_EQ(facts[0].key, 55u);
        CHECK_EQ(facts[0].value, 900);
        CHECK_EQ(facts[1].kind, (uint32_t)OL_FACT_DEATH);
        CHECK_EQ(facts[1].layer, 2u);
    }
    ol_facts_status fs {};
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.framesAccepted, 1u);
    CHECK_EQ(fs.lastFrame, 1234u);
    CHECK_EQ(fs.flags, OL_FACTS_ACTIVE);
}

void test_facts_invalid_dropped_before_callbacks() {
    Fixture f;
    f.toInGame();
    int calls = 0;
    f.session.setFactCallback([&](const ol_fact&) { ++calls; });
    f.session.setFactsFrameCallback([&](const uint8_t*, uint16_t) { ++calls; });
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};

    /* No policy yet: dropped and counted. */
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 1, {good}));
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 1));
    /* Bad kind, bad unit type, wrong version, short frame. */
    olw_fact_record badKind {9, 1, 1, 2, 0, 3, 4};
    olw_fact_record badUnit {OL_FACT_STAT, 99, 1, 2, 0, 3, 4};
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 2, {good, badKind}));
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 3, {badUnit}));
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(2, 4, {good}));
    deliver(f.session, OL_NET_TYPE_FACTS, {0x01, 0x00});
    auto truncated = factsBody(1, 5, {good});
    truncated.resize(truncated.size() - 1);
    deliver(f.session, OL_NET_TYPE_FACTS, truncated);

    CHECK_EQ(calls, 0);
    ol_facts_status fs {};
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.framesRejected, 6u);
    CHECK_EQ(fs.framesAccepted, 0u);
    CHECK_EQ(f.session.state(), OL_JOIN_IN_GAME);
}

void test_facts_outside_in_game_counted() {
    Fixture f;
    f.toHandshake();
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 1, {good}));
    ol_facts_status fs {};
    f.session.getFactsStatus(&fs);
    CHECK_EQ(fs.framesRejected, 1u);
}

/* ---- Type 7 reassembly ------------------------------------------------- */

void test_fragment_reassembly_dispatch() {
    Fixture f;
    f.toHandshake();
    auto manifest = sampleManifest();
    std::vector<std::vector<uint8_t>> got;
    f.session.setManifestCallback([&](const uint8_t* d, uint32_t n) { got.emplace_back(d, d + n); });

    uint32_t total = (uint32_t)manifest.size();
    std::vector<std::vector<uint8_t>> frags;
    for (uint32_t off = 0; off < total; off += OL_NET_FRAGMENT_DATA_MAX) {
        uint16_t len = (uint16_t)std::min<uint32_t>(OL_NET_FRAGMENT_DATA_MAX, total - off);
        frags.push_back(fragmentBody(total, off, manifest.data() + off, len));
    }
    CHECK(frags.size() >= 2);
    /* Deliver in reverse, with a duplicate of the last fragment first. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, frags.back());
    deliver(f.session, OL_NET_TYPE_MANIFEST, frags.back());
    for (size_t i = frags.size() - 1; i-- > 0;) {
        CHECK(got.empty());
        deliver(f.session, OL_NET_TYPE_MANIFEST, frags[i]);
    }
    CHECK_EQ(got.size(), 1u);
    if (!got.empty()) CHECK(got[0] == manifest);
    CHECK_EQ(f.session.fragmentsDiscarded(), 1u);
    CHECK_EQ(f.session.manifestsReceived(), 1u);

    /* A late duplicate after completion starts a fresh (incomplete) buffer
     * and never dispatches twice. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, frags[0]);
    CHECK_EQ(got.size(), 1u);
}

void test_fragment_discards() {
    Fixture f;
    f.toHandshake();
    auto manifest = sampleManifest();
    uint32_t total = (uint32_t)manifest.size();
    int dispatched = 0;
    f.session.setManifestCallback([&](const uint8_t*, uint32_t) { ++dispatched; });

    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(total, 0, manifest.data(), 100));
    /* Overlapping range. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(total, 50, manifest.data() + 50, 100));
    /* Different total while one is in progress. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(total + 1, 100, manifest.data() + 100, 10));
    /* Offset wraparound: 0xFFFFFFF0 + 32 wraps to 16. */
    std::vector<uint8_t> junk(32, 0x41);
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(256, 0xFFFFFFF0u, junk.data(), 32));
    /* Total over the manifest maximum. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(D2EM_MAX + 1, 0, junk.data(), 32));
    /* Empty data. */
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(total, 100, nullptr, 0));
    CHECK_EQ(f.session.fragmentsDiscarded(), 5u);
    CHECK_EQ(dispatched, 0);

    /* The rest still completes the original manifest. */
    for (uint32_t off = 100; off < total; off += 200) {
        uint16_t len = (uint16_t)std::min<uint32_t>(200, total - off);
        deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(total, off, manifest.data() + off, len));
    }
    CHECK_EQ(dispatched, 1);
}

void test_fragment_invalid_manifest_rejected() {
    Fixture f;
    f.toHandshake();
    int dispatched = 0;
    f.session.setManifestCallback([&](const uint8_t*, uint32_t) { ++dispatched; });
    std::vector<uint8_t> bad(32, 0);
    std::memcpy(bad.data(), "D2EM", 4);
    olw_write_u16(bad.data() + 4, D2EM_VERSION);
    olw_write_u32(bad.data() + 6, 0xFFFFFFF8u);
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody(32, 0, bad.data(), 32));
    CHECK_EQ(dispatched, 0);
    CHECK_EQ(f.session.manifestsRejected(), 1u);
}

void test_fragment_outside_connection_dropped() {
    Fixture f;
    auto manifest = sampleManifest(1);
    deliver(f.session, OL_NET_TYPE_MANIFEST,
            fragmentBody((uint32_t)manifest.size(), 0, manifest.data(), (uint16_t)manifest.size()));
    CHECK_EQ(f.session.manifestsReceived(), 0u);
    CHECK_EQ(f.session.envelopesDropped(), 1u);
}

/* ---- Callback re-entrancy ---------------------------------------------- */

void test_callbacks_may_call_getters() {
    Fixture f;
    f.session.setManifest(sampleManifest(2));
    int stateCalls = 0, policyCalls = 0, factCalls = 0, profileCalls = 0, manifestCalls = 0;
    f.session.setStateCallback([&](ol_join_state_t s, ol_result) {
        ol_join_status js {};
        f.session.getJoinStatus(&js);
        CHECK(js.state >= (uint32_t)s); /* notifications run after unlock: state may have advanced */
        ol_handshake_result hr {};
        f.session.getHandshakeResult(&hr);
        ++stateCalls;
    });
    f.session.setProfileCallback([&](uint32_t p) {
        CHECK_EQ(f.session.wireProfile(), p);
        ol_join_status js {};
        f.session.getJoinStatus(&js);
        ++profileCalls;
    });
    f.session.setPolicyCallback([&](const ol_server_policy& p) {
        ol_server_policy q {};
        f.session.getServerPolicy(&q);
        CHECK_EQ(q.flags, p.flags);
        uint32_t n = 0;
        f.session.enumPolicyScripts(nullptr, 0, &n);
        ++policyCalls;
    });
    f.session.setFactCallback([&](const ol_fact&) {
        ol_facts_status fs {};
        f.session.getFactsStatus(&fs);
        ol_join_status js {};
        f.session.getJoinStatus(&js);
        ++factCalls;
    });
    f.session.setFactsFrameCallback([&](const uint8_t*, uint16_t) {
        ol_facts_status fs {};
        f.session.getFactsStatus(&fs);
    });
    f.session.setManifestCallback([&](const uint8_t*, uint32_t) {
        CHECK(f.session.manifestsReceived() >= 1u);
        ++manifestCalls;
    });

    f.host.syncConnect = true;
    auto r = joinRequest();
    f.session.requestJoin(&r);
    deliver(f.session, OL_NET_TYPE_ACCEPT, {});
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS, 1));
    olw_fact_record rec {OL_FACT_HIT, 1, 5, 6, 0, 7, 8};
    deliver(f.session, OL_NET_TYPE_FACTS, factsBody(1, 9, {rec}));
    auto m = sampleManifest(1);
    deliver(f.session, OL_NET_TYPE_MANIFEST, fragmentBody((uint32_t)m.size(), 0, m.data(), (uint16_t)m.size()));

    CHECK_EQ(stateCalls, 5);
    CHECK_EQ(profileCalls, 1);
    CHECK_EQ(policyCalls, 1);
    CHECK_EQ(factCalls, 1);
    CHECK_EQ(manifestCalls, 1);
}

void test_callback_may_leave() {
    /* A callback that ends the join re-enters a mutating entry point. */
    Fixture f;
    f.toInGame();
    f.session.setPolicyCallback([&](const ol_server_policy&) { f.session.leave(); });
    deliver(f.session, OL_NET_TYPE_SERVER_POLICY, policyBody(0, OL_WIRE_PROFILE_ALIGNED_VITALS));
    CHECK_EQ(f.session.state(), OL_JOIN_CLOSED);
    CHECK_EQ(f.host.closeCalls, 1);
}

/* ---- ManifestBuilder ---------------------------------------------------- */

void test_manifest_builder_layout() {
    auto m = sampleManifest();
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_OK);
    d2em_tlv tlvs[8];
    int n = d2em_iter_tlvs(m.data(), m.size(), tlvs, 8);
    CHECK_EQ(n, 4);
    if (n != 4) return;
    CHECK_EQ(tlvs[0].tag, D2EM_TAG_VERSION);
    CHECK_EQ(tlvs[0].length, 12u);
    CHECK_EQ(olw_read_u32(tlvs[0].value), 1u);
    CHECK_EQ(olw_read_u32(tlvs[0].value + 8), 3u);
    CHECK_EQ(tlvs[1].tag, D2EM_TAG_MOD);
    CHECK(std::strcmp((const char*)tlvs[1].value, "sample_mod") == 0);
    CHECK_EQ(olw_read_u32(tlvs[1].value + 11), 42u);
    CHECK_EQ(tlvs[2].tag, D2EM_TAG_ENV);
    CHECK_EQ(tlvs[2].value[0], 0xEEu);
    CHECK_EQ(tlvs[3].tag, D2EM_TAG_GROUPS);
    d2em_group groups[8];
    int g = d2em_iter_groups(tlvs[3].value, tlvs[3].length, groups, 8);
    CHECK_EQ(g, 7);
    if (g == 7) {
        CHECK_EQ(groups[0].groupId, D2EM_GROUP_CONTRACT);
        CHECK_EQ(groups[0].nameLen, 8u);
        CHECK(std::memcmp(groups[0].name, "contract", 8) == 0);
        CHECK_EQ(groups[6].digest[31], 0x16u);
    }
}

void test_manifest_builder_minimal_and_replace() {
    ManifestBuilder mb;
    auto m0 = mb.build();
    CHECK_EQ(d2em_iter_tlvs(m0.data(), m0.size(), nullptr, 0), 1); /* VERSION only */

    uint8_t d1[32], d2[32];
    std::memset(d1, 1, 32);
    std::memset(d2, 2, 32);
    mb.setGroupDigest(1, "contract", d1);
    mb.setGroupDigest(1, "contract", d2); /* replaces, no duplicate */
    mb.setGroupDigest(2, nullptr, d1);    /* ignored */
    std::string longName(100, 'x');
    mb.setGroupDigest(3, longName.c_str(), d1); /* name clamped to 63 */
    auto m = mb.build();
    d2em_tlv tlvs[4];
    int n = d2em_iter_tlvs(m.data(), m.size(), tlvs, 4);
    CHECK_EQ(n, 2);
    if (n != 2) return;
    d2em_group groups[4];
    int g = d2em_iter_groups(tlvs[1].value, tlvs[1].length, groups, 4);
    CHECK_EQ(g, 2);
    if (g == 2) {
        CHECK_EQ(groups[0].digest[0], 2u);
        CHECK_EQ(groups[1].groupId, 3u);
        CHECK_EQ(groups[1].nameLen, 63u);
    }
}

/* ---- MustMatchRegistry -------------------------------------------------- */

void test_must_match_registry() {
    MustMatchRegistry reg;
    CHECK_EQ(reg.declare("loader", "net.tick_rate"), OL_OK);
    CHECK_EQ(reg.declare("plug.a", "difficulty.scale"), OL_OK);
    CHECK_EQ(reg.declare("loader", "net.tick_rate"), OL_ERR_CONFLICT);
    CHECK_EQ(reg.declare(nullptr, "x"), OL_ERR_INVALID_ARG);
    CHECK_EQ(reg.declare("x", nullptr), OL_ERR_INVALID_ARG);
    CHECK_EQ(reg.declare("", "x"), OL_ERR_INVALID_ARG);
    std::string longKey(200, 'k');
    CHECK_EQ(reg.declare("loader", longKey.c_str()), OL_ERR_INVALID_ARG);

    uint32_t count = 0;
    CHECK_EQ(reg.enumerate(nullptr, 0, &count), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(count, 2u);
    CHECK_EQ(reg.enumerate(nullptr, 1, &count), OL_ERR_INVALID_ARG);
    CHECK_EQ(reg.enumerate(nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    ol_must_match one[1] {};
    CHECK_EQ(reg.enumerate(one, 1, &count), OL_ERR_BUFFER_TOO_SMALL);
    CHECK(std::strcmp(one[0].owner, "loader") == 0);
    ol_must_match all[2] {};
    CHECK_EQ(reg.enumerate(all, 2, &count), OL_OK);
    CHECK_EQ(all[1].structSize, sizeof(ol_must_match));
    CHECK(std::strcmp(all[1].owner, "plug.a") == 0);
    CHECK(std::strcmp(all[1].key, "difficulty.scale") == 0);

    CHECK(!reg.frozen());
    reg.freeze();
    CHECK(reg.frozen());
    CHECK_EQ(reg.declare("loader", "late.key"), OL_ERR_WRONG_PHASE);
    CHECK_EQ(reg.enumerate(all, 2, &count), OL_OK);
    CHECK_EQ(count, 2u);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"join_happy_path", test_join_happy_path},
        {"sync_connect_does_not_deadlock", test_sync_connect_does_not_deadlock},
        {"connect_failure", test_connect_failure},
        {"accept_nonempty_body_fails", test_accept_nonempty_body_fails},
        {"accept_outside_handshake_dropped", test_accept_outside_handshake_dropped},
        {"refuse", test_refuse},
        {"closed_during_handshake", test_closed_during_handshake},
        {"leave_closes_backend", test_leave_closes_backend},
        {"malformed_envelope_counted", test_malformed_envelope_counted},
        {"policy_before_accept_rejected", test_policy_before_accept_rejected},
        {"policy_strips_client_only_flags", test_policy_strips_client_only_flags},
        {"policy_reserved_nonzero_rejected", test_policy_reserved_nonzero_rejected},
        {"policy_profile_mismatch_disconnects", test_policy_profile_mismatch_disconnects},
        {"policy_facts_version_full_width", test_policy_facts_version_full_width},
        {"policy_scripts", test_policy_scripts},
        {"policy_script_count_out_of_bounds", test_policy_script_count_out_of_bounds},
        {"facts_applied", test_facts_applied},
        {"facts_invalid_dropped_before_callbacks", test_facts_invalid_dropped_before_callbacks},
        {"facts_outside_in_game_counted", test_facts_outside_in_game_counted},
        {"fragment_reassembly_dispatch", test_fragment_reassembly_dispatch},
        {"fragment_discards", test_fragment_discards},
        {"fragment_invalid_manifest_rejected", test_fragment_invalid_manifest_rejected},
        {"fragment_outside_connection_dropped", test_fragment_outside_connection_dropped},
        {"callbacks_may_call_getters", test_callbacks_may_call_getters},
        {"callback_may_leave", test_callback_may_leave},
        {"manifest_builder_layout", test_manifest_builder_layout},
        {"manifest_builder_minimal_and_replace", test_manifest_builder_minimal_and_replace},
        {"must_match_registry", test_must_match_registry},
    };

    int ran = 0;
    for (auto& t : tests) {
        if (filter && std::strcmp(filter, t.name) != 0) continue;
        std::printf("  %s ... ", t.name);
        int before = g_failures;
        t.fn();
        ++ran;
        std::printf("%s\n", g_failures == before ? "ok" : "FAILED");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "\n%d check(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("\nAll %d join session contract tests passed.\n", ran);
    return 0;
}
