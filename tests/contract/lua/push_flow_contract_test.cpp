/* SPDX-License-Identifier: MIT
 * Contract test (W2-L7): end to end from the wire to the sandbox. Envelopes go
 * into the client core (JoinSession); OL_EVENT_UI_PUSH goes to the plugin's
 * PushManager with the policy read back through the v1.1 getters, exactly what
 * the plugin reads through ol_net_api. Covers the plugin's own Ed25519 check of
 * the policy body, defence in depth against a core that over-reports trust, and
 * the section 3.7 re-admission when the policy changes. */
#include "lua_test_support.hpp"

#include "push_manager.hpp"

using namespace lua_test;
using namespace openloader::lua;

namespace {

struct NullHost final : SandboxHost {
    std::vector<std::string> logs;
    uint32_t overlays = 0;
    void log(std::string_view l) override { logs.emplace_back(l); }
    bool query(std::string_view, SandboxValue&) override { return false; }
    uint32_t createOverlay(std::string_view, std::string_view) override { return ++overlays; }
    void drawText(uint32_t, double, double, std::string_view, uint32_t) override {}
    void clearOverlay(uint32_t) override {}
    void destroyOverlay(uint32_t) override { --overlays; }
    uint32_t addMarker(std::string_view, double, double, std::string_view) override { return 0; }
    void removeMarker(uint32_t) override {}
};

PolicyView viewOf(Join& j) {
    PolicyView v;
    ol_join_status st {};
    j.session.getJoinStatus(&st);
    v.joined = st.state == OL_JOIN_ACCEPTED || st.state == OL_JOIN_IN_GAME;
    j.session.getLuaPolicy(&v.lua);
    uint32_t n = 0;
    j.session.enumPolicyScripts(nullptr, 0, &n);
    v.scripts.resize(n);
    if (n) j.session.enumPolicyScripts(v.scripts.data(), n, &n);
    size_t size = 0;
    j.session.getServerPolicyBody(nullptr, 0, &size);
    v.body.resize(size);
    if (size) j.session.getServerPolicyBody(v.body.data(), size, &size);
    return v;
}

struct Flow {
    Join join;
    NullHost host;
    std::vector<std::string> logs;
    PushManager push {host, [this](const std::string& l) { logs.push_back(l); }};
    void pump() {
        PolicyView v = viewOf(join);
        for (size_t i = 0; i < join.events.size(); ++i) {
            ol_event_ui_push e = join.events[i];
            e.payload = join.payloads[i].empty() ? nullptr : join.payloads[i].data();
            push.onUiPush(e, v);
        }
        join.events.clear();
        join.payloads.clear();
    }
    size_t logsContaining(const std::string& n) const {
        size_t c = 0;
        for (const auto& l : logs) c += l.find(n) != std::string::npos;
        return c;
    }
};

void test_doc_vector_reaches_sandbox() {
    Flow f;
    f.join.policy(docHexBlocks().at(0));
    f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1));
    f.pump();
    CHECK(f.push.sandbox() != nullptr);
    if (!f.push.sandbox()) return;
    CHECK(f.push.sandbox()->hasModule("hud_main"));
    SandboxValue v;
    CHECK(f.push.sandbox()->moduleField("hud_main", "title", v));
    CHECK(v.kind == SandboxValue::String && v.text == "HUD");
    CHECK_EQ(f.push.heldCount(), 1u);
}

void test_plugin_verifies_policy_itself() {
    Flow f;
    f.join.policy(docHexBlocks().at(0));
    PolicyView v = viewOf(f.join);
    CHECK(verifyPolicyBody(v));
    /* A tampered body, or a reported key that is not the body's, fails. */
    PolicyView t = v;
    t.body[200] ^= 1;
    CHECK(!verifyPolicyBody(t));
    PolicyView k = v;
    k.lua.signingKey[0] ^= 1;
    CHECK(!verifyPolicyBody(k));
    PolicyView e = v;
    e.body.clear();
    CHECK(!verifyPolicyBody(e));

    /* A core that claims TRUSTED for a body whose signature does not verify:
     * the plugin still refuses pushed code. */
    f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1));
    ol_event_ui_push ev = f.join.events.at(0);
    ev.payload = f.join.payloads.at(0).data();
    CHECK(!f.push.onUiPush(ev, t));
    CHECK_EQ(f.logsContaining("reason=policy_signature"), 1u);
    /* ... or reports an event as signed while the state is only VERIFIED. */
    PolicyView unv = v;
    unv.lua.state = OL_LUA_POLICY_VERIFIED;
    CHECK(!f.push.onUiPush(ev, unv));
    CHECK_EQ(f.logsContaining("reason=policy_not_trusted"), 1u);
    /* ... or hands an unsigned event. */
    ol_event_ui_push us = ev;
    us.flags = OL_UI_PUSH_LISTED;
    CHECK(!f.push.onUiPush(us, v));
    CHECK_EQ(f.logsContaining("reason=unsigned"), 1u);
    /* ... or a payload that does not hash to sha256. */
    Bytes other = bytesOf("return { title = \"EVIL\" }\n");
    ol_event_ui_push bad = ev;
    bad.payload = other.data();
    bad.size = (uint32_t)other.size();
    CHECK(!f.push.onUiPush(bad, v));
    CHECK_EQ(f.logsContaining("reason=sha256_mismatch"), 1u);
    /* ... or a name not listed for the sandbox. */
    ol_event_ui_push nl = ev;
    std::strcpy(nl.name, "hud_other");
    CHECK(!f.push.onUiPush(nl, v));
    CHECK_EQ(f.logsContaining("reason=not_listed"), 1u);
    CHECK(f.push.onUiPush(ev, v));
    CHECK_EQ(f.push.refused(), 5u);
}

