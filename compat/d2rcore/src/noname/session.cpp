/*
 * session.cpp — Session ordinals 108, 109, 110, 209, 210 and 216 (group 15).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "session.h"

#include "../common/debug_mode_ctl.hpp"
#include "kernel32.h"
#include "network.hpp"
#include "openloader/compat/d2rcore_record.h"
#include "stash_state.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

constexpr int32_t kAutomapFlag = 10;
constexpr uint8_t kItemNamesIndex = 0;
constexpr int32_t kItemNamesToggleMode = 1;
constexpr int kDebugToggleCount = 20;
constexpr uint32_t kLevelCapStock = 99;
constexpr uint32_t kMaterialsLimitDefault = 99;
constexpr uint32_t kMaterialsLimitMax = 255;

using CreateFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                               uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

struct SessionBindings {
    void* (*native_game_task)(void*, void*);
    CreateFn native_game_create;
    void* (*item_get_data)(void*);
    void (*set_cheats_enabled)(int32_t);
    uint8_t (*toggle_automap)(void);
    uint8_t (*ui_flag_get)(int32_t);
    uint8_t (*showitems_get)(uint8_t);
    void (*showitems_set)(uint8_t, uint8_t);
    void (*showitems_apply)(void);
    void (*key_show_items)(void);
    void* (*item_name_display)(void);
    int32_t (*setting_value)(void*);
    int32_t (*local_player_index)(void);
    void* (*player_by_index)(int32_t);
    bool (*mod_disabled_debug)(void);
    bool (*policy_disabled_debug)(void) = nullptr;
    bool (*config_debug_mode)(void) = nullptr;
    uint32_t (*materials_limit)(void);
    void (*log)(const char*, const char*);

    uint8_t* debug_disabled;
    const uint8_t* client_session;
    uint8_t* debug_toggles[kDebugToggleCount];

    bool has_material_quantity;
    bool has_session_game;
    intptr_t f_material_quantity;
    intptr_t f_session_game;
    intptr_t f_unit_kind;
};

SessionBindings g_sb{};

std::atomic<bool> g_automap_armed{false};
std::atomic<bool> g_automap_stored{false};
std::atomic<bool> g_names_armed{false};
std::atomic<bool> g_names_remembered{false};
void (*g_stash_tab_reset)(void) = nullptr;

void log_line(const char* level, const char* message) {
    if (g_sb.log) {
        g_sb.log(level, message);
        return;
    }
    std::fprintf(stderr, "[%s] %s\n", level, message);
}

void log_unbound(const char* export_name, const char* binding) {
    char line[160];
    std::snprintf(line, sizeof(line), "%s: %s is unbound", export_name, binding);
    log_line("ERROR", line);
    (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, binding, nullptr);
}

bool automap_open() { return g_sb.ui_flag_get(kAutomapFlag) != 0; }

void per_game_reset() {
    ol_cr_network_clear_end_game();
    g_automap_armed = true;
    g_names_armed = true;
    if (g_stash_tab_reset) g_stash_tab_reset();
}

ol::cr::debug_mode::Bindings make_debug_mode_bindings() {
    ol::cr::debug_mode::Bindings b;
    b.debug_disabled = g_sb.debug_disabled;
    b.debug_toggles = g_sb.debug_toggles;
    b.debug_toggle_count = kDebugToggleCount;
    b.set_cheats_enabled = g_sb.set_cheats_enabled;
    b.mod_disabled = ol_cr_debug_mode_is_mod_disabled() || (g_sb.mod_disabled_debug && g_sb.mod_disabled_debug());
    b.policy_disabled =
        !ol_cr_debug_mode_is_feature_allowed() || (g_sb.policy_disabled_debug && g_sb.policy_disabled_debug());
    b.log = &log_line;
    return b;
}

void apply_debug_policy() {
    if (!g_sb.debug_disabled) log_unbound("CreateNativeGameTask", "game.var.debug_disabled");
    const bool off = !ol::cr::debug_mode::is_enabled(make_debug_mode_bindings());
    if (off) {
        if (g_sb.debug_disabled) *g_sb.debug_disabled = 1;
        for (uint8_t* byte : g_sb.debug_toggles)
            if (byte) *byte = 0;
    }
    if (!g_sb.set_cheats_enabled) {
        log_unbound("CreateNativeGameTask", "game.fn.set_cheats_enabled");
        return;
    }
    g_sb.set_cheats_enabled(off ? 0 : 1);
}

enum class LaunchDebugFlag {
    None,
    Enable,
    Disable,
};

bool next_cli_token(const char*& p, const char*& out_start, size_t& out_len) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (!p || !*p) return false;
    const char* start = p;
    bool in_quotes = false;
    while (*p) {
        if (*p == '"') {
            in_quotes = !in_quotes;
            ++p;
            continue;
        }
        if (!in_quotes && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) break;
        ++p;
    }
    const char* end = p;
    if (end - start >= 2 && start[0] == '"' && *(end - 1) == '"') {
        ++start;
        --end;
    }
    out_start = start;
    out_len = static_cast<size_t>(end - start);
    return true;
}

bool is_launcher_value_flag(const char* token, size_t n) {
    static constexpr const char* kFlags[] = {
        "--image", "--manifest", "--config", "--plugin-dir", "--mod",
        "-mod",    "--log",      "--profile", "--game-dir",  "--data-policy",
    };
    for (const char* flag : kFlags) {
        if (ol::cr::debug_mode::iequals_token(token, n, flag)) return true;
    }
    return false;
}

LaunchDebugFlag parse_launch_debug_flag() {
    LaunchDebugFlag result = LaunchDebugFlag::None;
    const char* p = ol_cr_k32_GetCommandLineA();
    bool after_double_dash = false;
    bool skip_next = false;
    const char* start = nullptr;
    size_t n = 0;
    while (next_cli_token(p, start, n)) {
        if (skip_next) {
            skip_next = false;
            if (!after_double_dash && n == 2 && start[0] == '-' && start[1] == '-') {
                after_double_dash = true;
            }
            continue;
        }
        if (n == 0) continue;
        if (!after_double_dash && n == 2 && start[0] == '-' && start[1] == '-') {
            after_double_dash = true;
            continue;
        }
        if (!after_double_dash && is_launcher_value_flag(start, n)) {
            skip_next = true;
            continue;
        }
        if (after_double_dash && ol::cr::debug_mode::iequals_token(start, n, "-mod")) {
            skip_next = true;
            continue;
        }
        if (ol::cr::debug_mode::iequals_token(start, n, "-debug_mode") ||
            ol::cr::debug_mode::iequals_token(start, n, "--debug-mode")) {
            result = LaunchDebugFlag::Enable;
        } else if (ol::cr::debug_mode::iequals_token(start, n, "-no_debug_mode") ||
                   ol::cr::debug_mode::iequals_token(start, n, "--no-debug-mode")) {
            result = LaunchDebugFlag::Disable;
        }
    }
    return result;
}

bool client_session_exists() {
    if (!g_sb.client_session || !g_sb.has_session_game) return false;
    void* game = nullptr;
    std::memcpy(&game, g_sb.client_session + g_sb.f_session_game, sizeof(game));
    return game != nullptr;
}

bool local_player_in_game() {
    if (!g_sb.local_player_index || !g_sb.player_by_index) return false;
    const auto* player = static_cast<const uint8_t*>(g_sb.player_by_index(g_sb.local_player_index()));
    if (!player) return false;
    uint32_t kind = 0;
    std::memcpy(&kind, player + g_sb.f_unit_kind, sizeof(kind));
    return kind == 0;
}

void reapply_automap() {
    if (!g_automap_armed || !g_sb.toggle_automap || !g_sb.ui_flag_get) return;
    if (automap_open() != g_automap_stored) g_sb.toggle_automap();
    if (automap_open() == g_automap_stored) g_automap_armed = false;
}

bool item_names_toggle_mode() {
    void* setting = g_sb.item_name_display();
    return setting && g_sb.setting_value(setting) == kItemNamesToggleMode;
}

void reapply_item_names() {
    if (!g_names_armed || !g_sb.item_name_display || !g_sb.setting_value || !g_sb.showitems_get ||
        !g_sb.showitems_set || !g_sb.showitems_apply)
        return;
    g_names_armed = false;
    if (!item_names_toggle_mode()) {
        g_names_remembered = false;
        return;
    }
    if ((g_sb.showitems_get(kItemNamesIndex) != 0) != g_names_remembered) {
        g_sb.showitems_set(kItemNamesIndex, g_names_remembered ? 1 : 0);
        g_sb.showitems_apply();
    }
}

void* NONAME_108(void* task, void* params) {
    per_game_reset();
    ol::cr::stash::apply_shared_tabs(nullptr);
    log_line("INFO", "Preparing the native game-creation task.");
    void* result = nullptr;
    if (g_sb.native_game_task)
        result = g_sb.native_game_task(task, params);
    else
        log_unbound("CreateNativeGameTask", "game.fn.native_game_task");
    apply_debug_policy();
    return result;
}

bool read_level(void* unit, uint32_t* level) {
    if (!unit) return false;
    if (!g_sb.has_material_quantity) {
        log_unbound("GetLevelCap", "game.field.item_data.material_quantity");
        return false;
    }
    if (!g_sb.item_get_data) {
        log_unbound("GetLevelCap", "game.fn.item_get_data");
        return false;
    }
    const auto* data = static_cast<const uint8_t*>(g_sb.item_get_data(unit));
    if (!data) return false;
    std::memcpy(level, data + g_sb.f_material_quantity, sizeof(*level));
    return true;
}

uint32_t level_cap() {
    if (!g_sb.materials_limit) return kMaterialsLimitDefault;
    const uint32_t limit = g_sb.materials_limit();
    return limit < kMaterialsLimitMax ? limit : kMaterialsLimitMax;
}

uint32_t NONAME_109(void* unit) {
    uint32_t level = 0;
    if (!read_level(unit, &level)) return kLevelCapStock;
    const uint32_t cap = level_cap();
    if (level == 0) return cap > 0 ? 0 : kLevelCapStock;
    if (level < (cap < kLevelCapStock ? cap : kLevelCapStock)) return 0;
    if (level >= kLevelCapStock && level < cap) return 0;
    return kLevelCapStock;
}

uint32_t NONAME_110(void* unit) {
    uint32_t level = 0;
    if (!read_level(unit, &level)) return kLevelCapStock;
    const uint32_t cap = level_cap();
    if (level == 0) return 0;
    if (level < (cap < kLevelCapStock ? cap : kLevelCapStock)) return level;
    if (level >= kLevelCapStock && level < cap) return kLevelCapStock;
    return kLevelCapStock - 1;
}

/* Sits in the "pressed" slot of the Show Items key command. */
void NONAME_209() {
    if (!g_sb.key_show_items) {
        log_unbound("ShowItemsPressed", "game.fn.key_show_items");
        return;
    }
    g_sb.key_show_items();
    g_names_remembered = g_sb.item_name_display && g_sb.setting_value && g_sb.showitems_get &&
                         item_names_toggle_mode() && g_sb.showitems_get(kItemNamesIndex) != 0;
}

