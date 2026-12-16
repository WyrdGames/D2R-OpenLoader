/*
 * test_compose.cpp — Composition test for all sixteen clean-room groups.
 *
 * Registers every group on its own and then all groups together through
 * ol_cr_register_all(), and checks that the composite table has no ordinal
 * collisions, no duplicate names and exactly the expected export count.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "kernel32.h"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/settings_host.hpp"
#include "pluginsdk.hpp"
#include "session.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct Entry {
    uint32_t    ordinal;
    std::string name;
};

std::vector<Entry> entries_of(const ol_cr_export_table_t *t) {
    std::vector<Entry> out;
    const size_t n = ol_cr_export_table_count(t);
    for (size_t i = 0; i < n; ++i) {
        uint32_t    ord  = 0;
        const char *name = nullptr;
        if (ol_cr_export_table_entry_at(t, i, &ord, &name) && name)
            out.push_back({ord, name});
    }
    return out;
}

/* Exports of one group registered alone into a fresh table. */
std::vector<Entry> register_group(const ol_cr_group_desc_t &g) {
    ol_cr_bindings_t     *b = ol_cr_bindings_create();
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    g.reg(t, b);
    std::vector<Entry> out = entries_of(t);
    CR_CHECK_EQ(ol_cr_export_table_name_count(t), out.size());
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
    return out;
}

void test_group_list() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    CR_CHECK(groups != nullptr);
    CR_CHECK_EQ(n, static_cast<size_t>(OL_CR_GROUP_COUNT));
    CR_CHECK_EQ(n, static_cast<size_t>(16));

    std::set<std::string> names;
    size_t expected_sum = 0;
    for (size_t i = 0; i < n; ++i) {
        CR_CHECK(groups[i].name != nullptr);
        CR_CHECK(groups[i].reg != nullptr);
        CR_CHECK(groups[i].expected > 0);
        names.insert(groups[i].name);
        expected_sum += groups[i].expected;
    }
    CR_CHECK_EQ(names.size(), n);
    CR_CHECK_EQ(expected_sum, static_cast<size_t>(OL_CR_EXPORT_TOTAL));
    CR_CHECK_EQ(expected_sum, static_cast<size_t>(763));
}

void test_each_group_alone() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    size_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        const std::vector<Entry> e = register_group(groups[i]);
        if (e.size() != groups[i].expected)
            std::fprintf(stderr, "group %s registered %zu, expected %zu\n",
                         groups[i].name, e.size(), groups[i].expected);
        CR_CHECK_EQ(e.size(), groups[i].expected);
        sum += e.size();
    }
    CR_CHECK_EQ(sum, static_cast<size_t>(OL_CR_EXPORT_TOTAL));
}

void test_kernel32_split() {
    /* 267 forwarder descriptors; every other export is implemented. */
    CR_CHECK_EQ(ol_cr_kernel32_fwd_count(), static_cast<size_t>(267));
    CR_CHECK_EQ(OL_CR_EXPORT_TOTAL - ol_cr_kernel32_fwd_count(),
                static_cast<size_t>(496));
}

void test_no_cross_group_collisions() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    std::map<uint32_t, std::string>    ord_owner;
    std::map<std::string, std::string> name_owner;
    size_t ord_collisions = 0, name_collisions = 0;
    for (size_t i = 0; i < n; ++i) {
        for (const Entry &e : register_group(groups[i])) {
            auto [oit, onew] = ord_owner.emplace(e.ordinal, groups[i].name);
            if (!onew) {
                ++ord_collisions;
                std::fprintf(stderr, "ordinal %u in %s and %s\n", e.ordinal,
                             oit->second.c_str(), groups[i].name);
            }
            auto [nit, nnew] = name_owner.emplace(e.name, groups[i].name);
            if (!nnew) {
                ++name_collisions;
                std::fprintf(stderr, "name %s in %s and %s\n", e.name.c_str(),
                             nit->second.c_str(), groups[i].name);
            }
        }
    }
    CR_CHECK_EQ(ord_collisions, static_cast<size_t>(0));
    CR_CHECK_EQ(name_collisions, static_cast<size_t>(0));
    CR_CHECK_EQ(ord_owner.size(), static_cast<size_t>(OL_CR_EXPORT_TOTAL));
    CR_CHECK_EQ(name_owner.size(), static_cast<size_t>(OL_CR_EXPORT_TOTAL));
}

