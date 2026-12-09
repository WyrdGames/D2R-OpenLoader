/* SPDX-License-Identifier: MIT
 * X6 Gameplay conformance: the shared harness. A test plugin is a slot
 * (PluginSlot<N>) whose load runs a lambda with the plugin's tables; event
 * handlers are lambdas behind one trampoline. Every check is CHECK (always
 * active, never assert). */
#ifndef OL_CONFORMANCE_GAMEPLAY_HARNESS_H
#define OL_CONFORMANCE_GAMEPLAY_HARNESS_H

#include <openloader/server_ref/server.h>

#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

namespace conformance {

inline int g_failures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            ++::conformance::g_failures;                                                           \
        }                                                                                          \
    } while (0)

template <typename A, typename B>
inline void checkEq(const A& a, const B& b, const char* ta, const char* tb, const char* file, int line) {
    if (a == b) return;
    if constexpr (std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
        std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s (%lld) != %s (%lld)\n", file, line, ta, (long long)a, tb,
                     (long long)b);
    else
        std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s != %s\n", file, line, ta, tb);
    ++g_failures;
}

#define CHECK_EQ(a, b) ::conformance::checkEq((a), (b), #a, #b, __FILE__, __LINE__)

using openloader::server_ref::Server;

/* Every table a gameplay plugin can query. */
struct Tables {
    ol_plugin self {};
    const ol_core_api* api = nullptr;
    const ol_gameplay_api* gp = nullptr;
    const ol_stats_api* stats = nullptr;
    const ol_combat_api* combat = nullptr;
    const ol_levelgen_api* levelgen = nullptr;
    const ol_items_api* items = nullptr;
    const ol_stash_api* stash = nullptr;
    const ol_monsters_api* monsters = nullptr;
    const ol_pets_api* pets = nullptr;
    const ol_world_api* world = nullptr;
    const ol_host_gameplay_api* host = nullptr;
    const ol_registries_api* reg = nullptr;
    const ol_npc_api* npc = nullptr;
    const ol_saves_api* saves = nullptr;

    template <typename T>
    ol_result query(uint32_t id, uint32_t version, const T** out) const {
        const void* t = nullptr;
        ol_result r = api->queryService(self, id, version, &t);
        *out = static_cast<const T*>(t);
        return r;
    }

    void fetchAll() {
        query(OL_SERVICE_GAMEPLAY, OL_GAMEPLAY_VERSION, &gp);
        query(OL_SERVICE_STATS, OL_STATS_VERSION, &stats);
        query(OL_SERVICE_COMBAT, OL_COMBAT_VERSION, &combat);
        query(OL_SERVICE_LEVELGEN, OL_LEVELGEN_VERSION, &levelgen);
        query(OL_SERVICE_ITEMS, OL_ITEMS_VERSION, &items);
        query(OL_SERVICE_STASH, OL_STASH_VERSION, &stash);
        query(OL_SERVICE_MONSTERS, OL_MONSTERS_VERSION, &monsters);
        query(OL_SERVICE_PETS, OL_PETS_VERSION, &pets);
        query(OL_SERVICE_WORLD_GAMEPLAY, OL_WORLD_VERSION, &world);
        query(OL_SERVICE_HOST_GAMEPLAY, OL_HOST_GAMEPLAY_VERSION, &host);
        query(OL_SERVICE_REGISTRIES, OL_REGISTRIES_VERSION, &reg);
        query(OL_SERVICE_NPC, OL_NPC_VERSION, &npc);
        query(OL_SERVICE_SAVES, OL_SAVES_VERSION, &saves);
    }

    [[nodiscard]] std::string lastDetail() const {
        ol_detail d {};
        d.structSize = sizeof(d);
        if (api->getLastDetail(self, &d) != OL_OK) return std::string();
        return std::string(d.text);
    }
};

/* A handler is any callable (event, out) -> decision. */
using HandlerFn = std::function<int32_t(const ol_gameplay_event*, void*)>;

inline int32_t OL_CALL trampoline(void* userData, const ol_gameplay_event* event, void* out) noexcept {
    return (*static_cast<HandlerFn*>(userData))(event, out);
}

/* Owns the handler callables so their addresses stay stable. */
struct Handlers {
    std::deque<HandlerFn> fns;
    ol_result subscribe(const Tables& t, uint32_t eventId, int32_t priority, HandlerFn fn,
                        ol_gameplay_sub* out = nullptr) {
        fns.push_back(std::move(fn));
        ol_gameplay_sub sub {};
        ol_result r = t.gp->subscribe(t.self, eventId, priority, trampoline, &fns.back(), &sub);
        if (out != nullptr) *out = sub;
        return r;
    }
};

using LoadFn = std::function<ol_result(Tables&)>;

/* A test plugin. Each N is one plugin (one manifest, one Tables). */
template <int N>
struct PluginSlot {
    static inline std::string id;
    static inline ol_plugin_manifest manifest {};
    static inline Tables tables;
    static inline LoadFn onLoad;
    static inline std::function<void()> onUnload;
    static inline int unloads = 0;

    static const ol_plugin_manifest* OL_CALL query() noexcept { return &manifest; }
    static ol_result OL_CALL load(const ol_load_params* p) noexcept {
        tables = Tables();
        tables.self = p->self;
        tables.api = p->api;
        tables.fetchAll();
        return onLoad ? onLoad(tables) : OL_OK;
    }
    static void OL_CALL unload(ol_plugin) noexcept {
        ++unloads;
        if (onUnload) onUnload();
    }

    static ol_result install(Server& server, const char* pluginId, LoadFn fn, int32_t priority = 0,
                             uint64_t requiredCaps = 0, ol_plugin* out = nullptr) {
        id = pluginId;
        manifest = ol_plugin_manifest {};
        manifest.structSize = sizeof(manifest);
        manifest.apiVersion = OL_API_VERSION;
        manifest.id = id.c_str();
        manifest.version = "1.0.0";
        manifest.priority = priority;
        manifest.requiredCaps = requiredCaps;
        onLoad = std::move(fn);
        onUnload = nullptr;
        unloads = 0;
        return server.loadPlugin(query, load, unload, out);
    }
};

/* A game with one player in area 1, ready to drive. */
struct World {
    Server server;
    ol_game game {};
    uint32_t player = 0;

    explicit World(const openloader::server_ref::Options& o = openloader::server_ref::Options()) : server(o) {}

    void start(const char* playerName = "alice") {
        openloader::server_ref::GameConfig gc;
        gc.name = "conformance";
        gc.mapSeed = 77;
        CHECK_EQ(server.createGame(gc, &game), OL_OK);
        openloader::server_ref::PlayerConfig pc;
        pc.name = playerName;
        CHECK_EQ(server.joinPlayer(game, pc, &player), OL_OK);
    }
    [[nodiscard]] ol_unit_ref playerRef() const { return ol_unit_ref {OL_UNIT_PLAYER, player}; }
};

struct Case {
    const char* name;
    void (*fn)();
};

inline int runCases(const Case* cases, size_t count, int argc, char** argv) {
    int ran = 0;
    for (size_t i = 0; i < count; ++i) {
        if (argc > 1 && std::strcmp(argv[1], cases[i].name) != 0) continue;
        int before = g_failures;
        cases[i].fn();
        ++ran;
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", cases[i].name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "no test case named %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    return g_failures == 0 ? 0 : 1;
}

} // namespace conformance

#endif
