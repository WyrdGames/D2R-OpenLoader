/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: the driver side (the game's part) and the host backend table.
 * Each driver call raises the events a real host raises, in the same order,
 * then applies the outcome. */
#include "internal.h"
#include "outcopy.h"

#include <algorithm>

namespace openloader::server_ref {

namespace {

constexpr uint32_t kHostPlugin = 0; /* actions the backend's core submits */

std::atomic<uint64_t> g_gameHandle {1};

uint64_t newGameHandle() { return g_gameHandle.fetch_add(1); }

void bumpGameHandle(uint64_t used) {
    uint64_t cur = g_gameHandle.load();
    while (cur <= used && !g_gameHandle.compare_exchange_weak(cur, used + 1)) {
    }
}

const AreaConfig kDefaultWorld[] = {
    {1, 0, true, 1, 64, 64, 0, 0},     {2, 0, false, 2, 128, 128, 64, 0}, {3, 0, false, 4, 96, 96, 0, 64},
    {10, 1, true, 12, 64, 64, 0, 0},   {11, 1, false, 14, 128, 128, 64, 0},
};

} // namespace

#define GAME_OR_RETURN(game)                                                                       \
    Game* g = nullptr;                                                                             \
    if (ol_result r_ = impl_->gameFor((game), &g); r_ != OL_OK) return r_

/* ---- Games --------------------------------------------------------------- */

static ol_result createGameWithHandle(Server::Impl* impl, const GameConfig& config, uint64_t handle,
                                      ol_game* outGame) {
    auto game = std::make_unique<Game>();
    game->handle.value = handle;
    game->config = config;
    game->owner = std::this_thread::get_id();
    Game* g = game.get();
    {
        std::lock_guard lock(impl->mu);
        if (impl->games.count(handle) || impl->deadGames.count(handle)) return OL_ERR_CONFLICT;
        impl->games.emplace(handle, std::move(game));
        impl->phase = OL_PHASE_RUNNING;
    }
    if (outGame != nullptr) *outGame = g->handle;

    ol_ev_game_create ev {};
    ev.difficulty = config.difficulty;
    ev.gameFlags = config.gameFlags;
    ev.mapSeed = config.mapSeed;
    std::strncpy(ev.name, config.name.c_str(), sizeof(ev.name) - 1);
    impl->dispatch(*g, OL_GAMEPLAY_EV_GAME_CREATE, &ev, nullptr);

    ol_ev_game_settings st {};
    st.maxPlayers = config.maxPlayers;
    impl->dispatch(*g, OL_GAMEPLAY_EV_GAME_SETTINGS, &st, nullptr);

    if (config.defaultWorld)
        for (const auto& a : kDefaultWorld) impl->addAreaInternal(*g, a);

    ol_event_session session {};
    session.header.structSize = sizeof(session);
    session.sessionId = (uint32_t)handle;
    impl->raiseCore(OL_EVENT_SESSION_CREATE, &session.header);
    return OL_OK;
}

ol_result Server::createGame(const GameConfig& config, ol_game* outGame) {
    if (outGame == nullptr || config.name.size() >= OL_NAME_MAX || config.difficulty > OL_DIFFICULTY_HELL ||
        config.maxPlayers == 0)
        return OL_ERR_INVALID_ARG;
    return createGameWithHandle(impl_.get(), config, newGameHandle(), outGame);
}

void Server::Impl::destroyGameInternal(Game* g, uint32_t reason) {
    ol_ev_game_destroy ev {};
    ev.reason = reason;
    dispatch(*g, OL_GAMEPLAY_EV_GAME_DESTROY, &ev, nullptr);
    ol_game handle = g->handle;
    for (Observer* o : observerSnapshot()) o->onGameDestroyed(handle);
    ol_event_session session {};
    session.header.structSize = sizeof(session);
    session.sessionId = (uint32_t)handle.value;
    raiseCore(OL_EVENT_SESSION_DESTROY, &session.header);
    std::lock_guard lock(mu);
    games.erase(handle.value);
    deadGames.insert(handle.value);
}

ol_result Server::destroyGame(ol_game game, uint32_t reason) {
    GAME_OR_RETURN(game);
    if (reason > OL_GAME_END_ERROR) return OL_ERR_INVALID_ARG;
    impl_->destroyGameInternal(g, reason);
    return OL_OK;
}

ol_result Server::adoptGame(ol_game game) {
    std::lock_guard lock(impl_->mu);
    auto it = impl_->games.find(game.value);
    if (it == impl_->games.end()) return impl_->deadGames.count(game.value) ? (ol_result)OL_ERR_STALE_HANDLE : OL_ERR_NOT_FOUND;
    it->second->owner = std::this_thread::get_id();
    return OL_OK;
}

ol_result Server::stepFrame(ol_game game, uint32_t frames) {
    GAME_OR_RETURN(game);
    for (uint32_t n = 0; n < frames; ++n) {
        ++g->frame;
        /* timers */
        std::vector<std::pair<ol_unit_ref, uint32_t>> expired;
        for (auto& [k, u] : g->units)
            for (const auto& [id, s] : u.states)
                if (s.endFrame != 0 && s.endFrame <= g->frame) expired.push_back({u.ref, id});
        for (const auto& [ref, id] : expired)
            if (Unit* u = impl_->unit(*g, ref)) impl_->removeState(*g, *u, id);
        for (auto& [k, u] : g->units) {
            for (auto it = u.cooldownEnd.begin(); it != u.cooldownEnd.end();) {
                if (it->second <= g->frame) {
                    impl_->emitFact(*g, OL_FACT_COOLDOWN_END, u.ref, it->first, 0, 0);
                    it = u.cooldownEnd.erase(it);
                } else {
                    ++it;
                }
            }
        }
        /* tasks posted for the game thread */
        std::vector<std::pair<uint64_t, std::pair<ol_task_fn, void*>>> tasks;
        {
            std::lock_guard lock(impl_->mu);
            tasks.swap(impl_->tasks);
        }
        for (const auto& t : tasks) {
            CallContext ctx;
            ctx.plugin = t.first;
            CallContext* saved = currentCall();
            currentCall() = &ctx;
            t.second.first(t.second.second);
            currentCall() = saved;
        }
        /* the safe point, the frame event, then what its handlers queued */
        impl_->applyPending(*g);
        ol_ev_game_frame ev {};
        ev.players = (uint32_t)g->players.size();
        impl_->dispatch(*g, OL_GAMEPLAY_EV_GAME_FRAME, &ev, nullptr);
        impl_->applyPending(*g);

        ol_event_frame fe {};
        fe.header.structSize = sizeof(fe);
        fe.frameIndex = g->frame;
        impl_->raiseCore(OL_EVENT_GAME_FRAME, &fe.header);
        for (Observer* o : impl_->observerSnapshot()) o->onFrameEnd(g->handle, g->frame);
    }
    return OL_OK;
}

static ol_result joinWithId(Server::Impl* impl, Game* g, const PlayerConfig& c, uint32_t playerId) {
    if (c.name.empty() || c.name.size() >= OL_NAME_MAX) return OL_ERR_INVALID_ARG;
    if (g->players.size() >= g->config.maxPlayers) return OL_ERR_LIMIT;
    if (impl->player(*g, playerId) != nullptr) return OL_ERR_CONFLICT;
    for (uint32_t id : g->players)
        if (impl->player(*g, id)->name == c.name) return OL_ERR_CONFLICT;

    /* The player exists while CLIENT_JOIN is decided, so handlers can query
     * it and queue actions that name it; a veto removes it again and those
     * actions are skipped at the safe point. */
    Unit u;
    u.ref = ol_unit_ref {OL_UNIT_PLAYER, playerId};
    u.name = c.name;
    u.classId = c.classId;
    u.level = c.level;
    u.playerFlags = c.playerFlags & ~OL_PLAYER_DEAD;
    u.areaId = g->areas.count(c.areaId) ? c.areaId : 0;
    u.x = c.x;
    u.y = c.y;
    u.life = u.maxLife = OL_TO_FIXED(c.life);
    u.mana = u.maxMana = OL_TO_FIXED(c.mana);
    g->units[unitKey(u.ref)] = u;
    g->players.push_back(playerId);
    g->stashes[{playerId, OL_STASH_PERSONAL}] = Stash {1, 10, 10, 0, {}};
    g->stashes[{playerId, OL_STASH_SHARED}] = Stash {3, 10, 10, 0, {}};

    ol_ev_client_join ev {};
    ev.playerId = playerId;
    ev.classId = c.classId;
    ev.level = c.level;
    ev.playerFlags = c.playerFlags;
    std::strncpy(ev.name, c.name.c_str(), sizeof(ev.name) - 1);
    ol_client_join_out out {};
    if (impl->dispatch(*g, OL_GAMEPLAY_EV_CLIENT_JOIN, &ev, &out) == OL_DECISION_VETO) {
        g->units.erase(unitKey(ol_unit_ref {OL_UNIT_PLAYER, playerId}));
        g->players.erase(std::remove(g->players.begin(), g->players.end(), playerId), g->players.end());
        g->stashes.erase({playerId, OL_STASH_PERSONAL});
        g->stashes.erase({playerId, OL_STASH_SHARED});
        for (auto it = g->items.begin(); it != g->items.end();)
            it = it->second.owner.type == OL_UNIT_PLAYER && it->second.owner.id == playerId ? g->items.erase(it)
                                                                                            : std::next(it);
        return OL_ERR_DENIED;
    }

    ol_ev_load ld {};
    ld.playerId = playerId;
    impl->dispatch(*g, OL_GAMEPLAY_EV_LOAD, &ld, nullptr);
    if (Unit* p = impl->player(*g, playerId); p != nullptr && p->areaId != 0) {
        ol_ev_area_enter en {};
        en.playerId = playerId;
        en.areaId = p->areaId;
        en.fromAreaId = 0;
        impl->dispatch(*g, OL_GAMEPLAY_EV_AREA_ENTER, &en, nullptr);
    }
    return OL_OK;
}

ol_result Server::joinPlayer(ol_game game, const PlayerConfig& config, uint32_t* outPlayerId) {
    GAME_OR_RETURN(game);
    if (outPlayerId == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t id = g->nextUnitId[OL_UNIT_PLAYER];
    ol_result r = joinWithId(impl_.get(), g, config, id);
    if (r == OL_OK) {
        ++g->nextUnitId[OL_UNIT_PLAYER];
        *outPlayerId = id;
    }
    return r;
}

ol_result Server::leavePlayer(ol_game game, uint32_t playerId, uint32_t reason) {
    GAME_OR_RETURN(game);
    if (reason > OL_LEAVE_PLUGIN) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    impl_->removePlayer(*g, playerId, reason);
    return OL_OK;
}

ol_result Server::setParty(ol_game game, uint32_t playerId, uint32_t partyId, bool leader) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr) return OL_ERR_NOT_FOUND;
    p->partyId = partyId;
    p->leader = leader && partyId != OL_NO_PARTY;
    return OL_OK;
}

ol_result Server::setRelation(ol_game game, uint32_t fromPlayer, uint32_t toPlayer, uint32_t flags) {
    GAME_OR_RETURN(game);
    if (impl_->player(*g, fromPlayer) == nullptr || impl_->player(*g, toPlayer) == nullptr) return OL_ERR_NOT_FOUND;
    g->relations[{fromPlayer, toPlayer}] = flags & ~(OL_RELATION_SAME_PARTY | OL_RELATION_LEADER);
    return OL_OK;
}

/* ---- Stats --------------------------------------------------------------- */

ol_result Server::setStat(ol_game game, ol_unit_ref unit, uint32_t statId, uint32_t layer, int32_t value) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr) return OL_ERR_NOT_FOUND;
    impl_->changeStat(*g, *u, statId, layer, value);
    return OL_OK;
}

