/* SPDX-License-Identifier: MIT
 * X6 Gameplay conformance: emitter <-> receiver round trips. server_ref's
 * d2rgs ServerSession talks to the client core's JoinSession
 * (services/net/) frame by frame, and the declared facts server_ref emits
 * from a running game land in the client's ReplicationService
 * (services/replication/) and its fact events. */
#include "harness.h"

#include "olw_net.h"

#include <openloader/replication/replication_service.h>
#include <openloader/server_ref/d2rgs.h>

#include <deque>
#include <utility>

using namespace conformance;
using namespace openloader::server_ref;
using namespace openloader::server_ref::d2rgs;
using openloader::olnet::JoinSession;
using openloader::olnet::ManifestBuilder;
using openloader::replication::ReplicationService;

namespace {

/* ---- A loopback between one JoinSession and one ServerSession -------------- */

struct Loop;

int32_t OL_CALL hostSetReceiver(ol_net_receive_fn, ol_net_state_fn, void*, void*) noexcept { return OL_OK; }
int32_t OL_CALL hostConnect(const char*, uint32_t, uint32_t, void*) noexcept { return OL_OK; }
int32_t OL_CALL hostSend(const void* data, uint32_t size, void* ud) noexcept;
int32_t OL_CALL hostClose(void*) noexcept { return OL_OK; }

ol_net_backend makeBackend() {
    ol_net_backend b {};
    b.structSize = OL_NET_BACKEND_V1_SIZE;
    b.setReceiver = hostSetReceiver;
    b.connect = hostConnect;
    b.send = hostSend;
    b.close = hostClose;
    return b;
}

const ol_net_backend kBackend = makeBackend();

/* Frames queue in both directions and are pumped explicitly, so neither
 * side is ever re-entered from inside its own call. */
struct Loop {
    JoinSession client;
    std::unique_ptr<ServerSession> server;
    std::deque<Bytes> toServer;
    std::deque<Bytes> toClient;
    std::vector<uint8_t> clientTypesSeen;

    explicit Loop(SessionConfig config) {
        server = std::make_unique<ServerSession>(std::move(config), [this](const Bytes& f) { toClient.push_back(f); });
        client.setNetBackend(&kBackend, this);
    }

    void pump() {
        while (!toServer.empty() || !toClient.empty()) {
            while (!toServer.empty()) {
                Bytes f = std::move(toServer.front());
                toServer.pop_front();
                server->onFrame(f.data(), f.size());
            }
            while (!toClient.empty()) {
                Bytes f = std::move(toClient.front());
                toClient.pop_front();
                clientTypesSeen.push_back(f[8]);
                client.onEnvelope(f.data(), (uint32_t)f.size());
            }
        }
    }

    void join(uint32_t profile) {
        ol_direct_join_request r {};
        r.structSize = sizeof(r);
        r.port = 4000;
        r.host = "127.0.0.1";
        r.wireProfile = profile;
        client.requestJoin(&r);
        client.onHostState(OL_NET_STATE_CONNECTED, OL_OK);
        pump();
    }
};

int32_t OL_CALL hostSend(const void* data, uint32_t size, void* ud) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    static_cast<Loop*>(ud)->toServer.emplace_back(p, p + size);
    return OL_OK;
}

/* The client's manifest as the client core builds it: the CONTRACT digest
 * of the offered profile and six environment groups. */
std::vector<uint8_t> clientManifest(uint32_t profile, const char* modDigestSeed = "mod") {
    ManifestBuilder mb;
    mb.setVersion(1, 0, 0);
    mb.setMod("conf_mod", 1);
    auto contract = contractDigest((uint8_t)profile);
    mb.setGroupDigest(OL_NET_GROUP_CONTRACT, "contract", contract.data());
    auto mod = crypto::sha256(modDigestSeed, std::strlen(modDigestSeed));
    mb.setGroupDigest(OL_NET_GROUP_MOD, "mod", mod.data());
    uint8_t env[32] = {};
    mb.setEnvironmentHash(env);
    return mb.build();
}

crypto::SecretSeed seed() {
    crypto::SecretSeed s {};
    for (size_t i = 0; i < s.size(); ++i) s[i] = (uint8_t)(i * 7 + 1);
    return s;
}

