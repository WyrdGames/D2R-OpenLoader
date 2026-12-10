/*
 * test_noname.cpp — Synthetic test vectors for group 15 (NONAME, 150 exports).
 *
 * The vectors from docs/specs/d2rcore-compat/noname.md §17.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>

extern "C" void ol_cr_register_noname(ol_cr_export_table_t* exports,
                                      const ol_cr_bindings_t* bindings);

namespace {

/* ── Fakegame state ──────────────────────────────────────────────────── */

bool g_startup_suppress = false;
bool g_cheatsettings_dirty = false;
bool g_host_override_active = false;
bool g_extended_limits = false;
bool g_reload_restart_active = false;
uint32_t g_max_level = 0;
uint16_t g_game_port = 0;
bool g_automatic_port_mapping = false;

/* TLS capture state */
bool g_tls_capture_mode = false;
void* g_tls_capture_handle = nullptr;
uint8_t* g_tls_capture_buffer = nullptr;
uint32_t g_tls_capture_limit = 0;
uint32_t g_tls_capture_offset = 0;

/* Core state storage */
intptr_t g_stored_state_a = 0;
intptr_t g_stored_state_b = 0;
bool g_stored_state_flag = false;
uint32_t g_plugin_host_value = 0;
const char* g_host_override_string = nullptr;

/* Debug queue */
uint32_t g_dbg_dropped[2] = {};
struct QueueEntry { std::string text; };
static constexpr int MAX_QUEUE = 16;
QueueEntry g_dbg_entries[2][MAX_QUEUE] = {};
int g_dbg_count[2] = {};
int g_dbg_read_idx[2] = {};

/* Console */
bool g_console_visible = false;
int g_console_lines_printed = 0;

/* Plugin death-dispatch */
using PluginCallback = void(*)(void*, void*);
PluginCallback g_plugin_cbs[8] = {};
uint32_t g_plugin_cb_count = 0;
int g_plugin_fault_count = 0;

/* SRW tables */
void* g_table_entries[5][16] = {};
uint32_t g_table_capacity[5] = {};
int g_srw_acquire_count = 0;
int g_srw_release_count = 0;

/* Call tracking */
int g_suppressed_118_calls = 0;
void* g_suppressed_118_last_self = nullptr;
float g_suppressed_118_last_value = 0.0f;
int32_t g_suppressed_118_last_mode = 0;
int g_suppressed_119_calls = 0;
intptr_t g_suppressed_119_last_a = 0;
intptr_t g_suppressed_119_last_b = 0;
intptr_t g_suppressed_119_last_c = 0;

int g_parse_cheatsettings_calls = 0;
int g_protocol_original_calls = 0;
int g_frame_passthrough_calls = 0;
bool g_frame_passthrough_result = false;
int g_write_original_calls = 0;

const char* g_host_param_received = nullptr;

int g_fatal_error_calls = 0;
std::string g_fatal_error_msg;
std::jmp_buf g_fatal_jmp;

int g_init_stage_calls = 0;
std::string g_last_init_stage;

/* ── Fakegame callbacks ──────────────────────────────────────────────── */

static void fake_suppressed_118(void* self, float value, int32_t mode) {
    g_suppressed_118_calls++;
    g_suppressed_118_last_self = self;
    g_suppressed_118_last_value = value;
    g_suppressed_118_last_mode = mode;
}

static intptr_t fake_suppressed_119(intptr_t a, intptr_t b, intptr_t c) {
    g_suppressed_119_calls++;
    g_suppressed_119_last_a = a;
    g_suppressed_119_last_b = b;
    g_suppressed_119_last_c = c;
    return 42;
}

static void fake_parse_cheatsettings(void) {
    g_parse_cheatsettings_calls++;
}

static void fake_protocol_original(void* /*session*/) {
    g_protocol_original_calls++;
}

static bool fake_frame_passthrough(void* /*frame*/) {
    g_frame_passthrough_calls++;
    return g_frame_passthrough_result;
}

static bool fake_is_plugin_msg_true(void* /*frame*/) { return true; }
static bool fake_is_plugin_msg_false(void* /*frame*/) { return false; }

static int32_t fake_write_original(void* /*handle*/, const void* /*buffer*/,
                                   uint32_t /*size*/, uint32_t* /*written*/,
                                   void* /*overlapped*/) {
    g_write_original_calls++;
    return 1;
}

static void* fake_host_param_original(void* /*ctx*/, const char* param,
                                      intptr_t /*extra*/) {
    g_host_param_received = param;
    return nullptr;
}

static bool fake_check_inventory_page_stash(intptr_t page) {
    return page == 12;
}

static uint32_t fake_inventory_grid(intptr_t /*p1*/, intptr_t /*p2*/,
                                    intptr_t /*p3*/, intptr_t /*p4*/) {
    return 0x12345678;
}

static void fake_fatal_error(const char* msg) {
    g_fatal_error_calls++;
    g_fatal_error_msg = msg ? msg : "";
    std::longjmp(*static_cast<std::jmp_buf*>(
        static_cast<void*>(&g_fatal_jmp)), 1);
}

static uint32_t fake_dbg_take_dropped(int queue_id) {
    uint32_t d = g_dbg_dropped[queue_id];
    g_dbg_dropped[queue_id] = 0;
    return d;
}

static bool fake_dbg_pop_oldest(int queue_id, char* buffer, uint32_t buf_size) {
    if (g_dbg_read_idx[queue_id] >= g_dbg_count[queue_id])
        return false;
    int idx = g_dbg_read_idx[queue_id]++;
    std::strncpy(buffer, g_dbg_entries[queue_id][idx].text.c_str(), buf_size - 1);
    buffer[buf_size - 1] = '\0';
    return true;
}

static void fake_console_print_line(const char* /*text*/, uint32_t /*colour*/) {
    g_console_lines_printed++;
}

static void fake_log_plugin_fault(uint32_t /*index*/, const char* /*msg*/) {
    g_plugin_fault_count++;
}

static void fake_srw_acquire_shared(int /*table_id*/) {
    g_srw_acquire_count++;
}

static void fake_srw_release_shared(int /*table_id*/) {
    g_srw_release_count++;
}

static void fake_log_init_stage(const char* label) {
    g_init_stage_calls++;
    g_last_init_stage = label ? label : "";
}

/* ── Helpers ─────────────────────────────────────────────────────────── */

static void reset_state() {
    g_startup_suppress = false;
    g_cheatsettings_dirty = false;
    g_host_override_active = false;
    g_extended_limits = false;
    g_reload_restart_active = false;
    g_max_level = 0;
    g_game_port = 0;
    g_automatic_port_mapping = false;
    g_tls_capture_mode = false;
    g_tls_capture_handle = nullptr;
    g_tls_capture_buffer = nullptr;
    g_tls_capture_limit = 0;
    g_tls_capture_offset = 0;
    g_stored_state_a = 0;
    g_stored_state_b = 0;
    g_stored_state_flag = false;
    g_plugin_host_value = 0;
    g_host_override_string = nullptr;
    g_suppressed_118_calls = 0;
    g_suppressed_118_last_self = nullptr;
    g_suppressed_118_last_value = 0.0f;
    g_suppressed_118_last_mode = 0;
    g_suppressed_119_calls = 0;
    g_suppressed_119_last_a = 0;
    g_suppressed_119_last_b = 0;
    g_suppressed_119_last_c = 0;
    g_parse_cheatsettings_calls = 0;
    g_protocol_original_calls = 0;
    g_frame_passthrough_calls = 0;
    g_frame_passthrough_result = false;
    g_write_original_calls = 0;
    g_host_param_received = nullptr;
    g_fatal_error_calls = 0;
    g_fatal_error_msg.clear();
    g_init_stage_calls = 0;
    g_last_init_stage.clear();
    g_console_lines_printed = 0;
    g_plugin_cb_count = 0;
    std::memset(g_plugin_cbs, 0, sizeof(g_plugin_cbs));
    g_plugin_fault_count = 0;
    std::memset(g_table_entries, 0, sizeof(g_table_entries));
    std::memset(g_table_capacity, 0, sizeof(g_table_capacity));
    g_srw_acquire_count = 0;
    g_srw_release_count = 0;
    for (int i = 0; i < 2; ++i) {
        g_dbg_dropped[i] = 0;
        g_dbg_count[i] = 0;
        g_dbg_read_idx[i] = 0;
    }
    g_console_visible = false;
}

