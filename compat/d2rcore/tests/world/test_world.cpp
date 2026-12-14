/*
 * test_world.cpp — Synthetic test vectors for group 13 (world, 18 exports).
 *
 * All 59 vectors from docs/specs/d2rcore-compat/world.md §10.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include "stash_state.hpp"

#include <algorithm>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

/* ── Declaration for the registration function ───────────────────────── */

extern "C" void ol_cr_register_world(ol_cr_export_table_t* exports,
                                     const ol_cr_bindings_t* bindings);

/* ── Synthetic fakegame structures ───────────────────────────────────── */

extern "C" const ol_cr_required_binding_t ol_cr_world_required[];

namespace {

/* Distinct field offsets.  We lay out all game objects in flat byte arrays.
   Each "field" is at a known byte offset. */

/* Level object layout: */
constexpr intptr_t OFF_LEVEL_SEED     = 0;   // uint64_t
constexpr intptr_t OFF_LEVEL_OUTDOOR  = 8;   // void*
constexpr intptr_t OFF_LEVEL_SIZE_X   = 16;  // int32_t
constexpr intptr_t OFF_LEVEL_SIZE_Y   = 20;  // int32_t
constexpr intptr_t OFF_LEVEL_GEN      = 24;  // void*
constexpr intptr_t OFF_LEVEL_ID       = 32;  // int32_t
constexpr intptr_t LEVEL_SIZE         = 40;

/* Outdoor layout: */
constexpr intptr_t OFF_OUTDOOR_WIDTH  = 0;   // int32_t
constexpr intptr_t OFF_OUTDOOR_HEIGHT = 4;   // int32_t
constexpr intptr_t OFF_OUTDOOR_MAIN   = 8;   // void*
constexpr intptr_t OFF_OUTDOOR_MARK   = 16;  // void*
constexpr intptr_t OUTDOOR_SIZE       = 24;
constexpr int OUTDOOR_FILL            = 0xA5;

/* Grid: a simple 2D array wrapper.  We simulate it via callbacks. */
/* For simplicity the grid is modelled as a flat array accessed by fake functions. */

constexpr int MAX_GRID_W = 16;
constexpr int MAX_GRID_H = 16;

struct FakeGrid {
    uint32_t cells[MAX_GRID_H][MAX_GRID_W];
};

/* Unit object layout: */
constexpr intptr_t OFF_UNIT_ID           = 0;   // uint32_t
constexpr intptr_t OFF_UNIT_DATA         = 8;   // void*
constexpr intptr_t OFF_UNIT_INSTANCE_KEY = 16;  // void*
constexpr intptr_t OFF_UNIT_WARP_DEST    = 24;  // uint16_t
constexpr intptr_t OFF_UNIT_WARP_X       = 26;  // uint16_t
constexpr intptr_t OFF_UNIT_WARP_Y       = 28;  // uint16_t
constexpr intptr_t OFF_UNIT_PORTAL_FLAG  = 30;  // uint8_t
constexpr intptr_t UNIT_SIZE             = 32;

/* Object data layout: */
constexpr intptr_t OFF_ODATA_ITYPE       = 0;  // uint8_t
constexpr intptr_t OFF_ODATA_ITYPE_HIGH  = 1;  // uint8_t
constexpr intptr_t OFF_ODATA_PORTAL_ST   = 2;  // uint8_t
constexpr intptr_t ODATA_SIZE            = 4;

/* Player data layout: */
constexpr intptr_t OFF_PDATA_NAME        = 4;  // inline chars

/* Game object layout: */
constexpr intptr_t OFF_GAME_REGIONS      = 0;   // void*
constexpr intptr_t OFF_GAME_VERSION      = 8;   // int32_t
constexpr intptr_t OFF_GAME_SU_SPAWNED   = 16;  // uint8_t[16], inline
constexpr intptr_t SU_SPAWNED_SIZE       = 16;
constexpr intptr_t GAME_SIZE             = 32;

/* Data tables layout: */
constexpr intptr_t OFF_DT_SU_COUNT       = 0;   // int32_t

/* Level record layout: */
constexpr intptr_t OFF_LREC_ACT          = 1;   // uint8_t

/* Level links layout: */
constexpr intptr_t OFF_LLINKS_TARGET     = 0;   // int32_t[8]

/* Fake constants: each is a unique bit or small number. */
constexpr intptr_t CONST_ACT_COUNT                = 4;
constexpr intptr_t CONST_SEED_MULT                = 3;
constexpr intptr_t CONST_OUTDOOR_MIN_SIZE         = 7;
constexpr intptr_t CONST_OUTDOOR_CELL_SHIFT       = 2;
constexpr intptr_t CONST_GRID_OP_OR               = 99;
constexpr intptr_t CONST_GRID_BLOCKED_MASK        = 0x0001;
constexpr intptr_t CONST_GRID_PRESET_ANCHOR       = 0x0002;
constexpr intptr_t CONST_GRID_SHRINE_TAKEN        = 0x0004;
constexpr intptr_t CONST_MARK_SHRINE0             = 0x0100;
constexpr intptr_t CONST_MARK_SHRINE1             = 0x0200;
constexpr intptr_t CONST_MARK_SHRINE2             = 0x0400;
constexpr intptr_t CONST_MARK_SHRINE3             = 0x0800;
constexpr intptr_t CONST_GRID_WAYPOINT_GROUND     = 0x0010;
constexpr intptr_t CONST_GRID_WAYPOINT_TAKEN      = 0x0020;
constexpr intptr_t CONST_MARK_WAYPOINT            = 0x1000;
constexpr intptr_t CONST_MARK_WAYPOINT_LINKED     = 0x2000;
constexpr intptr_t CONST_MARK_EXIT_LINK_BASE      = 8;
constexpr intptr_t CONST_MARK_EXIT_LINK_DEFAULT   = 0x4000;
constexpr intptr_t CONST_LEVEL_SPECIAL_WP         = 42;
constexpr intptr_t CONST_LEVEL_SPECIAL_WP_LINK    = 43;
constexpr intptr_t CONST_EXIT_LINK_COUNT          = 8;
constexpr intptr_t CONST_PRESET_ANYWHERE_FLAGS    = 0x8000;
constexpr intptr_t CONST_UNIT_KIND_PLAYER         = 0;
constexpr intptr_t CONST_UNIT_KIND_OBJECT         = 1;
constexpr intptr_t CONST_PORTAL_STATE_MASK        = 1;
constexpr intptr_t CONST_STATE_PORTAL_FLAG        = 55;
constexpr intptr_t CONST_STAT_PORTAL_FLAG         = 66;
constexpr intptr_t CONST_STATE_SHARED_STASH  = 77;
constexpr intptr_t CONST_DROP_EXTRA_COLL_MASK     = 0x00FF;

/* ── Global test state ───────────────────────────────────────────────── */

std::vector<std::string> g_log_lines;
bool g_mod_debug_disabled = false;
std::vector<void*> g_on_game_created;
std::vector<void*> g_on_regions_releasing;
std::vector<void*> g_herald_forget_game;

void* g_level_record_ret = nullptr;
void* g_data_tables_ret = nullptr;
bool g_build_regions_called = false;
// Guards the 1156 fakes, which V-1156-4 calls from several threads.
std::mutex g_regions_mu;
// What the 1156 callbacks saw in the game object when they ran.
std::vector<void*> g_build_saw_regions;
std::vector<uint8_t> g_build_saw_bitset0;
std::vector<bool> g_created_saw_cleared;
bool g_free_regions_called = false;
uint32_t g_free_regions_a1 = 0;
void* g_free_regions_regions = nullptr;

/* Grid helper globals: the test sets up two FakeGrid objects. */
FakeGrid g_main_grid{};
FakeGrid g_mark_grid{};
const void* g_main_grid_addr = nullptr;
const void* g_mark_grid_addr = nullptr;
int g_stray_grid_calls = 0;

/* Outdoor test/place preset */
struct PresetTestCall {
    uint8_t ctx; int32_t x; int32_t y; int32_t presetId; int32_t a5; int32_t a6;
};
std::vector<PresetTestCall> g_preset_test_calls;
struct PresetPlaceCall {
    uint8_t ctx; int32_t x; int32_t y; int32_t presetId; int32_t a4; uint8_t flag;
};
std::vector<PresetPlaceCall> g_preset_place_calls;

using PresetTestFn = int(*)(int32_t x, int32_t y, int32_t presetId, int32_t a5, int32_t a6);
PresetTestFn g_preset_test_fn = nullptr;

/* Level links: */
int32_t g_level_links[8] = {};
void* g_links_ret = nullptr;
uint32_t g_links_ctx_arg = 0;

/* get_level_preset_record */
bool g_preset_record_called = false;

/* Client/server unit finds */
struct FakeUnitEntry {
    int32_t kind; uint32_t id; void* unit;
};
std::vector<FakeUnitEntry> g_server_units;
std::vector<FakeUnitEntry> g_client_units;

/* Portal owner */
int32_t g_portal_owner_id = 0;
void* g_player_data_ret = nullptr;

/* unit_has_state */
struct HasStateEntry { void* unit; int32_t state; int result; };
std::vector<HasStateEntry> g_has_state;

/* get_state_stat_list */
void* g_state_stat_list_ret = nullptr;
int32_t g_stat_in_list_ret = 0;

/* send_to_client */
std::vector<uint8_t> g_sent_message;
bool g_send_called = false;

/* set_portal_owner_name */
struct PortalNameCall { void* unit; std::string name; };
std::vector<PortalNameCall> g_portal_name_calls;

/* client_link_portal_owner */
struct LinkCall { uint32_t owner; uint32_t portal; uint32_t twin; };
std::vector<LinkCall> g_link_calls;

/* collision_at */
int g_collision_ret = 0;
struct CollisionCall { int32_t x; int32_t y; uint32_t mask; };
std::vector<CollisionCall> g_collision_calls;

/* find_free_spot_near */
struct FreeSpotResult { void* ret; int32_t newX; int32_t newY; };
FreeSpotResult g_free_spot_result = {};
struct FreeSpotCall { int32_t a; int32_t b; uint32_t mask; uint16_t flagsB; int32_t c; int32_t d; int32_t e; };
std::vector<FreeSpotCall> g_free_spot_calls;

/* translated_unit_paths / debug_disabled */
int32_t g_translated_paths = 0;
int32_t g_debug_disabled = 0;

/* orig_ function tracking */
struct OrigAllocCall { void* act; void* room; void* a3; void* a4; uint32_t a5; uint32_t flags; };
std::vector<OrigAllocCall> g_orig_alloc_calls;
void* g_orig_alloc_ret = nullptr;

bool g_orig_populate_called = false;
struct OrigPopCall { void* game; void* room; };
std::vector<OrigPopCall> g_orig_pop_calls;

bool g_orig_gen_called = false;
struct OrigGenCall { void* a1; void* level; };
std::vector<OrigGenCall> g_orig_gen_calls;

struct OrigFindDropCall { void* ctx; void* out; const void* hint; int32_t a4; uint16_t fA; uint16_t fB; int32_t a7; };
std::vector<OrigFindDropCall> g_orig_find_drop_calls;
void* g_orig_find_drop_ret = nullptr;

struct OrigCloneCall { void* a1; void* out; void* a3; void* a4; void* source; uint8_t a6; };
std::vector<OrigCloneCall> g_orig_clone_calls;
void* g_orig_clone_ret = nullptr;

struct OrigReinstCall { void* a1; void* out; void* source; void* a4; void* a5; };
std::vector<OrigReinstCall> g_orig_reinst_calls;
void* g_orig_reinst_ret = nullptr;

/* reload room_flags */
uint32_t g_room_flags_ret_offset = 0;
bool g_suppress_population = false;

/* OutdoorFatal catching via longjmp */
std::jmp_buf g_fatal_jmp;
bool g_expect_fatal = false;
std::string g_fatal_text;

/* ── Fake function implementations ───────────────────────────────────── */

void fake_core_log_error(const char* text) {
    {
        std::lock_guard<std::mutex> lock(g_regions_mu);
        g_log_lines.emplace_back(text);
        g_fatal_text = text;
    }
    if (g_expect_fatal) std::longjmp(g_fatal_jmp, 1);
}

bool fake_mod_disabled_debug() { return g_mod_debug_disabled; }


void fake_on_game_created(void* game) {
    std::lock_guard<std::mutex> lock(g_regions_mu);
    g_on_game_created.push_back(game);
    const uint8_t* bitset = static_cast<uint8_t*>(game) + OFF_GAME_SU_SPAWNED;
    g_created_saw_cleared.push_back(std::all_of(bitset, bitset + 9, [](uint8_t v) { return v == 0; }));
}
void fake_on_regions_releasing(void* r) { g_on_regions_releasing.push_back(r); }
void fake_herald_forget_game(void* r) { g_herald_forget_game.push_back(r); }

void* fake_get_level_record(uint64_t, int32_t) { return g_level_record_ret; }
int32_t g_data_tables_version = -1;
void* fake_get_data_tables(int32_t version) {
    g_data_tables_version = version;
    return g_data_tables_ret;
}

void fake_build_monster_regions(void* game) {
    std::lock_guard<std::mutex> lock(g_regions_mu);
    g_build_regions_called = true;
    void* regions;
    std::memcpy(&regions, static_cast<uint8_t*>(game) + OFF_GAME_REGIONS, sizeof(void*));
    g_build_saw_regions.push_back(regions);
    g_build_saw_bitset0.push_back(static_cast<uint8_t*>(game)[OFF_GAME_SU_SPAWNED]);
}

void fake_free_monster_regions(uint32_t a1, void* r) {
    g_free_regions_called = true;
    g_free_regions_a1 = a1;
    g_free_regions_regions = r;
}

FakeGrid* grid_at(const void* addr) {
    if (addr == g_main_grid_addr) return &g_main_grid;
    if (addr == g_mark_grid_addr) return &g_mark_grid;
    ++g_stray_grid_calls;
    return nullptr;
}

uint32_t fake_grid_get(void* grid, int32_t x, int32_t y) {
    FakeGrid* fg = grid_at(grid);
    if (!fg) return 0;
    if (x < 0 || y < 0 || x >= MAX_GRID_W || y >= MAX_GRID_H) return 0;
    return fg->cells[y][x];
}

void fake_grid_alter(void* grid, int32_t x, int32_t y, uint32_t bits, int32_t) {
    FakeGrid* fg = grid_at(grid);
    if (!fg) return;
    if (x < 0 || y < 0 || x >= MAX_GRID_W || y >= MAX_GRID_H) return;
    fg->cells[y][x] |= bits;
}

void* fake_get_level_links(uint32_t ctx, void*, int32_t) {
    g_links_ctx_arg = ctx;
    return g_links_ret;
}

void* fake_get_level_preset_record(uint8_t, int32_t) {
    g_preset_record_called = true;
    return nullptr;
}

int fake_outdoor_test_preset(uint8_t ctx, void*, int32_t x, int32_t y,
                             int32_t presetId, int32_t a5, int32_t a6) {
    g_preset_test_calls.push_back({ctx, x, y, presetId, a5, a6});
    if (g_preset_test_fn) return g_preset_test_fn(x, y, presetId, a5, a6);
    return 0;
}

void fake_outdoor_place_preset(uint8_t ctx, void*, int32_t x, int32_t y,
                               int32_t presetId, int32_t a4, uint8_t flag) {
    g_preset_place_calls.push_back({ctx, x, y, presetId, a4, flag});
}

void* fake_server_find_unit(void*, int32_t kind, uint32_t id) {
    for (auto& e : g_server_units)
        if (e.kind == kind && e.id == id) return e.unit;
    return nullptr;
}

void* fake_client_find_unit(uint32_t id, int32_t kind) {
    for (auto& e : g_client_units)
        if (e.kind == kind && e.id == id) return e.unit;
    return nullptr;
}

int32_t fake_portal_owner_id(void*) { return g_portal_owner_id; }
void* fake_get_player_data(void*) { return g_player_data_ret; }

int fake_unit_has_state(void* unit, int32_t state) {
    for (auto& e : g_has_state)
        if (e.unit == unit && e.state == state) return e.result;
    return 0;
}

void* fake_get_state_stat_list(void*, int32_t) { return g_state_stat_list_ret; }
int32_t g_stat_in_list_version = -1;
int32_t fake_get_stat_in_list(uint8_t version, void*, uint32_t, uint32_t) {
    g_stat_in_list_version = version;
    return g_stat_in_list_ret;
}

void fake_send_to_client(void*, const void* data, int32_t len) {
    g_send_called = true;
    auto* p = static_cast<const uint8_t*>(data);
    g_sent_message.assign(p, p + len);
}

void fake_set_portal_owner_name(void* unit, const void* name) {
    g_portal_name_calls.push_back({unit, std::string(static_cast<const char*>(name))});
}

void fake_client_link_portal_owner(uint32_t owner, uint32_t portal, uint32_t twin) {
    g_link_calls.push_back({owner, portal, twin});
}

int fake_collision_at(void*, int32_t x, int32_t y, uint32_t mask) {
    g_collision_calls.push_back({x, y, mask});
    return g_collision_ret;
}

void* fake_find_free_spot_near(void* /*ctx*/, void* point, int32_t a, int32_t b,
                               uint32_t mask, uint16_t flagsB, int32_t c,
                               int32_t d, int32_t e) {
    g_free_spot_calls.push_back({a, b, mask, flagsB, c, d, e});
    if (g_free_spot_result.ret) {
        auto* p = static_cast<int32_t*>(point);
        p[0] = g_free_spot_result.newX;
        p[1] = g_free_spot_result.newY;
    }
    return g_free_spot_result.ret;
}

void* fake_orig_AllocateActiveRoom(void* act, void* room, void* a3, void* a4,
                                   uint32_t a5, uint32_t flags) {
    g_orig_alloc_calls.push_back({act, room, a3, a4, a5, flags});
    return g_orig_alloc_ret;
}

void fake_orig_PopulateRoomSpecialMonsters(void* game, void* room) {
    g_orig_populate_called = true;
    g_orig_pop_calls.push_back({game, room});
}

void fake_orig_GenerateOutdoorLevel(void* a1, void* level) {
    g_orig_gen_called = true;
    g_orig_gen_calls.push_back({a1, level});
}

void* fake_orig_FindGroundDropPosition(void* ctx, void* out, const void* hint,
                                       int32_t a4, uint16_t fA, uint16_t fB,
                                       int32_t a7) {
    g_orig_find_drop_calls.push_back({ctx, out, hint, a4, fA, fB, a7});
    return g_orig_find_drop_ret;
}

void* fake_orig_CreateUnitClone(void* a1, void* out, void* a3, void* a4,
                                void* source, uint8_t a6) {
    g_orig_clone_calls.push_back({a1, out, a3, a4, source, a6});
    return g_orig_clone_ret;
}

void* fake_orig_ReinstanceUnit(void* a1, void* out, void* source,
                               void* a4, void* a5) {
    g_orig_reinst_calls.push_back({a1, out, source, a4, a5});
    return g_orig_reinst_ret;
}

uint32_t fake_room_flags(void*, void*, uint32_t flags) {
    return flags + g_room_flags_ret_offset;
}

bool fake_suppress_population(void*, void*) {
    return g_suppress_population;
}

/* ── Reset all test state ────────────────────────────────────────────── */

void reset_state() {
    g_log_lines.clear();
    g_mod_debug_disabled = false;
    ol::cr::stash::reset_for_tests();
    g_on_game_created.clear();
    g_on_regions_releasing.clear();
    g_herald_forget_game.clear();
    g_level_record_ret = nullptr;
    g_data_tables_ret = nullptr;
    g_build_regions_called = false;
    g_build_saw_regions.clear();
    g_build_saw_bitset0.clear();
    g_created_saw_cleared.clear();
    g_free_regions_called = false;
    g_free_regions_a1 = 0;
    g_free_regions_regions = nullptr;
    std::memset(&g_main_grid, 0, sizeof(g_main_grid));
    std::memset(&g_mark_grid, 0, sizeof(g_mark_grid));
    g_stray_grid_calls = 0;
    g_preset_test_calls.clear();
    g_preset_place_calls.clear();
    g_preset_test_fn = nullptr;
    std::memset(g_level_links, 0, sizeof(g_level_links));
    g_links_ret = nullptr;
    g_links_ctx_arg = 0;
    g_preset_record_called = false;
    g_server_units.clear();
    g_client_units.clear();
    g_portal_owner_id = 0;
    g_player_data_ret = nullptr;
    g_has_state.clear();
    g_state_stat_list_ret = nullptr;
    g_stat_in_list_ret = 0;
    g_stat_in_list_version = -1;
    g_data_tables_version = -1;
    g_sent_message.clear();
    g_send_called = false;
    g_portal_name_calls.clear();
    g_link_calls.clear();
    g_collision_calls.clear();
    g_collision_ret = 0;
    g_free_spot_calls.clear();
    g_free_spot_result = {};
    g_translated_paths = 0;
    g_debug_disabled = 0;
    g_orig_alloc_calls.clear();
    g_orig_alloc_ret = nullptr;
    g_orig_populate_called = false;
    g_orig_pop_calls.clear();
    g_orig_gen_called = false;
    g_orig_gen_calls.clear();
    g_orig_find_drop_calls.clear();
    g_orig_find_drop_ret = nullptr;
    g_orig_clone_calls.clear();
    g_orig_clone_ret = nullptr;
    g_orig_reinst_calls.clear();
    g_orig_reinst_ret = nullptr;
    g_room_flags_ret_offset = 0;
    g_suppress_population = false;
    g_expect_fatal = false;
    g_fatal_text.clear();
}

/* ── Build test bindings and register ────────────────────────────────── */

ol::cr::Bindings make_bindings(bool bind_superunique_spawned = true, const char* leave_unbound = nullptr) {
    ol::cr::Bindings b;
    auto field = [&](const char* name, intptr_t offset) {
        if (!leave_unbound || std::strcmp(name, leave_unbound) != 0) b.set_field(name, offset);
    };
    auto constant = [&](const char* name, intptr_t value) {
        if (!leave_unbound || std::strcmp(name, leave_unbound) != 0) b.set_const(name, value);
    };

    /* Functions (originals) */
    b.set_fn("game.fn.orig_AllocateActiveRoom", reinterpret_cast<void(*)(void)>(&fake_orig_AllocateActiveRoom));
    b.set_fn("game.fn.orig_PopulateRoomSpecialMonsters", reinterpret_cast<void(*)(void)>(&fake_orig_PopulateRoomSpecialMonsters));
    b.set_fn("game.fn.orig_GenerateOutdoorLevel", reinterpret_cast<void(*)(void)>(&fake_orig_GenerateOutdoorLevel));
    b.set_fn("game.fn.orig_FindGroundDropPosition", reinterpret_cast<void(*)(void)>(&fake_orig_FindGroundDropPosition));
    b.set_fn("game.fn.orig_CreateUnitClone", reinterpret_cast<void(*)(void)>(&fake_orig_CreateUnitClone));
    b.set_fn("game.fn.orig_ReinstanceUnit", reinterpret_cast<void(*)(void)>(&fake_orig_ReinstanceUnit));

    /* Game functions */
    b.set_fn("game.fn.get_level_record", reinterpret_cast<void(*)(void)>(&fake_get_level_record));
    b.set_fn("game.fn.get_data_tables", reinterpret_cast<void(*)(void)>(&fake_get_data_tables));
    b.set_fn("game.fn.build_monster_regions", reinterpret_cast<void(*)(void)>(&fake_build_monster_regions));
    b.set_fn("game.fn.free_monster_regions", reinterpret_cast<void(*)(void)>(&fake_free_monster_regions));
    b.set_fn("game.fn.outdoor_grid_get", reinterpret_cast<void(*)(void)>(&fake_grid_get));
    b.set_fn("game.fn.outdoor_grid_alter", reinterpret_cast<void(*)(void)>(&fake_grid_alter));
    b.set_fn("game.fn.get_level_links", reinterpret_cast<void(*)(void)>(&fake_get_level_links));
    b.set_fn("game.fn.get_level_preset_record", reinterpret_cast<void(*)(void)>(&fake_get_level_preset_record));
    b.set_fn("game.fn.outdoor_test_preset", reinterpret_cast<void(*)(void)>(&fake_outdoor_test_preset));
    b.set_fn("game.fn.outdoor_place_preset", reinterpret_cast<void(*)(void)>(&fake_outdoor_place_preset));
    b.set_fn("game.fn.server_find_unit", reinterpret_cast<void(*)(void)>(&fake_server_find_unit));
    b.set_fn("game.fn.client_find_unit", reinterpret_cast<void(*)(void)>(&fake_client_find_unit));
    b.set_fn("game.fn.portal_owner_id", reinterpret_cast<void(*)(void)>(&fake_portal_owner_id));
    b.set_fn("game.fn.get_player_data", reinterpret_cast<void(*)(void)>(&fake_get_player_data));
    b.set_fn("game.fn.unit_has_state", reinterpret_cast<void(*)(void)>(&fake_unit_has_state));
    b.set_fn("game.fn.get_state_stat_list", reinterpret_cast<void(*)(void)>(&fake_get_state_stat_list));
    b.set_fn("game.fn.get_stat_in_list", reinterpret_cast<void(*)(void)>(&fake_get_stat_in_list));
    b.set_fn("game.fn.send_to_client", reinterpret_cast<void(*)(void)>(&fake_send_to_client));
    b.set_fn("game.fn.set_portal_owner_name", reinterpret_cast<void(*)(void)>(&fake_set_portal_owner_name));
    b.set_fn("game.fn.client_link_portal_owner", reinterpret_cast<void(*)(void)>(&fake_client_link_portal_owner));
    b.set_fn("game.fn.collision_at", reinterpret_cast<void(*)(void)>(&fake_collision_at));
    b.set_fn("game.fn.find_free_spot_near", reinterpret_cast<void(*)(void)>(&fake_find_free_spot_near));

    /* Fields */
    field("game.field.level_record.act", OFF_LREC_ACT);
    field("game.field.game.monster_regions", OFF_GAME_REGIONS);
    if (bind_superunique_spawned) field("game.field.game.superunique_spawned", OFF_GAME_SU_SPAWNED);
    field("game.field.game.game_version", OFF_GAME_VERSION);
    field("game.field.data_tables.superunique_count", OFF_DT_SU_COUNT);
    field("game.field.level.seed", OFF_LEVEL_SEED);
    field("game.field.level.outdoor", OFF_LEVEL_OUTDOOR);
    field("game.field.level.size_x", OFF_LEVEL_SIZE_X);
    field("game.field.level.size_y", OFF_LEVEL_SIZE_Y);
    field("game.field.level.generator", OFF_LEVEL_GEN);
    field("game.field.level.id", OFF_LEVEL_ID);
    field("game.field.outdoor.width_cells", OFF_OUTDOOR_WIDTH);
    field("game.field.outdoor.height_cells", OFF_OUTDOOR_HEIGHT);
    field("game.field.outdoor.main_grid", OFF_OUTDOOR_MAIN);
    field("game.field.outdoor.mark_grid", OFF_OUTDOOR_MARK);
    field("game.field.unit.id", OFF_UNIT_ID);
    field("game.field.unit.data", OFF_UNIT_DATA);
    field("game.field.unit.instance_key", OFF_UNIT_INSTANCE_KEY);
    field("game.field.unit.warp_dest_level", OFF_UNIT_WARP_DEST);
    field("game.field.unit.warp_target_x", OFF_UNIT_WARP_X);
    field("game.field.unit.warp_target_y", OFF_UNIT_WARP_Y);
    field("game.field.unit.portal_flag", OFF_UNIT_PORTAL_FLAG);
    field("game.field.object_data.interact_type", OFF_ODATA_ITYPE);
    field("game.field.object_data.interact_type_high", OFF_ODATA_ITYPE_HIGH);
    field("game.field.object_data.portal_state", OFF_ODATA_PORTAL_ST);
    field("game.field.player_data.name", OFF_PDATA_NAME);
    field("game.field.drlg_room.level", 0);
    field("game.field.level_links.target", OFF_LLINKS_TARGET);

    /* Constants */
    constant("game.const.act_count", CONST_ACT_COUNT);
    constant("game.const.seed_multiplier", CONST_SEED_MULT);
    constant("game.const.outdoor_min_level_size", CONST_OUTDOOR_MIN_SIZE);
    constant("game.const.outdoor_cell_shift", CONST_OUTDOOR_CELL_SHIFT);
    constant("game.const.grid_op_or", CONST_GRID_OP_OR);
    constant("game.const.grid_blocked_mask", CONST_GRID_BLOCKED_MASK);
    constant("game.const.grid_preset_anchor", CONST_GRID_PRESET_ANCHOR);
    constant("game.const.grid_shrine_taken", CONST_GRID_SHRINE_TAKEN);
    constant("game.const.mark_shrine_0", CONST_MARK_SHRINE0);
    constant("game.const.mark_shrine_1", CONST_MARK_SHRINE1);
    constant("game.const.mark_shrine_2", CONST_MARK_SHRINE2);
    constant("game.const.mark_shrine_3", CONST_MARK_SHRINE3);
    constant("game.const.grid_waypoint_ground", CONST_GRID_WAYPOINT_GROUND);
    constant("game.const.grid_waypoint_taken", CONST_GRID_WAYPOINT_TAKEN);
    constant("game.const.mark_waypoint", CONST_MARK_WAYPOINT);
    constant("game.const.mark_waypoint_linked", CONST_MARK_WAYPOINT_LINKED);
    constant("game.const.mark_exit_link_base", CONST_MARK_EXIT_LINK_BASE);
    constant("game.const.mark_exit_link_default", CONST_MARK_EXIT_LINK_DEFAULT);
    constant("game.const.level_special_waypoint", CONST_LEVEL_SPECIAL_WP);
    constant("game.const.level_special_waypoint_link", CONST_LEVEL_SPECIAL_WP_LINK);
    constant("game.const.exit_link_count", CONST_EXIT_LINK_COUNT);
    constant("game.const.preset_anywhere_flags", CONST_PRESET_ANYWHERE_FLAGS);
    constant("game.const.unit_kind_player", CONST_UNIT_KIND_PLAYER);
    constant("game.const.unit_kind_object", CONST_UNIT_KIND_OBJECT);
    constant("game.const.portal_state_mask", CONST_PORTAL_STATE_MASK);
    constant("game.const.state_portal_flag", CONST_STATE_PORTAL_FLAG);
    constant("game.const.stat_portal_flag", CONST_STAT_PORTAL_FLAG);
    constant("game.const.state_shared_stash", CONST_STATE_SHARED_STASH);
    constant("game.const.drop_extra_collision_mask", CONST_DROP_EXTRA_COLL_MASK);

    /* Variables */
    b.set_var("game.var.translated_unit_paths", &g_translated_paths);
    b.set_var("game.var.debug_disabled", &g_debug_disabled);

    /* Core interfaces */
    b.set_fn("core.log.error", reinterpret_cast<void(*)(void)>(&fake_core_log_error));
    b.set_fn("core.debug.mod_disabled_debug", reinterpret_cast<void(*)(void)>(&fake_mod_disabled_debug));
    b.set_fn("core.reload.on_game_created", reinterpret_cast<void(*)(void)>(&fake_on_game_created));
    b.set_fn("core.reload.on_regions_releasing", reinterpret_cast<void(*)(void)>(&fake_on_regions_releasing));
    b.set_fn("core.reload.room_flags", reinterpret_cast<void(*)(void)>(&fake_room_flags));
    b.set_fn("core.reload.suppress_room_population", reinterpret_cast<void(*)(void)>(&fake_suppress_population));
    b.set_fn("core.herald.forget_game", reinterpret_cast<void(*)(void)>(&fake_herald_forget_game));

    return b;
}

/* ── Helper to set up a standard 4x4 outdoor level ──────────────────── */

struct FakeLevel {
    uint8_t data[LEVEL_SIZE];
    uint8_t outdoor_data[OUTDOOR_SIZE];

