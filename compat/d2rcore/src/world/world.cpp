/*
 * world.cpp — Group 13: World, levels and units (18 exports).
 *
 * Clean-room implementation from docs/specs/d2rcore-compat/world.md.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_field.hpp"
#include "openloader/compat/d2rcore_record.hpp"
#include "stash_state.hpp"
#include "openloader/compat/d2rcore_unit_inline.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
static inline void RaiseFailFastException(void*, void*, unsigned) {}
static inline void TerminateProcess(void*, unsigned) { std::abort(); }
static inline void* GetCurrentProcess() { return nullptr; }
#endif

// Layout fields and constants of exports 1350-1354: start-up requires them, and each export re-checks before use.
#define OL_CR_OUTDOOR_NEEDS \
    {"game.field.level.outdoor", OL_CR_BIND_FIELD}, \
    {"game.field.level.seed", OL_CR_BIND_FIELD}, \
    {"game.field.level.size_x", OL_CR_BIND_FIELD}, \
    {"game.field.level.size_y", OL_CR_BIND_FIELD}, \
    {"game.field.level.id", OL_CR_BIND_FIELD}, \
    {"game.field.level.generator", OL_CR_BIND_FIELD}, \
    {"game.field.level_links.target", OL_CR_BIND_FIELD}, \
    {"game.field.outdoor.width_cells", OL_CR_BIND_FIELD}, \
    {"game.field.outdoor.height_cells", OL_CR_BIND_FIELD}, \
    {"game.field.outdoor.main_grid", OL_CR_BIND_FIELD}, \
    {"game.field.outdoor.mark_grid", OL_CR_BIND_FIELD}, \
    {"game.const.seed_multiplier", OL_CR_BIND_CONST}, \
    {"game.const.outdoor_min_level_size", OL_CR_BIND_CONST}, \
    {"game.const.outdoor_cell_shift", OL_CR_BIND_CONST}, \
    {"game.const.grid_op_or", OL_CR_BIND_CONST}, \
    {"game.const.grid_blocked_mask", OL_CR_BIND_CONST}, \
    {"game.const.grid_preset_anchor", OL_CR_BIND_CONST}, \
    {"game.const.grid_shrine_taken", OL_CR_BIND_CONST}, \
    {"game.const.mark_shrine_0", OL_CR_BIND_CONST}, \
    {"game.const.mark_shrine_1", OL_CR_BIND_CONST}, \
    {"game.const.mark_shrine_2", OL_CR_BIND_CONST}, \
    {"game.const.mark_shrine_3", OL_CR_BIND_CONST}, \
    {"game.const.grid_waypoint_ground", OL_CR_BIND_CONST}, \
    {"game.const.grid_waypoint_taken", OL_CR_BIND_CONST}, \
    {"game.const.mark_waypoint", OL_CR_BIND_CONST}, \
    {"game.const.mark_waypoint_linked", OL_CR_BIND_CONST}, \
    {"game.const.mark_exit_link_base", OL_CR_BIND_CONST}, \
    {"game.const.mark_exit_link_default", OL_CR_BIND_CONST}, \
    {"game.const.level_special_waypoint", OL_CR_BIND_CONST}, \
    {"game.const.level_special_waypoint_link", OL_CR_BIND_CONST}, \
    {"game.const.exit_link_count", OL_CR_BIND_CONST}, \
    {"game.const.preset_anywhere_flags", OL_CR_BIND_CONST},

static const ol_cr_required_binding_t kOutdoorNeeds[] = {OL_CR_OUTDOOR_NEEDS {nullptr, OL_CR_BIND_FIELD}};

// Start-up also requires the fields of the exports that have no original to fall back on.
extern "C" const ol_cr_required_binding_t ol_cr_world_required[] = {
    OL_CR_OUTDOOR_NEEDS
    {"game.field.level_record.act", OL_CR_BIND_FIELD},
    {"game.field.game.monster_regions", OL_CR_BIND_FIELD},
    {"game.field.game.game_version", OL_CR_BIND_FIELD},
    {"game.field.data_tables.superunique_count", OL_CR_BIND_FIELD},
    {"game.field.unit.id", OL_CR_BIND_FIELD},
    {"game.field.unit.data", OL_CR_BIND_FIELD},
    {"game.field.unit.warp_dest_level", OL_CR_BIND_FIELD},
    {"game.field.unit.warp_target_x", OL_CR_BIND_FIELD},
    {"game.field.unit.warp_target_y", OL_CR_BIND_FIELD},
    {"game.field.unit.portal_flag", OL_CR_BIND_FIELD},
    {"game.field.object_data.interact_type", OL_CR_BIND_FIELD},
    {"game.field.object_data.interact_type_high", OL_CR_BIND_FIELD},
    {"game.field.object_data.portal_state", OL_CR_BIND_FIELD},
    {"game.field.player_data.name", OL_CR_BIND_FIELD},
    /* The game's original of every wrapper export: with one unbound, the host does not attach. */
    {"game.fn.orig_AllocateActiveRoom", OL_CR_BIND_FN},
    {"game.fn.orig_CreateUnitClone", OL_CR_BIND_FN},
    {"game.fn.orig_FindGroundDropPosition", OL_CR_BIND_FN},
    {"game.fn.orig_GenerateOutdoorLevel", OL_CR_BIND_FN},
    {"game.fn.orig_PopulateRoomSpecialMonsters", OL_CR_BIND_FN},
    {"game.fn.orig_ReinstanceUnit", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FIELD},
};

namespace {

/* ── Binding cache (resolved once at registration) ───────────────────── */

struct WorldBindings {
    /* Functions (originals) */
    void* (*orig_AllocateActiveRoom)(void*, void*, void*, void*, uint32_t, uint32_t);
    void  (*orig_PopulateRoomSpecialMonsters)(void*, void*);
    void  (*orig_GenerateOutdoorLevel)(void*, void*);
    void* (*orig_FindGroundDropPosition)(void*, void*, const void*, int32_t, uint16_t, uint16_t, int32_t);
    void* (*orig_CreateUnitClone)(void*, void*, void*, void*, void*, uint8_t);
    void* (*orig_ReinstanceUnit)(void*, void*, void*, void*, void*);

