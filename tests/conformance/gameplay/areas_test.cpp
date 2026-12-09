/* SPDX-License-Identifier: MIT
 * X6 Gameplay conformance: the twelve area tables, each through its
 * queries, its events and decisions, and its actions. */
#include "harness.h"

using namespace conformance;
using namespace openloader::server_ref;

namespace {

template <typename T>
T sized() {
    T v {};
    v.structSize = sizeof(T);
    return v;
}

/* ---- 1: stats ---------------------------------------------------------------- */

void test_stats_queries_and_events() {
    World w;
    static Handlers hs;
    static std::vector<ol_ev_stat_changed> statEvents;
    static std::vector<ol_ev_state_changed> stateEvents;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.stats", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_STAT_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                     statEvents.push_back(*reinterpret_cast<const ol_ev_stat_changed*>(e));
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_STATE_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                     stateEvents.push_back(*reinterpret_cast<const ol_ev_state_changed*>(e));
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    CHECK_EQ(w.server.setStat(w.game, w.playerRef(), 7, 0, 40), OL_OK);
    CHECK_EQ(w.server.setStat(w.game, w.playerRef(), 7, 2, 5), OL_OK);
    CHECK_EQ(w.server.setStat(w.game, w.playerRef(), 7, 0, 45), OL_OK);
    CHECK_EQ(statEvents.size(), (size_t)3);
    CHECK(statEvents[2].oldValue == 40 && statEvents[2].newValue == 45 && statEvents[2].statId == 7);
    int32_t v = 0;
    CHECK_EQ(t.stats->getStat(t.self, w.game, w.playerRef(), 7, 0, &v), OL_OK);
    CHECK_EQ(v, 45);
    CHECK_EQ(t.stats->getStat(t.self, w.game, w.playerRef(), 99, 0, &v), OL_OK);
    CHECK_EQ(v, 0);
    CHECK_EQ(t.stats->getStat(t.self, w.game, ol_unit_ref {OL_UNIT_MONSTER, 999}, 7, 0, &v), OL_ERR_NOT_FOUND);
    ol_stat_entry layers[1] {};
    uint32_t n = 0;
    CHECK_EQ(t.stats->enumStatLayers(t.self, w.game, w.playerRef(), 7, layers, 1, &n), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(n, 2u);
    ol_stat_entry all[4] {};
    CHECK_EQ(t.stats->enumStatLayers(t.self, w.game, w.playerRef(), 7, all, 4, &n), OL_OK);
    CHECK(n == 2 && all[0].layer == 0 && all[0].value == 45 && all[1].layer == 2 && all[1].value == 5);

    CHECK_EQ(w.server.applyState(w.game, w.playerRef(), 30, 10, 54, 3), OL_OK);
    CHECK_EQ(w.server.applyState(w.game, w.playerRef(), 31, 0), OL_OK);
    auto sv = sized<ol_state_view>();
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), 30, &sv), OL_OK);
    CHECK(sv.endFrame == 10 && sv.sourceSkill == 54 && sv.skillLevel == 3);
    ol_state_view states[4];
    states[0].structSize = sizeof(ol_state_view);
    CHECK_EQ(t.stats->enumStates(t.self, w.game, w.playerRef(), states, 4, &n), OL_OK);
    CHECK_EQ(n, 2u);
    w.server.stepFrame(w.game, 10);
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), 30, &sv), OL_ERR_NOT_FOUND);
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), 31, &sv), OL_OK);
    CHECK_EQ(w.server.clearState(w.game, w.playerRef(), 31), OL_OK);
    CHECK_EQ(w.server.clearState(w.game, w.playerRef(), 31), OL_ERR_NOT_FOUND);
    CHECK_EQ(stateEvents.size(), (size_t)4);
}

void test_stats_actions() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.stats.act", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     ol_unit_ref me {OL_UNIT_PLAYER, 1};
                     if (e->frame == 1) {
                         ol_act_set_stat s {};
                         s.structSize = sizeof(s);
                         s.actionId = OL_GAMEPLAY_ACT_SET_STAT;
                         s.unit = me;
                         s.statId = 12;
                         s.value = 300;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, s.actionId, &s), OL_OK);
                         ol_act_apply_state a {};
                         a.structSize = sizeof(a);
                         a.actionId = OL_GAMEPLAY_ACT_APPLY_STATE;
                         a.unit = me;
                         a.stateId = 8;
                         a.frames = 50;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, a.actionId, &a), OL_OK);
                         a.stateId = 0;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, a.actionId, &a), OL_ERR_INVALID_ARG);
                         a.stateId = 8;
                         a.unit = ol_unit_ref {OL_UNIT_MONSTER, 4040};
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, a.actionId, &a), OL_ERR_NOT_FOUND);
                     } else if (e->frame == 2) {
                         ol_act_clear_state c {};
                         c.structSize = sizeof(c);
                         c.actionId = OL_GAMEPLAY_ACT_CLEAR_STATE;
                         c.unit = me;
                         c.stateId = 8;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, c.actionId, &c), OL_OK);
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    w.server.stepFrame(w.game);
    int32_t v = 0;
    CHECK_EQ(t.stats->getStat(t.self, w.game, w.playerRef(), 12, 0, &v), OL_OK);
    CHECK_EQ(v, 300);
    auto sv = sized<ol_state_view>();
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), 8, &sv), OL_OK);
    CHECK_EQ(sv.endFrame, 51u);
    w.server.stepFrame(w.game);
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), 8, &sv), OL_ERR_NOT_FOUND);
}

/* ---- 2: combat --------------------------------------------------------------- */

void test_combat_damage_decisions() {
    World w;
    static Handlers hs;
    static std::vector<uint32_t> order;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.combat", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_DAMAGE, 0, [](const ol_gameplay_event* e, void* o) {
                     order.push_back(e->eventId);
                     auto* ev = reinterpret_cast<const ol_ev_damage*>(e);
                     if (ev->skillId == 99) {
                         static_cast<ol_damage_out*>(o)->out.reason = 5;
                         return OL_DECISION_VETO;
                     }
                     auto* out = static_cast<ol_damage_out*>(o);
                     out->amount[0] /= 2; /* half physical damage */
                     return OL_DECISION_MODIFY;
                 });
                 for (uint32_t id : {OL_GAMEPLAY_EV_HIT_EFFECT, OL_GAMEPLAY_EV_KILL_EFFECT, OL_GAMEPLAY_EV_MONSTER_KILL})
                     hs.subscribe(t, id, 0, [](const ol_gameplay_event* e, void*) {
                         order.push_back(e->eventId);
                         return 0;
                     });
                 hs.subscribe(t, OL_GAMEPLAY_EV_EXPERIENCE, 0, [](const ol_gameplay_event* e, void* o) {
                     order.push_back(e->eventId);
                     static_cast<ol_experience_out*>(o)->amount = reinterpret_cast<const ol_ev_experience*>(e)->baseAmount * 3;
                     return OL_DECISION_MODIFY;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    MonsterConfig mc;
    mc.life = 30;
    mc.level = 4;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    DamageRequest dr;
    dr.attacker = w.playerRef();
    dr.defender = m;
    dr.amount[0] = OL_TO_FIXED(20);
    dr.amount[1] = OL_TO_FIXED(5);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(!res.vetoed && !res.killed);
    CHECK_EQ(res.total, OL_TO_FIXED(15));
    int32_t life = 0;
    CHECK_EQ(w.server.unitLife(w.game, m, &life), OL_OK);
    CHECK_EQ(life, OL_TO_FIXED(15));
    dr.skillId = 99;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(res.vetoed && res.vetoReason == 5);
    CHECK_EQ(w.server.unitLife(w.game, m, &life), OL_OK);
    CHECK_EQ(life, OL_TO_FIXED(15));
    /* invalid requests */
    dr.skillId = 0;
    dr.amount[6] = 1;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_ERR_INVALID_ARG);
    dr.amount[6] = 0;
    order.clear();
    dr.amount[0] = OL_TO_FIXED(40);
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(res.killed);
    std::vector<uint32_t> want {OL_GAMEPLAY_EV_DAMAGE, OL_GAMEPLAY_EV_HIT_EFFECT, OL_GAMEPLAY_EV_KILL_EFFECT,
                                OL_GAMEPLAY_EV_MONSTER_KILL, OL_GAMEPLAY_EV_EXPERIENCE};
    CHECK(order == want);
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_ERR_INVALID_ARG); /* already dead */
}

