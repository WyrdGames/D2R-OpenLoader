/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: handles, the event and action tables, decision dispatch, the
 * action queue and the core gameplay table (OL_SERVICE_GAMEPLAY). */
#include "internal.h"
#include "outcopy.h"

#include <algorithm>
#include <unordered_map>

namespace openloader::server_ref {

/* ---- Process-wide handle maps -------------------------------------------- */

namespace {

std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}

std::unordered_map<uint64_t, Server::Impl*>& pluginMap() {
    static std::unordered_map<uint64_t, Server::Impl*> m;
    return m;
}

std::atomic<uint64_t> g_nextHandle {1};

} // namespace

uint64_t newHandle() { return g_nextHandle.fetch_add(1); }

Server::Impl* implFromPlugin(uint64_t pluginHandle) {
    accessNote() = AccessNote {pluginHandle, OL_SERVICE_GAMEPLAY};
    std::lock_guard lock(registryMutex());
    auto it = pluginMap().find(pluginHandle);
    return it == pluginMap().end() ? nullptr : it->second;
}

ol_result badSelf(uint64_t pluginHandle) {
    /* handles are never reused: an issued value that is no longer live is stale */
    return pluginHandle != 0 && pluginHandle < g_nextHandle.load() ? (ol_result)OL_ERR_STALE_HANDLE
                                                                   : (ol_result)OL_ERR_INVALID_ARG;
}

AccessNote& accessNote() {
    thread_local AccessNote note;
    return note;
}

void recordOutFailure(ol_result code, const char* what) {
    AccessNote& n = accessNote();
    if (n.self != 0) setDetail(ol_plugin {n.self}, code, n.service, what);
}

void registerPluginHandle(uint64_t handle, Server::Impl* impl) {
    std::lock_guard lock(registryMutex());
    pluginMap()[handle] = impl;
}

void unregisterPluginHandle(uint64_t handle) {
    std::lock_guard lock(registryMutex());
    pluginMap().erase(handle);
}

CallContext*& currentCall() {
    thread_local CallContext* call = nullptr;
    return call;
}

uint32_t fnv1a(const char* text) {
    uint32_t h = 2166136261u;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        h ^= (uint8_t)*p;
        h *= 16777619u;
    }
    return h;
}

bool validName(const char* name, size_t maxLen, bool allowDash) {
    if (name == nullptr) return false;
    size_t n = std::strlen(name);
    if (n == 0 || n > maxLen) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                  (allowDash && c == '-');
        if (!ok) return false;
    }
    return true;
}

/* ---- Detail lines -------------------------------------------------------- */

namespace {

std::unordered_map<uint64_t, ol_detail>& details() {
    thread_local std::unordered_map<uint64_t, ol_detail> d;
    return d;
}

} // namespace

ol_result setDetail(ol_plugin self, ol_result code, uint32_t serviceId, const char* text) {
    ol_detail d {};
    d.structSize = sizeof(ol_detail);
    d.code = code;
    d.serviceId = serviceId;
    if (text != nullptr) std::strncpy(d.text, text, sizeof(d.text) - 1);
    details()[self.value] = d;
    return code;
}

ol_result lastDetail(ol_plugin self, ol_detail* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    auto it = details().find(self.value);
    if (it == details().end()) return OL_ERR_NOT_FOUND;
    return writeOut(out, it->second);
}

/* ---- Event table --------------------------------------------------------- */

