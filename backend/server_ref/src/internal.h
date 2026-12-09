/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref internals: the plugin host and the game model. */
#pragma once

#include <openloader/net.h>
#include <openloader/server_ref/server.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace openloader::server_ref {

/* ---- Plugins ------------------------------------------------------------- */

struct PluginRec {
    ol_plugin handle {};
    std::string id;
    std::string name;
    std::string version;
    uint32_t flags = 0;
    uint32_t loadIndex = 0;
    uint32_t state = OL_PLUGIN_STATE_LOADED;
    ol_result reason = OL_OK;
    ol_plugin_unload_fn unload = nullptr;
    void* library = nullptr;      /* dlopen handle */
    std::string path;
    uint32_t faultCount = 0;
    bool faulted = false;
    uint32_t subscriptions = 0;
    uint32_t seed = 0;            /* FNV-1a of the id: the random stream's plugin part */
    bool unloading = false;       /* unloadPlugin is running for it */
};

struct Subscription {
    uint64_t id = 0;
    uint64_t plugin = 0;
    uint32_t eventId = 0;
    int32_t priority = 0;
    uint32_t loadIndex = 0;
    uint64_t sequence = 0;
    ol_gameplay_handler handler = nullptr;
    void* userData = nullptr;
    bool removed = false;
    uint32_t running = 0;
    std::thread::id runningThread {};
};

struct CoreSub {
    uint64_t id = 0;
    uint64_t plugin = 0;
    uint32_t eventId = 0;
    int32_t priority = 0;
    uint64_t sequence = 0;
    ol_event_fn callback = nullptr;
    void* userData = nullptr;
};

/* registries.h entries. */
enum class RegKind : uint32_t { SkillFn = 1, MissileFn, Calc, State, ItemType, ItemProperty, ItemEvent };

struct Registration {
    uint64_t handle = 0;
    uint64_t plugin = 0;
    RegKind kind {};
    uint32_t fnKind = 0;          /* OL_SKILL_FN_*, OL_MISSILE_FN_*, OL_ITEM_EVENT_* */
    std::string name;
    uint32_t id = 0;
    uint32_t code = 0;            /* item types */
    void* fn = nullptr;
    void* userData = nullptr;
};

/* ---- Game model ---------------------------------------------------------- */

inline uint64_t unitKey(ol_unit_ref r) { return ((uint64_t)r.type << 32) | r.id; }

struct StateRec {
    uint32_t endFrame = 0;        /* 0 = permanent */
    uint32_t sourceSkill = 0;
    uint32_t skillLevel = 0;
    uint64_t order = 0;
};

struct StatRec {
    uint32_t statId = 0;
    uint32_t layer = 0;
    int32_t value = 0;
};

struct Unit {
    ol_unit_ref ref {};
    uint32_t classId = 0;
    uint32_t mode = 0;
    uint32_t areaId = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t life = 0;             /* fixed point */
    int32_t maxLife = 0;
    int32_t mana = 0;             /* fixed point */
    int32_t maxMana = 0;
    ol_unit_ref owner {OL_UNIT_NONE, 0};
    uint32_t level = 1;
    bool alive = true;
    /* monsters */
    uint32_t monsterFlags = 0;
    uint32_t spawnKind = 0;
    uint32_t aiId = 0;
    /* pets */
    bool pet = false;
    uint32_t petKind = 0;
    uint32_t petSkill = 0;
    uint32_t petPlayer = 0;
    uint32_t experience = 0;
    /* npcs */
    bool npc = false;
    uint32_t npcClass = 0;
    uint32_t questId = 0;
    std::map<uint32_t, std::string> dialog;
    /* players */
    std::string name;
    uint32_t playerFlags = 0;
    uint32_t partyId = OL_NO_PARTY;
    bool leader = false;
    int32_t gold = 0;
    /* all */
    std::vector<StatRec> stats;   /* insertion order = oldest first */
    std::map<uint32_t, StateRec> states;
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> skills; /* base, bonus */
    std::map<uint32_t, uint32_t> cooldownEnd;
};

struct Item {
    uint32_t id = 0;
    uint32_t classId = 0;
    uint32_t code = 0;
    uint32_t quality = 0;
    uint32_t ilvl = 1;
    uint32_t flags = 0;
    ol_unit_ref owner {OL_UNIT_NONE, 0};
    uint32_t location = OL_ITEM_LOC_GROUND;
    uint32_t bodyLoc = 0;
    uint32_t seed = 0;
    uint32_t durability = 0;
    uint32_t maxDurability = 0;
    std::vector<ol_item_property> properties;
};

struct StashSlot {
    uint32_t page = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t itemId = 0;
};