SessionConfig serverConfig(uint32_t profile, uint32_t factsVersion) {
    SessionConfig c;
    c.expected[OL_NET_GROUP_CONTRACT] = {"contract", contractDigest((uint8_t)profile)};
    c.expected[OL_NET_GROUP_MOD] = {"mod", crypto::sha256("mod", 3)};
    PolicyConfig p;
    p.flags = OL_POLICY_SIGNED;
    p.capabilities = OL_POLICY_CAP_FACTS | OL_POLICY_CAP_UI_UPDATE;
    p.policyVersion = 4;
    p.factsVersion = factsVersion;
    p.wireProfile = profile;
    p.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "hud_main", std::string(64, 'a')});
    p.scripts.push_back({OL_SCRIPT_HOT_RELOAD, "tools", std::string(64, 'b')});
    p.extension = true;
    LuaPolicy lua;
    lua.flags = OL_LUA_POLICY_UI_PUSH;
    p.lua = lua;
    p.endpoints.push_back({"chat", "wss://chat.example.invalid/ws"});
    c.policy = p;
    c.signingSeed = seed();
    return c;
}

/* ---- Handshake ----------------------------------------------------------------- */

void test_join_accept_and_policy() {
    for (uint32_t profile : {(uint32_t)OL_WIRE_PROFILE_VANILLA, (uint32_t)OL_WIRE_PROFILE_ALIGNED_VITALS}) {
        Loop loop(serverConfig(profile, 1));
        std::vector<ol_join_state_t> states;
        loop.client.setStateCallback([&](ol_join_state_t s, ol_result) { states.push_back(s); });
        loop.client.setManifest(clientManifest(profile));
        loop.join(profile);
        CHECK(loop.server->state() == SessionState::Joined);
        CHECK_EQ(loop.client.state(), OL_JOIN_IN_GAME);
        CHECK_EQ(loop.client.wireProfile(), profile);
        CHECK(loop.server->manifest().hasMod && loop.server->manifest().modName == "conf_mod");
        CHECK(!loop.server->manifest().clientCaps.has_value()); /* a Wave 1 client sends none */
        ol_server_policy p {};
        p.structSize = sizeof(p);
        loop.client.getServerPolicy(&p);
        CHECK((p.flags & OL_POLICY_PRESENT) != 0);
        CHECK((p.flags & OL_POLICY_SIGNED) != 0);
        CHECK_EQ(p.policyVersion, 4u);
        CHECK_EQ(p.factsVersion, 1u);
        CHECK_EQ(p.wireProfile, profile);
        CHECK_EQ(p.scriptCount, 2u);
        crypto::SigningKey key(seed());
        CHECK(std::string(p.keyFingerprint) == key.fingerprint());
        ol_policy_script scripts[4] {};
        scripts[0].structSize = sizeof(ol_policy_script);
        uint32_t n = 0;
        CHECK_EQ(loop.client.enumPolicyScripts(scripts, 4, &n), OL_OK);
        CHECK(n == 2 && std::string(scripts[0].name) == "hud_main" && scripts[1].flags == OL_SCRIPT_HOT_RELOAD);
        CHECK_EQ(loop.client.envelopesDropped(), 0u);
    }
}

void test_join_refused_contract() {
    Loop loop(serverConfig(OL_WIRE_PROFILE_VANILLA, 1));
    loop.client.setManifest(clientManifest(OL_WIRE_PROFILE_ALIGNED_VITALS));
    loop.join(OL_WIRE_PROFILE_ALIGNED_VITALS);
    CHECK(loop.server->state() == SessionState::Refused);
    CHECK_EQ(loop.client.state(), OL_JOIN_REFUSED);
    ol_handshake_result hr {};
    hr.structSize = sizeof(hr);
    loop.client.getHandshakeResult(&hr);
    CHECK_EQ(hr.refuseCode, OL_NET_REFUSE_MANIFEST_MISMATCH);
    CHECK(std::string(hr.groupName) == "contract");
    auto want = contractDigest(OL_WIRE_PROFILE_VANILLA);
    CHECK(std::string(hr.expected) == crypto::toHex(want.data(), 32).substr(0, 63));
}

void test_join_refused_mod() {
    Loop loop(serverConfig(OL_WIRE_PROFILE_VANILLA, 1));
    loop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA, "another mod"));
    loop.join(OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(loop.client.state(), OL_JOIN_REFUSED);
    ol_handshake_result hr {};
    hr.structSize = sizeof(hr);
    loop.client.getHandshakeResult(&hr);
    CHECK(std::string(hr.groupName) == "mod");
}