namespace {

bool okAny(const void*) { return true; }

bool okChat(const void* p) {
    const auto* o = static_cast<const ol_chat_out*>(p);
    if (o->len < 1 || o->len > OL_GAMEPLAY_TEXT_MAX - 1) return false;
    if (o->text[o->len] != '\0') return false;
    for (uint32_t i = 0; i < o->len; ++i)
        if ((uint8_t)o->text[i] < 0x20) return false;
    return true;
}

bool okItemRoll(const void* p) {
    const auto* o = static_cast<const ol_item_roll_out*>(p);
    return o->quality >= OL_QUALITY_LOW && o->quality <= OL_QUALITY_CRAFTED && o->ilvl >= 1 && o->ilvl <= 99;
}

bool okItemLevel(const void* p) {
    const auto* o = static_cast<const ol_item_level_out*>(p);
    return o->ilvl >= 1 && o->ilvl <= 99;
}

bool okGamble(const void* p) {
    const auto* o = static_cast<const ol_gamble_out*>(p);
    return o->maxIlvl >= 1 && o->maxIlvl <= 99 && o->offers <= 64;
}

bool okVendorStock(const void* p) {
    const auto* o = static_cast<const ol_vendor_stock_out*>(p);
    return o->maxIlvl >= 1 && o->maxIlvl <= 99 && o->offers <= 64;
}

bool okVendorPrice(const void* p) { return static_cast<const ol_vendor_price_out*>(p)->price >= 0; }

bool okDamage(const void* p) {
    const auto* o = static_cast<const ol_damage_out*>(p);
    for (uint32_t i = 0; i < OL_DMG_TYPES; ++i) {
        if (o->amount[i] < 0 || o->amount[i] > OL_DMG_MAX) return false;
        if (i >= 6 && o->amount[i] != 0) return false;
    }
    return true;
}

bool okSkillCost(const void* p) {
    const auto* o = static_cast<const ol_skill_cost_out*>(p);
    return o->manaCost >= 0 && o->cooldownFrames <= 0x7FFFFFFFu;
}

bool okSkillCooldown(const void* p) {
    return static_cast<const ol_skill_cooldown_out*>(p)->cooldownFrames <= 0x7FFFFFFFu;
}

bool okSkillDamage(const void* p) {
    const auto* o = static_cast<const ol_skill_damage_out*>(p);
    for (uint32_t i = 0; i < OL_DMG_TYPES; ++i) {
        if (o->minDamage[i] < 0 || o->maxDamage[i] > OL_DMG_MAX || o->minDamage[i] > o->maxDamage[i]) return false;
        if (i >= 6 && (o->minDamage[i] != 0 || o->maxDamage[i] != 0)) return false;
    }
    return true;
}

bool okAiState(const void* p) { return static_cast<const ol_monster_ai_out*>(p)->state <= OL_AI_PATROL; }
bool okPetAiState(const void* p) { return static_cast<const ol_pet_ai_out*>(p)->state <= OL_AI_PATROL; }
bool okPetDamage(const void* p) {
    const auto* o = static_cast<const ol_pet_damage_out*>(p);
    return o->amount >= 0 && o->amount <= OL_DMG_MAX;
}
bool okRegen(const void* p) {
    const auto* o = static_cast<const ol_regen_out*>(p);
    return o->amount >= -OL_DMG_MAX && o->amount <= OL_DMG_MAX;
}

constexpr uint32_t M = OL_GAMEPLAY_EVF_MODIFY;
constexpr uint32_t V = OL_GAMEPLAY_EVF_VETO;

#define EV(id, area, ev, out, flags, check) {id, area, (uint32_t)sizeof(ev), out, flags, check}

const EventInfo kEvents[] = {
    EV(OL_GAMEPLAY_EV_GAME_CREATE, 0, ol_ev_game_create, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_GAME_DESTROY, 0, ol_ev_game_destroy, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_GAME_FRAME, 0, ol_ev_game_frame, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_CLIENT_JOIN, 0, ol_ev_client_join, sizeof(ol_client_join_out), V, okAny),
    EV(OL_GAMEPLAY_EV_CLIENT_LEAVE, 0, ol_ev_client_leave, 0, 0, okAny),
    /* 6..14: aligned-SDK events */
    EV(OL_GAMEPLAY_EV_CHAT, 9, ol_ev_chat, sizeof(ol_chat_out), M | V, okChat),
    EV(OL_GAMEPLAY_EV_ITEM_ROLL, 4, ol_ev_item_roll, sizeof(ol_item_roll_out), M | V, okItemRoll),
    EV(OL_GAMEPLAY_EV_MONSTER_SPAWN, 6, ol_ev_monster_spawn, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_MONSTER_KILL, 6, ol_ev_monster_kill, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_DAMAGE, 2, ol_ev_damage, sizeof(ol_damage_out), M | V, okDamage),
    EV(OL_GAMEPLAY_EV_SKILL_CAST, 2, ol_ev_skill_cast, sizeof(ol_skill_cast_out), V, okAny),
    EV(OL_GAMEPLAY_EV_QUEST_STEP, 8, ol_ev_quest_step, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_NPC_INTERACT, 11, ol_ev_npc_interact, sizeof(ol_npc_interact_out), V, okAny),
    EV(OL_GAMEPLAY_EV_VENDOR_STOCK, 11, ol_ev_vendor_stock, sizeof(ol_vendor_stock_out), M, okVendorStock),
    /* area 1: stats */
    EV(OL_GAMEPLAY_EV_STAT_CHANGED, 1, ol_ev_stat_changed, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_STATE_CHANGED, 1, ol_ev_state_changed, 0, 0, okAny),
    /* area 2: combat */
    EV(OL_GAMEPLAY_EV_EXPERIENCE, 2, ol_ev_experience, sizeof(ol_experience_out), M, okAny),
    EV(OL_GAMEPLAY_EV_REGEN, 2, ol_ev_regen, sizeof(ol_regen_out), M, okRegen),
    EV(OL_GAMEPLAY_EV_HIT_EFFECT, 2, ol_ev_hit_effect, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_KILL_EFFECT, 2, ol_ev_kill_effect, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_SKILL_COST, 2, ol_ev_skill_cost, sizeof(ol_skill_cost_out), M, okSkillCost),
    EV(OL_GAMEPLAY_EV_SKILL_COOLDOWN, 2, ol_ev_skill_cooldown, sizeof(ol_skill_cooldown_out), M, okSkillCooldown),
    EV(OL_GAMEPLAY_EV_SKILL_DAMAGE, 2, ol_ev_skill_damage, sizeof(ol_skill_damage_out), M, okSkillDamage),
    EV(OL_GAMEPLAY_EV_SKILL_CAN_USE, 2, ol_ev_skill_can_use, sizeof(ol_skill_can_use_out), V, okAny),
    EV(OL_GAMEPLAY_EV_PLAYER_DEATH, 2, ol_ev_player_death, sizeof(ol_player_death_out), V, okAny),
    /* area 4: items */
    EV(OL_GAMEPLAY_EV_ITEM_DROP, 4, ol_ev_item_drop, sizeof(ol_item_drop_out), M | V, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_USE, 4, ol_ev_item_use, sizeof(ol_item_use_out), V, okAny),
    EV(OL_GAMEPLAY_EV_CUBE_TRANSMUTE, 4, ol_ev_cube_transmute, sizeof(ol_cube_transmute_out), M | V, okAny),
    EV(OL_GAMEPLAY_EV_RUNEWORD_CHECK, 4, ol_ev_runeword_check, sizeof(ol_runeword_check_out), M, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_EQUIP, 4, ol_ev_item_equip, sizeof(ol_item_equip_out), V, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_MOVE, 4, ol_ev_item_move, sizeof(ol_item_move_out), V, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_LEVEL, 4, ol_ev_item_level, sizeof(ol_item_level_out), M, okItemLevel),
    EV(OL_GAMEPLAY_EV_ITEM_REQUIRE, 4, ol_ev_item_require, sizeof(ol_item_require_out), M, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_CREATED, 4, ol_ev_item_created, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_ITEM_AFFIX, 4, ol_ev_item_affix, sizeof(ol_item_affix_out), M, okAny),
    EV(OL_GAMEPLAY_EV_GAMBLE, 4, ol_ev_gamble, sizeof(ol_gamble_out), M, okGamble),
    /* area 5: stash */
    EV(OL_GAMEPLAY_EV_STASH_CHANGED, 5, ol_ev_stash_changed, 0, 0, okAny),
    /* area 6: monsters */
    EV(OL_GAMEPLAY_EV_MONSTER_AI, 6, ol_ev_monster_ai, sizeof(ol_monster_ai_out), M, okAiState),
    /* area 7: pets */
    EV(OL_GAMEPLAY_EV_PET_DAMAGE, 7, ol_ev_pet_damage, sizeof(ol_pet_damage_out), M | V, okPetDamage),
    EV(OL_GAMEPLAY_EV_PET_AI, 7, ol_ev_pet_ai, sizeof(ol_pet_ai_out), M, okPetAiState),
    EV(OL_GAMEPLAY_EV_PET_DEATH, 7, ol_ev_pet_death, 0, 0, okAny),
    /* area 8: world */
    EV(OL_GAMEPLAY_EV_AREA_ENTER, 8, ol_ev_area_enter, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_AREA_EXIT, 8, ol_ev_area_exit, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_TOWN_PORTAL, 8, ol_ev_town_portal, sizeof(ol_town_portal_out), V, okAny),
    EV(OL_GAMEPLAY_EV_WAYPOINT, 8, ol_ev_waypoint, sizeof(ol_waypoint_out), V, okAny),
    EV(OL_GAMEPLAY_EV_AREA_AMBIENT, 8, ol_ev_area_ambient, 0, 0, okAny),
    /* area 9: host */
    EV(OL_GAMEPLAY_EV_GAME_SETTINGS, 9, ol_ev_game_settings, 0, 0, okAny),
    /* area 10: levelgen */
    EV(OL_GAMEPLAY_EV_LEVEL_CREATED, 10, ol_ev_level_created, 0, 0, okAny),
    /* area 11: npc */
    EV(OL_GAMEPLAY_EV_VENDOR_PRICE, 11, ol_ev_vendor_price, sizeof(ol_vendor_price_out), M, okVendorPrice),
    /* area 12: saves */
    EV(OL_GAMEPLAY_EV_SAVE, 12, ol_ev_save, 0, 0, okAny),
    EV(OL_GAMEPLAY_EV_LOAD, 12, ol_ev_load, 0, 0, okAny),
};

#undef EV

constexpr uint32_t kMaxPayload = 512;

#define ACT(id, area, type, field, spawn) {id, area, (uint32_t)sizeof(type), field, spawn}

const ActionInfo kActions[] = {
    ACT(OL_GAMEPLAY_ACT_SET_STAT, 1, ol_act_set_stat, true, false),
    ACT(OL_GAMEPLAY_ACT_APPLY_STATE, 1, ol_act_apply_state, true, false),
    ACT(OL_GAMEPLAY_ACT_CLEAR_STATE, 1, ol_act_clear_state, true, false),
    ACT(OL_GAMEPLAY_ACT_SPAWN_ITEM, 4, ol_spawn_item, false, true),
    ACT(OL_GAMEPLAY_ACT_STASH_MOVE, 5, ol_act_stash_move, true, false),
    ACT(OL_GAMEPLAY_ACT_STASH_TRANSFER, 5, ol_act_stash_transfer, true, false),
    ACT(OL_GAMEPLAY_ACT_STASH_GOLD, 5, ol_act_stash_gold, true, false),
    ACT(OL_GAMEPLAY_ACT_SPAWN_MONSTER, 6, ol_spawn_monster, false, true),
    ACT(OL_GAMEPLAY_ACT_SUMMON_CREATE, 7, ol_act_summon_create, true, true),
    ACT(OL_GAMEPLAY_ACT_PET_RESURRECT, 7, ol_act_pet_resurrect, true, false),
    ACT(OL_GAMEPLAY_ACT_SEND_CHAT, 9, ol_act_send_chat, true, false),
    ACT(OL_GAMEPLAY_ACT_DROP_PLAYER, 9, ol_act_drop_player, true, false),
    ACT(OL_GAMEPLAY_ACT_AUTOMAP_MARKER, 10, ol_act_automap_marker, true, false),
    ACT(OL_GAMEPLAY_ACT_VENDOR_BUY, 11, ol_act_vendor_buy, true, false),
    ACT(OL_GAMEPLAY_ACT_VENDOR_SELL, 11, ol_act_vendor_sell, true, false),
    ACT(OL_GAMEPLAY_ACT_NPC_REPAIR, 11, ol_act_npc_repair, true, false),
};

#undef ACT

} // namespace