ol_result Server::applyState(ol_game game, ol_unit_ref unit, uint32_t stateId, uint32_t frames, uint32_t sourceSkill,
                             uint32_t skillLevel) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr) return OL_ERR_NOT_FOUND;
    if (stateId == 0) return OL_ERR_INVALID_ARG;
    impl_->setState(*g, *u, stateId, frames, sourceSkill, skillLevel);
    return OL_OK;
}

ol_result Server::clearState(ol_game game, ol_unit_ref unit, uint32_t stateId) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr) return OL_ERR_NOT_FOUND;
    if (u->states.count(stateId) == 0) return OL_ERR_NOT_FOUND;
    impl_->removeState(*g, *u, stateId);
    return OL_OK;
}

/* ---- Combat -------------------------------------------------------------- */

ol_result Server::damage(ol_game game, const DamageRequest& req, DamageResult* out) {
    GAME_OR_RETURN(game);
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    *out = DamageResult();
    Unit* def = impl_->unit(*g, req.defender);
    if (def == nullptr) return OL_ERR_NOT_FOUND;
    if (!def->alive) return OL_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < OL_DMG_TYPES; ++i)
        if (req.amount[i] < 0 || req.amount[i] > OL_DMG_MAX || (i >= 6 && req.amount[i] != 0)) return OL_ERR_INVALID_ARG;

    ol_ev_damage ev {};
    ev.attacker = req.attacker;
    ev.defender = req.defender;
    ev.skillId = req.skillId;
    ev.damageFlags = req.damageFlags;
    std::memcpy(ev.amount, req.amount, sizeof(ev.amount));
    ol_damage_out dout {};
    std::memcpy(dout.amount, req.amount, sizeof(dout.amount));
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_DAMAGE, &ev, &dout, &out->vetoReason) == OL_DECISION_VETO) {
        out->vetoed = true;
        return OL_OK;
    }
    int64_t total = 0;
    for (uint32_t i = 0; i < OL_DMG_TYPES; ++i) {
        out->amount[i] = dout.amount[i];
        total += dout.amount[i];
    }
    if (total > OL_DMG_MAX) total = OL_DMG_MAX;

    /* a pet on either side: its own decision over the total */
    Unit* att = impl_->unit(*g, req.attacker);
    Unit* pet = (def = impl_->unit(*g, req.defender)) != nullptr && def->pet ? def : (att && att->pet ? att : nullptr);
    if (pet != nullptr) {
        ol_ev_pet_damage pe {};
        pe.pet = pet->ref;
        pe.other = pet == def ? req.attacker : req.defender;
        pe.skillId = req.skillId;
        pe.damageFlags = req.damageFlags;
        pe.amount = (int32_t)total;
        ol_pet_damage_out po {};
        po.amount = (int32_t)total;
        if (impl_->dispatch(*g, OL_GAMEPLAY_EV_PET_DAMAGE, &pe, &po) == OL_DECISION_VETO) {
            out->vetoed = true;
            return OL_OK;
        }
        total = po.amount;
    }
    out->total = (int32_t)total;

    if ((def = impl_->unit(*g, req.defender)) == nullptr) return OL_OK;
    bool lethal = def->life - total <= 0;
    if (lethal && def->ref.type == OL_UNIT_PLAYER) {
        ol_ev_player_death pd {};
        pd.playerId = def->ref.id;
        pd.deathKind = (def->playerFlags & OL_PLAYER_HARDCORE) ? OL_DEATH_HARDCORE : OL_DEATH_NORMAL;
        pd.killer = req.attacker;
        ol_player_death_out po {};
        if (impl_->dispatch(*g, OL_GAMEPLAY_EV_PLAYER_DEATH, &pd, &po) == OL_DECISION_VETO) {
            out->deathPrevented = true;
            if ((def = impl_->unit(*g, req.defender)) != nullptr) {
                total = def->life > OL_FIXED_ONE ? def->life - OL_FIXED_ONE : 0;
                lethal = false;
                out->total = (int32_t)total;
            }
        }
    }
    if ((def = impl_->unit(*g, req.defender)) == nullptr) return OL_OK;
    def->life = lethal ? 0 : def->life - (int32_t)total;
    impl_->emitFact(*g, OL_FACT_HIT, req.defender, req.skillId, 0, (int32_t)total);

    ol_ev_hit_effect he {};
    he.attacker = req.attacker;
    he.defender = req.defender;
    he.skillId = req.skillId;
    he.effectFlags = req.hitEffects;
    he.totalDamage = (int32_t)total;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_HIT_EFFECT, &he, nullptr);

    if (lethal && (def = impl_->unit(*g, req.defender)) != nullptr) {
        if (def->ref.type == OL_UNIT_PLAYER) def->playerFlags |= OL_PLAYER_DEAD;
        impl_->killUnit(*g, *def, req.attacker, req.skillId);
        out->killed = true;
    }
    return OL_OK;
}

