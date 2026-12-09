/* SPDX-License-Identifier: MIT
 * Contract test (W2-L7): envelope type 18 through JoinSession (services/net):
 * the section 6.2 vector, admission (section 3.6), replay protection and
 * reassembly (3.3), the push signature (3.4), constants (3.5), the order with a
 * new policy (3.7), and the v1.1 getters (getServerPolicyBody, getLuaPolicy,
 * checkLuaScript, getEndpoint) plus CLIENT_CAPS in the D2EM manifest. */
#include "lua_test_support.hpp"

#include <cmath>
#include <limits>

using namespace lua_test;
using namespace openloader::olnet;

namespace {

Bytes doc61() { return docHexBlocks().at(0); }
Bytes doc62() { return docHexBlocks().at(1); }

/* ---- section 6.2 ----------------------------------------------------------- */

void test_vector_62_bytes_match_doc() {
    Bytes d = doc62();
    CHECK_EQ(d.size(), 209u);
    PushSpec p;
    auto built = buildPush(p, Signer());
    CHECK_EQ(built.size(), 1u);
    CHECK(built[0] == d);
    UiPushHeader h;
    const char* why = nullptr;
    CHECK(parseUiPushHeader(d.data(), d.size(), h, &why));
    CHECK_EQ(h.op, OL_NET_UI_OP_MODULE);
    CHECK_EQ(h.totalLength, 25u);
    CHECK_EQ(h.dataLength, 25u);
    /* The push signature verifies over the 132-byte message. */
    uint8_t msg[kUiPushSignedMessageSize];
    uiPushSignedMessage(h, msg);
    Bytes pub = hex(kTest1Public);
    CHECK(ed25519Verify(h.signature, pub.data(), msg, sizeof(msg)));
    CHECK(toHex(h.signature, 64) == "1af1c33947f578fd5e8962de0e6d780978d151cae94f2a61bce01b1ace199beb5dd42e643334cb9d9b06f9fc6b9436aafb94f9d769417c683561a6dac4a4ef0b");
}

void test_vector_62_admitted_when_trusted() {
    Join j(true, true);
    j.policy(doc61());
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.session.uiPushAdmitted(), 1u);
    if (j.events.empty()) return;
    const ol_event_ui_push& e = j.events[0];
    CHECK_EQ(e.header.eventId, OL_EVENT_UI_PUSH);
    CHECK_EQ(e.header.structSize, sizeof(ol_event_ui_push));
    CHECK_EQ(e.flags, OL_UI_PUSH_LISTED | OL_UI_PUSH_SIGNED);
    CHECK_EQ(e.op, OL_NET_UI_OP_MODULE);
    CHECK_EQ(e.updateId, 1u);
    CHECK_EQ(e.size, 25u);
    CHECK(std::string(e.name) == "hud_main");
    CHECK(j.payloads[0] == bytesOf(kHudSource));
    CHECK_EQ(j.session.uiPushReplayMark(), 1u);
    CHECK_EQ(j.session.uiPushHeld().size(), 1u);
}

void test_vector_62_dropped_when_unpinned() {
    Join j(true, false);
    j.policy(doc61());
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK(j.events.empty());
    CHECK_EQ(j.session.uiPushDropped(), 1u);
    CHECK_EQ(j.logsContaining("net.ui_push dropped reason=policy_not_trusted"), 1u);
    CHECK_EQ(j.session.uiPushReplayMark(), 0u); /* refused: the mark does not move */
}

void test_vector_62_dropped_when_not_allowed() {
    Join j(false, true);
    j.policy(doc61());
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK(j.events.empty());
    CHECK_EQ(j.logsContaining("reason=ui_push_not_allowed"), 1u);
}

