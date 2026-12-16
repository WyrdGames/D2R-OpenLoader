/*
 * test_pluginsdk.cpp — Synthetic test vectors for Group 02 PluginSDK exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef _MSC_VER
#ifndef __cdecl
#define __cdecl
#endif
#ifndef __fastcall
#define __fastcall
#endif
#endif

#include "openloader/compat/d2rcore_charstats.hpp"
#include "combat_core.hpp"
#include "cr_harness.hpp"
#include "pluginsdk.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace CE = D2RL::CoreExports;
namespace RE = D2RL::Reimplementations;
namespace ps = ol::cr::pluginsdk;
namespace fs = std::filesystem;

extern "C" {
bool ol_compat_execute_console_command(const char* command) noexcept;
void ol_compat_set_dev_session_policy(uint8_t allow_debug_mode,
                                      uint8_t allow_console_exec) noexcept;
}

template <typename Fn>
static Fn get_export(ol::cr::ExportTable& t, uint32_t ord) {
    return reinterpret_cast<Fn>(
        ol_cr_export_table_find_by_ordinal(t.get(), ord));
}

static bool write_file(const fs::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    return f.good();
}

/* ================================================================== */
/*  Fake object helpers                                               */
/* ================================================================== */

static constexpr size_t FAKE_SZ = 256;
struct FakeObj { alignas(16) char data[FAKE_SZ] = {}; };

template <typename T>
static void set_at(FakeObj& obj, intptr_t off, T val) {
    std::memcpy(obj.data + off, &val, sizeof(T));
}

template <typename T>
static T get_at(FakeObj& obj, intptr_t off) {
    T val{};
    std::memcpy(&val, obj.data + off, sizeof(T));
    return val;
}

/* ================================================================== */
/*  Mock game functions                                               */
/* ================================================================== */

static FakeObj g_console_obj;
static void* mock_get_console() { return &g_console_obj; }

static int32_t g_cheat_flag = 0;
static int g_cheat_set_calls = 0;
static int32_t mock_get_cheats_enabled() { return g_cheat_flag; }
static void mock_set_cheats_enabled(int32_t v) { g_cheat_flag = v; ++g_cheat_set_calls; }

static bool g_mod_disabled_debug = false;
static bool mock_mod_disabled_debug() { return g_mod_disabled_debug; }
static bool g_policy_disabled_debug = false;
static bool mock_policy_disabled_debug() { return g_policy_disabled_debug; }

struct FakeItemTypeRecord {
    uint32_t code = 0;
    uint16_t ammo_type = 0;
    uint16_t launcher_type = 0;
};

static constexpr intptr_t OFF_ITR_CODE = offsetof(FakeItemTypeRecord, code);
static constexpr uint32_t kGrimCode = 0x6D697267; // "grim"
static constexpr uint32_t kBlankCode = 0x20202020;

static constexpr intptr_t OFF_ITR_AMMO = offsetof(FakeItemTypeRecord, ammo_type);
static constexpr intptr_t OFF_ITR_LAUNCHER = offsetof(FakeItemTypeRecord, launcher_type);

static std::vector<FakeItemTypeRecord> g_itrs;
static std::unordered_map<void*, int32_t> g_item_itr_map;

static int32_t mock_item_get_type_id(void* item) {
    auto it = g_item_itr_map.find(item);
    return it == g_item_itr_map.end() ? -1 : it->second;
}

static std::unordered_map<void*, intptr_t> g_item_types;

/* Nonzero results are not 1: the game's test returns an int. */
static int32_t mock_item_is_type(void* item, int32_t type) {
    auto it = g_item_types.find(item);
    if (it == g_item_types.end() || type < 0 || type >= 63) return 0;
    return (it->second & (intptr_t(1) << type)) != 0 ? 0x100 : 0;
}

static FakeObj g_monster_record;
static bool g_has_monster_record = false;
static uint8_t g_monster_edition = 0;
static int32_t g_monster_class = -1;

static void* mock_get_monstats_record(uint8_t edition, int32_t class_id) {
    g_monster_edition = edition;
    g_monster_class = class_id;
    return g_has_monster_record ? &g_monster_record : nullptr;
}

struct FakeMonumodRow {
    unsigned char head[20];
    int32_t value;
};

struct FakeDataTables {
    uint64_t row_count;
    const FakeMonumodRow* rows;
    FakeMonumodRow monumod[16];
    const FakeItemTypeRecord* type_rows;
    uint64_t type_count;
};

static FakeDataTables g_dt[4]; // indexed by version 1-3

static void* mock_get_data_tables(uint8_t ver) {
    if (ver < 1 || ver > 3) return nullptr;
    return &g_dt[ver];
}

static void* mock_get_item_record(uint8_t /*ver*/, int32_t /*id*/) {
    static FakeObj rec;
    return &rec;
}

static FakeObj g_item_record;
static std::unordered_map<int32_t, FakeObj*> g_item_records_by_class;
static void* mock_get_item_record_custom(uint8_t, int32_t class_id) {
    auto it = g_item_records_by_class.find(class_id);
    if (it != g_item_records_by_class.end()) return it->second;
    return &g_item_record;
}

static bool g_bind_rules_32 = false;
static bool mock_bind_rules_32() { return g_bind_rules_32; }

static uint32_t g_rng_value = 0;
static constexpr intptr_t OFF_UNIT_SEED = 48;

/* With a multiplier of 1 and a zero high word, the stepped seed is the value set here. */
template <typename F, typename U>
static void amplify_seeded(F fn, void* game, U& unit) {
    set_at<uint64_t>(unit, OFF_UNIT_SEED, g_rng_value);
    fn(game, &unit);
}

static int32_t mock_get_unit_stat(void* /*unit*/, uint32_t /*stat*/,
                                  uint32_t /*layer*/) {
    return 12;
}

static int g_wide_unit_stat_calls = 0;
static void* g_wide_unit_stat_unit = nullptr;
static uint32_t g_wide_unit_stat_id = 0;
static uint32_t g_wide_unit_stat_layer = 99;
static int32_t g_wide_unit_stat_ret = 25;
static int32_t mock_wide_read_unit_stat(void* unit, uint32_t stat_id,
                                        uint32_t layer) {
    ++g_wide_unit_stat_calls;
    g_wide_unit_stat_unit = unit;
    g_wide_unit_stat_id = stat_id;
    g_wide_unit_stat_layer = layer;
    return g_wide_unit_stat_ret;
}

static FakeObj g_skill_record;
static void* mock_get_skill_record(uint8_t /*ver*/, intptr_t /*id*/) {
    return &g_skill_record;
}

static int32_t g_eval_result = 0;
static intptr_t g_eval_param = 0;
static int32_t mock_eval_skill_param(uint8_t /*ver*/, void* /*unit*/,
                                     intptr_t param, intptr_t /*skill*/,
                                     int32_t /*level*/) {
    g_eval_param = param;
    return g_eval_result;
}

struct CurseCall {
    void* game; intptr_t mode; void* unit;
    int32_t L; int32_t R; void* cb;
};
static std::vector<CurseCall> g_curse_calls;
static void mock_apply_curse(void* game, intptr_t mode, void* unit,
                             int32_t L, int32_t R, void* cb) {
    g_curse_calls.push_back({game, mode, unit, L, R, cb});
}
static void mock_curse_apply_callback() {}

/* ── Field offsets used by tests ────────────────────────────────── */

static constexpr intptr_t OFF_UNIT_KIND         = 0;
static constexpr intptr_t OFF_UNIT_PATH         = 8;
static constexpr intptr_t OFF_UNIT_GAME_VER     = 16;
static constexpr intptr_t OFF_UNIT_CLASS_ID     = 20;
static constexpr intptr_t OFF_UNIT_PLAYER_CLASS = 24;
static constexpr intptr_t OFF_UNIT_CAST_ID      = 28;
static constexpr intptr_t OFF_UNIT_MONSTER_DATA = 32;
static constexpr intptr_t OFF_STATIC_PATH_ROOM  = 0;
static constexpr intptr_t OFF_DYNAMIC_PATH_ROOM = 8;
static constexpr intptr_t OFF_ROOM_DETAIL       = 0;
static constexpr intptr_t OFF_ROOM_DETAIL_LEVEL = 0;
static constexpr intptr_t OFF_LEVEL_ID          = 0;
static constexpr intptr_t OFF_IR_TWO_HANDED     = 0;
static constexpr intptr_t OFF_IR_ONE_OR_TWO     = 4;
static constexpr intptr_t OFF_MR_PRIMARY        = 0;
static constexpr intptr_t OFF_MR_SECONDARY      = 2;
static constexpr intptr_t OFF_GAME_CAST_CTR     = 0;
static constexpr intptr_t OFF_GAME_VERSION      = 4;
static constexpr intptr_t OFF_MONSTER_FLAGS      = 0;
static constexpr intptr_t OFF_SKILL_RADIUS      = 0;

static constexpr intptr_t OFF_SESSION_ACTIVE_GAME = 0;

static constexpr intptr_t CONST_PLAYER  = 0;
static constexpr intptr_t CONST_MONSTER = 1;
static constexpr intptr_t CONST_ITEM    = 2;
static constexpr intptr_t CONST_STATIC_KINDS = (1 << 2) | (1 << 4) | (1 << 5);
static constexpr intptr_t CONST_WEAPON_TYPE = 1;
static constexpr intptr_t CONST_CS_OFFHAND_TYPE_CONST = 2;
static constexpr intptr_t CONST_DW_SAME_TYPE = 3;
static constexpr intptr_t CONST_HAND_LOCS = 0xF;
static constexpr intptr_t CONST_RIGHT_HAND = 0;
static constexpr intptr_t CONST_RIGHT_HAND_ALT = 2;
static constexpr intptr_t CONST_CLASS_OT  = 10;
static constexpr intptr_t CONST_CLASS_CS  = 11;
static constexpr intptr_t CONST_CLASS_DW_ANY  = 12;
static constexpr intptr_t CONST_CLASS_DW_SAME = 13;

static void publish_charstats(uint32_t data_set, uint32_t code, uint8_t one_handed) {
    std::vector<ol::cr::charstats::TwoHanded> rows(CONST_CLASS_CS + 1);
    rows[CONST_CLASS_CS] = {code, one_handed};
    ol::cr::charstats::publish(data_set, std::move(rows));
}

/* ================================================================== */
/*  Binding setup                                                     */
/* ================================================================== */