struct Stash {
    uint32_t pages = 1;
    uint32_t width = 10;
    uint32_t height = 10;
    uint32_t gold = 0;
    std::vector<StashSlot> slots;
};

struct PendingAction {
    uint64_t plugin = 0;
    uint32_t actionId = 0;
    bool spawn = false;
    std::vector<uint8_t> bytes;
};

struct Game {
    ol_game handle {};
    GameConfig config;
    uint32_t frame = 0;
    std::thread::id owner;
    std::map<uint64_t, Unit> units;
    std::vector<uint32_t> players;             /* join order */
    std::map<uint32_t, Item> items;
    std::map<std::pair<uint32_t, uint32_t>, Stash> stashes; /* (player, kind) */
    std::map<uint32_t, AreaConfig> areas;
    std::map<uint32_t, uint32_t> levelSeeds;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> relations;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> quests;
    std::map<uint64_t, uint64_t> random;       /* plugin -> stream state */
    std::vector<PendingAction> pending;
    std::vector<ChatLine> chat;
    std::vector<MarkerRecord> markers;
    std::map<uint32_t, uint32_t> hirelings;    /* player -> hireling unit id */
    std::map<uint32_t, int32_t> vendorPrices;  /* itemId -> base price */
    uint32_t nextUnitId[6] = {1, 1, 1, 1, 1, 1};
    uint32_t nextItemId = 1;
    uint64_t stateOrder = 0;
};

/* ---- Event and action tables --------------------------------------------- */

struct EventInfo {
    uint32_t id;
    uint32_t area;          /* 0 = core */
    uint32_t size;
    uint32_t outSize;       /* 0 = notify */
    uint32_t flags;         /* OL_GAMEPLAY_EVF_* */
    bool (*check)(const void* out);
};

const EventInfo* findEvent(uint32_t eventId);

struct ActionInfo {
    uint32_t id;
    uint32_t area;
    uint32_t size;
    bool hasActionIdField;  /* d2rgs-aligned spawn structs carry none */
    bool spawn;
};

const ActionInfo* findAction(uint32_t actionId);

/* The per-call context of a handler invocation (action caps). */
struct CallContext {
    uint64_t plugin = 0;
    uint32_t actions = 0;
};

/* ---- The implementation -------------------------------------------------- */

struct Server::Impl {
    explicit Impl(Server* owner, const Options& o);
    ~Impl();

    Server* server;
    Options options;

    mutable std::mutex mu;
    std::condition_variable cv;

    ol_core_api core {};
    ol_gameplay_backend backendTable {};
    uint32_t backendAreas[12] {};

    uint32_t phase = OL_PHASE_ATTACH;
    std::vector<std::unique_ptr<PluginRec>> plugins;
    std::vector<std::shared_ptr<Subscription>> subs;
    std::vector<CoreSub> coreSubs;
    std::vector<Registration> registrations;
    uint64_t sequence = 0;
    uint64_t eventSequence = 0;

    std::map<uint64_t, std::unique_ptr<Game>> games;
    std::set<uint64_t> deadGames;

    std::map<std::string, int32_t> ruleConstants;
    std::map<uint32_t, uint32_t> missileCollision;
    std::map<std::pair<std::string, std::string>, std::vector<uint8_t>> saves; /* (plugin id, character) */
    std::map<std::pair<std::string, std::string>, std::string> configStrings;
    std::map<std::pair<std::string, std::string>, int64_t> configInts;
    std::map<std::string, uint32_t> customEvents;
    std::vector<std::pair<uint64_t, std::pair<ol_task_fn, void*>>> tasks;

    struct Command {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        ol_command_desc desc {};
        std::string name;
        std::string help;
    };
    std::vector<Command> commands;

    struct Published {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        std::string name;
        uint32_t version = 0;
        const void* table = nullptr;
        uint32_t leases = 0;
        bool withdrawn = false;
        bool announced = false;   /* OL_EVENT_SERVICE_WITHDRAWN raised */
    };
    std::vector<Published> published;
    struct Lease {
        uint64_t service = 0;     /* published handle */
        uint64_t holder = 0;      /* the plugin that acquired it */
    };
    std::map<uint64_t, Lease> leases; /* lease handle -> lease */

    std::vector<Observer*> observers;
    std::vector<LogLine> logs;

    /* -- helpers -- */
    PluginRec* plugin(uint64_t handle);
    const PluginRec* plugin(uint64_t handle) const;
    bool areaEnabled(uint32_t area) const { return area == 0 || (options.areas & areaBit(area)) != 0; }
    void log(const std::string& pluginId, int32_t level, uint64_t game, const std::string& text);
    void fault(uint64_t plugin, const std::string& text);