ol_result Server::castSkill(ol_game game, const CastRequest& req, CastResult* out) {
    GAME_OR_RETURN(game);
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    *out = CastResult();
    Unit* caster = impl_->unit(*g, req.caster);
    if (caster == nullptr) return OL_ERR_NOT_FOUND;
    uint32_t level = req.level;
    if (level == 0) {
        auto it = caster->skills.find(req.skillId);
        level = it == caster->skills.end() ? 1 : it->second.first + it->second.second;
    }
    auto cd = caster->cooldownEnd.find(req.skillId);
    if (cd != caster->cooldownEnd.end() && cd->second > g->frame) {
        out->refused = true;
        return OL_OK;
    }

    ol_ev_skill_can_use cu {};
    cu.caster = req.caster;
    cu.skillId = req.skillId;
    cu.level = level;
    ol_skill_can_use_out cuo {};
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_SKILL_CAN_USE, &cu, &cuo, &out->refuseReason) == OL_DECISION_VETO) {
        out->refused = true;
        return OL_OK;
    }

    ol_ev_skill_cast sc {};
    sc.caster = req.caster;
    sc.target = req.target;
    sc.skillId = req.skillId;
    sc.level = level;
    sc.x = req.x;
    sc.y = req.y;
    ol_skill_cast_out sco {};
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_SKILL_CAST, &sc, &sco, &out->refuseReason) == OL_DECISION_VETO) {
        out->refused = true;
        return OL_OK;
    }

    ol_ev_skill_cost cost {};
    cost.caster = req.caster;
    cost.skillId = req.skillId;
    cost.level = level;
    cost.manaCost = req.manaCost;
    cost.cooldownFrames = req.cooldownFrames;
    ol_skill_cost_out costOut {};
    costOut.manaCost = req.manaCost;
    costOut.cooldownFrames = req.cooldownFrames;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_SKILL_COST, &cost, &costOut);

    ol_ev_skill_cooldown cool {};
    cool.caster = req.caster;
    cool.skillId = req.skillId;
    cool.level = level;
    cool.cooldownFrames = costOut.cooldownFrames;
    ol_skill_cooldown_out coolOut {};
    coolOut.cooldownFrames = costOut.cooldownFrames;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_SKILL_COOLDOWN, &cool, &coolOut);

    ol_ev_skill_damage dmg {};
    dmg.caster = req.caster;
    dmg.skillId = req.skillId;
    dmg.level = level;
    std::memcpy(dmg.minDamage, req.minDamage, sizeof(dmg.minDamage));
    std::memcpy(dmg.maxDamage, req.maxDamage, sizeof(dmg.maxDamage));
    ol_skill_damage_out dmgOut {};
    std::memcpy(dmgOut.minDamage, req.minDamage, sizeof(dmgOut.minDamage));
    std::memcpy(dmgOut.maxDamage, req.maxDamage, sizeof(dmgOut.maxDamage));
    impl_->dispatch(*g, OL_GAMEPLAY_EV_SKILL_DAMAGE, &dmg, &dmgOut);

    if ((caster = impl_->unit(*g, req.caster)) == nullptr) return OL_OK;
    if (caster->mana < costOut.manaCost) {
        out->refused = true;
        return OL_OK;
    }
    caster->mana -= costOut.manaCost;
    out->manaCost = costOut.manaCost;
    out->cooldownFrames = coolOut.cooldownFrames;
    std::memcpy(out->minDamage, dmgOut.minDamage, sizeof(out->minDamage));
    std::memcpy(out->maxDamage, dmgOut.maxDamage, sizeof(out->maxDamage));
    impl_->emitFact(*g, OL_FACT_SKILL_COST, req.caster, req.skillId, 0, costOut.manaCost);
    if (coolOut.cooldownFrames != 0) {
        caster->cooldownEnd[req.skillId] = g->frame + coolOut.cooldownFrames;
        impl_->emitFact(*g, OL_FACT_COOLDOWN_END, req.caster, req.skillId, 0,
                        (int32_t)(g->frame + coolOut.cooldownFrames));
    }

    /* registered skill functions whose runtime id is this skill: START, then DO */
    std::vector<Registration> fns;
    {
        std::lock_guard lock(impl_->mu);
        for (const auto& r : impl_->registrations)
            if (r.kind == RegKind::SkillFn && r.id == req.skillId) fns.push_back(r);
    }
    for (uint32_t kind : {OL_SKILL_FN_SERVER_START, OL_SKILL_FN_SERVER_DO}) {
        for (const auto& r : fns) {
            if (r.fnKind != kind) continue;
            CallContext ctx;
            ctx.plugin = r.plugin;
            CallContext* saved = currentCall();
            currentCall() = &ctx;
            int32_t v = reinterpret_cast<ol_skill_function>(r.fn)(r.userData, g->handle, req.caster, req.skillId,
                                                                    level, req.target, req.x, req.y);
            currentCall() = saved;
            if (kind == OL_SKILL_FN_SERVER_DO) out->functionResult = v;
        }
    }
    return OL_OK;
}

ol_result Server::grantExperience(ol_game game, uint32_t playerId, uint32_t baseAmount, ol_unit_ref source,
                                  uint32_t* outAmount) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr || outAmount == nullptr) return p ? OL_ERR_INVALID_ARG : OL_ERR_NOT_FOUND;
    uint32_t partySize = 1;
    if (p->partyId != OL_NO_PARTY) {
        partySize = 0;
        for (uint32_t id : g->players)
            if (impl_->player(*g, id)->partyId == p->partyId) ++partySize;
    }
    ol_ev_experience ev {};
    ev.playerId = playerId;
    ev.baseAmount = baseAmount;
    ev.level = p->level;
    ev.partySize = partySize;
    ev.source = source;
    ol_experience_out o {};
    o.amount = baseAmount;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_EXPERIENCE, &ev, &o);
    if ((p = impl_->player(*g, playerId)) != nullptr) p->experience += o.amount;
    *outAmount = o.amount;
    return OL_OK;
}

ol_result Server::regen(ol_game game, ol_unit_ref unit, uint32_t kind, int32_t amountFixed, int32_t* outApplied) {
    GAME_OR_RETURN(game);
    if (kind > OL_REGEN_STAMINA || outApplied == nullptr) return OL_ERR_INVALID_ARG;
    if (impl_->unit(*g, unit) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_regen ev {};
    ev.unit = unit;
    ev.kind = kind;
    ev.amount = amountFixed;
    ol_regen_out o {};
    o.amount = amountFixed;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_REGEN, &ev, &o);
    Unit* u = impl_->unit(*g, unit);
    if (u != nullptr && u->alive) {
        if (kind == OL_REGEN_LIFE) u->life = std::clamp(u->life + o.amount, 0, u->maxLife);
        if (kind == OL_REGEN_MANA) u->mana = std::clamp(u->mana + o.amount, 0, u->maxMana);
    }
    *outApplied = o.amount;
    return OL_OK;
}