const EventInfo* findEvent(uint32_t eventId) {
    for (const auto& e : kEvents)
        if (e.id == eventId) return &e;
    return nullptr;
}

const ActionInfo* findAction(uint32_t actionId) {
    for (const auto& a : kActions)
        if (a.id == actionId) return &a;
    return nullptr;
}

/* ---- Impl basics --------------------------------------------------------- */

Server::Impl::Impl(Server* owner, const Options& o) : server(owner), options(o) {
    fillCoreTable(&core);
    fillBackendTable(this);
    ruleConstants = {{"FramesPerSecond", (int32_t)OL_GAME_FRAMES_PER_SECOND},
                     {"MaxPlayers", 8},
                     {"MaxCharacterLevel", 99},
                     {"MaxItemLevel", 99},
                     {"DamageFixedOne", OL_FIXED_ONE}};
}

Server::Impl::~Impl() = default;

PluginRec* Server::Impl::plugin(uint64_t handle) {
    for (auto& p : plugins)
        if (p->handle.value == handle) return p.get();
    return nullptr;
}

const PluginRec* Server::Impl::plugin(uint64_t handle) const {
    for (const auto& p : plugins)
        if (p->handle.value == handle) return p.get();
    return nullptr;
}

void Server::Impl::log(const std::string& pluginId, int32_t level, uint64_t game, const std::string& text) {
    std::lock_guard lock(mu);
    LogLine l;
    l.pluginId = pluginId;
    l.level = level;
    l.game = game;
    l.text = text;
    if (logs.size() >= 4096) logs.erase(logs.begin());
    logs.push_back(std::move(l));
}