uintptr_t NONAME_210(uintptr_t name, uintptr_t password, uintptr_t description, uintptr_t flags,
                     uintptr_t version, uintptr_t max_level_difference, uintptr_t max_players,
                     uintptr_t platform, uintptr_t creator, uintptr_t arg10, uintptr_t arg11,
                     uintptr_t terror_zones, uintptr_t options, uintptr_t out_game_id) {
    if (!g_sb.native_game_create) {
        log_unbound("NativeGameCreate", "game.fn.native_game_create");
        return 0;
    }
    return g_sb.native_game_create(name, password, description, flags, version, max_level_difference,
                                   max_players, platform, creator, arg10, arg11, terror_zones, options,
                                   out_game_id);
}

uint8_t NONAME_216() {
    g_automap_armed = false;
    if (!g_sb.toggle_automap || !g_sb.ui_flag_get) {
        log_unbound("StoreGameState", !g_sb.toggle_automap ? "game.fn.ui_toggle_automap" : "game.fn.ui_flag_get");
        return 0;
    }
    const uint8_t result = g_sb.toggle_automap();
    g_automap_stored = automap_open();
    return result;
}

template <typename T>
T get_fn(const ol_cr_bindings_t* b, const char* name) {
    return reinterpret_cast<T>(ol_cr_bindings_get_fn(b, name));
}

} // namespace