ol_result Server::setSkill(ol_game game, ol_unit_ref unit, uint32_t skillId, uint32_t baseLevel, uint32_t bonus) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr) return OL_ERR_NOT_FOUND;
    u->skills[skillId] = {baseLevel, bonus};
    return OL_OK;
}

void Server::setRuleConstant(const char* name, int32_t value) {
    std::lock_guard lock(impl_->mu);
    impl_->ruleConstants[name] = value;
}

void Server::setMissileCollision(uint32_t missileClassId, uint32_t collideType) {
    std::lock_guard lock(impl_->mu);
    impl_->missileCollision[missileClassId] = collideType;
}

namespace {

bool findRegistration(Server::Impl* impl, RegKind kind, uint32_t id, Registration* out) {
    std::lock_guard lock(impl->mu);
    for (const auto& r : impl->registrations)
        if (r.kind == kind && r.id == id) {
            *out = r;
            return true;
        }
    return false;
}

struct CallScope {
    explicit CallScope(uint64_t plugin) : saved(currentCall()) {
        ctx.plugin = plugin;
        currentCall() = &ctx;
    }
    ~CallScope() { currentCall() = saved; }
    CallContext ctx;
    CallContext* saved;
};

} // namespace

ol_result Server::runMissileFunction(ol_game game, uint32_t functionId, ol_unit_ref missile, int32_t* outResult) {
    GAME_OR_RETURN(game);
    Registration r;
    if (outResult == nullptr) return OL_ERR_INVALID_ARG;
    if (!findRegistration(impl_.get(), RegKind::MissileFn, functionId, &r)) return OL_ERR_NOT_FOUND;
    CallScope scope(r.plugin);
    *outResult = reinterpret_cast<ol_missile_function>(r.fn)(r.userData, g->handle, missile);
    return OL_OK;
}

ol_result Server::runCalc(ol_game game, uint32_t calcId, ol_unit_ref unit, uint32_t skillId, uint32_t level,
                          int32_t* outResult) {
    GAME_OR_RETURN(game);
    Registration r;
    if (outResult == nullptr) return OL_ERR_INVALID_ARG;
    if (!findRegistration(impl_.get(), RegKind::Calc, calcId, &r)) return OL_ERR_NOT_FOUND;
    CallScope scope(r.plugin);
    *outResult = reinterpret_cast<ol_calc_function>(r.fn)(r.userData, g->handle, unit, skillId, level);
    return OL_OK;
}

ol_result Server::runItemEvent(ol_game game, uint32_t kind, ol_unit_ref owner, ol_unit_ref other, uint32_t itemId,
                               uint32_t* outCalls) {
    GAME_OR_RETURN(game);
    if (outCalls == nullptr || kind > OL_ITEM_EVENT_ON_DEATH) return OL_ERR_INVALID_ARG;
    std::vector<Registration> list;
    {
        std::lock_guard lock(impl_->mu);
        for (const auto& r : impl_->registrations)
            if (r.kind == RegKind::ItemEvent && r.fnKind == kind) list.push_back(r);
    }
    for (const auto& r : list) {
        CallScope scope(r.plugin);
        reinterpret_cast<ol_item_event_function>(r.fn)(r.userData, g->handle, owner, other, itemId);
    }
    *outCalls = (uint32_t)list.size();
    return OL_OK;
}

ol_result Server::runItemProperty(ol_game game, uint32_t propertyId, uint32_t itemId, int32_t param,
                                  int32_t* outValue) {
    GAME_OR_RETURN(game);
    Registration r;
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    if (!findRegistration(impl_.get(), RegKind::ItemProperty, propertyId, &r)) return OL_ERR_NOT_FOUND;
    CallScope scope(r.plugin);
    int32_t v = 0;
    ol_result res = reinterpret_cast<ol_item_property_function>(r.fn)(r.userData, g->handle, itemId, param, &v);
    *outValue = v;
    return res;
}

/* ---- Items --------------------------------------------------------------- */

ol_result Server::giveItem(ol_game game, const ItemConfig& c, uint32_t* outItemId) {
    GAME_OR_RETURN(game);
    uint32_t classId = 0;
    if (outItemId == nullptr || c.quality < OL_QUALITY_LOW || c.quality > OL_QUALITY_CRAFTED || c.ilvl < 1 ||
        c.ilvl > 99)
        return OL_ERR_INVALID_ARG;
    if (!impl_->itemCode(c.code, &classId)) return OL_ERR_NOT_FOUND;
    if (c.owner.type != OL_UNIT_NONE && impl_->unit(*g, c.owner) == nullptr) return OL_ERR_NOT_FOUND;
    Item it;
    it.id = g->nextItemId++;
    it.classId = classId;
    it.code = c.code;
    it.quality = c.quality;
    it.ilvl = c.ilvl;
    it.flags = c.itemFlags;
    it.owner = c.owner;
    it.location = c.location;
    it.seed = c.seed;
    it.durability = it.maxDurability = 20;
    g->items[it.id] = it;
    *outItemId = it.id;
    return OL_OK;
}

ol_result Server::setItemProperties(ol_game game, uint32_t itemId, const std::vector<ol_item_property>& properties) {
    GAME_OR_RETURN(game);
    Item* it = impl_->item(*g, itemId);
    if (it == nullptr) return OL_ERR_NOT_FOUND;
    it->properties = properties;
    return OL_OK;
}

ol_result Server::rollItem(ol_game game, const RollRequest& r, uint32_t* outItemId) {
    GAME_OR_RETURN(game);
    uint32_t classId = 0;
    if (outItemId == nullptr || r.quality > OL_QUALITY_CRAFTED || r.ilvl > 99) return OL_ERR_INVALID_ARG;
    if (!impl_->itemCode(r.code, &classId)) return OL_ERR_NOT_FOUND;
    bool vetoed = false;
    uint32_t seed = impl_->nextRandom(*g, kHostPlugin, 0);
    *outItemId = impl_->createItem(*g, r.code, r.quality, r.ilvl, seed, r.owner, r.location, r.sourceKind, r.playerId,
                                   r.source, &vetoed);
    return vetoed ? (ol_result)OL_ERR_DENIED : (*outItemId ? OL_OK : OL_ERR_INTERNAL);
}

ol_result Server::dropFromTreasureClass(ol_game game, ol_unit_ref source, uint32_t playerId, uint32_t treasureClass,
                                        uint32_t* outItemId) {
    GAME_OR_RETURN(game);
    if (outItemId == nullptr) return OL_ERR_INVALID_ARG;
    *outItemId = 0;
    ol_ev_item_drop ev {};
    ev.source = source;
    ev.playerId = playerId;
    ev.treasureClass = treasureClass;
    ol_item_drop_out o {};
    o.treasureClass = treasureClass;
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_ITEM_DROP, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    const auto& catalog = builtinCatalog();
    const CatalogEntry& e = catalog[o.treasureClass % catalog.size()];
    uint32_t ilvl = 1;
    if (Unit* src = impl_->unit(*g, source)) ilvl = std::clamp(src->level, 1u, 99u);
    bool vetoed = false;
    uint32_t seed = impl_->nextRandom(*g, kHostPlugin, 0);
    *outItemId = impl_->createItem(*g, e.code, OL_QUALITY_ROLL, ilvl, seed, ol_unit_ref {OL_UNIT_NONE, 0},
                                   OL_ITEM_LOC_GROUND, OL_ROLL_DROP, playerId, source, &vetoed);
    return vetoed ? (ol_result)OL_ERR_DENIED : OL_OK;
}