void test_register_all() {
    ol_cr_bindings_t     *b = ol_cr_bindings_create();
    ol_cr_export_table_t *t = ol_cr_export_table_create();

    CR_CHECK_EQ(ol_cr_register_all(nullptr, b), static_cast<size_t>(0));
    CR_CHECK_EQ(ol_cr_register_all(t, nullptr), static_cast<size_t>(0));
    CR_CHECK_EQ(ol_cr_export_table_count(t), static_cast<size_t>(0));

    const size_t total = ol_cr_register_all(t, b);
    CR_CHECK_EQ(total, static_cast<size_t>(OL_CR_EXPORT_TOTAL));
    CR_CHECK_EQ(ol_cr_export_table_count(t), static_cast<size_t>(763));
    CR_CHECK_EQ(ol_cr_export_table_name_count(t), static_cast<size_t>(763));

    /* Every export is reachable by ordinal and by name, and both agree. */
    size_t unresolved = 0;
    for (const Entry &e : entries_of(t)) {
        void *by_ord  = ol_cr_export_table_find_by_ordinal(t, e.ordinal);
        void *by_name = ol_cr_export_table_find_by_name(t, e.name.c_str());
        if (!by_ord || by_ord != by_name) ++unresolved;
    }
    CR_CHECK_EQ(unresolved, static_cast<size_t>(0));

    /* A second pass adds nothing: every ordinal is already taken. */
    CR_CHECK_EQ(ol_cr_register_all(t, b), static_cast<size_t>(763));

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

void test_entry_at_bounds() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    uint32_t    ord  = 0;
    const char *name = nullptr;
    CR_CHECK(!ol_cr_export_table_entry_at(nullptr, 0, &ord, &name));
    CR_CHECK(!ol_cr_export_table_entry_at(t, 0, &ord, &name));
    CR_CHECK(ol_cr_export_table_register(t, 7, "Seven", &cr_test::stub_fn));
    CR_CHECK(ol_cr_export_table_entry_at(t, 0, &ord, &name));
    CR_CHECK_EQ(ord, static_cast<uint32_t>(7));
    CR_CHECK(name && std::strcmp(name, "Seven") == 0);
    CR_CHECK(ol_cr_export_table_entry_at(t, 0, nullptr, nullptr));
    CR_CHECK(!ol_cr_export_table_entry_at(t, 1, &ord, &name));
    CR_CHECK_EQ(ol_cr_export_table_name_count(nullptr), static_cast<size_t>(0));
    ol_cr_export_table_destroy(t);
}

const ol_cr_required_binding_t *noname_required() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    for (size_t i = 0; i < n; ++i)
        if (std::strcmp(groups[i].name, "noname") == 0) return groups[i].required;
    return nullptr;
}

int g_required_var = 0;

void bind_one(ol_cr_bindings_t *b, const ol_cr_required_binding_t *r) {
    if (r->kind == OL_CR_BIND_FIELD)
        CR_CHECK(ol_cr_bindings_set_field(b, r->name, 0));
    else if (r->kind == OL_CR_BIND_CONST)
        CR_CHECK(ol_cr_bindings_set_const(b, r->name, 0));
    else if (r->kind == OL_CR_BIND_VAR)
        CR_CHECK(ol_cr_bindings_set_var(b, r->name, &g_required_var));
    else
        CR_CHECK(ol_cr_bindings_set_fn(b, r->name, &cr_test::stub_fn));
}

// Binds the required names of every group but noname, whose list the tests below walk one name at a time.
void bind_other_groups_required(ol_cr_bindings_t *b) {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    for (size_t i = 0; i < n; ++i) {
        if (!groups[i].required || std::strcmp(groups[i].name, "noname") == 0) continue;
        for (const ol_cr_required_binding_t *r = groups[i].required; r->name; ++r) bind_one(b, r);
    }
}

std::vector<ol_cr_required_binding_t> data_required() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    std::vector<ol_cr_required_binding_t> out;
    for (size_t i = 0; i < n; ++i)
        if (groups[i].required)
            for (const ol_cr_required_binding_t *r = groups[i].required; r->name; ++r) out.push_back(*r);
    return out;
}

void bind_value(ol_cr_bindings_t *b, const ol_cr_required_binding_t &r) { bind_one(b, &r); }

ol_cr_bindings_t *bind_all_required() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    bind_other_groups_required(b);
    for (const ol_cr_required_binding_t *r = noname_required(); r->name; ++r) bind_one(b, r);
    CR_CHECK(ol_cr_first_unbound_required(b) == nullptr);
    return b;
}

void test_required_binding_wrong_kind() {
    const struct {
        const char          *name;
        ol_cr_binding_kind_t kind;
        intptr_t             value;
    } wrong[] = {
        {"game.fn.begin_thread", OL_CR_BIND_FIELD, 0x10},
        {"game.fn.key_up", OL_CR_BIND_CONST, 1},
        {"game.fn.text_locale", OL_CR_BIND_VAR, 0},
        {"game.field.archive_request.data_path", OL_CR_BIND_FN, 0},
        {"game.field.archive_request.static_config", OL_CR_BIND_CONST, 0x51},
    };
    for (const auto &w : wrong) {
        ol_cr_bindings_t *b = bind_all_required();
        ol_cr_binding_value_t value{};
        int var = 0;
        if (w.kind == OL_CR_BIND_FN) value.fn = &cr_test::stub_fn;
        else if (w.kind == OL_CR_BIND_VAR) value.var = &var;
        else value.field = w.value;
        CR_CHECK(ol_cr_bindings_set(b, w.name, w.kind, value));
        const char *missing = ol_cr_first_unbound_required(b);
        CR_CHECK(missing && std::strcmp(missing, w.name) == 0);
        CR_CHECK(!ol_cr_bindings_is_bound(b, w.name, w.kind == OL_CR_BIND_FN ? OL_CR_BIND_FIELD : OL_CR_BIND_FN));
        CR_CHECK(ol_cr_bindings_is_bound(b, w.name, w.kind));
        ol_cr_bindings_destroy(b);
    }
    CR_CHECK(!ol_cr_bindings_is_bound(nullptr, "game.fn.key_up", OL_CR_BIND_FN));
}