    /* Resolve a game for a call on the current thread. */
    ol_result gameFor(ol_game game, Game** out);
    /* Plugin-facing check: self valid, area served, game on this thread. */
    ol_result access(ol_plugin self, uint32_t area, ol_game game, Game** out);

    Unit* unit(Game& g, ol_unit_ref ref);
    Unit* player(Game& g, uint32_t playerId);
    Item* item(Game& g, uint32_t itemId);

    /* Run the handler chain of one event. Returns OL_DECISION_VETO when a
     * handler vetoed (reason in *vetoReason), OL_DECISION_MODIFY when out was
     * changed, else OL_DECISION_OBSERVE. */
    int32_t dispatch(Game& g, uint32_t eventId, void* payload, void* out, uint32_t* vetoReason = nullptr);
    /* onlyPlugins non-null: deliver to those plugins' subscriptions only. */
    void raiseCore(uint32_t eventId, ol_event* payload, const std::vector<uint64_t>* onlyPlugins = nullptr);

    /* Facts, chat, markers to observers. */
    void emitFact(Game& g, uint8_t kind, ol_unit_ref unit, uint32_t key, uint16_t layer, int32_t value);
    std::vector<Observer*> observerSnapshot() const;

    /* Actions. */
    ol_result submit(ol_plugin self, Game& g, uint32_t actionId, const void* request);
    void applyPending(Game& g);
    void applyAction(Game& g, const PendingAction& a);
    ol_result validateAction(Game& g, uint32_t actionId, const void* request);

    uint32_t nextRandom(Game& g, uint64_t pluginHandle, uint32_t pluginSeed);

    /* Model changes shared by actions and the driver (raise the events). */
    void changeStat(Game& g, Unit& u, uint32_t statId, uint32_t layer, int32_t value);
    void setState(Game& g, Unit& u, uint32_t stateId, uint32_t frames, uint32_t skill, uint32_t level);
    void removeState(Game& g, Unit& u, uint32_t stateId);
    uint32_t createItem(Game& g, uint32_t code, uint32_t quality, uint32_t ilvl, uint32_t seed, ol_unit_ref owner,
                        uint32_t location, uint32_t sourceKind, uint32_t playerId, ol_unit_ref source, bool* vetoed);
    ol_result spawn(Game& g, const MonsterConfig& c, ol_unit_ref* out);
    void killUnit(Game& g, Unit& victim, ol_unit_ref killer, uint32_t skillId);
    void removePlayer(Game& g, uint32_t playerId, uint32_t reason);
    void stashChanged(Game& g, uint32_t playerId, uint32_t kind, uint32_t page, uint32_t change, uint32_t itemId);
    void enterArea(Game& g, Unit& p, uint32_t areaId, int32_t x, int32_t y);
    void addAreaInternal(Game& g, const AreaConfig& c);
    bool itemCode(uint32_t code, uint32_t* outClassId) const;
    void destroyGameInternal(Game* g, uint32_t reason);
};

/* The process-wide handle maps: table functions only get `self`. */
Server::Impl* implFromPlugin(uint64_t pluginHandle);
/* OL_ERR_STALE_HANDLE for a plugin handle that was issued and is gone,
 * OL_ERR_INVALID_ARG for one never issued. */
ol_result badSelf(uint64_t pluginHandle);
/* The plugin and table of the current call on this thread, so a failing
 * out-copy can record its detail line. */
struct AccessNote {
    uint64_t self = 0;
    uint32_t service = 0;
};
AccessNote& accessNote();
void registerPluginHandle(uint64_t handle, Server::Impl* impl);
void unregisterPluginHandle(uint64_t handle);
uint64_t newHandle();

/* The tables (areas.cpp, gameplay.cpp, core_api.cpp). */
const ol_gameplay_api* gameplayTable();
const void* areaTable(uint32_t area);
uint32_t areaTableVersion(uint32_t area);
void fillCoreTable(ol_core_api* core);
void fillBackendTable(Server::Impl* impl);

/* Per-thread detail line (ol_core_api.getLastDetail). */
ol_result setDetail(ol_plugin self, ol_result code, uint32_t serviceId, const char* text);
ol_result lastDetail(ol_plugin self, ol_detail* out);

/* The plugin whose ol_plugin_load runs on this thread (0 = none). */
void setLoadingPlugin(uint64_t handle);
uint64_t loadingPlugin();

/* The reference item catalog: OL_ITEM_CODE -> class id. */
struct CatalogEntry {
    uint32_t code;
    uint32_t classId;
    int32_t price;
};
const std::vector<CatalogEntry>& builtinCatalog();

/* Name rules. */
bool validName(const char* name, size_t maxLen, bool allowDash = true);
uint32_t fnv1a(const char* text);

/* The current handler call on this thread (for per-call action caps). */
CallContext*& currentCall();

}