static void setup_base_bindings(ol::cr::Bindings& b) {
    b.set_fn("game.fn.get_console",
             reinterpret_cast<void(*)(void)>(mock_get_console));
    b.set_fn("game.fn.get_cheats_enabled",
             reinterpret_cast<void(*)(void)>(mock_get_cheats_enabled));
    b.set_fn("game.fn.set_cheats_enabled",
             reinterpret_cast<void(*)(void)>(mock_set_cheats_enabled));
    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record));
    b.set_fn("game.fn.item_get_type_id",
             reinterpret_cast<void(*)(void)>(mock_item_get_type_id));
    b.set_fn("game.fn.item_is_type",
             reinterpret_cast<void(*)(void)>(mock_item_is_type));
    b.set_fn("game.fn.get_monstats_record",
             reinterpret_cast<void(*)(void)>(mock_get_monstats_record));
    b.set_fn("game.fn.get_data_tables",
             reinterpret_cast<void(*)(void)>(mock_get_data_tables));
    b.set_field("game.field.unit.seed", OFF_UNIT_SEED);
    b.set_const("game.const.seed_multiplier", 1);
    b.set_fn("game.fn.get_unit_stat",
             reinterpret_cast<void(*)(void)>(mock_get_unit_stat));
    b.set_fn("game.fn.get_skill_record",
             reinterpret_cast<void(*)(void)>(mock_get_skill_record));
    b.set_fn("game.fn.eval_skill_param",
             reinterpret_cast<void(*)(void)>(mock_eval_skill_param));
    b.set_fn("game.fn.apply_curse_in_radius",
             reinterpret_cast<void(*)(void)>(mock_apply_curse));
    b.set_fn("game.fn.curse_apply_callback",
             reinterpret_cast<void(*)(void)>(mock_curse_apply_callback));

    b.set_field("game.field.unit_kind",         OFF_UNIT_KIND);
    b.set_field("game.field.unit_path",         OFF_UNIT_PATH);
    b.set_field("game.field.unit_game_version", OFF_UNIT_GAME_VER);
    b.set_field("game.field.unit_class_id",     OFF_UNIT_CLASS_ID);
    b.set_field("game.field.unit_player_class", OFF_UNIT_PLAYER_CLASS);
    b.set_field("game.field.unit_cast_id",      OFF_UNIT_CAST_ID);
    b.set_field("game.field.unit_monster_data",  OFF_UNIT_MONSTER_DATA);
    b.set_field("game.field.static_path_room",  OFF_STATIC_PATH_ROOM);
    b.set_field("game.field.dynamic_path_room", OFF_DYNAMIC_PATH_ROOM);
    b.set_field("game.field.room_detail",       OFF_ROOM_DETAIL);
    b.set_field("game.field.room_detail_level", OFF_ROOM_DETAIL_LEVEL);
    b.set_field("game.field.level_id",          OFF_LEVEL_ID);
    b.set_field("game.field.item_record_two_handed",     OFF_IR_TWO_HANDED);
    b.set_field("game.field.item_record_one_or_two_handed", OFF_IR_ONE_OR_TWO);
    b.set_field("game.field.itemtype_record_code", OFF_ITR_CODE);
    b.set_field("game.field.tables.item_types.rows", offsetof(FakeDataTables, type_rows));
    b.set_field("game.field.tables.item_types.count", offsetof(FakeDataTables, type_count));
    b.set_field("game.field.monster_record_hand_itemtype_primary", OFF_MR_PRIMARY);
    b.set_field("game.field.monster_record_hand_itemtype_secondary", OFF_MR_SECONDARY);
    b.set_field("game.field.game_cast_group_counter", OFF_GAME_CAST_CTR);
    b.set_field("game.field.game_version",      OFF_GAME_VERSION);
    b.set_field("game.field.data_tables_monumod_row_count", offsetof(FakeDataTables, row_count));
    b.set_field("game.field.data_tables_monumod_rows", offsetof(FakeDataTables, rows));
    b.set_const("game.const.monumod_row_stride", sizeof(FakeMonumodRow));
    b.set_field("game.field.monumod_row_value", offsetof(FakeMonumodRow, value));
    b.set_field("game.field.client_session_active_game", OFF_SESSION_ACTIVE_GAME);
    b.set_field("game.field.monster_data_flags", OFF_MONSTER_FLAGS);
    b.set_field("game.field.skill_record_radius_param", OFF_SKILL_RADIUS);
    b.set_field("game.field.itemtype_record_ammo_type", OFF_ITR_AMMO);
    b.set_field("game.field.itemtype_record_launcher_type", OFF_ITR_LAUNCHER);

    b.set_const("game.const.unit_kind_player",  CONST_PLAYER);
    b.set_const("game.const.unit_kind_monster", CONST_MONSTER);
    b.set_const("game.const.unit_kind_item",    CONST_ITEM);
    b.set_const("game.const.unit_kinds_static_path", CONST_STATIC_KINDS);
    b.set_const("game.const.itemtype_weapon",   CONST_WEAPON_TYPE);
    b.set_const("game.const.itemtype_charstats_offhand", CONST_CS_OFFHAND_TYPE_CONST);
    b.set_const("game.const.itemtype_dual_wield_same", CONST_DW_SAME_TYPE);
    b.set_const("game.const.body_locations_hands", CONST_HAND_LOCS);
    b.set_const("game.const.body_loc_right_hand", CONST_RIGHT_HAND);
    b.set_const("game.const.body_loc_right_hand_alt", CONST_RIGHT_HAND_ALT);
    b.set_const("game.const.item_type_row_stride", sizeof(FakeItemTypeRecord));
    b.set_const("game.const.class_one_or_two_hand", CONST_CLASS_OT);
    b.set_const("game.const.class_charstats_offhand", CONST_CLASS_CS);
    b.set_const("game.const.class_dual_wield_any", CONST_CLASS_DW_ANY);
    b.set_const("game.const.class_dual_wield_same_type", CONST_CLASS_DW_SAME);
    b.set_const("game.const.stat_level", 1);
    b.set_const("game.const.skill_amplify_damage", 1);
    b.set_const("game.const.monumod_row_amplify_chance", 0);
    b.set_const("game.const.monumod_row_amplify_chance_alt", 1);
    b.set_const("game.const.monster_flags_no_amplify", 1);
    b.set_const("game.const.monster_flag_alt_chance", 2);
    b.set_const("game.const.curse_apply_mode", 42);
}

/* ================================================================== */
/*  Test helpers                                                      */
/* ================================================================== */

static fs::path g_tmp;