// A missing forward binding of the encounter, input and language-pack exports stops start-up with its own name.
void test_q7_required_bindings() {
    const char *const names[] = {"game.fn.broadcast_to_clients",
                                 "game.fn.room_level_id",
                                 "game.fn.room_level_id_drlg",
                                 "game.field.level_table",
                                 "game.fn.spawn_monster_minions",
                                 "game.fn.monster_treasure_class",
                                 "game.fn.apply_monster_tier",
                                 "game.fn.roll_monster_modifiers",
                                 "game.fn.assign_monster_modifier",
                                 "game.fn.register_input_handler",
                                 "game.fn.enumerate_language_pack",
                                 "game.fn.keybind_panel_build_list",
                                 "game.fn.keybind_panel_on_message",
                                 "game.fn.keybind_assign",
                                 "game.fn.keybind_clear",
                                 "game.fn.keybind_action_name",
                                 "game.fn.keybind_key_text",
                                 "game.fn.keybind_is_bound",
                                 "game.const.server_manager.start_listener_slot",
                                 "game.fn.net_client_session_start",
                                 "game.fn.mp_panel_refresh_password",
                                 "game.fn.mp_panel_on_message",
                                 "game.fn.mp_panel_build_text"};
    for (const char *name : names) {
        ol_cr_bindings_t *b = ol_cr_bindings_create();
        bind_other_groups_required(b);
        for (const ol_cr_required_binding_t *r = noname_required(); r->name; ++r) {
            if (std::strcmp(r->name, name) == 0) continue;
            bind_one(b, r);
        }
        const char *missing = ol_cr_first_unbound_required(b);
        CR_CHECK(missing && std::strcmp(missing, name) == 0);
        ol_cr_bindings_destroy(b);
    }

    // 113 only labels the title screen, and 1117 still returns its level id without the counter field.
    for (const ol_cr_required_binding_t *r = noname_required(); r->name; ++r) {
        CR_CHECK(std::strcmp(r->name, "game.fn.label_set_text") != 0);
        CR_CHECK(std::strcmp(r->name, "game.field.level_entry.activation_count") != 0);
        CR_CHECK(std::strcmp(r->name, "game.fn.net_address_to_text") != 0);
        CR_CHECK(std::strcmp(r->name, "game.fn.log_message") != 0);
    }
    ol_cr_bindings_t *all = bind_all_required();
    CR_CHECK(ol_cr_first_unbound_required(all) == nullptr);
    ol_cr_bindings_destroy(all);
}