void test_vector_62_dropped_when_unsigned() {
    Join j(true, true);
    j.policy(doc61());
    Bytes u = doc62();
    std::memset(u.data() + 120, 0, 64);
    j.deliver(OL_NET_TYPE_UI_UPDATE, u);
    CHECK(j.events.empty());
    CHECK_EQ(j.logsContaining("reason=unsigned"), 1u);
    /* A forged (non-zero, invalid) signature is dropped too. */
    Bytes f = doc62();
    f[130] ^= 0x01;
    j.deliver(OL_NET_TYPE_UI_UPDATE, f);
    CHECK(j.events.empty());
    CHECK_EQ(j.logsContaining("reason=bad_signature"), 1u);
    /* Signed by a key that is not the policy's SIGNING_KEY. */
    Signer other(kTest2Seed);
    PushSpec p;
    p.signer = &other;
    j.push(buildPush(p, Signer()));
    CHECK(j.events.empty());
    CHECK_EQ(j.session.uiPushDropped(), 3u);
}

/* ---- admission rules (section 3.6) ---------------------------------------- */

void test_rule2_policy_must_offer_ui_push() {
    {
        Join j;
        PolicySpec s = section61();
        s.caps = OL_POLICY_CAP_LUA; /* no UI_UPDATE */
        j.policy(buildPolicy(s, Signer()));
        j.push(buildPush(PushSpec {}, Signer()));
        CHECK(j.events.empty());
        CHECK_EQ(j.logsContaining("reason=policy_forbids_ui_push"), 1u);
    }
    {
        Join j;
        PolicySpec s = section61();
        s.luaFlags = OL_LUA_POLICY_WHITELIST; /* no UI_PUSH */
        j.policy(buildPolicy(s, Signer()));
        j.push(buildPush(PushSpec {}, Signer()));
        CHECK(j.events.empty());
    }
    {
        Join j; /* no policy at all */
        j.push(buildPush(PushSpec {}, Signer()));
        CHECK(j.events.empty());
        CHECK_EQ(j.logsContaining("reason=policy_version"), 1u);
    }
}

void test_rule3_listed_or_unlocked() {
    PushSpec p;
    p.name = "extra";
    p.payload = bytesOf("return 1\n");
    {
        Join j;
        j.policy(doc61());
        j.push(buildPush(p, Signer()));
        CHECK(j.events.empty());
        CHECK_EQ(j.logsContaining("reason=not_listed"), 1u);
    }
    {
        /* Listed without OL_SCRIPT_UI_SANDBOX: not listed for pushes. */
        Join j;
        PolicySpec s = section61();
        s.scripts.push_back({OL_SCRIPT_HOT_RELOAD, "extra", sha256Hex(p.payload)});
        j.policy(buildPolicy(s, Signer()));
        j.push(buildPush(p, Signer()));
        CHECK(j.events.empty());
    }
    {
        /* An honoured UI_PUSH unlock admits it, without LISTED. */
        Join j;
        PolicySpec s = section61();
        s.flags |= OL_POLICY_ADMIN_UNLOCK;
        s.unlock = true;
        s.unlockScope = OL_LUA_UNLOCK_UI_PUSH;
        s.unlockNotAfter = j.unixNow + 100;
        j.policy(buildPolicy(s, Signer()));
        j.push(buildPush(p, Signer()));
        CHECK_EQ(j.events.size(), 1u);
        if (!j.events.empty()) CHECK_EQ(j.events[0].flags, OL_UI_PUSH_SIGNED);
        /* After expiry it no longer does. */
        j.unixNow += 200;
        PushSpec p2 = p;
        p2.updateId = 2;
        p2.name = "extra2";
        j.push(buildPush(p2, Signer()));
        CHECK_EQ(j.events.size(), 1u);
    }
    {
        /* The unlock under an unpinned key admits nothing. */
        Join j(true, false);
        PolicySpec s = section61();
        s.flags |= OL_POLICY_ADMIN_UNLOCK;
        s.unlock = true;
        s.unlockScope = OL_LUA_UNLOCK_UI_PUSH;
        s.unlockNotAfter = j.unixNow + 100;
        j.policy(buildPolicy(s, Signer()));
        j.push(buildPush(p, Signer()));
        CHECK(j.events.empty());
    }
}

