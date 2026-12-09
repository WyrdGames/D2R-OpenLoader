/* SPDX-License-Identifier: MIT
 * X6 Gameplay conformance: the core table and the rules every area shares
 * (services, subscriptions, handler order, decisions, faults, actions,
 * threads, handles, out-copy conventions, the host backend table). */
#include "harness.h"

#include <chrono>
#include <thread>

using namespace conformance;
using namespace openloader::server_ref;

namespace {

/* ---- services ----------------------------------------------------------- */

void test_services_all_areas() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.services", [](Tables& t) {
                 CHECK(t.gp != nullptr);
                 CHECK(t.stats && t.combat && t.levelgen && t.items && t.stash && t.monsters);
                 CHECK(t.pets && t.world && t.host && t.reg && t.npc && t.saves);
                 if (t.gp != nullptr) {
                     CHECK_EQ(t.gp->structSize, (uint32_t)sizeof(ol_gameplay_api));
                     CHECK_EQ(t.gp->version, OL_GAMEPLAY_VERSION);
                 }
                 if (t.saves != nullptr) CHECK_EQ(t.saves->version, OL_SAVES_VERSION);
                 const void* table = nullptr;
                 CHECK_EQ(t.api->queryService(t.self, OL_SERVICE_GAMEPLAY + 13, OL_MAKE_VERSION(1, 0), &table),
                          OL_ERR_NOT_FOUND);
                 CHECK_EQ(t.api->queryService(t.self, OL_SERVICE_STATS, OL_MAKE_VERSION(1, 9), &table),
                          OL_ERR_UNSUPPORTED_VERSION);
                 CHECK_EQ(t.api->queryService(t.self, OL_SERVICE_STATS, OL_MAKE_VERSION(2, 0), &table),
                          OL_ERR_UNSUPPORTED_VERSION);
                 CHECK(!t.lastDetail().empty());
                 return OL_OK;
             }),
             OL_OK);
    const ol_gameplay_backend* be = w.server.backend();
    CHECK_EQ(be->structSize, (uint32_t)sizeof(ol_gameplay_backend));
    CHECK_EQ(be->areaCount, 12u);
    for (uint32_t i = 0; i < be->areaCount; ++i) CHECK_EQ(be->areaIds[i], OL_SERVICE_GAMEPLAY + 1 + i);
}

void test_services_area_subset() {
    Options o;
    o.areas = kAllAreas & ~areaBit(4) & ~areaBit(11);
    World w(o);
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.subset", [](Tables& t) {
                 CHECK(t.items == nullptr);
                 CHECK(t.npc == nullptr);
                 CHECK(t.stats != nullptr);
                 const void* table = nullptr;
                 CHECK_EQ(t.api->queryService(t.self, OL_SERVICE_ITEMS, OL_ITEMS_VERSION, &table), OL_ERR_UNSUPPORTED);
                 ol_gameplay_sub sub {};
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_ITEM_USE, 0,
                                          [](void*, const ol_gameplay_event*, void*) noexcept { return 0; }, nullptr,
                                          &sub),
                          OL_ERR_NOT_FOUND);
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_STAT_CHANGED, 0,
                                          [](void*, const ol_gameplay_event*, void*) noexcept { return 0; }, nullptr,
                                          &sub),
                          OL_OK);
                 return OL_OK;
             }),
             OL_OK);
    CHECK_EQ(w.server.backend()->areaCount, 10u);
}

void test_services_no_gameplay_capability() {
    Options o;
    o.gameplay = false;
    World w(o);
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.nogp", [](Tables& t) {
                 CHECK(t.gp == nullptr);
                 CHECK(t.stats == nullptr);
                 const void* table = nullptr;
                 CHECK_EQ(t.api->queryService(t.self, OL_SERVICE_GAMEPLAY, OL_GAMEPLAY_VERSION, &table),
                          OL_ERR_UNSUPPORTED);
                 return OL_OK;
             }),
             OL_OK);
    bool loaded = false;
    CHECK_EQ(PluginSlot<1>::install(
                 w.server, "conf.needsgp",
                 [&](Tables&) {
                     loaded = true;
                     return OL_OK;
                 },
                 0, OL_CAP_GAMEPLAY),
             OL_ERR_UNSUPPORTED);
    CHECK(!loaded);
}

/* ---- subscriptions -------------------------------------------------------- */

void test_subscribe_rules() {
    World w;
    static ol_gameplay_handler h = [](void*, const ol_gameplay_event*, void*) noexcept { return 0; };
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.sub", [](Tables& t) {
                 ol_gameplay_sub sub {};
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_FRAME, 0, h, nullptr, &sub), OL_OK);
                 CHECK(sub.value != 0);
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_FRAME, 5, h, nullptr, &sub), OL_ERR_CONFLICT);
                 int other = 0;
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_FRAME, 0, h, &other, &sub), OL_OK);
                 CHECK_EQ(t.gp->subscribe(t.self, 200u, 0, h, nullptr, &sub), OL_ERR_NOT_FOUND);
                 CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_FRAME, 0, nullptr, nullptr, &sub),
                          OL_ERR_INVALID_ARG);
                 /* 64 per plugin: two used */
                 static int keys[OL_GAMEPLAY_MAX_SUBSCRIPTIONS];
                 ol_result last = OL_OK;
                 uint32_t ok = 2;
                 for (uint32_t i = 0; i < OL_GAMEPLAY_MAX_SUBSCRIPTIONS; ++i) {
                     last = t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_FRAME, 0, h, &keys[i], &sub);
                     if (last == OL_OK) ++ok;
                 }
                 CHECK_EQ(ok, OL_GAMEPLAY_MAX_SUBSCRIPTIONS);
                 CHECK_EQ(last, OL_ERR_LIMIT);
                 return OL_OK;
             }),
             OL_OK);
    /* outside load and off any game thread */
    Tables& t = PluginSlot<0>::tables;
    ol_gameplay_sub sub {};
    std::thread([&] { CHECK_EQ(t.gp->subscribe(t.self, OL_GAMEPLAY_EV_GAME_DESTROY, 0, h, nullptr, &sub),
                               OL_ERR_WRONG_THREAD); }).join();
}