void test_required_bindings() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();

    const char *missing = ol_cr_first_unbound_required(b);
    const std::vector<ol_cr_required_binding_t> data_list = data_required();
    CR_CHECK(!data_list.empty());
    CR_CHECK(missing && std::strcmp(missing, data_list.front().name) == 0);
    missing = ol_cr_first_unbound_required(nullptr);
    CR_CHECK(missing && std::strcmp(missing, data_list.front().name) == 0);

    for (const ol_cr_required_binding_t &r : data_list) {
        if (ol_cr_bindings_is_bound(b, r.name, r.kind)) continue;
        missing = ol_cr_first_unbound_required(b);
        CR_CHECK(missing && std::strcmp(missing, r.name) == 0);
        bind_value(b, r);
    }

    ol_cr_bindings_destroy(b);
    b = ol_cr_bindings_create();
    bind_other_groups_required(b);
    missing = ol_cr_first_unbound_required(b);
    CR_CHECK(missing && std::strcmp(missing, "game.fn.platform_factory") == 0);
    CR_CHECK(ol_cr_bindings_set_fn(b, "game.fn.platform_factory", nullptr));
    missing = ol_cr_first_unbound_required(b);
    CR_CHECK(missing && std::strcmp(missing, "game.fn.platform_factory") == 0);

    ol_cr_bindings_destroy(b);
    b = ol_cr_bindings_create();
    bind_other_groups_required(b);
    const struct {
        const char          *name;
        ol_cr_binding_kind_t kind;
    } required[] = {
        {"game.fn.platform_factory", OL_CR_BIND_FN},    {"game.fn.parse_launch_params", OL_CR_BIND_FN},
        {"game.fn.begin_thread", OL_CR_BIND_FN},        {"game.fn.text_locale", OL_CR_BIND_FN},
        {"game.fn.audio_locale", OL_CR_BIND_FN},        {"game.fn.memory_budget", OL_CR_BIND_FN},
        {"game.fn.table_bin_build", OL_CR_BIND_FN},     {"game.fn.native_game_task", OL_CR_BIND_FN},
        {"game.fn.key_down", OL_CR_BIND_FN},            {"game.fn.key_up", OL_CR_BIND_FN},
        {"game.fn.panel_186", OL_CR_BIND_FN},           {"game.fn.panel_187", OL_CR_BIND_FN},
        {"game.fn.panel_188", OL_CR_BIND_FN},           {"game.fn.panel_189", OL_CR_BIND_FN},
        {"game.fn.panel_190", OL_CR_BIND_FN},           {"game.fn.panel_1068", OL_CR_BIND_FN},
        {"game.fn.stage_ui_extensions", OL_CR_BIND_FN},
        {"game.fn.stage_console_and_plugins", OL_CR_BIND_FN},
        {"game.fn.stage_mount_archives", OL_CR_BIND_FN},
        {"game.fn.stage_common_data_overlay", OL_CR_BIND_FN},
        {"game.fn.stage_frontend_launch_task", OL_CR_BIND_FN},
        {"game.fn.stage_platform_services", OL_CR_BIND_FN},
        {"game.fn.network_init", OL_CR_BIND_FN},
        {"game.fn.stage_task_manager", OL_CR_BIND_FN},
        {"game.fn.stage_job_system", OL_CR_BIND_FN},
        {"game.fn.stage_huffman_tables", OL_CR_BIND_FN},
        {"game.fn.stage_language_settings", OL_CR_BIND_FN},
        {"game.fn.stage_startup_action", OL_CR_BIND_FN},
        {"game.fn.stage_input_events", OL_CR_BIND_FN},
        {"game.fn.stage_ui_system", OL_CR_BIND_FN},
        {"game.fn.stage_sound_tables", OL_CR_BIND_FN},
        {"game.fn.stage_ui_panels", OL_CR_BIND_FN},
        {"game.fn.stage_string_tables", OL_CR_BIND_FN},
        {"game.fn.stage_graphics_context", OL_CR_BIND_FN},
        {"game.fn.stage_render_context", OL_CR_BIND_FN},
        {"game.fn.stage_shutdown", OL_CR_BIND_FN},
        {"game.fn.server_dispatch_client_message", OL_CR_BIND_FN},
        {"game.fn.client_main_loop", OL_CR_BIND_FN},
        {"game.field.archive_request.build_info_path", OL_CR_BIND_FIELD},
        {"game.field.archive_request.data_path", OL_CR_BIND_FIELD},
        {"game.field.archive_request.app_id_backed", OL_CR_BIND_FIELD},
        {"game.field.archive_request.static_config", OL_CR_BIND_FIELD},
        {"game.fn.broadcast_to_clients", OL_CR_BIND_FN},
        {"game.fn.room_level_id", OL_CR_BIND_FN},
        {"game.fn.room_level_id_drlg", OL_CR_BIND_FN},
        {"game.field.level_table", OL_CR_BIND_FIELD},
        {"game.fn.spawn_monster_minions", OL_CR_BIND_FN},
        {"game.fn.monster_treasure_class", OL_CR_BIND_FN},
        {"game.fn.apply_monster_tier", OL_CR_BIND_FN},
        {"game.fn.roll_monster_modifiers", OL_CR_BIND_FN},
        {"game.fn.assign_monster_modifier", OL_CR_BIND_FN},
        {"game.fn.register_input_handler", OL_CR_BIND_FN},
        {"game.fn.enumerate_language_pack", OL_CR_BIND_FN},
        {"game.fn.keybind_panel_build_list", OL_CR_BIND_FN},
        {"game.fn.keybind_panel_on_message", OL_CR_BIND_FN},
        {"game.fn.keybind_assign", OL_CR_BIND_FN},
        {"game.fn.keybind_clear", OL_CR_BIND_FN},
        {"game.fn.keybind_action_name", OL_CR_BIND_FN},
        {"game.fn.keybind_key_text", OL_CR_BIND_FN},
        {"game.fn.keybind_is_bound", OL_CR_BIND_FN},
        {"game.const.server_manager.start_listener_slot", OL_CR_BIND_CONST},
        {"game.fn.net_client_session_start", OL_CR_BIND_FN},
        {"game.fn.mp_panel_refresh_password", OL_CR_BIND_FN},
        {"game.fn.mp_panel_on_message", OL_CR_BIND_FN},
        {"game.fn.mp_panel_build_text", OL_CR_BIND_FN},
    };
    for (const auto &r : required) {
        missing = ol_cr_first_unbound_required(b);
        CR_CHECK(missing && std::strcmp(missing, r.name) == 0);
        if (r.kind == OL_CR_BIND_FIELD)
            CR_CHECK(ol_cr_bindings_set_field(b, r.name, 0));
        else if (r.kind == OL_CR_BIND_CONST)
            CR_CHECK(ol_cr_bindings_set_const(b, r.name, 0));
        else
            CR_CHECK(ol_cr_bindings_set_fn(b, r.name, &cr_test::stub_fn));
    }
    // What is left is the game's originals of the group's wrappers, then the two fault bindings other groups bound already.
    for (const ol_cr_required_binding_t *r = noname_required(); r->name; ++r) {
        if (ol_cr_bindings_is_bound(b, r->name, r->kind)) continue;
        missing = ol_cr_first_unbound_required(b);
        CR_CHECK(missing && std::strcmp(missing, r->name) == 0);
        bind_one(b, r);
    }
    CR_CHECK(ol_cr_first_unbound_required(b) == nullptr);
    ol_cr_bindings_destroy(b);

    size_t listed = 0;
    for (const ol_cr_required_binding_t *r = noname_required(); r->name; ++r) {
        if (listed >= sizeof(required) / sizeof(required[0])) break;
        CR_CHECK(std::strcmp(r->name, required[listed].name) == 0);
        CR_CHECK_EQ(r->kind, required[listed].kind);
        ++listed;
    }
    CR_CHECK_EQ(listed, sizeof(required) / sizeof(required[0]));

    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    size_t with_required = 0;
    for (size_t i = 0; i < n; ++i)
        if (groups[i].required) ++with_required;
    CR_CHECK_EQ(with_required, n);
}

