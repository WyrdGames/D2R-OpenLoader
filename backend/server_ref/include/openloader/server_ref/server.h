/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * <openloader/server_ref/server.h> - server_ref: the Linux-native reference
 * host for the X6 Gameplay API [LH-19].
 *
 * server_ref is a small authoritative game simulation with the plugin host
 * around it. It hands plugins the same tables an in-process game or a
 * standalone game server would: ol_core_api (OL_SERVICE_CORE), the core
 * gameplay table (OL_SERVICE_GAMEPLAY) and the twelve area tables
 * (OL_SERVICE_STATS .. OL_SERVICE_SAVES), plus the host backend table
 * ol_gameplay_backend (<openloader/host/backend/gameplay.h>).
 *
 * It holds no engine type and no engine pointer: games, units, items and
 * players are integers and handles, exactly as the gameplay headers define
 * them. The world is synthetic: areas, items, monsters and NPCs are whatever
 * the driver (a test, a d2rgs bridge, a tool) puts in.
 *
 * The driver API below plays the game's part: it creates games, joins
 * players and makes things happen (damage, casts, drops, chat, ...). Every
 * driver call runs the same EVENT / DECISION chains a real host runs, then
 * applies the outcome, so a plugin sees exactly what it would see on a real
 * server.
 *
 * Threading. Each game is owned by the thread that created it (or adopted
 * it). Driver calls that name a game must run on that thread, as must the
 * plugin queries and actions that name it (OL_ERR_WRONG_THREAD otherwise).
 * Several games may run on several threads. Plugin registration is not
 * thread-safe with respect to running games: load plugins first.
 */
#ifndef OPENLOADER_SERVER_REF_SERVER_H
#define OPENLOADER_SERVER_REF_SERVER_H

#include <openloader/api.h>
#include <openloader/gameplay.h>
#include <openloader/gameplay/combat.h>
#include <openloader/gameplay/host.h>
#include <openloader/gameplay/items.h>
#include <openloader/gameplay/levelgen.h>
#include <openloader/gameplay/monsters.h>
#include <openloader/gameplay/npc.h>
#include <openloader/gameplay/pets.h>
#include <openloader/gameplay/registries.h>
#include <openloader/gameplay/saves.h>
#include <openloader/gameplay/stash.h>
#include <openloader/gameplay/stats.h>
#include <openloader/gameplay/world.h>
#include <openloader/host/backend/gameplay.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openloader::server_ref {

/* The name getBackendName reports. */
inline constexpr const char* kBackendName = "server_ref";

/* Area numbers n of OL_SERVICE_GAMEPLAY + n, as a mask for Options.areas. */
inline constexpr uint32_t areaBit(uint32_t n) { return 1u << n; }
inline constexpr uint32_t kAllAreas = 0x1FFEu; /* areas 1..12 */

struct Options {
    uint32_t areas = kAllAreas;  /* areas served; others answer OL_ERR_UNSUPPORTED / OL_ERR_NOT_FOUND */
    bool gameplay = true;         /* OL_CAP_GAMEPLAY; false = a host with no authoritative game */
    uint32_t faultLimit = 8;      /* handler faults before a plugin is marked faulted */
};

/* ---- Observation (what the server does, for tests and the d2rgs layer) --- */

/* A declared fact as it goes on the type 17 wire (facts-wire.md). */
struct Fact {
    uint8_t kind = 0;      /* OL_FACT_* */
    uint8_t unitType = 0;  /* OL_UNIT_* (0..5) */
    uint32_t unitId = 0;
    uint32_t key = 0;
    uint16_t layer = 0;
    int32_t value = 0;
    uint32_t frame = 0;
};

/* OL_FACT_STATE_END carries an end frame, and 0 means "cleared"
 * (facts-wire.md). A state without an end frame has no value to declare, so
 * setting one declares nothing (the client keeps what it sees, with
 * OL_TIMER_INFINITE where it knows the state has no end); clearing it
 * declares 0 as for any state. */

struct ChatLine {
    uint32_t playerId = 0;  /* 0 = broadcast */
    std::string text;
    std::string pluginId;   /* the plugin whose SEND_CHAT produced it; "" for player chat */
};