void test_handler_order() {
    World w;
    static std::vector<std::string> order;
    order.clear();
    static Handlers ha, hb;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.order.a", [](Tables& t) {
                 ha.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 10, [](auto, auto) { order.push_back("a10"); return 0; });
                 ha.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { order.push_back("a0-1"); return 0; });
                 ha.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { order.push_back("a0-2"); return 0; });
                 return OL_OK;
             }),
             OL_OK);
    CHECK_EQ(PluginSlot<1>::install(w.server, "conf.order.b", [](Tables& t) {
                 hb.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { order.push_back("b0"); return 0; });
                 hb.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, -5, [](auto, auto) { order.push_back("b-5"); return 0; });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    order.clear();
    CHECK_EQ(w.server.stepFrame(w.game), OL_OK);
    std::vector<std::string> want {"b-5", "a0-1", "a0-2", "b0", "a10"};
    CHECK(order == want);
}

void test_event_header() {
    World w;
    static Handlers hs;
    static uint32_t seenFrame = 0, seenFlags = 99, seenId = 0, seenSize = 0;
    static uint64_t seenGame = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.header", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void* out) {
                     seenFrame = e->frame;
                     seenFlags = e->flags;
                     seenId = e->eventId;
                     seenSize = e->structSize;
                     seenGame = e->game.value;
                     CHECK(out == nullptr);
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 0, [](const ol_gameplay_event* e, void* out) {
                     CHECK_EQ(e->flags, OL_GAMEPLAY_EVF_MODIFY | OL_GAMEPLAY_EVF_VETO);
                     CHECK(out != nullptr);
                     CHECK_EQ(static_cast<ol_chat_out*>(out)->out.structSize, (uint32_t)sizeof(ol_chat_out));
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    w.server.stepFrame(w.game, 3);
    CHECK_EQ(seenFrame, 3u);
    CHECK_EQ(seenFlags, 0u);
    CHECK_EQ(seenId, OL_GAMEPLAY_EV_GAME_FRAME);
    CHECK_EQ(seenSize, (uint32_t)sizeof(ol_ev_game_frame));
    CHECK_EQ(seenGame, w.game.value);
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "hi", nullptr), OL_OK);
}

void test_unsubscribe() {
    World w;
    static Handlers hs;
    static int calls = 0;
    static ol_gameplay_sub sub {};
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.unsub", [](Tables& t) {
                 return hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { ++calls; return 0; }, &sub);
             }),
             OL_OK);
    w.start();
    calls = 0;
    w.server.stepFrame(w.game);
    CHECK_EQ(calls, 1);
    Tables& t = PluginSlot<0>::tables;
    CHECK_EQ(t.gp->unsubscribe(t.self, sub), OL_OK);
    w.server.stepFrame(w.game);
    CHECK_EQ(calls, 1);
    CHECK_EQ(t.gp->unsubscribe(t.self, sub), OL_ERR_STALE_HANDLE);
    CHECK_EQ(t.gp->unsubscribe(t.self, ol_gameplay_sub {0}), OL_ERR_INVALID_ARG);
}

void test_subscribe_from_handler_applies_next_dispatch() {
    World w;
    static Handlers hs;
    static int late = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.late", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) {
                     static bool once = false;
                     if (!once) {
                         once = true;
                         CHECK_EQ(hs.subscribe(PluginSlot<0>::tables, OL_GAMEPLAY_EV_GAME_FRAME, 100,
                                               [](auto, auto) { ++late; return 0; }),
                                  OL_OK);
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    w.server.stepFrame(w.game);
    CHECK_EQ(late, 0);
    w.server.stepFrame(w.game);
    CHECK_EQ(late, 1);
}

/* ---- decisions ------------------------------------------------------------- */

void test_decision_modify_chain() {
    World w;
    static Handlers hs;
    static std::string secondSaw;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.chain", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 0, [](const ol_gameplay_event*, void* o) {
                     auto* out = static_cast<ol_chat_out*>(o);
                     std::strcpy(out->text, "first");
                     out->len = 5;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 1, [](const ol_gameplay_event* e, void* o) {
                     auto* ev = reinterpret_cast<const ol_ev_chat*>(e);
                     auto* out = static_cast<ol_chat_out*>(o);
                     secondSaw.assign(out->text, out->len);
                     CHECK_EQ(std::string(ev->text, ev->len), std::string("raw text"));
                     std::strcpy(out->text + out->len, "+second");
                     out->len += 7;
                     return OL_DECISION_MODIFY;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    std::string sent;
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "raw text", &sent), OL_OK);
    CHECK(secondSaw == "first");
    CHECK(sent == "first+second");
    auto lines = w.server.chatLines(w.game);
    CHECK(lines.size() == 1 && lines[0].text == "first+second");
}

