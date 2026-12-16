/*
 * test_session.cpp — Synthetic vectors for the session ordinals 108, 109, 110, 210 and 216.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "kernel32.h"
#include "network.hpp"
#include "openloader/compat/d2rcore_compose.h"
#include "session.h"
#include "ui_exports.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct FakeItemData {
    uint8_t pad[0x9c];
    uint32_t quantity;
};

struct FakeClientSession {
    uint8_t pad[0x20];
    void* active_game;
};

struct FakeUnit {
    uint32_t kind;
};

std::vector<std::string> g_logs;
int g_task_calls = 0;
int g_cheats_calls = 0;
int32_t g_cheats_value = -1;
uint8_t g_debug_disabled[2] = {0, 0x77};
bool g_mod_disabled = false;
bool g_policy_disabled = false;
bool g_config_debug_mode = true;
uint8_t g_toggles[20];
uint32_t g_materials_limit = 99;
uint32_t fake_materials_limit() { return g_materials_limit; }
FakeItemData g_item_data;
bool g_has_data = true;
int g_stash_resets = 0;

bool g_flag10 = false;
bool g_toggle_blocked = false;
int g_toggle_calls = 0;
FakeUnit g_player;
FakeClientSession g_client_session;
bool g_has_player = false;
int32_t g_local_index = 0;
int g_widget_lookup_calls = 0;

int g_setting = 0;
int32_t g_name_mode = 1;
uint8_t g_names_byte = 0;
int g_names_set_calls = 0;
int g_names_apply_calls = 0;

int g_panel_manager_obj[16];
void* g_panel_manager = g_panel_manager_obj;
uintptr_t g_create_args[14];
uintptr_t g_create_result = 1;

void fake_log(const char* level, const char* text) { g_logs.push_back(std::string(level) + " " + text); }

void* fake_task(void* task, void*) {
    ++g_task_calls;
    return task;
}

void fake_set_cheats(int32_t v) {
    ++g_cheats_calls;
    g_cheats_value = v;
}

void* fake_item_get_data(void*) { return g_has_data ? &g_item_data : nullptr; }

uint8_t fake_toggle_automap() {
    ++g_toggle_calls;
    if (!g_toggle_blocked) g_flag10 = !g_flag10;
    return 0x5A;
}

uint8_t fake_ui_flag_get(int32_t index) { return index == 10 && g_flag10 ? 1 : 0; }

int32_t fake_local_index() { return g_local_index; }

void* fake_player_by_index(int32_t index) {
    return g_has_player && index == g_local_index ? &g_player : nullptr;
}

void* fake_widget_owner_player(void*) {
    ++g_widget_lookup_calls;
    return g_has_player ? &g_player : nullptr;
}

bool fake_mod_disabled() { return g_mod_disabled; }
bool fake_policy_disabled() { return g_policy_disabled; }
bool fake_config_debug_mode() { return g_config_debug_mode; }

void fake_stash_reset() { ++g_stash_resets; }

void* fake_item_name_display() { return &g_setting; }
int32_t fake_setting_value(void* s) { return s == &g_setting ? g_name_mode : -1; }
uint8_t fake_names_get(uint8_t index) { return index == 0 ? g_names_byte : 0xEE; }

void fake_names_set(uint8_t index, uint8_t value) {
    ++g_names_set_calls;
    if (index == 0) g_names_byte = value;
}

void fake_names_apply() { ++g_names_apply_calls; }

void fake_key_show_items() { g_names_byte = g_name_mode == 1 ? static_cast<uint8_t>(!g_names_byte) : 1; }

uintptr_t fake_create(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
                      uintptr_t a8, uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t a12, uintptr_t a13,
                      uintptr_t a14) {
    const uintptr_t args[14] = {a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14};
    std::memcpy(g_create_args, args, sizeof(args));
    return g_create_result;
}

using V = void (*)(void);

struct Fixture {
    ol::cr::Bindings b;
    ol::cr::ExportTable t;
    void* (*f108)(void*, void*) = nullptr;
    uint32_t (*f109)(void*) = nullptr;
    uint32_t (*f110)(void*) = nullptr;
    uintptr_t (*f210)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                      uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t) = nullptr;
    uint8_t (*f216)() = nullptr;
    void (*f209)() = nullptr;
    void (*update_widget)(void*) = nullptr;

    explicit Fixture(bool bind_all = true, const char* unbound = nullptr) {
        g_logs.clear();
        g_task_calls = g_cheats_calls = g_toggle_calls = g_stash_resets = 0;
        g_names_set_calls = g_names_apply_calls = 0;
        g_cheats_value = -1;
        g_debug_disabled[0] = 0;
        g_mod_disabled = false;
        g_policy_disabled = false;
        g_config_debug_mode = true;
        std::memset(g_toggles, 1, sizeof(g_toggles));
        g_materials_limit = 99;
        g_item_data = {};
        g_has_data = true;
        g_flag10 = false;
        g_toggle_blocked = false;
        g_player = {};
        g_has_player = false;
        g_local_index = 3;
        g_widget_lookup_calls = 0;
        g_client_session = {};
        g_name_mode = 1;
        g_names_byte = 0;
        g_create_result = 1;
        std::memset(g_create_args, 0, sizeof(g_create_args));
        ol_cr_network_reset();
        ol_cr_session_set_stash_tab_reset(nullptr);
        b.set_fn("core.fn.log", reinterpret_cast<V>(fake_log));
        b.set_field("game.field.item_data.material_quantity", offsetof(FakeItemData, quantity));
        b.set_field("game.field.unit.kind", offsetof(FakeUnit, kind));
        if (bind_all) {
            b.set_fn("game.fn.native_game_task", reinterpret_cast<V>(fake_task));
            b.set_fn("game.fn.native_game_create", reinterpret_cast<V>(fake_create));
            b.set_fn("game.fn.item_get_data", reinterpret_cast<V>(fake_item_get_data));
            b.set_fn("game.fn.set_cheats_enabled", reinterpret_cast<V>(fake_set_cheats));
            b.set_fn("game.fn.ui_toggle_automap", reinterpret_cast<V>(fake_toggle_automap));
            b.set_fn("game.fn.ui_flag_get", reinterpret_cast<V>(fake_ui_flag_get));
            b.set_fn("game.fn.showitems_state_get", reinterpret_cast<V>(fake_names_get));
            b.set_fn("game.fn.showitems_state_set", reinterpret_cast<V>(fake_names_set));
            b.set_fn("game.fn.showitems_apply_panel", reinterpret_cast<V>(fake_names_apply));
            b.set_fn("game.fn.setting_item_name_display", reinterpret_cast<V>(fake_item_name_display));
            b.set_fn("game.fn.setting_get_value", reinterpret_cast<V>(fake_setting_value));
            b.set_fn("game.fn.key_show_items", reinterpret_cast<V>(fake_key_show_items));
            b.set_fn("game.fn.client_local_player_index", reinterpret_cast<V>(fake_local_index));
            b.set_fn("game.fn.client_player_by_index", reinterpret_cast<V>(fake_player_by_index));
            b.set_fn("game.fn.client_local_player_unit", reinterpret_cast<V>(fake_widget_owner_player));
            b.set_fn("core.debug.mod_disabled_debug", reinterpret_cast<V>(fake_mod_disabled));
            b.set_var("game.var.debug_disabled", &g_debug_disabled[0]);
            for (int i = 0; i < 20; ++i) {
                char name[48];
                std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
                b.set_var(name, &g_toggles[i]);
            }
            b.set_fn("core.settings.stash_set_materials_limit", reinterpret_cast<V>(fake_materials_limit));
        }
        b.set_var("game.var.panel_manager", &g_panel_manager);
        b.set_var("game.var.client_session", &g_client_session);
        b.set_field("game.field.client_session_active_game", offsetof(FakeClientSession, active_game));
        if (unbound) b.set_const(unbound, 0);
        ol_cr_session_register(t.get(), b.get());
        ol_cr_register_ui(t.get(), b.get());
        update_widget = t.find_by_ordinal<void(void*)>(1002);
        f108 = t.find_by_ordinal<void*(void*, void*)>(108);
        f109 = t.find_by_ordinal<uint32_t(void*)>(109);
        f110 = t.find_by_ordinal<uint32_t(void*)>(110);
        f210 = t.find_by_ordinal<uintptr_t(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                           uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                           uintptr_t)>(210);
        f216 = t.find_by_ordinal<uint8_t()>(216);
        f209 = t.find_by_ordinal<void()>(209);
    }

    void frame() { update_widget(g_panel_manager); }
};

void enter_game() {
    g_client_session.active_game = &g_client_session;
    g_has_player = true;
    g_player.kind = 0;
}

int zeroed_toggles() {
    int n = 0;
    for (uint8_t t : g_toggles) n += t == 0 ? 1 : 0;
    return n;
}

bool logged(const std::string& line) {
    for (const auto& l : g_logs)
        if (l == line) return true;
    return false;
}

void test_S1_108_reset_log_and_cheats_on() {
    Fixture f;
    ol_cr_session_set_stash_tab_reset(fake_stash_reset);
    ol::cr::network::leave_requested() = true;
    ol::cr::network::server_ending() = true;
    int task = 0;
    CR_CHECK(f.f108(&task, nullptr) == &task);
    CR_CHECK_EQ(g_task_calls, 1);
    CR_CHECK(logged("INFO Preparing the native game-creation task."));
    CR_CHECK(!ol::cr::network::leave_requested());
    CR_CHECK(!ol::cr::network::server_ending());
    CR_CHECK(ol_cr_session_automap_armed());
    CR_CHECK(ol_cr_session_item_names_armed());
    CR_CHECK_EQ(g_stash_resets, 1);
    CR_CHECK_EQ(g_cheats_value, 1);
    CR_CHECK_EQ(zeroed_toggles(), 0);
}

void test_S2_108_debug_disabled_by_game() {
    Fixture f;
    g_debug_disabled[0] = 1;
    int task = 0;
    f.f108(&task, &task);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(g_debug_disabled[1], 0x77);
}

void test_S3_108_debug_disabled_by_mod_marker() {
    Fixture f;
    g_mod_disabled = true;
    int task = 0;
    f.f108(&task, &task);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);
}

void test_S4_108_unbound() {
    Fixture f(false);
    int task = 0;
    CR_CHECK(f.f108(&task, nullptr) == nullptr);
    CR_CHECK(logged("ERROR CreateNativeGameTask: game.fn.native_game_task is unbound"));
    CR_CHECK(logged("ERROR CreateNativeGameTask: game.fn.set_cheats_enabled is unbound"));
    CR_CHECK(ol_cr_session_automap_armed());
}

void test_S4b_108_unbound_debug_flag_is_off() {
    Fixture f(true, "game.var.debug_disabled");
    int task = 0;
    f.f108(&task, nullptr);
    CR_CHECK_EQ(g_cheats_calls, 1);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK(logged("ERROR CreateNativeGameTask: game.var.debug_disabled is unbound"));
}

void boot_with_command_line(Fixture& f, const char* line) {
    static char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", line);
    f.b.set_var("game.var.launch_command_line_a", buf);
    ol_cr_register_kernel32(f.t.get(), f.b.get());
    ol_cr_session_boot_debug_policy();
}

void bind_config_debug_mode(Fixture& f, bool value) {
    g_config_debug_mode = value;
    f.b.set_fn("core.settings.debug_mode", reinterpret_cast<V>(fake_config_debug_mode));
    ol_cr_session_register(f.t.get(), f.b.get());
}

void bind_policy_disabled_debug(Fixture& f, bool value) {
    g_policy_disabled = value;
    f.b.set_fn("core.debug.policy_disabled_debug", reinterpret_cast<V>(fake_policy_disabled));
    ol_cr_session_register(f.t.get(), f.b.get());
}

void test_S4c_boot_defaults_allowed_but_off() {
    Fixture f;
    char msg[128] = {};
    g_debug_disabled[0] = 0;
    std::memset(g_toggles, 1, sizeof(g_toggles));
    boot_with_command_line(f, "\"D2R.exe\" -mod x -txt");
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(g_debug_disabled[1], 0x77);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK(ol_cr_session_is_debug_mode_allowed());
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
    CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));

    int task = 0;
    f.f108(&task, &task);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode is disabled (run 'debug_mode on' to enable)."));

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode enabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 0);
    CR_CHECK_EQ(g_cheats_value, 1);
    CR_CHECK(ol_cr_session_is_debug_mode_enabled());
    CR_CHECK(ol_cr_session_is_debug_mode_allowed());

    std::memset(g_toggles, 3, sizeof(g_toggles));
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("off", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
    CR_CHECK(ol_cr_session_is_debug_mode_allowed());

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(g_debug_disabled[0], 0);
    CR_CHECK_EQ(g_cheats_value, 1);

    std::memset(g_toggles, 4, sizeof(g_toggles));
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_cheats_value, 0);
}

void test_S4d_boot_config_and_cli_overrides() {
    char msg[128] = {};
    {
        Fixture f;
        bind_config_debug_mode(f, false);
        boot_with_command_line(f, "\"D2R.exe\" -mod x -txt");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(g_debug_disabled[1], 0x77);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode disabled at boot (config)."));
        int task = 0;
        f.f108(&task, &task);
        CR_CHECK_EQ(g_cheats_value, 0);

        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg),
                    std::string("Debug mode is disabled (feature disabled by launch configuration or policy)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(std::string(msg),
                    std::string("Debug mode cannot be enabled: disabled by launch configuration or policy."));
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
    {
        Fixture f;
        bind_config_debug_mode(f, true);
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "\"D2R.exe\" -txt");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(g_cheats_value, 1);
    }
    {
        Fixture f;
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "\"D2R.exe\" -debug_mode -txt");
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode active at boot (cli)."));
    }
    {
        Fixture f;
        bind_config_debug_mode(f, false);
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "\"D2R.exe\" -debug_mode -txt");
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode active at boot (cli)."));
    }
    {
        Fixture f;
        bind_config_debug_mode(f, false);
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "\"D2R.exe\" --debug-mode");
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode active at boot (cli)."));
    }
    {
        Fixture f;
        bind_config_debug_mode(f, true);
        boot_with_command_line(f, "\"D2R.exe\" -no_debug_mode -txt");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (cli)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
    {
        Fixture f;
        bind_config_debug_mode(f, true);
        boot_with_command_line(f, "\"D2R.exe\" --no-debug-mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (cli)."));
        CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
}

void test_S4e_boot_cli_last_token_wins_and_boundaries() {
    char msg[128] = {};
    {
        Fixture f;
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "D2R.exe -no_debug_mode -debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode active at boot (cli)."));
    }
    {
        Fixture f;
        boot_with_command_line(f, "D2R.exe -debug_mode -no_debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (cli)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
    {
        Fixture f;
        boot_with_command_line(f, "D2R.exe -NO_DEBUG_MODE");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
    }
    {
        Fixture f;
        boot_with_command_line(f, "D2R.exe --No-Debug-Mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
    }
    {
        Fixture f;
        boot_with_command_line(f, "\"D2R.exe\" \"-no_debug_mode\"");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
    }
    {
        Fixture f;
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "\"D2R.exe\" \"-no_debug_mode\" \"--DEBUG-MODE\"");
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "\"D2R.exe\" -no_debug_mode2");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));
    }
    {
        Fixture f;
        bind_config_debug_mode(f, false);
        boot_with_command_line(f, "\"D2R.exe\" -debug_modes");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (config)."));
    }
}

void test_S4f_boot_mod_marker_beats_all() {
    char msg[128] = {};
    {
        Fixture f;
        g_mod_disabled = true;
        boot_with_command_line(f, "D2R.exe");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (mod)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
    {
        Fixture f;
        bind_config_debug_mode(f, true);
        g_mod_disabled = true;
        boot_with_command_line(f, "D2R.exe -debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (mod)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
}

void test_S4h_boot_and_runtime_policy_hook_beats_all() {
    char msg[128] = {};
    {
        Fixture f;
        bind_policy_disabled_debug(f, true);
        boot_with_command_line(f, "D2R.exe");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode disabled at boot (policy)."));
    }
    {
        Fixture f;
        bind_config_debug_mode(f, true);
        bind_policy_disabled_debug(f, true);
        boot_with_command_line(f, "D2R.exe -debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode disabled at boot (policy)."));

        g_debug_disabled[0] = 0;
        std::memset(g_toggles, 6, sizeof(g_toggles));
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(std::string(msg),
                    std::string("Debug mode cannot be enabled: disabled by launch configuration or policy."));
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(g_cheats_calls, 1);
        CR_CHECK_EQ(g_cheats_value, 0);
        CR_CHECK(logged("WARN Debug mode cannot be enabled: disabled by launch configuration or policy."));

        CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg),
                    std::string("Debug mode is disabled (feature disabled by launch configuration or policy)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("off", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    }
    {
        Fixture f;
        bind_policy_disabled_debug(f, true);
        g_mod_disabled = true;
        boot_with_command_line(f, "D2R.exe -debug_mode");
        CR_CHECK(logged("INFO Debug mode disabled at boot (mod)."));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)),
                    OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg), std::string("Debug mode is disabled (locked off by active mod)."));
    }
    {
        Fixture f;
        bind_policy_disabled_debug(f, false);
        boot_with_command_line(f, "D2R.exe");
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK(ol_cr_session_is_debug_mode_enabled());
        g_policy_disabled = true;
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        std::memset(g_toggles, 2, sizeof(g_toggles));
        int task = 0;
        f.f108(&task, nullptr);
        CR_CHECK_EQ(g_cheats_value, 0);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_POLICY);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
    }
}

void test_S4g_boot_unbound_logs() {
    Fixture f(true, "game.var.debug_disabled");
    boot_with_command_line(f, "D2R.exe");
    CR_CHECK(logged("ERROR MainInit: game.var.debug_disabled is unbound"));
    g_logs.clear();
    boot_with_command_line(f, "D2R.exe -debug_mode");
    CR_CHECK(logged("ERROR MainInit: game.var.debug_disabled is unbound"));
}

void test_S5_210_forwards_all_14() {
    Fixture f;
    CR_CHECK_EQ(f.f210(1, 2, 3, 0x403000, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14), static_cast<uintptr_t>(1));
    for (uintptr_t i = 0; i < 4; ++i) CR_CHECK_EQ(g_create_args[i], i == 3 ? 0x403000u : i + 1);
    for (uintptr_t i = 4; i < 14; ++i) CR_CHECK_EQ(g_create_args[i], i + 1);
    g_create_result = 0;
    CR_CHECK_EQ(f.f210(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14), static_cast<uintptr_t>(0));
}

void test_S6_109_110_table() {
    Fixture f;
    FakeUnit unit{};
    CR_CHECK_EQ(f.f109(nullptr), 99u);
    CR_CHECK_EQ(f.f110(nullptr), 99u);
    g_has_data = false;
    CR_CHECK_EQ(f.f109(&unit), 99u);
    CR_CHECK_EQ(f.f110(&unit), 99u);
    g_has_data = true;

    struct Row {
        uint32_t limit, quantity, want109, want110;
    };
    const Row rows[] = {
        {99, 0, 0, 0},      {0, 0, 99, 0},     {99, 50, 0, 50},   {150, 98, 0, 98},  {150, 99, 0, 99},
        {150, 149, 0, 99},  {150, 150, 99, 98}, {99, 99, 99, 98},  {40, 40, 99, 98},  {40, 39, 0, 39},
        {300, 254, 0, 99},  {300, 255, 99, 98},
    };
    for (const Row& r : rows) {
        g_materials_limit = r.limit;
        g_item_data.quantity = r.quantity;
        CR_CHECK_EQ(f.f109(&unit), r.want109);
        CR_CHECK_EQ(f.f110(&unit), r.want110);
    }
}

void test_S7_109_default_limit_when_unbound() {
    Fixture f(false);
    FakeUnit unit{};
    CR_CHECK_EQ(f.f109(&unit), 99u);
    CR_CHECK(logged("ERROR GetLevelCap: game.fn.item_get_data is unbound"));
}

void test_S8_216_store_and_reapply() {
    Fixture f;
    CR_CHECK_EQ(f.f216(), 0x5A);
    CR_CHECK(ol_cr_session_automap_stored());
    CR_CHECK(!ol_cr_session_automap_armed());

    int task = 0;
    f.f108(&task, nullptr);
    g_flag10 = false;
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 1);
    CR_CHECK(ol_cr_session_automap_armed());

    enter_game();
    g_player.kind = 1;
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 1);

    g_player.kind = 0;
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 2);
    CR_CHECK(g_flag10);
    CR_CHECK(!ol_cr_session_automap_armed());
}

void test_S9_reapply_retries_while_blocked() {
    Fixture f;
    f.f216();
    int task = 0;
    f.f108(&task, nullptr);
    g_flag10 = false;
    g_toggle_blocked = true;
    enter_game();
    f.frame();
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 3);
    CR_CHECK(ol_cr_session_automap_armed());
    g_toggle_blocked = false;
    f.frame();
    CR_CHECK(g_flag10);
    CR_CHECK(!ol_cr_session_automap_armed());
}

void test_S10_reapply_closes_automap_before_any_216() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    enter_game();
    g_flag10 = true;
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 1);
    CR_CHECK(!g_flag10);
    CR_CHECK(!ol_cr_session_automap_armed());
}

void test_S11_216_unbound() {
    Fixture f(false);
    CR_CHECK_EQ(f.f216(), 0);
    CR_CHECK(logged("ERROR StoreGameState: game.fn.ui_toggle_automap is unbound"));
    CR_CHECK(!ol_cr_session_automap_stored());
}

void test_S12_item_names_toggle_mode_restores_off() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    g_names_byte = 1;
    f.frame();
    CR_CHECK_EQ(g_names_set_calls, 0);
    CR_CHECK(ol_cr_session_item_names_armed());
    enter_game();
    f.frame();
    CR_CHECK_EQ(g_names_byte, 0);
    CR_CHECK_EQ(g_names_apply_calls, 1);
    CR_CHECK(!ol_cr_session_item_names_armed());
}

void test_S13_item_names_hold_mode_is_dropped() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    g_name_mode = 0;
    g_names_byte = 1;
    enter_game();
    f.frame();
    CR_CHECK_EQ(g_names_set_calls, 0);
    CR_CHECK_EQ(g_names_byte, 1);
    CR_CHECK(!ol_cr_session_item_names_armed());
}

void test_S14_item_names_matching_state_untouched() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    enter_game();
    f.frame();
    CR_CHECK_EQ(g_names_set_calls, 0);
    CR_CHECK_EQ(g_names_apply_calls, 0);
    CR_CHECK(!ol_cr_session_item_names_armed());
}

void test_S15_108_turns_item_names_off_before_any_209() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    g_names_byte = 1;
    enter_game();
    f.frame();
    CR_CHECK_EQ(g_names_byte, 0);
    CR_CHECK_EQ(g_names_apply_calls, 1);
    g_names_byte = 1;
    f.frame();
    CR_CHECK_EQ(g_names_byte, 1);
}

void test_S16_restore_waits_for_a_client_session() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    g_has_player = true;
    g_flag10 = true;
    g_names_byte = 1;
    f.frame();
    CR_CHECK_EQ(g_toggle_calls, 0);
    CR_CHECK_EQ(g_names_set_calls, 0);
    CR_CHECK(ol_cr_session_automap_armed());
    CR_CHECK(ol_cr_session_item_names_armed());
    enter_game();
    f.frame();
    CR_CHECK(!g_flag10);
    CR_CHECK_EQ(g_names_byte, 0);
    CR_CHECK(!ol_cr_session_automap_armed());
    CR_CHECK(!ol_cr_session_item_names_armed());
}

void test_S17_109_110_fail_closed_without_quantity_field() {
    Fixture f(true, "game.field.item_data.material_quantity");
    FakeUnit unit{};
    CR_CHECK_EQ(f.f109(&unit), 99u);
    CR_CHECK_EQ(f.f110(&unit), 99u);
    CR_CHECK(logged("ERROR GetLevelCap: game.field.item_data.material_quantity is unbound"));
}

void test_S18_209_latched_names_carry_into_the_next_game() {
    Fixture f;
    int task = 0;
    enter_game();
    f.f209();
    CR_CHECK_EQ(g_names_byte, 1);
    f.f108(&task, nullptr);
    g_names_byte = 0;
    f.frame();
    CR_CHECK_EQ(g_names_byte, 1);
    f.f209();
    CR_CHECK_EQ(g_names_byte, 0);
    f.f108(&task, nullptr);
    g_names_byte = 1;
    f.frame();
    CR_CHECK_EQ(g_names_byte, 0);
}

void test_S19_209_remembers_nothing_in_hold_mode() {
    Fixture f;
    int task = 0;
    g_name_mode = 0;
    f.f209();
    CR_CHECK_EQ(g_names_byte, 1);
    g_name_mode = 1;
    f.f108(&task, nullptr);
    enter_game();
    f.frame();
    CR_CHECK_EQ(g_names_byte, 0);
}

void test_S20_209_unbound() {
    Fixture f(true, "game.fn.key_show_items");
    f.f209();
    CR_CHECK_EQ(g_names_byte, 0);
    CR_CHECK(logged("ERROR ShowItemsPressed: game.fn.key_show_items is unbound"));
}

void test_S21_restore_finds_the_player_by_local_index() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    enter_game();
    g_flag10 = true;
    f.frame();
    CR_CHECK(!g_flag10);
    CR_CHECK(!ol_cr_session_automap_armed());
    CR_CHECK_EQ(g_widget_lookup_calls, 0);
}

void test_S22_runtime_set_toggle_and_query() {
    Fixture f;
    char msg[128] = {};
    CR_CHECK(ol_cr_session_is_debug_mode_enabled());

    CR_CHECK_EQ(ol_cr_session_set_debug_mode(false, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(g_debug_disabled[1], 0x77);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_cheats_calls, 1);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
    CR_CHECK(logged("INFO Debug mode disabled."));

    std::memset(g_toggles, 3, sizeof(g_toggles));
    CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode enabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 0);
    CR_CHECK_EQ(zeroed_toggles(), 0);
    CR_CHECK_EQ(g_cheats_calls, 2);
    CR_CHECK_EQ(g_cheats_value, 1);
    CR_CHECK(ol_cr_session_is_debug_mode_enabled());
    CR_CHECK(logged("INFO Debug mode enabled."));

    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_cheats_value, 0);

    std::memset(g_toggles, 2, sizeof(g_toggles));
    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode enabled."));
    CR_CHECK_EQ(g_debug_disabled[0], 0);
    CR_CHECK_EQ(zeroed_toggles(), 0);
    CR_CHECK_EQ(g_cheats_value, 1);

    g_debug_disabled[0] = 2;
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
    int task = 0;
    f.f108(&task, nullptr);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);

    CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, nullptr, 0), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(ol_cr_session_set_debug_mode(false, msg, 0), OL_CR_DEBUG_MODE_OK);
}

void test_S23_runtime_command_handler() {
    Fixture f;
    char msg[128] = {};

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command(nullptr, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode enabled."));
    CR_CHECK(ol_cr_session_is_debug_mode_enabled());

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command(" \t\r\n ", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());

    for (const char* tok : {"on", "  ON\t", "True", "\r\n1  "}) {
        g_debug_disabled[0] = 1;
        std::memset(g_toggles, 5, sizeof(g_toggles));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command(tok, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg), std::string("Debug mode enabled."));
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(zeroed_toggles(), 0);
        CR_CHECK_EQ(g_cheats_value, 1);
    }

    for (const char* tok : {"off", "\tOFF\r\n", "False", " 0 "}) {
        g_debug_disabled[0] = 0;
        std::memset(g_toggles, 5, sizeof(g_toggles));
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command(tok, msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
        CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(g_cheats_value, 0);
    }

    g_debug_disabled[0] = 0;
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("  STATUS\n", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode is enabled."));

    g_debug_disabled[0] = 1;
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode is disabled (run 'debug_mode on' to enable)."));

    g_mod_disabled = true;
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode is disabled (locked off by active mod)."));
    g_mod_disabled = false;

    const int calls_before = g_cheats_calls;
    g_debug_disabled[0] = 0;
    for (const char* bad : {"maybe", "on off", "on 1", "status extra", "2"}) {
        CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command(bad, msg, sizeof(msg)), OL_CR_DEBUG_MODE_INVALID_ARGS);
        CR_CHECK_EQ(std::string(msg), std::string("Usage: debug_mode [on|off|true|false|1|0|status]"));
        CR_CHECK_EQ(g_debug_disabled[0], 0);
        CR_CHECK_EQ(g_cheats_calls, calls_before);
    }
}

void test_S24_runtime_mod_opt_out_refusal() {
    Fixture f;
    char msg[128] = {};
    g_mod_disabled = true;
    g_debug_disabled[0] = 0;
    std::memset(g_toggles, 4, sizeof(g_toggles));
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());

    CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode cannot be enabled: disabled by the active mod."));
    CR_CHECK_EQ(g_debug_disabled[0], 1);
    CR_CHECK_EQ(zeroed_toggles(), 20);
    CR_CHECK_EQ(g_cheats_calls, 1);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK(logged("WARN Debug mode cannot be enabled: disabled by the active mod."));

    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode cannot be enabled: disabled by the active mod."));

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("on", msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_MOD);
    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("", msg, sizeof(msg)), OL_CR_DEBUG_MODE_REFUSED_BY_MOD);

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("off", msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode disabled."));
}

void test_S25_runtime_unbound_debug_disabled() {
    Fixture f(true, "game.var.debug_disabled");
    char msg[128] = {};
    CR_CHECK(!ol_cr_session_is_debug_mode_enabled());

    CR_CHECK_EQ(ol_cr_session_set_debug_mode(true, msg, sizeof(msg)), OL_CR_DEBUG_MODE_UNBOUND);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode unavailable: game debug state is unbound."));
    CR_CHECK_EQ(g_cheats_calls, 0);

    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_UNBOUND);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode unavailable: game debug state is unbound."));

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("status", msg, sizeof(msg)), OL_CR_DEBUG_MODE_UNBOUND);
    CR_CHECK_EQ(std::string(msg), std::string("Debug mode unavailable: game debug state is unbound."));

    CR_CHECK_EQ(ol_cr_session_handle_debug_mode_command("bad", msg, sizeof(msg)), OL_CR_DEBUG_MODE_INVALID_ARGS);
    CR_CHECK_EQ(std::string(msg), std::string("Usage: debug_mode [on|off|true|false|1|0|status]"));
}

void test_S26_108_respects_runtime_toggle() {
    Fixture f;
    char msg[128] = {};
    int task = 0;

    boot_with_command_line(f, "D2R.exe");
    f.f108(&task, nullptr);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);

    std::memset(g_toggles, 1, sizeof(g_toggles));
    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    f.f108(&task, nullptr);
    CR_CHECK_EQ(g_cheats_value, 1);
    CR_CHECK_EQ(zeroed_toggles(), 0);

    CR_CHECK_EQ(ol_cr_session_toggle_debug_mode(msg, sizeof(msg)), OL_CR_DEBUG_MODE_OK);
    std::memset(g_toggles, 1, sizeof(g_toggles));
    f.f108(&task, nullptr);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(zeroed_toggles(), 20);
}

void test_S27_boot_cli_skips_value_flag_operands() {
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "ol_mapper_launch.exe --mod -no_debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));
    }
    {
        Fixture f;
        g_debug_disabled[0] = 1;
        boot_with_command_line(f, "ol_mapper_launch.exe --log -debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!ol_cr_session_is_debug_mode_enabled());
        CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "ol_mapper_launch.exe -- -mod -no_debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode starts off (feature enabled; toggle in-game with debug_mode)."));
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "ol_mapper_launch.exe --image game.exe -- -no_debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (cli)."));
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        boot_with_command_line(f, "ol_mapper_launch.exe --image \"C:\\Program Files\\D2R.exe\" -- -no_debug_mode");
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(logged("INFO Debug mode disabled at boot (cli)."));
    }
}

void test_S28_108_resets_debug_disabled_when_policy_or_mod_turns_off() {
    int task = 0;
    {
        Fixture f;
        bind_policy_disabled_debug(f, false);
        g_debug_disabled[0] = 0;
        g_debug_disabled[1] = 0x77;
        std::memset(g_toggles, 5, sizeof(g_toggles));
        g_policy_disabled = true;
        f.f108(&task, nullptr);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(g_debug_disabled[1], 0x77);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(g_cheats_calls, 1);
        CR_CHECK_EQ(g_cheats_value, 0);
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        g_debug_disabled[1] = 0x77;
        std::memset(g_toggles, 6, sizeof(g_toggles));
        g_mod_disabled = true;
        f.f108(&task, nullptr);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(g_debug_disabled[1], 0x77);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(g_cheats_calls, 1);
        CR_CHECK_EQ(g_cheats_value, 0);
    }
    {
        Fixture f;
        g_debug_disabled[0] = 0;
        g_debug_disabled[1] = 0x77;
        std::memset(g_toggles, 7, sizeof(g_toggles));
        ol_cr_debug_mode_set_mod_disabled(true);
        f.f108(&task, nullptr);
        CR_CHECK_EQ(g_debug_disabled[0], 1);
        CR_CHECK_EQ(g_debug_disabled[1], 0x77);
        CR_CHECK_EQ(zeroed_toggles(), 20);
        CR_CHECK_EQ(g_cheats_calls, 1);
        CR_CHECK_EQ(g_cheats_value, 0);
        ol_cr_debug_mode_set_mod_disabled(false);
    }
}

} // namespace

int main() {
    test_S1_108_reset_log_and_cheats_on();
    test_S2_108_debug_disabled_by_game();
    test_S3_108_debug_disabled_by_mod_marker();
    test_S4_108_unbound();
    test_S4b_108_unbound_debug_flag_is_off();
    test_S4c_boot_defaults_allowed_but_off();
    test_S4d_boot_config_and_cli_overrides();
    test_S4e_boot_cli_last_token_wins_and_boundaries();
    test_S4f_boot_mod_marker_beats_all();
    test_S4g_boot_unbound_logs();
    test_S4h_boot_and_runtime_policy_hook_beats_all();
    test_S5_210_forwards_all_14();
    test_S6_109_110_table();
    test_S7_109_default_limit_when_unbound();
    test_S8_216_store_and_reapply();
    test_S9_reapply_retries_while_blocked();
    test_S10_reapply_closes_automap_before_any_216();
    test_S11_216_unbound();
    test_S12_item_names_toggle_mode_restores_off();
    test_S13_item_names_hold_mode_is_dropped();
    test_S14_item_names_matching_state_untouched();
    test_S15_108_turns_item_names_off_before_any_209();
    test_S16_restore_waits_for_a_client_session();
    test_S17_109_110_fail_closed_without_quantity_field();
    test_S18_209_latched_names_carry_into_the_next_game();
    test_S19_209_remembers_nothing_in_hold_mode();
    test_S20_209_unbound();
    test_S21_restore_finds_the_player_by_local_index();
    test_S22_runtime_set_toggle_and_query();
    test_S23_runtime_command_handler();
    test_S24_runtime_mod_opt_out_refusal();
    test_S25_runtime_unbound_debug_disabled();
    test_S26_108_respects_runtime_toggle();
    test_S27_boot_cli_skips_value_flag_operands();
    test_S28_108_resets_debug_disabled_when_policy_or_mod_turns_off();
    std::printf("session: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