const ol_cr_required_binding_t *required_of(const char *group) {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    for (size_t i = 0; i < n; ++i)
        if (std::strcmp(groups[i].name, group) == 0) return groups[i].required;
    return nullptr;
}

bool lists(const char *group, const char *name, ol_cr_binding_kind_t kind) {
    const ol_cr_required_binding_t *r = required_of(group);
    for (; r && r->name; ++r)
        if (std::strcmp(r->name, name) == 0) return r->kind == kind;
    return false;
}

// Every name the combat, items and network groups require is checked on its own, and the contract names are listed with the right kind.
void test_game_contract_required() {
    CR_CHECK(lists("combat", "game.fn.unit_position_xy", OL_CR_BIND_FN));
    CR_CHECK(lists("combat", "game.var.calc_function_table", OL_CR_BIND_VAR));
    CR_CHECK(lists("combat", "game.field.unit.seed", OL_CR_BIND_FIELD));
    CR_CHECK(lists("combat", "game.field.unit.flags2", OL_CR_BIND_FIELD));
    CR_CHECK(lists("combat", "game.const.unit_flag_has_owner", OL_CR_BIND_CONST));
    CR_CHECK(lists("items", "game.var.session", OL_CR_BIND_VAR));
    CR_CHECK(lists("items", "game.fn.ui_message_build", OL_CR_BIND_FN));
    CR_CHECK(lists("items", "game.field.ui_message.argument", OL_CR_BIND_FIELD));
    CR_CHECK(lists("network", "game.var.active_session", OL_CR_BIND_VAR));
    CR_CHECK(!lists("items", "game.fn.ui_message_init", OL_CR_BIND_FN));
    CR_CHECK(!lists("items", "game.fn.ui_message_set_target", OL_CR_BIND_FN));

    const char *const groups[] = {"combat", "items", "network", "world", "frontend", "ui", "console", "stash"};
    for (const char *group : groups) {
        const ol_cr_required_binding_t *list = required_of(group);
        CR_CHECK(list != nullptr);
        for (const ol_cr_required_binding_t *skip = list; list && skip->name; ++skip) {
            ol_cr_bindings_t *probe = ol_cr_bindings_create();
            size_t n = 0;
            const ol_cr_group_desc_t *all = ol_cr_groups(&n);
            for (size_t i = 0; i < n; ++i) {
                if (!all[i].required) continue;
                for (const ol_cr_required_binding_t *r = all[i].required; r->name; ++r)
                    if (std::strcmp(r->name, skip->name) != 0) bind_one(probe, r);
            }
            const char *missing = ol_cr_first_unbound_required(probe);
            CR_CHECK(missing && std::strcmp(missing, skip->name) == 0);
            ol_cr_bindings_destroy(probe);
        }
    }
}


// Both fault bindings are functions on every group's list.
void test_fault_bindings_required() {
    size_t n = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&n);
    for (size_t i = 0; i < n; ++i) {
        CR_CHECK(lists(groups[i].name, "core.fault.in_gameplay", OL_CR_BIND_FN));
        CR_CHECK(lists(groups[i].name, "core.fault.end_process", OL_CR_BIND_FN));
    }
    for (const char *name : {"core.fault.in_gameplay", "core.fault.end_process"}) {
        ol_cr_bindings_t *probe = bind_all_required();
        CR_CHECK(ol_cr_bindings_set_fn(probe, name, nullptr));
        const char *missing = ol_cr_first_unbound_required(probe);
        CR_CHECK(missing && std::strcmp(missing, name) == 0);
        ol_cr_bindings_destroy(probe);
    }
}