void test_rule4_sizes() {
    Join j;
    PolicySpec s = section61();
    s.maxModule = 30;
    s.maxTotal = 40;
    Bytes big(31, 'x');
    Bytes mid(20, 'y');
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "big", sha256Hex(big)});
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "mid", sha256Hex(mid)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.name = "big";
    p.payload = big;
    j.push(buildPush(p, Signer()));
    CHECK_EQ(j.logsContaining("reason=module_too_large"), 1u);
    j.push(buildPush(PushSpec {}, Signer())); /* hud_main: 25 bytes */
    CHECK_EQ(j.events.size(), 1u);
    PushSpec m;
    m.name = "mid";
    m.payload = mid;
    m.updateId = 2;
    j.push(buildPush(m, Signer())); /* 25 + 20 > 40 */
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.logsContaining("reason=total_too_large"), 1u);
}

void test_rule5_replace() {
    Join j;
    j.policy(doc61());
    j.push(buildPush(PushSpec {}, Signer()));
    CHECK_EQ(j.events.size(), 1u);
    PushSpec again;
    again.updateId = 2;
    j.push(buildPush(again, Signer()));
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.logsContaining("reason=module_already_held"), 1u);
    PushSpec replace;
    replace.updateId = 3;
    replace.flags = OL_NET_UI_FLAG_REPLACE;
    j.push(buildPush(replace, Signer()));
    CHECK_EQ(j.events.size(), 2u);
    if (j.events.size() == 2) CHECK_EQ(j.events[1].flags, OL_UI_PUSH_LISTED | OL_UI_PUSH_SIGNED | OL_UI_PUSH_REPLACE);
    CHECK_EQ(j.session.uiPushHeld().size(), 1u);
}

void test_unload_and_reset_need_rules_1_2_only() {
    Join j;
    j.policy(doc61());
    j.push(buildPush(PushSpec {}, Signer()));
    PushSpec u;
    u.op = OL_NET_UI_OP_UNLOAD;
    u.updateId = 2;
    u.payload.clear();
    u.sign = false; /* removal needs no signature */
    j.push(buildPush(u, Signer()));
    CHECK_EQ(j.events.size(), 2u);
    CHECK(j.session.uiPushHeld().empty());
    PushSpec r;
    r.op = OL_NET_UI_OP_RESET;
    r.updateId = 3;
    r.name.clear();
    r.payload.clear();
    r.sign = false;
    j.push(buildPush(r, Signer()));
    CHECK_EQ(j.events.size(), 3u);
    if (j.events.size() == 3) {
        CHECK_EQ(j.events[2].op, OL_NET_UI_OP_RESET);
        CHECK_EQ(j.events[2].size, 0u);
        CHECK(j.events[2].payload == nullptr);
    }
    /* Even removals need allow_ui_push. */
    Join k(false, true);
    k.policy(doc61());
    k.push(buildPush(r, Signer()));
    CHECK(k.events.empty());
}

/* ---- header validation (section 3.3 step 1) ------------------------------- */