void Server::Impl::fault(uint64_t pluginHandle, const std::string& text) {
    std::string id;
    {
        std::lock_guard lock(mu);
        PluginRec* p = plugin(pluginHandle);
        if (p == nullptr) return;
        ++p->faultCount;
        if (p->faultCount >= options.faultLimit && !p->faulted) {
            p->faulted = true;
            p->state = OL_PLUGIN_STATE_FAULTED;
            p->reason = OL_ERR_FAULTED;
        }
        id = p->id;
    }
    log(id, OL_LOG_WARN, 0, "fault: " + text);
}

std::vector<Observer*> Server::Impl::observerSnapshot() const {
    std::lock_guard lock(mu);
    return observers;
}

ol_result Server::Impl::gameFor(ol_game game, Game** out) {
    std::lock_guard lock(mu);
    if (game.value == 0) return OL_ERR_INVALID_ARG;
    auto it = games.find(game.value);
    if (it == games.end()) return deadGames.count(game.value) ? (ol_result)OL_ERR_STALE_HANDLE : OL_ERR_NOT_FOUND;
    if (it->second->owner != std::this_thread::get_id()) return OL_ERR_WRONG_THREAD;
    *out = it->second.get();
    return OL_OK;
}

ol_result Server::Impl::access(ol_plugin self, uint32_t area, ol_game game, Game** out) {
    {
        std::lock_guard lock(mu);
        const PluginRec* p = plugin(self.value);
        if (p == nullptr || p->state == OL_PLUGIN_STATE_UNLOADED) return badSelf(self.value);
    }
    uint32_t service = OL_SERVICE_GAMEPLAY + area;
    accessNote().service = service;
    {
        std::unique_lock lock(mu);
        const PluginRec* p = plugin(self.value);
        if (p != nullptr && p->state == OL_PLUGIN_STATE_FAULTED) {
            lock.unlock();
            return setDetail(self, OL_ERR_FAULTED, service, "the plugin was disabled after faults");
        }
    }
    if (!options.gameplay) return setDetail(self, OL_ERR_UNSUPPORTED, service, "no authoritative game in this host");
    if (!areaEnabled(area)) return setDetail(self, OL_ERR_UNSUPPORTED, service, "this host does not serve the area");
    ol_result r = gameFor(game, out);
    if (r == OL_ERR_WRONG_THREAD) return setDetail(self, r, service, "call it on the game's own thread");
    if (r == OL_ERR_STALE_HANDLE) return setDetail(self, r, service, "the game is gone");
    if (r != OL_OK) return setDetail(self, r, service, "no such game");
    return OL_OK;
}

