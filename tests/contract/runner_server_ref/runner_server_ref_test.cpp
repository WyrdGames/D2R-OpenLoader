/* SPDX-License-Identifier: MIT
 * Contract: a real gameplay plugin library (samples/gameplay) loaded with
 * dlopen into server_ref, the Linux-native reference host, and driven like
 * a game server drives it. SAMPLE_GAMEPLAY_PATH names the built library. */
#include "../../conformance/gameplay/harness.h"

#ifndef SAMPLE_GAMEPLAY_PATH
#error "SAMPLE_GAMEPLAY_PATH must name the sample_gameplay library"
#endif

using namespace conformance;
using namespace openloader::server_ref;

namespace {

/* A probe plugin that reads what the sample registered and wrote. */
Tables& probe(Server& server) {
    CHECK_EQ(PluginSlot<0>::install(server, "runner.probe", [](Tables&) { return OL_OK; }), OL_OK);
    return PluginSlot<0>::tables;
}

ol_plugin loadSample(Server& server) {
    ol_plugin p {};
    CHECK_EQ(server.loadLibrary(SAMPLE_GAMEPLAY_PATH, &p), OL_OK);
    CHECK(p.value != 0);
    return p;
}

bool chatHas(const Server& s, ol_game g, const std::string& text, uint32_t playerId) {
    for (const auto& l : s.chatLines(g))
        if (l.text == text && l.playerId == playerId && l.pluginId == "sample.gameplay") return true;
    return false;
}

void killMonster(World& w, int32_t x) {
    MonsterConfig mc;
    mc.level = 2;
    mc.x = x;
    mc.y = 7;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    DamageRequest dr;
    dr.attacker = w.playerRef();
    dr.defender = m;
    dr.amount[0] = OL_TO_FIXED(1000);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(res.killed);
}

void test_load_and_registrations() {
    World w;
    ol_plugin p = loadSample(w.server);
    Tables& t = probe(w.server);
    ol_plugin_record info {};
    info.structSize = sizeof(info);
    CHECK_EQ(t.api->findPlugin(t.self, "sample.gameplay", &info), OL_OK);
    CHECK_EQ(info.state, (uint32_t)OL_PLUGIN_STATE_LOADED);
    CHECK_EQ(info.handle.value, p.value);
    uint32_t rage = 0, dbl = 0;
    CHECK_EQ(t.reg->resolveByName(t.self, "sample_rage", &rage), OL_OK);
    CHECK_EQ(t.reg->resolveByName(t.self, "plugin:sample_double", &dbl), OL_OK);
    w.start();
    int32_t r = 0;
    CHECK_EQ(w.server.runCalc(w.game, dbl, w.playerRef(), 0, 21, &r), OL_OK);
    CHECK_EQ(r, 42);
    bool logged = false;
    for (const auto& l : w.server.logLines())
        if (l.pluginId == "sample.gameplay" && l.text == "gameplay sample loaded") logged = true;
    CHECK(logged);
}

void test_greeting_and_chat_rules() {
    World w;
    loadSample(w.server);
    w.start("alice");
    CHECK(w.server.chatLines(w.game).empty()); /* actions wait for the safe point */
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "Welcome, alice. Type /kills or /stats.", w.player));

    std::string sent;
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "darn, darn it", &sent), OL_OK);
    CHECK(sent == "****, **** it");
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "all fine", &sent), OL_OK);
    CHECK(sent == "all fine");
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "/kills", &sent), OL_ERR_DENIED);
    w.server.setStat(w.game, w.playerRef(), 0, 0, 33);
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "/stats", &sent), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "You have 0 kills.", w.player));
    CHECK(chatHas(w.server, w.game, "Stat 0 is 33.", w.player));
    /* the commands themselves never went out as player chat */
    for (const auto& l : w.server.chatLines(w.game))
        if (l.pluginId.empty()) CHECK(l.text[0] != '/');
}