static fs::path make_tmp_dir(const char* name) {
    fs::path d = g_tmp / name;
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

static void clean_dir(const fs::path& d) {
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
}

static CE::CommandResult __fastcall
simple_callback(void* /*client*/, const CE::CommandContext* /*cmd*/,
                void* /*ud*/) {
    return CE::CommandResult::Handled;
}

static CE::CommandResult __fastcall
invalid_args_callback(void*, const CE::CommandContext*, void*) {
    return CE::CommandResult::InvalidArguments;
}

static CE::CommandResult __fastcall
throwing_callback(void*, const CE::CommandContext*, void*) {
    throw std::runtime_error("boom");
}

struct SavedCmdCtx {
    bool valid = false;
    uint32_t structSize = 0;
    uint32_t inputLength = 0;
    uint32_t nameLength = 0;
    uint32_t argsLength = 0;
    std::string input;
    std::string name;
    std::string args;
};

static SavedCmdCtx g_saved_cmd;
static CE::CommandResult __fastcall
recording_callback(void*, const CE::CommandContext* ctx, void*) {
    if (ctx) {
        g_saved_cmd.valid = true;
        g_saved_cmd.structSize = ctx->structSize;
        g_saved_cmd.inputLength = ctx->inputLength;
        g_saved_cmd.nameLength = ctx->nameLength;
        g_saved_cmd.argsLength = ctx->argsLength;
        g_saved_cmd.input = ctx->input ? ctx->input : "";
        g_saved_cmd.name = ctx->name ? ctx->name : "";
        g_saved_cmd.args = ctx->args ? ctx->args : "";
    }
    return CE::CommandResult::Handled;
}

struct SavedCVarCtx {
    bool valid = false;
    std::string input;
    std::string name;
    std::string args;
    std::string currentValue;
    std::string value;
};

static SavedCVarCtx g_saved_cvar;
static CE::CommandResult g_cvar_cb_result = CE::CommandResult::Handled;
static CE::CommandResult __fastcall
cvar_recording_callback(const CE::CVarContext* ctx, const char* value,
                        void*) {
    if (ctx) {
        g_saved_cvar.valid = true;
        g_saved_cvar.input = ctx->input ? ctx->input : "";
        g_saved_cvar.name = ctx->name ? ctx->name : "";
        g_saved_cvar.args = ctx->args ? ctx->args : "";
        g_saved_cvar.currentValue = ctx->currentValue ? ctx->currentValue : "";
        g_saved_cvar.value = value ? value : "";
    }
    return g_cvar_cb_result;
}

/* ================================================================== */
/*  Test cases                                                        */
/* ================================================================== */

static void test_version(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::VersionFn>(t, 1);
    CR_CHECK(fn != nullptr);
    const char* v1 = fn();
    const char* v2 = fn();
    CR_CHECK(v1 == v2);
    CR_CHECK(std::strcmp(v1, "1.3.1-beta") == 0);
}

static void test_has_active_mod(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::HasActiveModFn>(t, 2);
    auto& st = ps::get_state();

    st.config.has_active_mod = false;
    CR_CHECK(!fn());

    st.config.has_active_mod = true;
    st.config.active_mod_name = L"testmod";
    CR_CHECK(fn());
}

static void test_is_debug(ol::cr::ExportTable& t, ol::cr::Bindings& b) {
    auto fn = get_export<CE::IsDebugModeEnabledFn>(t, 3);
    auto& st = ps::get_state();
    int32_t debug_flag = 0;
    b.set_var("game.var.debug_disabled", &debug_flag);

    st.config.debug_marker_present = false;
    debug_flag = 0;
    CR_CHECK(fn() == true);

    debug_flag = 1;
    CR_CHECK(fn() == false);

    debug_flag = 0x100;
    CR_CHECK(fn() == true);

    debug_flag = 0x101;
    CR_CHECK(fn() == false);

    st.config.debug_marker_present = true;
    debug_flag = 0;
    CR_CHECK(fn() == false);

    ol::cr::Bindings b2;
    setup_base_bindings(b2);
    ol::cr::ExportTable t2;
    ol_cr_register_pluginsdk(t2.get(), b2.get());
    auto fn2 = get_export<CE::IsDebugModeEnabledFn>(t2, 3);
    CR_CHECK(fn2() == false);

    ol_cr_register_pluginsdk(t.get(), b.get());
}

static void test_register_command(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::RegisterCommandFn>(t, 4);
    auto& st = ps::get_state();

    CR_CHECK(!fn(nullptr));

    CE::CommandRegistration r{};
    r.structSize = 39;
    r.name = "foo";
    r.callback = simple_callback;
    CR_CHECK(!fn(&r));

    r.structSize = 40;
    r.name = "Hello";
    r.callback = recording_callback;
    CR_CHECK(fn(&r));

    CR_CHECK(!fn(&r));

    std::string long64(64, 'a');
    CE::CommandRegistration r5{};
    r5.structSize = 40;
    r5.name = long64.c_str();
    r5.callback = simple_callback;
    CR_CHECK(fn(&r5));

    std::string long65(65, 'a');
    CE::CommandRegistration r6{};
    r6.structSize = 40;
    r6.name = long65.c_str();
    r6.callback = simple_callback;
    CR_CHECK(!fn(&r6));

    CE::CommandRegistration r7{};
    r7.structSize = 40;
    r7.name = "a b";
    r7.callback = simple_callback;
    CR_CHECK(!fn(&r7));

    CE::CommandRegistration r8{};
    r8.structSize = 72;
    r8.name = "aliased";
    r8.callback = simple_callback;
    r8.aliases = "x, y";
    CR_CHECK(fn(&r8));

    CE::CommandRegistration r9{};
    r9.structSize = 72;
    r9.name = "selfref";
    r9.callback = simple_callback;
    r9.aliases = "selfref";
    CR_CHECK(!fn(&r9));

    CE::CommandRegistration r10{};
    r10.structSize = 72;
    r10.name = "scopetest";
    r10.callback = simple_callback;
    r10.scope = static_cast<CE::CommandScope>(7);
    r10.access = static_cast<CE::CommandAccess>(9);
    CR_CHECK(fn(&r10));
    auto* cmd = st.find_command("scopetest");
    CR_CHECK(cmd != nullptr);
    CR_CHECK(cmd->scope == CE::CommandScope::LocalOnly);
    CR_CHECK(cmd->access == CE::CommandAccess::Any);
}

static void test_dispatch(ol::cr::ExportTable& t) {
    auto& st = ps::get_state();

    g_saved_cmd = {};
    st.dispatch("  Hello  a b  ", nullptr, nullptr);
    CR_CHECK(g_saved_cmd.valid);
    if (g_saved_cmd.valid) {
        CR_CHECK_EQ(g_saved_cmd.structSize, 48u);
        CR_CHECK(g_saved_cmd.input == "Hello  a b");
        CR_CHECK_EQ(g_saved_cmd.inputLength, 10u);
        CR_CHECK(g_saved_cmd.name == "Hello");
        CR_CHECK_EQ(g_saved_cmd.nameLength, 5u);
        CR_CHECK(g_saved_cmd.args == "a b");
        CR_CHECK_EQ(g_saved_cmd.argsLength, 3u);
    }

    auto fn_reg = get_export<CE::RegisterCommandFn>(t, 4);
    CE::CommandRegistration ia{};
    ia.structSize = 40;
    ia.name = "badargs";
    ia.callback = invalid_args_callback;
    fn_reg(&ia);

    st.entries.clear();
    st.dispatch("badargs", nullptr, nullptr);
    bool found_ia = false;
    for (auto& e : st.entries) {
        if (e.text == "Invalid arguments for badargs"
            && e.kind == static_cast<int32_t>(CE::MessageKind::Error))
            found_ia = true;
    }
    CR_CHECK(found_ia);

    CE::CommandRegistration th{};
    th.structSize = 40;
    th.name = "throwcmd";
    th.callback = throwing_callback;
    fn_reg(&th);

    st.entries.clear();
    st.dispatch("throwcmd", nullptr, nullptr);
    bool found_throw = false;
    for (auto& e : st.entries) {
        if (e.text.find("misbehaved") != std::string::npos)
            found_throw = true;
    }
    CR_CHECK(found_throw);
}

static void test_register_cvar(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::RegisterCVarFn>(t, 5);
    auto& st = ps::get_state();

    CE::CVarRegistration c{};
    c.structSize = 55;
    c.type = CE::CVarType::Bool;
    c.name = "test";
    c.defaultValue = "true";
    CR_CHECK(!fn(&c));

    c.structSize = 56;
    c.type = CE::CVarType::Bool;
    c.name = "boolcvar";
    c.defaultValue = "true";
    CR_CHECK(fn(&c));

    c.name = "boolcvar2";
    c.defaultValue = "True";
    CR_CHECK(!fn(&c));

    c.type = CE::CVarType::Int;
    c.name = "intcvar";
    c.defaultValue = " 42 ";
    CR_CHECK(fn(&c));

    c.name = "intcvar2";
    c.defaultValue = "4x";
    CR_CHECK(!fn(&c));

    c.name = "intcvar3";
    c.defaultValue = "9999999999";
    CR_CHECK(!fn(&c));

    c.type = CE::CVarType::Float;
    c.name = "floatcvar";
    c.defaultValue = "1.5";
    CR_CHECK(fn(&c));

    c.type = static_cast<CE::CVarType>(4);
    c.name = "badtype";
    c.defaultValue = "x";
    CR_CHECK(!fn(&c));

    c.type = CE::CVarType::String;
    c.name = "hello";
    c.defaultValue = "";
    CR_CHECK(!fn(&c));

    c.type = CE::CVarType::Int;
    c.name = "replaceme";
    c.defaultValue = "1";
    c.changedCallback = nullptr;
    CR_CHECK(fn(&c));
    auto* cv = st.find_cvar("replaceme");
    CR_CHECK(cv && cv->currentValue == "1");
    c.defaultValue = "2";
    CR_CHECK(fn(&c));
    cv = st.find_cvar("replaceme");
    CR_CHECK(cv && cv->currentValue == "2");

    st.core_cvar_names.insert("corecvar");
    c.name = "corecvar";
    c.defaultValue = "1";
    CR_CHECK(!fn(&c));
    st.core_cvar_names.erase("corecvar");
}

static void test_cvar_change(ol::cr::ExportTable&) {
    auto& st = ps::get_state();

    st.cvars.clear();
    st.cvar_index.clear();

    ps::RegisteredCVar rcv;
    rcv.name = "speed";
    rcv.type = CE::CVarType::Int;
    rcv.defaultValue = "1";
    rcv.currentValue = "1";
    rcv.changedCallback = cvar_recording_callback;
    rcv.userData = nullptr;
    st.cvars.push_back(rcv);
    st.cvar_index["speed"] = 0;

    g_saved_cvar = {};
    g_cvar_cb_result = CE::CommandResult::Handled;

    st.entries.clear();
    st.dispatch("speed 5", nullptr, nullptr);
    CR_CHECK(g_saved_cvar.valid);
    if (g_saved_cvar.valid) {
        CR_CHECK(g_saved_cvar.input == "speed 5");
        CR_CHECK(g_saved_cvar.name == "speed");
        CR_CHECK(g_saved_cvar.args == "5");
        CR_CHECK(g_saved_cvar.currentValue == "1");
        CR_CHECK(g_saved_cvar.value == "5");
    }
    auto* cv = st.find_cvar("speed");
    CR_CHECK(cv && cv->currentValue == "5");

    g_cvar_cb_result = CE::CommandResult::Failed;
    st.dispatch("speed 10", nullptr, nullptr);
    cv = st.find_cvar("speed");
    CR_CHECK(cv && cv->currentValue == "5");

    st.entries.clear();
    st.dispatch("speed abc", nullptr, nullptr);
    bool found = false;
    for (auto& e : st.entries) {
        if (e.text == "Invalid value for speed") found = true;
    }
    CR_CHECK(found);
}

static void test_write_console(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::WriteConsoleMessageFn>(t, 6);
    auto& st = ps::get_state();

    st.entries.clear();
    fn("a\nb", CE::MessageKind::Output);
    CR_CHECK_EQ(st.entries.size(), size_t(2));
    if (st.entries.size() == 2) {
        CR_CHECK(st.entries[0].text == "a");
        CR_CHECK(st.entries[1].text == "b");
    }

    st.entries.clear();
    fn("", CE::MessageKind::Output);
    CR_CHECK_EQ(st.entries.size(), size_t(0));

    st.entries.clear();
    fn("x", static_cast<CE::MessageKind>(9));
    CR_CHECK_EQ(st.entries.size(), size_t(1));
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries[0].kind,
                     static_cast<int32_t>(CE::MessageKind::Output));
    }
}

static void test_mod_build_version(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::GetModBuildVersionFn>(t, 7);
    auto& st = ps::get_state();

    st.config.has_active_mod = false;
    CR_CHECK_EQ(fn(), 0u);

    st.config.has_active_mod = true;
    st.config.mod_build_version = 12345;
    CR_CHECK_EQ(fn(), 12345u);
}

static void test_init_mod_integration(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::InitModIntegrationFn>(t, 8);
    auto& st = ps::get_state();

    char buf[256] = {};
    st.config.has_active_mod = false;
    CR_CHECK(!fn(nullptr, buf, sizeof(buf)));
    CR_CHECK(std::string(buf) == "No active mod is loaded.");

    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"..", buf, sizeof(buf)));
    CR_CHECK(std::string(buf) == "The mod name cannot be . or ...");

    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"a:b", buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("not valid") != std::string::npos);

    fs::path mods = make_tmp_dir("v84_mods");
    clean_dir(mods);
    st.config.mods_root = mods;

    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(fn(L"m1", buf, sizeof(buf)));
    CR_CHECK(buf[0] == '\0');

    std::error_code ec;
    CR_CHECK(fs::exists(mods / "m1" / "m1.mpq" / "modinfo.json", ec));
    std::ifstream mif(mods / "m1" / "m1.mpq" / "modinfo.json");
    std::string mi_content((std::istreambuf_iterator<char>(mif)),
                            std::istreambuf_iterator<char>());
    CR_CHECK(mi_content.find("\"name\": \"m1\"") != std::string::npos);
    CR_CHECK(mi_content.find("\"savepath\": \"m1/\"") != std::string::npos);

    CR_CHECK(fs::is_directory(mods / "m1" / "d2rloader" / "config", ec));
    CR_CHECK(fs::is_directory(mods / "m1" / "d2rloader" / "logs", ec));
    CR_CHECK(fs::is_directory(mods / "m1" / "d2rloader" / "plugins", ec));
    CR_CHECK(fs::is_directory(mods / "m1" / "d2rloader" / "patches", ec));

    CR_CHECK(fs::exists(mods / "m1" / "d2rloader" / "metadata.json", ec));
    std::ifstream metaf(mods / "m1" / "d2rloader" / "metadata.json");
    std::string meta_content((std::istreambuf_iterator<char>(metaf)),
                              std::istreambuf_iterator<char>());
    CR_CHECK(meta_content.find("\"schemaVersion\": 1") != std::string::npos);
    CR_CHECK(meta_content.find("\"version\": \"1.3.1-beta\"") != std::string::npos);

    fs::path file_as_mod = mods / "filem";
    { std::ofstream f(file_as_mod); f << "x"; }
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"filem", buf, sizeof(buf)));
    CR_CHECK(std::string(buf) == "A non-folder item already exists with that mod name.");

    char small[8] = {};
    st.config.has_active_mod = false;
    fn(nullptr, small, sizeof(small));
    CR_CHECK(std::strlen(small) == 7);
    CR_CHECK(small[7] == '\0');

    write_file(mods / "m1" / "d2rloader" / "README.txt", "custom");
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(fn(L"m1", buf, sizeof(buf)));
    std::ifstream rf(mods / "m1" / "d2rloader" / "README.txt");
    std::string rc((std::istreambuf_iterator<char>(rf)),
                    std::istreambuf_iterator<char>());
    CR_CHECK(rc == "custom");

    write_file(mods / "m1" / "d2rloader" / "metadata.json",
                        "{\"schemaVersion\": 2}");
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"m1", buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("schemaVersion 2") != std::string::npos);

    write_file(mods / "m1" / "d2rloader" / "metadata.json", "{}");
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"m1", buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("missing schemaVersion") != std::string::npos);

    write_file(mods / "m1" / "d2rloader" / "metadata.json",
                        "{\"schemaVersion\": 1}");
}