void test_combat_player_death_veto() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.death", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_PLAYER_DEATH, 0, [](const ol_gameplay_event* e, void*) {
                     auto* d = reinterpret_cast<const ol_ev_player_death*>(e);
                     CHECK_EQ(d->deathKind, OL_DEATH_NORMAL);
                     return OL_DECISION_VETO; /* a guardian angel */
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    MonsterConfig mc;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    DamageRequest dr;
    dr.attacker = m;
    dr.defender = w.playerRef();
    dr.amount[2] = OL_TO_FIXED(500);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(res.deathPrevented && !res.killed);
    int32_t life = 0;
    CHECK_EQ(w.server.unitLife(w.game, w.playerRef(), &life), OL_OK);
    CHECK_EQ(life, OL_FIXED_ONE);
}

void test_combat_skill_chain_and_queries() {
    World w;
    static Handlers hs;
    static int skillFnCalls = 0;
    static uint32_t skillId = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.skills", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_SKILL_CAN_USE, 0, [](const ol_gameplay_event* e, void* o) {
                     if (reinterpret_cast<const ol_ev_skill_can_use*>(e)->level > 10) {
                         static_cast<ol_skill_can_use_out*>(o)->out.reason = 77;
                         return OL_DECISION_VETO;
                     }
                     return OL_DECISION_OBSERVE;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_SKILL_COST, 0, [](const ol_gameplay_event*, void* o) {
                     auto* out = static_cast<ol_skill_cost_out*>(o);
                     out->manaCost /= 2;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_SKILL_COOLDOWN, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_skill_cooldown_out*>(o)->cooldownFrames = 12;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_SKILL_DAMAGE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_skill_damage_out*>(o)->maxDamage[3] = OL_TO_FIXED(99);
                     return OL_DECISION_MODIFY;
                 });
                 CHECK_EQ(t.reg->registerSkillFunction(
                              t.self, OL_SKILL_FN_SERVER_DO, "conf_nova",
                              [](void*, ol_game, ol_unit_ref, uint32_t, uint32_t level, ol_unit_ref, int32_t,
                                 int32_t) noexcept -> int32_t {
                                  ++skillFnCalls;
                                  return (int32_t)level * 100;
                              },
                              nullptr, &skillId, nullptr),
                          OL_ERR_INVALID_ARG); /* outReg is required */
                 ol_registration reg {};
                 return t.reg->registerSkillFunction(
                     t.self, OL_SKILL_FN_SERVER_DO, "conf_nova",
                     [](void*, ol_game, ol_unit_ref, uint32_t, uint32_t level, ol_unit_ref, int32_t,
                        int32_t) noexcept -> int32_t {
                         ++skillFnCalls;
                         return (int32_t)level * 100;
                     },
                     nullptr, &skillId, &reg);
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    CHECK_EQ(w.server.setSkill(w.game, w.playerRef(), skillId, 4, 2), OL_OK);
    auto si = sized<ol_skill_info>();
    CHECK_EQ(t.combat->getSkillLevel(t.self, w.game, w.playerRef(), skillId, &si), OL_OK);
    CHECK(si.baseLevel == 4 && si.totalLevel == 6);
    CastRequest cr;
    cr.caster = w.playerRef();
    cr.skillId = skillId;
    cr.manaCost = OL_TO_FIXED(20);
    cr.cooldownFrames = 50;
    CastResult res;
    CHECK_EQ(w.server.castSkill(w.game, cr, &res), OL_OK);
    CHECK(!res.refused);
    CHECK_EQ(res.manaCost, OL_TO_FIXED(10));
    CHECK_EQ(res.cooldownFrames, 12u);
    CHECK_EQ(res.maxDamage[3], OL_TO_FIXED(99));
    CHECK_EQ(res.functionResult, 600);
    CHECK_EQ(skillFnCalls, 1);
    int32_t mana = 0;
    CHECK_EQ(w.server.unitMana(w.game, w.playerRef(), &mana), OL_OK);
    CHECK_EQ(mana, OL_TO_FIXED(40));
    uint32_t cd = 0;
    CHECK_EQ(t.combat->getCooldown(t.self, w.game, w.playerRef(), skillId, &cd), OL_OK);
    CHECK_EQ(cd, 12u);
    CHECK_EQ(w.server.castSkill(w.game, cr, &res), OL_OK);
    CHECK(res.refused); /* on cooldown */
    w.server.stepFrame(w.game, 12);
    CHECK_EQ(t.combat->getCooldown(t.self, w.game, w.playerRef(), skillId, &cd), OL_OK);
    CHECK_EQ(cd, 0u);
    cr.level = 11;
    CHECK_EQ(w.server.castSkill(w.game, cr, &res), OL_OK);
    CHECK(res.refused && res.refuseReason == 77);

    int32_t c = 0;
    CHECK_EQ(t.combat->getRuleConstant(t.self, w.game, "FramesPerSecond", &c), OL_OK);
    CHECK_EQ(c, (int32_t)OL_GAME_FRAMES_PER_SECOND);
    w.server.setRuleConstant("conf.custom", 17);
    CHECK_EQ(t.combat->getRuleConstant(t.self, w.game, "conf.custom", &c), OL_OK);
    CHECK_EQ(c, 17);
    CHECK_EQ(t.combat->getRuleConstant(t.self, w.game, "NoSuchConstant", &c), OL_ERR_NOT_FOUND);
    w.server.setMissileCollision(40, 3);
    uint32_t collide = 0;
    CHECK_EQ(t.combat->getMissileCollision(t.self, w.game, 40, &collide), OL_OK);
    CHECK_EQ(collide, 3u);
    CHECK_EQ(t.combat->getMissileCollision(t.self, w.game, 41, &collide), OL_ERR_NOT_FOUND);
}

void test_combat_regen_and_experience() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.regen", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_REGEN, 0, [](const ol_gameplay_event* e, void* o) {
                     auto* ev = reinterpret_cast<const ol_ev_regen*>(e);
                     if (ev->kind != OL_REGEN_LIFE) return OL_DECISION_OBSERVE;
                     static_cast<ol_regen_out*>(o)->amount = ev->amount * 2;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_EXPERIENCE, 0, [](const ol_gameplay_event* e, void* o) {
                     auto* ev = reinterpret_cast<const ol_ev_experience*>(e);
                     static_cast<ol_experience_out*>(o)->amount = ev->baseAmount / ev->partySize;
                     return OL_DECISION_MODIFY;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    DamageRequest dr;
    dr.defender = w.playerRef();
    dr.attacker = ol_unit_ref {OL_UNIT_NONE, 0};
    dr.amount[0] = OL_TO_FIXED(50);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    int32_t applied = 0;
    CHECK_EQ(w.server.regen(w.game, w.playerRef(), OL_REGEN_LIFE, OL_TO_FIXED(10), &applied), OL_OK);
    CHECK_EQ(applied, OL_TO_FIXED(20));
    int32_t life = 0;
    w.server.unitLife(w.game, w.playerRef(), &life);
    CHECK_EQ(life, OL_TO_FIXED(70));
    CHECK_EQ(w.server.regen(w.game, w.playerRef(), 7, 1, &applied), OL_ERR_INVALID_ARG);
    openloader::server_ref::PlayerConfig pc;
    pc.name = "friend";
    uint32_t friendId = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &friendId), OL_OK);
    w.server.setParty(w.game, w.player, 3);
    w.server.setParty(w.game, friendId, 3);
    uint32_t xp = 0;
    CHECK_EQ(w.server.grantExperience(w.game, w.player, 1000, ol_unit_ref {OL_UNIT_NONE, 0}, &xp), OL_OK);
    CHECK_EQ(xp, 500u);
}

/* ---- 3: registries ----------------------------------------------------------- */