extern "C" void ol_cr_session_ui_frame_restore(void) {
    if ((!g_automap_armed && !g_names_armed) || !client_session_exists() || !local_player_in_game()) return;
    reapply_automap();
    reapply_item_names();
}

extern "C" void ol_cr_session_boot_debug_policy(void) {
    if (!g_sb.debug_disabled) {
        log_unbound("MainInit", "game.var.debug_disabled");
        return;
    }
    bool feature_allowed = true;
    bool active_at_boot = false;
    const char* disabled_reason = nullptr;

    const bool mod_off =
        ol_cr_debug_mode_is_mod_disabled() || (g_sb.mod_disabled_debug && g_sb.mod_disabled_debug());
    const bool policy_off = g_sb.policy_disabled_debug && g_sb.policy_disabled_debug();
    if (mod_off) {
        feature_allowed = false;
        disabled_reason = "mod";
    } else if (policy_off) {
        feature_allowed = false;
        disabled_reason = "policy";
    } else {
        const LaunchDebugFlag cli = parse_launch_debug_flag();
        if (cli == LaunchDebugFlag::Disable) {
            feature_allowed = false;
            disabled_reason = "cli";
        } else if (cli == LaunchDebugFlag::Enable) {
            feature_allowed = true;
            active_at_boot = true;
        } else if (g_sb.config_debug_mode && !g_sb.config_debug_mode()) {
            feature_allowed = false;
            disabled_reason = "config";
        }
    }

    ol_cr_debug_mode_set_feature_allowed(feature_allowed);
    if (active_at_boot) {
        *g_sb.debug_disabled = 0;
        log_line("INFO", "Debug mode active at boot (cli).");
        return;
    }
    *g_sb.debug_disabled = 1;
    for (uint8_t* byte : g_sb.debug_toggles)
        if (byte) *byte = 0;
    if (feature_allowed) {
        log_line("INFO", "Debug mode starts off (feature enabled; toggle in-game with debug_mode).");
        return;
    }
    char line[96];
    std::snprintf(line, sizeof(line), "Debug mode disabled at boot (%s).", disabled_reason);
    log_line("INFO", line);
}