    FakeLevel() {
        std::memset(data, 0, sizeof(data));
        std::memset(outdoor_data, OUTDOOR_FILL, sizeof(outdoor_data));
        g_main_grid_addr = outdoor_data + OFF_OUTDOOR_MAIN;
        g_mark_grid_addr = outdoor_data + OFF_OUTDOOR_MARK;
        set_outdoor(4, 4);
        set_seed(1, 0);
    }

    void* ptr() { return data; }

    void set_seed(uint32_t lo, uint32_t hi) {
        uint64_t s = (static_cast<uint64_t>(hi) << 32) | lo;
        std::memcpy(data + OFF_LEVEL_SEED, &s, 8);
    }

    uint64_t get_seed() {
        uint64_t s;
        std::memcpy(&s, data + OFF_LEVEL_SEED, 8);
        return s;
    }

    void set_outdoor(int32_t w, int32_t h) {
        void* optr = outdoor_data;
        std::memcpy(data + OFF_LEVEL_OUTDOOR, &optr, sizeof(void*));
        std::memcpy(outdoor_data + OFF_OUTDOOR_WIDTH, &w, 4);
        std::memcpy(outdoor_data + OFF_OUTDOOR_HEIGHT, &h, 4);
    }

    void set_outdoor_null() {
        void* p = nullptr;
        std::memcpy(data + OFF_LEVEL_OUTDOOR, &p, sizeof(void*));
    }