void test_decision_veto_stops_chain() {
    World w;
    static Handlers hs;
    static int after = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.veto", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_chat_out*>(o)->out.reason = 42;
                     return OL_DECISION_VETO;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 1, [](auto, auto) { ++after; return 0; });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "spam", nullptr), OL_ERR_DENIED);
    CHECK_EQ(after, 0);
    CHECK(w.server.chatLines(w.game).empty());
    CHECK_EQ(w.server.faultCount(PluginSlot<0>::tables.self), 0u);
}

void test_decision_not_allowed_is_fault() {
    World w;
    static Handlers hs;
    static int frames = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.badshape", [](Tables& t) {
                 /* GAME_FRAME is notify only: MODIFY and VETO are faults */
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) {
                     ++frames;
                     return frames == 1 ? OL_DECISION_MODIFY : OL_DECISION_VETO;
                 });
                 /* EXPERIENCE is modify only: a veto is a fault and changes nothing */
                 hs.subscribe(t, OL_GAMEPLAY_EV_EXPERIENCE, 0, [](auto, auto) { return OL_DECISION_VETO; });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    w.server.stepFrame(w.game, 2);
    CHECK_EQ(w.server.faultCount(PluginSlot<0>::tables.self), 2u);
    uint32_t got = 0;
    CHECK_EQ(w.server.grantExperience(w.game, w.player, 100, ol_unit_ref {OL_UNIT_NONE, 0}, &got), OL_OK);
    CHECK_EQ(got, 100u);
    CHECK_EQ(w.server.faultCount(PluginSlot<0>::tables.self), 3u);
}

void test_decision_invalid_modify_rejected() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.badmod", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_DAMAGE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_damage_out*>(o)->amount[0] = -5; /* negative damage: invalid */
                     return OL_DECISION_MODIFY;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    MonsterConfig mc;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    DamageRequest dr;
    dr.attacker = w.playerRef();
    dr.defender = m;
    dr.amount[0] = OL_TO_FIXED(10);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK_EQ(res.total, OL_TO_FIXED(10));
    CHECK_EQ(w.server.faultCount(PluginSlot<0>::tables.self), 1u);
}

void test_fault_limit_disables_plugin() {
    Options o;
    o.faultLimit = 3;
    World w(o);
    static Handlers hs;
    static int calls = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.faulty", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { ++calls; return 77; });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    calls = 0;
    w.server.stepFrame(w.game, 10);
    CHECK_EQ(calls, 3);
    CHECK(w.server.faulted(PluginSlot<0>::tables.self));
    Tables& t = PluginSlot<0>::tables;
    ol_game_info gi {};
    gi.structSize = sizeof(gi);
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &gi), OL_ERR_FAULTED);
}

/* ---- actions --------------------------------------------------------------- */

ol_act_send_chat chatAction(uint32_t player, const char* text) {
    ol_act_send_chat a {};
    a.structSize = sizeof(a);
    a.actionId = OL_GAMEPLAY_ACT_SEND_CHAT;
    a.playerId = player;
    a.len = (uint32_t)std::strlen(text);
    std::strcpy(a.text, text);
    return a;
}

void test_action_applies_at_safe_point() {
    World w;
    static Handlers hs;
    static size_t linesDuring = 99;
    static World* world = nullptr;
    world = &w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.action", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     if (e->frame == 1) {
                         auto a = chatAction(0, "server says hi");
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &a), OL_OK);
                         linesDuring = world->server.chatLines(e->game).size();
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    w.server.stepFrame(w.game);
    CHECK_EQ(linesDuring, (size_t)0);
    auto lines = w.server.chatLines(w.game);
    CHECK(lines.size() == 1 && lines[0].text == "server says hi" && lines[0].pluginId == "conf.action");
}

void test_action_checks_and_limits() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.limits", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     if (e->frame != 1) return 0;
                     Tables& tt = PluginSlot<0>::tables;
                     auto a = chatAction(0, "x");
                     /* struct size, id mismatch, unknown id, bad request */
                     auto small = a;
                     small.structSize = 8;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &small),
                              OL_ERR_BAD_STRUCT_SIZE);
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_DROP_PLAYER, &a),
                              OL_ERR_INVALID_ARG);
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, 9999u, &a), OL_ERR_NOT_FOUND);
                     auto empty = chatAction(0, "");
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &empty),
                              OL_ERR_INVALID_ARG);
                     auto nobody = chatAction(4242, "x");
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &nobody),
                              OL_ERR_NOT_FOUND);
                     /* 16 per call */
                     uint32_t ok = 0;
                     ol_result last = OL_OK;
                     for (int i = 0; i < 20; ++i) {
                         last = tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &a);
                         if (last == OL_OK) ++ok;
                     }
                     CHECK_EQ(ok, OL_GAMEPLAY_MAX_ACTIONS_PER_CALL);
                     CHECK_EQ(last, OL_ERR_LIMIT);
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    w.server.stepFrame(w.game);
    CHECK_EQ(w.server.chatLines(w.game).size(), (size_t)OL_GAMEPLAY_MAX_ACTIONS_PER_CALL);
}