struct MarkerRecord {
    uint32_t areaId = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t kind = 0;      /* OL_MARKER_* (levelgen.h) */
    std::string pluginId;
};

struct LogLine {
    std::string pluginId;   /* "" for the server itself */
    int32_t level = 0;      /* ol_log_level_t */
    uint64_t game = 0;      /* ol_game value for gameLog, else 0 */
    std::string text;
};

/* Receives what happens on the server. Called on the game's thread. */
class Observer {
public:
    virtual ~Observer() = default;
    virtual void onFact(ol_game, const Fact&) {}
    virtual void onFrameEnd(ol_game, uint32_t /*frame*/) {}
    virtual void onChat(ol_game, const ChatLine&) {}
    virtual void onMarker(ol_game, const MarkerRecord&) {}
    virtual void onPlayerDropped(ol_game, uint32_t /*playerId*/, uint32_t /*reason*/) {}
    virtual void onGameDestroyed(ol_game) {}
};

/* ---- Driver inputs ------------------------------------------------------- */

struct GameConfig {
    std::string name = "game";
    uint32_t difficulty = OL_DIFFICULTY_NORMAL;
    uint32_t gameFlags = OL_GAME_EXPANSION;
    uint32_t mapSeed = 1;
    uint32_t maxPlayers = 8;
    uint32_t expiryFrames = 0;     /* 0 = no expiry */
    bool defaultWorld = true;      /* create the reference areas (see README) */
};

struct PlayerConfig {
    std::string name = "player";
    uint32_t classId = 0;
    uint32_t level = 1;
    uint32_t playerFlags = OL_PLAYER_EXPANSION;
    uint32_t areaId = 1;
    int32_t x = 0;
    int32_t y = 0;
    int32_t life = 100;            /* whole points */
    int32_t mana = 50;             /* whole points */
};

struct AreaConfig {
    uint32_t areaId = 0;
    uint32_t act = 0;
    bool isTown = false;
    uint32_t monsterLevel = 1;
    uint32_t width = 64;           /* subtiles */
    uint32_t height = 64;
    uint32_t offsetX = 0;
    uint32_t offsetY = 0;
};

struct MonsterConfig {
    uint32_t classId = 0;
    uint32_t level = 1;
    uint32_t areaId = 1;
    int32_t x = 0;
    int32_t y = 0;
    int32_t life = 50;             /* whole points */
    uint32_t monsterFlags = 0;     /* OL_MONSTER_* */
    uint32_t spawnKind = OL_SPAWN_PRESET;
    uint32_t aiId = 0;
};

struct ItemConfig {
    uint32_t code = 0;             /* OL_ITEM_CODE; must be in the catalog */
    uint32_t quality = OL_QUALITY_NORMAL;
    uint32_t ilvl = 1;
    uint32_t itemFlags = 0;
    ol_unit_ref owner {OL_UNIT_NONE, 0};
    uint32_t location = OL_ITEM_LOC_STORED;
    uint32_t seed = 0;
};

struct NpcConfig {
    uint32_t npcClass = 0;
    uint32_t areaId = 1;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t questId = 0;
    std::vector<std::pair<uint32_t, std::string>> dialog; /* messageId -> text */
};

struct DamageRequest {
    ol_unit_ref attacker {OL_UNIT_NONE, 0};
    ol_unit_ref defender {OL_UNIT_NONE, 0};
    uint32_t skillId = 0;
    uint32_t damageFlags = 0;      /* OL_DAMAGE_* */
    uint32_t hitEffects = 0;       /* OL_HIT_* reported in EV_HIT_EFFECT */
    int32_t amount[OL_DMG_TYPES] {}; /* fixed point */
};

struct DamageResult {
    bool vetoed = false;
    uint32_t vetoReason = 0;
    int32_t amount[OL_DMG_TYPES] {};
    int32_t total = 0;             /* fixed point, as applied */
    bool killed = false;
    bool deathPrevented = false;   /* a player death vetoed by EV_PLAYER_DEATH */
};