    void set_size(int32_t sx, int32_t sy) {
        std::memcpy(data + OFF_LEVEL_SIZE_X, &sx, 4);
        std::memcpy(data + OFF_LEVEL_SIZE_Y, &sy, 4);
    }

    void set_level_id(int32_t id) {
        std::memcpy(data + OFF_LEVEL_ID, &id, 4);
    }

    void set_generator(void* gen) {
        std::memcpy(data + OFF_LEVEL_GEN, &gen, sizeof(void*));
    }
};

/* Check if fatal occurred with expected text substring */
bool check_fatal(const char* expectedSubstr) {
    if (g_fatal_text.find(expectedSubstr) != std::string::npos)
        return true;
    std::fprintf(stderr, "  expected fatal containing '%s', got '%s'\n",
                 expectedSubstr, g_fatal_text.c_str());
    return false;
}

/* ── Typed export accessors from the export table ────────────────────── */

ol::cr::ExportTable g_exports;

using GetActFn = uint8_t(uint64_t, int32_t);
using InitRegionsFn = void(void*);
using FreeRegionsFn = void(uint32_t, void*);
using AllocRoomFn = void*(void*, void*, void*, void*, uint32_t, uint32_t);
using PopulateFn = void(void*, void*);
using GenOutdoorFn = void(void*, void*);
using ShrinesFn = void(void*, int32_t);
using RandPresetFn = uint32_t(uint8_t, void*, int32_t, int32_t);
using PresetGroupFn = uint32_t(uint32_t, void*, int32_t, int32_t, int32_t, int32_t);
using WaypointFn = void(uint32_t, void*);
using SetInteractFn = void(void*, uint64_t);
using HandleWarpFn = void(const uint8_t*);
using SendLinkFn = void(void*, void*, uint32_t, uint32_t, uint16_t, uint16_t, uint16_t);
using HandleLinkFn = void(const uint8_t*);
using CloneFn = void*(void*, void*, void*, void*, void*, uint8_t);
using ReinstFn = void*(void*, void*, void*, void*, void*);
using FindDropFn = void*(void*, void*, const void*, int32_t, uint16_t, uint16_t, int32_t);
using ToggleFn = bool();

/* ── Test functions ──────────────────────────────────────────────────── */

void test_V_1155_1() {
    std::fprintf(stderr, "V-1155-1\n");
    reset_state();
    auto fn = g_exports.find_by_ordinal<GetActFn>(1155);
    CR_CHECK_EQ(fn(100, 0), 0);
    CR_CHECK_EQ(fn(100, 65536), 0);
    CR_CHECK_EQ(fn(100, -1), 0);
}

void test_V_1155_2() {
    std::fprintf(stderr, "V-1155-2\n");
    reset_state();
    uint8_t rec[8];
    std::memset(rec, 0xAA, sizeof(rec));
    rec[OFF_LREC_ACT] = 2;
    g_level_record_ret = rec;
    auto fn = g_exports.find_by_ordinal<GetActFn>(1155);
    CR_CHECK_EQ(fn(100, 1), 2);
}

void test_V_1155_3() {
    std::fprintf(stderr, "V-1155-3\n");
    reset_state();
    uint8_t rec[8];
    std::memset(rec, 0xAA, sizeof(rec));
    rec[OFF_LREC_ACT] = 4;
    g_level_record_ret = rec;
    auto fn = g_exports.find_by_ordinal<GetActFn>(1155);
    CR_CHECK_EQ(fn(100, 65535), 0);
}

void test_V_1155_4() {
    std::fprintf(stderr, "V-1155-4\n");
    reset_state();
    g_level_record_ret = nullptr;
    auto fn = g_exports.find_by_ordinal<GetActFn>(1155);
    CR_CHECK_EQ(fn(100, 7), 0);
}

void test_get_act_reads_single_byte() {
    std::fprintf(stderr, "get_act_reads_single_byte\n");
    reset_state();
    auto fn = g_exports.find_by_ordinal<GetActFn>(1155);
    for (uint8_t sentinel : {uint8_t{0xFF}, uint8_t{0x5A}}) {
        uint8_t rec[8];
        std::memset(rec, sentinel, sizeof(rec));
        g_level_record_ret = rec;
        for (uint8_t act = 0; act < static_cast<uint8_t>(CONST_ACT_COUNT); ++act) {
            rec[OFF_LREC_ACT] = act;
            CR_CHECK_EQ(fn(100, 10), act);
        }
        rec[OFF_LREC_ACT] = static_cast<uint8_t>(CONST_ACT_COUNT);
        CR_CHECK_EQ(fn(100, 10), 0);
        rec[OFF_LREC_ACT] = 0xFF;
        CR_CHECK_EQ(fn(100, 10), 0);
    }
}

void test_V_1156_1() {
    std::fprintf(stderr, "V-1156-1\n");
    reset_state();
    uint8_t game[GAME_SIZE] = {};
    uint8_t* bitset = game + OFF_GAME_SU_SPAWNED;
    std::memset(bitset, 255, SU_SPAWNED_SIZE);
    const int32_t version = 0x5a5a5a5a;
    std::memcpy(game + OFF_GAME_VERSION, &version, 4);

    int32_t dt_count = 66;
    uint8_t dt[8] = {};
    std::memcpy(dt + OFF_DT_SU_COUNT, &dt_count, 4);
    g_data_tables_ret = dt;

    auto fn = g_exports.find_by_ordinal<InitRegionsFn>(1156);
    fn(game);

    void* regions;
    std::memcpy(&regions, game + OFF_GAME_REGIONS, sizeof(void*));
    CR_CHECK(regions != nullptr);
    CR_CHECK(g_build_regions_called);
    CR_CHECK_EQ(g_build_saw_regions.size(), 1u);
    CR_CHECK(g_build_saw_regions[0] == regions);
    CR_CHECK_EQ(g_build_saw_bitset0[0], 255);
    CR_CHECK_EQ(g_created_saw_cleared.size(), 1u);
    CR_CHECK(g_created_saw_cleared[0]);

    for (int i = 0; i < 9; ++i)
        CR_CHECK_EQ(bitset[i], 0);
    for (int i = 9; i < SU_SPAWNED_SIZE; ++i)
        CR_CHECK_EQ(bitset[i], 255);
    int32_t version_after = 0;
    std::memcpy(&version_after, game + OFF_GAME_VERSION, 4);
    CR_CHECK_EQ(version_after, version);
    CR_CHECK_EQ(g_data_tables_version, 0x5a);

    CR_CHECK_EQ(g_on_game_created.size(), 1u);
    CR_CHECK(g_on_game_created[0] == game);

    ::operator delete(regions);
}

void test_V_1156_2() {
    std::fprintf(stderr, "V-1156-2\n");
    reset_state();
    uint8_t game[GAME_SIZE] = {};
    uint8_t* bitset = game + OFF_GAME_SU_SPAWNED;
    std::memset(bitset, 0xAA, SU_SPAWNED_SIZE);

    int32_t dt_count = 0;
    uint8_t dt[8] = {};
    std::memcpy(dt + OFF_DT_SU_COUNT, &dt_count, 4);
    g_data_tables_ret = dt;

    auto fn = g_exports.find_by_ordinal<InitRegionsFn>(1156);
    fn(game);

    for (int i = 0; i < 16; ++i)
        CR_CHECK_EQ(bitset[i], 0xAA);

    CR_CHECK(g_build_regions_called);
    CR_CHECK_EQ(g_on_game_created.size(), 1u);

    void* regions;
    std::memcpy(&regions, game + OFF_GAME_REGIONS, sizeof(void*));
    ::operator delete(regions);
}

void test_V_1156_3() {
    std::fprintf(stderr, "V-1156-3\n");
    reset_state();
    ol::cr::Bindings b = make_bindings(false);
    ol::cr::ExportTable t;
    ol_cr_register_world(t.get(), b.get());

    uint8_t game[GAME_SIZE];
    std::memset(game, 0xAA, sizeof(game));
    std::memset(game + OFF_GAME_REGIONS, 0, sizeof(void*));
    int32_t dt_count = 66;
    uint8_t dt[8] = {};
    std::memcpy(dt + OFF_DT_SU_COUNT, &dt_count, 4);
    g_data_tables_ret = dt;

    auto fn = t.find_by_ordinal<InitRegionsFn>(1156);
    for (int call = 0; call < 2; ++call) {
        fn(game);
        void* regions;
        std::memcpy(&regions, game + OFF_GAME_REGIONS, sizeof(void*));
        CR_CHECK(regions != nullptr);
        ::operator delete(regions);
    }

    for (intptr_t i = sizeof(void*); i < GAME_SIZE; ++i)
        CR_CHECK_EQ(game[i], 0xAA);
    CR_CHECK(g_build_regions_called);
    CR_CHECK_EQ(g_on_game_created.size(), 2u);
    CR_CHECK_EQ(g_log_lines.size(), 1u);
    CR_CHECK(g_log_lines[0].find("game.field.game.superunique_spawned") != std::string::npos);

    ol::cr::Bindings b2 = make_bindings();
    ol_cr_register_world(g_exports.get(), b2.get());
}

void test_V_1156_4() {
    std::fprintf(stderr, "V-1156-4\n");
    reset_state();
    ol::cr::Bindings b = make_bindings(false);
    ol::cr::ExportTable t;
    ol_cr_register_world(t.get(), b.get());

    int32_t dt_count = 66;
    uint8_t dt[8] = {};
    std::memcpy(dt + OFF_DT_SU_COUNT, &dt_count, 4);
    g_data_tables_ret = dt;

    constexpr int kThreads = 8;
    uint8_t games[kThreads][GAME_SIZE];
    auto fn = t.find_by_ordinal<InitRegionsFn>(1156);
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        std::memset(games[i], 0xAA, GAME_SIZE);
        threads.emplace_back([&, i] { fn(games[i]); });
    }
    for (auto& th : threads) th.join();