static void test_update_mod_integration(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::UpdateModIntegrationFn>(t, 9);
    auto& st = ps::get_state();

    fs::path mods = make_tmp_dir("v9_mods");
    clean_dir(mods);
    st.config.mods_root = mods;

    auto init_fn = get_export<CE::InitModIntegrationFn>(t, 8);
    char buf[256] = {};
    init_fn(L"u1", buf, sizeof(buf));

    std::error_code ec2;
    fs::remove_all(mods / "u1" / "d2rloader", ec2);
    fs::create_directories(mods / "u1");
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"u1", buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("Run d2rl init first") != std::string::npos);

    std::memset(buf, 0, sizeof(buf));
    init_fn(L"u1", buf, sizeof(buf));

    std::error_code ec;
    fs::remove(mods / "u1" / "d2rloader" / "logs", ec);
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(fn(L"u1", buf, sizeof(buf)));
    CR_CHECK(fs::is_directory(mods / "u1" / "d2rloader" / "logs", ec));
}

static void test_compile_mod_bins(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::CompileModBinsFn>(t, 11);
    auto& st = ps::get_state();

    fs::path mods = make_tmp_dir("v11_mods");
    clean_dir(mods);
    st.config.mods_root = mods;

    fs::create_directories(mods / "packed");
    { std::ofstream f(mods / "packed" / "packed.mpq"); f << "data"; }
    CE::BinCompileResult result{};
    char buf[256] = {};
    CR_CHECK(!fn(L"packed", &result, buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("packed MPQ") != std::string::npos);
    CR_CHECK(result.written == 0 && result.skipped == 0
             && result.failed == 0 && result.ran == 0);

    fs::create_directories(mods / "folder1" / "folder1.mpq");
    write_file(mods / "folder1" / "folder1.mpq" / "modinfo.json",
               "{\"name\":\"folder1\"}");
    st.bin_compiling.store(true);
    std::memset(&result, 0, sizeof(result));
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(L"folder1", &result, buf, sizeof(buf)));
    CR_CHECK(result.alreadyRunning == 1);
    CR_CHECK(std::string(buf) == "BIN compilation is already running.");
    st.bin_compiling.store(false);

    st.config.has_active_mod = false;
    std::memset(&result, 0, sizeof(result));
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(nullptr, &result, buf, sizeof(buf)));
    CR_CHECK(result.noTargetMod == 1);
    CR_CHECK(std::string(buf).find("target mod folder") != std::string::npos);
}

static void test_pack_mod_mpq(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::PackModMpqFn>(t, 12);
    auto& st = ps::get_state();

    fs::path mods = make_tmp_dir("v12_mods");
    clean_dir(mods);
    st.config.mods_root = mods;

    fs::create_directories(mods / "pk1" / "pk1.mpq");
    write_file(mods / "pk1" / "pk1.mpq" / "modinfo.json",
                        "{\"name\":\"pk1\"}");
    write_file(mods / "pk1" / "pk1.mpq" / "file1.bin",
                        "hello");
    write_file(mods / "pk1" / "pk1.mpq" / "file2.dat",
                        "world");

    CE::PackMpqRequest req{};
    req.modName = L"pk1";
    req.flags = 0;
    CE::PackMpqResult res{};
    char errbuf[256] = {};
    req.error = {errbuf, sizeof(errbuf)};
    wchar_t outbuf[256] = {};
    req.outputPath = {outbuf, 256};

    CR_CHECK(fn(&req, &res));
    CR_CHECK(res.fileCount >= 2);
    CR_CHECK(res.listfile == 1);
    std::error_code ec;
    CR_CHECK(fs::exists(mods / "pk1" / "pk1.packed.mpq", ec));

    clean_dir(mods / "pk2");
    fs::create_directories(mods / "pk2" / "pk2.mpq");
    write_file(mods / "pk2" / "pk2.mpq" / "modinfo.json",
                        "{\"name\":\"pk2\"}");
    fs::create_directories(mods / "pk2" / "pk2.mpq" / "data" / "global" / "excel");
    write_file(mods / "pk2" / "pk2.mpq" / "data" / "global" / "excel" / "a.txt",
                        "txt");
    write_file(mods / "pk2" / "pk2.mpq" / "other.bin", "x");

    req.modName = L"pk2";
    req.flags = 0;
    std::memset(&res, 0, sizeof(res));
    CR_CHECK(fn(&req, &res));
    CR_CHECK(res.skippedExcelTxt == 1);
    CR_CHECK(res.fileCount >= 1);

    req.flags = CE::PackMpqIncludeExcelTxt;
    std::memset(&res, 0, sizeof(res));
    CR_CHECK(fn(&req, &res));
    CR_CHECK(res.skippedExcelTxt == 0);
    CR_CHECK(res.fileCount >= 2);

    req.modName = L"pk1";
    req.flags = CE::PackMpqNoListfile;
    std::memset(&res, 0, sizeof(res));
    CR_CHECK(fn(&req, &res));
    CR_CHECK(res.listfile == 0);

    fs::create_directory(mods / "pk1" / "pk1.packed.mpq.dir");
    fs::rename(mods / "pk1" / "pk1.packed.mpq",
               mods / "pk1" / "pk1.packed.mpq.old", ec);
    fs::rename(mods / "pk1" / "pk1.packed.mpq.dir",
               mods / "pk1" / "pk1.packed.mpq", ec);
    std::memset(errbuf, 0, sizeof(errbuf));
    req.flags = 0;
    CR_CHECK(!fn(&req, &res));
    CR_CHECK(std::string(errbuf).find("not a regular file") != std::string::npos);
    fs::remove(mods / "pk1" / "pk1.packed.mpq", ec);
    if (fs::exists(mods / "pk1" / "pk1.packed.mpq.old", ec))
        fs::rename(mods / "pk1" / "pk1.packed.mpq.old",
                   mods / "pk1" / "pk1.packed.mpq", ec);

    req.modName = L"pk1";
    req.flags = 0;
    wchar_t small_out[4] = {};
    req.outputPath = {small_out, 4};
    std::memset(&res, 0, sizeof(res));
    fn(&req, &res);
    CR_CHECK(small_out[3] == L'\0');
    size_t wlen = 0;
    while (wlen < 3 && small_out[wlen]) ++wlen;
    CR_CHECK(wlen == 3);
}

static void test_is_in_game(ol::cr::ExportTable& t, ol::cr::Bindings& b) {
    auto fn = get_export<CE::IsInGameFn>(t, 13);

    CR_CHECK(!fn());

    FakeObj session{};
    set_at<void*>(session, OFF_SESSION_ACTIVE_GAME, nullptr);
    b.set_var("game.var.client_session", &session);
    CR_CHECK(!fn());

    FakeObj game{};
    set_at<void*>(session, OFF_SESSION_ACTIVE_GAME, &game);
    CR_CHECK(fn());

    b.set_var("game.var.client_session", nullptr);
}

static void test_execute_console(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::ExecuteConsoleCommandFn>(t, 14);
    auto& st = ps::get_state();

    st.ui_thread_set = true;
    st.ui_thread = std::thread::id();
    CR_CHECK(!fn("hello"));

    st.ui_thread = std::this_thread::get_id();

    std::string long_cmd(513, 'a');
    CR_CHECK(!fn(long_cmd.c_str()));

    CR_CHECK(!fn("   "));

    g_cheat_flag = 0;
    g_saved_cmd = {};
    CR_CHECK(fn("hello"));
    CR_CHECK(g_saved_cmd.valid);
    CR_CHECK(g_cheat_flag == 0);

    CE::CommandRegistration fail_reg{};
    fail_reg.structSize = 40;
    fail_reg.name = "failcmd";
    fail_reg.callback = [](void*, const CE::CommandContext*, void*)
        -> CE::CommandResult { return CE::CommandResult::Failed; };
    auto reg_fn = get_export<CE::RegisterCommandFn>(t, 4);
    reg_fn(&fail_reg);

    g_cheat_flag = 0;
    CR_CHECK(fn("failcmd"));
    CR_CHECK(g_cheat_flag == 0);
}