void test_policy_change_readmission() {
    Flow f;
    f.join.policy(docHexBlocks().at(0));
    f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1));
    f.pump();
    CHECK(f.push.sandbox() && f.push.sandbox()->hasModule("hud_main"));
    /* Same key, still listed: kept. */
    f.join.policy(docHexBlocks().at(0));
    CHECK_EQ(f.push.onPolicyChanged(viewOf(f.join)), 0u);
    CHECK(f.push.sandbox()->hasModule("hud_main"));
    /* The key is unpinned by the user: state VERIFIED -> unloaded. */
    f.join.configure(true, false);
    CHECK_EQ(f.push.onPolicyChanged(viewOf(f.join)), 1u);
    CHECK(!f.push.sandbox()->hasModule("hud_main"));
    CHECK_EQ(f.logsContaining("event=ui_push_unloaded reason=policy_not_trusted name=hud_main"), 1u);
}

void test_policy_change_unlists_and_rekeys() {
    {
        Flow f;
        f.join.policy(docHexBlocks().at(0));
        f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1));
        f.pump();
        PolicySpec s = section61();
        s.scripts.clear(); /* no longer listed, no unlock */
        f.join.policy(buildPolicy(s, Signer()));
        CHECK_EQ(f.push.onPolicyChanged(viewOf(f.join)), 1u);
        CHECK_EQ(f.logsContaining("reason=not_listed"), 1u);
    }
    {
        Flow f;
        f.join.policy(docHexBlocks().at(0));
        f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1));
        f.pump();
        Signer other(kTest2Seed);
        openloader::olnet::ServerPolicyConfig both;
        both.allowUiPush = true;
        both.trustedKeys = {kTest1Fingerprint, other.fingerprint()};
        f.join.session.setServerPolicyConfig(both);
        f.join.policy(buildPolicy(section61(), other));
        CHECK_EQ(f.push.onPolicyChanged(viewOf(f.join)), 1u);
        CHECK_EQ(f.logsContaining("reason=signing_key_changed"), 1u);
    }
}

void test_constants_and_removal_flow() {
    Flow f;
    PolicySpec s = section61();
    Bytes v8;
    putU64(v8, 99);
    Bytes c = buildConstants({{OL_NET_UI_CONST_INT, "gold", v8}});
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "theme", sha256Hex(c)});
    f.join.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.op = OL_NET_UI_OP_CONSTANTS;
    p.name = "theme";
    p.payload = c;
    f.join.push(buildPush(p, Signer()));
    PushSpec m;
    m.updateId = 2;
    m.payload = bytesOf("return { gold = server.constants.theme.gold }\n");
    f.join.push(buildPush(m, Signer())); /* hud_main with another hash: not listed */
    f.pump();
    CHECK(f.push.sandbox() && f.push.sandbox()->hasConstants("theme"));
    CHECK(!f.push.sandbox()->hasModule("hud_main"));
    f.join.deliver(OL_NET_TYPE_UI_UPDATE, docHexBlocks().at(1)); /* id 1 < mark 1? replay */
    PushSpec hud;
    hud.updateId = 3;
    f.join.push(buildPush(hud, Signer()));
    f.pump();
    CHECK(f.push.sandbox()->hasModule("hud_main"));
    /* RESET through the wire, unsigned. */
    PushSpec r;
    r.op = OL_NET_UI_OP_RESET;
    r.updateId = 4;
    r.name.clear();
    r.payload.clear();
    r.sign = false;
    f.join.push(buildPush(r, Signer()));
    f.pump();
    CHECK(!f.push.sandbox()->hasModule("hud_main"));
    CHECK(!f.push.sandbox()->hasConstants("theme"));
    CHECK_EQ(f.push.heldCount(), 0u);
    /* The end of the join removes the sandbox. */
    f.push.joinEnded();
    CHECK(f.push.sandbox() == nullptr);
}

}

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"doc_vector_reaches_sandbox", test_doc_vector_reaches_sandbox},
        {"plugin_verifies_policy_itself", test_plugin_verifies_policy_itself},
        {"policy_change_readmission", test_policy_change_readmission},
        {"policy_change_unlists_and_rekeys", test_policy_change_unlists_and_rekeys},
        {"constants_and_removal_flow", test_constants_and_removal_flow},
    };
    return runCases(cases, argc, argv);
}