    /* Game functions */
    void* (*get_level_record)(uint64_t, int32_t);
    void* (*get_data_tables)(int32_t);
    void  (*build_monster_regions)(void*);
    void  (*free_monster_regions)(uint32_t, void*);
    uint32_t (*outdoor_grid_get)(void*, int32_t, int32_t);
    void  (*outdoor_grid_alter)(void*, int32_t, int32_t, uint32_t, int32_t);
    void* (*get_level_links)(uint32_t, void*, int32_t);
    void* (*get_level_preset_record)(uint8_t, int32_t);
    int   (*outdoor_test_preset)(uint8_t, void*, int32_t, int32_t, int32_t, int32_t, int32_t);
    void  (*outdoor_place_preset)(uint8_t, void*, int32_t, int32_t, int32_t, int32_t, uint8_t);
    void* (*server_find_unit)(void*, int32_t, uint32_t);
    void* (*client_find_unit)(uint32_t, int32_t);
    int32_t (*portal_owner_id)(void*);
    void* (*get_player_data)(void*);
    int   (*unit_has_state)(void*, int32_t);
    void* (*get_state_stat_list)(void*, int32_t);
    int32_t (*get_stat_in_list)(uint8_t, void*, uint32_t, uint32_t);
    void  (*send_to_client)(void*, const void*, int32_t);
    void  (*set_portal_owner_name)(void*, const void*);
    void  (*client_link_portal_owner)(uint32_t, uint32_t, uint32_t);
    int   (*collision_at)(void*, int32_t, int32_t, uint32_t);
    void* (*find_free_spot_near)(void*, void*, int32_t, int32_t, uint32_t, uint16_t, int32_t, int32_t, int32_t);

    /* Fields (offsets) */
    ol::cr::Field f_level_record_act;
    ol::cr::Field f_game_monster_regions;
    ol::cr::Field f_game_superunique_spawned;
    std::atomic<bool> warned_superunique_spawned_unbound;
    ol::cr::Field f_game_game_version;
    ol::cr::Field f_data_tables_superunique_count;
    ol::cr::Field f_level_seed;
    ol::cr::Field f_level_outdoor;
    ol::cr::Field f_level_size_x;
    ol::cr::Field f_level_size_y;
    ol::cr::Field f_level_generator;
    ol::cr::Field f_level_id;
    ol::cr::Field f_outdoor_width_cells;
    ol::cr::Field f_outdoor_height_cells;
    ol::cr::Field f_outdoor_main_grid;
    ol::cr::Field f_outdoor_mark_grid;
    const char* unbound_outdoor;
    std::atomic<bool> warned_outdoor_unbound;
    ol::cr::Field f_unit_id;
    ol::cr::Field f_unit_data;
    ol::cr::Field f_unit_instance_key;
    ol::cr::Field f_unit_warp_dest_level;
    ol::cr::Field f_unit_warp_target_x;
    ol::cr::Field f_unit_warp_target_y;
    ol::cr::Field f_unit_portal_flag;
    ol::cr::Field f_object_data_interact_type;
    ol::cr::Field f_object_data_interact_type_high;
    ol::cr::Field f_object_data_portal_state;
    ol::cr::Field f_player_data_name;
    ol::cr::Field f_drlg_room_level;
    ol::cr::Field f_level_links_target;

    /* Constants */
    intptr_t c_act_count;
    intptr_t c_seed_multiplier;
    intptr_t c_outdoor_min_level_size;
    intptr_t c_outdoor_cell_shift;
    intptr_t c_grid_op_or;
    intptr_t c_grid_blocked_mask;
    intptr_t c_grid_preset_anchor;
    intptr_t c_grid_shrine_taken;
    intptr_t c_mark_shrine[4];
    intptr_t c_grid_waypoint_ground;
    intptr_t c_grid_waypoint_taken;
    intptr_t c_mark_waypoint;
    intptr_t c_mark_waypoint_linked;
    intptr_t c_mark_exit_link_base;
    intptr_t c_mark_exit_link_default;
    intptr_t c_level_special_waypoint;
    intptr_t c_level_special_waypoint_link;
    intptr_t c_exit_link_count;
    intptr_t c_preset_anywhere_flags;
    intptr_t c_unit_kind_player;
    intptr_t c_unit_kind_object;
    intptr_t c_portal_state_mask;
    intptr_t c_state_portal_flag;
    intptr_t c_stat_portal_flag;
    intptr_t c_state_shared_stash;
    intptr_t c_drop_extra_collision_mask;

    /* Variables (pointers) */
    void* v_translated_unit_paths;
    void* v_debug_disabled;
    bool  v_translated_unit_paths_present;

    /* Core interfaces */
    void  (*core_log_error)(const char*);
    bool  (*core_debug_mod_disabled_debug)();
    void  (*core_reload_on_game_created)(void*);
    void  (*core_reload_on_regions_releasing)(void*);
    uint32_t (*core_reload_room_flags)(void*, void*, uint32_t);
    bool  (*core_reload_suppress_room_population)(void*, void*);
    void  (*core_herald_forget_game)(void*);
};

WorldBindings g_wb{};

/* ── Field access helpers ────────────────────────────────────────────── */

template <typename T>
T& fld(const void* base, const ol::cr::Field& field) {
    return *reinterpret_cast<T*>(ol::cr::field_at(base, field));
}

ol::cr::UnboundLog g_unbound;

bool fields_ready(const char* exportName, std::initializer_list<ol::cr::Field> fields) {
    return g_unbound.ready(exportName, fields, g_wb.core_log_error);
}

bool outdoor_ready(const char* exportName) {
    if (!g_wb.unbound_outdoor) return true;
    if (!g_wb.warned_outdoor_unbound.exchange(true) && g_wb.core_log_error) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "%s: %s is unbound; the outdoor checks and placement are skipped.",
                      exportName, g_wb.unbound_outdoor);
        g_wb.core_log_error(buf);
    }
    return false;
}

/* ── §0.1.3 OutdoorFatal ────────────────────────────────────────────── */

[[noreturn]] void OutdoorFatal(const char* reason, uint64_t detail) {
    char buf[256];
    const char* r = reason ? reason : "an unknown error occurred";
    std::snprintf(buf, sizeof(buf),
                  "Outdoor map generation stopped because %s (detail=%" PRIu64 ").",
                  r, detail);
    // The spec says truncate to 255 characters. snprintf already does that for
    // a 256-byte buffer (255 chars + NUL).
    if (g_wb.core_log_error)
        g_wb.core_log_error(buf);
    ol::cr::record::fatal(0, buf);

    RaiseFailFastException(nullptr, nullptr, 0);
    TerminateProcess(GetCurrentProcess(), 13);
    std::abort(); // unreachable
}

/* ── §0.1.1 Level seed draw ─────────────────────────────────────────── */

uint32_t draw(void* level) {
    uint64_t s = fld<uint64_t>(level, g_wb.f_level_seed);
    uint64_t lo = s & 0xFFFFFFFFu;
    uint64_t hi = s >> 32;
    uint64_t sp = lo * static_cast<uint64_t>(g_wb.c_seed_multiplier) + hi;
    fld<uint64_t>(level, g_wb.f_level_seed) = sp;
    return static_cast<uint32_t>(sp & 0xFFFFFFFFu);
}

/* ── §0.1.4 Bound(h) ────────────────────────────────────────────────── */

uint64_t Bound(uint32_t h) {
    return (static_cast<uint64_t>((0xFFFFFFFFu - h) >> 1)) & 0x1FFFFFFFu;
}

/* ── §0.1.4 OutdoorDims ─────────────────────────────────────────────── */