void test_v1_1_frames_never_end_a_wave1_join() {
    /* A Wave 1 client ignores the policy extension block and drops type 18
     * without ending the join. The server does not even send type 18 to a
     * client that did not advertise UI_PUSH. */
    Loop loop(serverConfig(OL_WIRE_PROFILE_VANILLA, 1));
    loop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    loop.join(OL_WIRE_PROFILE_VANILLA);
    UiUpdate u;
    u.name = "hud_main";
    u.payload = {'r', 'e', 't', 'u', 'r', 'n'};
    CHECK_EQ(loop.server->pushUi(u), OL_ERR_DENIED);
    /* forced onto the wire anyway */
    std::vector<Bytes> bodies;
    crypto::SigningKey key(seed());
    u.policyVersion = 4;
    CHECK_EQ(buildUiPushBodies(u, &key, &bodies), OL_OK);
    CHECK_EQ(loop.server->sendRaw(OL_NET_TYPE_UI_UPDATE, bodies[0]), OL_OK);
    loop.pump();
    /* a well-formed envelope of a type the Wave 1 client does not know is
     * ignored: not counted as malformed, and the join goes on */
    CHECK_EQ(loop.client.state(), OL_JOIN_IN_GAME);
    CHECK_EQ(loop.client.envelopesDropped(), 0u);
}

/* ---- Facts ---------------------------------------------------------------------- */

struct ReplicationLog {
    std::vector<std::string> lines;
};

ol_replication_backend replicationBackend() {
    ol_replication_backend b {};
    b.structSize = OL_REPLICATION_BACKEND_V1_SIZE;
    b.applyState = [](uint32_t t, uint32_t id, uint32_t state, uint32_t end, void* ud) noexcept -> int32_t {
        static_cast<ReplicationLog*>(ud)->lines.push_back("state " + std::to_string(t) + ":" + std::to_string(id) +
                                                          " " + std::to_string(state) + " end " + std::to_string(end));
        return OL_OK;
    };
    b.applyCooldown = [](uint32_t t, uint32_t id, uint32_t skill, uint32_t end, void* ud) noexcept -> int32_t {
        static_cast<ReplicationLog*>(ud)->lines.push_back("cooldown " + std::to_string(t) + ":" + std::to_string(id) +
                                                          " " + std::to_string(skill) + " end " + std::to_string(end));
        return OL_OK;
    };
    b.applyStat = [](uint32_t t, uint32_t id, uint32_t stat, uint32_t layer, int32_t v, void* ud) noexcept -> int32_t {
        static_cast<ReplicationLog*>(ud)->lines.push_back("stat " + std::to_string(t) + ":" + std::to_string(id) + " " +
                                                          std::to_string(stat) + "/" + std::to_string(layer) + " = " +
                                                          std::to_string(v));
        return OL_OK;
    };
    b.applyHit = [](uint32_t t, uint32_t id, uint32_t skill, int32_t dmg, void* ud) noexcept -> int32_t {
        static_cast<ReplicationLog*>(ud)->lines.push_back("hit " + std::to_string(t) + ":" + std::to_string(id) + " " +
                                                          std::to_string(skill) + " " + std::to_string(dmg));
        return OL_OK;
    };
    b.applyDeath = [](uint32_t t, uint32_t id, uint32_t kt, uint32_t kid, void* ud) noexcept -> int32_t {
        static_cast<ReplicationLog*>(ud)->lines.push_back("death " + std::to_string(t) + ":" + std::to_string(id) +
                                                          " by " + std::to_string(kt) + ":" + std::to_string(kid));
        return OL_OK;
    };
    return b;
}