void test_action_pending_limits() {
    World w;
    static Handlers hs;
    static std::vector<ol_result> spawnResults;
    static uint32_t chatOk = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.pending", [](Tables& t) {
                 /* many dispatches inside one frame: STAT_CHANGED from the driver */
                 hs.subscribe(t, OL_GAMEPLAY_EV_STAT_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     auto a = chatAction(0, "p");
                     for (int i = 0; i < 4; ++i)
                         if (tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &a) == OL_OK) ++chatOk;
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_STATE_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     ol_spawn_monster sm {};
                     sm.structSize = sizeof(sm);
                     sm.classId = 5;
                     sm.playerId = 1;
                     for (int i = 0; i < 10; ++i)
                         spawnResults.push_back(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_MONSTER, &sm));
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    for (uint32_t i = 0; i < 20; ++i) w.server.setStat(w.game, w.playerRef(), 0, 0, (int32_t)i);
    CHECK_EQ(chatOk, OL_GAMEPLAY_MAX_PENDING_ACTIONS);
    CHECK_EQ(w.server.pendingActions(w.game, PluginSlot<0>::tables.self), OL_GAMEPLAY_MAX_PENDING_ACTIONS);
    w.server.stepFrame(w.game);
    CHECK_EQ(w.server.pendingActions(w.game, PluginSlot<0>::tables.self), 0u);
    CHECK_EQ(w.server.chatLines(w.game).size(), (size_t)OL_GAMEPLAY_MAX_PENDING_ACTIONS);
    /* spawning actions: 8 pending */
    w.server.applyState(w.game, w.playerRef(), 3, 0);
    uint32_t spawnOk = 0;
    for (ol_result r : spawnResults)
        if (r == OL_OK) ++spawnOk;
    CHECK_EQ(spawnOk, OL_GAMEPLAY_MAX_PENDING_SPAWNS);
    CHECK_EQ(spawnResults.back(), OL_ERR_LIMIT);
}

void test_action_survives_veto() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.vetoact", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     auto a = chatAction(0, "please be nice");
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &a), OL_OK);
                     return OL_DECISION_VETO;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "bad word", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    auto lines = w.server.chatLines(w.game);
    CHECK(lines.size() == 1 && lines[0].text == "please be nice");
}

void test_unload_removes_everything() {
    World w;
    static Handlers hs;
    static int calls = 0;
    ol_plugin p {};
    CHECK_EQ(PluginSlot<0>::install(
                 w.server, "conf.unload",
                 [](Tables& t) {
                     hs.subscribe(t, OL_GAMEPLAY_EV_STAT_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                         ++calls;
                         Tables& tt = PluginSlot<0>::tables;
                         auto a = chatAction(0, "never");
                         tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SEND_CHAT, &a);
                         return 0;
                     });
                     return OL_OK;
                 },
                 0, 0, &p),
             OL_OK);
    w.start();
    w.server.setStat(w.game, w.playerRef(), 1, 0, 5);
    CHECK_EQ(calls, 1);
    CHECK_EQ(w.server.pendingActions(w.game, p), 1u);
    CHECK_EQ(w.server.unloadPlugin(p), OL_OK);
    CHECK_EQ(PluginSlot<0>::unloads, 1);
    CHECK_EQ(w.server.pendingActions(w.game, p), 0u);
    w.server.stepFrame(w.game);
    CHECK(w.server.chatLines(w.game).empty());
    w.server.setStat(w.game, w.playerRef(), 1, 0, 6);
    CHECK_EQ(calls, 1);
    CHECK_EQ(w.server.unloadPlugin(p), OL_ERR_STALE_HANDLE);
}

void test_load_failure_rolls_back() {
    World w;
    static Handlers hs;
    static int calls = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.fail", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](auto, auto) { ++calls; return 0; });
                 uint32_t id = 0;
                 t.reg->registerState(t.self, "doomed_state", &id, nullptr);
                 return (ol_result)OL_ERR_INTERNAL;
             }),
             OL_ERR_INTERNAL);
    CHECK_EQ(PluginSlot<0>::unloads, 0);
    w.start();
    w.server.stepFrame(w.game);
    CHECK_EQ(calls, 0);
    CHECK_EQ(PluginSlot<1>::install(w.server, "conf.after", [](Tables& t) {
                 uint32_t id = 0;
                 CHECK_EQ(t.reg->resolveByName(t.self, "doomed_state", &id), OL_ERR_NOT_FOUND);
                 return OL_OK;
             }),
             OL_OK);
}

/* ---- threads, handles, queries ---------------------------------------------- */

void test_wrong_thread_and_adopt() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.thread", [](Tables&) { return OL_OK; }), OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    ol_game_info gi {};
    gi.structSize = sizeof(gi);
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &gi), OL_OK);
    std::thread([&] {
        ol_game_info g2 {};
        g2.structSize = sizeof(g2);
        CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &g2), OL_ERR_WRONG_THREAD);
        CHECK_EQ(w.server.stepFrame(w.game), OL_ERR_WRONG_THREAD);
        /* enumGames is ANY */
        ol_game games[4];
        uint32_t n = 0;
        CHECK_EQ(t.gp->enumGames(t.self, games, 4, &n), OL_OK);
        CHECK_EQ(n, 1u);
        CHECK_EQ(w.server.adoptGame(w.game), OL_OK);
        CHECK_EQ(w.server.stepFrame(w.game), OL_OK);
        CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &g2), OL_OK);
        CHECK_EQ(g2.frame, 1u);
    }).join();
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &gi), OL_ERR_WRONG_THREAD);
    CHECK_EQ(w.server.adoptGame(w.game), OL_OK);
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &gi), OL_OK);
}