// The game's original of every wrapper export is on its group's list, so an unbound original stops attach.
const struct {
    const char *group;
    const char *name;
} kWrapperOriginals[] = {
    {"combat", "game.fn.orig_ApplyAuraEnchanted"},
    {"combat", "game.fn.orig_ApplyBindDemonBoundStats"},
    {"combat", "game.fn.orig_ApplyResistanceComponentWithPrimeEvilThreat"},
    {"combat", "game.fn.orig_ClientDoHerald"},
    {"combat", "game.fn.orig_ClientSkillStartBindDemon"},
    {"combat", "game.fn.orig_CreateMirroredUnitInstance"},
    {"combat", "game.fn.orig_FinalizeMissileLinkSpawn"},
    {"combat", "game.fn.orig_FormatItemDamageWithChronicleRanges"},
    {"combat", "game.fn.orig_PrepareBindDemonRules"},
    {"combat", "game.fn.orig_ProcessMonsterSpecialEndDeath"},
    {"combat", "game.fn.orig_ProgressClientLeapWithLandingRecovery"},
    {"combat", "game.fn.orig_ReconstructCreatedMissile"},
    {"combat", "game.fn.orig_ScoreAiThink4TargetWithPrimeEvilThreat"},
    {"combat", "game.fn.orig_ScoreBaalTargetWithPrimeEvilThreat"},
    {"combat", "game.fn.orig_SendDebugMissileUpdateToObservers"},
    {"combat", "game.fn.orig_ServerSkillDoHexBane"},
    {"combat", "game.fn.orig_ServerSkillDoSigilDeath"},
    {"items", "game.fn.original_ActivateBeltItem"},
    {"items", "game.fn.original_ActivateInventoryGridWidget"},
    {"items", "game.fn.original_BuildItemTooltipWithStatRanges"},
    {"items", "game.fn.original_DispatchWidgetTooltipWithStatRangeHint"},
    {"items", "game.fn.original_DrawInventoryGridItemPlacement"},
    {"items", "game.fn.original_FormatItemEligibilityNotice"},
    {"items", "game.fn.original_GetItemName"},
    {"items", "game.fn.original_PersistChronicleRewardSelection"},
    {"items", "game.fn.original_PickupItemFromInventoryGridWidget"},
    {"items", "game.fn.original_PutItemInInventoryGridWidget"},
    {"items", "game.fn.original_ReceiveChronicleUpdateWithRewardRestore"},
    {"items", "game.fn.original_RelocateItemInLocationModel"},
    {"items", "game.fn.original_ResolveCustomPlayerPageInventoryRecordId"},
    {"items", "game.fn.original_ResolveInventoryGridInfo"},
    {"items", "game.fn.original_UpdateInventoryItemControllerLegend"},
    {"frontend", "game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning"},
    {"frontend", "game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning"},
    {"frontend", "game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning"},
    {"network", "game.fn.orig_AddPlayerToGame"},
    {"network", "game.fn.orig_BeginActiveGameShutdown"},
    {"network", "game.fn.orig_CopyTcpSocketPendingReadCallbackRetained"},
    {"network", "game.fn.orig_DestroyTcpSocketPendingReadCallbackRetained"},
    {"network", "game.fn.orig_DisplayServerChatMessage"},
    {"network", "game.fn.orig_DisplayServerSystemMessage"},
    {"network", "game.fn.orig_HandleClientEndGameCommand"},
    {"network", "game.fn.orig_HandleServerControlPacket"},
    {"network", "game.fn.orig_MoveTcpSocketPendingReadCallbackRetained"},
    {"network", "game.fn.orig_NotifyServerListenerFailed"},
    {"network", "game.fn.orig_NotifyServerListenerReady"},
    {"network", "game.fn.orig_ProcessTcpSocketPendingReadsSynchronized"},
    {"network", "game.fn.orig_PushChatEntry"},
    {"network", "game.fn.orig_ReceiveServerEndGame"},
    {"network", "game.fn.orig_RemoveClientFromGame"},
    {"network", "game.fn.orig_RequestActiveGameShutdown"},
    {"network", "game.fn.orig_ResetPacketStreamParser"},
    {"network", "game.fn.orig_SendActiveGameSessionPacket"},
    {"network", "game.fn.orig_SendServerDisconnectCommandByClientId"},
    {"network", "game.fn.orig_StopServerPacketQueueManager"},
    {"network", "game.fn.orig_UpdateClientsAndAutosave"},
    {"ui", "game.fn.orig_AddDefaultImGuiFontWithUnicode"},
    {"ui", "game.fn.orig_DrawDesecratedZonesDebugPanel"},
    {"ui", "game.fn.orig_DrawPanelManagerWithReloadScreen"},
    {"ui", "game.fn.orig_FinalizeImGuiFrameWithPluginOverlays"},
    {"ui", "game.fn.orig_FindOrLoadMeshTextureForNullSafeCaller"},
    {"ui", "game.fn.orig_FindOrLoadTextureForNullSafeCaller"},
    {"ui", "game.fn.orig_LoadPopcornTextureWithoutInvalidOutput"},
    {"ui", "game.fn.orig_LoadVfxTextureWithoutInvalidSlot"},
    {"ui", "game.fn.orig_ReloadTextRenderResourcesAndFonts"},
    {"console", "game.fn.original_EnqueueFormattedMessageV"},
    {"console", "game.fn.original_ShowTerrorZoneLevelMessage"},
    {"world", "game.fn.orig_AllocateActiveRoom"},
    {"world", "game.fn.orig_CreateUnitClone"},
    {"world", "game.fn.orig_FindGroundDropPosition"},
    {"world", "game.fn.orig_GenerateOutdoorLevel"},
    {"world", "game.fn.orig_PopulateRoomSpecialMonsters"},
    {"world", "game.fn.orig_ReinstanceUnit"},
    {"noname", "game.slot.archive_lookup"},
    {"noname", "game.slot.archive_open"},
    {"noname", "game.slot.archive_open_logged"},
    {"noname", "game.slot.async_cancel_by_id"},
    {"noname", "game.slot.build_layout"},
    {"noname", "game.slot.casc_archive_init"},
    {"noname", "game.slot.casc_fetch_keep"},
    {"noname", "game.slot.casc_file_lookup"},
    {"noname", "game.slot.casc_file_manager"},
    {"noname", "game.slot.casc_file_manifest"},
    {"noname", "game.slot.casc_index_manifest"},
    {"noname", "game.slot.casc_make_resident_req"},
    {"noname", "game.slot.casc_make_resident_wait"},
    {"noname", "game.slot.casc_materialize"},
    {"noname", "game.slot.casc_metadata_batch"},
    {"noname", "game.slot.casc_open_tact"},
    {"noname", "game.slot.casc_prefetch_summary"},
    {"noname", "game.slot.casc_progress_cb"},
    {"noname", "game.slot.casc_residency"},
    {"noname", "game.slot.casc_resolve_metadata"},
    {"noname", "game.slot.casc_selected_files"},
    {"noname", "game.slot.casc_tvfs_parse"},
    {"noname", "game.slot.data_request_complete"},
    {"noname", "game.slot.dispatch_inbound"},
    {"noname", "game.slot.dispatch_outbound"},
    {"noname", "game.slot.draw_name_icon"},
    {"noname", "game.slot.encounter_1070"},
    {"noname", "game.slot.excel_read_archive"},
    {"noname", "game.slot.frame_passthrough"},
    {"noname", "game.slot.host_getter_original"},
    {"noname", "game.slot.host_param_original"},
    {"noname", "game.slot.inventory_grid"},
    {"noname", "game.slot.load_controller_layout"},
    {"noname", "game.slot.load_panel"},
    {"noname", "game.slot.load_string_file"},
    {"noname", "game.slot.monster_death_original"},
    {"noname", "game.slot.protocol_original"},
    {"noname", "game.slot.query_1135"},
    {"noname", "game.slot.release_1135"},
    {"noname", "game.slot.suppressed_118"},
    {"noname", "game.slot.suppressed_119"},
    {"noname", "game.slot.suppressed_120"},
    {"noname", "game.slot.suppressed_195"},
    {"noname", "game.slot.unit_state_1072"},
    {"noname", "game.slot.write_original"},
    {"stash", "game.slot.build_shared_tab_list"},
    {"stash", "game.slot.create_model_component"},
    {"stash", "game.slot.load_unit_definition"},
    {"stash", "game.slot.release_render_entity"},
    {"stash", "game.slot.select_stash_panel_unit"},
    {"stash", "game.slot.shared_stash_142"},
    {"stash", "game.slot.translate_client_unit"},
};