void test_registries() {
    World w;
    static uint32_t stateId = 0, calcId = 0, missileId = 0, classId = 0, propId = 0;
    static int itemEvents = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.reg", [](Tables& t) {
                 ol_registration reg {};
                 CHECK_EQ(t.reg->registerState(t.self, "conf_frozen", &stateId, &reg), OL_OK);
                 CHECK(reg.value != 0);
                 CHECK_EQ(t.reg->registerState(t.self, "conf_frozen", &stateId, &reg), OL_ERR_CONFLICT);
                 CHECK_EQ(t.reg->registerState(t.self, "bad name!", &stateId, &reg), OL_ERR_INVALID_ARG);
                 CHECK_EQ(t.reg->registerCalcCode(
                              t.self, "conf_calc",
                              [](void*, ol_game, ol_unit_ref, uint32_t skill, uint32_t level) noexcept -> int32_t {
                                  return (int32_t)(skill + level);
                              },
                              nullptr, &calcId, &reg),
                          OL_OK);
                 CHECK_EQ(t.reg->registerMissileFunction(
                              t.self, OL_MISSILE_FN_SERVER_HIT, "conf_missile",
                              [](void*, ol_game, ol_unit_ref m) noexcept -> int32_t { return (int32_t)m.id; },
                              nullptr, &missileId, &reg),
                          OL_OK);
                 CHECK_EQ(t.reg->registerItemType(t.self, "conf_orb", OL_ITEM_CODE('o', 'r', 'b', ' '), &classId,
                                                  &reg),
                          OL_OK);
                 /* a code the catalog already has */
                 uint32_t dup = 0;
                 CHECK_EQ(t.reg->registerItemType(t.self, "conf_ring", OL_ITEM_CODE('r', 'i', 'n', ' '), &dup, &reg),
                          OL_ERR_CONFLICT);
                 CHECK_EQ(t.reg->registerItemProperty(
                              t.self, "conf_prop",
                              [](void*, ol_game, uint32_t itemId, int32_t param, int32_t* out) noexcept -> ol_result {
                                  *out = (int32_t)itemId * 1000 + param;
                                  return OL_OK;
                              },
                              nullptr, &propId, &reg),
                          OL_OK);
                 CHECK_EQ(t.reg->registerItemEventFunction(
                              t.self, OL_ITEM_EVENT_ON_KILL, "conf_onkill",
                              [](void*, ol_game, ol_unit_ref, ol_unit_ref, uint32_t) noexcept -> int32_t {
                                  ++itemEvents;
                                  return 0;
                              },
                              nullptr, &reg),
                          OL_OK);
                 uint32_t id = 0;
                 CHECK_EQ(t.reg->resolveByName(t.self, "plugin:conf_calc", &id), OL_OK);
                 CHECK_EQ(id, calcId);
                 return OL_OK;
             }),
             OL_OK);
    CHECK(stateId != 0 && calcId != 0 && missileId != 0 && classId != 0 && propId != 0);
    CHECK(stateId != calcId && calcId != missileId && classId != propId);
    Tables& t = PluginSlot<0>::tables;
    uint32_t id = 0;
    ol_registration reg {};
    CHECK_EQ(t.reg->registerState(t.self, "conf_late", &id, &reg), OL_ERR_WRONG_PHASE);
    CHECK_EQ(t.reg->resolveByName(t.self, "conf_frozen", &id), OL_OK);
    CHECK_EQ(id, stateId);
    CHECK_EQ(t.reg->resolveByName(t.self, "conf_none", &id), OL_ERR_NOT_FOUND);

    w.start();
    int32_t r = 0;
    CHECK_EQ(w.server.runCalc(w.game, calcId, w.playerRef(), 5, 7, &r), OL_OK);
    CHECK_EQ(r, 12);
    CHECK_EQ(w.server.runMissileFunction(w.game, missileId, ol_unit_ref {OL_UNIT_MISSILE, 33}, &r), OL_OK);
    CHECK_EQ(r, 33);
    CHECK_EQ(w.server.runCalc(w.game, 0xBADu, w.playerRef(), 0, 0, &r), OL_ERR_NOT_FOUND);
    /* the registered item type is a real base code now */
    ItemConfig ic;
    ic.code = OL_ITEM_CODE('o', 'r', 'b', ' ');
    ic.owner = w.playerRef();
    uint32_t itemId = 0;
    CHECK_EQ(w.server.giveItem(w.game, ic, &itemId), OL_OK);
    auto iv = sized<ol_item_view>();
    CHECK_EQ(t.items->getItem(t.self, w.game, itemId, &iv), OL_OK);
    CHECK_EQ(iv.classId, classId);
    CHECK_EQ(w.server.runItemProperty(w.game, propId, itemId, 4, &r), OL_OK);
    CHECK_EQ(r, (int32_t)itemId * 1000 + 4);
    uint32_t calls = 0;
    CHECK_EQ(w.server.runItemEvent(w.game, OL_ITEM_EVENT_ON_KILL, w.playerRef(), ol_unit_ref {OL_UNIT_MONSTER, 1},
                                   itemId, &calls),
             OL_OK);
    CHECK_EQ(calls, 1u);
    CHECK_EQ(itemEvents, 1);
    /* a registered state applies like any other */
    CHECK_EQ(w.server.applyState(w.game, w.playerRef(), stateId, 5), OL_OK);
    auto sv = sized<ol_state_view>();
    CHECK_EQ(t.stats->getState(t.self, w.game, w.playerRef(), stateId, &sv), OL_OK);
    /* unload removes the registrations */
    CHECK_EQ(w.server.unloadPlugin(t.self), OL_OK);
    CHECK_EQ(w.server.runCalc(w.game, calcId, w.playerRef(), 5, 7, &r), OL_ERR_NOT_FOUND);
}

/* ---- 4: items ---------------------------------------------------------------- */

void test_items_roll_chain() {
    World w;
    static Handlers hs;
    static std::vector<uint32_t> order;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.items", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_ROLL, 0, [](const ol_gameplay_event* e, void* o) {
                     order.push_back(e->eventId);
                     auto* ev = reinterpret_cast<const ol_ev_item_roll*>(e);
                     if (ev->code == OL_ITEM_CODE('j', 'e', 'w', ' ')) return OL_DECISION_VETO;
                     auto* out = static_cast<ol_item_roll_out*>(o);
                     out->quality = OL_QUALITY_RARE;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_LEVEL, 0, [](const ol_gameplay_event* e, void* o) {
                     order.push_back(e->eventId);
                     static_cast<ol_item_level_out*>(o)->ilvl = 50;
                     return OL_DECISION_MODIFY;
                 });
                 for (uint32_t id : {OL_GAMEPLAY_EV_ITEM_AFFIX, OL_GAMEPLAY_EV_ITEM_CREATED})
                     hs.subscribe(t, id, 0, [](const ol_gameplay_event* e, void*) {
                         order.push_back(e->eventId);
                         return 0;
                     });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    RollRequest rr;
    rr.code = OL_ITEM_CODE('r', 'i', 'n', ' ');
    rr.quality = OL_QUALITY_NORMAL;
    rr.ilvl = 10;
    rr.owner = w.playerRef();
    rr.location = OL_ITEM_LOC_STORED;
    rr.playerId = w.player;
    uint32_t itemId = 0;
    CHECK_EQ(w.server.rollItem(w.game, rr, &itemId), OL_OK);
    std::vector<uint32_t> want {OL_GAMEPLAY_EV_ITEM_ROLL, OL_GAMEPLAY_EV_ITEM_LEVEL, OL_GAMEPLAY_EV_ITEM_AFFIX,
                                OL_GAMEPLAY_EV_ITEM_CREATED};
    CHECK(order == want);
    auto iv = sized<ol_item_view>();
    CHECK_EQ(t.items->getItem(t.self, w.game, itemId, &iv), OL_OK);
    CHECK(iv.quality == OL_QUALITY_RARE && iv.ilvl == 50 && iv.code == rr.code);
    CHECK(iv.owner.type == OL_UNIT_PLAYER && iv.owner.id == w.player);
    rr.code = OL_ITEM_CODE('j', 'e', 'w', ' ');
    uint32_t vetoed = 0;
    CHECK_EQ(w.server.rollItem(w.game, rr, &vetoed), OL_ERR_DENIED);
    rr.code = OL_ITEM_CODE('z', 'z', 'z', ' ');
    CHECK_EQ(w.server.rollItem(w.game, rr, &vetoed), OL_ERR_NOT_FOUND);

    uint32_t ids[8];
    uint32_t n = 0;
    CHECK_EQ(t.items->enumItems(t.self, w.game, w.playerRef(), ids, 8, &n), OL_OK);
    CHECK(n == 1 && ids[0] == itemId);
    CHECK_EQ(w.server.setItemProperties(w.game, itemId, {{17, 0, 5, 9}, {18, 2, 1, 1}}), OL_OK);
    ol_item_property props[1];
    CHECK_EQ(t.items->getItemProperties(t.self, w.game, itemId, props, 1, &n), OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 2 && props[0].propertyId == 17 && props[0].max == 9);
    uint32_t flags = 1;
    CHECK_EQ(t.items->getItemFlags(t.self, w.game, itemId, &flags), OL_OK);
    CHECK_EQ(flags, 0u);
}