static ol::cr::Bindings make_bindings() {
    ol::cr::Bindings b;

    /* game.fn */
    b.set_fn("game.fn.fatal_error",
             reinterpret_cast<void(*)(void)>(&fake_fatal_error));

    /* game.slot — suppress gates */
    b.set_fn("game.slot.suppressed_118",
             reinterpret_cast<void(*)(void)>(&fake_suppressed_118));
    b.set_fn("game.slot.suppressed_119",
             reinterpret_cast<void(*)(void)>(&fake_suppressed_119));

    /* game.slot — write */
    b.set_fn("game.slot.write_original",
             reinterpret_cast<void(*)(void)>(&fake_write_original));

    /* game.slot — protocol */
    b.set_fn("game.slot.protocol_original",
             reinterpret_cast<void(*)(void)>(&fake_protocol_original));

    /* game.slot — frame passthrough */
    b.set_fn("game.slot.frame_passthrough",
             reinterpret_cast<void(*)(void)>(&fake_frame_passthrough));

    /* game.slot — host param */
    b.set_fn("game.slot.host_param_original",
             reinterpret_cast<void(*)(void)>(&fake_host_param_original));

    /* game.slot — inventory grid */
    b.set_fn("game.slot.inventory_grid",
             reinterpret_cast<void(*)(void)>(&fake_inventory_grid));

    /* core.fn */
    b.set_fn("core.fn.parse_cheatsettings",
             reinterpret_cast<void(*)(void)>(&fake_parse_cheatsettings));
    b.set_fn("core.fn.check_inventory_page",
             reinterpret_cast<void(*)(void)>(&fake_check_inventory_page_stash));
    b.set_fn("core.fn.dbg_queue_take_dropped",
             reinterpret_cast<void(*)(void)>(&fake_dbg_take_dropped));
    b.set_fn("core.fn.dbg_queue_pop_oldest",
             reinterpret_cast<void(*)(void)>(&fake_dbg_pop_oldest));
    b.set_fn("core.fn.console_print_line",
             reinterpret_cast<void(*)(void)>(&fake_console_print_line));
    b.set_fn("core.fn.log_plugin_fault",
             reinterpret_cast<void(*)(void)>(&fake_log_plugin_fault));
    b.set_fn("core.fn.srw_acquire_shared",
             reinterpret_cast<void(*)(void)>(&fake_srw_acquire_shared));
    b.set_fn("core.fn.srw_release_shared",
             reinterpret_cast<void(*)(void)>(&fake_srw_release_shared));
    b.set_fn("core.fn.log_init_stage",
             reinterpret_cast<void(*)(void)>(&fake_log_init_stage));

    /* core.flag */
    b.set_var("core.flag.startup_suppress", &g_startup_suppress);
    b.set_var("core.flag.cheatsettings_dirty", &g_cheatsettings_dirty);
    b.set_var("core.flag.host_override_active", &g_host_override_active);
    b.set_var("core.flag.extended_limits", &g_extended_limits);
    b.set_var("core.flag.reload_restart_active", &g_reload_restart_active);

    /* core.config */
    b.set_var("core.config.max_level", &g_max_level);

    /* core.tls */
    b.set_var("core.tls.capture_mode", &g_tls_capture_mode);
    b.set_var("core.tls.capture_handle", &g_tls_capture_handle);
    b.set_var("core.tls.capture_buffer", &g_tls_capture_buffer);
    b.set_var("core.tls.capture_limit", &g_tls_capture_limit);
    b.set_var("core.tls.capture_offset", &g_tls_capture_offset);

    /* core state storage */
    b.set_var("core.stored_state_a", &g_stored_state_a);
    b.set_var("core.stored_state_b", &g_stored_state_b);
    b.set_var("core.stored_state_flag", &g_stored_state_flag);
    b.set_var("core.plugin_host_value", &g_plugin_host_value);
    b.set_var("core.host_override_string", const_cast<char*>(g_host_override_string));

    /* Plugin death */
    b.set_var("core.plugin_count", &g_plugin_cb_count);
    b.set_var("core.plugin_callbacks", g_plugin_cbs);

    /* Tables */
    for (int i = 0; i < 5; ++i) {
        char name_e[64], name_c[64];
        std::snprintf(name_e, sizeof(name_e), "core.table.%d.entries", i);
        std::snprintf(name_c, sizeof(name_c), "core.table.%d.capacity", i);
        b.set_var(name_e, g_table_entries[i]);
        b.set_const(name_c, static_cast<intptr_t>(g_table_capacity[i]));
    }

    /* game.const */
    b.set_const("game.const.max_level_default", 99);
    b.set_const("game.const.protocol_marker", 0xA5);
    b.set_const("game.const.inventory_page_stash", 12);
    b.set_const("game.const.inventory_grid_sentinel",
                static_cast<intptr_t>(0x80000000u));
    b.set_const("game.const.stored_table_index", 7);

    /* game.field */
    b.set_field("game.field.session.protocol_byte", 4);

    return b;
}

/* ── V15-01: Startup-suppress gate ───────────────────────────────────── */