Unit* Server::Impl::unit(Game& g, ol_unit_ref ref) {
    auto it = g.units.find(unitKey(ref));
    return it == g.units.end() ? nullptr : &it->second;
}

Unit* Server::Impl::player(Game& g, uint32_t playerId) { return unit(g, ol_unit_ref {OL_UNIT_PLAYER, playerId}); }

Item* Server::Impl::item(Game& g, uint32_t itemId) {
    auto it = g.items.find(itemId);
    return it == g.items.end() ? nullptr : &it->second;
}

/* ---- Dispatch ------------------------------------------------------------ */

int32_t Server::Impl::dispatch(Game& g, uint32_t eventId, void* payload, void* out, uint32_t* vetoReason) {
    const EventInfo* info = findEvent(eventId);
    if (info == nullptr || !areaEnabled(info->area) || !options.gameplay) return OL_DECISION_OBSERVE;
    auto* header = static_cast<ol_gameplay_event*>(payload);
    header->structSize = info->size;
    header->eventId = eventId;
    header->game = g.handle;
    header->frame = g.frame;
    header->flags = info->flags;
    if (out != nullptr) {
        auto* o = static_cast<ol_gameplay_out*>(out);
        o->structSize = info->outSize;
        o->reason = 0;
    }

    std::vector<std::shared_ptr<Subscription>> list;
    {
        std::lock_guard lock(mu);
        for (const auto& s : subs) {
            if (s->eventId != eventId || s->removed) continue;
            const PluginRec* p = plugin(s->plugin);
            if (p == nullptr || p->faulted) continue;
            list.push_back(s);
        }
    }
    std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
        if (a->priority != b->priority) return a->priority < b->priority;
        if (a->loadIndex != b->loadIndex) return a->loadIndex < b->loadIndex;
        return a->sequence < b->sequence;
    });

    int32_t result = OL_DECISION_OBSERVE;
    for (const auto& s : list) {
        {
            std::lock_guard lock(mu);
            if (s->removed) continue;
            const PluginRec* p = plugin(s->plugin);
            if (p == nullptr || p->faulted) continue;
            ++s->running;
            s->runningThread = std::this_thread::get_id();
        }
        alignas(16) uint8_t evCopy[kMaxPayload];
        alignas(16) uint8_t outCopy[kMaxPayload];
        std::memcpy(evCopy, payload, info->size);
        if (out != nullptr) std::memcpy(outCopy, out, info->outSize);

        CallContext ctx;
        ctx.plugin = s->plugin;
        CallContext* saved = currentCall();
        currentCall() = &ctx;
        int32_t r = s->handler(s->userData, reinterpret_cast<const ol_gameplay_event*>(evCopy),
                               out != nullptr ? outCopy : nullptr);
        currentCall() = saved;
        {
            std::lock_guard lock(mu);
            --s->running;
        }
        cv.notify_all();

        if (r == OL_DECISION_OBSERVE) continue;
        if (r == OL_DECISION_MODIFY) {
            if ((info->flags & OL_GAMEPLAY_EVF_MODIFY) == 0 || out == nullptr) {
                fault(s->plugin, "MODIFY returned for event " + std::to_string(eventId) + ", which cannot be modified");
                continue;
            }
            reinterpret_cast<ol_gameplay_out*>(outCopy)->structSize = info->outSize;
            reinterpret_cast<ol_gameplay_out*>(outCopy)->reason = 0;
            if (!info->check(outCopy)) {
                fault(s->plugin, "MODIFY of event " + std::to_string(eventId) + " refused: a value is out of range");
                continue;
            }
            std::memcpy(out, outCopy, info->outSize);
            result = OL_DECISION_MODIFY;
            continue;
        }
        if (r == OL_DECISION_VETO) {
            if ((info->flags & OL_GAMEPLAY_EVF_VETO) == 0 || out == nullptr) {
                fault(s->plugin, "VETO returned for event " + std::to_string(eventId) + ", which cannot be vetoed");
                continue;
            }
            if (eventId == OL_GAMEPLAY_EV_NPC_INTERACT &&
                static_cast<const ol_ev_npc_interact*>(payload)->kind == OL_NPC_CLOSE) {
                fault(s->plugin, "VETO of OL_NPC_CLOSE");
                continue;
            }
            uint32_t reason = reinterpret_cast<ol_gameplay_out*>(outCopy)->reason;
            if (vetoReason != nullptr) *vetoReason = reason;
            static_cast<ol_gameplay_out*>(out)->reason = reason;
            std::string id;
            {
                std::lock_guard lock(mu);
                if (const PluginRec* p = plugin(s->plugin)) id = p->id;
            }
            log(id, OL_LOG_INFO, g.handle.value,
                "veto of event " + std::to_string(eventId) + " (reason " + std::to_string(reason) + ")");
            return OL_DECISION_VETO;
        }
        fault(s->plugin, "handler returned " + std::to_string(r));
    }
    return result;
}