void test_items_interactions() {
    World w;
    static Handlers hs;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.items2", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_DROP, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_item_drop_out*>(o)->treasureClass = 2; /* the catalog's third entry */
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_USE, 0, [](const ol_gameplay_event* e, void*) {
                     return reinterpret_cast<const ol_ev_item_use*>(e)->code == OL_ITEM_CODE('m', 'p', '1', ' ')
                                ? OL_DECISION_VETO
                                : OL_DECISION_OBSERVE;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_EQUIP, 0, [](const ol_gameplay_event* e, void*) {
                     return reinterpret_cast<const ol_ev_item_equip*>(e)->bodyLoc == 9 ? OL_DECISION_VETO : 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_MOVE, 0, [](const ol_gameplay_event* e, void*) {
                     return reinterpret_cast<const ol_ev_item_move*>(e)->toLoc == OL_ITEM_LOC_GROUND ? OL_DECISION_VETO
                                                                                                   : 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CUBE_TRANSMUTE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_cube_transmute_out*>(o)->recipeId = 900;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_RUNEWORD_CHECK, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_runeword_check_out*>(o)->runewordId = 0; /* no runeword */
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_REQUIRE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_item_require_out*>(o)->reqStr = 0;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAMBLE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_gamble_out*>(o)->offers = 20;
                     return OL_DECISION_MODIFY;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    uint32_t dropped = 0;
    CHECK_EQ(w.server.dropFromTreasureClass(w.game, ol_unit_ref {OL_UNIT_NONE, 0}, w.player, 0, &dropped), OL_OK);
    auto iv = sized<ol_item_view>();
    CHECK_EQ(t.items->getItem(t.self, w.game, dropped, &iv), OL_OK);
    CHECK_EQ(iv.code, OL_ITEM_CODE('r', 'i', 'n', ' '));
    CHECK_EQ(iv.location, OL_ITEM_LOC_GROUND);

    ItemConfig hp;
    hp.code = OL_ITEM_CODE('h', 'p', '1', ' ');
    hp.owner = w.playerRef();
    uint32_t potion = 0, mana = 0, ring = 0;
    CHECK_EQ(w.server.giveItem(w.game, hp, &potion), OL_OK);
    hp.code = OL_ITEM_CODE('m', 'p', '1', ' ');
    CHECK_EQ(w.server.giveItem(w.game, hp, &mana), OL_OK);
    hp.code = OL_ITEM_CODE('r', 'i', 'n', ' ');
    CHECK_EQ(w.server.giveItem(w.game, hp, &ring), OL_OK);
    CHECK_EQ(w.server.useItem(w.game, w.player, potion), OL_OK);
    bool exists = true;
    CHECK_EQ(w.server.itemExists(w.game, potion, &exists), OL_OK);
    CHECK(!exists);
    CHECK_EQ(w.server.useItem(w.game, w.player, mana), OL_ERR_DENIED);
    CHECK_EQ(w.server.itemExists(w.game, mana, &exists), OL_OK);
    CHECK(exists);
    CHECK_EQ(w.server.equipItem(w.game, w.player, ring, 9), OL_ERR_DENIED);
    CHECK_EQ(w.server.equipItem(w.game, w.player, ring, 6), OL_OK);
    CHECK_EQ(t.items->getItem(t.self, w.game, ring, &iv), OL_OK);
    CHECK_EQ(iv.location, OL_ITEM_LOC_EQUIPPED);
    CHECK_EQ(w.server.moveItem(w.game, w.player, ring, OL_ITEM_LOC_GROUND), OL_ERR_DENIED);
    CHECK_EQ(w.server.moveItem(w.game, w.player, ring, OL_ITEM_LOC_STORED), OL_OK);
    uint32_t recipe = 0;
    CHECK_EQ(w.server.transmute(w.game, w.player, 4, 3, &recipe), OL_OK);
    CHECK_EQ(recipe, 900u);
    uint32_t rw = 1;
    CHECK_EQ(w.server.checkRuneword(w.game, w.player, ring, 31, &rw), OL_OK);
    CHECK_EQ(rw, 0u);
    uint32_t req[3] = {20, 40, 15};
    CHECK_EQ(w.server.itemRequirements(w.game, w.player, ring, req), OL_OK);
    CHECK(req[0] == 20 && req[1] == 0 && req[2] == 15);
    uint32_t offer[2] = {};
    CHECK_EQ(w.server.gamble(w.game, w.player, 30, 8, offer), OL_OK);
    CHECK(offer[0] == 30 && offer[1] == 20);
}

void test_items_spawn_action() {
    World w;
    static Handlers hs;
    static uint32_t createdQuality = 99;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.spawnitem", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_ITEM_CREATED, 0, [](const ol_gameplay_event* e, void*) {
                     createdQuality = reinterpret_cast<const ol_ev_item_created*>(e)->quality;
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     if (e->frame != 1) return 0;
                     Tables& tt = PluginSlot<0>::tables;
                     ol_spawn_item si {};
                     si.structSize = sizeof(si);
                     si.playerId = 1;
                     si.code = OL_ITEM_CODE('a', 'm', 'u', ' ');
                     si.quality = OL_QUALITY_UNIQUE;
                     si.ilvl = 60;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_ITEM, &si), OL_OK);
                     si.ilvl = 0;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_ITEM, &si), OL_ERR_INVALID_ARG);
                     si.ilvl = 60;
                     si.code = OL_ITEM_CODE('n', 'o', 'p', 'e');
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_ITEM, &si), OL_ERR_NOT_FOUND);
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    w.server.stepFrame(w.game);
    CHECK_EQ(createdQuality, OL_QUALITY_UNIQUE);
    uint32_t ids[4];
    uint32_t n = 0;
    CHECK_EQ(t.items->enumItems(t.self, w.game, w.playerRef(), ids, 4, &n), OL_OK);
    CHECK_EQ(n, 1u);
}

/* ---- 5: stash ---------------------------------------------------------------- */