static void test_V15_01() {
    std::fprintf(stderr, "V15-01: Startup-suppress gate\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_119 = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t)>(119);
    CR_CHECK(fn_119 != nullptr);

    /* Suppressed path */
    g_startup_suppress = true;
    intptr_t result = fn_119(10, 20, 30);
    CR_CHECK_EQ(result, static_cast<intptr_t>(0));
    CR_CHECK_EQ(g_suppressed_119_calls, 0);

    /* Delegated path */
    g_startup_suppress = false;
    result = fn_119(10, 20, 30);
    CR_CHECK_EQ(result, static_cast<intptr_t>(42));
    CR_CHECK_EQ(g_suppressed_119_calls, 1);
    CR_CHECK_EQ(g_suppressed_119_last_a, static_cast<intptr_t>(10));
    CR_CHECK_EQ(g_suppressed_119_last_b, static_cast<intptr_t>(20));
    CR_CHECK_EQ(g_suppressed_119_last_c, static_cast<intptr_t>(30));
}

/* ── Ordinal 118: void setter, the float travels in the second slot ── */

static void test_118_forwards_float() {
    std::fprintf(stderr, "118: Suppress gate forwards (self, float, int)\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_118 = exports.find_by_ordinal<void(void*, float, int32_t)>(118);
    CR_CHECK(fn_118 != nullptr);
    int obj = 0;

    g_startup_suppress = true;
    fn_118(&obj, 0.3f, 2);
    CR_CHECK_EQ(g_suppressed_118_calls, 0);

    g_startup_suppress = false;
    fn_118(&obj, 0.3f, 2);
    CR_CHECK_EQ(g_suppressed_118_calls, 1);
    CR_CHECK(g_suppressed_118_last_self == &obj);
    CR_CHECK(g_suppressed_118_last_value == 0.3f);
    CR_CHECK_EQ(g_suppressed_118_last_mode, 2);
}

/* ── V15-02: Cheat-settings dirty reload ─────────────────────────────── */

static void test_V15_02() {
    std::fprintf(stderr, "V15-02: Cheat-settings dirty reload\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_101 = exports.find_by_ordinal<void(void)>(101);
    CR_CHECK(fn_101 != nullptr);

    /* Not dirty: no call */
    g_cheatsettings_dirty = false;
    fn_101();
    CR_CHECK_EQ(g_parse_cheatsettings_calls, 0);

    /* Dirty: should parse and clear */
    g_cheatsettings_dirty = true;
    fn_101();
    CR_CHECK_EQ(g_parse_cheatsettings_calls, 1);
    CR_CHECK_EQ(g_cheatsettings_dirty, false);
}

/* ── V15-03: Level cap ───────────────────────────────────────────────── */

static void test_V15_03() {
    std::fprintf(stderr, "V15-03: Level cap\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    CR_CHECK(exports.find_by_ordinal<uint32_t(void*)>(109) != nullptr);
    CR_CHECK(exports.find_by_ordinal<uint32_t(void*)>(110) != nullptr);
}

/* ── V15-04: Protocol byte ───────────────────────────────────────────── */

static void test_V15_04() {
    std::fprintf(stderr, "V15-04: Protocol byte\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_137 = exports.find_by_ordinal<void(void*)>(137);
    CR_CHECK(fn_137 != nullptr);

    uint8_t session[16] = {};
    fn_137(session);

    CR_CHECK_EQ(session[4], static_cast<uint8_t>(0xA5));
    CR_CHECK_EQ(g_protocol_original_calls, 1);
}

/* ── V15-05: Host parameter override ─────────────────────────────────── */

static void test_V15_05() {
    std::fprintf(stderr, "V15-05: Host parameter override\n");
    reset_state();

    static const char override_str[] = "192.168.1.42";

    ol::cr::Bindings bind = make_bindings();
    bind.set_var("core.host_override_string",
                 const_cast<char*>(override_str));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_207 = exports.find_by_ordinal<void*(void*, const char*, intptr_t)>(207);
    CR_CHECK(fn_207 != nullptr);

    int ctx = 0;

    /* Override active: should replace param */
    g_host_override_active = true;
    fn_207(&ctx, "original_host", 0);
    CR_CHECK(g_host_param_received != nullptr);
    CR_CHECK(std::strcmp(g_host_param_received, "192.168.1.42") == 0);

    /* Override inactive: passthrough */
    g_host_override_active = false;
    g_host_param_received = nullptr;
    fn_207(&ctx, "original_host", 0);
    CR_CHECK(g_host_param_received != nullptr);
    CR_CHECK(std::strcmp(g_host_param_received, "original_host") == 0);
}

/* ── V15-06: Plugin message passthrough ──────────────────────────────── */

static void test_V15_06() {
    std::fprintf(stderr, "V15-06: Plugin message passthrough\n");
    reset_state();

    int frame = 0;

    /* is_loader_plugin_message returns true */
    {
        ol::cr::Bindings bind = make_bindings();
        bind.set_fn("core.fn.is_loader_plugin_message",
                     reinterpret_cast<void(*)(void)>(&fake_is_plugin_msg_true));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());

        auto fn_192 = exports.find_by_ordinal<bool(void*)>(192);
        CR_CHECK(fn_192 != nullptr);

        bool result = fn_192(&frame);
        CR_CHECK_EQ(result, true);
        CR_CHECK_EQ(g_frame_passthrough_calls, 0);
    }

    /* is_loader_plugin_message returns false */
    {
        reset_state();
        g_frame_passthrough_result = true;
        ol::cr::Bindings bind = make_bindings();
        bind.set_fn("core.fn.is_loader_plugin_message",
                     reinterpret_cast<void(*)(void)>(&fake_is_plugin_msg_false));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());

        auto fn_192 = exports.find_by_ordinal<bool(void*)>(192);
        CR_CHECK(fn_192 != nullptr);

        bool result = fn_192(&frame);
        CR_CHECK_EQ(g_frame_passthrough_calls, 1);
        CR_CHECK_EQ(result, true);
    }
}

/* ── V15-07: TLS write capture ───────────────────────────────────────── */

static void test_V15_07() {
    std::fprintf(stderr, "V15-07: TLS write capture\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_219 = exports.find_by_ordinal<
        int32_t(void*, const void*, uint32_t, uint32_t*, void*)>(219);
    CR_CHECK(fn_219 != nullptr);

    int handle_val = 42;
    void* handle = &handle_val;
    uint8_t buffer[256] = {};

    /* Capture mode: 100 bytes into 256-byte buffer */
    g_tls_capture_mode = true;
    g_tls_capture_handle = handle;
    g_tls_capture_buffer = buffer;
    g_tls_capture_limit = 256;
    g_tls_capture_offset = 0;

    uint8_t data[100];
    std::memset(data, 0xAB, sizeof(data));
    uint32_t written = 0;

    int32_t result = fn_219(handle, data, 100, &written, nullptr);
    CR_CHECK_EQ(result, static_cast<int32_t>(1));
    CR_CHECK_EQ(written, 100u);
    CR_CHECK_EQ(g_tls_capture_offset, 100u);
    CR_CHECK_EQ(buffer[0], static_cast<uint8_t>(0xAB));
    CR_CHECK_EQ(g_write_original_calls, 0);

    /* Truncation: only 10 bytes remaining */
    g_tls_capture_offset = 246;
    written = 0;
    result = fn_219(handle, data, 100, &written, nullptr);
    CR_CHECK_EQ(result, static_cast<int32_t>(1));
    CR_CHECK_EQ(written, 10u);
    CR_CHECK_EQ(g_tls_capture_offset, 256u);

    /* Capture off: delegates to game slot */
    g_tls_capture_mode = false;
    g_write_original_calls = 0;
    result = fn_219(handle, data, 100, &written, nullptr);
    CR_CHECK_EQ(g_write_original_calls, 1);
}

/* ── V15-08: Inventory-grid stub (ordinal 1047) ──────────────────────── */

static void test_V15_08() {
    std::fprintf(stderr, "V15-08: Inventory-grid stub\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1047 = exports.find_by_ordinal<
        uint32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(1047);
    CR_CHECK(fn_1047 != nullptr);

    /* Page is stash: returns sentinel */
    uint32_t result = fn_1047(0, 0, 0, 12);
    CR_CHECK_EQ(result, 0x80000000u);

    /* Page is not stash: delegates to game slot */
    result = fn_1047(0, 0, 0, 5);
    CR_CHECK_EQ(result, 0x12345678u);
}

/* ── V15-09: Extended limit (ordinal 1342) ───────────────────────────── */

static void test_V15_09() {
    std::fprintf(stderr, "V15-09: Extended limit\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1342 = exports.find_by_ordinal<uint32_t(void)>(1342);
    CR_CHECK(fn_1342 != nullptr);

    g_extended_limits = true;
    CR_CHECK_EQ(fn_1342(), 0xffffu);

    g_extended_limits = false;
    CR_CHECK_EQ(fn_1342(), 0x100000u);
}

/* ── V15-10: Table accessor bounds (ordinal 1361) ────────────────────── */

static void test_V15_10() {
    std::fprintf(stderr, "V15-10: Table accessor bounds\n");
    reset_state();

    int entry5_data = 55;
    g_table_entries[0][5] = &entry5_data;
    g_table_capacity[0] = 10;

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1361 = exports.find_by_ordinal<void*(uint32_t)>(1361);
    CR_CHECK(fn_1361 != nullptr);

    /* Valid index */
    g_srw_acquire_count = 0;
    g_srw_release_count = 0;
    void* result = fn_1361(5);
    CR_CHECK_EQ(result, static_cast<void*>(&entry5_data));
    CR_CHECK(g_srw_acquire_count > 0);
    CR_CHECK(g_srw_release_count > 0);

    /* Out of bounds: fatal_error */
    g_fatal_error_calls = 0;
    if (setjmp(g_fatal_jmp) == 0) {
        fn_1361(100);
        CR_CHECK(false);
    } else {
        CR_CHECK_EQ(g_fatal_error_calls, 1);
    }
}

/* ── V15-11: Monster-death dispatch with fault isolation ─────────────── */

static int g_plugin_a_calls = 0;
static int g_plugin_c_calls = 0;

static void plugin_a_callback(void* /*unit*/, void* /*killer*/) {
    g_plugin_a_calls++;
}

static void plugin_b_throw(void* /*unit*/, void* /*killer*/) {
    throw 42;
}

static void plugin_c_callback(void* /*unit*/, void* /*killer*/) {
    g_plugin_c_calls++;
}

static void test_V15_11() {
    std::fprintf(stderr, "V15-11: Monster-death dispatch with fault isolation\n");
    reset_state();

    g_plugin_a_calls = 0;
    g_plugin_c_calls = 0;

    g_plugin_cbs[0] = &plugin_a_callback;
    g_plugin_cbs[1] = &plugin_b_throw;
    g_plugin_cbs[2] = &plugin_c_callback;
    g_plugin_cb_count = 3;

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1370 = exports.find_by_ordinal<
        void(void*, void*, intptr_t, intptr_t)>(1370);
    CR_CHECK(fn_1370 != nullptr);

    int unit = 1, killer = 2;
    fn_1370(&unit, &killer, 0, 0);

    CR_CHECK_EQ(g_plugin_a_calls, 1);
    CR_CHECK_EQ(g_plugin_c_calls, 1);
    CR_CHECK_EQ(g_plugin_fault_count, 1);
}

/* ── V15-Z02: Archive open with empty CASC ───────────────────────────── */

static void* fake_archive_open_null(const char* /*path*/) {
    return nullptr;
}

static void test_V15_Z02() {
    std::fprintf(stderr, "V15-Z02: Archive open with empty CASC\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.slot.archive_open_logged",
                reinterpret_cast<void(*)(void)>(&fake_archive_open_null));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_160 = exports.find_by_ordinal<void*(const char*)>(160);
    CR_CHECK(fn_160 != nullptr);

    void* result = fn_160("data/test.bin");
    CR_CHECK_EQ(result, static_cast<void*>(nullptr));
}

/* ── V15-Z04: Console input with no queued text ──────────────────────── */

static void test_V15_Z04() {
    std::fprintf(stderr, "V15-Z04: Console input, empty queues\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_104 = exports.find_by_ordinal<void(void)>(104);
    CR_CHECK(fn_104 != nullptr);

    g_console_lines_printed = 0;
    fn_104();
    CR_CHECK_EQ(g_console_lines_printed, 0);
}

/* ── V15-Z05: Table accessor with zero-capacity table ────────────────── */

static void test_V15_Z05() {
    std::fprintf(stderr, "V15-Z05: Table accessor zero capacity\n");
    reset_state();

    g_table_capacity[0] = 0;

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1361 = exports.find_by_ordinal<void*(uint32_t)>(1361);
    CR_CHECK(fn_1361 != nullptr);

    g_fatal_error_calls = 0;
    if (setjmp(g_fatal_jmp) == 0) {
        fn_1361(0);
        CR_CHECK(false);
    } else {
        CR_CHECK_EQ(g_fatal_error_calls, 1);
    }
}

/* ── V15-12 / V15-Z06: Platform factory (ordinal 125) ───────────────── */

int g_factory_calls = 0;
void* g_factory_ctx = nullptr;
uintptr_t* g_factory_out = nullptr;
uintptr_t g_factory_mode = 0;
std::string g_log_levels;
std::string g_log_text;

static uintptr_t* fake_platform_factory(void* ctx, uintptr_t* out) {
    g_factory_calls++;
    g_factory_ctx = ctx;
    g_factory_out = out;
    *out = g_factory_mode;
    return out;
}

static void fake_core_log(const char* level, const char* message) {
    g_log_levels += level ? level : "";
    g_log_levels += ';';
    g_log_text += message ? message : "";
    g_log_text += '\n';
}

using PlatformFactoryExport = uintptr_t*(void*, uintptr_t*);

static void reset_factory_state() {
    g_factory_calls = 0;
    g_factory_ctx = nullptr;
    g_factory_out = nullptr;
    g_factory_mode = 0;
    g_log_levels.clear();
    g_log_text.clear();
}

static void test_V15_12() {
    std::fprintf(stderr, "V15-12: Platform factory pass-through\n");
    reset_state();
    reset_factory_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.fn.platform_factory",
                reinterpret_cast<void(*)(void)>(&fake_platform_factory));
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_125 = exports.find_by_ordinal<PlatformFactoryExport>(125);
    CR_CHECK(fn_125 != nullptr);

    int ctx = 0;
    uintptr_t platform = 0;
    g_factory_mode = 1;
    uintptr_t* r = fn_125(&ctx, &platform);
    CR_CHECK_EQ(g_factory_calls, 1);
    CR_CHECK(g_factory_ctx == &ctx);
    CR_CHECK(g_factory_out == &platform);
    CR_CHECK(r == &platform);
    CR_CHECK_EQ(platform, static_cast<uintptr_t>(1));
    CR_CHECK_EQ(g_log_levels, std::string("INFO;"));
    CR_CHECK(g_log_text.find("mode 1 (PC)") != std::string::npos);

    reset_factory_state();
    alignas(8) static uintptr_t steam_table[2] = {};
    g_factory_mode = reinterpret_cast<uintptr_t>(steam_table);
    platform = 0;
    r = fn_125(&ctx, &platform);
    CR_CHECK_EQ(g_factory_calls, 1);
    CR_CHECK(r == &platform);
    CR_CHECK_EQ(platform, reinterpret_cast<uintptr_t>(steam_table));
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));
    CR_CHECK(g_log_text.find("mode 0 is Steam mode; Steam mode is not supported") != std::string::npos);

    reset_factory_state();
    g_factory_mode = reinterpret_cast<uintptr_t>(steam_table) | 3;
    r = fn_125(&ctx, &platform);
    CR_CHECK(r == &platform);
    CR_CHECK_EQ(platform, reinterpret_cast<uintptr_t>(steam_table) | 3);
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));
    CR_CHECK(g_log_text.find("mode 3 is Steam mode; Steam mode is not supported") != std::string::npos);

    reset_factory_state();
    g_factory_mode = 2;
    r = fn_125(&ctx, &platform);
    CR_CHECK(r == &platform);
    CR_CHECK_EQ(platform, static_cast<uintptr_t>(2));
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));
    CR_CHECK(g_log_text.find("mode 2 is unknown") != std::string::npos);
    CR_CHECK(g_log_text.find("Steam") == std::string::npos);
}