namespace {

ol_result ownedItem(Server::Impl* impl, Game& g, uint32_t playerId, uint32_t itemId, Item** out) {
    if (impl->player(g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    Item* it = impl->item(g, itemId);
    if (it == nullptr) return OL_ERR_NOT_FOUND;
    *out = it;
    return OL_OK;
}

} // namespace

ol_result Server::useItem(ol_game game, uint32_t playerId, uint32_t itemId) {
    GAME_OR_RETURN(game);
    Item* it = nullptr;
    if (ol_result r = ownedItem(impl_.get(), *g, playerId, itemId, &it); r != OL_OK) return r;
    ol_ev_item_use ev {};
    ev.playerId = playerId;
    ev.itemId = itemId;
    ev.code = it->code;
    ol_item_use_out o {};
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_ITEM_USE, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    if ((it = impl_->item(*g, itemId)) != nullptr && (it->code == OL_ITEM_CODE('h', 'p', '1', ' '))) {
        if (Unit* p = impl_->player(*g, playerId)) p->life = std::min(p->maxLife, p->life + OL_TO_FIXED(25));
        g->items.erase(itemId);
    } else if (it != nullptr && it->code == OL_ITEM_CODE('m', 'p', '1', ' ')) {
        if (Unit* p = impl_->player(*g, playerId)) p->mana = std::min(p->maxMana, p->mana + OL_TO_FIXED(25));
        g->items.erase(itemId);
    }
    return OL_OK;
}

ol_result Server::equipItem(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t bodyLoc) {
    GAME_OR_RETURN(game);
    Item* it = nullptr;
    if (ol_result r = ownedItem(impl_.get(), *g, playerId, itemId, &it); r != OL_OK) return r;
    ol_ev_item_equip ev {};
    ev.playerId = playerId;
    ev.itemId = itemId;
    ev.bodyLoc = bodyLoc;
    ol_item_equip_out o {};
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_ITEM_EQUIP, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    if ((it = impl_->item(*g, itemId)) != nullptr) {
        it->owner = ol_unit_ref {OL_UNIT_PLAYER, playerId};
        it->location = OL_ITEM_LOC_EQUIPPED;
        it->bodyLoc = bodyLoc;
    }
    return OL_OK;
}

ol_result Server::moveItem(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t toLoc) {
    GAME_OR_RETURN(game);
    Item* it = nullptr;
    if (toLoc > OL_ITEM_LOC_VENDOR) return OL_ERR_INVALID_ARG;
    if (ol_result r = ownedItem(impl_.get(), *g, playerId, itemId, &it); r != OL_OK) return r;
    ol_ev_item_move ev {};
    ev.playerId = playerId;
    ev.itemId = itemId;
    ev.fromLoc = it->location;
    ev.toLoc = toLoc;
    ol_item_move_out o {};
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_ITEM_MOVE, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    if ((it = impl_->item(*g, itemId)) != nullptr) {
        it->location = toLoc;
        it->owner = toLoc == OL_ITEM_LOC_GROUND ? ol_unit_ref {OL_UNIT_NONE, 0} : ol_unit_ref {OL_UNIT_PLAYER, playerId};
    }
    return OL_OK;
}

ol_result Server::transmute(ol_game game, uint32_t playerId, uint32_t recipeId, uint32_t inputCount,
                            uint32_t* outRecipe) {
    GAME_OR_RETURN(game);
    if (outRecipe == nullptr) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_cube_transmute ev {};
    ev.playerId = playerId;
    ev.recipeId = recipeId;
    ev.inputCount = inputCount;
    ol_cube_transmute_out o {};
    o.recipeId = recipeId;
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_CUBE_TRANSMUTE, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    *outRecipe = o.recipeId;
    return OL_OK;
}

ol_result Server::checkRuneword(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t runewordId,
                                uint32_t* outRuneword) {
    GAME_OR_RETURN(game);
    Item* it = nullptr;
    if (outRuneword == nullptr) return OL_ERR_INVALID_ARG;
    if (ol_result r = ownedItem(impl_.get(), *g, playerId, itemId, &it); r != OL_OK) return r;
    ol_ev_runeword_check ev {};
    ev.playerId = playerId;
    ev.itemId = itemId;
    ev.runewordId = runewordId;
    ol_runeword_check_out o {};
    o.runewordId = runewordId;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_RUNEWORD_CHECK, &ev, &o);
    *outRuneword = o.runewordId;
    return OL_OK;
}

ol_result Server::itemRequirements(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t req[3]) {
    GAME_OR_RETURN(game);
    Item* it = nullptr;
    if (req == nullptr) return OL_ERR_INVALID_ARG;
    if (ol_result r = ownedItem(impl_.get(), *g, playerId, itemId, &it); r != OL_OK) return r;
    ol_ev_item_require ev {};
    ev.playerId = playerId;
    ev.itemId = itemId;
    ev.reqLevel = req[0];
    ev.reqStr = req[1];
    ev.reqDex = req[2];
    ol_item_require_out o {};
    o.reqLevel = req[0];
    o.reqStr = req[1];
    o.reqDex = req[2];
    impl_->dispatch(*g, OL_GAMEPLAY_EV_ITEM_REQUIRE, &ev, &o);
    req[0] = o.reqLevel;
    req[1] = o.reqStr;
    req[2] = o.reqDex;
    return OL_OK;
}

ol_result Server::gamble(ol_game game, uint32_t playerId, uint32_t maxIlvl, uint32_t offers, uint32_t out[2]) {
    GAME_OR_RETURN(game);
    if (out == nullptr || maxIlvl < 1 || maxIlvl > 99 || offers > 64) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_gamble ev {};
    ev.playerId = playerId;
    ev.maxIlvl = maxIlvl;
    ev.offers = offers;
    ol_gamble_out o {};
    o.maxIlvl = maxIlvl;
    o.offers = offers;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_GAMBLE, &ev, &o);
    out[0] = o.maxIlvl;
    out[1] = o.offers;
    return OL_OK;
}

/* ---- Stash --------------------------------------------------------------- */

ol_result Server::setStashLayout(ol_game game, uint32_t playerId, uint32_t stashKind, uint32_t pages, uint32_t width,
                                 uint32_t height) {
    GAME_OR_RETURN(game);
    if (stashKind > OL_STASH_SHARED || pages == 0 || width == 0 || height == 0) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    Stash& s = g->stashes[{playerId, stashKind}];
    s.pages = pages;
    s.width = width;
    s.height = height;
    return OL_OK;
}

ol_result Server::placeInStash(ol_game game, uint32_t playerId, uint32_t stashKind, uint32_t page, uint32_t x,
                               uint32_t y, uint32_t itemId) {
    GAME_OR_RETURN(game);
    if (stashKind > OL_STASH_SHARED) return OL_ERR_INVALID_ARG;
    auto sit = g->stashes.find({playerId, stashKind});
    Item* it = impl_->item(*g, itemId);
    if (sit == g->stashes.end() || it == nullptr) return OL_ERR_NOT_FOUND;
    Stash& s = sit->second;
    if (page >= s.pages || x >= s.width || y >= s.height) return OL_ERR_INVALID_ARG;
    for (const auto& slot : s.slots)
        if ((slot.page == page && slot.x == x && slot.y == y) || slot.itemId == itemId) return OL_ERR_CONFLICT;
    s.slots.push_back(StashSlot {page, x, y, itemId});
    it->owner = ol_unit_ref {OL_UNIT_PLAYER, playerId};
    it->location = OL_ITEM_LOC_STORED;
    impl_->stashChanged(*g, playerId, stashKind, page, OL_STASH_ITEM_ADDED, itemId);
    return OL_OK;
}