void test_stale_and_bad_handles() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.stale", [](Tables&) { return OL_OK; }), OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    ol_game_info gi {};
    gi.structSize = sizeof(gi);
    CHECK_EQ(t.gp->getGameInfo(t.self, ol_game {0}, &gi), OL_ERR_INVALID_ARG);
    CHECK_EQ(t.gp->getGameInfo(t.self, ol_game {w.game.value + 1000}, &gi), OL_ERR_NOT_FOUND);
    ol_game old = w.game;
    CHECK_EQ(w.server.destroyGame(w.game), OL_OK);
    CHECK_EQ(t.gp->getGameInfo(t.self, old, &gi), OL_ERR_STALE_HANDLE);
    CHECK_EQ(w.server.stepFrame(old), OL_ERR_STALE_HANDLE);
    ol_game fresh {};
    GameConfig gc;
    CHECK_EQ(w.server.createGame(gc, &fresh), OL_OK);
    CHECK(fresh.value != old.value);
    /* a stale plugin handle */
    CHECK_EQ(t.gp->getGameInfo(ol_plugin {0}, fresh, &gi), OL_ERR_INVALID_ARG);
    CHECK_EQ(t.gp->getGameInfo(ol_plugin {0x7FFFFFFFFFFFull}, fresh, &gi), OL_ERR_INVALID_ARG);
    ol_plugin gone = t.self;
    CHECK_EQ(w.server.unloadPlugin(gone), OL_OK);
    CHECK_EQ(t.gp->getGameInfo(gone, fresh, &gi), OL_ERR_STALE_HANDLE);
}

void test_out_copy_conventions() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.outcopy", [](Tables&) { return OL_OK; }), OL_OK);
    w.start();
    openloader::server_ref::PlayerConfig pc;
    pc.name = "bob";
    uint32_t bob = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &bob), OL_OK);
    Tables& t = PluginSlot<0>::tables;

    /* a struct smaller than the current one: filled up to its size */
    struct SmallInfo {
        uint32_t structSize, difficulty, gameFlags, mapSeed;
    } small {};
    small.structSize = sizeof(small);
    small.mapSeed = 0xDEAD;
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, reinterpret_cast<ol_game_info*>(&small)), OL_OK);
    CHECK_EQ(small.structSize, (uint32_t)sizeof(small));
    CHECK_EQ(small.mapSeed, 77u);
    ol_game_info bad {};
    bad.structSize = 2;
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &bad), OL_ERR_BAD_STRUCT_SIZE);
    CHECK(t.lastDetail().size() > 0);

    /* arrays: min(cap, total), count = total, TOO_SMALL */
    uint32_t ids[4] = {};
    uint32_t n = 0;
    CHECK_EQ(t.gp->enumPlayers(t.self, w.game, ids, 1, &n), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(n, 2u);
    CHECK_EQ(ids[0], w.player);
    CHECK_EQ(ids[1], 0u);
    CHECK_EQ(t.gp->enumPlayers(t.self, w.game, nullptr, 0, &n), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(t.gp->enumPlayers(t.self, w.game, ids, 4, &n), OL_OK);
    CHECK(n == 2 && ids[1] == bob);

    /* text: TOO_SMALL with the needed length */
    char buf[4];
    size_t len = 0;
    CHECK_EQ(t.host->getBackendName(t.self, w.game, buf, sizeof(buf), &len), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(len, std::strlen(kBackendName));
    char full[32];
    CHECK_EQ(t.host->getBackendName(t.self, w.game, full, sizeof(full), &len), OL_OK);
    CHECK(std::string(full) == kBackendName);
}

void test_game_queries_and_relations() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.queries", [](Tables&) { return OL_OK; }), OL_OK);
    w.start();
    openloader::server_ref::PlayerConfig pc;
    pc.name = "carol";
    pc.classId = 3;
    pc.level = 12;
    uint32_t carol = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &carol), OL_OK);
    Tables& t = PluginSlot<0>::tables;
    ol_player_view pv {};
    pv.structSize = sizeof(pv);
    CHECK_EQ(t.gp->getPlayer(t.self, w.game, carol, &pv), OL_OK);
    CHECK(std::string(pv.name) == "carol");
    CHECK_EQ(pv.classId, 3u);
    CHECK_EQ(pv.level, 12u);
    CHECK_EQ(pv.partyId, OL_NO_PARTY);
    CHECK_EQ(t.gp->getPlayer(t.self, w.game, 999, &pv), OL_ERR_NOT_FOUND);

    uint32_t flags = 0;
    CHECK_EQ(t.gp->getRelation(t.self, w.game, w.player, carol, &flags), OL_OK);
    CHECK_EQ(flags, 0u);
    CHECK_EQ(w.server.setParty(w.game, w.player, 7, false), OL_OK);
    CHECK_EQ(w.server.setParty(w.game, carol, 7, true), OL_OK);
    CHECK_EQ(w.server.setRelation(w.game, w.player, carol, OL_RELATION_LOOT), OL_OK);
    CHECK_EQ(t.gp->getRelation(t.self, w.game, w.player, carol, &flags), OL_OK);
    CHECK_EQ(flags, OL_RELATION_SAME_PARTY | OL_RELATION_LEADER | OL_RELATION_LOOT);
    CHECK_EQ(t.gp->getRelation(t.self, w.game, carol, w.player, &flags), OL_OK);
    CHECK_EQ(flags, OL_RELATION_SAME_PARTY);

    ol_game_info gi {};
    gi.structSize = sizeof(gi);
    CHECK_EQ(t.gp->getGameInfo(t.self, w.game, &gi), OL_OK);
    CHECK_EQ(gi.playerCount, 2u);
    CHECK(std::string(gi.name) == "conformance");
}