void test_originals_required() {
    for (const auto &o : kWrapperOriginals) CR_CHECK(lists(o.group, o.name, OL_CR_BIND_FN));
    CR_CHECK_EQ(sizeof(kWrapperOriginals) / sizeof(kWrapperOriginals[0]), static_cast<size_t>(125));

    // Export 172 calls no game routine in the reference, so there is no original to require.
    CR_CHECK(!lists("noname", "game.slot.casc_prefetch_cb", OL_CR_BIND_FN));

    for (const auto &o : kWrapperOriginals) {
        ol_cr_bindings_t *probe = bind_all_required();
        CR_CHECK(ol_cr_bindings_set_fn(probe, o.name, nullptr));
        const char *missing = ol_cr_first_unbound_required(probe);
        CR_CHECK(missing && std::strcmp(missing, o.name) == 0);
        ol_cr_bindings_destroy(probe);
    }
}

int32_t g_e2e_cheats = 0;

int32_t e2e_get_cheats() { return g_e2e_cheats; }
void e2e_set_cheats(int32_t v) { g_e2e_cheats = v; }
void *e2e_native_game_task(void *task, void *) { return task; }

struct DebugModeE2E {
    ol::cr::Bindings b;
    ol::cr::ExportTable t;
    uint8_t debug_disabled = 0;
    uint8_t toggles[20]{};
    char cmdline[256]{};
    D2RL::CoreExports::IsDebugModeEnabledFn is_debug = nullptr;
    D2RL::CoreExports::ExecuteConsoleCommandFn exec_cmd = nullptr;
    void *(*noname_108)(void *, void *) = nullptr;

    void setup(const char *cli) {
        g_e2e_cheats = 0;
        debug_disabled = 0;
        std::memset(toggles, 1, sizeof(toggles));
        std::snprintf(cmdline, sizeof(cmdline), "%s", cli);

        CR_CHECK(openloader::compat::SettingsHost::Bind(b.get()));
        b.set_var("game.var.debug_disabled", &debug_disabled);
        for (int i = 0; i < 20; ++i) {
            char name[48];
            std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
            b.set_var(name, &toggles[i]);
        }
        b.set_var("game.var.launch_command_line_a", cmdline);
        b.set_fn("game.fn.get_cheats_enabled", reinterpret_cast<void (*)(void)>(&e2e_get_cheats));
        b.set_fn("game.fn.set_cheats_enabled", reinterpret_cast<void (*)(void)>(&e2e_set_cheats));
        b.set_fn("game.fn.native_game_task", reinterpret_cast<void (*)(void)>(&e2e_native_game_task));

        CR_CHECK_EQ(ol_cr_register_all(t.get(), b.get()), static_cast<size_t>(OL_CR_EXPORT_TOTAL));

        auto &ps = ol::cr::pluginsdk::get_state();
        ps.ui_thread = std::this_thread::get_id();
        ps.ui_thread_set = true;

        is_debug = reinterpret_cast<D2RL::CoreExports::IsDebugModeEnabledFn>(
            ol_cr_export_table_find_by_ordinal(t.get(), 3));
        exec_cmd = reinterpret_cast<D2RL::CoreExports::ExecuteConsoleCommandFn>(
            ol_cr_export_table_find_by_ordinal(t.get(), 14));
        noname_108 = reinterpret_cast<void *(*)(void *, void *)>(
            ol_cr_export_table_find_by_ordinal(t.get(), 108));
        CR_CHECK(is_debug != nullptr);
        CR_CHECK(exec_cmd != nullptr);
        CR_CHECK(noname_108 != nullptr);
    }
};

