/*
 * test_session.cpp — Synthetic vectors for the session ordinals 108, 109, 110, 210 and 216.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "network.hpp"
#include "session.h"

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

struct FakeUnit {
    uint32_t kind;
};

std::vector<std::string> g_logs;
int g_task_calls = 0;
int g_cheats_calls = 0;
int32_t g_cheats_value = -1;
int32_t g_debug_disabled = 0;
bool g_config_debug_disabled = false;
uint8_t g_toggle_a = 1;
uint8_t g_toggle_b = 1;
uint8_t* g_toggles[] = {&g_toggle_a, &g_toggle_b, nullptr};
uint32_t g_materials_limit = 99;
FakeItemData g_item_data;
bool g_has_data = true;

bool g_flag10 = false;
int g_state_query_calls = 0;
FakeUnit g_player;
bool g_has_player = false;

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

uint8_t fake_state_query() {
    ++g_state_query_calls;
    g_flag10 = !g_flag10;
    return 0x5A;
}

int32_t fake_flag_query(int32_t index) { return index == 10 && g_flag10 ? 1 : 0; }

void* fake_local_player() { return g_has_player ? &g_player : nullptr; }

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

    explicit Fixture(bool bind_all = true) {
        g_logs.clear();
        g_task_calls = g_cheats_calls = g_state_query_calls = 0;
        g_cheats_value = -1;
        g_debug_disabled = 0;
        g_config_debug_disabled = false;
        g_toggle_a = g_toggle_b = 1;
        g_materials_limit = 99;
        g_item_data = {};
        g_has_data = true;
        g_flag10 = false;
        g_player = {};
        g_has_player = false;
        g_create_result = 1;
        std::memset(g_create_args, 0, sizeof(g_create_args));
        ol_cr_network_reset();
        b.set_fn("core.fn.log", reinterpret_cast<V>(fake_log));
        b.set_field("game.field.item_data.material_quantity", offsetof(FakeItemData, quantity));
        b.set_field("game.field.unit.kind", offsetof(FakeUnit, kind));
        if (bind_all) {
            b.set_fn("game.fn.native_game_task", reinterpret_cast<V>(fake_task));
            b.set_fn("game.fn.native_game_create", reinterpret_cast<V>(fake_create));
            b.set_fn("game.fn.item_get_data", reinterpret_cast<V>(fake_item_get_data));
            b.set_fn("game.fn.set_cheats_enabled", reinterpret_cast<V>(fake_set_cheats));
            b.set_fn("game.fn.game_state_query", reinterpret_cast<V>(fake_state_query));
            b.set_fn("game.fn.game_flag_query", reinterpret_cast<V>(fake_flag_query));
            b.set_fn("game.fn.client_local_player_unit", reinterpret_cast<V>(fake_local_player));
            b.set_var("game.var.debug_disabled", &g_debug_disabled);
            b.set_var("core.config.debug_disabled", &g_config_debug_disabled);
            b.set_var("core.debug.toggle_bytes", g_toggles);
            b.set_var("core.config.set_materials_limit", &g_materials_limit);
        }
        ol_cr_session_register(t.get(), b.get());
        f108 = t.find_by_ordinal<void*(void*, void*)>(108);
        f109 = t.find_by_ordinal<uint32_t(void*)>(109);
        f110 = t.find_by_ordinal<uint32_t(void*)>(110);
        f210 = t.find_by_ordinal<uintptr_t(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                           uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                           uintptr_t)>(210);
        f216 = t.find_by_ordinal<uint8_t()>(216);
    }
};

bool logged(const std::string& line) {
    for (const auto& l : g_logs)
        if (l == line) return true;
    return false;
}

void test_S1_108_reset_log_and_cheats_on() {
    Fixture f;
    ol::cr::network::leave_requested() = true;
    ol::cr::network::server_ending() = true;
    int task = 0;
    CR_CHECK(f.f108(&task, nullptr) == &task);
    CR_CHECK_EQ(g_task_calls, 1);
    CR_CHECK(logged("INFO Preparing the native game-creation task."));
    CR_CHECK(!ol::cr::network::leave_requested());
    CR_CHECK(!ol::cr::network::server_ending());
    CR_CHECK(ol_cr_session_reapply_armed());
    CR_CHECK_EQ(g_cheats_value, 1);
    CR_CHECK_EQ(g_toggle_a, 1);
}

void test_S2_108_debug_disabled_by_game() {
    Fixture f;
    g_debug_disabled = 1;
    int task = 0;
    f.f108(&task, &task);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(g_toggle_a, 0);
    CR_CHECK_EQ(g_toggle_b, 0);
}

void test_S3_108_debug_disabled_by_config() {
    Fixture f;
    g_config_debug_disabled = true;
    int task = 0;
    f.f108(&task, &task);
    CR_CHECK_EQ(g_cheats_value, 0);
    CR_CHECK_EQ(g_toggle_a, 0);
}

void test_S4_108_unbound() {
    Fixture f(false);
    int task = 0;
    CR_CHECK(f.f108(&task, nullptr) == nullptr);
    CR_CHECK(logged("ERROR CreateNativeGameTask: game.fn.native_game_task is unbound"));
    CR_CHECK(logged("ERROR CreateNativeGameTask: game.fn.set_cheats_enabled is unbound"));
    CR_CHECK(ol_cr_session_reapply_armed());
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
    CR_CHECK(ol_cr_session_has_stored_state());
    CR_CHECK(ol_cr_session_stored_state());
    CR_CHECK(!ol_cr_session_reapply_armed());

    int task = 0;
    f.f108(&task, nullptr);
    g_flag10 = false;
    ol_cr_session_ui_frame_restore();
    CR_CHECK_EQ(g_state_query_calls, 1);
    CR_CHECK(ol_cr_session_reapply_armed());

    g_has_player = true;
    g_player.kind = 1;
    ol_cr_session_ui_frame_restore();
    CR_CHECK_EQ(g_state_query_calls, 1);

    g_player.kind = 0;
    ol_cr_session_ui_frame_restore();
    CR_CHECK_EQ(g_state_query_calls, 2);
    CR_CHECK(g_flag10);
    CR_CHECK(!ol_cr_session_reapply_armed());
}

void test_S9_reapply_disarms_when_matching() {
    Fixture f;
    f.f216();
    int task = 0;
    f.f108(&task, nullptr);
    g_has_player = true;
    const int before = g_state_query_calls;
    ol_cr_session_ui_frame_restore();
    CR_CHECK_EQ(g_state_query_calls, before);
    CR_CHECK(!ol_cr_session_reapply_armed());
}

void test_S10_reapply_needs_a_stored_state() {
    Fixture f;
    int task = 0;
    f.f108(&task, nullptr);
    g_has_player = true;
    g_flag10 = true;
    ol_cr_session_ui_frame_restore();
    CR_CHECK_EQ(g_state_query_calls, 0);
    CR_CHECK(!ol_cr_session_reapply_armed());
}

void test_S11_216_unbound() {
    Fixture f(false);
    CR_CHECK_EQ(f.f216(), 0);
    CR_CHECK(logged("ERROR StoreGameState: game.fn.game_state_query is unbound"));
    CR_CHECK(!ol_cr_session_has_stored_state());
}

} // namespace

int main() {
    test_S1_108_reset_log_and_cheats_on();
    test_S2_108_debug_disabled_by_game();
    test_S3_108_debug_disabled_by_config();
    test_S4_108_unbound();
    test_S5_210_forwards_all_14();
    test_S6_109_110_table();
    test_S7_109_default_limit_when_unbound();
    test_S8_216_store_and_reapply();
    test_S9_reapply_disarms_when_matching();
    test_S10_reapply_needs_a_stored_state();
    test_S11_216_unbound();
    std::printf("session: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
