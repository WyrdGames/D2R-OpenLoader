/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: model changes shared by the driver and the actions, and the
 * action checks (at submit) and effects (at the safe point). */
#include "internal.h"

namespace openloader::server_ref {

const std::vector<CatalogEntry>& builtinCatalog() {
    static const std::vector<CatalogEntry> c = {
        {OL_ITEM_CODE('h', 'p', '1', ' '), 1, 10},   {OL_ITEM_CODE('m', 'p', '1', ' '), 2, 10},
        {OL_ITEM_CODE('r', 'i', 'n', ' '), 3, 500},  {OL_ITEM_CODE('a', 'm', 'u', ' '), 4, 700},
        {OL_ITEM_CODE('c', 'a', 'p', ' '), 5, 80},   {OL_ITEM_CODE('l', 's', 'd', ' '), 6, 120},
        {OL_ITEM_CODE('b', 'u', 'c', ' '), 7, 90},   {OL_ITEM_CODE('j', 'e', 'w', ' '), 8, 400},
        {OL_ITEM_CODE('b', 'o', 'x', ' '), 9, 200},  {OL_ITEM_CODE('t', 'b', 'k', ' '), 10, 20},
    };
    return c;
}

bool Server::Impl::itemCode(uint32_t code, uint32_t* outClassId) const {
    for (const auto& e : builtinCatalog()) {
        if (e.code == code) {
            *outClassId = e.classId;
            return true;
        }
    }
    std::lock_guard lock(mu);
    for (const auto& r : registrations) {
        if (r.kind == RegKind::ItemType && r.code == code) {
            *outClassId = r.id;
            return true;
        }
    }
    return false;
}

/* ---- Stats and states ---------------------------------------------------- */

void Server::Impl::changeStat(Game& g, Unit& u, uint32_t statId, uint32_t layer, int32_t value) {
    int32_t old = 0;
    bool found = false;
    for (auto& s : u.stats) {
        if (s.statId == statId && s.layer == layer) {
            old = s.value;
            s.value = value;
            found = true;
            break;
        }
    }
    if (!found) u.stats.push_back(StatRec {statId, layer, value});
    if (found && old == value) return;
    ol_ev_stat_changed ev {};
    ev.unit = u.ref;
    ev.statId = statId;
    ev.layer = layer;
    ev.oldValue = old;
    ev.newValue = value;
    dispatch(g, OL_GAMEPLAY_EV_STAT_CHANGED, &ev, nullptr);
    emitFact(g, OL_FACT_STAT, u.ref, statId, (uint16_t)layer, value);
}

void Server::Impl::setState(Game& g, Unit& u, uint32_t stateId, uint32_t frames, uint32_t skill, uint32_t level) {
    bool renewed = u.states.count(stateId) != 0;
    StateRec& s = u.states[stateId];
    s.endFrame = frames == 0 ? 0 : g.frame + frames;
    s.sourceSkill = skill;
    s.skillLevel = level;
    s.order = ++g.stateOrder;
    ol_ev_state_changed ev {};
    ev.unit = u.ref;
    ev.stateId = stateId;
    ev.change = renewed ? OL_STATE_RENEWED : OL_STATE_SET;
    ev.endFrame = s.endFrame;
    ev.sourceSkill = skill;
    ev.skillLevel = level;
    ol_unit_ref ref = u.ref;
    uint32_t endFrame = s.endFrame;
    dispatch(g, OL_GAMEPLAY_EV_STATE_CHANGED, &ev, nullptr);
    /* no end frame: nothing to declare (0 would mean "cleared") */
    if (endFrame != 0) emitFact(g, OL_FACT_STATE_END, ref, stateId, 0, (int32_t)endFrame);
}

void Server::Impl::removeState(Game& g, Unit& u, uint32_t stateId) {
    auto it = u.states.find(stateId);
    if (it == u.states.end()) return;
    ol_ev_state_changed ev {};
    ev.unit = u.ref;
    ev.stateId = stateId;
    ev.change = OL_STATE_CLEARED;
    ev.sourceSkill = it->second.sourceSkill;
    ev.skillLevel = it->second.skillLevel;
    u.states.erase(it);
    ol_unit_ref ref = u.ref;
    dispatch(g, OL_GAMEPLAY_EV_STATE_CHANGED, &ev, nullptr);
    emitFact(g, OL_FACT_STATE_END, ref, stateId, 0, 0);
}

/* ---- Items --------------------------------------------------------------- */

uint32_t Server::Impl::createItem(Game& g, uint32_t code, uint32_t quality, uint32_t ilvl, uint32_t seed,
                                  ol_unit_ref owner, uint32_t location, uint32_t sourceKind, uint32_t playerId,
                                  ol_unit_ref source, bool* vetoed) {
    if (vetoed != nullptr) *vetoed = false;
    uint32_t classId = 0;
    if (!itemCode(code, &classId)) return 0;
    if (quality == OL_QUALITY_ROLL) quality = OL_QUALITY_NORMAL + nextRandom(g, 0, 0) % 5u; /* normal..rare */
    if (ilvl < 1) ilvl = 1;
    if (ilvl > 99) ilvl = 99;

    ol_ev_item_roll roll {};
    roll.source = source;
    roll.sourceKind = sourceKind;
    roll.playerId = playerId;
    roll.classId = classId;
    roll.code = code;
    roll.quality = quality;
    roll.ilvl = ilvl;
    roll.seed = seed;
    ol_item_roll_out rollOut {};
    rollOut.quality = quality;
    rollOut.ilvl = ilvl;
    if (dispatch(g, OL_GAMEPLAY_EV_ITEM_ROLL, &roll, &rollOut) == OL_DECISION_VETO) {
        if (vetoed != nullptr) *vetoed = true;
        return 0;
    }
    quality = rollOut.quality;
    ilvl = rollOut.ilvl;

    uint32_t id = g.nextItemId++;
    ol_ev_item_level lv {};
    lv.itemId = id;
    lv.classId = classId;
    lv.ilvl = ilvl;
    ol_item_level_out lvOut {};
    lvOut.ilvl = ilvl;
    dispatch(g, OL_GAMEPLAY_EV_ITEM_LEVEL, &lv, &lvOut);
    ilvl = lvOut.ilvl;

    if (quality >= OL_QUALITY_MAGIC) {
        ol_ev_item_affix af {};
        af.itemId = id;
        af.classId = classId;
        af.quality = quality;
        af.ilvl = ilvl;
        af.seed = seed;
        ol_item_affix_out afOut {};
        afOut.seed = seed;
        dispatch(g, OL_GAMEPLAY_EV_ITEM_AFFIX, &af, &afOut);
        seed = afOut.seed;
    }

    Item it;
    it.id = id;
    it.classId = classId;
    it.code = code;
    it.quality = quality;
    it.ilvl = ilvl;
    it.flags = quality >= OL_QUALITY_MAGIC ? 0u : OL_ITEMF_IDENTIFIED;
    it.owner = owner;
    it.location = location;
    it.seed = seed;
    it.durability = it.maxDurability = 20;
    g.items[id] = it;

    ol_ev_item_created cr {};
    cr.itemId = id;
    cr.classId = classId;
    cr.code = code;
    cr.quality = quality;
    cr.ilvl = ilvl;
    cr.seed = seed;
    dispatch(g, OL_GAMEPLAY_EV_ITEM_CREATED, &cr, nullptr);
    return id;
}

/* ---- Monsters, deaths ---------------------------------------------------- */

ol_result Server::Impl::spawn(Game& g, const MonsterConfig& c, ol_unit_ref* out) {
    if (g.areas.count(c.areaId) == 0) return OL_ERR_NOT_FOUND;
    Unit u;
    u.ref = ol_unit_ref {OL_UNIT_MONSTER, g.nextUnitId[OL_UNIT_MONSTER]++};
    u.classId = c.classId;
    u.level = c.level;
    u.areaId = c.areaId;
    u.x = c.x;
    u.y = c.y;
    u.life = u.maxLife = OL_TO_FIXED(c.life > 0 ? c.life : 1);
    u.monsterFlags = c.monsterFlags;
    u.spawnKind = c.spawnKind;
    u.aiId = c.aiId;
    ol_unit_ref ref = u.ref;
    g.units[unitKey(ref)] = u;
    if (out != nullptr) *out = ref;

    ol_ev_monster_spawn ev {};
    ev.monster = ref;
    ev.classId = c.classId;
    ev.level = c.level;
    ev.areaId = c.areaId;
    ev.x = c.x;
    ev.y = c.y;
    ev.spawnKind = c.spawnKind;
    ev.monsterFlags = c.monsterFlags;
    dispatch(g, OL_GAMEPLAY_EV_MONSTER_SPAWN, &ev, nullptr);
    return OL_OK;
}

void Server::Impl::killUnit(Game& g, Unit& victim, ol_unit_ref killer, uint32_t skillId) {
    victim.alive = false;
    victim.life = 0;
    ol_unit_ref ref = victim.ref;
    bool isPet = victim.pet;
    uint32_t petKind = victim.petKind;
    uint32_t petPlayer = victim.petPlayer;
    bool isMonster = victim.ref.type == OL_UNIT_MONSTER && !victim.pet && !victim.npc;
    uint32_t classId = victim.classId, level = victim.level, areaId = victim.areaId;
    int32_t x = victim.x, y = victim.y;

    emitFact(g, OL_FACT_DEATH, ref, 0, (uint16_t)killer.type, (int32_t)killer.id);

    ol_ev_kill_effect ke {};
    ke.killer = killer;
    ke.victim = ref;
    ke.skillId = skillId;
    dispatch(g, OL_GAMEPLAY_EV_KILL_EFFECT, &ke, nullptr);

    if (isPet) {
        ol_ev_pet_death pd {};
        pd.pet = ref;
        pd.petKind = petKind;
        pd.playerId = petPlayer;
        pd.killer = killer;
        dispatch(g, OL_GAMEPLAY_EV_PET_DEATH, &pd, nullptr);
    } else if (isMonster) {
        ol_ev_monster_kill mk {};
        mk.monster = ref;
        mk.killer = killer;
        mk.classId = classId;
        mk.level = level;
        mk.areaId = areaId;
        mk.x = x;
        mk.y = y;
        dispatch(g, OL_GAMEPLAY_EV_MONSTER_KILL, &mk, nullptr);
        if (killer.type == OL_UNIT_PLAYER && player(g, killer.id) != nullptr) {
            uint32_t amount = 0;
            ol_unit_ref src = ref;
            /* grant through the same decision the driver uses */
            ol_ev_experience ev {};
            Unit* p = player(g, killer.id);
            ev.playerId = killer.id;
            ev.baseAmount = level * 10u;
            ev.level = p->level;
            ev.partySize = 1;
            ev.source = src;
            ol_experience_out out {};
            out.amount = ev.baseAmount;
            dispatch(g, OL_GAMEPLAY_EV_EXPERIENCE, &ev, &out);
            amount = out.amount;
            if (Unit* pp = player(g, killer.id)) pp->experience += amount;
        }
    }
}

void Server::Impl::removePlayer(Game& g, uint32_t playerId, uint32_t reason) {
    Unit* p = player(g, playerId);
    if (p == nullptr) return;
    ol_ev_save sv {};
    sv.playerId = playerId;
    dispatch(g, OL_GAMEPLAY_EV_SAVE, &sv, nullptr);
    if ((p = player(g, playerId)) == nullptr) return;
    ol_ev_area_exit ex {};
    ex.playerId = playerId;
    ex.areaId = p->areaId;
    ex.toAreaId = 0;
    dispatch(g, OL_GAMEPLAY_EV_AREA_EXIT, &ex, nullptr);

    for (auto it = g.units.begin(); it != g.units.end();) {
        if (it->second.pet && it->second.petPlayer == playerId)
            it = g.units.erase(it);
        else
            ++it;
    }
    g.hirelings.erase(playerId);
    g.units.erase(unitKey(ol_unit_ref {OL_UNIT_PLAYER, playerId}));
    for (auto it = g.players.begin(); it != g.players.end(); ++it) {
        if (*it == playerId) {
            g.players.erase(it);
            break;
        }
    }
    ol_ev_client_leave lv {};
    lv.playerId = playerId;
    lv.reason = reason;
    dispatch(g, OL_GAMEPLAY_EV_CLIENT_LEAVE, &lv, nullptr);
    for (Observer* o : observerSnapshot()) o->onPlayerDropped(g.handle, playerId, reason);
}

void Server::Impl::stashChanged(Game& g, uint32_t playerId, uint32_t kind, uint32_t page, uint32_t change,
                                uint32_t itemId) {
    ol_ev_stash_changed ev {};
    ev.playerId = playerId;
    ev.stashKind = kind;
    ev.page = page;
    ev.change = change;
    ev.itemId = itemId;
    dispatch(g, OL_GAMEPLAY_EV_STASH_CHANGED, &ev, nullptr);
}

void Server::Impl::enterArea(Game& g, Unit& p, uint32_t areaId, int32_t x, int32_t y) {
    uint32_t from = p.areaId;
    uint32_t id = p.ref.id;
    if (from == areaId) {
        p.x = x;
        p.y = y;
        return;
    }
    ol_ev_area_exit ex {};
    ex.playerId = id;
    ex.areaId = from;
    ex.toAreaId = areaId;
    dispatch(g, OL_GAMEPLAY_EV_AREA_EXIT, &ex, nullptr);
    Unit* again = player(g, id);
    if (again == nullptr) return;
    again->areaId = areaId;
    again->x = x;
    again->y = y;
    ol_ev_area_enter en {};
    en.playerId = id;
    en.areaId = areaId;
    en.fromAreaId = from;
    dispatch(g, OL_GAMEPLAY_EV_AREA_ENTER, &en, nullptr);
}

void Server::Impl::addAreaInternal(Game& g, const AreaConfig& c) {
    {
        std::lock_guard lock(mu); /* isTownLevel reads areas off the game thread */
        g.areas[c.areaId] = c;
    }
    uint32_t seed = (g.config.mapSeed * 2654435761u) ^ (c.areaId * 40503u + 0x1234567u);
    g.levelSeeds[c.areaId] = seed;
    ol_ev_level_created ev {};
    ev.areaId = c.areaId;
    ev.seed = seed;
    ev.width = c.width;
    ev.height = c.height;
    dispatch(g, OL_GAMEPLAY_EV_LEVEL_CREATED, &ev, nullptr);
}

/* ---- Action checks ------------------------------------------------------- */

namespace {

template <typename T>
T as(const void* p) {
    T v;
    std::memcpy(&v, p, sizeof(T));
    return v;
}

bool validText(const char* text, uint32_t len) {
    if (len < 1 || len > OL_GAMEPLAY_TEXT_MAX - 1) return false;
    if (text[len] != '\0') return false;
    for (uint32_t i = 0; i < len; ++i)
        if ((uint8_t)text[i] < 0x20) return false;
    return true;
}

Stash* findStash(Game& g, uint32_t player, uint32_t kind) {
    auto it = g.stashes.find({player, kind});
    return it == g.stashes.end() ? nullptr : &it->second;
}

StashSlot* findSlot(Stash& s, uint32_t itemId) {
    for (auto& slot : s.slots)
        if (slot.itemId == itemId) return &slot;
    return nullptr;
}

bool freeCell(const Stash& s, uint32_t page, uint32_t x, uint32_t y) {
    for (const auto& slot : s.slots)
        if (slot.page == page && slot.x == x && slot.y == y) return false;
    return true;
}

} // namespace

ol_result Server::Impl::validateAction(Game& g, uint32_t actionId, const void* request) {
    switch (actionId) {
    case OL_GAMEPLAY_ACT_SET_STAT: {
        auto r = as<ol_act_set_stat>(request);
        return unit(g, r.unit) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_APPLY_STATE: {
        auto r = as<ol_act_apply_state>(request);
        if (r.stateId == 0) return OL_ERR_INVALID_ARG;
        return unit(g, r.unit) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_CLEAR_STATE: {
        auto r = as<ol_act_clear_state>(request);
        return unit(g, r.unit) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_SEND_CHAT: {
        auto r = as<ol_act_send_chat>(request);
        if (!validText(r.text, r.len)) return OL_ERR_INVALID_ARG;
        return r.playerId == 0 || player(g, r.playerId) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_DROP_PLAYER: {
        auto r = as<ol_act_drop_player>(request);
        if (r.reason != OL_LEAVE_PLUGIN) return OL_ERR_INVALID_ARG;
        return player(g, r.playerId) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_SPAWN_ITEM: {
        auto r = as<ol_spawn_item>(request);
        uint32_t classId = 0;
        if (r.quality > OL_QUALITY_CRAFTED || r.ilvl < 1 || r.ilvl > 99) return OL_ERR_INVALID_ARG;
        if (player(g, r.playerId) == nullptr || !itemCode(r.code, &classId)) return OL_ERR_NOT_FOUND;
        return OL_OK;
    }
    case OL_GAMEPLAY_ACT_STASH_MOVE: {
        auto r = as<ol_act_stash_move>(request);
        if (player(g, r.playerId) == nullptr) return OL_ERR_NOT_FOUND;
        for (uint32_t kind : {OL_STASH_PERSONAL, OL_STASH_SHARED}) {
            Stash* s = findStash(g, r.playerId, kind);
            if (s == nullptr || findSlot(*s, r.itemId) == nullptr) continue;
            return r.toPage < s->pages && r.toX < s->width && r.toY < s->height ? OL_OK : OL_ERR_INVALID_ARG;
        }
        return OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_STASH_TRANSFER: {
        auto r = as<ol_act_stash_transfer>(request);
        if (r.fromKind > OL_STASH_SHARED || r.toKind > OL_STASH_SHARED || r.fromKind == r.toKind)
            return OL_ERR_INVALID_ARG;
        if (player(g, r.playerId) == nullptr) return OL_ERR_NOT_FOUND;
        Stash* s = findStash(g, r.playerId, r.fromKind);
        return s != nullptr && findSlot(*s, r.itemId) != nullptr ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_STASH_GOLD: {
        auto r = as<ol_act_stash_gold>(request);
        if (r.stashKind > OL_STASH_SHARED || r.amount == 0) return OL_ERR_INVALID_ARG;
        return player(g, r.playerId) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_SPAWN_MONSTER: {
        auto r = as<ol_spawn_monster>(request);
        if ((r.monsterFlags & ~(OL_MONSTER_CHAMPION | OL_MONSTER_UNIQUE)) != 0 ||
            r.monsterFlags == (OL_MONSTER_CHAMPION | OL_MONSTER_UNIQUE))
            return OL_ERR_INVALID_ARG;
        if (r.playerId != 0 && player(g, r.playerId) == nullptr) return OL_ERR_NOT_FOUND;
        return OL_OK;
    }
    case OL_GAMEPLAY_ACT_SUMMON_CREATE: {
        auto r = as<ol_act_summon_create>(request);
        return player(g, r.playerId) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_PET_RESURRECT: {
        auto r = as<ol_act_pet_resurrect>(request);
        Unit* pet = unit(g, r.pet);
        if (player(g, r.playerId) == nullptr || pet == nullptr) return OL_ERR_NOT_FOUND;
        return pet->pet && pet->petPlayer == r.playerId ? OL_OK : OL_ERR_INVALID_ARG;
    }
    case OL_GAMEPLAY_ACT_AUTOMAP_MARKER: {
        auto r = as<ol_act_automap_marker>(request);
        if (r.kind > OL_MARKER_CUSTOM) return OL_ERR_INVALID_ARG;
        return g.areas.count(r.areaId) ? OL_OK : OL_ERR_NOT_FOUND;
    }
    case OL_GAMEPLAY_ACT_VENDOR_BUY: {
        auto r = as<ol_act_vendor_buy>(request);
        Item* it = item(g, r.itemId);
        if (player(g, r.playerId) == nullptr || it == nullptr) return OL_ERR_NOT_FOUND;
        return it->location == OL_ITEM_LOC_VENDOR ? OL_OK : OL_ERR_INVALID_ARG;
    }
    case OL_GAMEPLAY_ACT_VENDOR_SELL: {
        auto r = as<ol_act_vendor_sell>(request);
        Item* it = item(g, r.itemId);
        if (player(g, r.playerId) == nullptr || it == nullptr) return OL_ERR_NOT_FOUND;
        return it->owner.type == OL_UNIT_PLAYER && it->owner.id == r.playerId ? OL_OK : OL_ERR_INVALID_ARG;
    }
    case OL_GAMEPLAY_ACT_NPC_REPAIR: {
        auto r = as<ol_act_npc_repair>(request);
        if (player(g, r.playerId) == nullptr) return OL_ERR_NOT_FOUND;
        if (r.itemId == 0) return OL_OK;
        Item* it = item(g, r.itemId);
        if (it == nullptr) return OL_ERR_NOT_FOUND;
        return it->owner.type == OL_UNIT_PLAYER && it->owner.id == r.playerId ? OL_OK : OL_ERR_INVALID_ARG;
    }
    default:
        return OL_ERR_NOT_FOUND;
    }
}

/* ---- Action effects ------------------------------------------------------ */

void Server::Impl::applyAction(Game& g, const PendingAction& a) {
    const void* req = a.bytes.data();
    std::string pluginId;
    {
        std::lock_guard lock(mu);
        if (const PluginRec* p = plugin(a.plugin)) pluginId = p->id;
    }
    auto skipped = [&](const char* why) {
        log(pluginId, OL_LOG_INFO, g.handle.value,
            "action " + std::to_string(a.actionId) + " not applied: " + std::string(why));
    };
    switch (a.actionId) {
    case OL_GAMEPLAY_ACT_SET_STAT: {
        auto r = as<ol_act_set_stat>(req);
        if (Unit* u = unit(g, r.unit))
            changeStat(g, *u, r.statId, r.layer, r.value);
        else
            skipped("the unit is gone");
        break;
    }
    case OL_GAMEPLAY_ACT_APPLY_STATE: {
        auto r = as<ol_act_apply_state>(req);
        if (Unit* u = unit(g, r.unit))
            setState(g, *u, r.stateId, r.frames, r.sourceSkill, r.skillLevel);
        else
            skipped("the unit is gone");
        break;
    }
    case OL_GAMEPLAY_ACT_CLEAR_STATE: {
        auto r = as<ol_act_clear_state>(req);
        if (Unit* u = unit(g, r.unit)) removeState(g, *u, r.stateId);
        break;
    }
    case OL_GAMEPLAY_ACT_SEND_CHAT: {
        auto r = as<ol_act_send_chat>(req);
        ChatLine line;
        line.playerId = r.playerId;
        line.text.assign(r.text, r.len);
        line.pluginId = pluginId;
        g.chat.push_back(line);
        for (Observer* o : observerSnapshot()) o->onChat(g.handle, line);
        break;
    }
    case OL_GAMEPLAY_ACT_DROP_PLAYER: {
        auto r = as<ol_act_drop_player>(req);
        if (player(g, r.playerId) != nullptr) removePlayer(g, r.playerId, OL_LEAVE_PLUGIN);
        break;
    }
    case OL_GAMEPLAY_ACT_SPAWN_ITEM: {
        auto r = as<ol_spawn_item>(req);
        if (player(g, r.playerId) == nullptr) {
            skipped("the player left");
            break;
        }
        uint32_t seed = nextRandom(g, a.plugin, fnv1a(pluginId.c_str()));
        createItem(g, r.code, r.quality, r.ilvl, seed, ol_unit_ref {OL_UNIT_PLAYER, r.playerId}, OL_ITEM_LOC_STORED,
                   OL_ROLL_PLUGIN, r.playerId, ol_unit_ref {OL_UNIT_NONE, 0}, nullptr);
        break;
    }
    case OL_GAMEPLAY_ACT_STASH_MOVE: {
        auto r = as<ol_act_stash_move>(req);
        for (uint32_t kind : {OL_STASH_PERSONAL, OL_STASH_SHARED}) {
            Stash* s = findStash(g, r.playerId, kind);
            StashSlot* slot = s ? findSlot(*s, r.itemId) : nullptr;
            if (slot == nullptr) continue;
            if (!freeCell(*s, r.toPage, r.toX, r.toY)) {
                skipped("the target cell is taken");
                break;
            }
            slot->page = r.toPage;
            slot->x = r.toX;
            slot->y = r.toY;
            stashChanged(g, r.playerId, kind, r.toPage, OL_STASH_ITEM_MOVED, r.itemId);
            break;
        }
        break;
    }
    case OL_GAMEPLAY_ACT_STASH_TRANSFER: {
        auto r = as<ol_act_stash_transfer>(req);
        Stash* from = findStash(g, r.playerId, r.fromKind);
        Stash* to = findStash(g, r.playerId, r.toKind);
        StashSlot* slot = from ? findSlot(*from, r.itemId) : nullptr;
        if (slot == nullptr || to == nullptr) {
            skipped("the item or stash is gone");
            break;
        }
        bool placed = false;
        StashSlot dst {};
        for (uint32_t p = 0; p < to->pages && !placed; ++p)
            for (uint32_t y = 0; y < to->height && !placed; ++y)
                for (uint32_t x = 0; x < to->width && !placed; ++x)
                    if (freeCell(*to, p, x, y)) {
                        dst = StashSlot {p, x, y, r.itemId};
                        placed = true;
                    }
        if (!placed) {
            skipped("the target stash is full");
            break;
        }
        uint32_t fromPage = slot->page;
        for (auto it = from->slots.begin(); it != from->slots.end(); ++it) {
            if (it->itemId == r.itemId) {
                from->slots.erase(it);
                break;
            }
        }
        to->slots.push_back(dst);
        stashChanged(g, r.playerId, r.fromKind, fromPage, OL_STASH_ITEM_REMOVED, r.itemId);
        stashChanged(g, r.playerId, r.toKind, dst.page, OL_STASH_ITEM_ADDED, r.itemId);
        break;
    }
    case OL_GAMEPLAY_ACT_STASH_GOLD: {
        auto r = as<ol_act_stash_gold>(req);
        Unit* p = player(g, r.playerId);
        Stash* s = findStash(g, r.playerId, r.stashKind);
        if (p == nullptr || s == nullptr) break;
        if (r.amount > 0) {
            if (p->gold < r.amount) {
                skipped("not enough gold on the character");
                break;
            }
            p->gold -= r.amount;
            s->gold += (uint32_t)r.amount;
        } else {
            uint32_t want = (uint32_t)(-(int64_t)r.amount);
            if (s->gold < want) {
                skipped("not enough gold in the stash");
                break;
            }
            s->gold -= want;
            p->gold += (int32_t)want;
        }
        break;
    }
    case OL_GAMEPLAY_ACT_SPAWN_MONSTER: {
        auto r = as<ol_spawn_monster>(req);
        MonsterConfig c;
        c.classId = r.classId;
        c.x = r.x;
        c.y = r.y;
        c.areaId = g.areas.empty() ? 1 : g.areas.begin()->first;
        if (Unit* p = r.playerId ? player(g, r.playerId) : nullptr) {
            c.areaId = p->areaId;
            c.x = p->x + 2;
            c.y = p->y + 2;
        }
        c.level = g.areas.count(c.areaId) ? g.areas[c.areaId].monsterLevel : 1;
        c.life = 20 + (int32_t)c.level * 5;
        c.monsterFlags = r.monsterFlags;
        c.spawnKind = OL_SPAWN_PLUGIN;
        if (spawn(g, c, nullptr) != OL_OK) skipped("no such area");
        break;
    }
    case OL_GAMEPLAY_ACT_SUMMON_CREATE: {
        auto r = as<ol_act_summon_create>(req);
        Unit* p = player(g, r.playerId);
        if (p == nullptr) break;
        Unit u;
        u.ref = ol_unit_ref {OL_UNIT_MONSTER, g.nextUnitId[OL_UNIT_MONSTER]++};
        u.classId = r.classId;
        u.level = r.skillLevel;
        u.areaId = p->areaId;
        u.x = r.x;
        u.y = r.y;
        u.life = u.maxLife = OL_TO_FIXED(30);
        u.owner = p->ref;
        u.pet = true;
        u.petKind = OL_PET_SUMMON;
        u.petSkill = r.skillId;
        u.petPlayer = r.playerId;
        ol_unit_ref ref = u.ref;
        g.units[unitKey(ref)] = u;
        ol_ev_monster_spawn ev {};
        ev.monster = ref;
        ev.classId = r.classId;
        ev.level = r.skillLevel;
        ev.areaId = u.areaId;
        ev.x = r.x;
        ev.y = r.y;
        ev.spawnKind = OL_SPAWN_SUMMON;
        dispatch(g, OL_GAMEPLAY_EV_MONSTER_SPAWN, &ev, nullptr);
        break;
    }
    case OL_GAMEPLAY_ACT_PET_RESURRECT: {
        auto r = as<ol_act_pet_resurrect>(req);
        if (Unit* pet = unit(g, r.pet)) {
            pet->alive = true;
            pet->life = pet->maxLife;
        }
        break;
    }
    case OL_GAMEPLAY_ACT_AUTOMAP_MARKER: {
        auto r = as<ol_act_automap_marker>(req);
        MarkerRecord m;
        m.areaId = r.areaId;
        m.x = r.x;
        m.y = r.y;
        m.kind = r.kind;
        m.pluginId = pluginId;
        g.markers.push_back(m);
        for (Observer* o : observerSnapshot()) o->onMarker(g.handle, m);
        break;
    }
    case OL_GAMEPLAY_ACT_VENDOR_BUY:
    case OL_GAMEPLAY_ACT_VENDOR_SELL: {
        auto r = as<ol_act_vendor_buy>(req);
        bool buy = a.actionId == OL_GAMEPLAY_ACT_VENDOR_BUY;
        Item* it = item(g, r.itemId);
        Unit* p = player(g, r.playerId);
        if (it == nullptr || p == nullptr) break;
        int32_t base = g.vendorPrices.count(r.itemId) ? g.vendorPrices[r.itemId] : (int32_t)it->ilvl * 10;
        if (!buy) base /= 4;
        int32_t price = 0;
        server->vendorPrice(g.handle, r.playerId, r.npcClass, r.itemId, buy, base, &price);
        if ((p = player(g, r.playerId)) == nullptr || (it = item(g, r.itemId)) == nullptr) break;
        if (buy) {
            if (it->location != OL_ITEM_LOC_VENDOR || p->gold < price) {
                skipped("not enough gold or the item was sold");
                break;
            }
            p->gold -= price;
            it->owner = p->ref;
            it->location = OL_ITEM_LOC_STORED;
        } else {
            p->gold += price;
            it->owner = ol_unit_ref {OL_UNIT_NONE, 0};
            it->location = OL_ITEM_LOC_VENDOR;
        }
        break;
    }
    case OL_GAMEPLAY_ACT_NPC_REPAIR: {
        auto r = as<ol_act_npc_repair>(req);
        for (auto& [id, it] : g.items) {
            if (it.owner.type != OL_UNIT_PLAYER || it.owner.id != r.playerId) continue;
            if (r.itemId != 0 && r.itemId != id) continue;
            it.durability = it.maxDurability;
        }
        break;
    }
    default:
        break;
    }
}

}