struct Dims { int32_t W; int32_t H; uint64_t C; };

Dims OutdoorDims(void* level) {
    if (!level) OutdoorFatal("the level is null", 0);
    void* outdoor = fld<void*>(level, g_wb.f_level_outdoor);
    if (!outdoor) OutdoorFatal("the outdoor layout is null", 0);

    int32_t H = fld<int32_t>(outdoor, g_wb.f_outdoor_height_cells);
    int32_t W = fld<int32_t>(outdoor, g_wb.f_outdoor_width_cells);
    if (!(H > 1 && W > 1))
        OutdoorFatal("the outdoor dimensions are too small to contain the map border", 0);

    uint64_t uH = static_cast<uint64_t>(static_cast<uint32_t>(H));
    uint64_t uWH = static_cast<uint64_t>(static_cast<uint32_t>(W)) *
                   static_cast<uint64_t>(static_cast<uint32_t>(H));
    if (!(uH < (1ull << 30) && uWH <= Bound(static_cast<uint32_t>(H))))
        OutdoorFatal("the game grid allocation would overflow", uWH);

    uint64_t C = static_cast<uint64_t>(W - 2) * static_cast<uint64_t>(H - 2);
    if (C >= (1ull << 32))
        OutdoorFatal("the outdoor coordinate count is outside the game's random-number range", C);

    return {W, H, C};
}

/* ── §0.1.5 ShuffledInterior ────────────────────────────────────────── */

struct Coord { int32_t x; int32_t y; };

Coord* ShuffledInterior(void* level, const Dims& dims) {
    uint64_t C = dims.C;
    Coord* list = static_cast<Coord*>(std::malloc(C * sizeof(Coord)));
    if (!list) OutdoorFatal("coordinate storage could not be allocated", C);

    uint64_t idx = 0;
    for (int32_t y = 1; y <= dims.H - 2; ++y)
        for (int32_t x = 1; x <= dims.W - 2; ++x)
            list[idx++] = {x, y};

    if (idx != C) {
        uint64_t appended = idx;
        std::free(list);
        OutdoorFatal("the coordinate fill count does not match", appended);
    }

    uint32_t Ci = static_cast<uint32_t>(C);
    for (uint32_t n = 0; n < Ci; ++n) {
        uint32_t i = draw(level) % Ci;
        uint32_t j = draw(level) % Ci;
        Coord tmp = list[i];
        list[i] = list[j];
        list[j] = tmp;
    }
    return list;
}

/* ── §0.1.6 PlacePresetAnywhere ─────────────────────────────────────── */

uint32_t PlacePresetAnywhere(uint32_t ctx, void* level, int32_t presetId,
                             int32_t a4, int32_t a5, int32_t a6,
                             const Dims& dims) {
    if (dims.C == 0) return 0;
    Coord* list = ShuffledInterior(level, dims);
    uint32_t Ci = static_cast<uint32_t>(dims.C);
    uint8_t ctx8 = static_cast<uint8_t>(ctx);
    for (uint32_t n = 0; n < Ci; ++n) {
        int32_t x = list[n].x;
        int32_t y = list[n].y;
        if (g_wb.outdoor_test_preset(ctx8, level, x, y, presetId, a5, a6)) {
            g_wb.outdoor_place_preset(ctx8, level, x, y, presetId, a4, 0);
            std::free(list);
            return 1;
        }
    }
    std::free(list);
    return 0;
}

/* ── Outdoor grid helpers ────────────────────────────────────────────── */

// The grids are stored inline in the outdoor layout.
void* outdoor_grid(void* level, const ol::cr::Field& grid) {
    return ol::cr::field_at(fld<void*>(level, g_wb.f_level_outdoor), grid);
}

uint32_t cell(void* grid, int32_t x, int32_t y) {
    return g_wb.outdoor_grid_get(grid, x, y);
}

void mark(void* grid, int32_t x, int32_t y, uint32_t bits) {
    g_wb.outdoor_grid_alter(grid, x, y, bits,
                            static_cast<int32_t>(g_wb.c_grid_op_or));
}

/* ── Export implementations ──────────────────────────────────────────── */

/* §2.1 — 1155 */
uint8_t WORLD_GetActFromLevelId(uint64_t bankArg, int32_t levelId) {
    if (!fields_ready("GetActFromLevelId", {g_wb.f_level_record_act})) return 0;
    if (levelId < 1 || levelId > 65535) return 0;
    void* rec = g_wb.get_level_record(bankArg, levelId);
    if (!rec) return 0;
    uint8_t act = fld<uint8_t>(rec, g_wb.f_level_record_act);
    if (static_cast<intptr_t>(act) < g_wb.c_act_count)
        return act;
    return 0;
}

/* §3.1 — 1156 */
void WORLD_InitializeGameMonsterRegions(void* game) {
    if (!fields_ready("InitializeGameMonsterRegions",
                      {g_wb.f_game_monster_regions, g_wb.f_game_game_version, g_wb.f_data_tables_superunique_count}))
        return;
    void** arr = static_cast<void**>(::operator new(65536 * sizeof(void*)));
    std::memset(arr, 0, 65536 * sizeof(void*));
    fld<void*>(game, g_wb.f_game_monster_regions) = arr;

    g_wb.build_monster_regions(game);

    void* tables = g_wb.get_data_tables(fld<uint8_t>(game, g_wb.f_game_game_version));
    int32_t n = fld<int32_t>(tables, g_wb.f_data_tables_superunique_count);
    if (n > 0 && g_wb.f_game_superunique_spawned.bound) {
        char* bitset = ol::cr::field_at(game, g_wb.f_game_superunique_spawned);
        std::memset(bitset, 0, static_cast<size_t>((n + 7) / 8));
    } else if (n > 0 && !g_wb.warned_superunique_spawned_unbound.exchange(true)) {
        if (g_wb.core_log_error)
            g_wb.core_log_error("InitializeGameMonsterRegions: game.field.game.superunique_spawned is unbound; "
                                "the superunique spawn flags were not cleared.");
    }

    if (g_wb.core_reload_on_game_created) g_wb.core_reload_on_game_created(game);
}

/* §3.2 — 1157 */
void WORLD_FreeMonsterRegions(uint32_t a1, void* regions) {
    if (g_wb.core_reload_on_regions_releasing) g_wb.core_reload_on_regions_releasing(regions);
    if (g_wb.core_herald_forget_game) g_wb.core_herald_forget_game(regions);
    g_wb.free_monster_regions(a1, regions);
    if (regions) ::operator delete(regions);
}

/* §4.1 — 1166 */
void* WORLD_AllocateActiveRoom(void* act, void* room, void* a3, void* a4,
                                uint32_t a5, uint32_t flags) {
    uint32_t flags2 = g_wb.core_reload_room_flags ? g_wb.core_reload_room_flags(act, room, flags) : flags;
    return g_wb.orig_AllocateActiveRoom(act, room, a3, a4, a5, flags2);
}