    CR_CHECK_EQ(g_on_game_created.size(), static_cast<size_t>(kThreads));
    CR_CHECK_EQ(g_log_lines.size(), 1u);
    for (int i = 0; i < kThreads; ++i) {
        for (intptr_t j = sizeof(void*); j < GAME_SIZE; ++j)
            CR_CHECK_EQ(games[i][j], 0xAA);
        void* regions;
        std::memcpy(&regions, games[i] + OFF_GAME_REGIONS, sizeof(void*));
        CR_CHECK(regions != nullptr);
        ::operator delete(regions);
    }

    ol::cr::Bindings b2 = make_bindings();
    ol_cr_register_world(g_exports.get(), b2.get());
}

void test_V_1157_1() {
    std::fprintf(stderr, "V-1157-1\n");
    reset_state();
    void* R = ::operator new(65536 * sizeof(void*));
    auto fn = g_exports.find_by_ordinal<FreeRegionsFn>(1157);
    fn(7, R);

    CR_CHECK_EQ(g_on_regions_releasing.size(), 1u);
    CR_CHECK(g_on_regions_releasing[0] == R);
    CR_CHECK_EQ(g_herald_forget_game.size(), 1u);
    CR_CHECK(g_herald_forget_game[0] == R);
    CR_CHECK(g_free_regions_called);
    CR_CHECK_EQ(g_free_regions_a1, 7u);
    CR_CHECK(g_free_regions_regions == R);
}

void test_V_1157_2() {
    std::fprintf(stderr, "V-1157-2\n");
    reset_state();
    auto fn = g_exports.find_by_ordinal<FreeRegionsFn>(1157);
    fn(7, nullptr);

    CR_CHECK_EQ(g_on_regions_releasing.size(), 1u);
    CR_CHECK(g_on_regions_releasing[0] == nullptr);
    CR_CHECK_EQ(g_herald_forget_game.size(), 1u);
    CR_CHECK(g_free_regions_called);
    CR_CHECK(g_free_regions_regions == nullptr);
}

void test_V_1166_1() {
    std::fprintf(stderr, "V-1166-1\n");
    reset_state();
    g_room_flags_ret_offset = 4;
    int act = 1, room = 2, a3 = 3, a4 = 4;
    g_orig_alloc_ret = reinterpret_cast<void*>(0xBEEF);
    auto fn = g_exports.find_by_ordinal<AllocRoomFn>(1166);
    void* r = fn(&act, &room, &a3, &a4, 10, 1);
    CR_CHECK(r == reinterpret_cast<void*>(0xBEEF));
    CR_CHECK_EQ(g_orig_alloc_calls.size(), 1u);
    CR_CHECK_EQ(g_orig_alloc_calls[0].flags, 5u);
}

void test_V_1167_1() {
    std::fprintf(stderr, "V-1167-1\n");
    reset_state();
    g_suppress_population = true;
    int game = 1, room = 2;
    auto fn = g_exports.find_by_ordinal<PopulateFn>(1167);
    fn(&game, &room);
    CR_CHECK(!g_orig_populate_called);
}

void test_V_1167_2() {
    std::fprintf(stderr, "V-1167-2\n");
    reset_state();
    g_suppress_population = false;
    int game = 1, room = 2;
    auto fn = g_exports.find_by_ordinal<PopulateFn>(1167);
    fn(&game, &room);
    CR_CHECK(g_orig_populate_called);
    CR_CHECK(g_orig_pop_calls[0].game == &game);
    CR_CHECK(g_orig_pop_calls[0].room == &room);
}

void test_V_1350_1() {
    std::fprintf(stderr, "V-1350-1\n");
    reset_state();
    FakeLevel lev;
    lev.set_size(64, 48);
    int a1 = 0;
    auto fn = g_exports.find_by_ordinal<GenOutdoorFn>(1350);
    fn(&a1, lev.ptr());
    CR_CHECK(g_orig_gen_called);
    CR_CHECK(g_orig_gen_calls[0].a1 == &a1);
    CR_CHECK(g_orig_gen_calls[0].level == lev.ptr());
}

void test_V_1350_2() {
    std::fprintf(stderr, "V-1350-2\n");
    reset_state();
    FakeLevel lev;
    lev.set_size(7, 48);
    int a1 = 0;
    auto fn = g_exports.find_by_ordinal<GenOutdoorFn>(1350);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(&a1, lev.ptr());
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the outdoor dimensions are too small to contain the map border"));
    CR_CHECK(!g_orig_gen_called);
}

void test_V_1350_3() {
    std::fprintf(stderr, "V-1350-3\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor_null();
    lev.set_size(64, 48);
    int a1 = 0;
    auto fn = g_exports.find_by_ordinal<GenOutdoorFn>(1350);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(&a1, lev.ptr());
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the outdoor layout is null (detail=0)."));
}

void test_V_1350_4() {
    std::fprintf(stderr, "V-1350-4\n");
    reset_state();
    FakeLevel lev;
    int32_t big = 0x7FFFFFFF;
    lev.set_size(big, big);
    int a1 = 0;
    auto fn = g_exports.find_by_ordinal<GenOutdoorFn>(1350);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(&a1, lev.ptr());
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the game grid allocation would overflow"));
}

void test_V_1351_1() {
    std::fprintf(stderr, "V-1351-1\n");
    reset_state();
    FakeLevel lev;
    auto fn = g_exports.find_by_ordinal<ShrinesFn>(1351);
    fn(lev.ptr(), 2);

    CR_CHECK(g_mark_grid.cells[1][1] == CONST_MARK_SHRINE3);
    CR_CHECK(g_main_grid.cells[1][1] == CONST_GRID_SHRINE_TAKEN);
    CR_CHECK(g_mark_grid.cells[1][2] == CONST_MARK_SHRINE0);
    CR_CHECK(g_main_grid.cells[1][2] == CONST_GRID_SHRINE_TAKEN);
    CR_CHECK(g_mark_grid.cells[2][1] == 0u);
    CR_CHECK(g_mark_grid.cells[2][2] == 0u);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 19683u);
}

void test_V_1351_2() {
    std::fprintf(stderr, "V-1351-2\n");
    reset_state();
    FakeLevel lev;
    g_main_grid.cells[1][1] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);
    auto fn = g_exports.find_by_ordinal<ShrinesFn>(1351);
    fn(lev.ptr(), 2);

    CR_CHECK(g_mark_grid.cells[1][1] == 0u);
    CR_CHECK(g_mark_grid.cells[1][2] != 0u);
    CR_CHECK(g_mark_grid.cells[2][1] != 0u);
    CR_CHECK_EQ(g_mark_grid.cells[1][2], static_cast<uint32_t>(CONST_MARK_SHRINE3));
    CR_CHECK_EQ(g_mark_grid.cells[2][1], static_cast<uint32_t>(CONST_MARK_SHRINE0));
}

void test_V_1351_3() {
    std::fprintf(stderr, "V-1351-3\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(2, 5);
    auto fn = g_exports.find_by_ordinal<ShrinesFn>(1351);
    fn(lev.ptr(), 2);

    for (int y = 0; y < MAX_GRID_H; ++y)
        for (int x = 0; x < MAX_GRID_W; ++x) {
            CR_CHECK_EQ(g_main_grid.cells[y][x], 0u);
            CR_CHECK_EQ(g_mark_grid.cells[y][x], 0u);
        }
}

void test_V_1351_4() {
    std::fprintf(stderr, "V-1351-4\n");
    reset_state();
    FakeLevel lev;
    auto fn = g_exports.find_by_ordinal<ShrinesFn>(1351);
    fn(lev.ptr(), 0);

    for (int y = 0; y < MAX_GRID_H; ++y)
        for (int x = 0; x < MAX_GRID_W; ++x) {
            CR_CHECK_EQ(g_mark_grid.cells[y][x], 0u);
        }

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 19683u);
}