extern "C" bool ol_cr_session_is_debug_mode_allowed(void) {
    return ol::cr::debug_mode::is_allowed(make_debug_mode_bindings());
}

extern "C" bool ol_cr_session_is_debug_mode_enabled(void) {
    return ol::cr::debug_mode::is_enabled(make_debug_mode_bindings());
}

extern "C" int32_t ol_cr_session_set_debug_mode(bool enabled, char* out_message, size_t out_size) {
    return ol::cr::debug_mode::set_enabled(make_debug_mode_bindings(), enabled, out_message, out_size);
}

extern "C" int32_t ol_cr_session_toggle_debug_mode(char* out_message, size_t out_size) {
    return ol::cr::debug_mode::toggle(make_debug_mode_bindings(), out_message, out_size);
}

extern "C" int32_t ol_cr_session_handle_debug_mode_command(const char* args, char* out_message, size_t out_size) {
    return ol::cr::debug_mode::handle_command(make_debug_mode_bindings(), args, out_message, out_size);
}

extern "C" void ol_cr_session_set_stash_tab_reset(void (*reset)(void)) { g_stash_tab_reset = reset; }

extern "C" bool ol_cr_session_automap_armed(void) { return g_automap_armed; }
extern "C" bool ol_cr_session_automap_stored(void) { return g_automap_stored; }
extern "C" bool ol_cr_session_item_names_armed(void) { return g_names_armed; }

extern "C" void ol_cr_session_reset_state(void) {
    g_automap_armed = false;
    g_automap_stored = false;
    g_names_armed = false;
    g_names_remembered = false;
    ol_cr_debug_mode_set_feature_allowed(true);
}