void test_header_validation() {
    Join j;
    j.policy(doc61());
    const Bytes good = doc62();
    auto drop = [&](Bytes b, const char* reason) {
        size_t before = j.session.uiPushDropped();
        j.deliver(OL_NET_TYPE_UI_UPDATE, b);
        CHECK_EQ(j.session.uiPushDropped(), before + 1);
        CHECK(j.logsContaining(std::string("reason=") + reason) >= 1);
    };
    Bytes b = good;
    b[0] = 'X';
    drop(b, "bad_magic");
    b = good;
    b[4] = 2;
    drop(b, "bad_version");
    b = good;
    b[5] = 5;
    drop(b, "bad_op");
    b = good;
    b[6] = 0x02;
    drop(b, "bad_flags");
    b = good;
    b[24] = '.';
    drop(b, "bad_name");
    b = good;
    b[26] = '-';
    drop(b, "bad_name");
    b = good;
    b[24 + 9] = 'x'; /* bytes after the NUL terminator */
    drop(b, "bad_name");
    b = good;
    olw_write_u32(b.data() + 16, 20); /* totalLength < data */
    drop(b, "bad_range");
    b = good;
    olw_write_u32(b.data() + 20, 0xFFFFFFF0u); /* offset overflow (64-bit check) */
    drop(b, "bad_range");
    b = good;
    olw_write_u32(b.data() + 8, 8); /* another policyVersion */
    drop(b, "policy_version");
    b = Bytes(good.begin(), good.begin() + 100);
    drop(b, "short_header");
    b = good;
    olw_write_u32(b.data() + 16, OL_NET_UI_MODULE_MAX + 1);
    drop(b, "too_large");
    CHECK(j.events.empty());
    CHECK_EQ(j.session.state(), OL_JOIN_IN_GAME); /* a bad type 18 never ends the join */
}

void test_bytecode_and_utf8_refused() {
    Join j;
    PolicySpec s = section61();
    Bytes bc = {0x1B, 'L', 'u', 'a', 0x54, 0x00};
    Bytes notUtf8 = {'r', 'e', 't', 0xC3, 0x28};
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "bc", sha256Hex(bc)});
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "nu", sha256Hex(notUtf8)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.name = "bc";
    p.payload = bc;
    j.push(buildPush(p, Signer()));
    CHECK_EQ(j.logsContaining("reason=bytecode"), 1u);
    p.name = "nu";
    p.payload = notUtf8;
    j.push(buildPush(p, Signer()));
    CHECK_EQ(j.logsContaining("reason=not_utf8"), 1u);
    CHECK(j.events.empty());
}

/* ---- replay protection and reassembly (section 3.3) ----------------------- */

void test_replay_protection() {
    Join j;
    j.policy(doc61());
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK_EQ(j.events.size(), 1u);
    /* The same update again is a replay. */
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.logsContaining("reason=replay"), 1u);
    /* A lower id too, even signed and as REPLACE. */
    PushSpec low;
    low.updateId = 0;
    low.flags = OL_NET_UI_FLAG_REPLACE;
    j.push(buildPush(low, Signer()));
    CHECK_EQ(j.logsContaining("reason=replay"), 2u);
    /* A refused update does not advance the mark: the server may resend its id. */
    PushSpec dup;
    dup.updateId = 5; /* not REPLACE: refused by rule 5 */
    j.push(buildPush(dup, Signer()));
    CHECK_EQ(j.session.uiPushReplayMark(), 1u);
    dup.flags = OL_NET_UI_FLAG_REPLACE;
    j.push(buildPush(dup, Signer()));
    CHECK_EQ(j.events.size(), 2u);
    CHECK_EQ(j.session.uiPushReplayMark(), 5u);
    /* A new join (type 8 accept) starts the mark at 0 again. */
    j.session.leave();
    j.accept();
    CHECK_EQ(j.session.uiPushReplayMark(), 0u);
    CHECK(j.session.uiPushHeld().empty());
    j.policy(doc61());
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK_EQ(j.events.size(), 3u);
}