void test_stash() {
    World w;
    static Handlers hs;
    static std::vector<ol_ev_stash_changed> changes;
    static uint32_t itemA = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.stash", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_STASH_CHANGED, 0, [](const ol_gameplay_event* e, void*) {
                     changes.push_back(*reinterpret_cast<const ol_ev_stash_changed*>(e));
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     if (e->frame == 1) {
                         ol_act_stash_move mv {};
                         mv.structSize = sizeof(mv);
                         mv.actionId = OL_GAMEPLAY_ACT_STASH_MOVE;
                         mv.playerId = 1;
                         mv.itemId = itemA;
                         mv.toX = 4;
                         mv.toY = 5;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, mv.actionId, &mv), OL_OK);
                         mv.toX = 40;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, mv.actionId, &mv), OL_ERR_INVALID_ARG);
                     } else if (e->frame == 2) {
                         ol_act_stash_transfer tr {};
                         tr.structSize = sizeof(tr);
                         tr.actionId = OL_GAMEPLAY_ACT_STASH_TRANSFER;
                         tr.playerId = 1;
                         tr.itemId = itemA;
                         tr.fromKind = OL_STASH_PERSONAL;
                         tr.toKind = OL_STASH_SHARED;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, tr.actionId, &tr), OL_OK);
                         ol_act_stash_gold gold {};
                         gold.structSize = sizeof(gold);
                         gold.actionId = OL_GAMEPLAY_ACT_STASH_GOLD;
                         gold.playerId = 1;
                         gold.stashKind = OL_STASH_SHARED;
                         gold.amount = 300;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, gold.actionId, &gold), OL_OK);
                         gold.amount = 0;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, gold.actionId, &gold), OL_ERR_INVALID_ARG);
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    auto info = sized<ol_stash_info>();
    CHECK_EQ(t.stash->getStashInfo(t.self, w.game, w.player, OL_STASH_PERSONAL, &info), OL_OK);
    CHECK(info.pages == 1 && info.width == 10 && info.height == 10 && info.gold == 0);
    CHECK_EQ(w.server.setStashLayout(w.game, w.player, OL_STASH_SHARED, 5, 8, 8), OL_OK);
    uint32_t pages = 0;
    CHECK_EQ(t.stash->getStashPages(t.self, w.game, w.player, OL_STASH_SHARED, &pages), OL_OK);
    CHECK_EQ(pages, 5u);
    CHECK_EQ(t.stash->getStashPages(t.self, w.game, w.player, 7, &pages), OL_ERR_INVALID_ARG);

    ItemConfig ic;
    ic.code = OL_ITEM_CODE('j', 'e', 'w', ' ');
    CHECK_EQ(w.server.giveItem(w.game, ic, &itemA), OL_OK);
    CHECK_EQ(w.server.placeInStash(w.game, w.player, OL_STASH_PERSONAL, 0, 1, 1, itemA), OL_OK);
    CHECK_EQ(w.server.placeInStash(w.game, w.player, OL_STASH_PERSONAL, 0, 1, 1, itemA), OL_ERR_CONFLICT);
    CHECK_EQ(changes.size(), (size_t)1);
    CHECK_EQ(changes[0].change, OL_STASH_ITEM_ADDED);
    ol_stash_slot slots[4] {};
    uint32_t n = 0;
    CHECK_EQ(t.stash->enumStashPage(t.self, w.game, w.player, OL_STASH_PERSONAL, 0, slots, 4, &n), OL_OK);
    CHECK(n == 1 && slots[0].itemId == itemA && slots[0].x == 1);
    CHECK_EQ(t.stash->enumStashPage(t.self, w.game, w.player, OL_STASH_PERSONAL, 3, slots, 4, &n), OL_ERR_INVALID_ARG);

    w.server.stepFrame(w.game);
    CHECK_EQ(t.stash->enumStashPage(t.self, w.game, w.player, OL_STASH_PERSONAL, 0, slots, 4, &n), OL_OK);
    CHECK(n == 1 && slots[0].x == 4 && slots[0].y == 5);
    CHECK_EQ(changes.back().change, OL_STASH_ITEM_MOVED);

    CHECK_EQ(w.server.setGold(w.game, w.player, 1000), OL_OK);
    w.server.stepFrame(w.game);
    CHECK_EQ(t.stash->enumStashPage(t.self, w.game, w.player, OL_STASH_PERSONAL, 0, slots, 4, &n), OL_OK);
    CHECK_EQ(n, 0u);
    CHECK_EQ(t.stash->enumStashPage(t.self, w.game, w.player, OL_STASH_SHARED, 0, slots, 4, &n), OL_OK);
    CHECK(n == 1 && slots[0].itemId == itemA);
    uint32_t gold = 0;
    CHECK_EQ(t.stash->getStashGold(t.self, w.game, w.player, OL_STASH_SHARED, &gold), OL_OK);
    CHECK_EQ(gold, 300u);
    int32_t carried = 0;
    CHECK_EQ(w.server.getGold(w.game, w.player, &carried), OL_OK);
    CHECK_EQ(carried, 700);
}

/* ---- 6: monsters ------------------------------------------------------------- */

void test_monsters() {
    World w;
    static Handlers hs;
    static std::vector<ol_ev_monster_spawn> spawns;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.monsters", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_MONSTER_SPAWN, 0, [](const ol_gameplay_event* e, void*) {
                     spawns.push_back(*reinterpret_cast<const ol_ev_monster_spawn*>(e));
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_MONSTER_AI, 0, [](const ol_gameplay_event* e, void* o) {
                     if (reinterpret_cast<const ol_ev_monster_ai*>(e)->state != OL_AI_ATTACK) return 0;
                     static_cast<ol_monster_ai_out*>(o)->state = OL_AI_FLEE;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     if (e->frame != 1) return 0;
                     Tables& tt = PluginSlot<0>::tables;
                     ol_spawn_monster sm {};
                     sm.structSize = sizeof(sm);
                     sm.classId = 61;
                     sm.playerId = 1;
                     sm.monsterFlags = OL_MONSTER_CHAMPION;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_MONSTER, &sm), OL_OK);
                     sm.monsterFlags = OL_MONSTER_CHAMPION | OL_MONSTER_UNIQUE;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, OL_GAMEPLAY_ACT_SPAWN_MONSTER, &sm),
                              OL_ERR_INVALID_ARG);
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    MonsterConfig mc;
    mc.classId = 12;
    mc.level = 9;
    mc.x = 30;
    mc.y = 31;
    mc.life = 80;
    mc.spawnKind = OL_SPAWN_RANDOM;
    ol_unit_ref m {};
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_OK);
    CHECK_EQ(spawns.size(), (size_t)1);
    CHECK(spawns[0].classId == 12 && spawns[0].level == 9 && spawns[0].spawnKind == OL_SPAWN_RANDOM);
    auto uv = sized<ol_unit_view>();
    CHECK_EQ(t.monsters->getUnit(t.self, w.game, m, &uv), OL_OK);
    CHECK(uv.type == OL_UNIT_MONSTER && uv.classId == 12 && uv.x == 30 && uv.life == 80 && uv.maxLife == 80);
    CHECK_EQ(t.monsters->getUnit(t.self, w.game, w.playerRef(), &uv), OL_OK);
    CHECK_EQ(uv.type, OL_UNIT_PLAYER);
    mc.areaId = 4242;
    CHECK_EQ(w.server.spawnMonster(w.game, mc, &m), OL_ERR_NOT_FOUND);

    w.server.stepFrame(w.game);
    CHECK_EQ(spawns.size(), (size_t)2);
    CHECK(spawns[1].spawnKind == OL_SPAWN_PLUGIN && spawns[1].monsterFlags == OL_MONSTER_CHAMPION);
    ol_unit_ref units[8];
    uint32_t n = 0;
    CHECK_EQ(t.monsters->enumUnits(t.self, w.game, 1, OL_UNIT_MASK(OL_UNIT_MONSTER), units, 8, &n), OL_OK);
    CHECK_EQ(n, 2u);
    CHECK_EQ(t.monsters->enumUnits(t.self, w.game, 1, OL_UNIT_MASK(OL_UNIT_PLAYER) | OL_UNIT_MASK(OL_UNIT_MONSTER),
                                   units, 8, &n),
             OL_OK);
    CHECK_EQ(n, 3u);
    CHECK_EQ(t.monsters->enumUnits(t.self, w.game, 999, 0xFF, units, 8, &n), OL_ERR_NOT_FOUND);
    uint32_t state = 0;
    CHECK_EQ(w.server.monsterAi(w.game, units[0], OL_AI_ATTACK, w.playerRef(), &state), OL_OK);
    CHECK_EQ(state, OL_AI_FLEE);
    CHECK_EQ(w.server.monsterAi(w.game, units[0], OL_AI_CHASE, w.playerRef(), &state), OL_OK);
    CHECK_EQ(state, OL_AI_CHASE);
}

/* ---- 7: pets ----------------------------------------------------------------- */