void test_join_veto_and_limits() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.join", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_CLIENT_JOIN, 0, [](const ol_gameplay_event* e, void*) {
                     auto* j = reinterpret_cast<const ol_ev_client_join*>(e);
                     return std::string(j->name) == "banned" ? OL_DECISION_VETO : OL_DECISION_OBSERVE;
                 });
                 return OL_OK;
             }),
             OL_OK);
    GameConfig gc;
    gc.maxPlayers = 2;
    CHECK_EQ(w.server.createGame(gc, &w.game), OL_OK);
    openloader::server_ref::PlayerConfig pc;
    uint32_t id = 0;
    pc.name = "banned";
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &id), OL_ERR_DENIED);
    pc.name = "a";
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &id), OL_OK);
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &id), OL_ERR_CONFLICT);
    pc.name = "b";
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &id), OL_OK);
    pc.name = "c";
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &id), OL_ERR_LIMIT);
}

void test_random_streams() {
    auto draw = [](const char* pluginId, uint32_t seed) {
        World w;
        static std::vector<uint32_t> values;
        values.clear();
        CHECK_EQ(PluginSlot<0>::install(w.server, pluginId, [](Tables&) { return OL_OK; }), OL_OK);
        GameConfig gc;
        gc.mapSeed = seed;
        CHECK_EQ(w.server.createGame(gc, &w.game), OL_OK);
        Tables& t = PluginSlot<0>::tables;
        for (int i = 0; i < 5; ++i) {
            uint32_t v = 0;
            CHECK_EQ(t.gp->nextRandom(t.self, w.game, &v), OL_OK);
            values.push_back(v);
        }
        return values;
    };
    auto a = draw("conf.rng.a", 1);
    auto a2 = draw("conf.rng.a", 1);
    auto b = draw("conf.rng.b", 1);
    auto a3 = draw("conf.rng.a", 2);
    CHECK(a == a2);
    CHECK(a != b);
    CHECK(a != a3);
    CHECK(a[0] != a[1]);
}

/* ---- the host backend table --------------------------------------------- */

void test_backend_table() {
    World w;
    static Handlers hs;
    static int creates = 0, joins = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.backend", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_CREATE, 0, [](auto, auto) { ++creates; return 0; });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CLIENT_JOIN, 0, [](auto, auto) { ++joins; return 0; });
                 return OL_OK;
             }),
             OL_OK);
    const ol_gameplay_backend* be = w.server.backend();
    CHECK_EQ(be->version, OL_GAMEPLAY_BACKEND_VERSION);
    ol_ev_game_create gc {};
    gc.header.structSize = sizeof(gc);
    gc.mapSeed = 9;
    std::strcpy(gc.name, "external");
    ol_game game {0x5000};
    CHECK_EQ(be->onGameCreate(be->userData, game, &gc), OL_OK);
    CHECK_EQ(creates, 1);
    CHECK_EQ(be->onGameCreate(be->userData, game, &gc), OL_ERR_CONFLICT);
    ol_ev_client_join cj {};
    cj.header.structSize = sizeof(cj);
    cj.playerId = 40;
    cj.level = 5;
    std::strcpy(cj.name, "remote");
    CHECK_EQ(be->onClientJoin(be->userData, game, &cj), OL_OK);
    CHECK_EQ(joins, 1);
    ol_player_view pv {};
    pv.structSize = sizeof(pv);
    CHECK_EQ(be->getPlayer(be->userData, game, 40, &pv), OL_OK);
    CHECK(std::string(pv.name) == "remote");
    /* a host-side event and a host action */
    ol_ev_game_frame fr {};
    fr.header.structSize = sizeof(fr);
    CHECK_EQ(be->dispatchEvent(be->userData, game, OL_GAMEPLAY_EV_GAME_FRAME, &fr.header, nullptr), OL_OK);
    CHECK_EQ(be->dispatchEvent(be->userData, game, 77777u, &fr.header, nullptr), OL_ERR_INVALID_ARG);
    auto a = chatAction(0, "from the host");
    CHECK_EQ(be->submitAction(be->userData, game, OL_GAMEPLAY_ACT_SEND_CHAT, &a), OL_OK);
    CHECK_EQ(be->onGameFrame(be->userData, game, 1), OL_OK);
    auto lines = w.server.chatLines(game);
    CHECK(lines.size() == 1 && lines[0].text == "from the host" && lines[0].pluginId.empty());
    ol_game_info gi {};
    gi.structSize = sizeof(gi);
    CHECK_EQ(be->getGameInfo(be->userData, game, &gi), OL_OK);
    CHECK(gi.frame == 1 && gi.mapSeed == 9 && gi.playerCount == 1);
    uint32_t v1 = 0, v2 = 0;
    CHECK_EQ(be->nextRandom(be->userData, game, 3, &v1), OL_OK);
    CHECK_EQ(be->nextRandom(be->userData, game, 3, &v2), OL_OK);
    CHECK(v1 != v2);
    CHECK_EQ(be->onClientLeave(be->userData, game, 40, OL_LEAVE_DROP), OL_OK);
    CHECK_EQ(be->onGameDestroy(be->userData, game, OL_GAME_END_EMPTY), OL_OK);
    CHECK_EQ(be->getGameInfo(be->userData, game, &gi), OL_ERR_STALE_HANDLE);
    /* a game the server creates itself never reuses that value */
    ol_game mine {};
    GameConfig cfg;
    CHECK_EQ(w.server.createGame(cfg, &mine), OL_OK);
    CHECK(mine.value > game.value);
}