void test_fragmented_update() {
    Join j;
    PolicySpec s = section61();
    std::string text = "local t = {}\n";
    while (text.size() < 200000) text += "t[#t+1] = 'abcdefghijklmnopqrstuvwxyz0123456789'\n";
    text += "return t\n";
    Bytes big = bytesOf(text);
    s.maxModule = 0; /* 0 = OL_NET_UI_MODULE_MAX */
    s.maxTotal = 0;
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "big", sha256Hex(big)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.name = "big";
    p.payload = big;
    auto frags = buildPush(p, Signer());
    CHECK_EQ(frags.size(), (big.size() + OL_NET_UI_PUSH_DATA_MAX - 1) / OL_NET_UI_PUSH_DATA_MAX);
    for (size_t i = 0; i + 1 < frags.size(); ++i) j.deliver(OL_NET_TYPE_UI_UPDATE, frags[i]);
    CHECK(j.events.empty());
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags.back());
    CHECK_EQ(j.events.size(), 1u);
    if (!j.payloads.empty()) CHECK(j.payloads[0] == big);
}

void test_fragment_errors_discard() {
    Join j;
    PolicySpec s = section61();
    Bytes payload(3000, 'a');
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "frag", sha256Hex(payload)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.name = "frag";
    p.payload = payload;
    auto frags = buildPush(p, Signer(), 1000);
    CHECK_EQ(frags.size(), 3u);
    /* Out of order: discarded. */
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[0]);
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[2]);
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[1]);
    CHECK(j.events.empty());
    CHECK(j.logsContaining("reason=out_of_order") >= 1);
    /* A fragment whose header differs: discarded. */
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[0]);
    Bytes other = frags[1];
    other[100] ^= 1; /* sha256 */
    j.deliver(OL_NET_TYPE_UI_UPDATE, other);
    CHECK(j.logsContaining("reason=fragment_mismatch") >= 1);
    /* A continuation with nothing in flight. */
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[2]);
    CHECK(j.logsContaining("reason=no_update_in_flight") >= 1);
    /* Timeout: 30 s after the first fragment. */
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[0]);
    j.monoMs += 30001;
    j.session.pollUiPush();
    CHECK_EQ(j.logsContaining("reason=timeout"), 1u);
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[1]);
    CHECK(j.events.empty());
    /* Since nothing was admitted, the same id completes in order now. */
    j.push(frags);
    CHECK_EQ(j.events.size(), 1u);
}

void test_sha_mismatch_discards() {
    Join j;
    j.policy(doc61());
    PushSpec p;
    p.sha = hex("0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e2");
    j.push(buildPush(p, Signer()));
    CHECK(j.events.empty());
    CHECK_EQ(j.logsContaining("reason=sha256_mismatch"), 1u);
}

void test_new_policy_discards_and_revalidates() {
    Join j;
    j.policy(doc61());
    j.push(buildPush(PushSpec {}, Signer()));
    CHECK_EQ(j.session.uiPushHeld().size(), 1u);
    /* An unfinished update is discarded by a new type 16. */
    PolicySpec s = section61();
    Bytes payload(3000, 'b');
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "late", sha256Hex(payload)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.name = "late";
    p.payload = payload;
    p.updateId = 9;
    auto frags = buildPush(p, Signer(), 1000);
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[0]);
    j.policy(buildPolicy(s, Signer()));
    CHECK_EQ(j.logsContaining("reason=new_policy"), 1u);
    j.deliver(OL_NET_TYPE_UI_UPDATE, frags[1]);
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.session.uiPushHeld().size(), 1u);
    /* A policy signed by another key: the held module no longer verifies. */
    Signer other(kTest2Seed);
    j.configure(true, true);
    openloader::olnet::ServerPolicyConfig both;
    both.allowUiPush = true;
    both.trustedKeys = {kTest1Fingerprint, other.fingerprint()};
    j.session.setServerPolicyConfig(both);
    j.policy(buildPolicy(section61(), other));
    ol_lua_policy lp {};
    j.session.getLuaPolicy(&lp);
    CHECK_EQ(lp.state, OL_LUA_POLICY_TRUSTED);
    CHECK(j.session.uiPushHeld().empty());
}

/* ---- constants (section 3.5) ---------------------------------------------- */

Bytes le64(uint64_t v) {
    Bytes b;
    putU64(b, v);
    return b;
}