void test_pets() {
    World w;
    static Handlers hs;
    static int petDeaths = 0;
    static ol_unit_ref summonForResurrect {};
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.pets", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_PET_DAMAGE, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_pet_damage_out*>(o)->amount /= 4; /* pets take a quarter */
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_PET_AI, 0, [](const ol_gameplay_event*, void* o) {
                     static_cast<ol_pet_ai_out*>(o)->state = OL_AI_IDLE;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_PET_DEATH, 0, [](const ol_gameplay_event* e, void*) {
                     ++petDeaths;
                     CHECK_EQ(reinterpret_cast<const ol_ev_pet_death*>(e)->petKind, OL_PET_SUMMON);
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     if (e->frame == 1) {
                         ol_act_summon_create sc {};
                         sc.structSize = sizeof(sc);
                         sc.actionId = OL_GAMEPLAY_ACT_SUMMON_CREATE;
                         sc.playerId = 1;
                         sc.classId = 363;
                         sc.skillId = 70;
                         sc.skillLevel = 5;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, sc.actionId, &sc), OL_OK);
                     } else if (e->frame == 2 && summonForResurrect.id != 0) {
                         ol_act_pet_resurrect pr {};
                         pr.structSize = sizeof(pr);
                         pr.actionId = OL_GAMEPLAY_ACT_PET_RESURRECT;
                         pr.playerId = 1;
                         pr.pet = summonForResurrect;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, pr.actionId, &pr), OL_OK);
                         pr.playerId = 2;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, pr.actionId, &pr), OL_ERR_NOT_FOUND);
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    auto hv = sized<ol_hireling_view>();
    CHECK_EQ(t.pets->getHireling(t.self, w.game, w.player, &hv), OL_ERR_NOT_FOUND);
    ol_unit_ref merc {};
    CHECK_EQ(w.server.setHireling(w.game, w.player, 338, 20, 200, &merc), OL_OK);
    CHECK_EQ(t.pets->getHireling(t.self, w.game, w.player, &hv), OL_OK);
    CHECK(hv.classId == 338 && hv.level == 20 && hv.life == 200 && hv.hireling.id == merc.id);
    CHECK_EQ(w.server.setStat(w.game, merc, 0, 0, 75), OL_OK);
    int32_t v = 0;
    CHECK_EQ(t.pets->getHirelingStat(t.self, w.game, w.player, 0, 0, &v), OL_OK);
    CHECK_EQ(v, 75);
    ItemConfig ic;
    ic.code = OL_ITEM_CODE('c', 'a', 'p', ' ');
    ic.owner = merc;
    ic.location = OL_ITEM_LOC_EQUIPPED;
    uint32_t helm = 0;
    CHECK_EQ(w.server.giveItem(w.game, ic, &helm), OL_OK);
    uint32_t ids[4];
    uint32_t n = 0;
    CHECK_EQ(t.pets->enumHirelingItems(t.self, w.game, w.player, ids, 4, &n), OL_OK);
    CHECK(n == 1 && ids[0] == helm);

    /* damage to a pet: the pet decision runs on the total */
    DamageRequest dr;
    dr.attacker = ol_unit_ref {OL_UNIT_NONE, 0};
    dr.defender = merc;
    dr.amount[0] = OL_TO_FIXED(40);
    DamageResult res;
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK_EQ(res.total, OL_TO_FIXED(10));
    uint32_t state = 0;
    CHECK_EQ(w.server.petAi(w.game, merc, OL_AI_ATTACK, ol_unit_ref {OL_UNIT_NONE, 0}, &state), OL_OK);
    CHECK_EQ(state, OL_AI_IDLE);

    w.server.stepFrame(w.game); /* SUMMON_CREATE */
    ol_pet_view pets[4];
    pets[0].structSize = sizeof(ol_pet_view);
    CHECK_EQ(t.pets->enumSummons(t.self, w.game, w.player, pets, 4, &n), OL_OK);
    CHECK_EQ(n, 1u);
    CHECK(pets[0].petKind == OL_PET_SUMMON && pets[0].classId == 363 && pets[0].skillId == 70);
    summonForResurrect = pets[0].pet;
    dr.defender = pets[0].pet;
    dr.amount[0] = OL_TO_FIXED(1000);
    CHECK_EQ(w.server.damage(w.game, dr, &res), OL_OK);
    CHECK(res.killed);
    CHECK_EQ(petDeaths, 1);
    w.server.stepFrame(w.game); /* PET_RESURRECT */
    int32_t life = 0;
    CHECK_EQ(w.server.unitLife(w.game, summonForResurrect, &life), OL_OK);
    CHECK(life > 0);
    /* a summon added by the driver, and leaving removes them */
    ol_unit_ref revive {};
    CHECK_EQ(w.server.addSummon(w.game, w.player, OL_PET_REVIVE, 5, 95, 40, &revive), OL_OK);
    CHECK_EQ(t.pets->enumSummons(t.self, w.game, w.player, pets, 4, &n), OL_OK);
    CHECK_EQ(n, 2u);
    CHECK_EQ(w.server.addSummon(w.game, w.player, OL_PET_HIRELING, 5, 95, 40, &revive), OL_ERR_INVALID_ARG);
}

/* ---- 8: world ---------------------------------------------------------------- */

void test_world() {
    World w;
    static Handlers hs;
    static std::vector<uint32_t> seen;
    static ol_ev_quest_step quest {};
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.world", [](Tables& t) {
                 for (uint32_t id : {OL_GAMEPLAY_EV_AREA_ENTER, OL_GAMEPLAY_EV_AREA_EXIT, OL_GAMEPLAY_EV_AREA_AMBIENT})
                     hs.subscribe(t, id, 0, [](const ol_gameplay_event* e, void*) {
                         seen.push_back(e->eventId);
                         return 0;
                     });
                 hs.subscribe(t, OL_GAMEPLAY_EV_TOWN_PORTAL, 0, [](const ol_gameplay_event* e, void*) {
                     return reinterpret_cast<const ol_ev_town_portal*>(e)->toAreaId == 3 ? OL_DECISION_VETO : 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_WAYPOINT, 0, [](const ol_gameplay_event*, void*) { return 0; });
                 hs.subscribe(t, OL_GAMEPLAY_EV_QUEST_STEP, 0, [](const ol_gameplay_event* e, void*) {
                     quest = *reinterpret_cast<const ol_ev_quest_step*>(e);
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    GameConfig gc;
    gc.difficulty = OL_DIFFICULTY_HELL;
    gc.expiryFrames = 9000;
    CHECK_EQ(w.server.createGame(gc, &w.game), OL_OK);
    openloader::server_ref::PlayerConfig pc;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &w.player), OL_OK);
    Tables& t = PluginSlot<0>::tables;
    uint32_t areas[16];
    uint32_t n = 0;
    CHECK_EQ(t.world->enumAreas(t.self, w.game, areas, 16, &n), OL_OK);
    CHECK_EQ(n, 5u);
    auto ai = sized<ol_area_info>();
    CHECK_EQ(t.world->getArea(t.self, w.game, 1, &ai), OL_OK);
    CHECK(ai.isTown == 1 && ai.act == 0 && ai.difficulty == OL_DIFFICULTY_HELL && ai.width == 64);
    CHECK_EQ(t.world->getArea(t.self, w.game, 77, &ai), OL_ERR_NOT_FOUND);
    uint32_t diff = 0;
    CHECK_EQ(t.world->getDifficulty(t.self, w.game, &diff), OL_OK);
    CHECK_EQ(diff, OL_DIFFICULTY_HELL);
    w.server.stepFrame(w.game, 4);
    auto timer = sized<ol_game_timer>();
    CHECK_EQ(t.world->getGameTimer(t.self, w.game, &timer), OL_OK);
    CHECK(timer.elapsedFrames == 4 && timer.expiryFrames == 9000);

    seen.clear();
    CHECK_EQ(w.server.movePlayer(w.game, w.player, 2, 10, 11), OL_OK);
    std::vector<uint32_t> want {OL_GAMEPLAY_EV_AREA_EXIT, OL_GAMEPLAY_EV_AREA_ENTER};
    CHECK(seen == want);
    uint32_t area = 0;
    int32_t x = 0, y = 0;
    CHECK_EQ(t.world->getPlayerPosition(t.self, w.game, w.player, &area, &x, &y), OL_OK);
    CHECK(area == 2 && x == 10 && y == 11);
    CHECK_EQ(w.server.townPortal(w.game, w.player, 3), OL_ERR_DENIED);
    CHECK_EQ(w.server.townPortal(w.game, w.player, 1), OL_OK);
    CHECK_EQ(w.server.waypoint(w.game, w.player, 10), OL_OK);
    CHECK_EQ(t.world->getPlayerPosition(t.self, w.game, w.player, &area, &x, &y), OL_OK);
    CHECK_EQ(area, 10u);

    MonsterConfig mc;
    mc.areaId = 2;
    CHECK_EQ(w.server.spawnMonster(w.game, mc, nullptr), OL_OK);
    CHECK_EQ(w.server.spawnMonster(w.game, mc, nullptr), OL_OK);
    uint32_t count = 0;
    CHECK_EQ(t.world->getAreaMonsterCount(t.self, w.game, 2, &count), OL_OK);
    CHECK_EQ(count, 2u);
    auto terrain = sized<ol_terrain_info>();
    CHECK_EQ(t.world->getTerrain(t.self, w.game, 2, 5, 5, &terrain), OL_OK);
    CHECK_EQ(terrain.flags & 1u, 1u);
    CHECK_EQ(t.world->getTerrain(t.self, w.game, 2, -1, 5, &terrain), OL_OK);
    CHECK_EQ(terrain.flags & 1u, 0u);

    CHECK_EQ(w.server.questStep(w.game, w.player, 4, 2, true), OL_OK);
    CHECK(quest.questId == 4 && quest.bit == 2 && quest.set == 1 && quest.oldWord == 0 && quest.newWord == 4);
    CHECK_EQ(w.server.questStep(w.game, w.player, 4, 16, true), OL_ERR_INVALID_ARG);
    seen.clear();
    CHECK_EQ(w.server.ambient(w.game, 2, 7, 1, 1), OL_OK);
    CHECK(seen.size() == 1 && seen[0] == OL_GAMEPLAY_EV_AREA_AMBIENT);
}

/* ---- 9: host ----------------------------------------------------------------- */

void test_host() {
    World w;
    static Handlers hs;
    static uint32_t settingsMax = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.host", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_SETTINGS, 0, [](const ol_gameplay_event* e, void*) {
                     settingsMax = reinterpret_cast<const ol_ev_game_settings*>(e)->maxPlayers;
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_CHAT, 0, [](const ol_gameplay_event* e, void*) {
                     auto* c = reinterpret_cast<const ol_ev_chat*>(e);
                     if (std::string(c->text, c->len) != ".kick") return 0;
                     Tables& tt = PluginSlot<0>::tables;
                     ol_act_drop_player dp {};
                     dp.structSize = sizeof(dp);
                     dp.actionId = OL_GAMEPLAY_ACT_DROP_PLAYER;
                     dp.playerId = c->playerId;
                     dp.reason = OL_LEAVE_QUIT;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, dp.actionId, &dp), OL_ERR_INVALID_ARG);
                     dp.reason = OL_LEAVE_PLUGIN;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, dp.actionId, &dp), OL_OK);
                     return OL_DECISION_VETO;
                 });
                 return OL_OK;
             }),
             OL_OK);
    struct Drops : Observer {
        std::vector<std::pair<uint32_t, uint32_t>> drops;
        void onPlayerDropped(ol_game, uint32_t id, uint32_t reason) override { drops.push_back({id, reason}); }
    } drops;
    w.server.addObserver(&drops);
    w.start();
    CHECK_EQ(settingsMax, 8u);
    Tables& t = PluginSlot<0>::tables;
    auto ss = sized<ol_server_settings>();
    CHECK_EQ(t.host->getServerSettings(t.self, w.game, &ss), OL_OK);
    CHECK(ss.maxPlayers == 8 && ss.gameFlags == OL_GAME_EXPANSION && ss.difficulty == OL_DIFFICULTY_NORMAL);
    t.host->gameLog(t.self, w.game, OL_LOG_INFO, "host area log");
    CHECK_EQ(w.server.chat(w.game, w.player, 0, ".kick", nullptr), OL_ERR_DENIED);
    w.server.stepFrame(w.game);
    CHECK(drops.drops.size() == 1 && drops.drops[0].first == w.player && drops.drops[0].second == OL_LEAVE_PLUGIN);
    ol_player_view pv {};
    pv.structSize = sizeof(pv);
    CHECK_EQ(t.gp->getPlayer(t.self, w.game, w.player, &pv), OL_ERR_NOT_FOUND);
    w.server.removeObserver(&drops);
    std::string text(OL_GAMEPLAY_TEXT_MAX, 'x');
    CHECK_EQ(w.server.chat(w.game, w.player, 0, text.c_str(), nullptr), OL_ERR_INVALID_ARG);
}