static void test_V15_Z06() {
    std::fprintf(stderr, "V15-Z06: Platform factory unbound\n");
    reset_state();
    reset_factory_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_125 = exports.find_by_ordinal<PlatformFactoryExport>(125);
    CR_CHECK(fn_125 != nullptr);

    uintptr_t platform = 7;
    uintptr_t* r = fn_125(nullptr, &platform);
    CR_CHECK(r == &platform);
    CR_CHECK_EQ(platform, static_cast<uintptr_t>(7));
    CR_CHECK_EQ(g_factory_calls, 0);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("game.fn.platform_factory is unbound") != std::string::npos);
}

/* ── V15-13 / V15-14 / V15-Z07: Boot-path forwards ─────────────────── */

struct ForwardCall {
    int calls = 0;
    uintptr_t args[6] = {};
};
ForwardCall g_fwd[9];
uint32_t g_audio_locale_value = 0;
uintptr_t g_thread_result = 0;

enum ForwardIndex { F_PARSE, F_THREAD, F_TEXT, F_AUDIO, F_BUDGET, F_BIN, F_TASK, F_DOWN, F_UP };

constexpr intptr_t kParseResult = 0x1110;
constexpr uintptr_t kThreadHandle = 0x2230;
constexpr uint32_t kTextLocale = 6;
constexpr uint32_t kKeyDownResult = 0x15900;
constexpr intptr_t kKeyUpResult = 0x19600;

static void record(ForwardIndex i, uintptr_t a = 0, uintptr_t b = 0, uintptr_t c = 0,
                   uintptr_t d = 0, uintptr_t e = 0, uintptr_t f = 0) {
    ForwardCall& r = g_fwd[i];
    r.calls++;
    const uintptr_t v[6] = {a, b, c, d, e, f};
    for (int k = 0; k < 6; ++k) r.args[k] = v[k];
}

static uintptr_t u(const void* p) { return reinterpret_cast<uintptr_t>(p); }

static intptr_t fake_parse_launch_params(uint32_t argc, void* argv, void* params) {
    record(F_PARSE, argc, u(argv), u(params));
    return kParseResult;
}
static uintptr_t fake_begin_thread(void* security, uint32_t stack, void* start, void* arg,
                                   uint32_t flags, uint32_t* id) {
    record(F_THREAD, u(security), stack, u(start), u(arg), flags, u(id));
    return g_thread_result;
}
static uint32_t fake_text_locale(void) { record(F_TEXT); return kTextLocale; }
static uint32_t fake_audio_locale(void) { record(F_AUDIO); return g_audio_locale_value; }
static void* fake_memory_budget(void* device, void* adapter) {
    record(F_BUDGET, u(device), u(adapter));
    return adapter;
}
static void* fake_table_bin_build(void* out, uintptr_t flags, void* source) {
    record(F_BIN, u(out), flags, u(source));
    return out;
}
static void* fake_native_game_task(void* task, void* params) {
    record(F_TASK, u(task), u(params));
    return task;
}
static uint32_t fake_key_down(void* message) { record(F_DOWN, u(message)); return kKeyDownResult; }
static intptr_t fake_key_up(void* message) { record(F_UP, u(message)); return kKeyUpResult; }

static void reset_forward_state() {
    for (auto& r : g_fwd) r = ForwardCall{};
    g_audio_locale_value = 0;
    g_thread_result = kThreadHandle;
    g_log_levels.clear();
    g_log_text.clear();
}

static void bind_forwards(ol::cr::Bindings& b) {
    auto fn = [](auto* f) { return reinterpret_cast<void(*)(void)>(f); };
    b.set_fn("game.fn.parse_launch_params", fn(&fake_parse_launch_params));
    b.set_fn("game.fn.begin_thread", fn(&fake_begin_thread));
    b.set_fn("game.fn.text_locale", fn(&fake_text_locale));
    b.set_fn("game.fn.audio_locale", fn(&fake_audio_locale));
    b.set_fn("game.fn.memory_budget", fn(&fake_memory_budget));
    b.set_fn("game.fn.table_bin_build", fn(&fake_table_bin_build));
    b.set_fn("game.fn.native_game_task", fn(&fake_native_game_task));
    b.set_fn("game.fn.key_down", fn(&fake_key_down));
    b.set_fn("game.fn.key_up", fn(&fake_key_up));
}

static bool args_are(ForwardIndex i, std::initializer_list<uintptr_t> want) {
    if (g_fwd[i].calls != 1) return false;
    int k = 0;
    for (uintptr_t w : want)
        if (g_fwd[i].args[k++] != w) return false;
    return true;
}

static void test_V15_13() {
    std::fprintf(stderr, "V15-13: Boot-path ordinals forward to the game\n");
    reset_state();
    reset_forward_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind_forwards(bind);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    int a = 0, b = 0, c = 0, d = 0;
    uint32_t thread_id = 0;

    auto fn_111 = exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
    CR_CHECK(fn_111 && fn_111(3, &a, &b) == kParseResult);
    CR_CHECK(args_are(F_PARSE, {3, u(&a), u(&b)}));

    auto fn_223 = exports.find_by_ordinal<uintptr_t(void*, uint32_t, void*, void*, uint32_t, uint32_t*)>(223);
    CR_CHECK(fn_223 && fn_223(&a, 0x10000, &b, &c, 4, &thread_id) == kThreadHandle);
    CR_CHECK(args_are(F_THREAD, {u(&a), 0x10000, u(&b), u(&c), 4, u(&thread_id)}));

    auto fn_126 = exports.find_by_ordinal<uint32_t(void)>(126);
    CR_CHECK(fn_126 && fn_126() == kTextLocale);
    CR_CHECK_EQ(g_fwd[F_TEXT].calls, 1);

    auto fn_184 = exports.find_by_ordinal<void*(void*, void*)>(184);
    CR_CHECK(fn_184 && fn_184(&a, &b) == &b);
    CR_CHECK(args_are(F_BUDGET, {u(&a), u(&b)}));

    auto fn_183 = exports.find_by_ordinal<void*(void*, uintptr_t, void*)>(183);
    CR_CHECK(fn_183 && fn_183(&c, 0x18300, &d) == &c);
    CR_CHECK(args_are(F_BIN, {u(&c), 0x18300, u(&d)}));

    auto fn_108 = exports.find_by_ordinal<void*(void*, void*)>(108);
    CR_CHECK(fn_108 && fn_108(&d, &a) == &d);
    CR_CHECK(args_are(F_TASK, {u(&d), u(&a)}));

    auto fn_159 = exports.find_by_ordinal<uint32_t(void*)>(159);
    CR_CHECK(fn_159 && fn_159(&a) == kKeyDownResult);
    CR_CHECK(args_are(F_DOWN, {u(&a)}));

    auto fn_196 = exports.find_by_ordinal<intptr_t(void*)>(196);
    CR_CHECK(fn_196 && fn_196(&b) == kKeyUpResult);
    CR_CHECK(args_are(F_UP, {u(&b)}));

    CR_CHECK_EQ(g_log_levels, std::string("INFO;ERROR;ERROR;"));
}

static void test_V15_13_no_handle() {
    std::fprintf(stderr, "V15-13: Bound thread start that returns no handle\n");
    reset_state();
    reset_forward_state();
    g_thread_result = 0;

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind_forwards(bind);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    int a = 0;
    uint32_t thread_id = 0;
    auto fn_223 = exports.find_by_ordinal<uintptr_t(void*, uint32_t, void*, void*, uint32_t, uint32_t*)>(223);
    CR_CHECK(fn_223 && fn_223(nullptr, 0, &a, &a, 0, &thread_id) == 0);
    CR_CHECK_EQ(g_fwd[F_THREAD].calls, 1);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("returned no handle") != std::string::npos);
    CR_CHECK(g_log_text.find("is unbound") == std::string::npos);
}

static void test_V15_14() {
    std::fprintf(stderr, "V15-14: Audio locale range and the budget record\n");
    reset_state();
    reset_forward_state();

    ol::cr::Bindings bind = make_bindings();
    bind_forwards(bind);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_127 = exports.find_by_ordinal<uint32_t(void)>(127);
    CR_CHECK(fn_127 != nullptr);
    g_audio_locale_value = 12;
    CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(12));
    g_audio_locale_value = 13;
    CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(0));
    g_audio_locale_value = 0xFFFFFFFFu;
    CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(0));
    CR_CHECK_EQ(g_fwd[F_AUDIO].calls, 3);

    auto fn_185 = exports.find_by_ordinal<void(uint32_t*, uint32_t)>(185);
    CR_CHECK(fn_185 != nullptr);
    uint32_t record_words[5] = {1, 2, 3, 4, 5};
    fn_185(record_words, 0x42);
    CR_CHECK_EQ(record_words[0], static_cast<uint32_t>(0x42));
    CR_CHECK_EQ(record_words[1], 0xFFFFFFFFu);
    CR_CHECK_EQ(record_words[2], 0xFFFFFFFFu);
    CR_CHECK_EQ(record_words[3], 0xFFFFFFFFu);
    CR_CHECK_EQ(record_words[4], static_cast<uint32_t>(5));
    fn_185(nullptr, 0x42);
}