Bytes dbl(double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, 8);
    return le64(bits);
}

void test_constants_parse() {
    std::vector<UiConstant> out;
    const char* why = nullptr;
    Bytes ok = buildConstants({{OL_NET_UI_CONST_BOOL, "on", {1}},
                               {OL_NET_UI_CONST_INT, "count", le64((uint64_t)-5)},
                               {OL_NET_UI_CONST_NUMBER, "scale", dbl(1.5)},
                               {OL_NET_UI_CONST_STRING, "title", bytesOf("Héllo")},
                               {OL_NET_UI_CONST_COLOR, "red", {0x00, 0x00, 0xFF, 0xFF}}});
    CHECK(parseUiConstants(ok.data(), ok.size(), out, &why));
    CHECK_EQ(out.size(), 5u);
    if (out.size() == 5) {
        CHECK(out[0].boolean);
        CHECK_EQ(out[1].integer, -5);
        CHECK(out[2].number == 1.5);
        CHECK(out[3].text == "Héllo");
        CHECK_EQ(out[4].color, 0xFFFF0000u);
    }
    auto bad = [&](const Bytes& b, const char* reason) {
        std::vector<UiConstant> o;
        const char* w = nullptr;
        bool parsed = parseUiConstants(b.data(), b.size(), o, &w);
        CHECK(!parsed);
        CHECK(w != nullptr && std::string(w) == reason);
    };
    bad(buildConstants({{OL_NET_UI_CONST_NUMBER, "n", dbl(std::nan(""))}}), "constant_not_finite");
    bad(buildConstants({{OL_NET_UI_CONST_NUMBER, "n", dbl(std::numeric_limits<double>::infinity())}}),
        "constant_not_finite");
    bad(buildConstants({{OL_NET_UI_CONST_BOOL, "b", {2}}}), "bad_constant_value");
    bad(buildConstants({{OL_NET_UI_CONST_INT, "i", {1, 2, 3}}}), "bad_constant_value");
    bad(buildConstants({{OL_NET_UI_CONST_STRING, "s", Bytes(4097, 'a')}}), "bad_constant_value");
    bad(buildConstants({{9, "t", {0}}}), "bad_constant_type");
    bad(buildConstants({{OL_NET_UI_CONST_BOOL, "bad-key", {1}}}), "bad_constant_key");
    bad(buildConstants({{OL_NET_UI_CONST_BOOL, "k", {1}}, {OL_NET_UI_CONST_BOOL, "k", {0}}}), "duplicate_constant_key");
    Bytes trailing = ok;
    trailing.push_back(0);
    bad(trailing, "trailing_constant_bytes");
    Bytes many;
    putU32(many, OL_NET_UI_CONST_MAX + 1);
    bad(many, "too_many_constants");
    Bytes reserved = buildConstants({{OL_NET_UI_CONST_BOOL, "k", {1}}});
    reserved[4 + 2] = 1;
    bad(reserved, "constant_reserved");
}

void test_constants_push() {
    Join j;
    PolicySpec s = section61();
    Bytes c = buildConstants({{OL_NET_UI_CONST_INT, "gold", le64(7)}});
    Bytes nan = buildConstants({{OL_NET_UI_CONST_NUMBER, "x", dbl(std::nan(""))}});
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "theme", sha256Hex(c)});
    s.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "bad", sha256Hex(nan)});
    j.policy(buildPolicy(s, Signer()));
    PushSpec p;
    p.op = OL_NET_UI_OP_CONSTANTS;
    p.name = "theme";
    p.payload = c;
    j.push(buildPush(p, Signer()));
    CHECK_EQ(j.events.size(), 1u);
    p.name = "bad";
    p.payload = nan;
    p.updateId = 2;
    j.push(buildPush(p, Signer()));
    CHECK_EQ(j.events.size(), 1u);
    CHECK_EQ(j.logsContaining("reason=constant_not_finite"), 1u);
}

