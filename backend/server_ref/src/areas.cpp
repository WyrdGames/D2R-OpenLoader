/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: the twelve gameplay area tables (OL_SERVICE_STATS ..
 * OL_SERVICE_SAVES). Every function resolves the plugin and the game, checks
 * the thread and the area, then reads the model. */
#include "internal.h"
#include "outcopy.h"

namespace openloader::server_ref {

namespace {

#define ENTER(area)                                                                                \
    Server::Impl* impl = implFromPlugin(self.value);                                               \
    if (impl == nullptr) return badSelf(self.value);                                                \
    Game* g = nullptr;                                                                             \
    if (ol_result access_ = impl->access(self, (area), game, &g); access_ != OL_OK) return access_

#define FAIL(area, code, text) return setDetail(self, (code), OL_SERVICE_GAMEPLAY + (area), (text))

/* ---- 1: stats ------------------------------------------------------------- */

ol_result OL_CALL st_getStat(ol_plugin self, ol_game game, ol_unit_ref unit, uint32_t statId, uint32_t layer,
                             int32_t* outValue) noexcept {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(1);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(1, OL_ERR_NOT_FOUND, "no such unit");
    *outValue = 0;
    for (const auto& s : u->stats)
        if (s.statId == statId && s.layer == layer) *outValue = s.value;
    return OL_OK;
}

ol_result OL_CALL st_enumStatLayers(ol_plugin self, ol_game game, ol_unit_ref unit, uint32_t statId,
                                    ol_stat_entry* out, uint32_t capacity, uint32_t* outCount) noexcept {
    ENTER(1);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(1, OL_ERR_NOT_FOUND, "no such unit");
    std::vector<ol_stat_entry> list;
    for (const auto& s : u->stats)
        if (s.statId == statId) list.push_back(ol_stat_entry {s.statId, s.layer, s.value, 0});
    return writeArray(out, capacity, list, outCount);
}

ol_state_view stateView(uint32_t id, const StateRec& s) {
    ol_state_view v {};
    v.structSize = sizeof(v);
    v.stateId = id;
    v.endFrame = s.endFrame;
    v.sourceSkill = s.sourceSkill;
    v.skillLevel = s.skillLevel;
    return v;
}

ol_result OL_CALL st_getState(ol_plugin self, ol_game game, ol_unit_ref unit, uint32_t stateId,
                              ol_state_view* out) noexcept {
    ENTER(1);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(1, OL_ERR_NOT_FOUND, "no such unit");
    auto it = u->states.find(stateId);
    if (it == u->states.end()) FAIL(1, OL_ERR_NOT_FOUND, "the state is not active");
    return writeOut(out, stateView(stateId, it->second));
}

ol_result OL_CALL st_enumStates(ol_plugin self, ol_game game, ol_unit_ref unit, ol_state_view* out,
                                uint32_t capacity, uint32_t* outCount) noexcept {
    ENTER(1);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(1, OL_ERR_NOT_FOUND, "no such unit");
    std::vector<ol_state_view> list;
    for (const auto& [id, s] : u->states) list.push_back(stateView(id, s));
    return writeStructArray(out, capacity, list, outCount);
}

const ol_stats_api kStats = {sizeof(ol_stats_api), OL_STATS_VERSION, st_getStat, st_enumStatLayers, st_getState,
                             st_enumStates};

/* ---- 2: combat ------------------------------------------------------------ */

ol_result OL_CALL cb_getSkillLevel(ol_plugin self, ol_game game, ol_unit_ref unit, uint32_t skillId,
                                   ol_skill_info* out) noexcept {
    ENTER(2);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(2, OL_ERR_NOT_FOUND, "no such unit");
    auto it = u->skills.find(skillId);
    if (it == u->skills.end()) FAIL(2, OL_ERR_NOT_FOUND, "the unit does not have the skill");
    ol_skill_info v {};
    v.structSize = sizeof(v);
    v.skillId = skillId;
    v.baseLevel = it->second.first;
    v.totalLevel = it->second.first + it->second.second;
    return writeOut(out, v);
}

ol_result OL_CALL cb_getCooldown(ol_plugin self, ol_game game, ol_unit_ref unit, uint32_t skillId,
                                 uint32_t* outFrames) noexcept {
    if (outFrames == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(2);
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(2, OL_ERR_NOT_FOUND, "no such unit");
    auto it = u->cooldownEnd.find(skillId);
    *outFrames = it == u->cooldownEnd.end() || it->second <= g->frame ? 0 : it->second - g->frame;
    return OL_OK;
}

ol_result OL_CALL cb_getRuleConstant(ol_plugin self, ol_game game, const char* name, int32_t* outValue) noexcept {
    if (name == nullptr || outValue == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(2);
    (void)g;
    std::lock_guard lock(impl->mu);
    auto it = impl->ruleConstants.find(name);
    if (it == impl->ruleConstants.end()) FAIL(2, OL_ERR_NOT_FOUND, "no such rule constant");
    *outValue = it->second;
    return OL_OK;
}

ol_result OL_CALL cb_getMissileCollision(ol_plugin self, ol_game game, uint32_t missileClassId,
                                         uint32_t* outCollideType) noexcept {
    if (outCollideType == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(2);
    (void)g;
    std::lock_guard lock(impl->mu);
    auto it = impl->missileCollision.find(missileClassId);
    if (it == impl->missileCollision.end()) FAIL(2, OL_ERR_NOT_FOUND, "no such missile class");
    *outCollideType = it->second;
    return OL_OK;
}

const ol_combat_api kCombat = {sizeof(ol_combat_api), OL_COMBAT_VERSION, cb_getSkillLevel, cb_getCooldown,
                               cb_getRuleConstant, cb_getMissileCollision};

/* ---- 3: registries -------------------------------------------------------- */

ol_result registerEntry(ol_plugin self, RegKind kind, uint32_t fnKind, const char* name, void* fn, void* userData,
                        uint32_t code, uint32_t* outId, ol_registration* outReg) {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (!impl->areaEnabled(3) || !impl->options.gameplay)
        FAIL(3, OL_ERR_UNSUPPORTED, "this host does not serve the registries");
    if (loadingPlugin() != self.value) FAIL(3, OL_ERR_WRONG_PHASE, "register during ol_plugin_load");
    if (!validName(name, 63)) FAIL(3, OL_ERR_INVALID_ARG, "name: 1..63 of [A-Za-z0-9_.-]");
    if (outReg == nullptr) FAIL(3, OL_ERR_INVALID_ARG, "outReg is required");
    if (kind == RegKind::ItemType) {
        uint32_t classId = 0;
        if (code == 0) FAIL(3, OL_ERR_INVALID_ARG, "item code 0");
        if (impl->itemCode(code, &classId)) FAIL(3, OL_ERR_CONFLICT, "the item code is taken");
    }
    std::lock_guard lock(impl->mu);
    for (const auto& r : impl->registrations)
        if (r.kind == kind && r.fnKind == fnKind && r.name == name) FAIL(3, OL_ERR_CONFLICT, "the name is taken");
    static const uint32_t kBase[] = {0, 0x10000u, 0x20000u, 0x30000u, 0x1000u, 0x4000u, 0x5000u, 0};
    uint32_t count = 0;
    for (const auto& r : impl->registrations)
        if (r.kind == kind) ++count;
    Registration reg;
    reg.handle = newHandle();
    reg.plugin = self.value;
    reg.kind = kind;
    reg.fnKind = fnKind;
    reg.name = name;
    reg.id = kind == RegKind::ItemEvent ? 0 : kBase[(uint32_t)kind] + count + 1;
    reg.code = code;
    reg.fn = fn;
    reg.userData = userData;
    impl->registrations.push_back(reg);
    if (outId != nullptr) *outId = reg.id;
    outReg->value = reg.handle;
    return OL_OK;
}

ol_result OL_CALL rg_registerSkillFunction(ol_plugin self, uint32_t kind, const char* name, ol_skill_function fn,
                                           void* userData, uint32_t* outId, ol_registration* outReg) noexcept {
    if (fn == nullptr || kind > OL_SKILL_FN_CLIENT_START || outId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::SkillFn, kind, name, reinterpret_cast<void*>(fn), userData, 0, outId, outReg);
}

ol_result OL_CALL rg_registerMissileFunction(ol_plugin self, uint32_t kind, const char* name,
                                             ol_missile_function fn, void* userData, uint32_t* outId,
                                             ol_registration* outReg) noexcept {
    if (fn == nullptr || kind > OL_MISSILE_FN_CLIENT_DO || outId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::MissileFn, kind, name, reinterpret_cast<void*>(fn), userData, 0, outId,
                         outReg);
}

ol_result OL_CALL rg_registerCalcCode(ol_plugin self, const char* name, ol_calc_function fn, void* userData,
                                      uint32_t* outId, ol_registration* outReg) noexcept {
    if (fn == nullptr || outId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::Calc, 0, name, reinterpret_cast<void*>(fn), userData, 0, outId, outReg);
}

ol_result OL_CALL rg_registerState(ol_plugin self, const char* name, uint32_t* outId,
                                   ol_registration* outReg) noexcept {
    if (outId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::State, 0, name, nullptr, nullptr, 0, outId, outReg);
}

ol_result OL_CALL rg_registerItemType(ol_plugin self, const char* name, uint32_t code, uint32_t* outClassId,
                                      ol_registration* outReg) noexcept {
    if (outClassId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::ItemType, 0, name, nullptr, nullptr, code, outClassId, outReg);
}

ol_result OL_CALL rg_registerItemProperty(ol_plugin self, const char* name, ol_item_property_function fn,
                                          void* userData, uint32_t* outPropertyId, ol_registration* outReg) noexcept {
    if (fn == nullptr || outPropertyId == nullptr) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::ItemProperty, 0, name, reinterpret_cast<void*>(fn), userData, 0,
                         outPropertyId, outReg);
}

ol_result OL_CALL rg_registerItemEventFunction(ol_plugin self, uint32_t kind, const char* name,
                                               ol_item_event_function fn, void* userData,
                                               ol_registration* outReg) noexcept {
    if (fn == nullptr || kind > OL_ITEM_EVENT_ON_DEATH) return OL_ERR_INVALID_ARG;
    return registerEntry(self, RegKind::ItemEvent, kind, name, reinterpret_cast<void*>(fn), userData, 0, nullptr,
                         outReg);
}

ol_result OL_CALL rg_resolveByName(ol_plugin self, const char* name, uint32_t* outId) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr || name == nullptr || outId == nullptr) return OL_ERR_INVALID_ARG;
    if (!impl->areaEnabled(3)) FAIL(3, OL_ERR_UNSUPPORTED, "this host does not serve the registries");
    std::string key = name;
    if (key.rfind("plugin:", 0) == 0) key = key.substr(7);
    std::lock_guard lock(impl->mu);
    for (const auto& r : impl->registrations) {
        if (r.name == key && r.id != 0) {
            *outId = r.id;
            return OL_OK;
        }
    }
    FAIL(3, OL_ERR_NOT_FOUND, "no entry of that name");
}

const ol_registries_api kRegistries = {sizeof(ol_registries_api), OL_REGISTRIES_VERSION,
                                       rg_registerSkillFunction,  rg_registerMissileFunction,
                                       rg_registerCalcCode,       rg_registerState,
                                       rg_registerItemType,       rg_registerItemProperty,
                                       rg_registerItemEventFunction, rg_resolveByName};

/* ---- 4: items ------------------------------------------------------------- */

ol_result OL_CALL it_getItem(ol_plugin self, ol_game game, uint32_t itemId, ol_item_view* out) noexcept {
    ENTER(4);
    Item* it = impl->item(*g, itemId);
    if (it == nullptr) FAIL(4, OL_ERR_NOT_FOUND, "no such item");
    ol_item_view v {};
    v.structSize = sizeof(v);
    v.itemId = it->id;
    v.classId = it->classId;
    v.code = it->code;
    v.quality = it->quality;
    v.ilvl = it->ilvl;
    v.itemFlags = it->flags;
    v.owner = it->owner;
    v.location = it->location;
    return writeOut(out, v);
}

ol_result OL_CALL it_enumItems(ol_plugin self, ol_game game, ol_unit_ref owner, uint32_t* outIds, uint32_t capacity,
                               uint32_t* outCount) noexcept {
    ENTER(4);
    if (owner.type != OL_UNIT_NONE && impl->unit(*g, owner) == nullptr) FAIL(4, OL_ERR_NOT_FOUND, "no such owner");
    std::vector<uint32_t> list;
    for (const auto& [id, it] : g->items)
        if (it.owner.type == owner.type && (owner.type == OL_UNIT_NONE || it.owner.id == owner.id)) list.push_back(id);
    return writeArray(outIds, capacity, list, outCount);
}

ol_result OL_CALL it_getItemProperties(ol_plugin self, ol_game game, uint32_t itemId, ol_item_property* out,
                                       uint32_t capacity, uint32_t* outCount) noexcept {
    ENTER(4);
    Item* it = impl->item(*g, itemId);
    if (it == nullptr) FAIL(4, OL_ERR_NOT_FOUND, "no such item");
    return writeArray(out, capacity, it->properties, outCount);
}

ol_result OL_CALL it_getItemFlags(ol_plugin self, ol_game game, uint32_t itemId, uint32_t* outFlags) noexcept {
    if (outFlags == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(4);
    Item* it = impl->item(*g, itemId);
    if (it == nullptr) FAIL(4, OL_ERR_NOT_FOUND, "no such item");
    *outFlags = it->flags;
    return OL_OK;
}

const ol_items_api kItems = {sizeof(ol_items_api), OL_ITEMS_VERSION, it_getItem, it_enumItems, it_getItemProperties,
                             it_getItemFlags};

/* ---- 5: stash ------------------------------------------------------------- */

#define STASH_ENTER()                                                                              \
    ENTER(5);                                                                                      \
    if (stashKind > OL_STASH_SHARED) FAIL(5, OL_ERR_INVALID_ARG, "stashKind is OL_STASH_*");       \
    if (impl->player(*g, playerId) == nullptr) FAIL(5, OL_ERR_NOT_FOUND, "no such player");        \
    auto sit = g->stashes.find({playerId, stashKind});                                             \
    if (sit == g->stashes.end()) FAIL(5, OL_ERR_NOT_FOUND, "the player has no such stash");        \
    Stash& stash = sit->second

ol_result OL_CALL sh_getStashInfo(ol_plugin self, ol_game game, uint32_t playerId, uint32_t stashKind,
                                  ol_stash_info* out) noexcept {
    STASH_ENTER();
    ol_stash_info v {};
    v.structSize = sizeof(v);
    v.stashKind = stashKind;
    v.pages = stash.pages;
    v.width = stash.width;
    v.height = stash.height;
    v.gold = stash.gold;
    return writeOut(out, v);
}

ol_result OL_CALL sh_enumStashPage(ol_plugin self, ol_game game, uint32_t playerId, uint32_t stashKind, uint32_t page,
                                   ol_stash_slot* out, uint32_t capacity, uint32_t* outCount) noexcept {
    STASH_ENTER();
    if (page >= stash.pages) FAIL(5, OL_ERR_INVALID_ARG, "no such page");
    std::vector<ol_stash_slot> list;
    for (const auto& s : stash.slots)
        if (s.page == page) list.push_back(ol_stash_slot {s.itemId, s.x, s.y, 0});
    return writeArray(out, capacity, list, outCount);
}

ol_result OL_CALL sh_getStashGold(ol_plugin self, ol_game game, uint32_t playerId, uint32_t stashKind,
                                  uint32_t* outGold) noexcept {
    if (outGold == nullptr) return OL_ERR_INVALID_ARG;
    STASH_ENTER();
    *outGold = stash.gold;
    return OL_OK;
}

ol_result OL_CALL sh_getStashPages(ol_plugin self, ol_game game, uint32_t playerId, uint32_t stashKind,
                                   uint32_t* outPages) noexcept {
    if (outPages == nullptr) return OL_ERR_INVALID_ARG;
    STASH_ENTER();
    *outPages = stash.pages;
    return OL_OK;
}

const ol_stash_api kStash = {sizeof(ol_stash_api), OL_STASH_VERSION, sh_getStashInfo, sh_enumStashPage,
                             sh_getStashGold, sh_getStashPages};

/* ---- 6: monsters ---------------------------------------------------------- */

ol_result OL_CALL mo_getUnit(ol_plugin self, ol_game game, ol_unit_ref unit, ol_unit_view* out) noexcept {
    ENTER(6);
    ol_unit_view v {};
    v.structSize = sizeof(v);
    v.type = unit.type;
    v.id = unit.id;
    v.owner = ol_unit_ref {OL_UNIT_NONE, 0};
    if (unit.type == OL_UNIT_ITEM) {
        Item* it = impl->item(*g, unit.id);
        if (it == nullptr) FAIL(6, OL_ERR_NOT_FOUND, "no such unit");
        v.classId = it->classId;
        v.owner = it->owner;
        return writeOut(out, v);
    }
    Unit* u = impl->unit(*g, unit);
    if (u == nullptr) FAIL(6, OL_ERR_NOT_FOUND, "no such unit");
    v.classId = u->classId;
    v.mode = u->mode;
    v.areaId = u->areaId;
    v.x = u->x;
    v.y = u->y;
    v.life = OL_FROM_FIXED(u->life);
    v.maxLife = OL_FROM_FIXED(u->maxLife);
    v.owner = u->owner;
    v.unitFlags = (u->alive ? OL_UNITF_ALIVE : 0u);
    auto area = g->areas.find(u->areaId);
    if (area != g->areas.end() && area->second.isTown) v.unitFlags |= OL_UNITF_IN_TOWN;
    return writeOut(out, v);
}

ol_result OL_CALL mo_enumUnits(ol_plugin self, ol_game game, uint32_t areaId, uint32_t typeMask, ol_unit_ref* out,
                               uint32_t capacity, uint32_t* outCount) noexcept {
    ENTER(6);
    if (g->areas.count(areaId) == 0) FAIL(6, OL_ERR_NOT_FOUND, "no such area");
    std::vector<ol_unit_ref> list;
    for (const auto& [k, u] : g->units)
        if (u.areaId == areaId && u.ref.type < 32 && (typeMask & OL_UNIT_MASK(u.ref.type)) != 0) list.push_back(u.ref);
    return writeArray(out, capacity, list, outCount);
}

const ol_monsters_api kMonsters = {sizeof(ol_monsters_api), OL_MONSTERS_VERSION, mo_getUnit, mo_enumUnits};

/* ---- 7: pets -------------------------------------------------------------- */

Unit* hireling(Server::Impl* impl, Game& g, uint32_t playerId) {
    auto it = g.hirelings.find(playerId);
    return it == g.hirelings.end() ? nullptr : impl->unit(g, ol_unit_ref {OL_UNIT_MONSTER, it->second});
}

ol_result OL_CALL pe_getHireling(ol_plugin self, ol_game game, uint32_t playerId, ol_hireling_view* out) noexcept {
    ENTER(7);
    if (impl->player(*g, playerId) == nullptr) FAIL(7, OL_ERR_NOT_FOUND, "no such player");
    Unit* h = hireling(impl, *g, playerId);
    if (h == nullptr) FAIL(7, OL_ERR_NOT_FOUND, "the player has no hireling");
    ol_hireling_view v {};
    v.structSize = sizeof(v);
    v.hireling = h->ref;
    v.classId = h->classId;
    v.level = h->level;
    v.areaId = h->areaId;
    v.x = h->x;
    v.y = h->y;
    v.life = OL_FROM_FIXED(h->life);
    v.maxLife = OL_FROM_FIXED(h->maxLife);
    v.experience = h->experience;
    return writeOut(out, v);
}

ol_result OL_CALL pe_getHirelingStat(ol_plugin self, ol_game game, uint32_t playerId, uint32_t statId,
                                     uint32_t layer, int32_t* outValue) noexcept {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(7);
    Unit* h = hireling(impl, *g, playerId);
    if (h == nullptr) FAIL(7, OL_ERR_NOT_FOUND, "no hireling");
    *outValue = 0;
    for (const auto& s : h->stats)
        if (s.statId == statId && s.layer == layer) *outValue = s.value;
    return OL_OK;
}

ol_result OL_CALL pe_enumHirelingItems(ol_plugin self, ol_game game, uint32_t playerId, uint32_t* outIds,
                                       uint32_t capacity, uint32_t* outCount) noexcept {
    ENTER(7);
    Unit* h = hireling(impl, *g, playerId);
    if (h == nullptr) FAIL(7, OL_ERR_NOT_FOUND, "no hireling");
    std::vector<uint32_t> list;
    for (const auto& [id, it] : g->items)
        if (it.owner.type == h->ref.type && it.owner.id == h->ref.id) list.push_back(id);
    return writeArray(outIds, capacity, list, outCount);
}

ol_result OL_CALL pe_enumSummons(ol_plugin self, ol_game game, uint32_t playerId, ol_pet_view* out, uint32_t capacity,
                                 uint32_t* outCount) noexcept {
    ENTER(7);
    if (impl->player(*g, playerId) == nullptr) FAIL(7, OL_ERR_NOT_FOUND, "no such player");
    std::vector<ol_pet_view> list;
    for (const auto& [k, u] : g->units) {
        if (!u.pet || u.petPlayer != playerId || u.petKind == OL_PET_HIRELING) continue;
        ol_pet_view v {};
        v.structSize = sizeof(v);
        v.pet = u.ref;
        v.petKind = u.petKind;
        v.classId = u.classId;
        v.level = u.level;
        v.skillId = u.petSkill;
        v.areaId = u.areaId;
        v.x = u.x;
        v.y = u.y;
        v.life = OL_FROM_FIXED(u.life);
        v.maxLife = OL_FROM_FIXED(u.maxLife);
        list.push_back(v);
    }
    return writeStructArray(out, capacity, list, outCount);
}

const ol_pets_api kPets = {sizeof(ol_pets_api), OL_PETS_VERSION, pe_getHireling, pe_getHirelingStat,
                           pe_enumHirelingItems, pe_enumSummons};

/* ---- 8: world ------------------------------------------------------------- */

ol_result OL_CALL wo_getArea(ol_plugin self, ol_game game, uint32_t areaId, ol_area_info* out) noexcept {
    ENTER(8);
    auto it = g->areas.find(areaId);
    if (it == g->areas.end()) FAIL(8, OL_ERR_NOT_FOUND, "no such area");
    ol_area_info v {};
    v.structSize = sizeof(v);
    v.areaId = areaId;
    v.act = it->second.act;
    v.difficulty = g->config.difficulty;
    v.isTown = it->second.isTown ? 1u : 0u;
    v.monsterLevel = it->second.monsterLevel;
    v.width = it->second.width;
    v.height = it->second.height;
    return writeOut(out, v);
}

ol_result OL_CALL wo_enumAreas(ol_plugin self, ol_game game, uint32_t* outIds, uint32_t capacity,
                               uint32_t* outCount) noexcept {
    ENTER(8);
    std::vector<uint32_t> list;
    for (const auto& [id, a] : g->areas) list.push_back(id);
    return writeArray(outIds, capacity, list, outCount);
}

ol_result OL_CALL wo_getDifficulty(ol_plugin self, ol_game game, uint32_t* outDifficulty) noexcept {
    if (outDifficulty == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(8);
    *outDifficulty = g->config.difficulty;
    return OL_OK;
}

ol_result OL_CALL wo_getGameTimer(ol_plugin self, ol_game game, ol_game_timer* out) noexcept {
    ENTER(8);
    ol_game_timer v {};
    v.structSize = sizeof(v);
    v.elapsedFrames = g->frame;
    v.expiryFrames = g->config.expiryFrames;
    return writeOut(out, v);
}

ol_result OL_CALL wo_getPlayerPosition(ol_plugin self, ol_game game, uint32_t playerId, uint32_t* outAreaId,
                                       int32_t* outX, int32_t* outY) noexcept {
    if (outAreaId == nullptr || outX == nullptr || outY == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(8);
    Unit* p = impl->player(*g, playerId);
    if (p == nullptr) FAIL(8, OL_ERR_NOT_FOUND, "no such player");
    *outAreaId = p->areaId;
    *outX = p->x;
    *outY = p->y;
    return OL_OK;
}

ol_result OL_CALL wo_getAreaMonsterCount(ol_plugin self, ol_game game, uint32_t areaId, uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(8);
    if (g->areas.count(areaId) == 0) FAIL(8, OL_ERR_NOT_FOUND, "no such area");
    uint32_t n = 0;
    for (const auto& [k, u] : g->units)
        if (u.ref.type == OL_UNIT_MONSTER && u.areaId == areaId && u.alive && !u.pet && !u.npc) ++n;
    *outCount = n;
    return OL_OK;
}

ol_result OL_CALL wo_getTerrain(ol_plugin self, ol_game game, uint32_t areaId, int32_t x, int32_t y,
                                ol_terrain_info* out) noexcept {
    ENTER(8);
    auto it = g->areas.find(areaId);
    if (it == g->areas.end()) FAIL(8, OL_ERR_NOT_FOUND, "no such area");
    ol_terrain_info v {};
    v.structSize = sizeof(v);
    v.areaId = areaId;
    v.x = x;
    v.y = y;
    bool inside = x >= 0 && y >= 0 && (uint32_t)x < it->second.width && (uint32_t)y < it->second.height;
    v.flags = inside ? 0x1u : 0u; /* bit 0: walkable (server_ref's only terrain flag) */
    return writeOut(out, v);
}

bool isStockTownLevel(uint32_t areaId) {
    return areaId == 1 || areaId == 40 || areaId == 75 || areaId == 103 || areaId == 109;
}

/* Any thread, so it cannot use access(), which requires the game's thread. */
ol_result OL_CALL wo_isTownLevel(ol_plugin self, ol_game game, uint32_t areaId, uint8_t* outIsTown) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr) return badSelf(self.value);
    if (outIsTown == nullptr) return OL_ERR_INVALID_ARG;
    constexpr uint32_t service = OL_SERVICE_GAMEPLAY + 8;
    accessNote().service = service;
    ol_result status = OL_OK;
    const char* why = nullptr;
    {
        std::lock_guard lock(impl->mu);
        const PluginRec* p = impl->plugin(self.value);
        if (p == nullptr || p->state == OL_PLUGIN_STATE_UNLOADED) return badSelf(self.value);
        auto it = impl->games.find(game.value);
        if (p->state == OL_PLUGIN_STATE_FAULTED) {
            status = OL_ERR_FAULTED;
            why = "the plugin was disabled after faults";
        } else if (!impl->options.gameplay) {
            status = OL_ERR_UNSUPPORTED;
            why = "no authoritative game in this host";
        } else if (!impl->areaEnabled(8)) {
            status = OL_ERR_UNSUPPORTED;
            why = "this host does not serve the area";
        } else if (game.value == 0) {
            status = OL_ERR_INVALID_ARG;
            why = "no such game";
        } else if (it == impl->games.end()) {
            const bool dead = impl->deadGames.count(game.value) != 0;
            status = dead ? (ol_result)OL_ERR_STALE_HANDLE : OL_ERR_NOT_FOUND;
            why = dead ? "the game is gone" : "no such game";
        } else {
            auto area = it->second->areas.find(areaId);
            const bool town = isStockTownLevel(areaId) || (area != it->second->areas.end() && area->second.isTown);
            *outIsTown = town ? 1u : 0u;
        }
    }
    return status == OL_OK ? OL_OK : setDetail(self, status, service, why);
}

const ol_world_api kWorld = {sizeof(ol_world_api), OL_WORLD_VERSION, wo_getArea, wo_enumAreas, wo_getDifficulty,
                             wo_getGameTimer, wo_getPlayerPosition, wo_getAreaMonsterCount, wo_getTerrain,
                             wo_isTownLevel};

/* ---- 9: host -------------------------------------------------------------- */

ol_result OL_CALL ho_getServerSettings(ol_plugin self, ol_game game, ol_server_settings* out) noexcept {
    ENTER(9);
    ol_server_settings v {};
    v.structSize = sizeof(v);
    v.maxPlayers = g->config.maxPlayers;
    v.gameFlags = g->config.gameFlags;
    v.difficulty = g->config.difficulty;
    return writeOut(out, v);
}

void OL_CALL ho_gameLog(ol_plugin self, ol_game game, int32_t level, const char* text) noexcept {
    Server::Impl* impl = implFromPlugin(self.value);
    if (impl == nullptr || text == nullptr) return;
    Game* g = nullptr;
    if (impl->access(self, 9, game, &g) != OL_OK) return;
    std::string id;
    {
        std::lock_guard lock(impl->mu);
        if (const PluginRec* p = impl->plugin(self.value)) id = p->id;
    }
    impl->log(id, level, game.value, text);
}

ol_result OL_CALL ho_getBackendName(ol_plugin self, ol_game game, char* buffer, size_t capacity,
                                    size_t* outLength) noexcept {
    ENTER(9);
    (void)g;
    return writeText(kBackendName, buffer, capacity, outLength);
}

const ol_host_gameplay_api kHost = {sizeof(ol_host_gameplay_api), OL_HOST_GAMEPLAY_VERSION, ho_getServerSettings,
                                    ho_gameLog, ho_getBackendName};

/* ---- 10: levelgen --------------------------------------------------------- */

ol_result OL_CALL lg_getLevelSeed(ol_plugin self, ol_game game, uint32_t areaId, uint32_t* outSeed) noexcept {
    if (outSeed == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(10);
    auto it = g->levelSeeds.find(areaId);
    if (it == g->levelSeeds.end()) FAIL(10, OL_ERR_NOT_FOUND, "no such level");
    *outSeed = it->second;
    return OL_OK;
}

ol_result OL_CALL lg_getLevelInfo(ol_plugin self, ol_game game, uint32_t areaId, ol_level_info* out) noexcept {
    ENTER(10);
    auto it = g->areas.find(areaId);
    if (it == g->areas.end()) FAIL(10, OL_ERR_NOT_FOUND, "no such level");
    ol_level_info v {};
    v.structSize = sizeof(v);
    v.areaId = areaId;
    v.seed = g->levelSeeds[areaId];
    v.width = it->second.width;
    v.height = it->second.height;
    v.offsetX = it->second.offsetX;
    v.offsetY = it->second.offsetY;
    return writeOut(out, v);
}

const ol_levelgen_api kLevelgen = {sizeof(ol_levelgen_api), OL_LEVELGEN_VERSION, lg_getLevelSeed, lg_getLevelInfo};

/* ---- 11: npc -------------------------------------------------------------- */

Unit* npcUnit(Server::Impl* impl, Game& g, ol_unit_ref ref) {
    Unit* u = impl->unit(g, ref);
    return u != nullptr && u->npc ? u : nullptr;
}

ol_result OL_CALL np_getNpcInfo(ol_plugin self, ol_game game, ol_unit_ref npc, ol_npc_info* out) noexcept {
    ENTER(11);
    Unit* u = npcUnit(impl, *g, npc);
    if (u == nullptr) FAIL(11, OL_ERR_NOT_FOUND, "no such NPC");
    ol_npc_info v {};
    v.structSize = sizeof(v);
    v.npc = u->ref;
    v.npcClass = u->npcClass;
    v.areaId = u->areaId;
    v.x = u->x;
    v.y = u->y;
    v.questId = u->questId;
    return writeOut(out, v);
}

ol_result OL_CALL np_getNpcDialog(ol_plugin self, ol_game game, ol_unit_ref npc, uint32_t messageId, char* buffer,
                                  size_t capacity, size_t* outLength) noexcept {
    ENTER(11);
    Unit* u = npcUnit(impl, *g, npc);
    if (u == nullptr) FAIL(11, OL_ERR_NOT_FOUND, "no such NPC");
    auto it = u->dialog.find(messageId);
    if (it == u->dialog.end()) FAIL(11, OL_ERR_NOT_FOUND, "no such message");
    return writeText(it->second, buffer, capacity, outLength);
}

ol_result OL_CALL np_enumNpcs(ol_plugin self, ol_game game, uint32_t areaId, ol_unit_ref* out, uint32_t capacity,
                              uint32_t* outCount) noexcept {
    ENTER(11);
    if (g->areas.count(areaId) == 0) FAIL(11, OL_ERR_NOT_FOUND, "no such area");
    std::vector<ol_unit_ref> list;
    for (const auto& [k, u] : g->units)
        if (u.npc && u.areaId == areaId) list.push_back(u.ref);
    return writeArray(out, capacity, list, outCount);
}

ol_result OL_CALL np_getNpcQuest(ol_plugin self, ol_game game, ol_unit_ref npc, uint32_t* outQuestId) noexcept {
    if (outQuestId == nullptr) return OL_ERR_INVALID_ARG;
    ENTER(11);
    Unit* u = npcUnit(impl, *g, npc);
    if (u == nullptr) FAIL(11, OL_ERR_NOT_FOUND, "no such NPC");
    *outQuestId = u->questId;
    return OL_OK;
}

const ol_npc_api kNpc = {sizeof(ol_npc_api), OL_NPC_VERSION, np_getNpcInfo, np_getNpcDialog, np_enumNpcs,
                         np_getNpcQuest};

/* ---- 12: saves ------------------------------------------------------------ */

#define SAVE_ENTER()                                                                               \
    ENTER(12);                                                                                     \
    Unit* p = impl->player(*g, playerId);                                                          \
    if (p == nullptr) FAIL(12, OL_ERR_NOT_FOUND, "no such player");                                \
    std::string pluginId;                                                                          \
    {                                                                                              \
        std::lock_guard lock(impl->mu);                                                            \
        if (const PluginRec* rec = impl->plugin(self.value)) pluginId = rec->id;                   \
    }                                                                                              \
    auto key = std::make_pair(pluginId, p->name)

ol_result OL_CALL sv_setPluginData(ol_plugin self, ol_game game, uint32_t playerId, const void* data,
                                   uint32_t size) noexcept {
    if (data == nullptr && size != 0) return OL_ERR_INVALID_ARG;
    SAVE_ENTER();
    if (size > OL_SAVE_DATA_MAX) FAIL(12, OL_ERR_LIMIT, "OL_SAVE_DATA_MAX bytes per plugin per character");
    std::lock_guard lock(impl->mu);
    try {
        const auto* b = static_cast<const uint8_t*>(data);
        impl->saves[key] = size ? std::vector<uint8_t>(b, b + size) : std::vector<uint8_t>();
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

ol_result OL_CALL sv_getPluginData(ol_plugin self, ol_game game, uint32_t playerId, void* buffer, uint32_t capacity,
                                   uint32_t* outSize) noexcept {
    if (outSize == nullptr || (buffer == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    SAVE_ENTER();
    std::lock_guard lock(impl->mu);
    auto it = impl->saves.find(key);
    if (it == impl->saves.end()) return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_SAVES, "no saved data");
    *outSize = (uint32_t)it->second.size();
    if (capacity < it->second.size())
        return setDetail(self, OL_ERR_BUFFER_TOO_SMALL, OL_SERVICE_SAVES, "the buffer is too small");
    if (!it->second.empty()) std::memcpy(buffer, it->second.data(), it->second.size());
    return OL_OK;
}

ol_result OL_CALL sv_clearPluginData(ol_plugin self, ol_game game, uint32_t playerId) noexcept {
    SAVE_ENTER();
    std::lock_guard lock(impl->mu);
    impl->saves.erase(key);
    return OL_OK;
}

ol_result OL_CALL sv_hasPluginData(ol_plugin self, ol_game game, uint32_t playerId, int32_t* outHas) noexcept {
    if (outHas == nullptr) return OL_ERR_INVALID_ARG;
    SAVE_ENTER();
    std::lock_guard lock(impl->mu);
    *outHas = impl->saves.count(key) ? 1 : 0;
    return OL_OK;
}

const ol_saves_api kSaves = {sizeof(ol_saves_api), OL_SAVES_VERSION, sv_setPluginData, sv_getPluginData,
                             sv_clearPluginData, sv_hasPluginData};

} // namespace

const void* areaTable(uint32_t area) {
    switch (area) {
    case 1: return &kStats;
    case 2: return &kCombat;
    case 3: return &kRegistries;
    case 4: return &kItems;
    case 5: return &kStash;
    case 6: return &kMonsters;
    case 7: return &kPets;
    case 8: return &kWorld;
    case 9: return &kHost;
    case 10: return &kLevelgen;
    case 11: return &kNpc;
    case 12: return &kSaves;
    default: return nullptr;
    }
}

uint32_t areaTableVersion(uint32_t area) { return area >= 1 && area <= 12 ? OL_MAKE_VERSION(1, 0) : 0; }

}