struct CastRequest {
    ol_unit_ref caster {OL_UNIT_NONE, 0};
    ol_unit_ref target {OL_UNIT_NONE, 0};
    uint32_t skillId = 0;
    uint32_t level = 0;            /* 0 = the caster's skill level */
    int32_t x = 0;
    int32_t y = 0;
    int32_t manaCost = 0;          /* fixed point, before EV_SKILL_COST */
    uint32_t cooldownFrames = 0;   /* before EV_SKILL_COST and EV_SKILL_COOLDOWN */
    int32_t minDamage[OL_DMG_TYPES] {}; /* fixed point, before EV_SKILL_DAMAGE */
    int32_t maxDamage[OL_DMG_TYPES] {};
};

struct CastResult {
    bool refused = false;          /* EV_SKILL_CAN_USE or EV_SKILL_CAST veto, cooldown, mana */
    uint32_t refuseReason = 0;
    int32_t manaCost = 0;
    uint32_t cooldownFrames = 0;
    int32_t minDamage[OL_DMG_TYPES] {};
    int32_t maxDamage[OL_DMG_TYPES] {};
    int32_t functionResult = 0;    /* the registered SERVER_DO skill function's result, or 0 */
};

struct RollRequest {
    ol_unit_ref source {OL_UNIT_NONE, 0};
    uint32_t sourceKind = OL_ROLL_DROP;
    uint32_t playerId = 0;
    uint32_t code = 0;
    uint32_t quality = OL_QUALITY_NORMAL;
    uint32_t ilvl = 1;
    ol_unit_ref owner {OL_UNIT_NONE, 0};
    uint32_t location = OL_ITEM_LOC_GROUND;
};

/* ---- The server ---------------------------------------------------------- */

class Server {
public:
    explicit Server(const Options& options = Options());
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /* -- plugins ----------------------------------------------------------- */

    /* Load a plugin from its entry points (statically linked plugins and
     * tests). query may be NULL when manifest is given. The load runs now,
     * on this thread, in OL_PHASE_ATTACH; OL_PHASE_RUNNING starts with the
     * first game. Returns the plugin's load result. */
    ol_result loadPlugin(ol_plugin_query_fn query, ol_plugin_load_fn load, ol_plugin_unload_fn unload,
                         ol_plugin* outPlugin = nullptr);
    /* Load a shared library that exports ol_plugin_query/load/unload (dlopen). */
    ol_result loadLibrary(const char* path, ol_plugin* outPlugin = nullptr);
    /* Unload one plugin: unload is called, then every subscription,
     * registration and pending action of the plugin is removed. */
    ol_result unloadPlugin(ol_plugin plugin);
    /* Unload every plugin in reverse load order. */
    void unloadAll();

    [[nodiscard]] const ol_core_api* coreApi() const noexcept;
    /* The host backend table (not plugin-facing): what a core queries when
     * OL_CAP_GAMEPLAY is set. Its userData is this server. */
    [[nodiscard]] const ol_gameplay_backend* backend() const noexcept;

    [[nodiscard]] uint32_t faultCount(ol_plugin plugin) const;
    [[nodiscard]] bool faulted(ol_plugin plugin) const;

    /* Loader-scope and plugin-scope configuration values plugins read. */
    void setConfigInt(const char* pluginId, const char* key, int64_t value);
    void setConfigString(const char* pluginId, const char* key, const char* value);

    void addObserver(Observer* observer);
    void removeObserver(Observer* observer);

    [[nodiscard]] std::vector<LogLine> logLines() const;
    [[nodiscard]] std::vector<ChatLine> chatLines(ol_game game) const;
    [[nodiscard]] std::vector<MarkerRecord> markers(ol_game game) const;

    /* -- games -------------------------------------------------------------- */

    ol_result createGame(const GameConfig& config, ol_game* outGame);
    ol_result destroyGame(ol_game game, uint32_t reason = OL_GAME_END_SHUTDOWN);
    /* Make the calling thread the game's owner (the host moved it). */
    ol_result adoptGame(ol_game game);
    /* Run frames: expire timers, run posted tasks, apply queued actions
     * (the safe point), raise EV_GAME_FRAME, apply what its handlers queued,
     * then notify observers (onFrameEnd). */
    ol_result stepFrame(ol_game game, uint32_t frames = 1);