void Server::Impl::raiseCore(uint32_t eventId, ol_event* payload, const std::vector<uint64_t>* onlyPlugins) {
    std::vector<CoreSub> list;
    {
        std::lock_guard lock(mu);
        for (const auto& s : coreSubs) {
            if (s.eventId != eventId) continue;
            if (onlyPlugins != nullptr &&
                std::find(onlyPlugins->begin(), onlyPlugins->end(), s.plugin) == onlyPlugins->end())
                continue;
            list.push_back(s);
        }
        payload->eventId = eventId;
        payload->sequence = ++eventSequence;
        payload->source = ol_plugin {0};
    }
    std::stable_sort(list.begin(), list.end(), [](const CoreSub& a, const CoreSub& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.sequence < b.sequence;
    });
    for (const auto& s : list) {
        bool live = false;
        {
            std::lock_guard lock(mu);
            for (const auto& c : coreSubs)
                if (c.id == s.id) live = true;
        }
        if (live) s.callback(payload, s.userData);
    }
}

void Server::Impl::emitFact(Game& g, uint8_t kind, ol_unit_ref u, uint32_t key, uint16_t layer, int32_t value) {
    if (u.type > OL_UNIT_TILE) return;
    Fact f;
    f.kind = kind;
    f.unitType = (uint8_t)u.type;
    f.unitId = u.id;
    f.key = key;
    f.layer = layer;
    f.value = value;
    f.frame = g.frame;
    for (Observer* o : observerSnapshot()) o->onFact(g.handle, f);
}

uint32_t Server::Impl::nextRandom(Game& g, uint64_t pluginHandle, uint32_t pluginSeed) {
    auto it = g.random.find(pluginHandle);
    if (it == g.random.end()) {
        uint64_t seed = ((uint64_t)g.config.mapSeed << 32) ^ pluginSeed ^ 0x9e3779b97f4a7c15ull;
        it = g.random.emplace(pluginHandle, seed).first;
    }
    /* splitmix64 */
    uint64_t z = (it->second += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    z ^= z >> 31;
    return (uint32_t)(z >> 32);
}

/* ---- The core gameplay table --------------------------------------------- */

namespace {

bool isGameThread(Server::Impl* impl) {
    std::lock_guard lock(impl->mu);
    for (const auto& [h, g] : impl->games)
        if (g->owner == std::this_thread::get_id()) return true;
    return false;
}

thread_local uint64_t t_loadingPlugin = 0;

} // namespace

void setLoadingPlugin(uint64_t handle) { t_loadingPlugin = handle; }
uint64_t loadingPlugin() { return t_loadingPlugin; }

namespace {

ol_result OL_CALL gp_subscribe(ol_plugin self, uint32_t eventId, int32_t priority, ol_gameplay_handler handler,
                               void* userData, ol_gameplay_sub* outSubscription) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (handler == nullptr || outSubscription == nullptr)
        return setDetail(self, OL_ERR_INVALID_ARG, OL_SERVICE_GAMEPLAY, "handler and outSubscription are required");
    if (!impl->options.gameplay)
        return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_GAMEPLAY, "no authoritative game in this host");
    if (t_loadingPlugin != self.value && !isGameThread(impl))
        return setDetail(self, OL_ERR_WRONG_THREAD, OL_SERVICE_GAMEPLAY, "subscribe during load or on a game thread");
    const EventInfo* info = findEvent(eventId);
    if (info == nullptr || !impl->areaEnabled(info->area))
        return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_GAMEPLAY, "no area of this host provides the event");
    std::lock_guard lock(impl->mu);
    PluginRec* p = impl->plugin(self.value);
    if (p == nullptr) return OL_ERR_INVALID_ARG;
    for (const auto& s : impl->subs) {
        if (s->removed || s->plugin != self.value) continue;
        if (s->eventId == eventId && s->handler == handler && s->userData == userData)
            return setDetail(self, OL_ERR_CONFLICT, OL_SERVICE_GAMEPLAY, "the same (event, handler, userData) twice");
    }
    if (p->subscriptions >= OL_GAMEPLAY_MAX_SUBSCRIPTIONS)
        return setDetail(self, OL_ERR_LIMIT, OL_SERVICE_GAMEPLAY, "OL_GAMEPLAY_MAX_SUBSCRIPTIONS reached");
    auto s = std::make_shared<Subscription>();
    s->id = newHandle();
    s->plugin = self.value;
    s->eventId = eventId;
    s->priority = priority;
    s->loadIndex = p->loadIndex;
    s->sequence = ++impl->sequence;
    s->handler = handler;
    s->userData = userData;
    impl->subs.push_back(s);
    ++p->subscriptions;
    outSubscription->value = s->id;
    return OL_OK;
}