/* ---- 10: levelgen ------------------------------------------------------------ */

void test_levelgen() {
    World w;
    static Handlers hs;
    static std::vector<ol_ev_level_created> levels;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.levelgen", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_LEVEL_CREATED, 0, [](const ol_gameplay_event* e, void*) {
                     levels.push_back(*reinterpret_cast<const ol_ev_level_created*>(e));
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     if (e->frame != 1) return 0;
                     Tables& tt = PluginSlot<0>::tables;
                     ol_act_automap_marker m {};
                     m.structSize = sizeof(m);
                     m.actionId = OL_GAMEPLAY_ACT_AUTOMAP_MARKER;
                     m.areaId = 20;
                     m.x = 3;
                     m.y = 4;
                     m.kind = OL_MARKER_SHRINE;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, m.actionId, &m), OL_OK);
                     m.kind = 99;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, m.actionId, &m), OL_ERR_INVALID_ARG);
                     m.kind = OL_MARKER_EXIT;
                     m.areaId = 404;
                     CHECK_EQ(tt.gp->submitAction(tt.self, e->game, m.actionId, &m), OL_ERR_NOT_FOUND);
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    GameConfig gc;
    gc.defaultWorld = false;
    gc.mapSeed = 1234;
    CHECK_EQ(w.server.createGame(gc, &w.game), OL_OK);
    Tables& t = PluginSlot<0>::tables;
    AreaConfig ac;
    ac.areaId = 20;
    ac.width = 120;
    ac.height = 80;
    ac.offsetX = 7;
    CHECK_EQ(w.server.addArea(w.game, ac), OL_OK);
    CHECK_EQ(w.server.addArea(w.game, ac), OL_ERR_CONFLICT);
    CHECK_EQ(levels.size(), (size_t)1);
    CHECK(levels[0].areaId == 20 && levels[0].width == 120 && levels[0].height == 80);
    uint32_t seed = 0;
    CHECK_EQ(t.levelgen->getLevelSeed(t.self, w.game, 20, &seed), OL_OK);
    CHECK_EQ(seed, levels[0].seed);
    CHECK_EQ(t.levelgen->getLevelSeed(t.self, w.game, 21, &seed), OL_ERR_NOT_FOUND);
    auto li = sized<ol_level_info>();
    CHECK_EQ(t.levelgen->getLevelInfo(t.self, w.game, 20, &li), OL_OK);
    CHECK(li.seed == seed && li.offsetX == 7 && li.width == 120);

    /* the same map seed gives the same level seed in another game */
    ol_game other {};
    CHECK_EQ(w.server.createGame(gc, &other), OL_OK);
    CHECK_EQ(w.server.addArea(other, ac), OL_OK);
    uint32_t seed2 = 0;
    CHECK_EQ(t.levelgen->getLevelSeed(t.self, other, 20, &seed2), OL_OK);
    CHECK_EQ(seed, seed2);

    w.server.stepFrame(w.game);
    auto markers = w.server.markers(w.game);
    CHECK(markers.size() == 1 && markers[0].kind == OL_MARKER_SHRINE && markers[0].pluginId == "conf.levelgen");
}

/* ---- 11: npc ----------------------------------------------------------------- */