static void test_V15_Z07() {
    std::fprintf(stderr, "V15-Z07: Boot-path forwards unbound\n");
    reset_state();
    reset_forward_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    int a = 0;
    uint32_t id = 0;
    CR_CHECK_EQ(exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111)(1, &a, &a), static_cast<intptr_t>(0));
    CR_CHECK_EQ(exports.find_by_ordinal<uintptr_t(void*, uint32_t, void*, void*, uint32_t, uint32_t*)>(223)(
                    nullptr, 0, &a, &a, 0, &id), static_cast<uintptr_t>(0));
    CR_CHECK_EQ(exports.find_by_ordinal<uint32_t(void)>(126)(), 0xFFFFFFFFu);
    CR_CHECK_EQ(exports.find_by_ordinal<uint32_t(void)>(127)(), 0xFFFFFFFFu);
    CR_CHECK(exports.find_by_ordinal<void*(void*, void*)>(184)(&a, &a) == nullptr);
    CR_CHECK(exports.find_by_ordinal<void*(void*, uintptr_t, void*)>(183)(&a, 0, &a) == nullptr);
    CR_CHECK(exports.find_by_ordinal<void*(void*, void*)>(108)(&a, &a) == nullptr);
    CR_CHECK_EQ(exports.find_by_ordinal<uint32_t(void*)>(159)(&a), static_cast<uint32_t>(0));
    CR_CHECK_EQ(exports.find_by_ordinal<intptr_t(void*)>(196)(&a), static_cast<intptr_t>(0));

    CR_CHECK_EQ(g_log_levels, std::string("ERROR;ERROR;ERROR;ERROR;ERROR;ERROR;INFO;ERROR;ERROR;ERROR;ERROR;ERROR;"));
    for (const char* name : {"game.fn.parse_launch_params", "game.fn.begin_thread", "game.fn.text_locale",
                             "game.fn.audio_locale", "game.fn.memory_budget", "game.fn.table_bin_build",
                             "game.fn.native_game_task", "game.var.debug_disabled", "game.fn.key_down", "game.fn.key_up"})
        CR_CHECK(g_log_text.find(std::string(name) + " is unbound") != std::string::npos);
}

/* ── V15-16: Title panels and UI loaders forward to the game ──────────── */

struct PanelCall {
    int calls = 0;
    uintptr_t a = 0, b = 0, c = 0, d = 0;
};
PanelCall g_panel[12];

enum PanelIndex { P_186, P_187, P_188, P_189, P_190, P_1068, P_102, P_103, P_105, P_122 };

static void panel_record(PanelIndex i, uintptr_t a, uintptr_t b = 0, uintptr_t c = 0, uintptr_t d = 0) {
    PanelCall& r = g_panel[i];
    r.calls++;
    r.a = a; r.b = b; r.c = c; r.d = d;
}

static void fake_panel_186(void* p, void* m) { panel_record(P_186, u(p), u(m)); }
static void fake_panel_187(void* p, void* m) { panel_record(P_187, u(p), u(m)); }
static void fake_panel_188(void* p) { panel_record(P_188, u(p)); }
static void fake_panel_189(void* p) { panel_record(P_189, u(p)); }
static void fake_panel_190(void* p, void* m) { panel_record(P_190, u(p), u(m)); }
static void fake_panel_1068(void* p) { panel_record(P_1068, u(p)); }
static bool fake_load_panel(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    panel_record(P_102, a, b, c, d);
    return true;
}
static bool fake_load_controller_layout(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    panel_record(P_103, a, b, c, d);
    return false;
}
static bool fake_build_layout(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    panel_record(P_105, a, b, c, d);
    return true;
}
static void fake_excel_read_archive(uint32_t mode, void* name, void* out) {
    panel_record(P_122, mode, u(name), u(out));
}

static bool panel_is(PanelIndex i, uintptr_t a, uintptr_t b = 0, uintptr_t c = 0, uintptr_t d = 0) {
    const PanelCall& r = g_panel[i];
    return r.calls == 1 && r.a == a && r.b == b && r.c == c && r.d == d;
}

static void test_V15_16() {
    std::fprintf(stderr, "V15-16: Title panels and UI loaders forward to the game\n");
    reset_state();
    reset_forward_state();
    for (auto& r : g_panel) r = PanelCall{};

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    auto fn = [](auto* f) { return reinterpret_cast<void(*)(void)>(f); };
    bind.set_fn("game.fn.panel_186", fn(&fake_panel_186));
    bind.set_fn("game.fn.panel_187", fn(&fake_panel_187));
    bind.set_fn("game.fn.panel_188", fn(&fake_panel_188));
    bind.set_fn("game.fn.panel_189", fn(&fake_panel_189));
    bind.set_fn("game.fn.panel_190", fn(&fake_panel_190));
    bind.set_fn("game.fn.panel_1068", fn(&fake_panel_1068));
    bind.set_fn("game.slot.load_panel", fn(&fake_load_panel));
    bind.set_fn("game.slot.load_controller_layout", fn(&fake_load_controller_layout));
    bind.set_fn("game.slot.build_layout", fn(&fake_build_layout));
    bind.set_fn("game.slot.excel_read_archive", fn(&fake_excel_read_archive));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    int p = 0, m = 0;
    exports.find_by_ordinal<void(void*, void*)>(186)(&p, &m);
    CR_CHECK(panel_is(P_186, u(&p), u(&m)));
    exports.find_by_ordinal<void(void*, void*)>(187)(&m, &p);
    CR_CHECK(panel_is(P_187, u(&m), u(&p)));
    exports.find_by_ordinal<void(void*)>(188)(&p);
    CR_CHECK(panel_is(P_188, u(&p)));
    exports.find_by_ordinal<void(void*)>(189)(&m);
    CR_CHECK(panel_is(P_189, u(&m)));
    exports.find_by_ordinal<void(void*, void*)>(190)(&p, &m);
    CR_CHECK(panel_is(P_190, u(&p), u(&m)));
    exports.find_by_ordinal<void(void*)>(1068)(&p);
    CR_CHECK(panel_is(P_1068, u(&p)));

    CR_CHECK(exports.find_by_ordinal<bool(intptr_t, intptr_t, intptr_t, intptr_t)>(102)(1, 2, 3, 4));
    CR_CHECK(panel_is(P_102, 1, 2, 3, 4));
    CR_CHECK(!exports.find_by_ordinal<bool(intptr_t, intptr_t, intptr_t, intptr_t)>(103)(5, 6, 7, 8));
    CR_CHECK(panel_is(P_103, 5, 6, 7, 8));
    CR_CHECK(exports.find_by_ordinal<bool(intptr_t, intptr_t, intptr_t, intptr_t)>(105)(9, 10, 11, 12));
    CR_CHECK(panel_is(P_105, 9, 10, 11, 12));

    exports.find_by_ordinal<void(uint32_t, void*, void*)>(122)(1, &p, &m);
    CR_CHECK(panel_is(P_122, 1, u(&p), u(&m)));
    CR_CHECK(g_log_levels.empty());

    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable unbound;
    ol_cr_register_noname(unbound.get(), bare.get());
    unbound.find_by_ordinal<void(void*, void*)>(186)(&p, &m);
    unbound.find_by_ordinal<void(void*)>(1068)(&p);
    CR_CHECK(!unbound.find_by_ordinal<bool(intptr_t, intptr_t, intptr_t, intptr_t)>(102)(1, 2, 3, 4));
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;ERROR;"));
    CR_CHECK(g_log_text.find("game.fn.panel_186 is unbound") != std::string::npos);
    CR_CHECK(g_log_text.find("game.fn.panel_1068 is unbound") != std::string::npos);

    g_log_levels.clear();
    g_log_text.clear();
    unbound.find_by_ordinal<void(void*, void*)>(186)(&p, &m);
    unbound.find_by_ordinal<void(void*, void*)>(187)(&m, &p);
    unbound.find_by_ordinal<void(void*)>(188)(&p);
    unbound.find_by_ordinal<void(void*)>(189)(&m);
    unbound.find_by_ordinal<void(void*, void*)>(190)(&p, &m);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;ERROR;ERROR;ERROR;ERROR;"));
    const char* const names[] = {"MainMenuPanelHook186", "MainMenuPanelHook187", "MainMenuPanelHook188",
                                 "ControllerOverlayHook189", "ControllerOverlayHook190"};
    for (uint32_t i = 0; i < 5; ++i) {
        CR_CHECK(unbound.find_by_name<void(void)>(names[i]) ==
                 unbound.find_by_ordinal<void(void)>(186 + i));
        const std::string line = std::string(names[i]) + ": game.fn.panel_" + std::to_string(186 + i) + " is unbound";
        CR_CHECK(g_log_text.find(line) != std::string::npos);
    }
}

/* ── V15-18 / V15-Z09: String file loader (ordinal 161) ─────────────── */

int g_string_file_calls = 0;
const char* g_string_file_path = nullptr;
uint32_t g_string_file_set = 0;
bool g_string_file_result = false;

static bool fake_load_string_file(const char* path, uint8_t set) {
    ++g_string_file_calls;
    g_string_file_path = path;
    g_string_file_set = set;
    return g_string_file_result;
}