static void test_debug_mode_command(ol::cr::ExportTable& t,
                                    ol::cr::Bindings& b) {
    auto exec_fn = get_export<CE::ExecuteConsoleCommandFn>(t, 14);
    auto is_debug_fn = get_export<CE::IsDebugModeEnabledFn>(t, 3);
    auto& st = ps::get_state();

    void* saved_debug_disabled = ol_cr_bindings_get_var(b.get(), "game.var.debug_disabled");
    uint8_t debug_disabled = 0;
    uint8_t toggles[20]{};
    b.set_var("game.var.debug_disabled", &debug_disabled);
    for (int i = 0; i < 20; ++i) {
        char name[48];
        std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
        b.set_var(name, &toggles[i]);
    }
    g_mod_disabled_debug = false;
    b.set_fn("core.debug.mod_disabled_debug",
             reinterpret_cast<void(*)(void)>(mock_mod_disabled_debug));
    g_policy_disabled_debug = false;
    b.set_fn("core.debug.policy_disabled_debug",
             reinterpret_cast<void(*)(void)>(mock_policy_disabled_debug));

    st.config.debug_marker_present = false;
    st.ui_thread = std::this_thread::get_id();
    st.ui_thread_set = true;

    g_cheat_flag = 1;
    g_cheat_set_calls = 0;
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode status"));
    CR_CHECK_EQ(g_cheat_set_calls, 0);
    CR_CHECK_EQ(g_cheat_flag, 1);
    CR_CHECK(is_debug_fn() == true);
    CR_CHECK_EQ(st.entries.size(), size_t(2));
    if (st.entries.size() == 2) {
        CR_CHECK_EQ(st.entries[0].kind, static_cast<int32_t>(CE::MessageKind::Input));
        CR_CHECK(st.entries[0].text == "debug_mode status");
        CR_CHECK_EQ(st.entries[1].kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries[1].text == "Debug mode is enabled.");
    }

    for (int i = 0; i < 20; ++i) toggles[i] = static_cast<uint8_t>(i + 1);
    g_cheat_flag = 1;
    g_cheat_set_calls = 0;
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode off"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    for (int i = 0; i < 20; ++i) CR_CHECK_EQ(toggles[i], uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK_EQ(g_cheat_set_calls, 1);
    CR_CHECK(is_debug_fn() == false);
    CR_CHECK_EQ(st.entries.size(), size_t(2));
    if (st.entries.size() == 2) {
        CR_CHECK_EQ(st.entries[1].kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries[1].text == "Debug mode disabled.");
    }

    g_cheat_set_calls = 0;
    st.entries.clear();
    CR_CHECK(exec_fn("  DEBUG_MODE  status  "));
    CR_CHECK_EQ(g_cheat_set_calls, 0);
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK_EQ(st.entries.size(), size_t(2));
    if (st.entries.size() == 2) {
        CR_CHECK_EQ(st.entries[1].kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries[1].text == "Debug mode is disabled (run 'debug_mode on' to enable).");
    }

    for (int i = 0; i < 20; ++i) toggles[i] = static_cast<uint8_t>(0x40 + i);
    g_cheat_flag = 0;
    g_cheat_set_calls = 0;
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 1);
    CR_CHECK_EQ(g_cheat_set_calls, 1);
    for (int i = 0; i < 20; ++i) CR_CHECK_EQ(toggles[i], static_cast<uint8_t>(0x40 + i));
    CR_CHECK(is_debug_fn() == true);
    CR_CHECK_EQ(st.entries.size(), size_t(2));
    if (st.entries.size() == 2) {
        CR_CHECK_EQ(st.entries[1].kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries[1].text == "Debug mode enabled.");
    }

    CR_CHECK(exec_fn("debug_mode"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(g_cheat_flag, 0);
    for (int i = 0; i < 20; ++i) CR_CHECK_EQ(toggles[i], uint8_t(0));
    CR_CHECK(is_debug_fn() == false);

    CR_CHECK(exec_fn("debug_mode"));
    CR_CHECK_EQ(debug_disabled, uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 1);
    CR_CHECK(is_debug_fn() == true);

    CR_CHECK(exec_fn("debug_mode 0"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(is_debug_fn() == false);

    CR_CHECK(exec_fn("debug_mode 1"));
    CR_CHECK_EQ(debug_disabled, uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 1);
    CR_CHECK(is_debug_fn() == true);

    CR_CHECK(exec_fn("debug_mode false"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(is_debug_fn() == false);

    CR_CHECK(exec_fn("debug_mode true"));
    CR_CHECK_EQ(debug_disabled, uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 1);
    CR_CHECK(is_debug_fn() == true);

    toggles[3] = 7;
    for (const char* bad : {"debug_mode bogus", "debug_mode on extra"}) {
        g_cheat_set_calls = 0;
        st.entries.clear();
        CR_CHECK(exec_fn(bad));
        CR_CHECK_EQ(debug_disabled, uint8_t(0));
        CR_CHECK_EQ(g_cheat_flag, 1);
        CR_CHECK_EQ(g_cheat_set_calls, 0);
        CR_CHECK_EQ(toggles[3], uint8_t(7));
        CR_CHECK(is_debug_fn() == true);
        CR_CHECK(!st.entries.empty());
        if (!st.entries.empty()) {
            CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
            CR_CHECK(st.entries.back().text.find("Usage: debug_mode") != std::string::npos);
        }
    }

    debug_disabled = 0;
    toggles[0] = 5;
    g_cheat_flag = 1;
    g_mod_disabled_debug = true;
    CR_CHECK(is_debug_fn() == false);
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(toggles[0], uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(is_debug_fn() == false);
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text.find("disabled by the active mod") != std::string::npos);
    }
    g_mod_disabled_debug = false;

    debug_disabled = 0;
    toggles[1] = 9;
    g_cheat_flag = 1;
    st.config.debug_marker_present = true;
    CR_CHECK(is_debug_fn() == false);
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(toggles[1], uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(is_debug_fn() == false);
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text.find("disabled by the active mod") != std::string::npos);
    }
    st.config.debug_marker_present = false;

    debug_disabled = 0;
    toggles[2] = 11;
    g_cheat_flag = 1;
    g_policy_disabled_debug = true;
    CR_CHECK(is_debug_fn() == false);
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode status"));
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries.back().text ==
                 "Debug mode is disabled (feature disabled by launch configuration or policy).");
    }
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(toggles[2], uint8_t(0));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(is_debug_fn() == false);
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text ==
                 "Debug mode cannot be enabled: disabled by launch configuration or policy.");
    }
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text ==
                 "Debug mode cannot be enabled: disabled by launch configuration or policy.");
    }
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode off"));
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Output));
        CR_CHECK(st.entries.back().text == "Debug mode disabled.");
    }

    g_mod_disabled_debug = true;
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text.find("disabled by the active mod") != std::string::npos);
    }
    g_mod_disabled_debug = false;
    g_policy_disabled_debug = false;

    b.set_fn("core.debug.mod_disabled_debug", nullptr);
    b.set_fn("core.debug.policy_disabled_debug", nullptr);

    debug_disabled = 0;
    g_cheat_flag = 1;
    ol_cr_debug_mode_set_feature_allowed(false);
    CR_CHECK(is_debug_fn() == false);
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text ==
                 "Debug mode cannot be enabled: disabled by launch configuration or policy.");
    }
    ol_cr_debug_mode_set_feature_allowed(true);

    debug_disabled = 0;
    g_cheat_flag = 1;
    st.config.debug_marker_present = true;
    CR_CHECK(ol_cr_debug_mode_is_mod_disabled());
    CR_CHECK(is_debug_fn() == false);
    st.config.debug_marker_present = false;
    CR_CHECK(!ol_cr_debug_mode_is_mod_disabled());

    ol_cr_debug_mode_set_mod_disabled(true);
    CR_CHECK(is_debug_fn() == false);
    st.entries.clear();
    CR_CHECK(exec_fn("debug_mode on"));
    CR_CHECK_EQ(debug_disabled, uint8_t(1));
    CR_CHECK_EQ(g_cheat_flag, 0);
    CR_CHECK(!st.entries.empty());
    if (!st.entries.empty()) {
        CR_CHECK_EQ(st.entries.back().kind, static_cast<int32_t>(CE::MessageKind::Error));
        CR_CHECK(st.entries.back().text.find("disabled by the active mod") != std::string::npos);
    }
    ol_cr_debug_mode_set_mod_disabled(false);

    b.set_var("game.var.debug_disabled", saved_debug_disabled);
    for (int i = 0; i < 20; ++i) {
        char name[48];
        std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
        b.set_var(name, nullptr);
    }
}

static void test_dev_session_policy(ol::cr::ExportTable& t,
                                    ol::cr::Bindings& b,
                                    int32_t& debug_flag) {
    auto is_debug = get_export<CE::IsDebugModeEnabledFn>(t, 3);
    auto exec_cmd = get_export<CE::ExecuteConsoleCommandFn>(t, 14);
    auto& st = ps::get_state();

    debug_flag = 0;
    b.set_var("game.var.debug_disabled", &debug_flag);
    st.config.debug_marker_present = false;
    st.ui_thread_set = true;
    st.ui_thread = std::this_thread::get_id();

    ol_compat_set_dev_session_policy(1, 1);
    CR_CHECK(is_debug() == true);
    g_cheat_flag = 0;
    g_saved_cmd = {};
    CR_CHECK(exec_cmd("hello"));
    CR_CHECK(g_saved_cmd.valid);
    CR_CHECK(g_cheat_flag == 0);
    g_saved_cmd = {};
    CR_CHECK(ol_compat_execute_console_command("hello"));
    CR_CHECK(g_saved_cmd.valid);

    ol_compat_set_dev_session_policy(0, 0);
    CR_CHECK(is_debug() == false);
    g_cheat_flag = 0;
    g_saved_cmd = {};
    CR_CHECK(!exec_cmd("hello"));
    CR_CHECK(!g_saved_cmd.valid);
    CR_CHECK(g_cheat_flag == 0);
    CR_CHECK(!ol_compat_execute_console_command("hello"));
    CR_CHECK(!g_saved_cmd.valid);

    ol_compat_set_dev_session_policy(1, 0);
    CR_CHECK(is_debug() == true);
    CR_CHECK(!exec_cmd("hello"));
    CR_CHECK(!ol_compat_execute_console_command("hello"));

    ol_compat_set_dev_session_policy(0, 1);
    CR_CHECK(is_debug() == false);
    g_saved_cmd = {};
    CR_CHECK(exec_cmd("hello"));
    CR_CHECK(g_saved_cmd.valid);

    ol_compat_set_dev_session_policy(1, 1);
    CR_CHECK(is_debug() == true);
    g_saved_cmd = {};
    CR_CHECK(exec_cmd("hello"));
    CR_CHECK(g_saved_cmd.valid);
    g_saved_cmd = {};
    CR_CHECK(ol_compat_execute_console_command("hello"));
    CR_CHECK(g_saved_cmd.valid);
}

static void test_prepare_host(ol::cr::ExportTable& t) {
    auto fn = get_export<CE::PrepareHostEnvironmentFn>(t, 15);
    auto& st = ps::get_state();

    st.manifest_frozen = false;
    st.config.game_session_started = false;
    char buf[256] = {};
    CR_CHECK(fn(buf, sizeof(buf)));
    CR_CHECK(buf[0] == '\0');

    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(fn(buf, sizeof(buf)));

    st.manifest_frozen = false;
    st.config.game_session_started = true;
    std::memset(buf, 0, sizeof(buf));
    CR_CHECK(!fn(buf, sizeof(buf)));
    CR_CHECK(std::string(buf).find("before starting a game session") != std::string::npos);

    st.config.game_session_started = false;
    st.manifest_frozen = false;
}