ol_result OL_CALL gp_unsubscribe(ol_plugin self, ol_gameplay_sub subscription) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    std::unique_lock lock(impl->mu);
    for (auto it = impl->subs.begin(); it != impl->subs.end(); ++it) {
        auto s = *it;
        if (s->id != subscription.value || s->plugin != self.value) continue;
        s->removed = true;
        impl->subs.erase(it);
        if (PluginRec* p = impl->plugin(self.value)) --p->subscriptions;
        /* Wait for calls on other threads; from inside its own handler return at once. */
        impl->cv.wait(lock, [&] { return s->running == 0 || s->runningThread == std::this_thread::get_id(); });
        return OL_OK;
    }
    lock.unlock();
    return setDetail(self, subscription.value == 0 ? (ol_result)OL_ERR_INVALID_ARG : OL_ERR_STALE_HANDLE, OL_SERVICE_GAMEPLAY,
                     "no such subscription of this plugin");
}

ol_result OL_CALL gp_enumGames(ol_plugin self, ol_game* out, uint32_t capacity, uint32_t* outCount) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (outCount == nullptr || (out == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    std::vector<ol_game> list;
    for (const auto& [h, g] : impl->games) list.push_back(g->handle);
    return writeArray(out, capacity, list, outCount);
}

ol_result OL_CALL gp_getGameInfo(ol_plugin self, ol_game game, ol_game_info* out) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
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

ol_result OL_CALL gp_enumPlayers(ol_plugin self, ol_game game, uint32_t* outIds, uint32_t capacity,
                                 uint32_t* outCount) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (outCount == nullptr || (outIds == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
    return writeArray(outIds, capacity, g->players, outCount);
}

ol_result OL_CALL gp_getPlayer(ol_plugin self, ol_game game, uint32_t playerId, ol_player_view* out) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
    Unit* p = impl->player(*g, playerId);
    if (p == nullptr) return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_GAMEPLAY, "no such player");
    ol_player_view v {};
    v.structSize = sizeof(v);
    v.playerId = playerId;
    v.classId = p->classId;
    v.level = p->level;
    v.playerFlags = p->playerFlags | (p->alive ? 0u : OL_PLAYER_DEAD);
    v.areaId = p->areaId;
    v.x = p->x;
    v.y = p->y;
    v.partyId = p->partyId;
    std::strncpy(v.name, p->name.c_str(), sizeof(v.name) - 1);
    return writeOut(out, v);
}

ol_result OL_CALL gp_getRelation(ol_plugin self, ol_game game, uint32_t fromPlayer, uint32_t toPlayer,
                                 uint32_t* outFlags) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (outFlags == nullptr) return OL_ERR_INVALID_ARG;
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
    Unit* a = impl->player(*g, fromPlayer);
    Unit* b = impl->player(*g, toPlayer);
    if (a == nullptr || b == nullptr) return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_GAMEPLAY, "no such player");
    uint32_t flags = 0;
    auto it = g->relations.find({fromPlayer, toPlayer});
    if (it != g->relations.end()) flags = it->second;
    flags &= ~(OL_RELATION_SAME_PARTY | OL_RELATION_LEADER);
    if (a->partyId != OL_NO_PARTY && a->partyId == b->partyId) {
        flags |= OL_RELATION_SAME_PARTY;
        if (b->leader) flags |= OL_RELATION_LEADER;
    }
    *outFlags = flags;
    return OL_OK;
}