static void test_V15_18() {
    std::fprintf(stderr, "V15-18: String file loader forwards to the game\n");
    reset_state();
    g_string_file_calls = 0;
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.slot.load_string_file", reinterpret_cast<void(*)(void)>(&fake_load_string_file));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto load = exports.find_by_ordinal<bool(const char*, uint8_t)>(161);
    CR_CHECK(load == exports.find_by_name<bool(const char*, uint8_t)>("LoadStringFile"));

    static const char kAlt[] = "data/local/lng/strings-legacy/mercenaries.json";
    static const char kMain[] = "data/local/lng/strings/mercenaries.json";
    g_string_file_result = true;
    CR_CHECK(load(kAlt, 1));
    CR_CHECK_EQ(g_string_file_calls, 1);
    CR_CHECK(g_string_file_path == kAlt);
    CR_CHECK_EQ(g_string_file_set, 1u);

    g_string_file_result = false;
    CR_CHECK(!load(kMain, 0));
    CR_CHECK_EQ(g_string_file_calls, 2);
    CR_CHECK(g_string_file_path == kMain);
    CR_CHECK_EQ(g_string_file_set, 0u);
    CR_CHECK(g_log_levels.empty());
}

static void test_V15_Z09() {
    std::fprintf(stderr, "V15-Z09: String file loader unbound\n");
    reset_state();
    g_string_file_calls = 0;
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK(!exports.find_by_ordinal<bool(const char*, uint8_t)>(161)("data/local/lng/strings/ui.json", 0));
    CR_CHECK_EQ(g_string_file_calls, 0);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("LoadStringFile: game.slot.load_string_file is unbound") != std::string::npos);
}

/* ── V15-17: TXT "Expansion" row test (ordinal 1344) ───────────────────── */

extern "C" uint32_t ol_cr_noname_1344_row_check(const char* cursor, const void* reader);
#if defined(_MSC_VER)
extern "C" uint32_t ol_cr_noname_1344_call_with_rsi(void* entry, const char* cursor, const void* reader);
#endif

struct FakeTxtReader {
    const char* base = nullptr;
    size_t size = 0;
    uint8_t reserved[0x14] = {};
    uint32_t column_count = 0;
};
static_assert(offsetof(FakeTxtReader, column_count) == 0x24, "game TXT reader layout");

static FakeTxtReader reader_for(const std::string& text, uint32_t columns) {
    FakeTxtReader r;
    r.base = text.data();
    r.size = text.size();
    r.column_count = columns;
    return r;
}

static void test_V15_17() {
    std::fprintf(stderr, "V15-17: TXT Expansion row test (ordinal 1344)\n");
    using namespace std::string_literals;
    const std::string plain = "Name\0Value\0"s "Expansion\0\0"s "Sword\0\0"s;
    FakeTxtReader r = reader_for(plain, 2);
    const char* row1 = plain.data() + 11;
    const char* row2 = plain.data() + 22;
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(row1, &r), 0u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(row2, &r), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(plain.data(), &r), 1u);

    CR_CHECK_EQ(ol_cr_noname_1344_row_check(nullptr, &r), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(row1, nullptr), 1u);
    FakeTxtReader no_base = r;
    no_base.base = nullptr;
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(row1, &no_base), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(plain.data() + plain.size(), &r), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(plain.data() - 1, &r), 1u);

    const std::string at_base = "Expansion\0x\0"s;
    FakeTxtReader rb = reader_for(at_base, 1);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(at_base.data(), &rb), 0u);

    const std::string commented = "*note\0Name\0"s "Expansion\0Expansion\0"s "x\0Expansion\0"s;
    FakeTxtReader rc = reader_for(commented, 2);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(commented.data() + 11, &rc), 0u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(commented.data() + 31, &rc), 0u);
    rc.column_count = 1;
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(commented.data() + 11, &rc), 1u);
    rc.column_count = 0;
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(commented.data() + 11, &rc), 1u);

    const std::string all_comment = "*a\0*b\0"s "Expansion\0Expansion\0"s;
    FakeTxtReader ra = reader_for(all_comment, 2);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(all_comment.data() + 6, &ra), 1u);

    const std::string prefix = "Name\0"s "Expansions\0"s "Expansio\0"s;
    FakeTxtReader rp = reader_for(prefix, 1);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(prefix.data() + 5, &rp), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(prefix.data() + 16, &rp), 1u);

    const std::string newline = "Name\0"s "Expansion\n"s;
    FakeTxtReader rn = reader_for(newline, 1);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(newline.data() + 5, &rn), 1u);
    const std::string unterminated = "Name\0"s "Expansion"s;
    FakeTxtReader ru = reader_for(unterminated, 1);
    CR_CHECK_EQ(ol_cr_noname_1344_row_check(unterminated.data() + 5, &ru), 1u);

    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK(exports.find_by_name<void(void)>("TxtExpansionRowTest") ==
             exports.find_by_ordinal<void(void)>(1344));
#if defined(_MSC_VER)
    auto* entry = exports.find_by_ordinal<uint32_t(void)>(1344);
    CR_CHECK(entry != nullptr);
    void* entry_ptr = reinterpret_cast<void*>(entry);
    CR_CHECK_EQ(ol_cr_noname_1344_call_with_rsi(entry_ptr, row1, &r), 0u);
    CR_CHECK_EQ(ol_cr_noname_1344_call_with_rsi(entry_ptr, row2, &r), 1u);
    CR_CHECK_EQ(ol_cr_noname_1344_call_with_rsi(entry_ptr, row1, nullptr), 1u);
#else
    auto* check = exports.find_by_ordinal<uint32_t(const char*, const void*)>(1344);
    CR_CHECK(check != nullptr);
    CR_CHECK_EQ(check(row1, &r), 0u);
    CR_CHECK_EQ(check(row2, &r), 1u);
#endif
}

/* ── V15-15 / V15-Z08: Archive-manager storage selection (ordinal 168) ── */

constexpr intptr_t kReqBuildInfo = 0x10;
constexpr intptr_t kReqDataPath = 0x30;
constexpr intptr_t kReqAppIdBacked = 0x50;
constexpr intptr_t kReqStaticConfig = 0x51;

struct FakeRequest {
    alignas(8) uint8_t bytes[0x60] = {};
    std::string build_info;
    std::string data_path;

    void set_paths(const std::string& info, const std::string& data) {
        build_info = info;
        data_path = data;
        const char* p = build_info.c_str();
        size_t n = build_info.size();
        std::memcpy(bytes + kReqBuildInfo, &p, sizeof(p));
        std::memcpy(bytes + kReqBuildInfo + 8, &n, sizeof(n));
        p = data_path.c_str();
        n = data_path.size();
        std::memcpy(bytes + kReqDataPath, &p, sizeof(p));
        std::memcpy(bytes + kReqDataPath + 8, &n, sizeof(n));
    }
};

int g_archive_init_calls = 0;
uint8_t g_seen_app_id = 0xEE;
uint8_t g_seen_static = 0xEE;

static intptr_t fake_archive_init(intptr_t request, intptr_t, intptr_t, intptr_t) {
    g_archive_init_calls++;
    const auto* r = reinterpret_cast<const uint8_t*>(request);
    g_seen_app_id = r[kReqAppIdBacked];
    g_seen_static = r[kReqStaticConfig];
    return 1;
}

using ArchiveInitExport = intptr_t(intptr_t, intptr_t, intptr_t, intptr_t);

static ArchiveInitExport* archive_init_export(ol::cr::ExportTable& exports, bool bind_fields,
                                              const char* fn_bound_field = nullptr) {
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.slot.casc_archive_init", reinterpret_cast<void(*)(void)>(&fake_archive_init));
    if (bind_fields) {
        bind.set_field("game.field.archive_request.build_info_path", kReqBuildInfo);
        bind.set_field("game.field.archive_request.data_path", kReqDataPath);
        bind.set_field("game.field.archive_request.app_id_backed", kReqAppIdBacked);
        bind.set_field("game.field.archive_request.static_config", kReqStaticConfig);
    }
    if (fn_bound_field) bind.set_fn(fn_bound_field, reinterpret_cast<void(*)(void)>(&fake_archive_init));
    ol_cr_register_noname(exports.get(), bind.get());
    return exports.find_by_ordinal<ArchiveInitExport>(168);
}

static void reset_archive_state() {
    g_archive_init_calls = 0;
    g_seen_app_id = 0xEE;
    g_seen_static = 0xEE;
    g_log_levels.clear();
    g_log_text.clear();
}

static void test_V15_15() {
    std::fprintf(stderr, "V15-15: Archive-manager storage selection\n");
    reset_state();
    reset_archive_state();
    ol::cr::ExportTable exports;
    auto fn_168 = archive_init_export(exports, true);
    CR_CHECK(fn_168 != nullptr);

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("ol_v15_15_" + std::to_string(reinterpret_cast<uintptr_t>(&root)));
    const fs::path plain = root / "plain" / "data";
    const fs::path with_config = root / "config" / "data";
    const fs::path with_dir = root / "dir" / "data";
    std::error_code ec;
    fs::create_directories(plain, ec);
    fs::create_directories(with_config, ec);
    fs::create_directories(with_dir / ".build.config", ec);
    std::ofstream(with_config / ".build.config") << "x";

    FakeRequest req;
    req.set_paths("c:/game/.Build.Info", plain.generic_string());
    req.bytes[kReqStaticConfig] = 1;
    CR_CHECK_EQ(fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0), static_cast<intptr_t>(1));
    CR_CHECK_EQ(g_archive_init_calls, 1);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(0));
    CR_CHECK_EQ(req.bytes[kReqAppIdBacked], static_cast<uint8_t>(1));
    CR_CHECK_EQ(req.bytes[kReqStaticConfig], static_cast<uint8_t>(0));
    CR_CHECK(g_log_text.find("app-id backed (no static build config)") != std::string::npos);

    reset_archive_state();
    req = FakeRequest{};
    req.set_paths("c:/game/.build.info", with_config.generic_string() + "/");
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(1));
    CR_CHECK_EQ(req.bytes[kReqAppIdBacked], static_cast<uint8_t>(0));
    CR_CHECK_EQ(req.bytes[kReqStaticConfig], static_cast<uint8_t>(1));

    reset_archive_state();
    req = FakeRequest{};
    req.set_paths("c:/game/.build.info", with_dir.generic_string());
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(0));

    reset_archive_state();
    req = FakeRequest{};
    req.set_paths("c:/game/build.cfg", plain.generic_string());
    req.bytes[kReqStaticConfig] = 1;
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_archive_init_calls, 1);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(0));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(1));
    CR_CHECK(g_log_levels.empty());

    fs::remove_all(root, ec);
}