/* §4.2 — 1167 */
void WORLD_PopulateRoomSpecialMonsters(void* game, void* activeRoom) {
    if (g_wb.core_reload_suppress_room_population && g_wb.core_reload_suppress_room_population(game, activeRoom))
        return;
    g_wb.orig_PopulateRoomSpecialMonsters(game, activeRoom);
}

/* §5.1 — 1350 */
void WORLD_GenerateOutdoorLevel(void* a1, void* level) {
    if (!outdoor_ready("GenerateOutdoorLevel")) {
        g_wb.orig_GenerateOutdoorLevel(a1, level);
        return;
    }
    if (!level) OutdoorFatal("the level is null", 0);
    void* outdoor = fld<void*>(level, g_wb.f_level_outdoor);
    if (!outdoor) OutdoorFatal("the outdoor layout is null", 0);

    int32_t sx = fld<int32_t>(level, g_wb.f_level_size_x);
    int32_t sy = fld<int32_t>(level, g_wb.f_level_size_y);
    int32_t minSize = static_cast<int32_t>(g_wb.c_outdoor_min_level_size);
    if (!(sy > minSize && sx > minSize))
        OutdoorFatal("the outdoor dimensions are too small to contain the map border", 0);

    uint32_t shift = static_cast<uint32_t>(g_wb.c_outdoor_cell_shift);
    uint64_t W = static_cast<uint64_t>(static_cast<uint32_t>(sx) >> shift);
    uint64_t H = static_cast<uint64_t>(static_cast<uint32_t>(sy) >> shift);
    uint64_t WH = W * H;
    if (WH > Bound(static_cast<uint32_t>(H)))
        OutdoorFatal("the game grid allocation would overflow", WH);

    uint64_t C = (H - 2) * (W - 2);
    if (C >= (1ull << 32))
        OutdoorFatal("the outdoor coordinate count is outside the game's random-number range", C);

    g_wb.orig_GenerateOutdoorLevel(a1, level);
}

/* §5.2 — 1351 */
void WORLD_PlaceOutdoorShrines(void* level, int32_t count) {
    if (!outdoor_ready("PlaceOutdoorShrines")) return;
    Dims dims = OutdoorDims(level);

    uint32_t k = draw(level) & 3;
    if (dims.C == 0) return;

    Coord* list = ShuffledInterior(level, dims);
    uint32_t Ci = static_cast<uint32_t>(dims.C);
    int32_t remaining = count;

    void* main_grid = outdoor_grid(level, g_wb.f_outdoor_main_grid);
    void* mark_grid = outdoor_grid(level, g_wb.f_outdoor_mark_grid);

    for (uint32_t n = 0; n < Ci; ++n) {
        int32_t x = list[n].x;
        int32_t y = list[n].y;
        uint32_t f = cell(main_grid, x, y);
        if (remaining > 0 && (f & static_cast<uint32_t>(g_wb.c_grid_blocked_mask)) == 0) {
            mark(mark_grid, x, y, static_cast<uint32_t>(g_wb.c_mark_shrine[k]));
            mark(main_grid, x, y, static_cast<uint32_t>(g_wb.c_grid_shrine_taken));
            k = (k + 1) & 3;
            --remaining;
        }
    }
    std::free(list);
}

/* §5.3 — 1352 */
uint32_t WORLD_PlaceRandomOutdoorPreset(uint8_t ctx, void* level,
                                         int32_t presetId, int32_t a4) {
    if (!outdoor_ready("PlaceRandomOutdoorPreset")) return 0;
    Dims dims = OutdoorDims(level);
    g_wb.get_level_preset_record(ctx, presetId);

    if (dims.C == 0) return 0;

    Coord* list = ShuffledInterior(level, dims);
    uint32_t Ci = static_cast<uint32_t>(dims.C);

    void* main_grid = outdoor_grid(level, g_wb.f_outdoor_main_grid);

    static const int dx[] = {-1,  0, 0, 1, -1, 1,  1, -1};
    static const int dy[] = { 0, -1, 1, 0, -1, 1, -1,  1};

    for (uint32_t n = 0; n < Ci; ++n) {
        int32_t x = list[n].x;
        int32_t y = list[n].y;
        if (cell(main_grid, x, y) & static_cast<uint32_t>(g_wb.c_grid_preset_anchor)) {
            for (int d = 0; d < 8; ++d) {
                int32_t nx = x + dx[d];
                int32_t ny = y + dy[d];
                if (g_wb.outdoor_test_preset(ctx, level, nx, ny, presetId, 0, 0)) {
                    g_wb.outdoor_place_preset(ctx, level, nx, ny, presetId, a4, 0);
                    std::free(list);
                    return 1;
                }
            }
        }
    }

    uint32_t r = PlacePresetAnywhere(
        ctx, level, presetId, a4, 0,
        static_cast<int32_t>(g_wb.c_preset_anywhere_flags), dims);
    std::free(list);
    return r;
}

/* §5.4 — 1353 */
uint32_t WORLD_PlaceOutdoorPresetGroup(uint32_t ctx, void* level,
                                        int32_t presetId, int32_t a4,
                                        int32_t a5, int32_t a6) {
    if (!outdoor_ready("PlaceOutdoorPresetGroup")) return 0;
    Dims dims = OutdoorDims(level);
    return PlacePresetAnywhere(ctx, level, presetId, a4, a5, a6, dims);
}