void test_V_1351_5() {
    std::fprintf(stderr, "V-1351-5\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(1, 5);
    auto fn = g_exports.find_by_ordinal<ShrinesFn>(1351);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(lev.ptr(), 2);
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the outdoor dimensions are too small to contain the map border"));
}

void test_V_1352_1() {
    std::fprintf(stderr, "V-1352-1\n");
    reset_state();
    FakeLevel lev;
    g_main_grid.cells[1][1] = static_cast<uint32_t>(CONST_GRID_PRESET_ANCHOR);

    g_preset_test_fn = [](int32_t x, int32_t y, int32_t, int32_t, int32_t) -> int {
        return (x == 1 && y == 0) ? 1 : 0;
    };

    auto fn = g_exports.find_by_ordinal<RandPresetFn>(1352);
    uint32_t r = fn(5, lev.ptr(), 10, 20);
    CR_CHECK_EQ(r, 1u);

    CR_CHECK_EQ(g_preset_test_calls.size(), 2u);
    CR_CHECK_EQ(g_preset_test_calls[0].x, 0);
    CR_CHECK_EQ(g_preset_test_calls[0].y, 1);
    CR_CHECK_EQ(g_preset_test_calls[1].x, 1);
    CR_CHECK_EQ(g_preset_test_calls[1].y, 0);
    CR_CHECK_EQ(g_preset_test_calls[0].a5, 0);
    CR_CHECK_EQ(g_preset_test_calls[0].a6, 0);

    CR_CHECK_EQ(g_preset_place_calls.size(), 1u);
    CR_CHECK_EQ(g_preset_place_calls[0].x, 1);
    CR_CHECK_EQ(g_preset_place_calls[0].y, 0);
    CR_CHECK_EQ(g_preset_place_calls[0].presetId, 10);
    CR_CHECK_EQ(g_preset_place_calls[0].a4, 20);
    CR_CHECK_EQ(g_preset_place_calls[0].flag, 0);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 6561u);
}

void test_V_1352_2() {
    std::fprintf(stderr, "V-1352-2\n");
    reset_state();
    FakeLevel lev;

    g_preset_test_fn = [](int32_t x, int32_t y, int32_t, int32_t, int32_t a6) -> int {
        return (x == 2 && y == 2 && a6 == static_cast<int32_t>(CONST_PRESET_ANYWHERE_FLAGS)) ? 1 : 0;
    };

    auto fn = g_exports.find_by_ordinal<RandPresetFn>(1352);
    uint32_t r = fn(5, lev.ptr(), 10, 20);
    CR_CHECK_EQ(r, 1u);

    CR_CHECK_EQ(g_preset_place_calls.size(), 1u);
    CR_CHECK_EQ(g_preset_place_calls[0].x, 2);
    CR_CHECK_EQ(g_preset_place_calls[0].y, 2);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 43046721u);
}

void test_V_1352_3() {
    std::fprintf(stderr, "V-1352-3\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(5, 2);

    auto fn = g_exports.find_by_ordinal<RandPresetFn>(1352);
    uint32_t r = fn(5, lev.ptr(), 10, 20);
    CR_CHECK_EQ(r, 0u);
    CR_CHECK(g_preset_record_called);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 1u);
}

void test_V_1353_1() {
    std::fprintf(stderr, "V-1353-1\n");
    reset_state();
    FakeLevel lev;

    g_preset_test_fn = [](int32_t x, int32_t y, int32_t, int32_t a5, int32_t a6) -> int {
        return (x == 2 && y == 1 && a5 == 4 && a6 == 9) ? 1 : 0;
    };

    auto fn = g_exports.find_by_ordinal<PresetGroupFn>(1353);
    uint32_t r = fn(5, lev.ptr(), 10, 20, 4, 9);
    CR_CHECK_EQ(r, 1u);

    CR_CHECK_EQ(g_preset_test_calls.size(), 2u);
    CR_CHECK_EQ(g_preset_test_calls[0].x, 1);
    CR_CHECK_EQ(g_preset_test_calls[0].y, 1);
    CR_CHECK_EQ(g_preset_test_calls[1].x, 2);
    CR_CHECK_EQ(g_preset_test_calls[1].y, 1);

    CR_CHECK_EQ(g_preset_place_calls.size(), 1u);
    CR_CHECK_EQ(g_preset_place_calls[0].x, 2);
    CR_CHECK_EQ(g_preset_place_calls[0].y, 1);
    CR_CHECK_EQ(g_preset_place_calls[0].presetId, 10);
    CR_CHECK_EQ(g_preset_place_calls[0].a4, 20);
    CR_CHECK_EQ(g_preset_place_calls[0].flag, 0);
}

void test_V_1353_2() {
    std::fprintf(stderr, "V-1353-2\n");
    reset_state();
    FakeLevel lev;

    auto fn = g_exports.find_by_ordinal<PresetGroupFn>(1353);
    uint32_t r = fn(5, lev.ptr(), 10, 20, 4, 9);
    CR_CHECK_EQ(r, 0u);
    CR_CHECK_EQ(g_preset_place_calls.size(), 0u);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 6561u);
}

void test_V_1354_1() {
    std::fprintf(stderr, "V-1354-1\n");
    reset_state();
    FakeLevel lev;
    lev.set_level_id(0);
    g_main_grid.cells[1][1] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    CR_CHECK(g_mark_grid.cells[1][2] & static_cast<uint32_t>(CONST_MARK_WAYPOINT));
    CR_CHECK(g_main_grid.cells[1][2] & static_cast<uint32_t>(CONST_GRID_WAYPOINT_TAKEN));

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 6561u);
}

void test_V_1354_2() {
    std::fprintf(stderr, "V-1354-2\n");
    reset_state();
    FakeLevel lev;
    lev.set_level_id(0);
    g_main_grid.cells[1][1] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);
    g_main_grid.cells[1][2] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);
    g_main_grid.cells[2][1] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);
    g_main_grid.cells[2][2] = static_cast<uint32_t>(CONST_GRID_BLOCKED_MASK);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CR_CHECK_EQ(g_mark_grid.cells[y][x], 0u);

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 6561u);
}

void test_V_1354_3() {
    std::fprintf(stderr, "V-1354-3\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(5, 4);
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));

    uint8_t gen_data[8] = {};
    lev.set_generator(gen_data);

    int32_t links[8] = {7, static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP_LINK), 0, 0, 0, 0, 0, 0};
    g_links_ret = links;

    uint32_t bit = 1u << (static_cast<uint32_t>(CONST_MARK_EXIT_LINK_BASE) + 1);
    g_mark_grid.cells[2][0] = bit;
    g_main_grid.cells[2][0] = static_cast<uint32_t>(CONST_GRID_WAYPOINT_GROUND);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    CR_CHECK(g_mark_grid.cells[2][1] & static_cast<uint32_t>(CONST_MARK_WAYPOINT_LINKED));
    CR_CHECK(g_main_grid.cells[2][1] & static_cast<uint32_t>(CONST_GRID_WAYPOINT_TAKEN));

    uint32_t seedLo = static_cast<uint32_t>(lev.get_seed() & 0xFFFFFFFF);
    CR_CHECK_EQ(seedLo, 1u);
}

void test_V_1354_4() {
    std::fprintf(stderr, "V-1354-4\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(5, 4);
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));

    uint8_t gen_data[8] = {};
    lev.set_generator(gen_data);

    int32_t links[8] = {7, static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP_LINK), 0, 0, 0, 0, 0, 0};
    g_links_ret = links;

    uint32_t bit = 1u << (static_cast<uint32_t>(CONST_MARK_EXIT_LINK_BASE) + 1);
    g_mark_grid.cells[3][4] = bit;
    g_main_grid.cells[3][4] = static_cast<uint32_t>(CONST_GRID_WAYPOINT_GROUND);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    CR_CHECK(g_mark_grid.cells[2][3] & static_cast<uint32_t>(CONST_MARK_WAYPOINT_LINKED));
    CR_CHECK(g_main_grid.cells[2][3] & static_cast<uint32_t>(CONST_GRID_WAYPOINT_TAKEN));
}

void test_V_1354_5() {
    std::fprintf(stderr, "V-1354-5\n");
    reset_state();
    FakeLevel lev;
    lev.set_outdoor(5, 4);
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));

    uint8_t gen_data[8] = {};
    lev.set_generator(gen_data);

    int32_t links[8] = {7, 99, 0, 0, 0, 0, 0, 0};
    g_links_ret = links;

    g_mark_grid.cells[0][2] = static_cast<uint32_t>(CONST_MARK_EXIT_LINK_DEFAULT);
    g_main_grid.cells[0][2] = static_cast<uint32_t>(CONST_GRID_WAYPOINT_GROUND);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    CR_CHECK(g_mark_grid.cells[1][2] & static_cast<uint32_t>(CONST_MARK_WAYPOINT_LINKED));
    CR_CHECK(g_main_grid.cells[1][2] & static_cast<uint32_t>(CONST_GRID_WAYPOINT_TAKEN));
}

void test_V_1354_6() {
    std::fprintf(stderr, "V-1354-6\n");
    reset_state();
    FakeLevel lev;
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));

    uint8_t gen_data[8] = {};
    lev.set_generator(gen_data);

    int32_t links[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    g_links_ret = links;

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    fn(0, lev.ptr());

    bool marked = false;
    for (int y = 1; y <= 2; ++y)
        for (int x = 1; x <= 2; ++x)
            if (g_mark_grid.cells[y][x] & static_cast<uint32_t>(CONST_MARK_WAYPOINT))
                marked = true;
    CR_CHECK(marked);
}

void test_V_1354_7() {
    std::fprintf(stderr, "V-1354-7\n");
    reset_state();
    FakeLevel lev;
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));
    lev.set_generator(nullptr);

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(0, lev.ptr());
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the special waypoint has no level generator (detail=0)."));
}

void test_V_1354_8() {
    std::fprintf(stderr, "V-1354-8\n");
    reset_state();
    FakeLevel lev;
    lev.set_level_id(static_cast<int32_t>(CONST_LEVEL_SPECIAL_WP));
    uint8_t gen_data[8] = {};
    lev.set_generator(gen_data);
    g_links_ret = nullptr;

    auto fn = g_exports.find_by_ordinal<WaypointFn>(1354);
    g_expect_fatal = true;
    if (setjmp(g_fatal_jmp) == 0) {
        fn(0, lev.ptr());
        CR_CHECK(false);
    }
    CR_CHECK(check_fatal("the special waypoint has no visibility data (detail=0)."));
}

void test_V_1158_1() {
    std::fprintf(stderr, "V-1158-1\n");
    reset_state();
    uint8_t unit[UNIT_SIZE] = {};
    uint8_t odata[ODATA_SIZE] = {};
    void* dp = odata;
    std::memcpy(unit + OFF_UNIT_DATA, &dp, sizeof(void*));

    auto fn = g_exports.find_by_ordinal<SetInteractFn>(1158);
    fn(unit, 4660);
    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE], 52);
    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE_HIGH], 18);

    fn(unit, 4660 + 65536);
    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE], 52);
    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE_HIGH], 18);
}

void test_V_1159_1() {
    std::fprintf(stderr, "V-1159-1\n");
    reset_state();

    uint8_t unit[UNIT_SIZE] = {};
    uint8_t odata[ODATA_SIZE] = {};
    odata[OFF_ODATA_PORTAL_ST] = 4;
    void* dp = odata;
    std::memcpy(unit + OFF_UNIT_DATA, &dp, sizeof(void*));
    g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, unit});

    uint8_t msg[14] = {};
    msg[0] = 96;
    msg[1] = 7;
    uint16_t v300 = 300;
    std::memcpy(msg + 2, &v300, 2);
    uint32_t v41 = 41;
    std::memcpy(msg + 4, &v41, 4);
    uint16_t v10 = 10, v20 = 20;
    std::memcpy(msg + 8, &v10, 2);
    std::memcpy(msg + 10, &v20, 2);
    std::memcpy(msg + 12, &v300, 2);

    auto fn = g_exports.find_by_ordinal<HandleWarpFn>(1159);
    fn(msg);

    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE], 44);
    CR_CHECK_EQ(odata[OFF_ODATA_ITYPE_HIGH], 1);
    CR_CHECK_EQ(odata[OFF_ODATA_PORTAL_ST], 5);

    uint16_t wdl;
    std::memcpy(&wdl, unit + OFF_UNIT_WARP_DEST, 2);
    CR_CHECK_EQ(wdl, 300);

    uint16_t wx, wy;
    std::memcpy(&wx, unit + OFF_UNIT_WARP_X, 2);
    std::memcpy(&wy, unit + OFF_UNIT_WARP_Y, 2);
    CR_CHECK_EQ(wx, 10);
    CR_CHECK_EQ(wy, 20);
}