static void test_V15_15_data_path_length() {
    std::fprintf(stderr, "V15-15: Archive-manager data path length limit\n");
    reset_state();
    reset_archive_state();
    ol::cr::ExportTable exports;
    auto fn_168 = archive_init_export(exports, true);
    CR_CHECK(fn_168 != nullptr);

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("ol_v15_15l_" + std::to_string(reinterpret_cast<uintptr_t>(&root)));
    std::error_code ec;
    fs::create_directories(root / "data", ec);
    std::ofstream(root / "data" / ".build.config") << "x";

    constexpr size_t kLongest = 1009;
    std::string prefix = root.generic_string();
    const std::string tail = "/data";
    while (prefix.size() + tail.size() + 2 <= kLongest) prefix += "/.";
    if (prefix.size() + tail.size() < kLongest) prefix += "/";
    const std::string path = prefix + tail;
    CR_CHECK_EQ(path.size(), kLongest);

    FakeRequest req;
#if !defined(_WIN32)
    /* Windows without long-path support can't open a path this long, so only the
       rejection half below runs there. */
    req.set_paths("c:/game/.build.info", path);
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(1));

    reset_archive_state();
    req = FakeRequest{};
#endif
    req.set_paths("c:/game/.build.info", prefix + "/" + tail);
    CR_CHECK_EQ(req.data_path.size(), kLongest + 1);
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(0));

    fs::remove_all(root, ec);
}

static void test_V15_Z08_wrong_kind() {
    std::fprintf(stderr, "V15-Z08: Archive-manager request field bound as a function\n");
    reset_state();
    reset_archive_state();
    ol::cr::ExportTable exports;
    auto fn_168 = archive_init_export(exports, true, "game.field.archive_request.data_path");
    CR_CHECK(fn_168 != nullptr);

    FakeRequest req;
    req.set_paths("c:/game/.build.info", "c:/game/data");
    req.bytes[kReqStaticConfig] = 1;
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_archive_init_calls, 1);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(0));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("archive request fields are unbound") != std::string::npos);
}

static void test_V15_Z08() {
    std::fprintf(stderr, "V15-Z08: Archive-manager request fields unbound\n");
    reset_state();
    reset_archive_state();
    ol::cr::ExportTable exports;
    auto fn_168 = archive_init_export(exports, false);
    CR_CHECK(fn_168 != nullptr);

    FakeRequest req;
    req.set_paths("c:/game/.build.info", "c:/game/data");
    req.bytes[kReqStaticConfig] = 1;
    fn_168(reinterpret_cast<intptr_t>(req.bytes), 0, 0, 0);
    CR_CHECK_EQ(g_archive_init_calls, 1);
    CR_CHECK_EQ(g_seen_app_id, static_cast<uint8_t>(0));
    CR_CHECK_EQ(g_seen_static, static_cast<uint8_t>(1));
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("archive request fields are unbound") != std::string::npos);
}

/* ── V15-19 / V15-Z01: CASC and archive forwards (165, 166, 179, 181, 133, 134, 160) ── */

struct CascForwardCall {
    int calls = 0;
    intptr_t args[4] = {};
};

CascForwardCall g_casc_calls[4];
int g_archive_calls[3] = {};
const char* g_archive_last[3] = {};
int g_archive_objects[3] = {};

template <int I>
static intptr_t fake_casc_slot(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    g_casc_calls[I].calls++;
    g_casc_calls[I].args[0] = a;
    g_casc_calls[I].args[1] = b;
    g_casc_calls[I].args[2] = c;
    g_casc_calls[I].args[3] = d;
    return 0x100 + I;
}

template <int I>
static void* fake_archive_slot(const char* path) {
    g_archive_calls[I]++;
    g_archive_last[I] = path;
    return &g_archive_objects[I];
}

/* 133 and 134: the flag is captured as the low byte the game writes. */
struct ArchiveFlagCall {
    int calls = 0;
    const char* path = nullptr;
    uint8_t flag8 = 0;
};
ArchiveFlagCall g_archive_133;
ArchiveFlagCall g_archive_134;
int g_archive_flag_objects[2] = {};

static void* fake_archive_open_flag(const char* path, uint8_t flag) {
    g_archive_133.calls++;
    g_archive_133.path = path;
    g_archive_133.flag8 = flag;
    return &g_archive_flag_objects[0];
}

static void* fake_archive_lookup_flag(const char* name, uint8_t flag) {
    g_archive_134.calls++;
    g_archive_134.path = name;
    g_archive_134.flag8 = flag;
    return &g_archive_flag_objects[1];
}

struct CascForwardCase {
    int ordinal;
    const char* slot;
};

constexpr CascForwardCase kCascForwards[] = {
    {165, "game.slot.casc_file_manager"},
    {166, "game.slot.casc_prefetch_summary"},
    {179, "game.slot.casc_tvfs_parse"},
    {181, "game.slot.casc_open_tact"},
};

constexpr CascForwardCase kArchiveForwards[] = {
    {133, "game.slot.archive_open"},
    {134, "game.slot.archive_lookup"},
    {160, "game.slot.archive_open_logged"},
};

static void reset_casc_forward_state() {
    for (auto& c : g_casc_calls) c = CascForwardCall{};
    for (int i = 0; i < 3; ++i) {
        g_archive_calls[i] = 0;
        g_archive_last[i] = nullptr;
    }
    g_log_levels.clear();
    g_log_text.clear();
}

static void test_V15_19() {
    std::fprintf(stderr, "V15-19: CASC and archive wrappers forward to their game slots\n");
    reset_state();
    reset_casc_forward_state();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn(kCascForwards[0].slot, reinterpret_cast<void(*)(void)>(&fake_casc_slot<0>));
    bind.set_fn(kCascForwards[1].slot, reinterpret_cast<void(*)(void)>(&fake_casc_slot<1>));
    bind.set_fn(kCascForwards[2].slot, reinterpret_cast<void(*)(void)>(&fake_casc_slot<2>));
    bind.set_fn(kCascForwards[3].slot, reinterpret_cast<void(*)(void)>(&fake_casc_slot<3>));
    bind.set_fn(kArchiveForwards[2].slot, reinterpret_cast<void(*)(void)>(&fake_archive_slot<2>));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    for (int i = 0; i < 4; ++i) {
        auto fn = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t)>(kCascForwards[i].ordinal);
        CR_CHECK(fn != nullptr);
        CR_CHECK_EQ(fn(11 + i, 22, 33, 44), static_cast<intptr_t>(0x100 + i));
        CR_CHECK_EQ(g_casc_calls[i].calls, 1);
        CR_CHECK_EQ(g_casc_calls[i].args[0], static_cast<intptr_t>(11 + i));
        CR_CHECK_EQ(g_casc_calls[i].args[1], static_cast<intptr_t>(22));
        CR_CHECK_EQ(g_casc_calls[i].args[2], static_cast<intptr_t>(33));
        CR_CHECK_EQ(g_casc_calls[i].args[3], static_cast<intptr_t>(44));
    }

    static const char kPath[] = "data/global/excel/levels.txt";
    /* Only 160 keeps the one-argument shape; 133 and 134 have their own test below. */
    {
        auto fn = exports.find_by_ordinal<void*(const char*)>(160);
        CR_CHECK(fn != nullptr);
        CR_CHECK(fn(kPath) == &g_archive_objects[2]);
        CR_CHECK_EQ(g_archive_calls[2], 1);
        CR_CHECK(g_archive_last[2] == kPath);
    }
    CR_CHECK(g_log_levels.empty());
}

static void test_V15_Z01() {
    std::fprintf(stderr, "V15-Z01: CASC and archive wrappers with null game slots\n");
    reset_state();
    reset_casc_forward_state();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    for (const auto& c : kCascForwards) {
        auto fn = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t)>(c.ordinal);
        CR_CHECK(fn != nullptr);
        CR_CHECK_EQ(fn(1, 2, 3, 4), static_cast<intptr_t>(0));
    }
    for (const auto& c : kArchiveForwards) {
        auto fn = exports.find_by_ordinal<void*(const char*, uint64_t)>(c.ordinal);
        CR_CHECK(fn != nullptr);
        CR_CHECK(fn("data/global/ui.dc6", 0) == nullptr);
    }

    CR_CHECK_EQ(g_log_levels, std::string("ERROR;ERROR;ERROR;ERROR;ERROR;ERROR;ERROR;"));
    for (const char* line : {"CASCFileManager: game.slot.casc_file_manager is unbound",
                             "CASCPrefetchSummary: game.slot.casc_prefetch_summary is unbound",
                             "CASCTVFSParse: game.slot.casc_tvfs_parse is unbound",
                             "CASCOpenTactPath: game.slot.casc_open_tact is unbound",
                             "TLSArchiveOpen: game.slot.archive_open is unbound",
                             "ArchiveLookup: game.slot.archive_lookup is unbound",
                             "ArchiveOpenLogged: game.slot.archive_open_logged is unbound"})
        CR_CHECK(g_log_text.find(line) != std::string::npos);

    g_log_levels.clear();
    CR_CHECK_EQ(exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t)>(172)(1, 2, 3, 4),
                static_cast<intptr_t>(0));
    CR_CHECK(g_log_levels.empty());
}