/* ---- joined-state only ------------------------------------------------------ */

void test_type18_outside_join_dropped() {
    Join j;
    j.policy(doc61());
    j.session.leave();
    uint64_t before = j.session.envelopesDropped();
    j.deliver(OL_NET_TYPE_UI_UPDATE, doc62());
    CHECK(j.events.empty());
    CHECK_EQ(j.session.envelopesDropped(), before + 1);
}

/* ---- the v1.1 getters -------------------------------------------------------- */

Bytes endpointsRecord() {
    Bytes b;
    putU16(b, 1);
    b.push_back(4);
    append(b, bytesOf("chat"));
    std::string url = "wss://chat.example.invalid/ws";
    putU16(b, (uint16_t)url.size());
    append(b, bytesOf(url));
    return b;
}

void test_v1_1_getters() {
    Join j;
    PolicySpec s = section61();
    s.caps |= OL_POLICY_CAP_ENDPOINTS;
    s.endpoints = endpointsRecord();
    Bytes body = buildPolicy(s, Signer());
    j.policy(body);

    ol_server_policy sp {};
    j.session.getServerPolicy(&sp);
    CHECK_EQ(sp.flags, OL_POLICY_PRESENT | OL_POLICY_SIGNED | OL_POLICY_VERIFIED | OL_POLICY_KEY_TRUSTED |
                           OL_POLICY_EXT_PRESENT | OL_POLICY_EXT_VERIFIED);

    size_t n = 0;
    CHECK_EQ(j.session.getServerPolicyBody(nullptr, 0, &n), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(n, body.size());
    Bytes copy(n);
    CHECK_EQ(j.session.getServerPolicyBody(copy.data(), copy.size(), &n), OL_OK);
    CHECK(copy == body);

    ol_lua_policy lp {};
    CHECK_EQ(j.session.getLuaPolicy(&lp), OL_OK);
    CHECK_EQ(lp.state, OL_LUA_POLICY_TRUSTED);
    CHECK_EQ(lp.maxModuleBytes, 65536u);

    std::string detail;
    CHECK_EQ(j.session.checkLuaScript("hud_main", "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1",
                                      nullptr, &detail),
             OL_OK);
    CHECK_EQ(j.session.checkLuaScript("x", "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1",
                                      nullptr, &detail),
             OL_ERR_DENIED);
    CHECK(detail.find("WHITELIST") != std::string::npos);

    char url[64];
    size_t len = 0;
    CHECK_EQ(j.session.getEndpoint("chat", url, sizeof(url), &len), OL_OK);
    CHECK(std::string(url) == "wss://chat.example.invalid/ws");
    CHECK_EQ(j.session.getEndpoint("chat", url, 4, &len), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(len, 29u);
    CHECK_EQ(j.session.getEndpoint("trade", url, sizeof(url), &len), OL_ERR_NOT_FOUND);

    /* After the join, endpoints are gone and local scripts are local again. */
    j.session.leave();
    CHECK_EQ(j.session.getEndpoint("chat", url, sizeof(url), &len), OL_ERR_NOT_FOUND);
    CHECK_EQ(j.session.checkLuaScript("x", "0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1",
                                      nullptr, nullptr),
             OL_OK);

    /* Unpinning recomputes trust of the policy in effect. */
    Join k;
    k.policy(body);
    k.configure(true, false);
    k.session.getLuaPolicy(&lp);
    CHECK_EQ(lp.state, OL_LUA_POLICY_VERIFIED);
    k.session.getServerPolicy(&sp);
    CHECK_EQ(sp.flags & OL_POLICY_KEY_TRUSTED, 0u);

    /* No policy: NONE and NOT_FOUND. */
    Join none;
    none.session.getLuaPolicy(&lp);
    CHECK_EQ(lp.state, OL_LUA_POLICY_NONE);
    CHECK_EQ(none.session.getServerPolicyBody(nullptr, 0, &n), OL_ERR_NOT_FOUND);
}

void test_bad_block_keeps_v1_policy() {
    Join j;
    Bytes body = buildPolicy(section61(), Signer());
    body[314] = 'Z';
    j.policy(body);
    ol_server_policy sp {};
    j.session.getServerPolicy(&sp);
    CHECK(sp.flags & OL_POLICY_PRESENT);
    CHECK_EQ(sp.flags & OL_POLICY_EXT_PRESENT, 0u);
    CHECK_EQ(j.session.policyExtRejected(), 1u);
    CHECK_EQ(j.logsContaining("net.policy_ext rejected reason=bad_magic"), 1u);
    CHECK_EQ(j.session.state(), OL_JOIN_IN_GAME);
    ol_policy_script sc[2];
    uint32_t count = 0;
    CHECK_EQ(j.session.enumPolicyScripts(sc, 2, &count), OL_OK);
    CHECK_EQ(count, 1u);
}

void test_client_caps_record() {
    ManifestBuilder m;
    m.setVersion(1, 2, 3);
    ServerPolicyConfig cfg;
    cfg.allowUiPush = true;
    m.setClientCaps(clientCapsFor(cfg));
    Bytes b = m.build();
    bool found = false;
    size_t off = D2EM_HDR;
    while (off + D2EM_TLV_HDR <= b.size()) {
        uint16_t tag = olw_read_u16(b.data() + off);
        uint32_t len = olw_read_u32(b.data() + off + 2);
        if (tag == OL_NET_TLV_CLIENT_CAPS) {
            found = len == 4 && olw_read_u32(b.data() + off + D2EM_TLV_HDR) ==
                                    (OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA | OL_NET_CLIENT_CAP_UI_PUSH);
        }
        off += D2EM_TLV_HDR + len;
    }
    CHECK(found);
    CHECK_EQ(off, b.size());
    /* No caps: no record (Wave 1 bytes unchanged). */
    ManifestBuilder plain;
    plain.setVersion(1, 2, 3);
    Bytes p = plain.build();
    CHECK_EQ(p.size() + D2EM_TLV_HDR + 4, b.size());
}

}

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"vector_62_bytes_match_doc", test_vector_62_bytes_match_doc},
        {"vector_62_admitted_when_trusted", test_vector_62_admitted_when_trusted},
        {"vector_62_dropped_when_unpinned", test_vector_62_dropped_when_unpinned},
        {"vector_62_dropped_when_not_allowed", test_vector_62_dropped_when_not_allowed},
        {"vector_62_dropped_when_unsigned", test_vector_62_dropped_when_unsigned},
        {"rule2_policy_must_offer_ui_push", test_rule2_policy_must_offer_ui_push},
        {"rule3_listed_or_unlocked", test_rule3_listed_or_unlocked},
        {"rule4_sizes", test_rule4_sizes},
        {"rule5_replace", test_rule5_replace},
        {"unload_and_reset_need_rules_1_2_only", test_unload_and_reset_need_rules_1_2_only},
        {"header_validation", test_header_validation},
        {"bytecode_and_utf8_refused", test_bytecode_and_utf8_refused},
        {"replay_protection", test_replay_protection},
        {"fragmented_update", test_fragmented_update},
        {"fragment_errors_discard", test_fragment_errors_discard},
        {"sha_mismatch_discards", test_sha_mismatch_discards},
        {"new_policy_discards_and_revalidates", test_new_policy_discards_and_revalidates},
        {"constants_parse", test_constants_parse},
        {"constants_push", test_constants_push},
        {"type18_outside_join_dropped", test_type18_outside_join_dropped},
        {"v1_1_getters", test_v1_1_getters},
        {"bad_block_keeps_v1_policy", test_bad_block_keeps_v1_policy},
        {"client_caps_record", test_client_caps_record},
    };
    return runCases(cases, argc, argv);
}