/* §5.5 — 1354 */
void WORLD_PlaceOutdoorWaypoint(uint32_t ctx, void* level) {
    if (!outdoor_ready("PlaceOutdoorWaypoint")) return;
    Dims dims = OutdoorDims(level);

    void* main_grid = outdoor_grid(level, g_wb.f_outdoor_main_grid);
    void* mark_grid = outdoor_grid(level, g_wb.f_outdoor_mark_grid);

    int32_t levelId = fld<int32_t>(level, g_wb.f_level_id);
    if (levelId == static_cast<int32_t>(g_wb.c_level_special_waypoint)) {
        void* gen = fld<void*>(level, g_wb.f_level_generator);
        if (!gen)
            OutdoorFatal("the special waypoint has no level generator", 0);

        void* links = g_wb.get_level_links(
            ctx, gen, static_cast<int32_t>(g_wb.c_level_special_waypoint));
        if (!links)
            OutdoorFatal("the special waypoint has no visibility data", 0);

        int32_t exitCount = static_cast<int32_t>(g_wb.c_exit_link_count);
        int32_t targetLink = static_cast<int32_t>(g_wb.c_level_special_waypoint_link);

        uint32_t bit = static_cast<uint32_t>(g_wb.c_mark_exit_link_default);
        for (int32_t e = 0; e < exitCount; ++e) {
            int32_t target = fld<int32_t>(static_cast<int32_t*>(links) + e, g_wb.f_level_links_target);
            if (target == targetLink) {
                bit = 1u << (static_cast<uint32_t>(g_wb.c_mark_exit_link_base) + static_cast<uint32_t>(e));
                break;
            }
        }

        for (int32_t y = 0; y < dims.H; ++y) {
            for (int32_t x = 0; x < dims.W; ++x) {
                if ((cell(mark_grid, x, y) & bit) &&
                    (cell(main_grid, x, y) & static_cast<uint32_t>(g_wb.c_grid_waypoint_ground))) {
                    int32_t x1 = (x == 0) ? x + 1 : x;
                    int32_t x2 = (x1 == dims.W - 1) ? x1 - 1 : x1;
                    int32_t y1 = (y < 1) ? 1 : y;
                    int32_t y2 = (y1 == dims.H - 1) ? y1 - 1 : y1;
                    mark(mark_grid, x2, y2,
                         static_cast<uint32_t>(g_wb.c_mark_waypoint_linked));
                    mark(main_grid, x2, y2,
                         static_cast<uint32_t>(g_wb.c_grid_waypoint_taken));
                    return;
                }
            }
        }
    }

    if (dims.C == 0) return;
    Coord* list = ShuffledInterior(level, dims);
    uint32_t Ci = static_cast<uint32_t>(dims.C);
    for (uint32_t n = 0; n < Ci; ++n) {
        int32_t x = list[n].x;
        int32_t y = list[n].y;
        uint32_t f = cell(main_grid, x, y);
        if ((f & static_cast<uint32_t>(g_wb.c_grid_blocked_mask)) == 0) {
            mark(mark_grid, x, y, static_cast<uint32_t>(g_wb.c_mark_waypoint));
            mark(main_grid, x, y, static_cast<uint32_t>(g_wb.c_grid_waypoint_taken));
            std::free(list);
            return;
        }
    }
    std::free(list);
}

/* §6.2 — 1158 */
void WORLD_SetObjectInteraction16(void* object, uint64_t value) {
    if (!fields_ready("SetObjectInteraction16",
                      {g_wb.f_unit_data, g_wb.f_object_data_interact_type, g_wb.f_object_data_interact_type_high}))
        return;
    void* data = fld<void*>(object, g_wb.f_unit_data);
    fld<uint8_t>(data, g_wb.f_object_data_interact_type) =
        static_cast<uint8_t>(value & 0xFF);
    fld<uint8_t>(data, g_wb.f_object_data_interact_type_high) =
        static_cast<uint8_t>((value >> 8) & 0xFF);
}

/* §6.3 — 1159 */
void WORLD_HandleSetWarpDestination16(const uint8_t* message) {
    if (!fields_ready("HandleSetWarpDestination16",
                      {g_wb.f_unit_data, g_wb.f_object_data_interact_type, g_wb.f_object_data_interact_type_high,
                       g_wb.f_object_data_portal_state, g_wb.f_unit_warp_dest_level, g_wb.f_unit_warp_target_x,
                       g_wb.f_unit_warp_target_y}))
        return;
    uint32_t objId;
    std::memcpy(&objId, message + 4, 4);
    void* obj = g_wb.client_find_unit(objId,
                    static_cast<int32_t>(g_wb.c_unit_kind_object));
    if (!obj) return;

    uint16_t interact16;
    std::memcpy(&interact16, message + 2, 2);
    void* data = fld<void*>(obj, g_wb.f_unit_data);
    fld<uint8_t>(data, g_wb.f_object_data_interact_type) =
        static_cast<uint8_t>(interact16 & 0xFF);
    fld<uint8_t>(data, g_wb.f_object_data_interact_type_high) =
        static_cast<uint8_t>((interact16 >> 8) & 0xFF);

    uint8_t stateByte = message[1];
    fld<uint8_t>(data, g_wb.f_object_data_portal_state) |=
        stateByte & static_cast<uint8_t>(g_wb.c_portal_state_mask);

    uint16_t warpDest;
    std::memcpy(&warpDest, message + 12, 2);
    fld<uint16_t>(obj, g_wb.f_unit_warp_dest_level) = warpDest;

    if (warpDest != 0) {
        uint16_t tx, ty;
        std::memcpy(&tx, message + 8, 2);
        std::memcpy(&ty, message + 10, 2);
        fld<uint16_t>(obj, g_wb.f_unit_warp_target_x) = tx;
        fld<uint16_t>(obj, g_wb.f_unit_warp_target_y) = ty;
    }
}

/* §6.4 — 1160 */
void WORLD_SendLinkTownPortal16(void* game, void* client, uint32_t portalId,
                                 uint32_t twinId, uint16_t destLevel,
                                 uint16_t twinX, uint16_t twinY) {
    if (!fields_ready("SendLinkTownPortal16",
                      {g_wb.f_player_data_name, g_wb.f_unit_id, g_wb.f_game_game_version}))
        return;
    void* portal = g_wb.server_find_unit(game,
                       static_cast<int32_t>(g_wb.c_unit_kind_object), portalId);
    if (!portal) return;

    int32_t ownerId = g_wb.portal_owner_id(portal);
    void* owner = g_wb.server_find_unit(game,
                      static_cast<int32_t>(g_wb.c_unit_kind_player),
                      static_cast<uint32_t>(ownerId));
    if (!owner) return;

    void* pd = g_wb.get_player_data(owner);
    const char* name = &fld<char>(pd, g_wb.f_player_data_name);  // stored inline, not a pointer

    uint8_t msg[81];
    std::memset(msg, 0, 81);
    msg[0] = 130;

    uint32_t ownerUnitId = fld<uint32_t>(owner, g_wb.f_unit_id);
    std::memcpy(msg + 1, &ownerUnitId, 4);

    const size_t nameLen = static_cast<size_t>(std::find(name, name + 60, '\0') - name);
    std::memcpy(msg + 5, name, nameLen);

    std::memcpy(msg + 66, &portalId, 4);
    std::memcpy(msg + 70, &twinId, 4);
    std::memcpy(msg + 74, &destLevel, 2);
    std::memcpy(msg + 76, &twinX, 2);
    std::memcpy(msg + 78, &twinY, 2);

    uint8_t flag = 0;
    if (g_wb.unit_has_state(owner, static_cast<int32_t>(g_wb.c_state_portal_flag))) {
        void* list = g_wb.get_state_stat_list(
            owner, static_cast<int32_t>(g_wb.c_state_portal_flag));
        if (list && g_wb.get_stat_in_list) {
            uint8_t gv = fld<uint8_t>(game, g_wb.f_game_game_version);
            int32_t val = g_wb.get_stat_in_list(
                gv, list, static_cast<uint32_t>(g_wb.c_stat_portal_flag), 0u);
            flag = static_cast<uint8_t>(val);
        }
    }
    msg[80] = flag;

    g_wb.send_to_client(client, msg, 81);
}