ol_result OL_CALL gp_nextRandom(ol_plugin self, ol_game game, uint32_t* outValue) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
    uint32_t seed = 0;
    {
        std::lock_guard lock(impl->mu);
        if (const PluginRec* p = impl->plugin(self.value)) seed = p->seed;
    }
    *outValue = impl->nextRandom(*g, self.value, seed);
    return OL_OK;
}

ol_result OL_CALL gp_submitAction(ol_plugin self, ol_game game, uint32_t actionId, const void* request) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    Game* g = nullptr;
    if (ol_result r = impl->access(self, 0, game, &g); r != OL_OK) return r;
    return impl->submit(self, *g, actionId, request);
}

const ol_gameplay_api kGameplay = {
    sizeof(ol_gameplay_api), OL_GAMEPLAY_VERSION, gp_subscribe,  gp_unsubscribe,   gp_enumGames,  gp_getGameInfo,
    gp_enumPlayers,          gp_getPlayer,         gp_getRelation, gp_nextRandom, gp_submitAction,
};

} // namespace

const ol_gameplay_api* gameplayTable() { return &kGameplay; }

/* ---- Actions ------------------------------------------------------------- */

ol_result Server::Impl::submit(ol_plugin self, Game& g, uint32_t actionId, const void* request) {
    if (request == nullptr) return setDetail(self, OL_ERR_INVALID_ARG, OL_SERVICE_GAMEPLAY, "request is NULL");
    const ActionInfo* info = findAction(actionId);
    if (info == nullptr || !areaEnabled(info->area))
        return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_GAMEPLAY, "no area of this host provides the action");
    uint32_t structSize = 0;
    std::memcpy(&structSize, request, sizeof(structSize));
    if (structSize < info->size)
        return setDetail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_GAMEPLAY, "request structSize below its v1 size");
    if (info->hasActionIdField) {
        uint32_t field = 0;
        std::memcpy(&field, static_cast<const uint8_t*>(request) + 4, sizeof(field));
        if (field != actionId)
            return setDetail(self, OL_ERR_INVALID_ARG, OL_SERVICE_GAMEPLAY, "request actionId differs from the call");
    }
    if (ol_result r = validateAction(g, actionId, request); r != OL_OK)
        return setDetail(self, r, OL_SERVICE_GAMEPLAY + info->area, "the request failed its checks");

    CallContext* call = currentCall();
    if (call != nullptr && call->plugin == self.value && call->actions >= OL_GAMEPLAY_MAX_ACTIONS_PER_CALL)
        return setDetail(self, OL_ERR_LIMIT, OL_SERVICE_GAMEPLAY, "OL_GAMEPLAY_MAX_ACTIONS_PER_CALL reached");
    uint32_t pending = 0, spawns = 0;
    for (const auto& a : g.pending) {
        if (a.plugin != self.value) continue;
        ++pending;
        if (a.spawn) ++spawns;
    }
    if (pending >= OL_GAMEPLAY_MAX_PENDING_ACTIONS)
        return setDetail(self, OL_ERR_LIMIT, OL_SERVICE_GAMEPLAY, "OL_GAMEPLAY_MAX_PENDING_ACTIONS reached");
    if (info->spawn && spawns >= OL_GAMEPLAY_MAX_PENDING_SPAWNS)
        return setDetail(self, OL_ERR_LIMIT, OL_SERVICE_GAMEPLAY, "OL_GAMEPLAY_MAX_PENDING_SPAWNS reached");

    PendingAction a;
    a.plugin = self.value;
    a.actionId = actionId;
    a.spawn = info->spawn;
    try {
        a.bytes.assign(static_cast<const uint8_t*>(request), static_cast<const uint8_t*>(request) + info->size);
        g.pending.push_back(std::move(a));
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    if (call != nullptr && call->plugin == self.value) ++call->actions;
    return OL_OK;
}

void Server::Impl::applyPending(Game& g) {
    /* Actions queued while these apply (by handlers of the events they
     * raise) run in the next round of the same safe point. */
    for (int round = 0; round < 4 && !g.pending.empty(); ++round) {
        std::vector<PendingAction> batch;
        batch.swap(g.pending);
        for (const auto& a : batch) {
            {
                std::lock_guard lock(mu);
                /* plugin 0: the host backend's own actions */
                const PluginRec* p = a.plugin == 0 ? nullptr : plugin(a.plugin);
                if (a.plugin != 0 && (p == nullptr || p->state == OL_PLUGIN_STATE_UNLOADED)) continue;
            }
            applyAction(g, a);
        }
    }
}

}