void test_V_1159_2() {
    std::fprintf(stderr, "V-1159-2\n");
    reset_state();

    uint8_t unit[UNIT_SIZE] = {};
    uint8_t odata[ODATA_SIZE] = {};
    void* dp = odata;
    std::memcpy(unit + OFF_UNIT_DATA, &dp, sizeof(void*));
    uint16_t prev_x = 5, prev_y = 6;
    std::memcpy(unit + OFF_UNIT_WARP_X, &prev_x, 2);
    std::memcpy(unit + OFF_UNIT_WARP_Y, &prev_y, 2);
    g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, unit});

    uint8_t msg[14] = {};
    msg[0] = 96;
    msg[1] = 7;
    uint16_t v300 = 300;
    std::memcpy(msg + 2, &v300, 2);
    uint32_t v41 = 41;
    std::memcpy(msg + 4, &v41, 4);
    uint16_t v10 = 10, v20 = 20;
    std::memcpy(msg + 8, &v10, 2);
    std::memcpy(msg + 10, &v20, 2);
    uint16_t zero = 0;
    std::memcpy(msg + 12, &zero, 2);

    auto fn = g_exports.find_by_ordinal<HandleWarpFn>(1159);
    fn(msg);

    uint16_t wdl;
    std::memcpy(&wdl, unit + OFF_UNIT_WARP_DEST, 2);
    CR_CHECK_EQ(wdl, 0);

    uint16_t wx, wy;
    std::memcpy(&wx, unit + OFF_UNIT_WARP_X, 2);
    std::memcpy(&wy, unit + OFF_UNIT_WARP_Y, 2);
    CR_CHECK_EQ(wx, 5);
    CR_CHECK_EQ(wy, 6);
}

void test_V_1159_3() {
    std::fprintf(stderr, "V-1159-3\n");
    reset_state();

    uint8_t msg[14] = {};
    uint32_t v99 = 99;
    std::memcpy(msg + 4, &v99, 4);

    auto fn = g_exports.find_by_ordinal<HandleWarpFn>(1159);
    fn(msg);
}

void test_V_1160_1() {
    std::fprintf(stderr, "V-1160-1\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    uint8_t portal_unit[UNIT_SIZE] = {};
    uint32_t pid = 41;
    std::memcpy(portal_unit + OFF_UNIT_ID, &pid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});

    uint8_t owner_unit[UNIT_SIZE] = {};
    uint32_t oid = 9;
    std::memcpy(owner_unit + OFF_UNIT_ID, &oid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_PLAYER), 9, owner_unit});
    g_portal_owner_id = 9;

    uint8_t pdata[128] = {};
    std::memcpy(pdata + OFF_PDATA_NAME, "Abc", 4);
    g_player_data_ret = pdata;

    int client = 1;
    auto fn = g_exports.find_by_ordinal<SendLinkFn>(1160);
    fn(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    CR_CHECK_EQ(g_sent_message.size(), 81u);
    CR_CHECK_EQ(g_sent_message[0], 130);

    uint32_t msg_owner;
    std::memcpy(&msg_owner, g_sent_message.data() + 1, 4);
    CR_CHECK_EQ(msg_owner, 9u);

    CR_CHECK(std::memcmp(g_sent_message.data() + 5, "Abc", 3) == 0);
    CR_CHECK_EQ(g_sent_message[8], 0);
    CR_CHECK_EQ(g_sent_message[65], 0);

    uint32_t mp, mt;
    std::memcpy(&mp, g_sent_message.data() + 66, 4);
    std::memcpy(&mt, g_sent_message.data() + 70, 4);
    CR_CHECK_EQ(mp, 41u);
    CR_CHECK_EQ(mt, 42u);

    uint16_t ml, mx, my;
    std::memcpy(&ml, g_sent_message.data() + 74, 2);
    std::memcpy(&mx, g_sent_message.data() + 76, 2);
    std::memcpy(&my, g_sent_message.data() + 78, 2);
    CR_CHECK_EQ(ml, 300);
    CR_CHECK_EQ(mx, 10);
    CR_CHECK_EQ(my, 20);
    CR_CHECK_EQ(g_sent_message[80], 0);
}

void test_V_1160_2() {
    std::fprintf(stderr, "V-1160-2\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    uint8_t portal_unit[UNIT_SIZE] = {};
    uint32_t pid = 41;
    std::memcpy(portal_unit + OFF_UNIT_ID, &pid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});

    uint8_t owner_unit[UNIT_SIZE] = {};
    uint32_t oid = 9;
    std::memcpy(owner_unit + OFF_UNIT_ID, &oid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_PLAYER), 9, owner_unit});
    g_portal_owner_id = 9;

    uint8_t pdata[128] = {};
    std::memset(pdata + OFF_PDATA_NAME, 'X', 70);
    g_player_data_ret = pdata;

    int client = 1;
    auto fn = g_exports.find_by_ordinal<SendLinkFn>(1160);
    fn(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    for (int i = 5; i < 65; ++i)
        CR_CHECK_EQ(g_sent_message[static_cast<size_t>(i)], 'X');
    CR_CHECK_EQ(g_sent_message[65], 0);
}

void test_V_1160_3() {
    std::fprintf(stderr, "V-1160-3\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    uint8_t portal_unit[UNIT_SIZE] = {};
    uint32_t pid = 41;
    std::memcpy(portal_unit + OFF_UNIT_ID, &pid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});

    uint8_t owner_unit[UNIT_SIZE] = {};
    uint32_t oid = 9;
    std::memcpy(owner_unit + OFF_UNIT_ID, &oid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_PLAYER), 9, owner_unit});
    g_portal_owner_id = 9;
    g_has_state.push_back({owner_unit, static_cast<int32_t>(CONST_STATE_PORTAL_FLAG), 1});

    int dummy_list = 1;
    g_state_stat_list_ret = &dummy_list;
    g_stat_in_list_ret = 513;

    uint8_t pdata[128] = {};
    std::memcpy(pdata + OFF_PDATA_NAME, "A", 2);
    const uint8_t versionBytes[4] = {3, 0xAA, 0xBB, 0xCC};
    std::memcpy(game + OFF_GAME_VERSION, versionBytes, 4);
    g_player_data_ret = pdata;

    int client = 1;
    auto fn = g_exports.find_by_ordinal<SendLinkFn>(1160);
    fn(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    CR_CHECK_EQ(g_sent_message[80], 1);
    CR_CHECK_EQ(g_stat_in_list_version, 3);
}

void test_V_1160_4() {
    std::fprintf(stderr, "V-1160-4\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    int client = 1;
    auto fn = g_exports.find_by_ordinal<SendLinkFn>(1160);
    fn(game, &client, 41, 42, 300, 10, 20);
    CR_CHECK(!g_send_called);

    reset_state();
    uint8_t portal_unit[UNIT_SIZE] = {};
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});
    g_portal_owner_id = 9;
    fn(game, &client, 41, 42, 300, 10, 20);
    CR_CHECK(!g_send_called);
}

/* One readable page followed by an inaccessible one, so a read past `end()` faults. */
struct GuardedPage {
    uint8_t* base = nullptr;
    size_t page = 0;
    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info;
        GetSystemInfo(&info);
        page = info.dwPageSize;
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        DWORD old = 0;
        if (!base || !VirtualProtect(base + page, page, PAGE_NOACCESS, &old)) std::abort();
#else
        page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        void* p = mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) std::abort();
        base = static_cast<uint8_t*>(p);
        if (mprotect(base + page, page, PROT_NONE) != 0) std::abort();
#endif
    }
    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, 2 * page);
#endif
    }
    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;
    uint8_t* end() const { return base + page; }
};

void test_V_1160_5() {
    std::fprintf(stderr, "V-1160-5\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    uint8_t portal_unit[UNIT_SIZE] = {};
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});
    uint8_t owner_unit[UNIT_SIZE] = {};
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_PLAYER), 9, owner_unit});
    g_portal_owner_id = 9;

    GuardedPage memory;
    uint8_t* pdata = memory.end() - OFF_PDATA_NAME - 60;
    std::memset(pdata + OFF_PDATA_NAME, 'Y', 60);
    g_player_data_ret = pdata;

    int client = 1;
    auto fn = g_exports.find_by_ordinal<SendLinkFn>(1160);
    fn(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    for (int i = 5; i < 65; ++i)
        CR_CHECK_EQ(g_sent_message[static_cast<size_t>(i)], 'Y');
    CR_CHECK_EQ(g_sent_message[65], 0);
}

int g_wide_list_stat_calls = 0;
uint8_t g_wide_list_stat_ctx = 0;
void* g_wide_list_stat_list = nullptr;
uint32_t g_wide_list_stat_id = 0;
uint32_t g_wide_list_stat_layer = 99;
int32_t g_wide_list_stat_ret = 0;

int32_t fake_wide_list_stat_1241(uint8_t dataCtx, void* list, uint32_t statId, uint32_t layer) {
    ++g_wide_list_stat_calls;
    g_wide_list_stat_ctx = dataCtx;
    g_wide_list_stat_list = list;
    g_wide_list_stat_id = statId;
    g_wide_list_stat_layer = layer;
    return g_wide_list_stat_ret;
}

void test_V_1160_fallback_1241_and_null_guard() {
    std::fprintf(stderr, "V-1160-fallback-1241-and-null-guard\n");
    reset_state();

    uint8_t game[GAME_SIZE] = {};
    const uint8_t versionBytes[4] = {3, 0xAA, 0xBB, 0xCC};
    std::memcpy(game + OFF_GAME_VERSION, versionBytes, 4);

    uint8_t portal_unit[UNIT_SIZE] = {};
    uint32_t pid = 41;
    std::memcpy(portal_unit + OFF_UNIT_ID, &pid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});

    uint8_t owner_unit[UNIT_SIZE] = {};
    uint32_t oid = 9;
    std::memcpy(owner_unit + OFF_UNIT_ID, &oid, 4);
    g_server_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_PLAYER), 9, owner_unit});
    g_portal_owner_id = 9;
    g_has_state.push_back({owner_unit, static_cast<int32_t>(CONST_STATE_PORTAL_FLAG), 1});

    int dummy_list = 1;
    g_state_stat_list_ret = &dummy_list;

    uint8_t pdata[128] = {};
    std::memcpy(pdata + OFF_PDATA_NAME, "A", 2);
    g_player_data_ret = pdata;

    ol::cr::Bindings b = make_bindings();
    b.set_fn("game.fn.get_stat_in_list", nullptr);

    ol::cr::ExportTable fallback_exports;
    CR_CHECK(ol_cr_export_table_register(
        fallback_exports.get(), 1241, "ReadWideListStat",
        reinterpret_cast<void(*)(void)>(&fake_wide_list_stat_1241)));
    ol_cr_register_world(fallback_exports.get(), b.get());

    g_wide_list_stat_calls = 0;
    g_wide_list_stat_ctx = 0;
    g_wide_list_stat_list = nullptr;
    g_wide_list_stat_id = 0;
    g_wide_list_stat_layer = 99;
    g_wide_list_stat_ret = 0x12A;

    int client = 1;
    auto fn_fallback = fallback_exports.find_by_ordinal<SendLinkFn>(1160);
    fn_fallback(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    CR_CHECK_EQ(g_wide_list_stat_calls, 1);
    CR_CHECK_EQ(g_wide_list_stat_ctx, 3);
    CR_CHECK(g_wide_list_stat_list == &dummy_list);
    CR_CHECK_EQ(g_wide_list_stat_id, static_cast<uint32_t>(CONST_STAT_PORTAL_FLAG));
    CR_CHECK_EQ(g_wide_list_stat_layer, 0u);
    CR_CHECK_EQ(g_sent_message[80], 0x2A);

    g_send_called = false;
    g_sent_message.clear();
    ol::cr::ExportTable no_stat_exports;
    ol_cr_register_world(no_stat_exports.get(), b.get());
    auto fn_null = no_stat_exports.find_by_ordinal<SendLinkFn>(1160);
    fn_null(game, &client, 41, 42, 300, 10, 20);

    CR_CHECK(g_send_called);
    CR_CHECK_EQ(g_sent_message[80], 0);

    ol::cr::Bindings restore = make_bindings();
    ol_cr_register_world(g_exports.get(), restore.get());
}