/* ── V15-Z03: MainInit (ordinal 100) forwards (int32, void*, void*) to the client main loop and returns its status ── */

struct MainLoopCall {
    int calls = 0;
    int32_t a = 0;
    void* b = nullptr;
    void* c = nullptr;
    int32_t result = 0;
};
static MainLoopCall g_main_loop;

static int32_t fake_client_main_loop(int32_t a, void* b, void* c) {
    g_main_loop.calls++;
    g_main_loop.a = a;
    g_main_loop.b = b;
    g_main_loop.c = c;
    return g_main_loop.result;
}

static void test_V15_Z03() {
    std::fprintf(stderr, "V15-Z03: MainInit forwards (int32, void*, void*) and returns the main loop's exit status\n");
    reset_state();
    g_main_loop = MainLoopCall{};
    reset_casc_forward_state();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.fn.client_main_loop", reinterpret_cast<void(*)(void)>(&fake_client_main_loop));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    /* The first argument is 32 bits: its upper register half is garbage and must not reach the main loop. */
    auto fn_100 = exports.find_by_ordinal<int32_t(uint64_t, void*, void*)>(100);
    CR_CHECK(fn_100 != nullptr);

    int b = 0, c = 0;
    g_main_loop.result = 123456;
    CR_CHECK_EQ(fn_100(0xDEADBEEFFFFFFFF9ULL, &b, &c), static_cast<int32_t>(123456));
    CR_CHECK_EQ(g_main_loop.calls, 1);
    CR_CHECK_EQ(g_main_loop.a, static_cast<int32_t>(-7));
    CR_CHECK(g_main_loop.b == &b);
    CR_CHECK(g_main_loop.c == &c);
    CR_CHECK_EQ(g_init_stage_calls, 1);
    CR_CHECK_EQ(g_last_init_stage, std::string("MainInit"));

    /* The exit status passes through unchanged, including a negative one. */
    g_main_loop.result = -3;
    CR_CHECK_EQ(fn_100(0xCAFEF00D00000000ULL, nullptr, &c), static_cast<int32_t>(-3));
    CR_CHECK_EQ(g_main_loop.calls, 2);
    CR_CHECK_EQ(g_main_loop.a, static_cast<int32_t>(0));
    CR_CHECK(g_main_loop.b == nullptr);
    CR_CHECK(g_main_loop.c == &c);

    /* Unbound anyway (a host refuses to attach without it): neutral result and an ERROR line. */
    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    g_log_levels.clear();
    g_log_text.clear();
    CR_CHECK_EQ(bare_exports.find_by_ordinal<int32_t(int32_t, void*, void*)>(100)(5, &b, &c), static_cast<int32_t>(0));
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("MainInit: game.fn.client_main_loop is unbound") != std::string::npos);
}

/* ── ABI fix 1: 133 and 134 take (const char*, bool) and return the slot's pointer unchanged ── */

static void test_abi_133_134() {
    std::fprintf(stderr, "ABI-133/134: the byte flag reaches the game slot with its low byte intact\n");
    reset_state();
    reset_casc_forward_state();
    g_archive_133 = ArchiveFlagCall{};
    g_archive_134 = ArchiveFlagCall{};
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.slot.archive_open", reinterpret_cast<void(*)(void)>(&fake_archive_open_flag));
    bind.set_fn("game.slot.archive_lookup", reinterpret_cast<void(*)(void)>(&fake_archive_lookup_flag));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    static const char kPath[] = "data/global/excel/levels.txt";

    /* The game writes only the low byte of the 133 and 134 flags; the upper register bits are garbage. */
    auto fn_133 = exports.find_by_ordinal<void*(const char*, uint64_t)>(133);
    CR_CHECK(fn_133 != nullptr);
    CR_CHECK(fn_133(kPath, 0xDEADBEEFCAFEBA01ULL) == &g_archive_flag_objects[0]);
    CR_CHECK_EQ(g_archive_133.calls, 1);
    CR_CHECK(g_archive_133.path == kPath);
    CR_CHECK_EQ(g_archive_133.flag8, static_cast<uint8_t>(1));
    CR_CHECK(fn_133(kPath, 0xDEADBEEFCAFEBA00ULL) == &g_archive_flag_objects[0]);
    CR_CHECK_EQ(g_archive_133.flag8, static_cast<uint8_t>(0));
    CR_CHECK_EQ(g_archive_133.calls, 2);

    auto fn_134 = exports.find_by_ordinal<void*(const char*, uint64_t)>(134);
    CR_CHECK(fn_134 != nullptr);
    CR_CHECK(fn_134(kPath, 0xDEADBEEFCAFEBA01ULL) == &g_archive_flag_objects[1]);
    CR_CHECK_EQ(g_archive_134.calls, 1);
    CR_CHECK(g_archive_134.path == kPath);
    CR_CHECK_EQ(g_archive_134.flag8, static_cast<uint8_t>(1));
    CR_CHECK(fn_134(kPath, 0xDEADBEEFCAFEBA00ULL) == &g_archive_flag_objects[1]);
    CR_CHECK_EQ(g_archive_134.flag8, static_cast<uint8_t>(0));
    CR_CHECK_EQ(g_archive_134.calls, 2);

    CR_CHECK(g_log_levels.empty());
}

/* ── 1135 texture array creation ─────────────────────────────────────── */

struct TextureArrayCall {
    int calls = 0;
    void** out = nullptr;
    void* name = nullptr;
    const char* const* names = nullptr;
    uint32_t count = 0;
    bool result = false;
};
static TextureArrayCall g_tex_array;
static std::vector<void*> g_tex_array_released;

static void fake_texture_array_release(void* p) { g_tex_array_released.push_back(p); }

static bool fake_texture_array(void** out, void* name, const char* const* names, uint32_t count) {
    g_tex_array.calls++;
    g_tex_array.out = out;
    g_tex_array.name = name;
    g_tex_array.names = names;
    g_tex_array.count = count;
    return g_tex_array.result;
}

static void test_1135_forwards_all_arguments() {
    std::fprintf(stderr, "1135: texture array arguments and result forwarded\n");
    reset_state();
    g_tex_array = TextureArrayCall{};
    g_tex_array_released.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.slot.query_1135",
                reinterpret_cast<void(*)(void)>(&fake_texture_array));
    bind.set_fn("game.slot.release_1135",
                reinterpret_cast<void(*)(void)>(&fake_texture_array_release));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<bool(void**, void*, const char* const*, uint32_t, uint8_t)>(1135);
    CR_CHECK(fn != nullptr);

    void* handle = reinterpret_cast<void*>(uintptr_t{0x1234});
    char name[16] = "array";
    const char* names[2] = {"a", "b"};
    g_tex_array.result = true;
    CR_CHECK(fn(&handle, name, names, 2, 1));
    CR_CHECK_EQ(g_tex_array.calls, 1);
    CR_CHECK(g_tex_array.out == &handle);
    CR_CHECK(g_tex_array.name == static_cast<void*>(name));
    CR_CHECK(g_tex_array.names == names);
    CR_CHECK_EQ(g_tex_array.count, uint32_t{2});

    CR_CHECK(g_tex_array_released.empty());

    /* A failed build reports false, clears the slot and releases what was in it. */
    g_tex_array.result = false;
    CR_CHECK(!fn(&handle, name, names, 2, 0));
    CR_CHECK(handle == nullptr);
    CR_CHECK(g_tex_array_released ==
             std::vector<void*>{reinterpret_cast<void*>(uintptr_t{0x1234})});

    /* A failed build with an empty slot releases nothing. */
    g_tex_array_released.clear();
    CR_CHECK(!fn(&handle, name, names, 2, 0));
    CR_CHECK(handle == nullptr);
    CR_CHECK(g_tex_array_released.empty());
}

/* ── Export count verification ───────────────────────────────────────── */

static void test_export_count() {
    std::fprintf(stderr, "Export count verification\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    CR_CHECK_EQ(exports.count(), static_cast<size_t>(150));
}

} /* anonymous namespace */

int main() {
    test_export_count();
    test_V15_01();
    test_118_forwards_float();
    test_V15_02();
    test_V15_03();
    test_V15_04();
    test_V15_05();
    test_V15_06();
    test_V15_07();
    test_V15_08();
    test_V15_09();
    test_V15_10();
    test_V15_11();
    test_V15_12();
    test_V15_13();
    test_V15_13_no_handle();
    test_V15_14();
    test_V15_15();
    test_V15_16();
    test_V15_17();
    test_V15_18();
    test_V15_19();
    test_V15_15_data_path_length();
    test_V15_Z01();
    test_abi_133_134();
    test_V15_Z02();
    test_V15_Z03();
    test_V15_Z04();
    test_V15_Z05();
    test_V15_Z06();
    test_V15_Z07();
    test_V15_Z08();
    test_V15_Z08_wrong_kind();
    test_V15_Z09();
    test_1135_forwards_all_arguments();

    std::fprintf(stderr, "\n%d/%d passed\n",
                 cr_test::g_tests_run - cr_test::g_tests_failed,
                 cr_test::g_tests_run);

    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