void test_lifecycle_events_order() {
    World w;
    static Handlers hs;
    static std::vector<uint32_t> seen;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.lifecycle", [](Tables& t) {
                 for (uint32_t id : {OL_GAMEPLAY_EV_GAME_CREATE, OL_GAMEPLAY_EV_GAME_SETTINGS, OL_GAMEPLAY_EV_CLIENT_JOIN,
                                     OL_GAMEPLAY_EV_LOAD, OL_GAMEPLAY_EV_AREA_ENTER, OL_GAMEPLAY_EV_SAVE,
                                     OL_GAMEPLAY_EV_AREA_EXIT, OL_GAMEPLAY_EV_CLIENT_LEAVE, OL_GAMEPLAY_EV_GAME_DESTROY})
                     hs.subscribe(t, id, 0, [](const ol_gameplay_event* e, void*) {
                         seen.push_back(e->eventId);
                         return 0;
                     });
                 return OL_OK;
             }),
             OL_OK);
    GameConfig gc;
    gc.defaultWorld = true;
    CHECK_EQ(w.server.createGame(gc, &w.game), OL_OK);
    openloader::server_ref::PlayerConfig pc;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &w.player), OL_OK);
    CHECK_EQ(w.server.leavePlayer(w.game, w.player, OL_LEAVE_QUIT), OL_OK);
    CHECK_EQ(w.server.destroyGame(w.game, OL_GAME_END_EMPTY), OL_OK);
    std::vector<uint32_t> want {OL_GAMEPLAY_EV_GAME_CREATE, OL_GAMEPLAY_EV_GAME_SETTINGS, OL_GAMEPLAY_EV_CLIENT_JOIN,
                                OL_GAMEPLAY_EV_LOAD,        OL_GAMEPLAY_EV_AREA_ENTER,    OL_GAMEPLAY_EV_SAVE,
                                OL_GAMEPLAY_EV_AREA_EXIT,   OL_GAMEPLAY_EV_CLIENT_LEAVE,  OL_GAMEPLAY_EV_GAME_DESTROY};
    CHECK(seen == want);
}

void test_core_api_basics() {
    World w;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.core", [](Tables& t) {
                 CHECK_EQ(t.api->version, OL_API_VERSION);
                 uint64_t caps = 0;
                 CHECK_EQ(t.api->getCapabilities(t.self, &caps), OL_OK);
                 CHECK((caps & OL_CAP_GAMEPLAY) != 0);
                 return OL_OK;
             }),
             OL_OK);
    CHECK_EQ(PluginSlot<1>::install(w.server, "conf.core", [](Tables&) { return OL_OK; }), OL_ERR_CONFLICT);
    CHECK_EQ(PluginSlot<2>::install(w.server, "bad id!", [](Tables&) { return OL_OK; }), OL_ERR_INVALID_ARG);
    Tables& t = PluginSlot<0>::tables;
    w.start();
    t.host->gameLog(t.self, w.game, OL_LOG_WARN, "a game log line");
    bool found = false;
    for (const auto& l : w.server.logLines())
        if (l.text == "a game log line" && l.pluginId == "conf.core" && l.game == w.game.value) found = true;
    CHECK(found);
}

/* ---- Service leases [LH-08] ----------------------------------------------- */

struct LeaseLog {
    std::vector<std::string> order;       /* "unload:A", "withdrawn:B:<name>", ... */
    ol_service service {};
    ol_lease lease {};
    const ol_core_api* holderApi = nullptr;
    ol_plugin holder {};
    bool releaseOnWithdraw = false;
};
LeaseLog g_lease;
const int kServiceTable = 42; /* any table: the core only hands the pointer on */

void OL_CALL onWithdrawn(const ol_event* event, void*) noexcept {
    const auto* e = reinterpret_cast<const ol_event_service*>(event);
    g_lease.order.push_back(std::string("withdrawn:B:") + e->name);
    if (g_lease.releaseOnWithdraw) CHECK_EQ(g_lease.holderApi->releaseService(g_lease.holder, g_lease.lease), OL_OK);
}

/* A publishes "ref.leased"; B acquires it and listens for the withdrawal. */
void installLeasePair(Server& server, ol_plugin* a, ol_plugin* b) {
    g_lease = LeaseLog {};
    CHECK_EQ(PluginSlot<1>::install(server, "lease.a", [](Tables& t) -> ol_result {
        return t.api->publishService(t.self, "ref.leased", OL_MAKE_VERSION(1, 2), &kServiceTable, &g_lease.service);
    }, 0, 0, a), OL_OK);
    PluginSlot<1>::onUnload = [] { g_lease.order.push_back("unload:A"); };
    CHECK_EQ(PluginSlot<2>::install(server, "lease.b", [](Tables& t) -> ol_result {
        const void* table = nullptr;
        ol_subscription sub {};
        g_lease.holderApi = t.api;
        g_lease.holder = t.self;
        ol_result r = t.api->acquireService(t.self, "ref.leased", OL_MAKE_VERSION(1, 0), &g_lease.lease, &table);
        if (r != OL_OK) return r;
        if (table != &kServiceTable) return OL_ERR_INTERNAL;
        return t.api->subscribe(t.self, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, onWithdrawn, nullptr, &sub);
    }, 0, 0, b), OL_OK);
    PluginSlot<2>::onUnload = [] { g_lease.order.push_back("unload:B"); };
}

void test_lease_holder_unload_releases() {
    Server server;
    ol_plugin a {}, b {};
    installLeasePair(server, &a, &b);
    const ol_core_api* api = server.coreApi();

    /* the publisher cannot release a lease it does not hold */
    CHECK_EQ(api->releaseService(a, g_lease.lease), OL_ERR_STALE_HANDLE);

    /* (a) B unloads: its lease goes with it, and A's unpublish succeeds */
    CHECK_EQ(server.unloadPlugin(b), OL_OK);
    CHECK_EQ(api->unpublishService(a, g_lease.service, 0), OL_OK);
    CHECK(g_lease.order == std::vector<std::string>({"unload:B"})); /* no lease left: no withdrawal event */
    CHECK_EQ(api->unpublishService(a, g_lease.service, 0), OL_ERR_STALE_HANDLE);
    CHECK_EQ(server.unloadPlugin(a), OL_OK);
}