void test_npc() {
    World w;
    static Handlers hs;
    static uint32_t merchant = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.npc", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_NPC_INTERACT, 0, [](const ol_gameplay_event* e, void*) {
                     auto* ev = reinterpret_cast<const ol_ev_npc_interact*>(e);
                     if (ev->kind == OL_NPC_CLOSE) return OL_DECISION_VETO; /* not allowed: a fault */
                     return ev->message == 13 ? OL_DECISION_VETO : OL_DECISION_OBSERVE;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_VENDOR_STOCK, 0, [](const ol_gameplay_event* e, void* o) {
                     if (reinterpret_cast<const ol_ev_vendor_stock*>(e)->gamble == 0) return 0;
                     static_cast<ol_vendor_stock_out*>(o)->maxIlvl = 99;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_VENDOR_PRICE, 0, [](const ol_gameplay_event* e, void* o) {
                     auto* ev = reinterpret_cast<const ol_ev_vendor_price*>(e);
                     static_cast<ol_vendor_price_out*>(o)->price = ev->isBuy ? ev->price / 2 : ev->price * 2;
                     return OL_DECISION_MODIFY;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_GAME_FRAME, 0, [](const ol_gameplay_event* e, void*) {
                     Tables& tt = PluginSlot<0>::tables;
                     if (e->frame == 1) {
                         ol_act_vendor_buy b {};
                         b.structSize = sizeof(b);
                         b.actionId = OL_GAMEPLAY_ACT_VENDOR_BUY;
                         b.playerId = 1;
                         b.npcClass = 154;
                         b.itemId = merchant;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, b.actionId, &b), OL_OK);
                     } else if (e->frame == 2) {
                         ol_act_vendor_sell s {};
                         s.structSize = sizeof(s);
                         s.actionId = OL_GAMEPLAY_ACT_VENDOR_SELL;
                         s.playerId = 1;
                         s.npcClass = 154;
                         s.itemId = merchant;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, s.actionId, &s), OL_OK);
                         ol_act_npc_repair r {};
                         r.structSize = sizeof(r);
                         r.actionId = OL_GAMEPLAY_ACT_NPC_REPAIR;
                         r.playerId = 1;
                         r.npcClass = 154;
                         CHECK_EQ(tt.gp->submitAction(tt.self, e->game, r.actionId, &r), OL_OK);
                     }
                     return 0;
                 });
                 return OL_OK;
             }),
             OL_OK);
    w.start();
    Tables& t = PluginSlot<0>::tables;
    NpcConfig nc;
    nc.npcClass = 154;
    nc.x = 12;
    nc.questId = 6;
    nc.dialog = {{1, "Welcome, stranger."}};
    ol_unit_ref npc {};
    CHECK_EQ(w.server.addNpc(w.game, nc, &npc), OL_OK);
    auto info = sized<ol_npc_info>();
    CHECK_EQ(t.npc->getNpcInfo(t.self, w.game, npc, &info), OL_OK);
    CHECK(info.npcClass == 154 && info.x == 12 && info.questId == 6 && info.npc.id == npc.id);
    char text[8];
    size_t len = 0;
    CHECK_EQ(t.npc->getNpcDialog(t.self, w.game, npc, 1, text, sizeof(text), &len), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(len, std::strlen("Welcome, stranger."));
    char full[64];
    CHECK_EQ(t.npc->getNpcDialog(t.self, w.game, npc, 1, full, sizeof(full), &len), OL_OK);
    CHECK(std::string(full) == "Welcome, stranger.");
    CHECK_EQ(t.npc->getNpcDialog(t.self, w.game, npc, 2, full, sizeof(full), &len), OL_ERR_NOT_FOUND);
    ol_unit_ref npcs[4];
    uint32_t n = 0;
    CHECK_EQ(t.npc->enumNpcs(t.self, w.game, 1, npcs, 4, &n), OL_OK);
    CHECK(n == 1 && npcs[0].id == npc.id);
    uint32_t q = 0;
    CHECK_EQ(t.npc->getNpcQuest(t.self, w.game, npc, &q), OL_OK);
    CHECK_EQ(q, 6u);

    CHECK_EQ(w.server.npcInteract(w.game, w.player, npc, OL_NPC_OPEN, 0), OL_OK);
    CHECK_EQ(w.server.npcInteract(w.game, w.player, npc, OL_NPC_DIALOG, 13), OL_ERR_DENIED);
    CHECK_EQ(w.server.faultCount(t.self), 0u);
    CHECK_EQ(w.server.npcInteract(w.game, w.player, npc, OL_NPC_CLOSE, 0), OL_OK);
    CHECK_EQ(w.server.faultCount(t.self), 1u);

    uint32_t stock[2] = {};
    CHECK_EQ(w.server.vendorStock(w.game, w.player, npc, true, 40, 12, stock), OL_OK);
    CHECK(stock[0] == 99 && stock[1] == 12);
    CHECK_EQ(w.server.vendorStock(w.game, w.player, npc, false, 40, 12, stock), OL_OK);
    CHECK_EQ(stock[0], 40u);

    ItemConfig ic;
    ic.code = OL_ITEM_CODE('b', 'u', 'c', ' ');
    ic.ilvl = 20;
    ic.location = OL_ITEM_LOC_VENDOR;
    CHECK_EQ(w.server.giveItem(w.game, ic, &merchant), OL_OK);
    int32_t price = 0;
    CHECK_EQ(w.server.vendorPrice(w.game, w.player, 154, merchant, true, 1000, &price), OL_OK);
    CHECK_EQ(price, 500);
    CHECK_EQ(w.server.setGold(w.game, w.player, 1000), OL_OK);
    w.server.stepFrame(w.game); /* buy: base ilvl * 10 = 200, halved = 100 */
    int32_t gold = 0;
    CHECK_EQ(w.server.getGold(w.game, w.player, &gold), OL_OK);
    CHECK_EQ(gold, 900);
    auto iv = sized<ol_item_view>();
    CHECK_EQ(t.items->getItem(t.self, w.game, merchant, &iv), OL_OK);
    CHECK(iv.owner.type == OL_UNIT_PLAYER && iv.location == OL_ITEM_LOC_STORED);
    w.server.stepFrame(w.game); /* sell: 200 / 4 = 50, doubled = 100 */
    CHECK_EQ(w.server.getGold(w.game, w.player, &gold), OL_OK);
    CHECK_EQ(gold, 1000);
}

/* ---- 12: saves --------------------------------------------------------------- */

void test_saves() {
    World w;
    static Handlers hs;
    static int saves = 0, loads = 0;
    CHECK_EQ(PluginSlot<0>::install(w.server, "conf.saves", [](Tables& t) {
                 hs.subscribe(t, OL_GAMEPLAY_EV_SAVE, 0, [](const ol_gameplay_event* e, void*) {
                     ++saves;
                     Tables& tt = PluginSlot<0>::tables;
                     uint32_t pid = reinterpret_cast<const ol_ev_save*>(e)->playerId;
                     const char blob[] = "progress=7";
                     CHECK_EQ(tt.saves->setPluginData(tt.self, e->game, pid, blob, sizeof(blob)), OL_OK);
                     return 0;
                 });
                 hs.subscribe(t, OL_GAMEPLAY_EV_LOAD, 0, [](auto, auto) { ++loads; return 0; });
                 return OL_OK;
             }),
             OL_OK);
    CHECK_EQ(PluginSlot<1>::install(w.server, "conf.saves.other", [](Tables&) { return OL_OK; }), OL_OK);
    w.start("hero");
    CHECK_EQ(loads, 1);
    Tables& t = PluginSlot<0>::tables;
    Tables& other = PluginSlot<1>::tables;
    int32_t has = 1;
    CHECK_EQ(t.saves->hasPluginData(t.self, w.game, w.player, &has), OL_OK);
    CHECK_EQ(has, 0);
    CHECK_EQ(w.server.saveCharacter(w.game, w.player), OL_OK);
    CHECK_EQ(saves, 1);
    CHECK_EQ(t.saves->hasPluginData(t.self, w.game, w.player, &has), OL_OK);
    CHECK_EQ(has, 1);
    char buf[4];
    uint32_t size = 0;
    CHECK_EQ(t.saves->getPluginData(t.self, w.game, w.player, buf, sizeof(buf), &size), OL_ERR_BUFFER_TOO_SMALL);
    CHECK_EQ(size, 11u);
    char full[32];
    CHECK_EQ(t.saves->getPluginData(t.self, w.game, w.player, full, sizeof(full), &size), OL_OK);
    CHECK(std::string(full) == "progress=7");
    /* another plugin sees only its own */
    CHECK_EQ(other.saves->hasPluginData(other.self, w.game, w.player, &has), OL_OK);
    CHECK_EQ(has, 0);
    std::vector<uint8_t> big(OL_SAVE_DATA_MAX + 1, 1);
    CHECK_EQ(other.saves->setPluginData(other.self, w.game, w.player, big.data(), (uint32_t)big.size()), OL_ERR_LIMIT);
    /* the data follows the character, by name, into a new session */
    CHECK_EQ(w.server.leavePlayer(w.game, w.player), OL_OK);
    CHECK_EQ(saves, 2);
    openloader::server_ref::PlayerConfig pc;
    pc.name = "hero";
    uint32_t again = 0;
    CHECK_EQ(w.server.joinPlayer(w.game, pc, &again), OL_OK);
    CHECK(again != w.player);
    CHECK_EQ(t.saves->getPluginData(t.self, w.game, again, full, sizeof(full), &size), OL_OK);
    CHECK(std::string(full) == "progress=7");
    CHECK_EQ(t.saves->clearPluginData(t.self, w.game, again), OL_OK);
    CHECK_EQ(t.saves->clearPluginData(t.self, w.game, again), OL_OK);
    CHECK_EQ(t.saves->getPluginData(t.self, w.game, again, full, sizeof(full), &size), OL_ERR_NOT_FOUND);
}

const Case kCases[] = {
    {"stats_queries_and_events", test_stats_queries_and_events},
    {"stats_actions", test_stats_actions},
    {"combat_damage_decisions", test_combat_damage_decisions},
    {"combat_player_death_veto", test_combat_player_death_veto},
    {"combat_skill_chain_and_queries", test_combat_skill_chain_and_queries},
    {"combat_regen_and_experience", test_combat_regen_and_experience},
    {"registries", test_registries},
    {"items_roll_chain", test_items_roll_chain},
    {"items_interactions", test_items_interactions},
    {"items_spawn_action", test_items_spawn_action},
    {"stash", test_stash},
    {"monsters", test_monsters},
    {"pets", test_pets},
    {"world", test_world},
    {"host", test_host},
    {"levelgen", test_levelgen},
    {"npc", test_npc},
    {"saves", test_saves},
};

} // namespace

int main(int argc, char** argv) { return runCases(kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv); }