void test_debug_mode_e2e_integration() {
    using openloader::compat::SettingsHost;
    using openloader::compat::SettingsHostSources;

    // a) SettingsHost debugMode = false refuses runtime debug_mode on across session + pluginsdk.
    {
        SettingsHostSources sources{};
        sources.debugMode = false;
        SettingsHost host(sources);
        CR_CHECK(host.Install());

        DebugModeE2E env;
        env.setup("D2R.exe");
        ol_cr_session_boot_debug_policy();

        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!env.is_debug());

        auto &ps = ol::cr::pluginsdk::get_state();
        ps.entries.clear();
        CR_CHECK(env.exec_cmd("debug_mode on"));
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK_EQ(g_e2e_cheats, 0);
        CR_CHECK(!env.is_debug());
        CR_CHECK(!ps.entries.empty());
        if (!ps.entries.empty()) {
            CR_CHECK_EQ(ps.entries.back().kind, static_cast<int32_t>(D2RL::CoreExports::MessageKind::Error));
            CR_CHECK(ps.entries.back().text.find("launch configuration or policy") != std::string::npos);
        }
    }

    // b) Default SettingsHost (debugMode = true) + CLI -no_debug_mode refuses runtime debug_mode on.
    {
        SettingsHost host(SettingsHostSources{});
        CR_CHECK(host.Install());

        DebugModeE2E env;
        env.setup("D2R.exe -no_debug_mode");
        ol_cr_session_boot_debug_policy();

        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!env.is_debug());

        auto &ps = ol::cr::pluginsdk::get_state();
        ps.entries.clear();
        CR_CHECK(env.exec_cmd("debug_mode on"));
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK_EQ(g_e2e_cheats, 0);
        CR_CHECK(!env.is_debug());
        CR_CHECK(!ps.entries.empty());
        if (!ps.entries.empty()) {
            CR_CHECK_EQ(ps.entries.back().kind, static_cast<int32_t>(D2RL::CoreExports::MessageKind::Error));
        }
    }

    // c) Default SettingsHost (debugMode = true) + no flags starts OFF and allows on/off toggling.
    {
        SettingsHost host(SettingsHostSources{});
        CR_CHECK(host.Install());

        DebugModeE2E env;
        env.setup("D2R.exe");
        ol_cr_session_boot_debug_policy();

        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK(ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!env.is_debug());

        CR_CHECK(env.exec_cmd("debug_mode on"));
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(0));
        CR_CHECK_EQ(g_e2e_cheats, 1);
        CR_CHECK(env.is_debug());

        std::memset(env.toggles, 3, sizeof(env.toggles));
        CR_CHECK(env.exec_cmd("debug_mode off"));
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK_EQ(g_e2e_cheats, 0);
        CR_CHECK(!env.is_debug());
        for (uint8_t byte : env.toggles) CR_CHECK_EQ(byte, static_cast<uint8_t>(0));
    }

    // d) Mod marker debug_marker_present = true beats CLI -debug_mode at boot and in NONAME_108.
    {
        SettingsHost host(SettingsHostSources{});
        CR_CHECK(host.Install());

        DebugModeE2E env;
        env.setup("D2R.exe -debug_mode");
        auto &ps = ol::cr::pluginsdk::get_state();
        ps.config.debug_marker_present = true;

        ol_cr_session_boot_debug_policy();
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK(!ol_cr_session_is_debug_mode_allowed());
        CR_CHECK(!env.is_debug());

        int task = 0;
        g_e2e_cheats = 1;
        env.debug_disabled = 0;
        env.noname_108(&task, nullptr);
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK_EQ(g_e2e_cheats, 0);

        ps.entries.clear();
        CR_CHECK(env.exec_cmd("debug_mode on"));
        CR_CHECK_EQ(env.debug_disabled, static_cast<uint8_t>(1));
        CR_CHECK_EQ(g_e2e_cheats, 0);
        CR_CHECK(!ps.entries.empty());
        if (!ps.entries.empty()) {
            CR_CHECK_EQ(ps.entries.back().kind, static_cast<int32_t>(D2RL::CoreExports::MessageKind::Error));
            CR_CHECK(ps.entries.back().text.find("disabled by the active mod") != std::string::npos);
        }
        ps.config.debug_marker_present = false;
    }
}

} // namespace

int main() {
    test_group_list();
    test_each_group_alone();
    test_kernel32_split();
    test_no_cross_group_collisions();
    test_register_all();
    test_required_binding_wrong_kind();
    test_entry_at_bounds();
    test_required_bindings();
    test_q7_required_bindings();
    test_game_contract_required();
    test_fault_bindings_required();
    test_originals_required();
    test_debug_mode_e2e_integration();

    std::printf("test_compose: %d checks, %d failed\n", cr_test::g_tests_run,
                cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