void test_V_1161_1() {
    std::fprintf(stderr, "V-1161-1\n");
    reset_state();

    uint8_t portal_unit[UNIT_SIZE] = {};
    uint8_t twin_unit[UNIT_SIZE] = {};
    g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});
    g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 42, twin_unit});

    uint8_t msg[81] = {};
    msg[0] = 130;
    uint32_t own = 9;
    std::memcpy(msg + 1, &own, 4);
    std::memcpy(msg + 5, "Abc", 3);
    uint32_t pid = 41, tid = 42;
    std::memcpy(msg + 66, &pid, 4);
    std::memcpy(msg + 70, &tid, 4);
    uint16_t dl = 300, tx = 10, ty = 20;
    std::memcpy(msg + 74, &dl, 2);
    std::memcpy(msg + 76, &tx, 2);
    std::memcpy(msg + 78, &ty, 2);
    msg[80] = 0;

    auto fn = g_exports.find_by_ordinal<HandleLinkFn>(1161);
    fn(msg);

    uint16_t p_wdl, p_wx, p_wy;
    std::memcpy(&p_wdl, portal_unit + OFF_UNIT_WARP_DEST, 2);
    std::memcpy(&p_wx, portal_unit + OFF_UNIT_WARP_X, 2);
    std::memcpy(&p_wy, portal_unit + OFF_UNIT_WARP_Y, 2);
    CR_CHECK_EQ(p_wdl, 300);
    CR_CHECK_EQ(p_wx, 10);
    CR_CHECK_EQ(p_wy, 20);
    CR_CHECK_EQ(portal_unit[OFF_UNIT_PORTAL_FLAG], 0);

    CR_CHECK_EQ(g_portal_name_calls.size(), 2u);
    CR_CHECK(g_portal_name_calls[0].unit == portal_unit);
    CR_CHECK(g_portal_name_calls[0].name == "Abc");
    CR_CHECK(g_portal_name_calls[1].unit == twin_unit);
    CR_CHECK_EQ(twin_unit[OFF_UNIT_PORTAL_FLAG], 0);

    CR_CHECK_EQ(g_link_calls.size(), 1u);
    CR_CHECK_EQ(g_link_calls[0].owner, 9u);
    CR_CHECK_EQ(g_link_calls[0].portal, 41u);
    CR_CHECK_EQ(g_link_calls[0].twin, 42u);
}

void test_V_1161_2() {
    std::fprintf(stderr, "V-1161-2\n");
    reset_state();

    uint8_t portal_unit[UNIT_SIZE] = {};
    g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 41, portal_unit});

    uint8_t msg[81] = {};
    msg[0] = 130;
    uint32_t own = 9;
    std::memcpy(msg + 1, &own, 4);
    uint32_t pid = 41;
    std::memcpy(msg + 66, &pid, 4);
    uint32_t none = 0xFFFFFFFFu;
    std::memcpy(msg + 70, &none, 4);
    uint16_t dl = 300;
    std::memcpy(msg + 74, &dl, 2);

    auto fn = g_exports.find_by_ordinal<HandleLinkFn>(1161);
    fn(msg);

    CR_CHECK_EQ(g_portal_name_calls.size(), 1u);
    CR_CHECK(g_portal_name_calls[0].unit == portal_unit);
    CR_CHECK_EQ(g_link_calls.size(), 0u);
}

void test_V_1161_3() {
    std::fprintf(stderr, "V-1161-3\n");
    reset_state();

    uint8_t msg[81] = {};
    uint32_t own = 9;
    std::memcpy(msg + 1, &own, 4);
    uint32_t pid = 41, tid = 42;
    std::memcpy(msg + 66, &pid, 4);
    std::memcpy(msg + 70, &tid, 4);

    auto fn = g_exports.find_by_ordinal<HandleLinkFn>(1161);
    fn(msg);

    CR_CHECK_EQ(g_portal_name_calls.size(), 0u);
    CR_CHECK_EQ(g_link_calls.size(), 1u);
    CR_CHECK_EQ(g_link_calls[0].owner, 9u);
    CR_CHECK_EQ(g_link_calls[0].portal, 41u);
    CR_CHECK_EQ(g_link_calls[0].twin, 42u);
}

void test_V_1028_1() {
    std::fprintf(stderr, "V-1028-1\n");
    reset_state();

    uint8_t source[UNIT_SIZE] = {};
    uint32_t uid = 77;
    std::memcpy(source + OFF_UNIT_ID, &uid, 4);
    int key_obj = 42;
    void* key = &key_obj;
    std::memcpy(source + OFF_UNIT_INSTANCE_KEY, &key, sizeof(void*));
    g_has_state.push_back({source, static_cast<int32_t>(CONST_STATE_SHARED_STASH), 1});

    uint8_t out_buf[16];
    std::memset(out_buf, 0xFF, sizeof(out_buf));
    int a1 = 1, a3 = 3, a4 = 4;
    auto fn = g_exports.find_by_ordinal<CloneFn>(1028);
    void* r = fn(&a1, out_buf, &a3, &a4, source, 5);

    CR_CHECK(r == out_buf);
    CR_CHECK(ol::cr::stash::is_tab_body(77));
    CR_CHECK(ol::cr::stash::is_detached(key));
    for (uint8_t byte : out_buf) CR_CHECK_EQ(byte, 0);
    CR_CHECK_EQ(g_orig_clone_calls.size(), 0u);
}

void test_V_1028_2() {
    std::fprintf(stderr, "V-1028-2\n");
    reset_state();

    uint8_t source[UNIT_SIZE] = {};
    uint32_t uid = 77;
    std::memcpy(source + OFF_UNIT_ID, &uid, 4);
    void* null_key = nullptr;
    std::memcpy(source + OFF_UNIT_INSTANCE_KEY, &null_key, sizeof(void*));
    g_has_state.push_back({source, static_cast<int32_t>(CONST_STATE_SHARED_STASH), 1});

    int a1 = 1, a3 = 3, a4 = 4;
    auto fn = g_exports.find_by_ordinal<CloneFn>(1028);
    void* r = fn(&a1, nullptr, &a3, &a4, source, 5);

    CR_CHECK(r == nullptr);
    CR_CHECK(ol::cr::stash::is_tab_body(77));
    CR_CHECK(!ol::cr::stash::is_detached(nullptr));
}

void test_V_1028_3() {
    std::fprintf(stderr, "V-1028-3\n");
    reset_state();

    uint8_t source[UNIT_SIZE] = {};
    int a1 = 1, a3 = 3, a4 = 4;
    uint8_t out_buf[16] = {};
    g_orig_clone_ret = reinterpret_cast<void*>(0xCAFE);
    auto fn = g_exports.find_by_ordinal<CloneFn>(1028);
    void* r = fn(&a1, out_buf, &a3, &a4, source, 5);

    CR_CHECK(r == reinterpret_cast<void*>(0xCAFE));
    CR_CHECK_EQ(g_orig_clone_calls.size(), 1u);
    CR_CHECK(g_orig_clone_calls[0].a1 == &a1);
    CR_CHECK(g_orig_clone_calls[0].out == out_buf);
    CR_CHECK(g_orig_clone_calls[0].a3 == &a3);
    CR_CHECK(g_orig_clone_calls[0].a4 == &a4);
    CR_CHECK(g_orig_clone_calls[0].source == source);
    CR_CHECK_EQ(g_orig_clone_calls[0].a6, 5);
}

void test_V_1029_1() {
    std::fprintf(stderr, "V-1029-1\n");
    reset_state();

    uint8_t source[UNIT_SIZE] = {};
    uint32_t uid = 77;
    std::memcpy(source + OFF_UNIT_ID, &uid, 4);
    int key_obj = 42;
    void* key = &key_obj;
    std::memcpy(source + OFF_UNIT_INSTANCE_KEY, &key, sizeof(void*));
    g_has_state.push_back({source, static_cast<int32_t>(CONST_STATE_SHARED_STASH), 1});

    uint8_t out_buf[16];
    std::memset(out_buf, 0xFF, sizeof(out_buf));
    int a1 = 1, a4 = 4, a5 = 5;
    auto fn = g_exports.find_by_ordinal<ReinstFn>(1029);
    void* r = fn(&a1, out_buf, source, &a4, &a5);

    CR_CHECK(r == out_buf);
    CR_CHECK(ol::cr::stash::is_tab_body(77));
    CR_CHECK(ol::cr::stash::is_detached(key));
    for (uint8_t byte : out_buf) CR_CHECK_EQ(byte, 0);
    CR_CHECK_EQ(g_orig_reinst_calls.size(), 0u);
}

void test_V_1029_2() {
    std::fprintf(stderr, "V-1029-2\n");
    reset_state();

    int a1 = 1, a4 = 4, a5 = 5;
    uint8_t out_buf[16] = {};
    g_orig_reinst_ret = reinterpret_cast<void*>(0xDEAD);
    auto fn = g_exports.find_by_ordinal<ReinstFn>(1029);
    void* r = fn(&a1, out_buf, nullptr, &a4, &a5);

    CR_CHECK(r == reinterpret_cast<void*>(0xDEAD));
    CR_CHECK_EQ(g_orig_reinst_calls.size(), 1u);
    CR_CHECK(g_orig_reinst_calls[0].source == nullptr);
}

void test_V_1154_1() {
    std::fprintf(stderr, "V-1154-1\n");
    reset_state();

    int32_t out[2] = {};
    auto fn = g_exports.find_by_ordinal<FindDropFn>(1154);
    void* r = fn(nullptr, out, nullptr, 0, 0, 0, 0);
    CR_CHECK(r == nullptr);
}

void test_V_1154_2() {
    std::fprintf(stderr, "V-1154-2\n");
    reset_state();

    int ctx = 1;
    int32_t out[2] = {};
    g_orig_find_drop_ret = reinterpret_cast<void*>(0xBEEF);
    auto fn = g_exports.find_by_ordinal<FindDropFn>(1154);
    void* r = fn(&ctx, out, nullptr, 7, 1, 2, 3);
    CR_CHECK(r == reinterpret_cast<void*>(0xBEEF));
    CR_CHECK_EQ(g_orig_find_drop_calls.size(), 1u);
    CR_CHECK(g_orig_find_drop_calls[0].hint == nullptr);
}

void test_V_1154_3() {
    std::fprintf(stderr, "V-1154-3\n");
    reset_state();

    int ctx = 1;
    int32_t out[2] = {};
    int32_t hint[2] = {5, 6};
    g_collision_ret = 0;
    g_orig_find_drop_ret = reinterpret_cast<void*>(0xBEEF);

    auto fn = g_exports.find_by_ordinal<FindDropFn>(1154);
    void* r = fn(&ctx, out, hint, 7, 1, 2, 3);
    CR_CHECK(r == reinterpret_cast<void*>(0xBEEF));
    CR_CHECK_EQ(g_collision_calls.size(), 1u);
    CR_CHECK_EQ(g_collision_calls[0].x, 5);
    CR_CHECK_EQ(g_collision_calls[0].y, 6);
    CR_CHECK_EQ(g_collision_calls[0].mask, 2u | static_cast<uint32_t>(CONST_DROP_EXTRA_COLL_MASK));
    CR_CHECK_EQ(g_orig_find_drop_calls.size(), 1u);
    CR_CHECK(g_orig_find_drop_calls[0].hint == hint);
}

void test_V_1154_4() {
    std::fprintf(stderr, "V-1154-4\n");
    reset_state();

    int ctx = 1;
    int32_t out[2] = {0, 0};
    int32_t hint[2] = {5, 6};
    g_collision_ret = 1;
    int dummy_ret = 1;
    g_free_spot_result = {&dummy_ret, 7, 6};

    auto fn = g_exports.find_by_ordinal<FindDropFn>(1154);
    void* r = fn(&ctx, out, hint, 7, 1, 2, 3);
    CR_CHECK(r == &dummy_ret);
    CR_CHECK_EQ(g_free_spot_calls.size(), 1u);
    CR_CHECK_EQ(g_free_spot_calls[0].a, 0);
    CR_CHECK_EQ(g_free_spot_calls[0].b, 1);
    CR_CHECK_EQ(g_free_spot_calls[0].mask, 1u | static_cast<uint32_t>(CONST_DROP_EXTRA_COLL_MASK));
    CR_CHECK_EQ(g_free_spot_calls[0].flagsB, 2);
    CR_CHECK_EQ(g_free_spot_calls[0].c, 0);
    CR_CHECK_EQ(g_free_spot_calls[0].d, 50);
    CR_CHECK_EQ(g_free_spot_calls[0].e, 1);
    CR_CHECK_EQ(out[0], 7);
    CR_CHECK_EQ(out[1], 6);
    CR_CHECK_EQ(g_orig_find_drop_calls.size(), 0u);
}

void test_V_1154_5() {
    std::fprintf(stderr, "V-1154-5\n");
    reset_state();

    int ctx = 1;
    int32_t out[2] = {99, 88};
    int32_t hint[2] = {5, 6};
    g_collision_ret = 1;
    g_free_spot_result = {nullptr, 0, 0};

    auto fn = g_exports.find_by_ordinal<FindDropFn>(1154);
    void* r = fn(&ctx, out, hint, 7, 1, 2, 3);
    CR_CHECK(r == nullptr);
    CR_CHECK_EQ(out[0], 99);
    CR_CHECK_EQ(out[1], 88);
}