/* §6.5 — 1161 */
void WORLD_HandleLinkTownPortal16(const uint8_t* message) {
    if (!fields_ready("HandleLinkTownPortal16",
                      {g_wb.f_unit_warp_target_x, g_wb.f_unit_warp_target_y, g_wb.f_unit_warp_dest_level,
                       g_wb.f_unit_portal_flag}))
        return;
    uint32_t portalObjId;
    std::memcpy(&portalObjId, message + 66, 4);
    void* p = g_wb.client_find_unit(portalObjId,
                  static_cast<int32_t>(g_wb.c_unit_kind_object));
    if (p) {
        g_wb.set_portal_owner_name(p, message + 5);
        uint16_t tx, ty, dl;
        std::memcpy(&tx, message + 76, 2);
        std::memcpy(&ty, message + 78, 2);
        std::memcpy(&dl, message + 74, 2);
        fld<uint16_t>(p, g_wb.f_unit_warp_target_x) = tx;
        fld<uint16_t>(p, g_wb.f_unit_warp_target_y) = ty;
        fld<uint16_t>(p, g_wb.f_unit_warp_dest_level) = dl;
        fld<uint8_t>(p, g_wb.f_unit_portal_flag) = message[80];
    }

    uint32_t twinObjId;
    std::memcpy(&twinObjId, message + 70, 4);
    if (twinObjId == 0xFFFFFFFFu) return;

    void* t = g_wb.client_find_unit(twinObjId,
                  static_cast<int32_t>(g_wb.c_unit_kind_object));
    if (t) {
        g_wb.set_portal_owner_name(t, message + 5);
        fld<uint8_t>(t, g_wb.f_unit_portal_flag) = message[80];
    }

    uint32_t ownerId;
    std::memcpy(&ownerId, message + 1, 4);
    g_wb.client_link_portal_owner(ownerId, portalObjId, twinObjId);
}

// A shared-stash tab body gets no client instance: it becomes a known tab body and its handle a detached entity.
static bool hide_tab_body_instance(void* source, void* out) {
    if (!source || !g_wb.unit_has_state(source, static_cast<int32_t>(g_wb.c_state_shared_stash)))
        return false;
    if (!fields_ready("CreateUnitClone", {g_wb.f_unit_id, g_wb.f_unit_instance_key}))
        return false;
    ol::cr::stash::note_tab_body(fld<uint32_t>(source, g_wb.f_unit_id));
    ol::cr::stash::detach_entity(fld<void*>(source, g_wb.f_unit_instance_key));
    ol::cr::unit_inline::mirror_result_clear(out);
    return true;
}

/* §7.1 — 1028 */
void* WORLD_CreateUnitClone(void* a1, void* out, void* a3, void* a4,
                             void* source, uint8_t a6) {
    if (hide_tab_body_instance(source, out)) return out;
    return g_wb.orig_CreateUnitClone(a1, out, a3, a4, source, a6);
}

/* §7.1 — 1029 */
void* WORLD_ReinstanceUnit(void* a1, void* out, void* source,
                            void* a4, void* a5) {
    if (hide_tab_body_instance(source, out)) return out;
    return g_wb.orig_ReinstanceUnit(a1, out, source, a4, a5);
}

/* §7.2 — 1154 */
void* WORLD_FindGroundDropPosition(void* ctx, void* out, const void* hint,
                                    int32_t a4, uint16_t flagsA,
                                    uint16_t flagsB, int32_t a7) {
    if (!ctx || !out) return nullptr;
    if (!hint)
        return g_wb.orig_FindGroundDropPosition(ctx, out, nullptr, a4, flagsA, flagsB, a7);

    struct Point { int32_t x; int32_t y; };
    Point p;
    std::memcpy(&p, hint, sizeof(Point));
    uint32_t extraMask = static_cast<uint32_t>(g_wb.c_drop_extra_collision_mask);
    int blocked = g_wb.collision_at(ctx, p.x, p.y,
                                    static_cast<uint32_t>(flagsB) | extraMask);
    if (blocked == 0)
        return g_wb.orig_FindGroundDropPosition(ctx, out, hint, a4, flagsA, flagsB, a7);

    void* r = g_wb.find_free_spot_near(
        ctx, &p, 0, 1,
        static_cast<uint32_t>(flagsA) | extraMask,
        flagsB, 0, 50, 1);
    if (r) std::memcpy(out, &p, sizeof(Point));
    return r;
}

/* §7.3 — 1122 */
bool WORLD_ToggleTranslatedUnitPaths() {
    if (g_wb.core_debug_mod_disabled_debug && g_wb.core_debug_mod_disabled_debug()) return false;
    if (!g_wb.v_translated_unit_paths_present) return false;
    uint8_t* dd = static_cast<uint8_t*>(g_wb.v_debug_disabled);
    if (*dd != 0) return false;

    int32_t* toggle = static_cast<int32_t*>(g_wb.v_translated_unit_paths);
    int32_t v = (*toggle == 0) ? 1 : 0;
    *toggle = v;
    return v == 1;
}

} // anonymous namespace

/* ── Registration ────────────────────────────────────────────────────── */