void test_kills_rewards_markers() {
    World w;
    loadSample(w.server);
    Tables& t = probe(w.server);
    w.start();
    uint32_t rage = 0;
    CHECK_EQ(t.reg->resolveByName(t.self, "sample_rage", &rage), OL_OK);
    for (int32_t i = 0; i < 3; ++i) killMonster(w, 10 + i);
    w.server.stepFrame(w.game);
    auto markers = w.server.markers(w.game);
    CHECK_EQ(markers.size(), (size_t)3);
    if (markers.size() == 3) {
        CHECK(markers[2].x == 12 && markers[2].y == 7 && markers[2].kind == OL_MARKER_CUSTOM);
        CHECK(markers[0].pluginId == "sample.gameplay");
    }
    uint32_t ids[8];
    uint32_t n = 0;
    CHECK_EQ(t.items->enumItems(t.self, w.game, w.playerRef(), ids, 8, &n), OL_OK);
    CHECK_EQ(n, 1u);
    ol_item_view iv {};
    iv.structSize = sizeof(iv);
    CHECK_EQ(t.items->getItem(t.self, w.game, ids[0], &iv), OL_OK);
    CHECK_EQ(iv.code, OL_ITEM_CODE('h', 'p', '1', ' '));
    ol_state_view sv {};
    sv.structSize = sizeof(sv);
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), rage, &sv), OL_OK);
    CHECK_EQ(sv.endFrame, 1u + 5u * OL_GAME_FRAMES_PER_SECOND);
    bool logged = false;
    for (const auto& l : w.server.logLines())
        if (l.pluginId == "sample.gameplay" && l.text == "reward potion queued" && l.game == w.game.value)
            logged = true;
    CHECK(logged);
    /* a monster killed by nobody in particular does not count */
    MonsterConfig mc;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    DamageRequest dr;
    dr.attacker = ol_unit_ref {OL_UNIT_NONE, 0};
    dr.defender = m;
    dr.amount[0] = OL_TO_FIXED(1000);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "/kills", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "You have 3 kills.", w.player));
}

void test_experience_bonus() {
    World w;
    loadSample(w.server);
    w.start();
    uint32_t xp = 0;
    CHECK_EQ(w.server.grantExperience(w.game, w.player, 500, ol_unit_ref {OL_UNIT_NONE, 0}, &xp), OL_OK);
    CHECK_EQ(xp, 550u);
}

void test_kills_follow_the_character() {
    World w;
    loadSample(w.server);
    w.start("hero");
    killMonster(w, 1);
    killMonster(w, 2);
    CHECK_EQ(w.server.leavePlayer(w.game, w.player), OL_OK);
    openloader::server_ref::PlayerConfig pc;
    pc.name = "hero";
    uint32_t again = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &again), OL_OK);
    CHECK_EQ(w.server.chat(w.game, again, 0, "/kills", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "You have 2 kills.", again));
    /* another character starts at zero */
    pc.name = "rookie";
    uint32_t rookie = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &rookie), OL_OK);
    CHECK_EQ(w.server.chat(w.game, rookie, 0, "/kills", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "You have 0 kills.", rookie));
}

void test_host_without_gameplay_skips_it() {
    Options o;
    o.gameplay = false;
    World w(o);
    ol_plugin p {};
    CHECK_EQ(w.server.loadLibrary(SAMPLE_GAMEPLAY_PATH, &p), OL_ERR_UNSUPPORTED);
    CHECK_EQ(p.value, 0u);
    Tables& t = probe(w.server);
    ol_plugin_record info {};
    info.structSize = sizeof(info);
    CHECK_EQ(t.api->findPlugin(t.self, "sample.gameplay", &info), OL_OK);
    CHECK_EQ(info.state, (uint32_t)OL_PLUGIN_STATE_SKIPPED);
}

void test_host_with_fewer_areas() {
    Options o;
    o.areas = areaBit(9); /* the host area only: chat and actions */
    World w(o);
    loadSample(w.server);
    w.start();
    std::string sent;
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "darn", &sent), OL_OK);
    CHECK(sent == "****");
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "/stats", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "Welcome, alice. Type /kills or /stats.", w.player));
    for (const auto& l : w.server.chatLines(w.game)) CHECK(l.text.rfind("Stat 0", 0) != 0);
}

void test_unload_stops_everything() {
    World w;
    ol_plugin p = loadSample(w.server);
    w.start();
    CHECK_EQ(w.server.unloadPlugin(p), OL_OK);
    w.server.stepFrame(w.game); /* the queued greeting is dropped with the plugin */
    CHECK(w.server.chatLines(w.game).empty());
    std::string sent;
    CHECK_EQ(w.server.chat(w.game, w.player, 0, "darn", &sent), OL_OK);
    CHECK(sent == "darn");
    /* and it loads again, fresh */
    loadSample(w.server);
    openloader::server_ref::PlayerConfig pc;
    pc.name = "bob";
    uint32_t bob = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &bob), OL_OK);
    w.server.stepFrame(w.game);
    CHECK(chatHas(w.server, w.game, "Welcome, bob. Type /kills or /stats.", bob));
}

const Case kCases[] = {
    {"load_and_registrations", test_load_and_registrations},
    {"greeting_and_chat_rules", test_greeting_and_chat_rules},
    {"kills_rewards_markers", test_kills_rewards_markers},
    {"experience_bonus", test_experience_bonus},
    {"kills_follow_the_character", test_kills_follow_the_character},
    {"host_without_gameplay_skips_it", test_host_without_gameplay_skips_it},
    {"host_with_fewer_areas", test_host_with_fewer_areas},
    {"unload_stops_everything", test_unload_stops_everything},
};

} // namespace

int main(int argc, char** argv) { return runCases(kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv); }