    /* EV_CLIENT_JOIN (veto: OL_ERR_DENIED), then EV_LOAD and EV_AREA_ENTER. */
    ol_result joinPlayer(ol_game game, const PlayerConfig& config, uint32_t* outPlayerId);
    /* EV_SAVE, EV_AREA_EXIT, EV_CLIENT_LEAVE. */
    ol_result leavePlayer(ol_game game, uint32_t playerId, uint32_t reason = OL_LEAVE_QUIT);
    ol_result setParty(ol_game game, uint32_t playerId, uint32_t partyId, bool leader = false);
    ol_result setRelation(ol_game game, uint32_t fromPlayer, uint32_t toPlayer, uint32_t flags);

    /* -- stats (area 1) ----------------------------------------------------- */

    ol_result setStat(ol_game game, ol_unit_ref unit, uint32_t statId, uint32_t layer, int32_t value);
    ol_result applyState(ol_game game, ol_unit_ref unit, uint32_t stateId, uint32_t frames, uint32_t sourceSkill = 0,
                         uint32_t skillLevel = 0);
    ol_result clearState(ol_game game, ol_unit_ref unit, uint32_t stateId);

    /* -- combat (area 2) ---------------------------------------------------- */

    ol_result damage(ol_game game, const DamageRequest& request, DamageResult* out);
    ol_result castSkill(ol_game game, const CastRequest& request, CastResult* out);
    ol_result grantExperience(ol_game game, uint32_t playerId, uint32_t baseAmount, ol_unit_ref source,
                              uint32_t* outAmount);
    ol_result regen(ol_game game, ol_unit_ref unit, uint32_t kind, int32_t amountFixed, int32_t* outApplied);
    ol_result setSkill(ol_game game, ol_unit_ref unit, uint32_t skillId, uint32_t baseLevel, uint32_t bonus = 0);
    void setRuleConstant(const char* name, int32_t value);
    void setMissileCollision(uint32_t missileClassId, uint32_t collideType);
    /* Registered functions (registries.h) by runtime id. */
    ol_result runMissileFunction(ol_game game, uint32_t functionId, ol_unit_ref missile, int32_t* outResult);
    ol_result runCalc(ol_game game, uint32_t calcId, ol_unit_ref unit, uint32_t skillId, uint32_t level,
                      int32_t* outResult);
    ol_result runItemEvent(ol_game game, uint32_t kind, ol_unit_ref owner, ol_unit_ref other, uint32_t itemId,
                           uint32_t* outCalls);
    ol_result runItemProperty(ol_game game, uint32_t propertyId, uint32_t itemId, int32_t param, int32_t* outValue);

    /* -- items (area 4) ------------------------------------------------------ */

    /* Add an item without events (setup). */
    ol_result giveItem(ol_game game, const ItemConfig& config, uint32_t* outItemId);
    ol_result setItemProperties(ol_game game, uint32_t itemId, const std::vector<ol_item_property>& properties);
    /* EV_ITEM_ROLL (modify, veto) -> EV_ITEM_LEVEL -> EV_ITEM_AFFIX -> EV_ITEM_CREATED.
     * OL_ERR_DENIED when the roll was vetoed (no item). */
    ol_result rollItem(ol_game game, const RollRequest& request, uint32_t* outItemId);
    /* EV_ITEM_DROP (modify the treasure class, veto) then one roll from it. */
    ol_result dropFromTreasureClass(ol_game game, ol_unit_ref source, uint32_t playerId, uint32_t treasureClass,
                                    uint32_t* outItemId);
    ol_result useItem(ol_game game, uint32_t playerId, uint32_t itemId);
    ol_result equipItem(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t bodyLoc);
    ol_result moveItem(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t toLoc);
    ol_result transmute(ol_game game, uint32_t playerId, uint32_t recipeId, uint32_t inputCount, uint32_t* outRecipe);
    ol_result checkRuneword(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t runewordId,
                            uint32_t* outRuneword);
    ol_result itemRequirements(ol_game game, uint32_t playerId, uint32_t itemId, uint32_t req[3]);
    ol_result gamble(ol_game game, uint32_t playerId, uint32_t maxIlvl, uint32_t offers, uint32_t out[2]);