static void test_get_level_from_unit(ol::cr::ExportTable& t) {
    auto fn = get_export<RE::GetLevelIdFromUnitFn>(t, 2000);

    CR_CHECK_EQ(fn(nullptr), 0);

    FakeObj level{};
    set_at<int32_t>(level, OFF_LEVEL_ID, 7);
    FakeObj detail{};
    set_at<void*>(detail, OFF_ROOM_DETAIL_LEVEL, &level);
    FakeObj room{};
    set_at<void*>(room, OFF_ROOM_DETAIL, &detail);
    FakeObj path{};
    set_at<void*>(path, OFF_DYNAMIC_PATH_ROOM, &room);
    FakeObj unit{};
    set_at<intptr_t>(unit, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(unit, OFF_UNIT_PATH, &path);
    CR_CHECK_EQ(fn(&unit), 7);

    FakeObj level2{};
    set_at<int32_t>(level2, OFF_LEVEL_ID, 9);
    FakeObj detail2{};
    set_at<void*>(detail2, OFF_ROOM_DETAIL_LEVEL, &level2);
    FakeObj room2{};
    set_at<void*>(room2, OFF_ROOM_DETAIL, &detail2);
    FakeObj path2{};
    set_at<void*>(path2, OFF_STATIC_PATH_ROOM, &room2);
    FakeObj item_unit{};
    set_at<intptr_t>(item_unit, OFF_UNIT_KIND, CONST_ITEM);
    set_at<void*>(item_unit, OFF_UNIT_PATH, &path2);
    CR_CHECK_EQ(fn(&item_unit), 9);

    /* The kind is 32-bit: the bytes after it do not belong to it. */
    set_at<uint32_t>(item_unit, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK_EQ(fn(&item_unit), 9);

    /* A kind outside the static set takes the dynamic path, however large. */
    set_at<uint32_t>(item_unit, OFF_UNIT_KIND, static_cast<uint32_t>(CONST_ITEM) + 64u);
    CR_CHECK_EQ(fn(&item_unit), 0);

    FakeObj path3{};
    set_at<void*>(path3, OFF_DYNAMIC_PATH_ROOM, nullptr);
    FakeObj unit3{};
    set_at<intptr_t>(unit3, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(unit3, OFF_UNIT_PATH, &path3);
    CR_CHECK_EQ(fn(&unit3), 0);
}

static void test_get_level_from_room(ol::cr::ExportTable& t) {
    auto fn = get_export<RE::GetLevelIdFromRoomContextFn>(t, 2001);

    FakeObj level{};
    set_at<int32_t>(level, OFF_LEVEL_ID, 5);
    FakeObj detail{};
    set_at<void*>(detail, OFF_ROOM_DETAIL_LEVEL, &level);
    FakeObj room{};
    set_at<void*>(room, OFF_ROOM_DETAIL, &detail);
    CR_CHECK_EQ(fn(&room), 5);
}

static void test_item_handedness(ol::cr::ExportTable& t,
                                 ol::cr::Bindings& b) {
    auto fn = get_export<RE::GetItemHandednessForUnitFn>(t, 2002);

    CR_CHECK_EQ(fn(nullptr, nullptr, 0), RE::ItemHandednessOneHanded);

    FakeObj non_player{};
    set_at<intptr_t>(non_player, OFF_UNIT_KIND, CONST_MONSTER);

    FakeObj item{};
    set_at<intptr_t>(item, OFF_UNIT_KIND, CONST_ITEM);
    set_at<uint8_t>(item, OFF_UNIT_GAME_VER, 2);
    set_at<uint32_t>(item, OFF_UNIT_CLASS_ID, 0);

    g_item_record = FakeObj{};
    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record_custom));
    set_at<int32_t>(g_item_record, OFF_IR_TWO_HANDED, 1);
    CR_CHECK_EQ(fn(&non_player, &item, 0), RE::ItemHandednessTwoHanded);

    set_at<uint32_t>(item, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK_EQ(fn(&non_player, &item, 0), RE::ItemHandednessTwoHanded);

    FakeObj ot_player{};
    set_at<intptr_t>(ot_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(ot_player, OFF_UNIT_PLAYER_CLASS, CONST_CLASS_OT);
    set_at<int32_t>(g_item_record, OFF_IR_TWO_HANDED, 0);
    set_at<int32_t>(g_item_record, OFF_IR_ONE_OR_TWO, 1);
    CR_CHECK_EQ(fn(&ot_player, &item, 0), RE::ItemHandednessOneOrTwoHand);

    set_at<uint32_t>(ot_player, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK_EQ(fn(&ot_player, &item, 0), RE::ItemHandednessOneOrTwoHand);

    FakeObj cs_player{};
    set_at<intptr_t>(cs_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(cs_player, OFF_UNIT_PLAYER_CLASS, CONST_CLASS_CS);

    set_at<int32_t>(g_item_record, OFF_IR_TWO_HANDED, 1);
    set_at<int32_t>(g_item_record, OFF_IR_ONE_OR_TWO, 0);

    g_item_types[&item] = intptr_t(1) << CONST_CS_OFFHAND_TYPE_CONST;

    set_at<uint8_t>(cs_player, OFF_UNIT_GAME_VER, 3);
    publish_charstats(3, kGrimCode, 0);
    CR_CHECK_EQ(fn(&cs_player, &item, 0), RE::ItemHandednessTwoHanded);
    CR_CHECK_EQ(fn(&cs_player, &item, 1), RE::ItemHandednessOneHanded);
    publish_charstats(3, kGrimCode, 1);
    CR_CHECK_EQ(fn(&cs_player, &item, 0), RE::ItemHandednessOneHanded);
    /* Rows are kept per data set. */
    set_at<uint8_t>(cs_player, OFF_UNIT_GAME_VER, 2);
    CR_CHECK_EQ(fn(&cs_player, &item, 0), RE::ItemHandednessTwoHanded);
    ol::cr::charstats::publish(3, {});

    /* Kind, class and the record flags are read at their own widths. */
    FakeObj wide_item = item;
    set_at<uint32_t>(wide_item, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    FakeObj wide_player = ot_player;
    set_at<uint32_t>(wide_player, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    set_at<uint32_t>(wide_player, OFF_UNIT_PLAYER_CLASS + 4, 0xDEADBEEFu);
    g_item_record = FakeObj{};
    set_at<uint8_t>(g_item_record, OFF_IR_TWO_HANDED + 1, 0xFF);
    set_at<uint8_t>(g_item_record, OFF_IR_ONE_OR_TWO + 1, 0xFF);
    CR_CHECK_EQ(fn(&wide_player, &wide_item, 0), RE::ItemHandednessOneHanded);
    set_at<uint8_t>(g_item_record, OFF_IR_ONE_OR_TWO, 1);
    CR_CHECK_EQ(fn(&wide_player, &wide_item, 0), RE::ItemHandednessOneOrTwoHand);

    /* An unbound game function is never called. */
    b.set_fn("game.fn.item_is_type", nullptr);
    CR_CHECK_EQ(fn(&wide_player, &wide_item, 0), RE::ItemHandednessOneHanded);
    b.set_fn("game.fn.item_is_type",
             reinterpret_cast<void(*)(void)>(mock_item_is_type));

    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record));
    g_item_types.clear();
}

static void make_item(FakeObj& item) {
    set_at<intptr_t>(item, OFF_UNIT_KIND, CONST_ITEM);
    set_at<uint8_t>(item, OFF_UNIT_GAME_VER, 2);
}

static void test_can_equip_pair(ol::cr::ExportTable& t,
                                ol::cr::Bindings& b) {
    auto fn = get_export<RE::CanEquipItemPairFn>(t, 2003);

    FakeObj first{}, second{};
    make_item(first);
    make_item(second);

    CR_CHECK(fn(nullptr, &first, nullptr, 0, 0));

    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record_custom));

    g_itrs.clear();
    g_item_itr_map.clear();
    g_item_types.clear();

    FakeItemTypeRecord launcher_itr{0, 5, 0};
    FakeItemTypeRecord ammo_itr{0, 0, 6};
    FakeItemTypeRecord plain_itr{0, 0, 0};
    FakeItemTypeRecord grim_itr{kGrimCode, 0, 0};
    g_itrs.push_back(launcher_itr);
    g_itrs.push_back(ammo_itr);
    g_itrs.push_back(plain_itr);
    g_itrs.push_back(grim_itr);
    for (FakeDataTables& dt : g_dt) {
        dt.type_rows = g_itrs.data();
        dt.type_count = g_itrs.size();
    }

    FakeObj launcher{}, ammo{}, shield{}, weapon1{}, weapon2{};
    make_item(launcher);
    make_item(ammo);
    make_item(shield);
    make_item(weapon1);
    make_item(weapon2);

    g_item_itr_map[&launcher] = 0;
    g_item_itr_map[&ammo] = 1;
    g_item_itr_map[&shield] = 2;
    g_item_itr_map[&weapon1] = 2;
    g_item_itr_map[&weapon2] = 2;

    g_item_types[&ammo] = intptr_t(1) << 5;
    g_item_types[&weapon1] = intptr_t(1) << CONST_WEAPON_TYPE;
    g_item_types[&weapon2] = intptr_t(1) << CONST_WEAPON_TYPE;

    g_item_record = FakeObj{};
    set_at<int32_t>(g_item_record, OFF_IR_TWO_HANDED, 0);
    set_at<int32_t>(g_item_record, OFF_IR_ONE_OR_TWO, 0);

    CR_CHECK(fn(nullptr, &launcher, &ammo, 0, 0));

    CR_CHECK(!fn(nullptr, &ammo, &shield, 0, 0));
    CR_CHECK(!fn(nullptr, &shield, &ammo, 0, 0));

    FakeObj tw_item{};
    make_item(tw_item);
    g_item_itr_map[&tw_item] = 2;
    g_item_types[&tw_item] = intptr_t(1) << CONST_WEAPON_TYPE;

    FakeObj tw_record{};
    set_at<int32_t>(tw_record, OFF_IR_TWO_HANDED, 1);
    auto custom_rec = [](uint8_t, int32_t) -> void* {
        static FakeObj r;
        set_at<int32_t>(r, OFF_IR_TWO_HANDED, 1);
        return &r;
    };
    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(+custom_rec));

    CR_CHECK(!fn(nullptr, &tw_item, &shield, 0, 0));

    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record_custom));
    g_item_record = FakeObj{};

    FakeObj cs_player{};
    set_at<intptr_t>(cs_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(cs_player, OFF_UNIT_PLAYER_CLASS, CONST_CLASS_CS);

    CR_CHECK(!fn(&cs_player, &weapon1, &weapon2, 0, 1));

    FakeObj w_cs{}, off_bad{}, off_good{};
    make_item(w_cs);
    set_at<uint32_t>(w_cs, OFF_UNIT_CLASS_ID, 100u);
    make_item(off_bad);
    set_at<uint32_t>(off_bad, OFF_UNIT_CLASS_ID, 101u);
    make_item(off_good);
    set_at<uint32_t>(off_good, OFF_UNIT_CLASS_ID, 102u);
    g_item_itr_map[&w_cs] = 2;
    g_item_itr_map[&off_bad] = 2;
    g_item_itr_map[&off_good] = 2;
    g_item_types[&w_cs] = (intptr_t(1) << CONST_WEAPON_TYPE)
                         | (intptr_t(1) << CONST_CS_OFFHAND_TYPE_CONST);
    g_item_types[&off_bad] = 0;
    g_item_types[&off_good] = intptr_t(1) << 3;

    FakeObj weapon_rec{};
    set_at<int32_t>(weapon_rec, OFF_IR_TWO_HANDED, 1);
    FakeObj shield_rec{};
    set_at<int32_t>(shield_rec, OFF_IR_TWO_HANDED, 0);
    g_item_records_by_class[100] = &weapon_rec;
    g_item_records_by_class[101] = &shield_rec;
    g_item_records_by_class[102] = &shield_rec;
    g_item_record = weapon_rec;

    /* The off-hand class: a two-handed sword goes only with the type its CharStats row names. */
    set_at<uint8_t>(cs_player, OFF_UNIT_GAME_VER, 2);
    ol::cr::charstats::publish(2, {});
    CR_CHECK(fn(&cs_player, &w_cs, &off_bad, 0, 1));
    CR_CHECK(fn(&cs_player, &w_cs, &off_good, 0, 1));

    publish_charstats(2, kGrimCode, 0);
    CR_CHECK(!fn(&cs_player, &w_cs, &off_bad, 0, 1));
    set_at<uint32_t>(cs_player, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK(!fn(&cs_player, &w_cs, &off_bad, 0, 1));
    CR_CHECK(!fn(&cs_player, &off_bad, &w_cs, 0, 1));
    CR_CHECK(fn(&cs_player, &w_cs, &off_good, 0, 1));
    CR_CHECK(fn(&cs_player, &w_cs, &off_bad, 0, 0));

    for (uint32_t unset : {uint32_t{0}, kBlankCode, uint32_t{0x21212121}}) {
        publish_charstats(2, unset, 0);
        CR_CHECK(fn(&cs_player, &w_cs, &off_bad, 0, 1));
    }
    publish_charstats(2, kGrimCode, 1);
    CR_CHECK(fn(&cs_player, &w_cs, &off_bad, 0, 1));
    ol::cr::charstats::publish(2, {});

    FakeObj w_oh{}, sh{};
    make_item(w_oh);
    make_item(sh);
    g_item_itr_map[&w_oh] = 2;
    g_item_itr_map[&sh] = 2;
    g_item_types[&w_oh] = intptr_t(1) << CONST_WEAPON_TYPE;
    g_item_types[&sh] = 0;
    g_item_record = FakeObj{};

    CR_CHECK(fn(nullptr, &w_oh, &sh, 0, 0));

    FakeObj s1{}, s2{};
    make_item(s1);
    make_item(s2);
    g_item_itr_map[&s1] = 2;
    g_item_itr_map[&s2] = 2;
    g_item_types[&s1] = 0;
    g_item_types[&s2] = 0;
    CR_CHECK(!fn(nullptr, &s1, &s2, 0, 0));

    FakeObj ww1{}, ww2{};
    make_item(ww1);
    make_item(ww2);
    g_item_itr_map[&ww1] = 2;
    g_item_itr_map[&ww2] = 2;
    g_item_types[&ww1] = intptr_t(1) << CONST_WEAPON_TYPE;
    g_item_types[&ww2] = intptr_t(1) << CONST_WEAPON_TYPE;
    CR_CHECK(fn(nullptr, &ww1, &ww2, 5, 0));

    FakeObj dw_player{};
    set_at<intptr_t>(dw_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(dw_player, OFF_UNIT_PLAYER_CLASS, CONST_CLASS_DW_ANY);
    CR_CHECK(fn(&dw_player, &ww1, &ww2, 0, 0));

    set_at<uint32_t>(dw_player, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK(fn(&dw_player, &ww1, &ww2, 0, 0));

    FakeObj dws_player{};
    set_at<intptr_t>(dws_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(dws_player, OFF_UNIT_PLAYER_CLASS, CONST_CLASS_DW_SAME);
    FakeObj ds1{}, ds2{};
    make_item(ds1);
    make_item(ds2);
    g_item_itr_map[&ds1] = 2;
    g_item_itr_map[&ds2] = 2;
    g_item_types[&ds1] = (intptr_t(1) << CONST_WEAPON_TYPE)
                        | (intptr_t(1) << CONST_DW_SAME_TYPE);
    g_item_types[&ds2] = (intptr_t(1) << CONST_WEAPON_TYPE)
                        | (intptr_t(1) << CONST_DW_SAME_TYPE);
    CR_CHECK(fn(&dws_player, &ds1, &ds2, 0, 0));

    g_item_types[&ds2] = intptr_t(1) << CONST_WEAPON_TYPE;
    CR_CHECK(!fn(&dws_player, &ds1, &ds2, 0, 0));

    FakeObj other_player{};
    set_at<intptr_t>(other_player, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<intptr_t>(other_player, OFF_UNIT_PLAYER_CLASS, intptr_t(99));
    CR_CHECK(!fn(&other_player, &ww1, &ww2, 0, 0));

    CR_CHECK(!fn(nullptr, &ww1, &ww2, 0, 0));

    FakeObj monster{};
    set_at<intptr_t>(monster, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<uint8_t>(monster, OFF_UNIT_GAME_VER, 3);
    set_at<int32_t>(monster, OFF_UNIT_CLASS_ID, 271);
    g_monster_record = FakeObj{};
    set_at<uint16_t>(g_monster_record, OFF_MR_PRIMARY, 7);
    set_at<uint16_t>(g_monster_record, OFF_MR_SECONDARY, 8);

    FakeObj mp{}, ms{};
    make_item(mp);
    make_item(ms);
    g_item_itr_map[&mp] = 2;
    g_item_itr_map[&ms] = 2;
    g_item_types[&mp] = (intptr_t(1) << CONST_WEAPON_TYPE) | (intptr_t(1) << 7);
    g_item_types[&ms] = (intptr_t(1) << CONST_WEAPON_TYPE) | (intptr_t(1) << 8);
    CR_CHECK(!fn(&monster, &mp, &ms, CONST_RIGHT_HAND, 0));

    g_has_monster_record = true;
    for (intptr_t right : {CONST_RIGHT_HAND, CONST_RIGHT_HAND_ALT}) {
        CR_CHECK(fn(&monster, &mp, &ms, static_cast<int32_t>(right), 0));
        CR_CHECK(!fn(&monster, &ms, &ms, static_cast<int32_t>(right), 0));
    }
    CR_CHECK_EQ(g_monster_edition, 3);
    CR_CHECK_EQ(g_monster_class, 271);

    set_at<uint32_t>(monster, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    CR_CHECK(fn(&monster, &mp, &ms, static_cast<int32_t>(CONST_RIGHT_HAND), 0));

    /* Outside the right hand both items are tested against the secondary type. */
    CR_CHECK(!fn(&monster, &mp, &ms, 1, 0));
    CR_CHECK(fn(&monster, &ms, &ms, 1, 0));

    set_at<uint16_t>(g_monster_record, OFF_MR_PRIMARY, 0xFFFF);
    CR_CHECK(!fn(&monster, &mp, &ms, CONST_RIGHT_HAND, 0));
    CR_CHECK(fn(&monster, &ms, &ms, 1, 0));
    set_at<uint16_t>(g_monster_record, OFF_MR_SECONDARY, 0xFFFF);
    CR_CHECK(!fn(&monster, &ms, &ms, 1, 0));
    set_at<int32_t>(monster, OFF_UNIT_CLASS_ID, -1);
    g_monster_class = 0;
    CR_CHECK(!fn(&monster, &ms, &ms, 1, 0));
    CR_CHECK_EQ(g_monster_class, 0);
    g_has_monster_record = false;

    /* A type id outside the table has no row, so no ammunition rule. */
    g_item_itr_map[&launcher] = static_cast<int32_t>(g_itrs.size());
    CR_CHECK(!fn(nullptr, &launcher, &ammo, 0, 0));
    g_item_itr_map[&launcher] = -1;
    CR_CHECK(!fn(nullptr, &launcher, &ammo, 0, 0));
    g_item_itr_map[&launcher] = 0;
    CR_CHECK(fn(nullptr, &launcher, &ammo, 0, 0));

    /* Any unbound rule input refuses the pair; a missing item still pairs. */
    for (const char* name : {"game.fn.item_get_type_id", "game.fn.get_data_tables",
                             "game.fn.get_monstats_record", "game.fn.item_is_type",
                             "game.fn.get_item_record"}) {
        void* bound = ol_cr_bindings_get_fn(b.get(), name);
        b.set_fn(name, nullptr);
        CR_CHECK(!fn(nullptr, &launcher, &ammo, 0, 0));
        CR_CHECK(fn(nullptr, &launcher, nullptr, 0, 0));
        b.set_fn(name, reinterpret_cast<void(*)(void)>(bound));
        CR_CHECK(fn(nullptr, &launcher, &ammo, 0, 0));
    }

    g_itrs.clear();
    g_item_itr_map.clear();
    g_item_types.clear();
    g_item_records_by_class.clear();
    for (FakeDataTables& dt : g_dt) {
        dt.type_rows = nullptr;
        dt.type_count = 0;
    }
    b.set_fn("game.fn.get_item_record",
             reinterpret_cast<void(*)(void)>(mock_get_item_record));
}

static void test_generate_cast_id(ol::cr::ExportTable& t) {
    auto fn = get_export<RE::GenerateUnitCastIdFn>(t, 2004);

    CR_CHECK_EQ(fn(nullptr), UINT32_MAX);

    FakeObj game{};
    set_at<uint32_t>(game, OFF_GAME_CAST_CTR, 5u);
    CR_CHECK_EQ(fn(&game), 6u);
    CR_CHECK_EQ(get_at<uint32_t>(game, OFF_GAME_CAST_CTR), 6u);

    set_at<uint32_t>(game, OFF_GAME_CAST_CTR, 2147483646u);
    CR_CHECK_EQ(fn(&game), 1u);
    CR_CHECK_EQ(get_at<uint32_t>(game, OFF_GAME_CAST_CTR), 1u);
}

static void test_set_cast_id(ol::cr::ExportTable& t) {
    auto fn = get_export<RE::SetUnitCastIdFn>(t, 2005);

    fn(nullptr, 77);

    FakeObj unit{};
    fn(&unit, 77);
    CR_CHECK_EQ(get_at<uint32_t>(unit, OFF_UNIT_CAST_ID), 77u);
}

static void test_try_monumod(ol::cr::ExportTable& t,
                             ol::cr::Bindings& b) {
    auto fn = get_export<RE::TryGetMonumodConstantFn>(t, 2006);
    int32_t out = 999;

    CR_CHECK(!fn(0, 0, &out));
    CR_CHECK_EQ(out, 999);

    CR_CHECK(!fn(4, 0, &out));

    for (FakeDataTables& dt : g_dt) {
        std::memset(dt.monumod, 0xA5, sizeof(dt.monumod));
        dt.rows = dt.monumod;
    }
    g_dt[2].row_count = 3;
    g_dt[2].monumod[0].value = 10;
    g_dt[2].monumod[1].value = -20;
    g_dt[2].monumod[2].value = 30;
    out = 0;
    CR_CHECK(fn(2, 1, &out));
    CR_CHECK_EQ(out, -20);
    CR_CHECK(fn(2, 2, &out));
    CR_CHECK_EQ(out, 30);

    out = 999;
    CR_CHECK(!fn(2, 3, &out));
    CR_CHECK(!fn(2, 0, nullptr));

    /* A count whose low 32 bits are zero exposes a narrow read. */
    g_dt[2].row_count = uint64_t(1) << 32;
    CR_CHECK(fn(2, 0, &out));
    CR_CHECK_EQ(out, 10);

    out = 999;
    g_dt[2].rows = nullptr;
    CR_CHECK(!fn(2, 0, &out));
    g_dt[2].rows = g_dt[2].monumod;

    /* Rebinding a name as a variable leaves it unbound as a field or constant. */
    for (const char* name : {"game.field.data_tables_monumod_rows",
                             "game.const.monumod_row_stride",
                             "game.field.monumod_row_value"}) {
        ol_cr_binding_kind_t kind{};
        ol_cr_binding_value_t value{};
        CR_CHECK(ol_cr_bindings_get(b.get(), name, &kind, &value));
        b.set_var(name, nullptr);
        CR_CHECK(!fn(2, 0, &out));
        b.set(name, kind, value);
    }
    CR_CHECK_EQ(out, 999);
    CR_CHECK(fn(2, 0, &out));
}

static void test_cast_amplify(ol::cr::ExportTable& t,
                              ol::cr::Bindings& b) {
    auto fn = get_export<RE::CastAmplifyDamageFn>(t, 2007);

    g_curse_calls.clear();
    fn(nullptr, nullptr);
    CR_CHECK(g_curse_calls.empty());

    FakeObj game{};
    set_at<uint8_t>(game, OFF_GAME_VERSION, 2);

    FakeObj monster_data{};
    set_at<intptr_t>(monster_data, OFF_MONSTER_FLAGS, intptr_t(1));
    FakeObj no_amp_unit{};
    set_at<intptr_t>(no_amp_unit, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(no_amp_unit, OFF_UNIT_MONSTER_DATA, &monster_data);
    g_curse_calls.clear();
    fn(&game, &no_amp_unit);
    CR_CHECK(g_curse_calls.empty());

    g_dt[2].row_count = 2;
    g_dt[2].monumod[0].value = 100;
    g_dt[2].monumod[1].value = 50;

    set_at<uint32_t>(no_amp_unit, OFF_UNIT_KIND + 4, 0xDEADBEEFu);
    g_rng_value = 0;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, no_amp_unit);
    CR_CHECK(g_curse_calls.empty());

    FakeObj normal_unit{};
    set_at<intptr_t>(normal_unit, OFF_UNIT_KIND, CONST_PLAYER);
    set_at<void*>(normal_unit, OFF_UNIT_MONSTER_DATA, nullptr);

    g_rng_value = 99;
    g_eval_result = 55;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, normal_unit);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));
    if (!g_curse_calls.empty()) {
        CR_CHECK_EQ(g_curse_calls[0].L, 3);
        CR_CHECK_EQ(g_curse_calls[0].R, 40);
        CR_CHECK(g_curse_calls[0].cb ==
                 reinterpret_cast<void*>(&mock_curse_apply_callback));
    }

    g_dt[2].monumod[0].value = 0;
    g_rng_value = 0;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, normal_unit);
    CR_CHECK(g_curse_calls.empty());

    FakeObj alt_md{};
    set_at<intptr_t>(alt_md, OFF_MONSTER_FLAGS, intptr_t(2));
    FakeObj alt_unit{};
    set_at<intptr_t>(alt_unit, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(alt_unit, OFF_UNIT_MONSTER_DATA, &alt_md);

    g_dt[2].monumod[0].value = 0;
    g_dt[2].monumod[1].value = 100;
    CrCombatCore core{};
    core.bind_rules_32 = mock_bind_rules_32;
    b.set_var("core.combat", &core);
    g_bind_rules_32 = true;
    g_rng_value = 50;
    g_eval_result = 10;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, alt_unit);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));

    g_bind_rules_32 = false;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, alt_unit);
    CR_CHECK(g_curse_calls.empty());

    /* Without the table or the switch the normal row applies. */
    g_bind_rules_32 = true;
    CrCombatCore no_switch{};
    for (void* table : {static_cast<void*>(nullptr), static_cast<void*>(&no_switch)}) {
        b.set_var("core.combat", table);
        g_curse_calls.clear();
        amplify_seeded(fn, &game, alt_unit);
        CR_CHECK(g_curse_calls.empty());
    }
    b.set_var("core.combat", &core);

    FakeObj null_md_unit{};
    set_at<intptr_t>(null_md_unit, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(null_md_unit, OFF_UNIT_MONSTER_DATA, nullptr);
    g_dt[2].monumod[0].value = 100;
    g_rng_value = 0;
    g_eval_result = 10;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, null_md_unit);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));

    set_at<uint8_t>(game, OFF_GAME_VERSION, 2);
    g_dt[1].row_count = 0;
    g_dt[2].row_count = 1;
    g_dt[2].monumod[0].value = 100;
    g_dt[3].row_count = 0;
    g_rng_value = 0;
    g_eval_result = 10;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, null_md_unit);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));

    /* Masks with every bit above the 16-bit flags expose a wider or sign-extended read. */
    const intptr_t no_amp = ol_cr_bindings_get_const(b.get(), "game.const.monster_flags_no_amplify");
    const intptr_t alt_flag = ol_cr_bindings_get_const(b.get(), "game.const.monster_flag_alt_chance");
    b.set_const("game.const.monster_flags_no_amplify", no_amp | ~intptr_t(0xFFFF));
    b.set_const("game.const.monster_flag_alt_chance", alt_flag | ~intptr_t(0xFFFF));
    FakeObj junk_md{};
    std::memset(junk_md.data, 0xFF, FAKE_SZ);
    set_at<uint16_t>(junk_md, OFF_MONSTER_FLAGS, 0x8000);
    FakeObj junk_unit{};
    set_at<intptr_t>(junk_unit, OFF_UNIT_KIND, CONST_MONSTER);
    set_at<void*>(junk_unit, OFF_UNIT_MONSTER_DATA, &junk_md);
    g_dt[2].row_count = 2;
    g_dt[2].monumod[0].value = 100;
    g_dt[2].monumod[1].value = 0;
    std::memset(g_skill_record.data, 0xFF, FAKE_SZ);
    set_at<uint32_t>(g_skill_record, OFF_SKILL_RADIUS, 0x80000005u);
    g_eval_param = 0;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, junk_unit);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));
    CR_CHECK_EQ(g_eval_param, static_cast<intptr_t>(0x80000005u));

    b.set_const("game.const.monster_flags_no_amplify", no_amp);
    b.set_const("game.const.monster_flag_alt_chance", alt_flag);
    b.set_var("core.combat", nullptr);
    g_skill_record = FakeObj{};

    g_dt[2].row_count = 2;
    g_dt[2].monumod[0].value = 100;
    g_rng_value = 0;
    g_eval_result = 10;

    b.set_fn("game.fn.curse_apply_callback", nullptr);
    g_curse_calls.clear();
    amplify_seeded(fn, &game, normal_unit);
    CR_CHECK(g_curse_calls.empty());
    b.set_fn("game.fn.curse_apply_callback",
             reinterpret_cast<void(*)(void)>(mock_curse_apply_callback));

    b.set_fn("game.fn.get_unit_stat", nullptr);
    g_curse_calls.clear();
    amplify_seeded(fn, &game, normal_unit);
    CR_CHECK(g_curse_calls.empty());

    CR_CHECK(ol_cr_export_table_register(
        t.get(), 1243, "ReadWideUnitStat",
        reinterpret_cast<void(*)(void)>(mock_wide_read_unit_stat)));
    g_wide_unit_stat_calls = 0;
    g_wide_unit_stat_unit = nullptr;
    g_wide_unit_stat_id = 0;
    g_wide_unit_stat_layer = 99;
    g_wide_unit_stat_ret = 25;
    g_curse_calls.clear();
    amplify_seeded(fn, &game, normal_unit);
    CR_CHECK_EQ(g_wide_unit_stat_calls, 1);
    CR_CHECK(g_wide_unit_stat_unit == &normal_unit);
    CR_CHECK_EQ(g_wide_unit_stat_id, 1u);
    CR_CHECK_EQ(g_wide_unit_stat_layer, 0u);
    CR_CHECK_EQ(g_curse_calls.size(), size_t(1));
    if (!g_curse_calls.empty()) {
        CR_CHECK_EQ(g_curse_calls[0].L, 6);
        CR_CHECK_EQ(g_curse_calls[0].R, 10);
        CR_CHECK(g_curse_calls[0].cb ==
                 reinterpret_cast<void*>(&mock_curse_apply_callback));
    }
    b.set_fn("game.fn.get_unit_stat",
             reinterpret_cast<void(*)(void)>(mock_get_unit_stat));
}