void test_V_1122_1() {
    std::fprintf(stderr, "V-1122-1\n");
    reset_state();
    g_mod_debug_disabled = true;
    g_translated_paths = 0;
    auto fn = g_exports.find_by_ordinal<ToggleFn>(1122);
    CR_CHECK_EQ(fn(), false);
    CR_CHECK_EQ(g_translated_paths, 0);
}

void test_V_1122_2() {
    std::fprintf(stderr, "V-1122-2\n");
    reset_state();
    g_debug_disabled = 1;
    g_translated_paths = 0;
    auto fn = g_exports.find_by_ordinal<ToggleFn>(1122);
    CR_CHECK_EQ(fn(), false);
    CR_CHECK_EQ(g_translated_paths, 0);

    g_debug_disabled = 0x100;
    CR_CHECK_EQ(fn(), true);
    CR_CHECK_EQ(g_translated_paths, 1);
}

void test_V_1122_3() {
    std::fprintf(stderr, "V-1122-3\n");
    reset_state();
    g_translated_paths = 0;
    auto fn = g_exports.find_by_ordinal<ToggleFn>(1122);
    CR_CHECK_EQ(fn(), true);
    CR_CHECK_EQ(g_translated_paths, 1);
}

void test_V_1122_4() {
    std::fprintf(stderr, "V-1122-4\n");
    reset_state();
    g_translated_paths = 5;
    auto fn = g_exports.find_by_ordinal<ToggleFn>(1122);
    CR_CHECK_EQ(fn(), false);
    CR_CHECK_EQ(g_translated_paths, 0);
}

void test_V_1122_5() {
    std::fprintf(stderr, "V-1122-5\n");
    reset_state();
    // Need to re-register with absent toggle binding
    ol::cr::Bindings b = make_bindings();
    // Overwrite with null to simulate absent
    b.set_var("game.var.translated_unit_paths", nullptr);
    ol::cr::ExportTable t;
    ol_cr_register_world(t.get(), b.get());

    auto* fn = t.find_by_ordinal<ToggleFn>(1122);
    CR_CHECK_EQ(fn(), false);

    // Restore original registration
    ol::cr::Bindings b2 = make_bindings();
    ol_cr_register_world(g_exports.get(), b2.get());
}

void test_null_core_callbacks() {
    std::fprintf(stderr, "null core callbacks\n");
    reset_state();
    ol::cr::Bindings b = make_bindings();
    for (const char* name : {"core.debug.mod_disabled_debug", "core.reload.on_game_created",
                             "core.reload.on_regions_releasing", "core.reload.room_flags",
                             "core.reload.suppress_room_population", "core.herald.forget_game"})
        b.set_fn(name, nullptr);
    ol::cr::ExportTable t;
    ol_cr_register_world(t.get(), b.get());

    uint8_t game[GAME_SIZE] = {};
    int32_t dt_count = 0;
    uint8_t dt[8] = {};
    std::memcpy(dt + OFF_DT_SU_COUNT, &dt_count, 4);
    g_data_tables_ret = dt;
    t.find_by_ordinal<InitRegionsFn>(1156)(game);
    CR_CHECK(g_build_regions_called);
    CR_CHECK(g_on_game_created.empty());

    void* regions;
    std::memcpy(&regions, game + OFF_GAME_REGIONS, sizeof(void*));
    CR_CHECK(regions != nullptr);
    t.find_by_ordinal<FreeRegionsFn>(1157)(7, regions);
    CR_CHECK(g_free_regions_called);
    CR_CHECK(g_free_regions_regions == regions);
    CR_CHECK(g_on_regions_releasing.empty());
    CR_CHECK(g_herald_forget_game.empty());

    int act = 1, room = 2, a3 = 3, a4 = 4;
    g_orig_alloc_ret = reinterpret_cast<void*>(0xBEEF);
    void* r = t.find_by_ordinal<AllocRoomFn>(1166)(&act, &room, &a3, &a4, 10, 1);
    CR_CHECK(r == reinterpret_cast<void*>(0xBEEF));
    CR_CHECK_EQ(g_orig_alloc_calls.size(), 1u);
    CR_CHECK_EQ(g_orig_alloc_calls[0].flags, 1u);

    g_suppress_population = true;
    t.find_by_ordinal<PopulateFn>(1167)(&act, &room);
    CR_CHECK(g_orig_populate_called);

    g_mod_debug_disabled = true;
    CR_CHECK_EQ(t.find_by_ordinal<ToggleFn>(1122)(), true);
    CR_CHECK_EQ(g_translated_paths, 1);

    ol::cr::Bindings b2 = make_bindings();
    ol_cr_register_world(g_exports.get(), b2.get());
}

void test_outdoor_grids_are_inline() {
    reset_state();
    FakeLevel lev;
    auto* shrines = g_exports.find_by_ordinal<ShrinesFn>(1351);
    shrines(lev.ptr(), 1);
    auto* preset = g_exports.find_by_ordinal<RandPresetFn>(1352);
    preset(0, lev.ptr(), 5, 0);
    auto* waypoint = g_exports.find_by_ordinal<WaypointFn>(1354);
    waypoint(0, lev.ptr());
    CR_CHECK_EQ(g_stray_grid_calls, 0);
}

void test_outdoor_unbound_binding() {
    for (const ol_cr_required_binding_t* r = ol_cr_world_required;
         std::strcmp(r->name, "game.field.level_record.act") != 0; ++r) {
        reset_state();
        ol::cr::Bindings b = make_bindings(true, r->name);
        ol::cr::ExportTable t;
        ol_cr_register_world(t.get(), b.get());

        FakeLevel lev;
        lev.set_size(64, 48);
        const uint64_t seed = lev.get_seed();

        t.find_by_ordinal<ShrinesFn>(1351)(lev.ptr(), 4);
        CR_CHECK_EQ(t.find_by_ordinal<RandPresetFn>(1352)(0, lev.ptr(), 5, 0), 0u);
        CR_CHECK_EQ(t.find_by_ordinal<PresetGroupFn>(1353)(0, lev.ptr(), 5, 0, 0, 0), 0u);
        t.find_by_ordinal<WaypointFn>(1354)(0, lev.ptr());
        int a1 = 0;
        t.find_by_ordinal<GenOutdoorFn>(1350)(&a1, nullptr);

        CR_CHECK(g_orig_gen_called);
        CR_CHECK_EQ(lev.get_seed(), seed);
        CR_CHECK_EQ(g_stray_grid_calls, 0);
        CR_CHECK(!g_preset_record_called);
        CR_CHECK(g_preset_test_calls.empty());
        CR_CHECK(g_preset_place_calls.empty());
        CR_CHECK_EQ(g_log_lines.size(), 1u);
        CR_CHECK(!g_log_lines.empty() && g_log_lines[0].find(r->name) != std::string::npos);
    }
    ol::cr::Bindings b = make_bindings();
    ol_cr_register_world(g_exports.get(), b.get());
}

template <typename Run>
void check_skipped_without(const char* field, Run run) {
    reset_state();
    ol::cr::Bindings b = make_bindings(true, field);
    ol::cr::ExportTable t;
    ol_cr_register_world(t.get(), b.get());
    run(t);
    run(t);
    CR_CHECK_EQ(g_log_lines.size(), 1u);
    CR_CHECK(!g_log_lines.empty() && g_log_lines[0].find(field) != std::string::npos);
}

void test_unbound_fields_are_never_used() {
    uint8_t game[GAME_SIZE] = {};
    uint8_t unit[UNIT_SIZE] = {};
    uint8_t odata[ODATA_SIZE] = {};
    void* dp = odata;
    std::memcpy(unit + OFF_UNIT_DATA, &dp, sizeof(void*));
    const uint8_t zeros[GAME_SIZE] = {};
    uint8_t unit_before[UNIT_SIZE];
    std::memcpy(unit_before, unit, UNIT_SIZE);

    check_skipped_without("game.field.level_record.act", [](ol::cr::ExportTable& t) {
        CR_CHECK_EQ(t.find_by_ordinal<GetActFn>(1155)(100, 5), 0);
    });
    for (const char* name : {"game.field.game.monster_regions", "game.field.game.game_version",
                             "game.field.data_tables.superunique_count"}) {
        check_skipped_without(name, [&](ol::cr::ExportTable& t) {
            t.find_by_ordinal<InitRegionsFn>(1156)(game);
            CR_CHECK(!g_build_regions_called);
        });
    }
    CR_CHECK(std::memcmp(game, zeros, GAME_SIZE) == 0);

    for (const char* name : {"game.field.unit.data", "game.field.object_data.interact_type",
                             "game.field.object_data.interact_type_high"}) {
        check_skipped_without(name, [&](ol::cr::ExportTable& t) {
            t.find_by_ordinal<SetInteractFn>(1158)(unit, 4660);
        });
    }
    for (const char* name : {"game.field.object_data.portal_state", "game.field.unit.warp_dest_level",
                             "game.field.unit.warp_target_x"}) {
        check_skipped_without(name, [&](ol::cr::ExportTable& t) {
            g_client_units.clear();
            g_client_units.push_back({static_cast<int32_t>(CONST_UNIT_KIND_OBJECT), 0, unit});
            const uint8_t msg[14] = {96, 7, 44, 1};
            t.find_by_ordinal<HandleWarpFn>(1159)(msg);
        });
    }
    for (const char* name : {"game.field.player_data.name", "game.field.unit.id"}) {
        check_skipped_without(name, [&](ol::cr::ExportTable& t) {
            t.find_by_ordinal<SendLinkFn>(1160)(game, nullptr, 41, 42, 300, 10, 20);
            CR_CHECK(!g_send_called);
        });
    }
    for (const char* name : {"game.field.unit.warp_target_y", "game.field.unit.portal_flag"}) {
        check_skipped_without(name, [](ol::cr::ExportTable& t) {
            const uint8_t msg[81] = {130};
            t.find_by_ordinal<HandleLinkFn>(1161)(msg);
            CR_CHECK(g_link_calls.empty());
        });
    }
    CR_CHECK(std::memcmp(unit, unit_before, UNIT_SIZE) == 0);
    CR_CHECK(std::memcmp(odata, zeros, ODATA_SIZE) == 0);

    ol::cr::Bindings b = make_bindings();
    ol_cr_register_world(g_exports.get(), b.get());
}

} // anonymous namespace

int main() {
    // Initial registration
    ol::cr::Bindings b = make_bindings();
    ol_cr_register_world(g_exports.get(), b.get());

    CR_CHECK_EQ(g_exports.count(), 18u);

    test_V_1155_1();
    test_V_1155_2();
    test_V_1155_3();
    test_V_1155_4();
    test_get_act_reads_single_byte();
    test_V_1156_1();
    test_V_1156_2();
    test_V_1156_3();
    test_V_1156_4();
    test_V_1157_1();
    test_V_1157_2();
    test_V_1166_1();
    test_V_1167_1();
    test_V_1167_2();
    test_V_1350_1();
    test_V_1350_2();
    test_V_1350_3();
    test_V_1350_4();
    test_V_1351_1();
    test_V_1351_2();
    test_V_1351_3();
    test_V_1351_4();
    test_V_1351_5();
    test_V_1352_1();
    test_V_1352_2();
    test_V_1352_3();
    test_V_1353_1();
    test_V_1353_2();
    test_V_1354_1();
    test_V_1354_2();
    test_V_1354_3();
    test_V_1354_4();
    test_V_1354_5();
    test_V_1354_6();
    test_V_1354_7();
    test_V_1354_8();
    test_outdoor_grids_are_inline();
    test_outdoor_unbound_binding();
    test_unbound_fields_are_never_used();
    test_V_1158_1();
    test_V_1159_1();
    test_V_1159_2();
    test_V_1159_3();
    test_V_1160_1();
    test_V_1160_2();
    test_V_1160_3();
    test_V_1160_4();
    test_V_1160_5();
    test_V_1160_fallback_1241_and_null_guard();
    test_V_1161_1();
    test_V_1161_2();
    test_V_1161_3();
    test_V_1028_1();
    test_V_1028_2();
    test_V_1028_3();
    test_V_1029_1();
    test_V_1029_2();
    test_V_1154_1();
    test_V_1154_2();
    test_V_1154_3();
    test_V_1154_4();
    test_V_1154_5();
    test_V_1122_1();
    test_V_1122_2();
    test_V_1122_3();
    test_V_1122_4();
    test_V_1122_5();
    test_null_core_callbacks();

    std::fprintf(stderr, "\n%d tests, %d failed\n",
                 cr_test::g_tests_run, cr_test::g_tests_failed);

    return cr_test::g_tests_failed ? 1 : 0;
}