/* ---- Monsters, pets ------------------------------------------------------- */

ol_result Server::spawnMonster(ol_game game, const MonsterConfig& config, ol_unit_ref* outUnit) {
    GAME_OR_RETURN(game);
    if (config.spawnKind > OL_SPAWN_PLUGIN) return OL_ERR_INVALID_ARG;
    return impl_->spawn(*g, config, outUnit);
}

ol_result Server::monsterAi(ol_game game, ol_unit_ref monster, uint32_t state, ol_unit_ref target,
                            uint32_t* outState) {
    GAME_OR_RETURN(game);
    if (outState == nullptr || state > OL_AI_PATROL) return OL_ERR_INVALID_ARG;
    Unit* u = impl_->unit(*g, monster);
    if (u == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_monster_ai ev {};
    ev.monster = monster;
    ev.aiId = u->aiId;
    ev.state = state;
    ev.target = target;
    ol_monster_ai_out o {};
    o.state = state;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_MONSTER_AI, &ev, &o);
    *outState = o.state;
    return OL_OK;
}

static Unit makePet(Game& g, const Unit& owner, uint32_t petKind, uint32_t classId, uint32_t skillId, int32_t life) {
    Unit u;
    u.ref = ol_unit_ref {OL_UNIT_MONSTER, g.nextUnitId[OL_UNIT_MONSTER]++};
    u.classId = classId;
    u.areaId = owner.areaId;
    u.x = owner.x + 1;
    u.y = owner.y + 1;
    u.life = u.maxLife = OL_TO_FIXED(life > 0 ? life : 1);
    u.owner = owner.ref;
    u.pet = true;
    u.petKind = petKind;
    u.petSkill = skillId;
    u.petPlayer = owner.ref.id;
    return u;
}

ol_result Server::setHireling(ol_game game, uint32_t playerId, uint32_t classId, uint32_t level, int32_t life,
                              ol_unit_ref* outUnit) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr) return OL_ERR_NOT_FOUND;
    auto old = g->hirelings.find(playerId);
    if (old != g->hirelings.end()) g->units.erase(unitKey(ol_unit_ref {OL_UNIT_MONSTER, old->second}));
    Unit u = makePet(*g, *p, OL_PET_HIRELING, classId, 0, life);
    u.level = level;
    g->hirelings[playerId] = u.ref.id;
    if (outUnit != nullptr) *outUnit = u.ref;
    g->units[unitKey(u.ref)] = u;
    return OL_OK;
}

ol_result Server::addSummon(ol_game game, uint32_t playerId, uint32_t petKind, uint32_t classId, uint32_t skillId,
                            int32_t life, ol_unit_ref* outUnit) {
    GAME_OR_RETURN(game);
    if (petKind != OL_PET_SUMMON && petKind != OL_PET_REVIVE) return OL_ERR_INVALID_ARG;
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr) return OL_ERR_NOT_FOUND;
    Unit u = makePet(*g, *p, petKind, classId, skillId, life);
    if (outUnit != nullptr) *outUnit = u.ref;
    g->units[unitKey(u.ref)] = u;
    return OL_OK;
}

ol_result Server::petAi(ol_game game, ol_unit_ref pet, uint32_t state, ol_unit_ref target, uint32_t* outState) {
    GAME_OR_RETURN(game);
    if (outState == nullptr || state > OL_AI_PATROL) return OL_ERR_INVALID_ARG;
    Unit* u = impl_->unit(*g, pet);
    if (u == nullptr || !u->pet) return OL_ERR_NOT_FOUND;
    ol_ev_pet_ai ev {};
    ev.pet = pet;
    ev.state = state;
    ev.target = target;
    ol_pet_ai_out o {};
    o.state = state;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_PET_AI, &ev, &o);
    *outState = o.state;
    return OL_OK;
}

/* ---- World --------------------------------------------------------------- */

ol_result Server::addArea(ol_game game, const AreaConfig& config) {
    GAME_OR_RETURN(game);
    if (config.areaId == 0 || config.width == 0 || config.height == 0 || config.act > 4) return OL_ERR_INVALID_ARG;
    if (g->areas.count(config.areaId)) return OL_ERR_CONFLICT;
    impl_->addAreaInternal(*g, config);
    return OL_OK;
}

ol_result Server::movePlayer(ol_game game, uint32_t playerId, uint32_t areaId, int32_t x, int32_t y) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr || g->areas.count(areaId) == 0) return OL_ERR_NOT_FOUND;
    impl_->enterArea(*g, *p, areaId, x, y);
    return OL_OK;
}

static ol_result travel(Server::Impl* impl, Game* g, uint32_t eventId, uint32_t playerId, uint32_t toArea) {
    Unit* p = impl->player(*g, playerId);
    if (p == nullptr || g->areas.count(toArea) == 0) return OL_ERR_NOT_FOUND;
    ol_ev_town_portal ev {}; /* same layout as ol_ev_waypoint */
    static_assert(sizeof(ol_ev_town_portal) == sizeof(ol_ev_waypoint), "travel events share a layout");
    ev.playerId = playerId;
    ev.fromAreaId = p->areaId;
    ev.toAreaId = toArea;
    ol_town_portal_out o {};
    if (impl->dispatch(*g, eventId, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    if ((p = impl->player(*g, playerId)) != nullptr) impl->enterArea(*g, *p, toArea, 0, 0);
    return OL_OK;
}

ol_result Server::townPortal(ol_game game, uint32_t playerId, uint32_t toAreaId) {
    GAME_OR_RETURN(game);
    return travel(impl_.get(), g, OL_GAMEPLAY_EV_TOWN_PORTAL, playerId, toAreaId);
}

ol_result Server::waypoint(ol_game game, uint32_t playerId, uint32_t toAreaId) {
    GAME_OR_RETURN(game);
    return travel(impl_.get(), g, OL_GAMEPLAY_EV_WAYPOINT, playerId, toAreaId);
}

ol_result Server::questStep(ol_game game, uint32_t playerId, uint32_t questId, uint32_t bit, bool set) {
    GAME_OR_RETURN(game);
    if (bit > 15) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    uint32_t& word = g->quests[{playerId, questId}];
    uint32_t old = word;
    word = set ? (word | (1u << bit)) : (word & ~(1u << bit));
    ol_ev_quest_step ev {};
    ev.playerId = playerId;
    ev.questId = questId;
    ev.bit = bit;
    ev.set = set ? 1u : 0u;
    ev.oldWord = old;
    ev.newWord = word;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_QUEST_STEP, &ev, nullptr);
    return OL_OK;
}

ol_result Server::ambient(ol_game game, uint32_t areaId, uint32_t soundId, int32_t x, int32_t y) {
    GAME_OR_RETURN(game);
    if (g->areas.count(areaId) == 0) return OL_ERR_NOT_FOUND;
    ol_ev_area_ambient ev {};
    ev.areaId = areaId;
    ev.soundId = soundId;
    ev.x = x;
    ev.y = y;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_AREA_AMBIENT, &ev, nullptr);
    return OL_OK;
}

/* ---- Host: chat ------------------------------------------------------------ */

ol_result Server::chat(ol_game game, uint32_t playerId, uint32_t kind, const char* text, std::string* outText) {
    GAME_OR_RETURN(game);
    if (text == nullptr) return OL_ERR_INVALID_ARG;
    size_t len = std::strlen(text);
    if (len < 1 || len > OL_GAMEPLAY_TEXT_MAX - 1) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_chat ev {};
    ev.playerId = playerId;
    ev.kind = kind;
    ev.len = (uint32_t)len;
    std::memcpy(ev.text, text, len);
    ol_chat_out o {};
    o.len = (uint32_t)len;
    std::memcpy(o.text, text, len);
    if (impl_->dispatch(*g, OL_GAMEPLAY_EV_CHAT, &ev, &o) == OL_DECISION_VETO) return OL_ERR_DENIED;
    ChatLine line;
    line.playerId = playerId;
    line.text.assign(o.text, o.len);
    g->chat.push_back(line);
    if (outText != nullptr) *outText = line.text;
    for (Observer* obs : impl_->observerSnapshot()) obs->onChat(g->handle, line);
    return OL_OK;
}