void test_lease_unpublish_waits_and_withdraws() {
    Server server;
    ol_plugin a {}, b {};
    installLeasePair(server, &a, &b);
    const ol_core_api* api = server.coreApi();

    /* withdrawn: B hears it once; the lease stays, so OL_ERR_BUSY */
    CHECK_EQ(api->unpublishService(a, g_lease.service, 0), OL_ERR_BUSY);
    CHECK(g_lease.order == std::vector<std::string>({"withdrawn:B:ref.leased"}));
    ol_detail d {};
    d.structSize = sizeof(d);
    CHECK_EQ(api->getLastDetail(a, &d), OL_OK);
    CHECK_EQ(d.code, OL_ERR_BUSY);
    CHECK_EQ(d.serviceId, static_cast<uint32_t>(OL_SERVICE_CORE));
    /* no new acquisitions while withdrawn */
    ol_lease other {};
    const void* table = nullptr;
    CHECK_EQ(api->acquireService(b, "ref.leased", OL_MAKE_VERSION(1, 0), &other, &table), OL_ERR_NOT_FOUND);

    /* timeoutMs is honoured: a release on another thread ends the wait */
    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK_EQ(api->releaseService(b, g_lease.lease), OL_OK);
    });
    CHECK_EQ(api->unpublishService(a, g_lease.service, 5000), OL_OK);
    releaser.join();
    CHECK_EQ(g_lease.order.size(), 1u); /* the event is raised once */
    CHECK_EQ(api->releaseService(b, g_lease.lease), OL_ERR_STALE_HANDLE);
    server.unloadAll();
}

void test_lease_released_in_withdraw_handler() {
    Server server;
    ol_plugin a {}, b {};
    installLeasePair(server, &a, &b);
    g_lease.releaseOnWithdraw = true;
    CHECK_EQ(server.coreApi()->unpublishService(a, g_lease.service, 0), OL_OK);
    CHECK(g_lease.order == std::vector<std::string>({"withdrawn:B:ref.leased"}));
    server.unloadAll();
}

void test_lease_publisher_unload_drains_holders() {
    Server server;
    ol_plugin a {}, b {};
    installLeasePair(server, &a, &b);

    /* (b) A unloads first: B hears the withdrawal, B is unloaded, then A */
    CHECK_EQ(server.unloadPlugin(a), OL_OK);
    CHECK(g_lease.order == std::vector<std::string>({"withdrawn:B:ref.leased", "unload:B", "unload:A"}));
    CHECK_EQ(PluginSlot<1>::unloads, 1);
    CHECK_EQ(PluginSlot<2>::unloads, 1);
    CHECK_EQ(server.unloadPlugin(b), OL_ERR_STALE_HANDLE); /* already unloaded */
    CHECK_EQ(server.unloadPlugin(a), OL_ERR_STALE_HANDLE);
    server.unloadAll(); /* nothing left to do */
    CHECK_EQ(PluginSlot<2>::unloads, 1);
}

const Case kCases[] = {
    {"lease_holder_unload_releases", test_lease_holder_unload_releases},
    {"lease_unpublish_waits_and_withdraws", test_lease_unpublish_waits_and_withdraws},
    {"lease_released_in_withdraw_handler", test_lease_released_in_withdraw_handler},
    {"lease_publisher_unload_drains_holders", test_lease_publisher_unload_drains_holders},
    {"services_all_areas", test_services_all_areas},
    {"services_area_subset", test_services_area_subset},
    {"services_no_gameplay_capability", test_services_no_gameplay_capability},
    {"subscribe_rules", test_subscribe_rules},
    {"handler_order", test_handler_order},
    {"event_header", test_event_header},
    {"unsubscribe", test_unsubscribe},
    {"subscribe_from_handler", test_subscribe_from_handler_applies_next_dispatch},
    {"decision_modify_chain", test_decision_modify_chain},
    {"decision_veto_stops_chain", test_decision_veto_stops_chain},
    {"decision_not_allowed_is_fault", test_decision_not_allowed_is_fault},
    {"decision_invalid_modify_rejected", test_decision_invalid_modify_rejected},
    {"fault_limit_disables_plugin", test_fault_limit_disables_plugin},
    {"action_applies_at_safe_point", test_action_applies_at_safe_point},
    {"action_checks_and_limits", test_action_checks_and_limits},
    {"action_pending_limits", test_action_pending_limits},
    {"action_survives_veto", test_action_survives_veto},
    {"unload_removes_everything", test_unload_removes_everything},
    {"load_failure_rolls_back", test_load_failure_rolls_back},
    {"wrong_thread_and_adopt", test_wrong_thread_and_adopt},
    {"stale_and_bad_handles", test_stale_and_bad_handles},
    {"out_copy_conventions", test_out_copy_conventions},
    {"game_queries_and_relations", test_game_queries_and_relations},
    {"join_veto_and_limits", test_join_veto_and_limits},
    {"random_streams", test_random_streams},
    {"backend_table", test_backend_table},
    {"lifecycle_events_order", test_lifecycle_events_order},
    {"core_api_basics", test_core_api_basics},
};

} // namespace

int main(int argc, char** argv) { return runCases(kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv); }