void test_game_facts_reach_the_client() {
    /* the game */
    World world;
    world.start();
    MonsterConfig mc;
    mc.life = 10;
    ol_unit_ref monster {};
    CHECK_EQ(world.server.spawnMonster(world.game, mc, &monster), OL_OK);

    /* the join */
    Loop loop(serverConfig(OL_WIRE_PROFILE_VANILLA, 3));
    loop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    std::vector<ol_fact> clientFacts;
    loop.client.setFactCallback([&](const ol_fact& f) { clientFacts.push_back(f); });
    ReplicationService repl;
    ReplicationLog log;
    ol_replication_backend rb = replicationBackend();
    repl.setBackend(&rb, &log);
    loop.client.setFactsFrameCallback([&](const uint8_t* body, uint16_t len) { repl.onFactsFrame(body, len); });
    loop.client.setPolicyCallback([&](const ol_server_policy& p) {
        repl.setFactsVersion(p.factsVersion);
        repl.setActive(true);
    });
    loop.join(OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(loop.client.state(), OL_JOIN_IN_GAME);

    FactsRelay relay(world.game);
    relay.attach(loop.server.get());
    world.server.addObserver(&relay);

    /* frame 1: a stat, a state, a cast with a cooldown */
    CHECK_EQ(world.server.setStat(world.game, world.playerRef(), 0, 0, 30), OL_OK);
    CHECK_EQ(world.server.applyState(world.game, world.playerRef(), 16, 5), OL_OK);
    CastRequest cr;
    cr.caster = world.playerRef();
    cr.skillId = 36;
    cr.manaCost = OL_TO_FIXED(3);
    cr.cooldownFrames = 2;
    CastResult cres;
    CHECK_EQ(world.server.castSkill(world.game, cr, &cres), OL_OK);
    CHECK_EQ(world.server.stepFrame(world.game), OL_OK);
    loop.pump();
    /* frame 2: a hit that kills */
    DamageRequest dr;
    dr.attacker = world.playerRef();
    dr.defender = monster;
    dr.skillId = 36;
    dr.amount[1] = OL_TO_FIXED(12);
    DamageResult dres;
    CHECK_EQ(world.server.damage(world.game, dr, &dres), OL_OK);
    CHECK(dres.killed);
    CHECK_EQ(world.server.stepFrame(world.game, 5), OL_OK);
    loop.pump();

    std::vector<std::string> want {
        "stat 0:1 0/0 = 30",
        "state 0:1 16 end 5",
        "cooldown 0:1 36 end 2",
        "hit 1:1 36 3072",        /* the driver's damage before frame 2 runs */
        "death 1:1 by 0:1",
        "cooldown 0:1 36 end 0",  /* frame 2: the cooldown ends */
        "state 0:1 16 end 0",     /* frame 5: the state ends */
    };
    /* SKILL_COST has no replication apply; it still reaches the fact event */
    CHECK(log.lines == want);
    if (log.lines != want)
        for (const auto& l : log.lines) std::fprintf(stderr, "  applied: %s\n", l.c_str());
    auto stats = repl.stats();
    CHECK_EQ(stats.framesRejected, 0u);
    CHECK(stats.framesAccepted >= 2);
    bool sawCost = false;
    for (const auto& f : clientFacts)
        if (f.kind == OL_FACT_SKILL_COST && f.key == 36 && f.value == OL_TO_FIXED(3)) sawCost = true;
    CHECK(sawCost);
    CHECK_EQ(clientFacts.size(), (size_t)8);
    ol_facts_status fs {};
    fs.structSize = sizeof(fs);
    CHECK_EQ(loop.client.getFactsStatus(&fs), OL_OK);
    CHECK_EQ(fs.version, 3u);
    world.server.removeObserver(&relay);
}

void test_facts_dropped_before_policy() {
    /* A server that sends facts without announcing a facts version: the
     * client drops them whole and keeps the join. */
    SessionConfig c = serverConfig(OL_WIRE_PROFILE_VANILLA, 0);
    Loop loop(c);
    loop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    std::vector<ol_fact> facts;
    loop.client.setFactCallback([&](const ol_fact& f) { facts.push_back(f); });
    loop.join(OL_WIRE_PROFILE_VANILLA);
    Fact f;
    f.kind = OL_FACT_STAT;
    CHECK_EQ(loop.server->sendFacts(1, {f}), OL_ERR_UNAVAILABLE);
    CHECK_EQ(loop.server->sendRaw(OL_NET_TYPE_FACTS, encodeFactsBody(1, 1, {f})), OL_OK);
    loop.pump();
    CHECK(facts.empty());
    CHECK_EQ(loop.client.state(), OL_JOIN_IN_GAME);
}

void test_join_dev_tools_policy() {
    using DevEvent = std::pair<bool, bool>;

    SessionConfig prodCfg = serverConfig(OL_WIRE_PROFILE_VANILLA, 1);
    CHECK(!prodCfg.policy->allowDevTools);
    Loop prodLoop(prodCfg);
    std::vector<DevEvent> prodEvents;
    prodLoop.client.setDevToolsPolicyCallback(
        [&](bool joined, bool allowed) { prodEvents.emplace_back(joined, allowed); });
    CHECK(prodEvents == (std::vector<DevEvent> {{false, false}}));
    CHECK(!prodLoop.client.serverAllowsDevTools());
    prodLoop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    prodLoop.join(OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(prodLoop.client.state(), OL_JOIN_IN_GAME);
    CHECK(!prodLoop.client.serverAllowsDevTools());
    CHECK(prodEvents == (std::vector<DevEvent> {{false, false}, {true, false}}));
    ol_server_policy prodPol {};
    prodPol.structSize = sizeof(prodPol);
    prodLoop.client.getServerPolicy(&prodPol);
    CHECK((prodPol.flags & OL_POLICY_PRESENT) != 0);
    CHECK_EQ(prodPol.capabilities & OL_POLICY_CAP_DEV_TOOLS, UINT64_C(0));
    prodLoop.client.leave();
    CHECK_EQ(prodLoop.client.state(), OL_JOIN_CLOSED);
    CHECK(!prodLoop.client.serverAllowsDevTools());
    CHECK(prodEvents == (std::vector<DevEvent> {{false, false}, {true, false}, {false, false}}));

    SessionConfig devCfg = serverConfig(OL_WIRE_PROFILE_VANILLA, 1);
    devCfg.policy->allowDevTools = true;
    Loop devLoop(devCfg);
    std::vector<DevEvent> devEvents;
    devLoop.client.setDevToolsPolicyCallback(
        [&](bool joined, bool allowed) { devEvents.emplace_back(joined, allowed); });
    CHECK(devEvents == (std::vector<DevEvent> {{false, false}}));
    CHECK(!devLoop.client.serverAllowsDevTools());
    devLoop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    devLoop.join(OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(devLoop.client.state(), OL_JOIN_IN_GAME);
    CHECK(devLoop.client.serverAllowsDevTools());
    CHECK(devEvents == (std::vector<DevEvent> {{false, false}, {true, false}, {true, true}}));
    ol_server_policy devPol {};
    devPol.structSize = sizeof(devPol);
    devLoop.client.getServerPolicy(&devPol);
    CHECK((devPol.flags & OL_POLICY_PRESENT) != 0);
    CHECK((devPol.capabilities & OL_POLICY_CAP_DEV_TOOLS) != 0);
    devLoop.client.leave();
    CHECK_EQ(devLoop.client.state(), OL_JOIN_CLOSED);
    CHECK(!devLoop.client.serverAllowsDevTools());
    CHECK(devEvents == (std::vector<DevEvent> {{false, false}, {true, false}, {true, true}, {false, false}}));
    ol_server_policy afterLeavePol {};
    afterLeavePol.structSize = sizeof(afterLeavePol);
    devLoop.client.getServerPolicy(&afterLeavePol);
    CHECK((afterLeavePol.flags & OL_POLICY_PRESENT) != 0);
    CHECK_EQ(afterLeavePol.capabilities, devPol.capabilities);
    CHECK((afterLeavePol.capabilities & OL_POLICY_CAP_DEV_TOOLS) != 0);
    CHECK_EQ(afterLeavePol.policyVersion, devPol.policyVersion);

    Loop discLoop(devCfg);
    std::vector<DevEvent> discEvents;
    discLoop.client.setDevToolsPolicyCallback(
        [&](bool joined, bool allowed) { discEvents.emplace_back(joined, allowed); });
    CHECK(discEvents == (std::vector<DevEvent> {{false, false}}));
    discLoop.client.setManifest(clientManifest(OL_WIRE_PROFILE_VANILLA));
    discLoop.join(OL_WIRE_PROFILE_VANILLA);
    CHECK(discLoop.client.serverAllowsDevTools());
    CHECK(discEvents == (std::vector<DevEvent> {{false, false}, {true, false}, {true, true}}));
    discLoop.client.onHostState(OL_NET_STATE_CLOSED, OL_OK);
    CHECK_EQ(discLoop.client.state(), OL_JOIN_CLOSED);
    CHECK(!discLoop.client.serverAllowsDevTools());
    CHECK(discEvents == (std::vector<DevEvent> {{false, false}, {true, false}, {true, true}, {false, false}}));
    ol_server_policy afterDiscPol {};
    afterDiscPol.structSize = sizeof(afterDiscPol);
    discLoop.client.getServerPolicy(&afterDiscPol);
    CHECK((afterDiscPol.flags & OL_POLICY_PRESENT) != 0);
    CHECK((afterDiscPol.capabilities & OL_POLICY_CAP_DEV_TOOLS) != 0);
}

const Case kCases[] = {
    {"join_accept_and_policy", test_join_accept_and_policy},
    {"join_dev_tools_policy", test_join_dev_tools_policy},
    {"join_refused_contract", test_join_refused_contract},
    {"join_refused_mod", test_join_refused_mod},
    {"v1_1_frames_never_end_a_wave1_join", test_v1_1_frames_never_end_a_wave1_join},
    {"game_facts_reach_the_client", test_game_facts_reach_the_client},
    {"facts_dropped_before_policy", test_facts_dropped_before_policy},
};

} // namespace

int main(int argc, char** argv) { return runCases(kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv); }