extern "C" void ol_cr_session_register(ol_cr_export_table_t* exports, const ol_cr_bindings_t* b) {
    g_sb = SessionBindings{};
    ol_cr_session_reset_state();
    if (!exports || !b) return;

    g_sb.native_game_task = get_fn<decltype(g_sb.native_game_task)>(b, "game.fn.native_game_task");
    g_sb.native_game_create = get_fn<CreateFn>(b, "game.fn.native_game_create");
    g_sb.item_get_data = get_fn<decltype(g_sb.item_get_data)>(b, "game.fn.item_get_data");
    g_sb.set_cheats_enabled = get_fn<decltype(g_sb.set_cheats_enabled)>(b, "game.fn.set_cheats_enabled");
    g_sb.toggle_automap = get_fn<decltype(g_sb.toggle_automap)>(b, "game.fn.ui_toggle_automap");
    g_sb.ui_flag_get = get_fn<decltype(g_sb.ui_flag_get)>(b, "game.fn.ui_flag_get");
    g_sb.showitems_get = get_fn<decltype(g_sb.showitems_get)>(b, "game.fn.showitems_state_get");
    g_sb.showitems_set = get_fn<decltype(g_sb.showitems_set)>(b, "game.fn.showitems_state_set");
    g_sb.showitems_apply = get_fn<decltype(g_sb.showitems_apply)>(b, "game.fn.showitems_apply_panel");
    g_sb.key_show_items = get_fn<decltype(g_sb.key_show_items)>(b, "game.fn.key_show_items");
    g_sb.item_name_display = get_fn<decltype(g_sb.item_name_display)>(b, "game.fn.setting_item_name_display");
    g_sb.setting_value = get_fn<decltype(g_sb.setting_value)>(b, "game.fn.setting_get_value");
    g_sb.local_player_index = get_fn<decltype(g_sb.local_player_index)>(b, "game.fn.client_local_player_index");
    g_sb.player_by_index = get_fn<decltype(g_sb.player_by_index)>(b, "game.fn.client_player_by_index");
    g_sb.mod_disabled_debug = get_fn<decltype(g_sb.mod_disabled_debug)>(b, "core.debug.mod_disabled_debug");
    g_sb.policy_disabled_debug = get_fn<decltype(g_sb.policy_disabled_debug)>(b, "core.debug.policy_disabled_debug");
    g_sb.config_debug_mode = get_fn<decltype(g_sb.config_debug_mode)>(b, "core.settings.debug_mode");
    g_sb.log = get_fn<decltype(g_sb.log)>(b, "core.fn.log");

    g_sb.debug_disabled = static_cast<uint8_t*>(ol_cr_bindings_get_var(b, "game.var.debug_disabled"));
    for (int i = 0; i < kDebugToggleCount; ++i) {
        char name[48];
        std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
        g_sb.debug_toggles[i] = static_cast<uint8_t*>(ol_cr_bindings_get_var(b, name));
    }
    g_sb.materials_limit = get_fn<decltype(g_sb.materials_limit)>(b, "core.settings.stash_set_materials_limit");

    g_sb.client_session = static_cast<const uint8_t*>(ol_cr_bindings_get_var(b, "game.var.client_session"));
    g_sb.has_session_game = ol_cr_bindings_is_bound(b, "game.field.client_session_active_game", OL_CR_BIND_FIELD);
    g_sb.f_session_game = ol_cr_bindings_get_field(b, "game.field.client_session_active_game");
    g_sb.has_material_quantity = ol_cr_bindings_is_bound(b, "game.field.item_data.material_quantity", OL_CR_BIND_FIELD);
    g_sb.f_material_quantity = ol_cr_bindings_get_field(b, "game.field.item_data.material_quantity");
    g_sb.f_unit_kind = ol_cr_bindings_get_field(b, "game.field.unit.kind");

    using V = void (*)(void);
    ol_cr_export_table_register(exports, 108, "CreateNativeGameTask", reinterpret_cast<V>(&NONAME_108));
    ol_cr_export_table_register(exports, 109, "GetLevelCap", reinterpret_cast<V>(&NONAME_109));
    ol_cr_export_table_register(exports, 110, "GetLevelCapCompanion", reinterpret_cast<V>(&NONAME_110));
    ol_cr_export_table_register(exports, 209, "StoreUIState", reinterpret_cast<V>(&NONAME_209));
    ol_cr_export_table_register(exports, 210, "NativeGameCreate", reinterpret_cast<V>(&NONAME_210));
    ol_cr_export_table_register(exports, 216, "StoreGameState", reinterpret_cast<V>(&NONAME_216));
}