    /* -- stash (area 5) ------------------------------------------------------ */

    ol_result setStashLayout(ol_game game, uint32_t playerId, uint32_t stashKind, uint32_t pages, uint32_t width,
                             uint32_t height);
    ol_result placeInStash(ol_game game, uint32_t playerId, uint32_t stashKind, uint32_t page, uint32_t x, uint32_t y,
                           uint32_t itemId);

    /* -- monsters (area 6) --------------------------------------------------- */

    ol_result spawnMonster(ol_game game, const MonsterConfig& config, ol_unit_ref* outUnit);
    ol_result monsterAi(ol_game game, ol_unit_ref monster, uint32_t state, ol_unit_ref target, uint32_t* outState);

    /* -- pets (area 7) ------------------------------------------------------- */

    ol_result setHireling(ol_game game, uint32_t playerId, uint32_t classId, uint32_t level, int32_t life,
                          ol_unit_ref* outUnit);
    ol_result addSummon(ol_game game, uint32_t playerId, uint32_t petKind, uint32_t classId, uint32_t skillId,
                        int32_t life, ol_unit_ref* outUnit);
    ol_result petAi(ol_game game, ol_unit_ref pet, uint32_t state, ol_unit_ref target, uint32_t* outState);

    /* -- world (area 8) ------------------------------------------------------ */

    /* Adds the area and raises EV_LEVEL_CREATED. */
    ol_result addArea(ol_game game, const AreaConfig& config);
    /* EV_AREA_EXIT then EV_AREA_ENTER (same area: only moves). */
    ol_result movePlayer(ol_game game, uint32_t playerId, uint32_t areaId, int32_t x, int32_t y);
    /* EV_TOWN_PORTAL / EV_WAYPOINT (veto: OL_ERR_DENIED), then the move. */
    ol_result townPortal(ol_game game, uint32_t playerId, uint32_t toAreaId);
    ol_result waypoint(ol_game game, uint32_t playerId, uint32_t toAreaId);
    ol_result questStep(ol_game game, uint32_t playerId, uint32_t questId, uint32_t bit, bool set);
    ol_result ambient(ol_game game, uint32_t areaId, uint32_t soundId, int32_t x, int32_t y);

    /* -- host (area 9) ------------------------------------------------------- */

    /* EV_CHAT (modify, veto: OL_ERR_DENIED). outText gets the text as sent. */
    ol_result chat(ol_game game, uint32_t playerId, uint32_t kind, const char* text, std::string* outText);

    /* -- npc (area 11) ------------------------------------------------------- */

    ol_result addNpc(ol_game game, const NpcConfig& config, ol_unit_ref* outUnit);
    ol_result npcInteract(ol_game game, uint32_t playerId, ol_unit_ref npc, uint32_t kind, uint32_t message);
    ol_result vendorStock(ol_game game, uint32_t playerId, ol_unit_ref npc, bool gambleWindow, uint32_t maxIlvl,
                          uint32_t offers, uint32_t out[2]);
    ol_result vendorPrice(ol_game game, uint32_t playerId, uint32_t npcClass, uint32_t itemId, bool isBuy,
                          int32_t basePrice, int32_t* outPrice);
    ol_result setGold(ol_game game, uint32_t playerId, int32_t gold);
    ol_result getGold(ol_game game, uint32_t playerId, int32_t* outGold);

    /* -- saves (area 12) ----------------------------------------------------- */

    /* EV_SAVE for one player (also raised by leavePlayer). */
    ol_result saveCharacter(ol_game game, uint32_t playerId);

    /* -- inspection (driver side) ------------------------------------------- */

    ol_result unitLife(ol_game game, ol_unit_ref unit, int32_t* outLifeFixed);
    ol_result unitMana(ol_game game, ol_unit_ref unit, int32_t* outManaFixed);
    ol_result itemExists(ol_game game, uint32_t itemId, bool* outExists);
    [[nodiscard]] uint32_t pendingActions(ol_game game, ol_plugin plugin) const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}

#endif