/* ---- NPCs ---------------------------------------------------------------- */

ol_result Server::addNpc(ol_game game, const NpcConfig& config, ol_unit_ref* outUnit) {
    GAME_OR_RETURN(game);
    if (g->areas.count(config.areaId) == 0) return OL_ERR_NOT_FOUND;
    Unit u;
    u.ref = ol_unit_ref {OL_UNIT_MONSTER, g->nextUnitId[OL_UNIT_MONSTER]++};
    u.classId = config.npcClass;
    u.npc = true;
    u.npcClass = config.npcClass;
    u.areaId = config.areaId;
    u.x = config.x;
    u.y = config.y;
    u.questId = config.questId;
    u.life = u.maxLife = OL_TO_FIXED(100);
    for (const auto& [id, text] : config.dialog) u.dialog[id] = text;
    if (outUnit != nullptr) *outUnit = u.ref;
    g->units[unitKey(u.ref)] = u;
    return OL_OK;
}

ol_result Server::npcInteract(ol_game game, uint32_t playerId, ol_unit_ref npc, uint32_t kind, uint32_t message) {
    GAME_OR_RETURN(game);
    if (kind > OL_NPC_CLOSE) return OL_ERR_INVALID_ARG;
    Unit* n = impl_->unit(*g, npc);
    if (impl_->player(*g, playerId) == nullptr || n == nullptr || !n->npc) return OL_ERR_NOT_FOUND;
    ol_ev_npc_interact ev {};
    ev.playerId = playerId;
    ev.npcClass = n->npcClass;
    ev.npc = npc;
    ev.kind = kind;
    ev.message = message;
    ol_npc_interact_out o {};
    return impl_->dispatch(*g, OL_GAMEPLAY_EV_NPC_INTERACT, &ev, &o) == OL_DECISION_VETO ? (ol_result)OL_ERR_DENIED : OL_OK;
}

ol_result Server::vendorStock(ol_game game, uint32_t playerId, ol_unit_ref npc, bool gambleWindow, uint32_t maxIlvl,
                              uint32_t offers, uint32_t out[2]) {
    GAME_OR_RETURN(game);
    if (out == nullptr || maxIlvl < 1 || maxIlvl > 99 || offers > 64) return OL_ERR_INVALID_ARG;
    Unit* n = impl_->unit(*g, npc);
    if (impl_->player(*g, playerId) == nullptr || n == nullptr || !n->npc) return OL_ERR_NOT_FOUND;
    ol_ev_vendor_stock ev {};
    ev.playerId = playerId;
    ev.npcClass = n->npcClass;
    ev.npc = npc;
    ev.gamble = gambleWindow ? 1u : 0u;
    ev.maxIlvl = maxIlvl;
    ev.offers = offers;
    ol_vendor_stock_out o {};
    o.maxIlvl = maxIlvl;
    o.offers = offers;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_VENDOR_STOCK, &ev, &o);
    out[0] = o.maxIlvl;
    out[1] = o.offers;
    return OL_OK;
}

ol_result Server::vendorPrice(ol_game game, uint32_t playerId, uint32_t npcClass, uint32_t itemId, bool isBuy,
                              int32_t basePrice, int32_t* outPrice) {
    GAME_OR_RETURN(game);
    if (outPrice == nullptr || basePrice < 0) return OL_ERR_INVALID_ARG;
    if (impl_->player(*g, playerId) == nullptr || impl_->item(*g, itemId) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_vendor_price ev {};
    ev.playerId = playerId;
    ev.npcClass = npcClass;
    ev.itemId = itemId;
    ev.isBuy = isBuy ? 1u : 0u;
    ev.price = basePrice;
    ol_vendor_price_out o {};
    o.price = basePrice;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_VENDOR_PRICE, &ev, &o);
    *outPrice = o.price;
    return OL_OK;
}

ol_result Server::setGold(ol_game game, uint32_t playerId, int32_t gold) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr) return OL_ERR_NOT_FOUND;
    if (gold < 0) return OL_ERR_INVALID_ARG;
    p->gold = gold;
    return OL_OK;
}

ol_result Server::getGold(ol_game game, uint32_t playerId, int32_t* outGold) {
    GAME_OR_RETURN(game);
    Unit* p = impl_->player(*g, playerId);
    if (p == nullptr || outGold == nullptr) return p ? OL_ERR_INVALID_ARG : OL_ERR_NOT_FOUND;
    *outGold = p->gold;
    return OL_OK;
}

ol_result Server::saveCharacter(ol_game game, uint32_t playerId) {
    GAME_OR_RETURN(game);
    if (impl_->player(*g, playerId) == nullptr) return OL_ERR_NOT_FOUND;
    ol_ev_save ev {};
    ev.playerId = playerId;
    impl_->dispatch(*g, OL_GAMEPLAY_EV_SAVE, &ev, nullptr);
    return OL_OK;
}

/* ---- Inspection ---------------------------------------------------------- */

ol_result Server::unitLife(ol_game game, ol_unit_ref unit, int32_t* outLifeFixed) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr || outLifeFixed == nullptr) return u ? OL_ERR_INVALID_ARG : OL_ERR_NOT_FOUND;
    *outLifeFixed = u->life;
    return OL_OK;
}

ol_result Server::unitMana(ol_game game, ol_unit_ref unit, int32_t* outManaFixed) {
    GAME_OR_RETURN(game);
    Unit* u = impl_->unit(*g, unit);
    if (u == nullptr || outManaFixed == nullptr) return u ? OL_ERR_INVALID_ARG : OL_ERR_NOT_FOUND;
    *outManaFixed = u->mana;
    return OL_OK;
}

ol_result Server::itemExists(ol_game game, uint32_t itemId, bool* outExists) {
    GAME_OR_RETURN(game);
    if (outExists == nullptr) return OL_ERR_INVALID_ARG;
    *outExists = g->items.count(itemId) != 0;
    return OL_OK;
}

uint32_t Server::pendingActions(ol_game game, ol_plugin plugin) const {
    std::lock_guard lock(impl_->mu);
    auto it = impl_->games.find(game.value);
    if (it == impl_->games.end()) return 0;
    uint32_t n = 0;
    for (const auto& a : it->second->pending)
        if (a.plugin == plugin.value) ++n;
    return n;
}

std::vector<ChatLine> Server::chatLines(ol_game game) const {
    std::lock_guard lock(impl_->mu);
    auto it = impl_->games.find(game.value);
    return it == impl_->games.end() ? std::vector<ChatLine>() : it->second->chat;
}

std::vector<MarkerRecord> Server::markers(ol_game game) const {
    std::lock_guard lock(impl_->mu);
    auto it = impl_->games.find(game.value);
    return it == impl_->games.end() ? std::vector<MarkerRecord>() : it->second->markers;
}

/* ---- The host backend table ------------------------------------------------ */