/* ================================================================== */
/*  Main                                                              */
/* ================================================================== */

int main() {
    g_tmp = fs::temp_directory_path() / "ol_cr_pluginsdk_test";
    std::error_code ec;
    fs::create_directories(g_tmp, ec);

    ol::cr::Bindings bindings;
    setup_base_bindings(bindings);

    int32_t debug_flag = 0;
    bindings.set_var("game.var.debug_disabled", &debug_flag);

    ol::cr::ExportTable exports;
    ol_cr_register_pluginsdk(exports.get(), bindings.get());

    CR_CHECK_EQ(exports.count(), size_t(22));

    test_version(exports);
    test_has_active_mod(exports);
    test_is_debug(exports, bindings);

    ol_cr_register_pluginsdk(exports.get(), bindings.get());
    test_register_command(exports);
    test_dispatch(exports);
    test_register_cvar(exports);
    test_cvar_change(exports);
    test_write_console(exports);
    test_mod_build_version(exports);
    test_init_mod_integration(exports);
    test_update_mod_integration(exports);
    test_compile_mod_bins(exports);
    test_pack_mod_mpq(exports);
    test_is_in_game(exports, bindings);
    test_execute_console(exports);
    test_debug_mode_command(exports, bindings);
    test_dev_session_policy(exports, bindings, debug_flag);
    test_prepare_host(exports);
    test_get_level_from_unit(exports);
    test_get_level_from_room(exports);
    test_item_handedness(exports, bindings);
    test_can_equip_pair(exports, bindings);
    test_generate_cast_id(exports);
    test_set_cast_id(exports);
    test_try_monumod(exports, bindings);
    test_cast_amplify(exports, bindings);

    fs::remove_all(g_tmp, ec);

    std::fprintf(stderr, "\n%d tests run, %d failed.\n",
                 cr_test::g_tests_run, cr_test::g_tests_failed);

    return cr_test::g_tests_failed ? 1 : 0;
}