extern "C" void ol_cr_register_world(ol_cr_export_table_t* exports,
                                     const ol_cr_bindings_t* bindings) {
    ol::cr::Bindings wrap_b;
    // We need a non-owning read of bindings. The C API works directly.

    auto get_fn = [&](const char* n) -> void* {
        return ol_cr_bindings_get_fn(bindings, n);
    };
    auto get_field = [&](const char* n) { return ol::cr::find_field(bindings, n); };
    auto get_const = [&](const char* n) -> intptr_t {
        return ol_cr_bindings_get_const(bindings, n);
    };
    auto get_var = [&](const char* n) -> void* {
        return ol_cr_bindings_get_var(bindings, n);
    };

    /* Functions (originals) */
    g_wb.orig_AllocateActiveRoom = reinterpret_cast<decltype(g_wb.orig_AllocateActiveRoom)>(get_fn("game.fn.orig_AllocateActiveRoom"));
    g_wb.orig_PopulateRoomSpecialMonsters = reinterpret_cast<decltype(g_wb.orig_PopulateRoomSpecialMonsters)>(get_fn("game.fn.orig_PopulateRoomSpecialMonsters"));
    g_wb.orig_GenerateOutdoorLevel = reinterpret_cast<decltype(g_wb.orig_GenerateOutdoorLevel)>(get_fn("game.fn.orig_GenerateOutdoorLevel"));
    g_wb.orig_FindGroundDropPosition = reinterpret_cast<decltype(g_wb.orig_FindGroundDropPosition)>(get_fn("game.fn.orig_FindGroundDropPosition"));
    g_wb.orig_CreateUnitClone = reinterpret_cast<decltype(g_wb.orig_CreateUnitClone)>(get_fn("game.fn.orig_CreateUnitClone"));
    g_wb.orig_ReinstanceUnit = reinterpret_cast<decltype(g_wb.orig_ReinstanceUnit)>(get_fn("game.fn.orig_ReinstanceUnit"));

    /* Game functions */
    g_wb.get_level_record = reinterpret_cast<decltype(g_wb.get_level_record)>(get_fn("game.fn.get_level_record"));
    g_wb.get_data_tables = reinterpret_cast<decltype(g_wb.get_data_tables)>(get_fn("game.fn.get_data_tables"));
    g_wb.build_monster_regions = reinterpret_cast<decltype(g_wb.build_monster_regions)>(get_fn("game.fn.build_monster_regions"));
    g_wb.free_monster_regions = reinterpret_cast<decltype(g_wb.free_monster_regions)>(get_fn("game.fn.free_monster_regions"));
    g_wb.outdoor_grid_get = reinterpret_cast<decltype(g_wb.outdoor_grid_get)>(get_fn("game.fn.outdoor_grid_get"));
    g_wb.outdoor_grid_alter = reinterpret_cast<decltype(g_wb.outdoor_grid_alter)>(get_fn("game.fn.outdoor_grid_alter"));
    g_wb.get_level_links = reinterpret_cast<decltype(g_wb.get_level_links)>(get_fn("game.fn.get_level_links"));
    g_wb.get_level_preset_record = reinterpret_cast<decltype(g_wb.get_level_preset_record)>(get_fn("game.fn.get_level_preset_record"));
    g_wb.outdoor_test_preset = reinterpret_cast<decltype(g_wb.outdoor_test_preset)>(get_fn("game.fn.outdoor_test_preset"));
    g_wb.outdoor_place_preset = reinterpret_cast<decltype(g_wb.outdoor_place_preset)>(get_fn("game.fn.outdoor_place_preset"));
    g_wb.server_find_unit = reinterpret_cast<decltype(g_wb.server_find_unit)>(get_fn("game.fn.server_find_unit"));
    g_wb.client_find_unit = reinterpret_cast<decltype(g_wb.client_find_unit)>(get_fn("game.fn.client_find_unit"));
    g_wb.portal_owner_id = reinterpret_cast<decltype(g_wb.portal_owner_id)>(get_fn("game.fn.portal_owner_id"));
    g_wb.get_player_data = reinterpret_cast<decltype(g_wb.get_player_data)>(get_fn("game.fn.get_player_data"));
    g_wb.unit_has_state = reinterpret_cast<decltype(g_wb.unit_has_state)>(get_fn("game.fn.unit_has_state"));
    g_wb.get_state_stat_list = reinterpret_cast<decltype(g_wb.get_state_stat_list)>(get_fn("game.fn.get_state_stat_list"));
    void* get_stat_in_list_fn = get_fn("game.fn.get_stat_in_list");
    if (!get_stat_in_list_fn && exports)
        get_stat_in_list_fn = ol_cr_export_table_find_by_ordinal(exports, 1241);
    g_wb.get_stat_in_list = reinterpret_cast<decltype(g_wb.get_stat_in_list)>(get_stat_in_list_fn);
    g_wb.send_to_client = reinterpret_cast<decltype(g_wb.send_to_client)>(get_fn("game.fn.send_to_client"));
    g_wb.set_portal_owner_name = reinterpret_cast<decltype(g_wb.set_portal_owner_name)>(get_fn("game.fn.set_portal_owner_name"));
    g_wb.client_link_portal_owner = reinterpret_cast<decltype(g_wb.client_link_portal_owner)>(get_fn("game.fn.client_link_portal_owner"));
    g_wb.collision_at = reinterpret_cast<decltype(g_wb.collision_at)>(get_fn("game.fn.collision_at"));
    g_wb.find_free_spot_near = reinterpret_cast<decltype(g_wb.find_free_spot_near)>(get_fn("game.fn.find_free_spot_near"));

    /* Fields */
    g_wb.f_level_record_act = get_field("game.field.level_record.act");
    g_wb.f_game_monster_regions = get_field("game.field.game.monster_regions");
    g_wb.f_game_superunique_spawned = get_field("game.field.game.superunique_spawned");
    g_wb.warned_superunique_spawned_unbound.store(false);
    g_wb.f_game_game_version = get_field("game.field.game.game_version");
    g_wb.f_data_tables_superunique_count = get_field("game.field.data_tables.superunique_count");
    g_wb.f_level_seed = get_field("game.field.level.seed");
    g_wb.f_level_outdoor = get_field("game.field.level.outdoor");
    g_wb.f_level_size_x = get_field("game.field.level.size_x");
    g_wb.f_level_size_y = get_field("game.field.level.size_y");
    g_wb.f_level_generator = get_field("game.field.level.generator");
    g_wb.f_level_id = get_field("game.field.level.id");
    g_wb.f_outdoor_width_cells = get_field("game.field.outdoor.width_cells");
    g_wb.f_outdoor_height_cells = get_field("game.field.outdoor.height_cells");
    g_wb.f_outdoor_main_grid = get_field("game.field.outdoor.main_grid");
    g_wb.f_outdoor_mark_grid = get_field("game.field.outdoor.mark_grid");
    g_wb.unbound_outdoor = nullptr;
    for (const ol_cr_required_binding_t* r = kOutdoorNeeds; r->name; ++r) {
        if (!ol_cr_bindings_is_bound(bindings, r->name, r->kind)) {
            g_wb.unbound_outdoor = r->name;
            break;
        }
    }
    g_wb.warned_outdoor_unbound.store(false);
    g_unbound.reset();
    g_wb.f_unit_id = get_field("game.field.unit.id");
    g_wb.f_unit_data = get_field("game.field.unit.data");
    g_wb.f_unit_instance_key = get_field("game.field.unit.instance_key");
    g_wb.f_unit_warp_dest_level = get_field("game.field.unit.warp_dest_level");
    g_wb.f_unit_warp_target_x = get_field("game.field.unit.warp_target_x");
    g_wb.f_unit_warp_target_y = get_field("game.field.unit.warp_target_y");
    g_wb.f_unit_portal_flag = get_field("game.field.unit.portal_flag");
    g_wb.f_object_data_interact_type = get_field("game.field.object_data.interact_type");
    g_wb.f_object_data_interact_type_high = get_field("game.field.object_data.interact_type_high");
    g_wb.f_object_data_portal_state = get_field("game.field.object_data.portal_state");
    g_wb.f_player_data_name = get_field("game.field.player_data.name");
    g_wb.f_drlg_room_level = get_field("game.field.drlg_room.level");
    g_wb.f_level_links_target = get_field("game.field.level_links.target");

    /* Constants */
    g_wb.c_act_count = get_const("game.const.act_count");
    g_wb.c_seed_multiplier = get_const("game.const.seed_multiplier");
    g_wb.c_outdoor_min_level_size = get_const("game.const.outdoor_min_level_size");
    g_wb.c_outdoor_cell_shift = get_const("game.const.outdoor_cell_shift");
    g_wb.c_grid_op_or = get_const("game.const.grid_op_or");
    g_wb.c_grid_blocked_mask = get_const("game.const.grid_blocked_mask");
    g_wb.c_grid_preset_anchor = get_const("game.const.grid_preset_anchor");
    g_wb.c_grid_shrine_taken = get_const("game.const.grid_shrine_taken");
    g_wb.c_mark_shrine[0] = get_const("game.const.mark_shrine_0");
    g_wb.c_mark_shrine[1] = get_const("game.const.mark_shrine_1");
    g_wb.c_mark_shrine[2] = get_const("game.const.mark_shrine_2");
    g_wb.c_mark_shrine[3] = get_const("game.const.mark_shrine_3");
    g_wb.c_grid_waypoint_ground = get_const("game.const.grid_waypoint_ground");
    g_wb.c_grid_waypoint_taken = get_const("game.const.grid_waypoint_taken");
    g_wb.c_mark_waypoint = get_const("game.const.mark_waypoint");
    g_wb.c_mark_waypoint_linked = get_const("game.const.mark_waypoint_linked");
    g_wb.c_mark_exit_link_base = get_const("game.const.mark_exit_link_base");
    g_wb.c_mark_exit_link_default = get_const("game.const.mark_exit_link_default");
    g_wb.c_level_special_waypoint = get_const("game.const.level_special_waypoint");
    g_wb.c_level_special_waypoint_link = get_const("game.const.level_special_waypoint_link");
    g_wb.c_exit_link_count = get_const("game.const.exit_link_count");
    g_wb.c_preset_anywhere_flags = get_const("game.const.preset_anywhere_flags");
    g_wb.c_unit_kind_player = get_const("game.const.unit_kind_player");
    g_wb.c_unit_kind_object = get_const("game.const.unit_kind_object");
    g_wb.c_portal_state_mask = get_const("game.const.portal_state_mask");
    g_wb.c_state_portal_flag = get_const("game.const.state_portal_flag");
    g_wb.c_stat_portal_flag = get_const("game.const.stat_portal_flag");
    g_wb.c_state_shared_stash = get_const("game.const.state_shared_stash");
    g_wb.c_drop_extra_collision_mask = get_const("game.const.drop_extra_collision_mask");

    /* Variables */
    g_wb.v_translated_unit_paths = get_var("game.var.translated_unit_paths");
    g_wb.v_translated_unit_paths_present = (g_wb.v_translated_unit_paths != nullptr);
    g_wb.v_debug_disabled = get_var("game.var.debug_disabled");

    /* Core interfaces */
    g_wb.core_log_error = reinterpret_cast<decltype(g_wb.core_log_error)>(get_fn("core.log.error"));
    g_wb.core_debug_mod_disabled_debug = reinterpret_cast<decltype(g_wb.core_debug_mod_disabled_debug)>(get_fn("core.debug.mod_disabled_debug"));
    g_wb.core_reload_on_game_created = reinterpret_cast<decltype(g_wb.core_reload_on_game_created)>(get_fn("core.reload.on_game_created"));
    g_wb.core_reload_on_regions_releasing = reinterpret_cast<decltype(g_wb.core_reload_on_regions_releasing)>(get_fn("core.reload.on_regions_releasing"));
    g_wb.core_reload_room_flags = reinterpret_cast<decltype(g_wb.core_reload_room_flags)>(get_fn("core.reload.room_flags"));
    g_wb.core_reload_suppress_room_population = reinterpret_cast<decltype(g_wb.core_reload_suppress_room_population)>(get_fn("core.reload.suppress_room_population"));
    g_wb.core_herald_forget_game = reinterpret_cast<decltype(g_wb.core_herald_forget_game)>(get_fn("core.herald.forget_game"));

    /* Register all 18 exports */
    ol_cr_export_table_register(exports, 1028, "CreateUnitClone",
        ol::cr::record::export_fn<&WORLD_CreateUnitClone>());
    ol_cr_export_table_register(exports, 1029, "ReinstanceUnit",
        ol::cr::record::export_fn<&WORLD_ReinstanceUnit>());
    ol_cr_export_table_register(exports, 1122, "ToggleTranslatedUnitPaths",
        ol::cr::record::export_fn<&WORLD_ToggleTranslatedUnitPaths>());
    ol_cr_export_table_register(exports, 1154, "FindGroundDropPosition",
        ol::cr::record::export_fn<&WORLD_FindGroundDropPosition>());
    ol_cr_export_table_register(exports, 1155, "GetActFromLevelId",
        ol::cr::record::export_fn<&WORLD_GetActFromLevelId>());
    ol_cr_export_table_register(exports, 1156, "InitializeGameMonsterRegions",
        ol::cr::record::export_fn<&WORLD_InitializeGameMonsterRegions>());
    ol_cr_export_table_register(exports, 1157, "FreeMonsterRegions",
        ol::cr::record::export_fn<&WORLD_FreeMonsterRegions>());
    ol_cr_export_table_register(exports, 1158, "SetObjectInteraction16",
        ol::cr::record::export_fn<&WORLD_SetObjectInteraction16>());
    ol_cr_export_table_register(exports, 1159, "HandleSetWarpDestination16",
        ol::cr::record::export_fn<&WORLD_HandleSetWarpDestination16>());
    ol_cr_export_table_register(exports, 1160, "SendLinkTownPortal16",
        ol::cr::record::export_fn<&WORLD_SendLinkTownPortal16>());
    ol_cr_export_table_register(exports, 1161, "HandleLinkTownPortal16",
        ol::cr::record::export_fn<&WORLD_HandleLinkTownPortal16>());
    ol_cr_export_table_register(exports, 1166, "AllocateActiveRoom",
        ol::cr::record::export_fn<&WORLD_AllocateActiveRoom>());
    ol_cr_export_table_register(exports, 1167, "PopulateRoomSpecialMonsters",
        ol::cr::record::export_fn<&WORLD_PopulateRoomSpecialMonsters>());
    ol_cr_export_table_register(exports, 1350, "GenerateOutdoorLevel",
        ol::cr::record::export_fn<&WORLD_GenerateOutdoorLevel>());
    ol_cr_export_table_register(exports, 1351, "PlaceOutdoorShrines",
        ol::cr::record::export_fn<&WORLD_PlaceOutdoorShrines>());
    ol_cr_export_table_register(exports, 1352, "PlaceRandomOutdoorPreset",
        ol::cr::record::export_fn<&WORLD_PlaceRandomOutdoorPreset>());
    ol_cr_export_table_register(exports, 1353, "PlaceOutdoorPresetGroup",
        ol::cr::record::export_fn<&WORLD_PlaceOutdoorPresetGroup>());
    ol_cr_export_table_register(exports, 1354, "PlaceOutdoorWaypoint",
        ol::cr::record::export_fn<&WORLD_PlaceOutdoorWaypoint>());
}