namespace {

Server::Impl* implOf(void* userData) {
    accessNote() = AccessNote {}; /* host calls record no plugin detail */
    return static_cast<Server::Impl*>(userData);
}

ol_result OL_CALL be_onGameCreate(void* ud, ol_game game, const ol_ev_game_create* info) noexcept {
    if (info == nullptr || game.value == 0) return OL_ERR_INVALID_ARG;
    Server::Impl* impl = implOf(ud);
    GameConfig c;
    c.name.assign(info->name, strnlen(info->name, sizeof(info->name)));
    c.difficulty = info->difficulty;
    c.gameFlags = info->gameFlags;
    c.mapSeed = info->mapSeed;
    bumpGameHandle(game.value);
    return createGameWithHandle(impl, c, game.value, nullptr);
}

ol_result OL_CALL be_onGameDestroy(void* ud, ol_game game, uint32_t reason) noexcept {
    return implOf(ud)->server->destroyGame(game, reason);
}

ol_result OL_CALL be_onGameFrame(void* ud, ol_game game, uint32_t) noexcept {
    return implOf(ud)->server->stepFrame(game, 1);
}

ol_result OL_CALL be_onClientJoin(void* ud, ol_game game, const ol_ev_client_join* info) noexcept {
    if (info == nullptr) return OL_ERR_INVALID_ARG;
    Server::Impl* impl = implOf(ud);
    Game* g = nullptr;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    PlayerConfig c;
    c.name.assign(info->name, strnlen(info->name, sizeof(info->name)));
    c.classId = info->classId;
    c.level = info->level;
    c.playerFlags = info->playerFlags;
    c.areaId = g->areas.empty() ? 0 : g->areas.begin()->first;
    ol_result r = joinWithId(impl, g, c, info->playerId);
    if (r == OL_OK && info->playerId >= g->nextUnitId[OL_UNIT_PLAYER]) g->nextUnitId[OL_UNIT_PLAYER] = info->playerId + 1;
    return r;
}

ol_result OL_CALL be_onClientLeave(void* ud, ol_game game, uint32_t playerId, uint32_t reason) noexcept {
    return implOf(ud)->server->leavePlayer(game, playerId, reason);
}

ol_result OL_CALL be_dispatchEvent(void* ud, ol_game game, uint32_t eventId, const ol_gameplay_event* payload,
                                   void* out) noexcept {
    Server::Impl* impl = implOf(ud);
    const EventInfo* info = findEvent(eventId);
    if (payload == nullptr || info == nullptr) return OL_ERR_INVALID_ARG;
    if (payload->structSize < info->size) return OL_ERR_BAD_STRUCT_SIZE;
    if ((info->outSize != 0) != (out != nullptr)) return OL_ERR_INVALID_ARG;
    Game* g = nullptr;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    alignas(16) uint8_t copy[512];
    std::memcpy(copy, payload, info->size);
    return impl->dispatch(*g, eventId, copy, out);
}

ol_result OL_CALL be_submitAction(void* ud, ol_game game, uint32_t actionId, const void* request) noexcept {
    Server::Impl* impl = implOf(ud);
    Game* g = nullptr;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    const ActionInfo* info = findAction(actionId);
    if (request == nullptr) return OL_ERR_INVALID_ARG;
    if (info == nullptr || !impl->areaEnabled(info->area)) return OL_ERR_NOT_FOUND;
    uint32_t size = 0;
    std::memcpy(&size, request, sizeof(size));
    if (size < info->size) return OL_ERR_BAD_STRUCT_SIZE;
    if (ol_result r = impl->validateAction(*g, actionId, request); r != OL_OK) return r;
    PendingAction a;
    a.plugin = kHostPlugin;
    a.actionId = actionId;
    a.spawn = info->spawn;
    a.bytes.assign(static_cast<const uint8_t*>(request), static_cast<const uint8_t*>(request) + info->size);
    g->pending.push_back(std::move(a));
    return OL_OK;
}

ol_result OL_CALL be_getGameInfo(void* ud, ol_game game, ol_game_info* out) noexcept {
    Game* g = nullptr;
    if (ol_result r = implOf(ud)->gameFor(game, &g); r != OL_OK) return r;
    ol_game_info v {};
    v.structSize = sizeof(v);
    v.difficulty = g->config.difficulty;
    v.gameFlags = g->config.gameFlags;
    v.mapSeed = g->config.mapSeed;
    v.frame = g->frame;
    v.playerCount = (uint32_t)g->players.size();
    std::strncpy(v.name, g->config.name.c_str(), sizeof(v.name) - 1);
    return writeOut(out, v);
}

ol_result OL_CALL be_enumPlayers(void* ud, ol_game game, uint32_t* outIds, uint32_t capacity,
                                 uint32_t* outCount) noexcept {
    Game* g = nullptr;
    if (ol_result r = implOf(ud)->gameFor(game, &g); r != OL_OK) return r;
    return writeArray(outIds, capacity, g->players, outCount);
}

ol_result OL_CALL be_getPlayer(void* ud, ol_game game, uint32_t playerId, ol_player_view* out) noexcept {
    Server::Impl* impl = implOf(ud);
    Game* g = nullptr;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    Unit* p = impl->player(*g, playerId);
    if (p == nullptr) return OL_ERR_NOT_FOUND;
    ol_player_view v {};
    v.structSize = sizeof(v);
    v.playerId = playerId;
    v.classId = p->classId;
    v.level = p->level;
    v.playerFlags = p->playerFlags;
    v.areaId = p->areaId;
    v.x = p->x;
    v.y = p->y;
    v.partyId = p->partyId;
    std::strncpy(v.name, p->name.c_str(), sizeof(v.name) - 1);
    return writeOut(out, v);
}

ol_result OL_CALL be_getRelation(void* ud, ol_game game, uint32_t fromPlayer, uint32_t toPlayer,
                                 uint32_t* outFlags) noexcept {
    Server::Impl* impl = implOf(ud);
    Game* g = nullptr;
    if (outFlags == nullptr) return OL_ERR_INVALID_ARG;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    Unit* a = impl->player(*g, fromPlayer);
    Unit* b = impl->player(*g, toPlayer);
    if (a == nullptr || b == nullptr) return OL_ERR_NOT_FOUND;
    auto it = g->relations.find({fromPlayer, toPlayer});
    uint32_t flags = it == g->relations.end() ? 0 : it->second;
    if (a->partyId != OL_NO_PARTY && a->partyId == b->partyId) flags |= OL_RELATION_SAME_PARTY | (b->leader ? OL_RELATION_LEADER : 0u);
    *outFlags = flags;
    return OL_OK;
}

ol_result OL_CALL be_nextRandom(void* ud, ol_game game, uint32_t pluginSeed, uint32_t* outValue) noexcept {
    Server::Impl* impl = implOf(ud);
    Game* g = nullptr;
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    if (ol_result r = impl->gameFor(game, &g); r != OL_OK) return r;
    /* the core keys its streams by the plugin seed it passes */
    *outValue = impl->nextRandom(*g, 0x8000000000000000ull | pluginSeed, pluginSeed);
    return OL_OK;
}

} // namespace

void fillBackendTable(Server::Impl* impl) {
    ol_gameplay_backend& b = impl->backendTable;
    std::memset(&b, 0, sizeof(b));
    b.structSize = sizeof(ol_gameplay_backend);
    b.version = OL_GAMEPLAY_BACKEND_VERSION;
    b.userData = impl;
    b.onGameCreate = be_onGameCreate;
    b.onGameDestroy = be_onGameDestroy;
    b.onGameFrame = be_onGameFrame;
    b.onClientJoin = be_onClientJoin;
    b.onClientLeave = be_onClientLeave;
    b.dispatchEvent = be_dispatchEvent;
    b.submitAction = be_submitAction;
    b.getGameInfo = be_getGameInfo;
    b.enumPlayers = be_enumPlayers;
    b.getPlayer = be_getPlayer;
    b.getRelation = be_getRelation;
    b.nextRandom = be_nextRandom;
    uint32_t n = 0;
    for (uint32_t area = 1; area <= 12; ++area)
        if (impl->areaEnabled(area)) impl->backendAreas[n++] = OL_SERVICE_GAMEPLAY + area;
    b.areaCount = n;
    b.areaIds = impl->backendAreas;
}

}
