/*
 * test_noname.cpp — Synthetic test vectors for group 15 (NONAME, 141 exports).
 *
 * The vectors from docs/specs/d2rcore-compat/noname.md §17.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "noname_types.h"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_seam.h"
#include "stash_state.hpp"
#include "../../src/tables/tables_internal.h"
#include "../../../../core/include/openloader_internal/plugin_strings.h"

#include <array>
#include <atomic>
#include <chrono>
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
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

extern "C" void ol_cr_register_noname(ol_cr_export_table_t* exports,
                                      const ol_cr_bindings_t* bindings);
extern "C" void ol_cr_register_stash(ol_cr_export_table_t* exports,
                                     const ol_cr_bindings_t* bindings);
extern "C" void ol_cr_noname_reset_for_tests(void);

namespace {

int32_t g_launch_extra_tabs = 0;
void* fake_launch_parameters() { return &g_launch_extra_tabs; }
int32_t fake_add_shared_tabs() { return 3; }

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
bool g_tls_capture_ok = true;

/* Core state storage */
intptr_t g_stored_state_a = 0;
intptr_t g_stored_state_b = 0;
bool g_stored_state_flag = false;
bool g_ui_combined_state = false;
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

static void* const* g_write_original_handle = nullptr;

static uint32_t fake_write_original(void* const* handle, const void* /*buffer*/,
                                    uint32_t /*size*/, uint32_t* /*written*/) {
    g_write_original_calls++;
    g_write_original_handle = handle;
    return 5;
}

static void* fake_host_param_original(void* /*ctx*/, const char* param,
                                      intptr_t /*extra*/) {
    g_host_param_received = param;
    return nullptr;
}

// Ordinals 1047, 1051 and 1052: widget comes in r9 (from rsi/rbp/rdi), Unit* in p1 (rcx).
static int g_local_player = 0;
static intptr_t g_checked_unit = 0;
static int g_check_calls = 0;

static bool fake_check_inventory_page(intptr_t unit) {
    ++g_check_calls;
    g_checked_unit = unit;
    return unit == reinterpret_cast<intptr_t>(&g_local_player);
}

static int g_bound_widget = 0;
static int g_native_while_bound_widget = 0;
static int g_orphan_widget = 0;
static void* g_classified_widget = nullptr;
static void* g_classified_out = nullptr;
static int g_classify_calls = 0;

static uint32_t fake_classify_grid_widget(void* widget, void* out) {
    ++g_classify_calls;
    g_classified_widget = widget;
    g_classified_out = out;
    if (widget == &g_bound_widget) return 1u;
    if (widget == &g_native_while_bound_widget) return 2u;
    if (widget == &g_orphan_widget) return 3u;
    return 0u;
}

struct InventoryGridCall {
    int calls = 0;
    intptr_t p1 = 0;
    uint32_t page = 0;
    uint8_t flag = 0;
};
static InventoryGridCall g_grid_call;

static uint32_t fake_inventory_grid(intptr_t p1, uint32_t page, uint8_t flag) {
    ++g_grid_call.calls;
    g_grid_call.p1 = p1;
    g_grid_call.page = page;
    g_grid_call.flag = flag;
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
    g_tls_capture_ok = true;
    g_tls_capture_handle = nullptr;
    g_tls_capture_buffer = nullptr;
    g_tls_capture_limit = 0;
    g_tls_capture_offset = 0;
    g_stored_state_a = 0;
    g_stored_state_b = 0;
    g_stored_state_flag = false;
    g_ui_combined_state = false;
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
             reinterpret_cast<void(*)(void)>(&fake_check_inventory_page));
    b.set_fn("svc.panel.classify_grid_widget",
             reinterpret_cast<void(*)(void)>(&fake_classify_grid_widget));
    b.set_fn("core.fn.dbg_queue_take_dropped",
             reinterpret_cast<void(*)(void)>(&fake_dbg_take_dropped));
    b.set_fn("core.fn.dbg_queue_pop_oldest",
             reinterpret_cast<void(*)(void)>(&fake_dbg_pop_oldest));
    b.set_fn("core.fn.console_print_line",
             reinterpret_cast<void(*)(void)>(&fake_console_print_line));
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
    b.set_var("core.tls.capture_ok", &g_tls_capture_ok);

    /* core state storage */
    b.set_var("core.stored_state_a", &g_stored_state_a);
    b.set_var("core.stored_state_b", &g_stored_state_b);
    b.set_var("core.stored_state_flag", &g_stored_state_flag);
    b.set_var("core.ui_combined_state", &g_ui_combined_state);
    b.set_var("core.host_override_string", const_cast<char*>(g_host_override_string));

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
        uint32_t(void* const*, const void*, uint32_t, uint32_t*)>(219);
    CR_CHECK(fn_219 != nullptr);

    int os_handle = 42;
    int other_handle = 43;
    void* handle = &os_handle;
    void* other = &other_handle;
    uint8_t buffer[256] = {};

    g_tls_capture_mode = true;
    g_tls_capture_handle = &os_handle;
    g_tls_capture_buffer = buffer;
    g_tls_capture_limit = 256;
    g_tls_capture_offset = 0;

    uint8_t data[100];
    std::memset(data, 0xAB, sizeof(data));
    uint32_t written = 999;

    /* The captured value is what the argument points at, and success is 0 */
    CR_CHECK_EQ(fn_219(&handle, data, 100, &written), 0u);
    CR_CHECK_EQ(written, 100u);
    CR_CHECK_EQ(g_tls_capture_offset, 100u);
    CR_CHECK_EQ(buffer[99], static_cast<uint8_t>(0xAB));
    CR_CHECK_EQ(g_write_original_calls, 0);
    CR_CHECK(g_tls_capture_ok);

    /* Over the limit: nothing copied, no truncation */
    g_tls_capture_offset = 246;
    written = 999;
    CR_CHECK_EQ(fn_219(&handle, data, 11, &written), 0xDFu);
    CR_CHECK_EQ(written, 0u);
    CR_CHECK_EQ(g_tls_capture_offset, 246u);
    CR_CHECK_EQ(buffer[246], static_cast<uint8_t>(0));
    CR_CHECK(!g_tls_capture_ok);
    CR_CHECK_EQ(fn_219(&handle, data, 10, &written), 0u);
    CR_CHECK_EQ(g_tls_capture_offset, 256u);
    CR_CHECK(!g_tls_capture_ok);

    /* Invalid arguments */
    g_tls_capture_offset = 0;
    g_tls_capture_ok = true;
    CR_CHECK_EQ(fn_219(&handle, data, 4, nullptr), 0x57u);
    CR_CHECK(!g_tls_capture_ok);
    g_tls_capture_ok = true;
    written = 999;
    CR_CHECK_EQ(fn_219(&handle, nullptr, 4, &written), 0x57u);
    CR_CHECK_EQ(written, 0u);
    CR_CHECK(!g_tls_capture_ok);
    g_tls_capture_ok = true;
    written = 999;
    CR_CHECK_EQ(fn_219(&handle, nullptr, 0, &written), 0u);
    CR_CHECK_EQ(written, 0u);
    CR_CHECK_EQ(g_tls_capture_offset, 0u);
    CR_CHECK_EQ(g_write_original_calls, 0);

    /* Another handle, a null argument, or capture off: the game routine's result */
    CR_CHECK_EQ(fn_219(&other, data, 100, &written), 5u);
    CR_CHECK(g_write_original_handle == &other);
    CR_CHECK_EQ(fn_219(nullptr, data, 100, &written), 5u);
    CR_CHECK(g_write_original_handle == nullptr);
    g_tls_capture_mode = false;
    CR_CHECK_EQ(fn_219(&handle, data, 100, &written), 5u);
    CR_CHECK(g_write_original_handle == &handle);
    CR_CHECK_EQ(g_write_original_calls, 3);
    CR_CHECK_EQ(g_tls_capture_offset, 0u);
    CR_CHECK(g_tls_capture_ok);

    /* A capture without all of its state writes nothing and does not reach the game */
    g_tls_capture_mode = true;
    for (const char* name : {"core.tls.capture_buffer", "core.tls.capture_limit",
                             "core.tls.capture_offset", "core.tls.capture_ok"}) {
        void* bound = ol_cr_bindings_get_var(bind.get(), name);
        bind.set_var(name, nullptr);
        ol::cr::ExportTable partial;
        ol_cr_register_noname(partial.get(), bind.get());
        written = 999;
        CR_CHECK_EQ(partial.find_by_ordinal<uint32_t(void* const*, const void*, uint32_t, uint32_t*)>(219)(
                        &handle, data, 4, &written), 1u);
        CR_CHECK_EQ(written, 999u);
        CR_CHECK_EQ(g_tls_capture_offset, 0u);
        CR_CHECK_EQ(g_write_original_calls, 3);
        bind.set_var(name, bound);
    }
}

/* ── V15-08: Inventory-grid stubs (ordinals 1047, 1051, 1052) ────────── */

#if defined(_MSC_VER)
extern "C" uint32_t ol_cr_noname_1047_call_with_rsi(void* entry, intptr_t p1, uint32_t page, uint64_t flag, void* widget);
extern "C" uint32_t ol_cr_noname_1051_call_with_rbp(void* entry, intptr_t p1, uint32_t page, uint64_t flag, void* widget);
extern "C" uint32_t ol_cr_noname_1052_call_with_rdi(void* entry, intptr_t p1, uint32_t page, uint64_t flag, void* widget);
#endif

// Game passes Unit* in rcx, page in edx, flag in r8 and InventoryGridWidget* in rsi (1047), rbp (1051) or rdi (1052).
static uint32_t call_inventory_grid(ol::cr::ExportTable& exports, uint32_t ordinal, intptr_t p1, uint32_t page,
                                    uint64_t flag, void* widget) {
#if defined(_MSC_VER)
    auto* entry = reinterpret_cast<void*>(exports.find_by_ordinal<uint32_t(void)>(ordinal));
    CR_CHECK(entry != nullptr);
    if (ordinal == 1047) return ol_cr_noname_1047_call_with_rsi(entry, p1, page, flag, widget);
    if (ordinal == 1051) return ol_cr_noname_1051_call_with_rbp(entry, p1, page, flag, widget);
    return ol_cr_noname_1052_call_with_rdi(entry, p1, page, flag, widget);
#else
    auto* fn = exports.find_by_ordinal<uint32_t(intptr_t, uint32_t, uint64_t, void*)>(ordinal);
    CR_CHECK(fn != nullptr);
    return fn(p1, page, flag, widget);
#endif
}

static void reset_inventory_grid_fakes() {
    g_grid_call = InventoryGridCall{};
    g_check_calls = 0;
    g_checked_unit = 0;
    g_classify_calls = 0;
    g_classified_widget = nullptr;
    g_classified_out = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
}

static void test_V15_08() {
    std::fprintf(stderr, "V15-08: Inventory-grid stubs\n");
    for (uint32_t ordinal : {1047u, 1051u, 1052u}) {
        reset_state();
        reset_inventory_grid_fakes();

        ol::cr::Bindings bind = make_bindings();
        bind.set_fn("svc.panel.classify_grid_widget", reinterpret_cast<void(*)(void)>(&fake_classify_grid_widget));
        bind.set_fn("core.fn.check_inventory_page", reinterpret_cast<void(*)(void)>(&fake_check_inventory_page));
        bind.set_fn("game.slot.inventory_grid", reinterpret_cast<void(*)(void)>(&fake_inventory_grid));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());

        int other_player_obj = 0;
        const intptr_t local_player = reinterpret_cast<intptr_t>(&g_local_player);
        const intptr_t other_player = reinterpret_cast<intptr_t>(&other_player_obj);
        void* bound_widget = &g_bound_widget;
        int native_widget_obj = 0;
        constexpr uint32_t kStash = 12;

        // Stash page with a bound grid widget and local player Unit* returns sentinel without calling original.
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, kStash, 1, bound_widget), 0x80000000u);
        CR_CHECK_EQ(g_classify_calls, 1);
        CR_CHECK_EQ(g_classified_widget, bound_widget);
        CR_CHECK(g_classified_out == nullptr);
        CR_CHECK_EQ(g_check_calls, 1);
        CR_CHECK_EQ(g_checked_unit, local_player);
        CR_CHECK_EQ(g_grid_call.calls, 0);

        // Stash page with bound widget but non-local player falls through with (p1, page, flag low byte).
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, other_player, kStash, 0xDEADBEEFCAFEBA01ULL, bound_widget), 0x12345678u);
        CR_CHECK_EQ(g_checked_unit, other_player);
        CR_CHECK_EQ(g_grid_call.calls, 1);
        CR_CHECK_EQ(g_grid_call.p1, other_player);
        CR_CHECK_EQ(g_grid_call.page, kStash);
        CR_CHECK_EQ(g_grid_call.flag, uint8_t{1});

        // Upper bits of flag must be ignored when falling through for a non-bound widget.
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, kStash, 0xDEADBEEFCAFEBA00ULL, &native_widget_obj), 0x12345678u);
        CR_CHECK_EQ(g_grid_call.flag, uint8_t{0});

        // Any other page forwards directly without consulting classifier or page helper.
        g_classify_calls = 0;
        g_check_calls = 0;
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, 5, 0, bound_widget), 0x12345678u);
        CR_CHECK_EQ(g_classify_calls, 0);
        CR_CHECK_EQ(g_check_calls, 0);
        CR_CHECK_EQ(g_grid_call.calls, 3);
        CR_CHECK_EQ(g_grid_call.page, 5u);
    }
}

/* ── V15-08b: Unit-state stub (ordinal 1072) ───────────────────────────── */

#if defined(_MSC_VER)
extern "C" void ol_cr_noname_1072_call_with_r14(void* entry, intptr_t a, intptr_t b, intptr_t c, intptr_t unit, uint64_t flag);
#endif

struct UnitStateEvents {
    int set_calls = 0;
    void* set_unit = nullptr;
    int32_t set_state = 0;
    int32_t set_on = 0;
    int slot_calls = 0;
    intptr_t slot_args[4] = {};
    int order = 0;
    int set_order = 0;
    int slot_order = 0;
};
static UnitStateEvents g_unit_state;

static void fake_set_unit_state(void* unit, int32_t state, int32_t on) {
    ++g_unit_state.set_calls;
    g_unit_state.set_unit = unit;
    g_unit_state.set_state = state;
    g_unit_state.set_on = on;
    g_unit_state.set_order = ++g_unit_state.order;
}

static void fake_unit_state_slot(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    ++g_unit_state.slot_calls;
    g_unit_state.slot_args[0] = a;
    g_unit_state.slot_args[1] = b;
    g_unit_state.slot_args[2] = c;
    g_unit_state.slot_args[3] = d;
    g_unit_state.slot_order = ++g_unit_state.order;
}

/* The game passes rcx, rdx, r8 and r9 (the unit), and keeps a flag byte in r14b; the upper bits of r14 are garbage. */
static void call_1072(ol::cr::ExportTable& exports, intptr_t a, intptr_t b, intptr_t c, intptr_t unit, uint64_t flag) {
    g_unit_state = UnitStateEvents{};
#if defined(_MSC_VER)
    auto* entry = exports.find_by_ordinal<void(void)>(1072);
    CR_CHECK(entry != nullptr);
    ol_cr_noname_1072_call_with_r14(reinterpret_cast<void*>(entry), a, b, c, unit, flag);
#else
    auto* fn = exports.find_by_ordinal<void(intptr_t, intptr_t, intptr_t, intptr_t, uint64_t)>(1072);
    CR_CHECK(fn != nullptr);
    fn(a, b, c, unit, flag);
#endif
}

static void test_V15_08b() {
    std::fprintf(stderr, "V15-08b: Unit-state stub sets the state from the caller's flag byte\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.fn.set_unit_state", reinterpret_cast<void(*)(void)>(&fake_set_unit_state));
    bind.set_fn("game.slot.unit_state_1072", reinterpret_cast<void(*)(void)>(&fake_unit_state_slot));
    bind.set_const("game.const.unit_state_1072", 31);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    int unit = 0;
    const intptr_t u = reinterpret_cast<intptr_t>(&unit);

    /* Flag byte set: the state goes on before the original runs, and the original gets the four registers intact. */
    call_1072(exports, 0x11, 0x22, 0x33, u, 0xDEADBEEFCAFEBA01ULL);
    CR_CHECK_EQ(g_unit_state.set_calls, 1);
    CR_CHECK(g_unit_state.set_unit == &unit);
    CR_CHECK_EQ(g_unit_state.set_state, 31);
    CR_CHECK_EQ(g_unit_state.set_on, 1);
    CR_CHECK_EQ(g_unit_state.slot_calls, 1);
    CR_CHECK(g_unit_state.set_order < g_unit_state.slot_order);
    CR_CHECK_EQ(g_unit_state.slot_args[0], intptr_t{0x11});
    CR_CHECK_EQ(g_unit_state.slot_args[1], intptr_t{0x22});
    CR_CHECK_EQ(g_unit_state.slot_args[2], intptr_t{0x33});
    CR_CHECK_EQ(g_unit_state.slot_args[3], u);

    /* Flag byte clear, with garbage above it: no state. */
    call_1072(exports, 1, 2, 3, u, 0xDEADBEEFCAFEBA00ULL);
    CR_CHECK_EQ(g_unit_state.set_calls, 0);
    CR_CHECK_EQ(g_unit_state.slot_calls, 1);

    /* Null unit: no state. */
    call_1072(exports, 1, 2, 3, 0, 1);
    CR_CHECK_EQ(g_unit_state.set_calls, 0);
    CR_CHECK_EQ(g_unit_state.slot_calls, 1);

    /* The state constant unbound: the state is not guessed. */
    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("game.fn.set_unit_state", reinterpret_cast<void(*)(void)>(&fake_set_unit_state));
    bare.set_fn("game.slot.unit_state_1072", reinterpret_cast<void(*)(void)>(&fake_unit_state_slot));
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    call_1072(bare_exports, 1, 2, 3, u, 1);
    CR_CHECK_EQ(g_unit_state.set_calls, 0);
    CR_CHECK_EQ(g_unit_state.slot_calls, 1);
}

#if defined(_MSC_VER)
extern "C" void ol_cr_noname_1073_call_with_frame(void* entry, uint64_t* out_ptr_slot, uint64_t* out_count_slot);
#endif

static int g_1073_calls = 0;
static intptr_t g_1073_args[4] = {};

static void fake_encounter_cheat_helper(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    ++g_1073_calls;
    g_1073_args[0] = a;
    g_1073_args[1] = b;
    g_1073_args[2] = c;
    g_1073_args[3] = d;
}

static void test_V15_08c() {
    std::fprintf(stderr, "V15-08c: Ordinal 1073 replays displaced frame-slot stores and forwards to helper\n");
    reset_state();
    g_1073_calls = 0;
    std::memset(g_1073_args, 0, sizeof(g_1073_args));

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.encounter_cheat_helper", reinterpret_cast<void(*)(void)>(&fake_encounter_cheat_helper));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

#if defined(_MSC_VER)
    auto* entry = exports.find_by_ordinal<void(void)>(1073);
    CR_CHECK(entry != nullptr);
    uint64_t slot_ptr = 1, slot_count = 1;
    ol_cr_noname_1073_call_with_frame(reinterpret_cast<void*>(entry), &slot_ptr, &slot_count);
    CR_CHECK_EQ(slot_ptr, uint64_t{0});
    CR_CHECK_EQ(slot_count, uint64_t{0});
    CR_CHECK_EQ(g_1073_calls, 1);

    ol::cr::Bindings bare = make_bindings();
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    auto* bare_entry = bare_exports.find_by_ordinal<void(void)>(1073);
    CR_CHECK(bare_entry != nullptr);
    slot_ptr = 1;
    slot_count = 1;
    ol_cr_noname_1073_call_with_frame(reinterpret_cast<void*>(bare_entry), &slot_ptr, &slot_count);
    CR_CHECK_EQ(slot_ptr, uint64_t{0});
    CR_CHECK_EQ(slot_count, uint64_t{0});
    CR_CHECK_EQ(g_1073_calls, 1);
#else
    auto* fn = exports.find_by_ordinal<void(intptr_t, intptr_t, intptr_t, intptr_t)>(1073);
    CR_CHECK(fn != nullptr);
    fn(0x11, 0x22, 0x33, 0x44);
    CR_CHECK_EQ(g_1073_calls, 1);
    CR_CHECK_EQ(g_1073_args[0], intptr_t{0x11});
    CR_CHECK_EQ(g_1073_args[1], intptr_t{0x22});
    CR_CHECK_EQ(g_1073_args[2], intptr_t{0x33});
    CR_CHECK_EQ(g_1073_args[3], intptr_t{0x44});
#endif
}

/* ── V15-09: Extended limit (ordinal 1342) ───────────────────────────── */

extern "C" uint32_t ol_cr_noname_1342_limit(void);
#if defined(_MSC_VER)
extern "C" uint32_t ol_cr_noname_1342_call_capture_r13(void* entry, uint64_t* out_r13);
#endif

static void test_V15_09() {
    std::fprintf(stderr, "V15-09: Extended limit\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn_1342 = exports.find_by_ordinal<uint32_t(void)>(1342);
    auto fn_1342_by_name = exports.find_by_name<uint32_t(void)>("GetExtendedLimit");
    CR_CHECK(fn_1342 != nullptr);
    CR_CHECK(fn_1342 == fn_1342_by_name);

    g_extended_limits = true;
    CR_CHECK_EQ(ol_cr_noname_1342_limit(), 0xffffu);
#if defined(_MSC_VER)
    uint64_t r13 = 0;
    CR_CHECK_EQ(ol_cr_noname_1342_call_capture_r13(reinterpret_cast<void*>(fn_1342), &r13), 0xffffu);
    CR_CHECK_EQ(r13, uint64_t{0xffffu});
#else
    CR_CHECK_EQ(fn_1342(), 0xffffu);
#endif

    g_extended_limits = false;
    CR_CHECK_EQ(ol_cr_noname_1342_limit(), 0x100000u);
#if defined(_MSC_VER)
    r13 = 0;
    CR_CHECK_EQ(ol_cr_noname_1342_call_capture_r13(reinterpret_cast<void*>(fn_1342), &r13), 0x100000u);
    CR_CHECK_EQ(r13, uint64_t{0x100000u});
#else
    CR_CHECK_EQ(fn_1342(), 0x100000u);
#endif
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
    int detached_handle = 0;
    ol::cr::stash::note_tab_body(4242);
    ol::cr::stash::detach_entity(&detached_handle);
    ol::cr::Bindings stash_bind;
    stash_bind.set_fn("game.fn.get_launch_parameters", reinterpret_cast<void(*)(void)>(&fake_launch_parameters));
    stash_bind.set_fn("core.settings.add_shared_tabs", reinterpret_cast<void(*)(void)>(&fake_add_shared_tabs));
    stash_bind.set_field("game.field.launch_params.extra_shared_tabs", 0);
    ol::cr::ExportTable stash_exports;
    ol_cr_register_stash(stash_exports.get(), stash_bind.get());
    CR_CHECK(fn_108 && fn_108(&d, &a) == &d);
    // V277: game creation (108) writes add_shared_tabs into the game's launch parameters.
    CR_CHECK_EQ(g_launch_extra_tabs, 3);
    // V250: game creation (108) runs the stash-tab reset: bodies and detached entities are cleared.
    CR_CHECK(!ol::cr::stash::is_tab_body(4242));
    CR_CHECK(!ol::cr::stash::is_detached(&detached_handle));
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
    CR_CHECK_EQ(fn_127(), 0xFFFFFFFFu);
    g_audio_locale_value = 0xFFFFFFFFu;
    CR_CHECK_EQ(fn_127(), 0xFFFFFFFFu);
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
    const char layout_buf[] = "{}";
    const char layout_path[] = "data/global/ui/layouts/other.json";
    CR_CHECK(exports.find_by_ordinal<bool(intptr_t, intptr_t, intptr_t, intptr_t)>(105)(
        9, static_cast<intptr_t>(u(layout_buf)), 2, static_cast<intptr_t>(u(layout_path))));
    CR_CHECK(panel_is(P_105, 9, u(layout_buf), 2, u(layout_path)));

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

/* ── Name icon (ordinals 1064, 1065) ───────────────────────────────────── */

struct IconSiteRegisters {
    const void* r12;
    const void* r13;
    const void* rbp;
};

#if defined(_MSC_VER)
extern "C" void ol_cr_noname_call_icon_site(void* entry, const IconSiteRegisters* regs, const void* name,
                                            const void* second, const void* third);
#endif

struct IconCall {
    int calls = 0;
    const void* name = nullptr;
    const void* second = nullptr;
    const void* third = nullptr;
    void* context = nullptr;
    void* anchor = nullptr;
};
static IconCall g_icon_core;
static IconCall g_icon_original;
static bool g_icon_core_draws = false;

static bool fake_draw_mod_icon(const void* name, const void* second, const void* third, void* context,
                               void* anchor) {
    g_icon_core = IconCall{g_icon_core.calls + 1, name, second, third, context, anchor};
    return g_icon_core_draws;
}

static void fake_draw_name_icon(const void* name, const void* second, const void* third) {
    g_icon_original = IconCall{g_icon_original.calls + 1, name, second, third, nullptr, nullptr};
}

static const void* wide_ptr(uint64_t v) { return reinterpret_cast<const void*>(static_cast<uintptr_t>(v)); }

static void test_name_icon_stubs() {
    std::fprintf(stderr, "Name icon entry stubs (ordinals 1064, 1065)\n");
    const void* name = wide_ptr(0x1111222233334441ULL);
    const void* second = wide_ptr(0x2222333344445552ULL);
    const void* third = wide_ptr(0x3333444455556663ULL);
    const void* context64 = wide_ptr(0x4444555566667774ULL);
    const void* anchor64 = wide_ptr(0x5555666677778885ULL);
    const void* context65 = wide_ptr(0x6666777788889996ULL);
    const void* anchor65 = wide_ptr(0x77778888999AAAA7ULL);
    const void* decoy = wide_ptr(0xBADBADBADBADBAD0ULL);

    /* Each entry must read its own object register and frame slot, so every other slot holds a decoy. */
    const void* object_r12[0x180 / 8];
    const void* object_r13[0x180 / 8];
    const void* frame[0x100 / 8];
    for (auto& slot : object_r12) slot = decoy;
    for (auto& slot : object_r13) slot = decoy;
    for (auto& slot : frame) slot = decoy;
    object_r12[0x30 / 8] = context64;
    object_r13[0x170 / 8] = context65;
    const void** rbp = frame + 0x80 / 8;
    rbp[-0x78 / 8] = wide_ptr(reinterpret_cast<uintptr_t>(anchor64) + 0x10);
    rbp[-0x60 / 8] = anchor65;
    const IconSiteRegisters regs{object_r12, object_r13, rbp};

    for (const uint32_t ordinal : {1064u, 1065u}) {
        const void* context = ordinal == 1064 ? context64 : context65;
        const void* anchor = ordinal == 1064 ? anchor64 : anchor65;
        for (const bool bound : {true, false}) {
            for (const bool draws : {true, false}) {
                reset_state();
                g_icon_core = IconCall{};
                g_icon_original = IconCall{};
                g_icon_core_draws = draws;
                ol::cr::Bindings bind = make_bindings();
                bind.set_fn("game.slot.draw_name_icon", reinterpret_cast<void (*)(void)>(&fake_draw_name_icon));
                if (bound) bind.set_fn("core.fn.draw_mod_icon", reinterpret_cast<void (*)(void)>(&fake_draw_mod_icon));
                ol::cr::ExportTable exports;
                ol_cr_register_noname(exports.get(), bind.get());
#if defined(_MSC_VER)
                auto* entry = exports.find_by_ordinal<void(void)>(ordinal);
                CR_CHECK(entry != nullptr);
                ol_cr_noname_call_icon_site(reinterpret_cast<void*>(entry), &regs, name, second, third);
#else
                (void)regs;
                auto* body = exports.find_by_ordinal<void(const void*, const void*, const void*, const void*,
                                                          const void*)>(ordinal);
                CR_CHECK(body != nullptr);
                body(name, second, third, context, anchor);
#endif
                CR_CHECK_EQ(g_icon_core.calls, bound ? 1 : 0);
                if (bound) {
                    CR_CHECK(g_icon_core.name == name && g_icon_core.second == second && g_icon_core.third == third);
                    CR_CHECK(g_icon_core.context == context);
                    CR_CHECK(g_icon_core.anchor == anchor);
                }
                CR_CHECK_EQ(g_icon_original.calls, bound && draws ? 0 : 1);
                if (g_icon_original.calls)
                    CR_CHECK(g_icon_original.name == name && g_icon_original.second == second &&
                             g_icon_original.third == third);
            }
        }
    }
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

/* ── Q1: text locale (ordinal 132) ───────────────────────────────────── */

std::vector<int32_t> g_locale_applied;
int32_t g_launcher_locale = -1;
int g_launcher_calls = 0;
int32_t g_code_index = -1;
std::string g_code_seen;
char g_text_locale_config[16] = {};

static void fake_set_text_locale(int32_t index) { g_locale_applied.push_back(index); }

static int32_t fake_launcher_locale() {
    ++g_launcher_calls;
    return g_launcher_locale;
}

static int32_t fake_code_to_index(const char* code) {
    g_code_seen = code;
    return g_code_index;
}

static void reset_locale_state() {
    g_locale_applied.clear();
    g_launcher_locale = -1;
    g_launcher_calls = 0;
    g_code_index = -1;
    g_code_seen.clear();
    std::memset(g_text_locale_config, 0, sizeof(g_text_locale_config));
    g_log_levels.clear();
    g_log_text.clear();
}

struct LocaleOptions {
    bool setter = true;
    bool launcher = true;
    bool lookup = true;
    bool config = true;
};

static ol::cr::Bindings make_locale_bindings(const LocaleOptions& o) {
    ol::cr::Bindings b = make_bindings();
    if (o.setter) b.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_set_text_locale));
    if (o.launcher) b.set_fn("game.fn.launcher_text_locale", reinterpret_cast<void(*)(void)>(&fake_launcher_locale));
    if (o.lookup) b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_code_to_index));
    if (o.config) b.set_var("core.config.text_locale", g_text_locale_config);
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    return b;
}

using ApplyLocaleExport = void(int32_t);

static void test_Q1_132_plain() {
    std::fprintf(stderr, "Q1-132: argument applied through the setter\n");
    reset_state();
    reset_locale_state();
    ol::cr::Bindings bind = make_locale_bindings({});
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
    CR_CHECK(fn != nullptr);

    fn(5);
    CR_CHECK_EQ(g_locale_applied.size(), size_t{1});
    CR_CHECK_EQ(g_locale_applied[0], 5);
    CR_CHECK_EQ(g_launcher_calls, 1);
    CR_CHECK(g_code_seen.empty());
    CR_CHECK(g_log_text.empty());

    /* No validation of its own: out-of-range arguments reach the setter unchanged. */
    g_locale_applied.clear();
    for (int32_t v : {0, 12, 13, 99, -1, INT32_MIN, INT32_MAX}) fn(v);
    CR_CHECK_EQ(g_locale_applied.size(), size_t{7});
    CR_CHECK_EQ(g_locale_applied[2], 13);
    CR_CHECK_EQ(g_locale_applied[4], -1);
    CR_CHECK_EQ(g_locale_applied[5], INT32_MIN);
    CR_CHECK_EQ(g_locale_applied[6], INT32_MAX);
}

static void test_Q1_132_launcher() {
    std::fprintf(stderr, "Q1-132: Battle.net launcher locale\n");
    reset_state();
    reset_locale_state();
    ol::cr::Bindings bind = make_locale_bindings({});
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
    CR_CHECK(fn != nullptr);

    g_launcher_locale = 8;
    fn(5);
    g_launcher_locale = 0;
    fn(5);
    g_launcher_locale = 12;
    fn(5);
    CR_CHECK_EQ(g_locale_applied.size(), size_t{3});
    CR_CHECK_EQ(g_locale_applied[0], 8);
    CR_CHECK_EQ(g_locale_applied[1], 0);
    CR_CHECK_EQ(g_locale_applied[2], 12);

    /* -1 (not Battle.net, or no LOCALE value) and any other out-of-range result leave the argument alone. */
    g_locale_applied.clear();
    for (int32_t v : {-1, 13, -2, INT32_MAX}) {
        g_launcher_locale = v;
        fn(4);
    }
    CR_CHECK_EQ(g_locale_applied.size(), size_t{4});
    for (int32_t applied : g_locale_applied) CR_CHECK_EQ(applied, 4);
    CR_CHECK(g_log_text.empty());
}

static void test_Q1_132_config() {
    std::fprintf(stderr, "Q1-132: [d2rcore.locale] text_locale override\n");
    reset_state();
    reset_locale_state();
    ol::cr::Bindings bind = make_locale_bindings({});
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
    CR_CHECK(fn != nullptr);

    /* Unset (empty string): the lookup is never asked. */
    fn(5);
    CR_CHECK(g_code_seen.empty());
    CR_CHECK_EQ(g_locale_applied.back(), 5);

    /* A valid code wins over the argument and over the launcher. */
    std::strcpy(g_text_locale_config, "frFR");
    g_code_index = 3;
    g_launcher_locale = 8;
    fn(5);
    CR_CHECK(g_code_seen == "frFR");
    CR_CHECK_EQ(g_locale_applied.back(), 3);

    /* Both ends of the valid range. */
    g_code_index = 0;
    fn(5);
    CR_CHECK_EQ(g_locale_applied.back(), 0);
    g_code_index = 12;
    fn(5);
    CR_CHECK_EQ(g_locale_applied.back(), 12);
    CR_CHECK(g_log_text.empty());

    /* An invalid code is logged as a warning and ignored; the launcher is then consulted. */
    for (int32_t bad : {-1, 13, INT32_MIN}) {
        g_log_levels.clear();
        g_log_text.clear();
        std::strcpy(g_text_locale_config, "xxXX");
        g_code_index = bad;
        g_launcher_locale = 8;
        fn(5);
        CR_CHECK_EQ(g_locale_applied.back(), 8);
        CR_CHECK_EQ(g_log_levels, std::string("WARN;"));
        CR_CHECK(g_log_text.find("xxXX") != std::string::npos);
        g_launcher_locale = -1;
        fn(5);
        CR_CHECK_EQ(g_locale_applied.back(), 5);
    }
}

static void test_Q1_132_unbound() {
    std::fprintf(stderr, "Q1-132: unbound game functions\n");
    reset_state();
    reset_locale_state();
    {
        LocaleOptions o;
        o.setter = false;
        ol::cr::Bindings bind = make_locale_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
        CR_CHECK(fn != nullptr);
        g_fatal_error_calls = 0;
        fn(5);
        CR_CHECK(g_locale_applied.empty());
        CR_CHECK_EQ(g_fatal_error_calls, 0);
        CR_CHECK(g_log_text.find("game.fn.set_text_locale") != std::string::npos);
    }
    reset_locale_state();
    {
        LocaleOptions o;
        o.lookup = false;
        ol::cr::Bindings bind = make_locale_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
        std::strcpy(g_text_locale_config, "deDE");
        g_launcher_locale = 6;
        fn(5);
        CR_CHECK_EQ(g_locale_applied.size(), size_t{1});
        CR_CHECK_EQ(g_locale_applied[0], 6);
        CR_CHECK(g_log_text.find("game.fn.locale_code_to_index") != std::string::npos);
    }
    reset_locale_state();
    {
        LocaleOptions o;
        o.launcher = false;
        o.config = false;
        ol::cr::Bindings bind = make_locale_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<ApplyLocaleExport>(132);
        fn(9);
        CR_CHECK_EQ(g_locale_applied.size(), size_t{1});
        CR_CHECK_EQ(g_locale_applied[0], 9);
        CR_CHECK(g_log_text.empty());
    }
}

/* ── Q3: 1369 nanoseconds to timeval ─────────────────────────────────── */

struct TimevalProbe {
    int32_t before;
    int32_t seconds;
    int32_t microseconds;
    int32_t after;
};

using NanosToTimevalExport = void(int64_t, void*);

static TimevalProbe run_1369(NanosToTimevalExport* fn, int64_t nanoseconds) {
    TimevalProbe probe{0x11111111, 0x22222222, 0x33333333, 0x44444444};
    fn(nanoseconds, &probe.seconds);
    CR_CHECK_EQ(probe.before, 0x11111111);
    CR_CHECK_EQ(probe.after, 0x44444444);
    return probe;
}

static void test_Q3_1369() {
    std::fprintf(stderr, "Q3-1369: nanoseconds to timeval\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<NanosToTimevalExport>(1369);
    CR_CHECK(fn != nullptr);

    struct Row { int64_t ns; int32_t sec; int32_t usec; };
    const Row rows[] = {
        {1000000000, 1, 0},
        {8000000, 0, 8000},
        {1500000, 0, 1500},
        {999, 0, 0},
        {1000, 0, 1},
        {0, 0, 0},
        {1, 0, 0},
        {999999999, 0, 999999},
        {1999999999, 1, 999999},
        {1000001000, 1, 1},
        {61000000000LL, 61, 0},
        {-1, 0, 0},
        {-999, 0, 0},
        {-1000, 0, -1},
        {-1500000, 0, -1500},
        {-1000000000, -1, 0},
        {-1000001000, -1, -1},
        {-1999999999, -1, -999999},
    };
    for (const Row& r : rows) {
        const TimevalProbe p = run_1369(fn, r.ns);
        CR_CHECK_EQ(p.seconds, r.sec);
        CR_CHECK_EQ(p.microseconds, r.usec);
    }

    /* Extremes of the 64-bit input: both fields are written, the seconds keep their low 32 bits. */
    const TimevalProbe hi = run_1369(fn, INT64_MAX);
    CR_CHECK_EQ(hi.seconds, static_cast<int32_t>(INT64_MAX / 1000000000));
    CR_CHECK_EQ(hi.microseconds, 854775);
    const TimevalProbe lo = run_1369(fn, INT64_MIN);
    CR_CHECK_EQ(lo.seconds, static_cast<int32_t>(INT64_MIN / 1000000000));
    CR_CHECK_EQ(lo.microseconds, -854775);

    /* The nanosecond count is a full 64-bit value, not an index: bits above 32 count. */
    const TimevalProbe wide = run_1369(fn, (int64_t{1} << 32) + 1000000000);
    CR_CHECK_EQ(wide.seconds, 5);
    CR_CHECK_EQ(wide.microseconds, 294967);

    /* Never fatal, never needs a binding, tolerates a null output. */
    g_fatal_error_calls = 0;
    fn(1000000000, nullptr);
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

static void test_Q3_1369_bare_bindings() {
    std::fprintf(stderr, "Q3-1369: works with no game bindings\n");
    ol::cr::Bindings bind;
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<NanosToTimevalExport>(1369);
    CR_CHECK(fn != nullptr);
    const TimevalProbe p = run_1369(fn, 1000000000);
    CR_CHECK_EQ(p.seconds, 1);
    CR_CHECK_EQ(p.microseconds, 0);
}

/* ── Q3: 1361 cancel and drain of a task container ───────────────────── */

extern "C" bool ol_cr_noname_thread_is_draining(const void* container);

struct FakeTask {
    bool finished = false;
    bool cancel_requested = false;
    bool finish_on_cancel = true;
    bool throw_on_cancel = false;
    int finish_after_snapshots = -1;
    int cancels = 0;
    int refs = 0;
};

struct FakeContainer {
    std::vector<FakeTask*> items;
    int snapshots = 0;
    int removals = 0;
    int passes_to_finish_all = -1;
    void (*on_cancel)(FakeContainer&, FakeTask&) = nullptr;
    void (*in_gap)(FakeContainer&) = nullptr;   /* runs after an empty snapshot has dropped the lock */
    std::mutex mutex;
};

FakeContainer* g_container = nullptr;
std::vector<FakeTask> g_tasks;

static FakeContainer& as_container(void* p) { return *static_cast<FakeContainer*>(p); }

static uint32_t fake_snapshot(void* c, void** out, uint32_t capacity) {
    FakeContainer& fc = as_container(c);
    uint32_t n = 0;
    {
        std::lock_guard<std::mutex> lock(fc.mutex);
        ++fc.snapshots;
        for (FakeTask* t : fc.items)
            if (t->finish_after_snapshots >= 0 && fc.snapshots > t->finish_after_snapshots) t->finished = true;
        for (FakeTask* t : fc.items) {
            if (n < capacity) {
                ++t->refs;
                out[n] = t;
            }
            ++n;
        }
    }
    if (n == 0 && fc.in_gap) fc.in_gap(fc);
    return n;
}

/* The game container has no closed state: registration is always accepted. */
static bool fake_register(FakeContainer& fc, FakeTask& task) {
    std::lock_guard<std::mutex> lock(fc.mutex);
    fc.items.push_back(&task);
    return true;
}

/* True when the container has no entries, checked under its lock; nothing is closed. */
static bool fake_close_if_empty(void* c) {
    FakeContainer& fc = as_container(c);
    std::lock_guard<std::mutex> lock(fc.mutex);
    return fc.items.empty();
}

static void fake_remove(void* c, void* item) {
    FakeContainer& fc = as_container(c);
    std::lock_guard<std::mutex> lock(fc.mutex);
    for (size_t i = 0; i < fc.items.size(); ++i)
        if (fc.items[i] == item) {
            fc.items.erase(fc.items.begin() + static_cast<std::ptrdiff_t>(i));
            ++fc.removals;
            return;
        }
}

static bool fake_claim(void* item) {
    FakeTask* t = static_cast<FakeTask*>(item);
    if (t->finished || t->cancel_requested) return false;
    t->cancel_requested = true;
    return true;
}

static void fake_cancel(void* item) {
    FakeTask* t = static_cast<FakeTask*>(item);
    ++t->cancels;
    if (g_container && g_container->on_cancel) g_container->on_cancel(*g_container, *t);
    if (t->throw_on_cancel) {
        t->throw_on_cancel = false;
        throw 1;
    }
    if (t->finish_on_cancel) t->finished = true;
}

static bool fake_finished(void* item) { return static_cast<FakeTask*>(item)->finished; }
static void fake_release(void* item) { --static_cast<FakeTask*>(item)->refs; }

static ol::cr::Bindings make_task_bindings() {
    ol::cr::Bindings b = make_bindings();
    b.set_fn("core.fn.task_container_snapshot", reinterpret_cast<void(*)(void)>(&fake_snapshot));
    b.set_fn("core.fn.task_container_remove", reinterpret_cast<void(*)(void)>(&fake_remove));
    b.set_fn("core.fn.task_container_close_if_empty", reinterpret_cast<void(*)(void)>(&fake_close_if_empty));
    b.set_fn("core.fn.task_item_claim_cancel", reinterpret_cast<void(*)(void)>(&fake_claim));
    b.set_fn("core.fn.task_item_cancel", reinterpret_cast<void(*)(void)>(&fake_cancel));
    b.set_fn("core.fn.task_item_finished", reinterpret_cast<void(*)(void)>(&fake_finished));
    b.set_fn("core.fn.task_item_release", reinterpret_cast<void(*)(void)>(&fake_release));
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    return b;
}

using DrainExport = void(void*);

static void fill_container(FakeContainer& fc, size_t count) {
    g_tasks.assign(count, FakeTask{});
    fc.items.clear();
    for (FakeTask& t : g_tasks) fc.items.push_back(&t);
}

static void test_Q3_1361_drain() {
    std::fprintf(stderr, "Q3-1361: every item cancelled once, container emptied\n");
    reset_state();
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);
    CR_CHECK(fn != nullptr);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 5);
    fn(&fc);
    CR_CHECK(fc.items.empty());
    CR_CHECK_EQ(fc.removals, 5);
    for (const FakeTask& t : g_tasks) {
        CR_CHECK_EQ(t.cancels, 1);
        CR_CHECK_EQ(t.refs, 0);
        CR_CHECK(t.cancel_requested);
    }

    /* More items than the first snapshot buffer holds. */
    fill_container(fc, 100);
    fc.removals = 0;
    fn(&fc);
    CR_CHECK(fc.items.empty());
    CR_CHECK_EQ(fc.removals, 100);
    for (const FakeTask& t : g_tasks) {
        CR_CHECK_EQ(t.cancels, 1);
        CR_CHECK_EQ(t.refs, 0);
    }

    /* Empty container: returns at once. */
    fill_container(fc, 0);
    fc.snapshots = 0;
    fn(&fc);
    CR_CHECK_EQ(fc.snapshots, 1);
    CR_CHECK(g_log_text.empty());
    g_container = nullptr;
}

static void test_Q3_1361_states() {
    std::fprintf(stderr, "Q3-1361: finished and already-cancelled items are not cancelled again\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 3);
    g_tasks[0].finished = true;                     /* finished, still in the map */
    g_tasks[1].cancel_requested = true;             /* cancel requested elsewhere, completes on its own */
    g_tasks[1].finish_after_snapshots = 3;
    g_tasks[2].finish_on_cancel = false;            /* running: only a later snapshot sees it finish */
    g_tasks[2].finish_after_snapshots = 5;
    fn(&fc);
    CR_CHECK(fc.items.empty());
    CR_CHECK_EQ(g_tasks[0].cancels, 0);
    CR_CHECK_EQ(g_tasks[1].cancels, 0);
    CR_CHECK_EQ(g_tasks[2].cancels, 1);
    CR_CHECK(fc.snapshots >= 5);
    for (const FakeTask& t : g_tasks) CR_CHECK_EQ(t.refs, 0);
    g_container = nullptr;
}

static void register_during_cancel(FakeContainer& fc, FakeTask& t) {
    if (&t != &g_tasks[0]) return;
    static FakeTask late;
    late = FakeTask{};
    std::lock_guard<std::mutex> lock(fc.mutex);
    fc.items.push_back(&late);
}

static void test_Q3_1361_registered_during_drain() {
    std::fprintf(stderr, "Q3-1361: items registered while draining are cancelled and drained\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 2);
    fc.on_cancel = &register_during_cancel;
    fn(&fc);
    CR_CHECK(fc.items.empty());
    CR_CHECK_EQ(fc.removals, 3);
    g_container = nullptr;
}

static FakeTask g_gap_task;

static void register_in_gap(FakeContainer& fc) {
    g_gap_task = FakeTask{};
    CR_CHECK(fake_register(fc, g_gap_task));
    fc.in_gap = nullptr;
}

static void test_Q3_1361_registered_in_final_gap() {
    std::fprintf(stderr, "Q3-1361: an item registered after the empty snapshot is drained, not left live\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 0);
    fc.in_gap = &register_in_gap;
    fn(&fc);
    CR_CHECK(fc.items.empty());
    CR_CHECK_EQ(g_gap_task.cancels, 1);
    CR_CHECK_EQ(g_gap_task.refs, 0);
    CR_CHECK_EQ(fc.removals, 1);
    g_container = nullptr;
}

static void test_Q3_1361_empty_on_return() {
    std::fprintf(stderr, "Q3-1361: the container is empty on return and keeps accepting registrations\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 3);
    fn(&fc);
    CR_CHECK(fc.items.empty());
    FakeTask late;
    CR_CHECK(fake_register(fc, late));
    CR_CHECK_EQ(fc.items.size(), size_t{1});
    g_container = nullptr;
}

static void test_Q3_1361_each_binding_required() {
    std::fprintf(stderr, "Q3-1361: each task binding is required; unbound means no container access\n");
    struct Slot { const char* name; void (*fn)(void); };
    const Slot slots[] = {
        {"core.fn.task_container_snapshot", reinterpret_cast<void(*)(void)>(&fake_snapshot)},
        {"core.fn.task_container_remove", reinterpret_cast<void(*)(void)>(&fake_remove)},
        {"core.fn.task_container_close_if_empty", reinterpret_cast<void(*)(void)>(&fake_close_if_empty)},
        {"core.fn.task_item_claim_cancel", reinterpret_cast<void(*)(void)>(&fake_claim)},
        {"core.fn.task_item_cancel", reinterpret_cast<void(*)(void)>(&fake_cancel)},
        {"core.fn.task_item_finished", reinterpret_cast<void(*)(void)>(&fake_finished)},
        {"core.fn.task_item_release", reinterpret_cast<void(*)(void)>(&fake_release)},
    };
    for (const Slot& missing : slots) {
        reset_state();
        g_log_levels.clear();
        g_log_text.clear();
        ol::cr::Bindings bind = make_bindings();
        bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
        for (const Slot& slot : slots)
            if (&slot != &missing) bind.set_fn(slot.name, slot.fn);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<DrainExport>(1361);
        FakeContainer fc;
        g_container = &fc;
        fill_container(fc, 2);
        g_fatal_error_calls = 0;
        fn(&fc);
        CR_CHECK_EQ(g_fatal_error_calls, 0);
        CR_CHECK_EQ(fc.snapshots, 0);
        CR_CHECK_EQ(fc.items.size(), size_t{2});
        CR_CHECK(g_log_text.find(std::string("CancelDrainTaskContainer: ") + missing.name + " is unbound") != std::string::npos);
        g_container = nullptr;
    }
}

static std::thread g_finisher;

static void finish_later(FakeContainer& fc, FakeTask& t) {
    g_finisher = std::thread([&fc, &t] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::lock_guard<std::mutex> lock(fc.mutex);
        t.finished = true;
    });
}

static void test_Q3_1361_async_completion() {
    std::fprintf(stderr, "Q3-1361: waits for an item that finishes on another thread\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 1);
    g_tasks[0].finish_on_cancel = false;
    fc.on_cancel = &finish_later;
    fn(&fc);
    CR_CHECK(g_tasks[0].finished);
    CR_CHECK(fc.items.empty());
    g_finisher.join();
    CR_CHECK_EQ(g_tasks[0].cancels, 1);
    CR_CHECK_EQ(g_tasks[0].refs, 0);
    g_container = nullptr;
}

static bool g_mark_in_cancel = false;
static bool g_mark_other_in_cancel = true;
static bool g_mark_on_other_thread = true;
static bool g_nested_inner = false;
static bool g_nested_outer_after_inner = false;
static bool g_nested_inner_seen_outer = false;
static FakeContainer g_other_container;
static void (*g_inner_drain)(void*) = nullptr;
static FakeTask g_inner_task;

static void probe_marks(FakeContainer& fc, FakeTask&) {
    g_mark_in_cancel = ol_cr_noname_thread_is_draining(&fc);
    g_mark_other_in_cancel = ol_cr_noname_thread_is_draining(&g_other_container);
    bool other = true;
    std::thread t([&] { other = ol_cr_noname_thread_is_draining(&fc); });
    t.join();
    g_mark_on_other_thread = other;
}

static void test_Q3_1361_thread_mark() {
    std::fprintf(stderr, "Q3-1361: per-thread draining mark\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);

    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 1);
    fc.on_cancel = &probe_marks;
    CR_CHECK(!ol_cr_noname_thread_is_draining(&fc));
    fn(&fc);
    CR_CHECK(g_mark_in_cancel);
    CR_CHECK(!g_mark_other_in_cancel);
    CR_CHECK(!g_mark_on_other_thread);
    CR_CHECK(!ol_cr_noname_thread_is_draining(&fc));
    g_container = nullptr;
}

static FakeContainer* g_outer = nullptr;

static void nested_cancel(FakeContainer& fc, FakeTask&) {
    if (g_nested_inner) {
        g_nested_inner_seen_outer = ol_cr_noname_thread_is_draining(&g_other_container) &&
                                    ol_cr_noname_thread_is_draining(g_outer);
        return;
    }
    g_outer = &fc;
    g_nested_inner = true;
    g_other_container.items.assign(1, &g_inner_task);
    g_inner_task = FakeTask{};
    g_container = &g_other_container;
    g_other_container.on_cancel = &nested_cancel;
    g_inner_drain(&g_other_container);
    g_container = &fc;
    g_nested_outer_after_inner = ol_cr_noname_thread_is_draining(&fc) &&
                                 !ol_cr_noname_thread_is_draining(&g_other_container);
}

static void test_Q3_1361_nested() {
    std::fprintf(stderr, "Q3-1361: nested drains restore the previous mark\n");
    reset_state();
    ol::cr::Bindings bind = make_task_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);
    g_inner_drain = fn;

    g_nested_inner = false;
    g_nested_outer_after_inner = false;
    g_nested_inner_seen_outer = false;
    FakeContainer fc;
    g_container = &fc;
    fill_container(fc, 1);
    fc.on_cancel = &nested_cancel;
    fn(&fc);
    CR_CHECK(g_nested_inner);
    CR_CHECK(g_nested_inner_seen_outer);
    CR_CHECK(g_nested_outer_after_inner);
    CR_CHECK(g_other_container.items.empty());
    CR_CHECK(fc.items.empty());
    CR_CHECK(!ol_cr_noname_thread_is_draining(&fc));
    CR_CHECK(!ol_cr_noname_thread_is_draining(&g_other_container));
    g_other_container.on_cancel = nullptr;
    g_container = nullptr;
}

static void test_Q3_1361_never_fatal() {
    std::fprintf(stderr, "Q3-1361: never fatal\n");
    reset_state();
    g_log_levels.clear();
    g_log_text.clear();

    /* Operations unbound: logged, returns, no fatal error. */
    {
        ol::cr::Bindings bind = make_bindings();
        bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<DrainExport>(1361);
        CR_CHECK(fn != nullptr);
        g_fatal_error_calls = 0;
        int dummy = 0;
        fn(&dummy);
        fn(nullptr);
        CR_CHECK_EQ(g_fatal_error_calls, 0);
        CR_CHECK(g_log_text.find("core.fn.task_container_snapshot") != std::string::npos);
    }

    /* An item that throws on cancel is retried until it finishes. */
    {
        ol::cr::Bindings bind = make_task_bindings();
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<DrainExport>(1361);
        FakeContainer fc;
        g_container = &fc;
        fill_container(fc, 1);
        g_tasks[0].throw_on_cancel = true;
        g_tasks[0].finish_on_cancel = false;
        g_tasks[0].finish_after_snapshots = 3;
        g_fatal_error_calls = 0;
        fn(&fc);
        CR_CHECK_EQ(g_fatal_error_calls, 0);
        CR_CHECK(fc.items.empty());
        CR_CHECK_EQ(g_tasks[0].cancels, 1);
        CR_CHECK_EQ(g_tasks[0].refs, 0);
        g_container = nullptr;
    }
}

static void test_Q3_1361_full_pointer() {
    std::fprintf(stderr, "Q3-1361: the container is a full 64-bit pointer\n");
    reset_state();
    static void* seen = nullptr;
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.task_container_snapshot", reinterpret_cast<void(*)(void)>(+[](void* c, void**, uint32_t) -> uint32_t {
        seen = c;
        return 0;
    }));
    bind.set_fn("core.fn.task_container_remove", reinterpret_cast<void(*)(void)>(&fake_remove));
    bind.set_fn("core.fn.task_container_close_if_empty", reinterpret_cast<void(*)(void)>(+[](void* c) -> bool {
        CR_CHECK(seen == c);
        return true;
    }));
    bind.set_fn("core.fn.task_item_claim_cancel", reinterpret_cast<void(*)(void)>(&fake_claim));
    bind.set_fn("core.fn.task_item_cancel", reinterpret_cast<void(*)(void)>(&fake_cancel));
    bind.set_fn("core.fn.task_item_finished", reinterpret_cast<void(*)(void)>(&fake_finished));
    bind.set_fn("core.fn.task_item_release", reinterpret_cast<void(*)(void)>(&fake_release));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DrainExport>(1361);
    void* wide = reinterpret_cast<void*>(static_cast<uintptr_t>(sizeof(void*) == 8 ? 0x00007F1234567890ull : 0x12345678u));
    fn(wide);
    CR_CHECK(seen == wide);
}

/* ── Q4: 217 floor-item label limit ──────────────────────────────────── */

static void test_Q4_217() {
    std::fprintf(stderr, "Q4-217: floor-item display limit\n");
    reset_state();
    uint32_t limit = 0;
    ol::cr::Bindings bind = make_bindings();
    bind.set_var("core.config.floor_item_display_limit", &limit);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<uint32_t(void)>(217);
    CR_CHECK(fn != nullptr);

    /* Before any config is read the host variable is still 0: 217 answers the default, never 0. */
    CR_CHECK_EQ(fn(), 32u);
    limit = 32;
    CR_CHECK_EQ(fn(), 32u);
    limit = 33;
    CR_CHECK_EQ(fn(), 33u);
    limit = 64;
    CR_CHECK_EQ(fn(), 64u);
    limit = 128;
    CR_CHECK_EQ(fn(), 128u);

    /* A reload is seen by the next call. */
    limit = 50;
    CR_CHECK_EQ(fn(), 50u);
    limit = 100;
    CR_CHECK_EQ(fn(), 100u);

    /* Values the config would have rejected never reach the game. */
    for (uint32_t bad : {0u, 1u, 31u, 129u, 1000u, 0xFFFFFFFFu, 0x80000020u}) {
        limit = bad;
        CR_CHECK_EQ(fn(), 32u);
    }
}

static void test_Q4_217_unbound() {
    std::fprintf(stderr, "Q4-217: setting unbound\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<uint32_t(void)>(217);
    CR_CHECK(fn != nullptr);
    g_fatal_error_calls = 0;
    CR_CHECK_EQ(fn(), 32u);
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

static void test_Q4_217_concurrent_reload() {
    std::fprintf(stderr, "Q4-217: a reload on another thread never shows a partial value\n");
    reset_state();
    alignas(4) uint32_t limit = 32;
    ol::cr::Bindings bind = make_bindings();
    bind.set_var("core.config.floor_item_display_limit", &limit);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<uint32_t(void)>(217);

    std::atomic<bool> stop{false};
    std::thread writer([&] {
        std::atomic_ref<uint32_t> ref(limit);
        uint32_t v = 32;
        while (!stop.load()) {
            v = v == 32 ? 128 : 32;
            ref.store(v, std::memory_order_relaxed);
        }
    });
    int bad = 0;
    for (int i = 0; i < 200000; ++i) {
        const uint32_t v = fn();
        if (v != 32 && v != 128) ++bad;
    }
    stop.store(true);
    writer.join();
    CR_CHECK_EQ(bad, 0);
}

/* ── Q5: package-cache async operations (1362, 1367, 1368) ───────────── */

constexpr intptr_t kManagerContainerOffset = 0x18;
constexpr intptr_t kOpCancelFlagOffset = 0x2B;
constexpr intptr_t kSpanStateOffset = 0x21;
constexpr intptr_t kSpanPendingOffset = 0x28;
constexpr intptr_t kSpanOwnerOffset = 0x38;
constexpr intptr_t kSpanCompletionOffset = 0x60;
constexpr intptr_t kOwnerQueueOffset = 0x70;
constexpr uint8_t kSpanStateFinished = 9;

struct CancelCall { void* manager; uint64_t id; };
std::vector<CancelCall> g_cancel_calls;
struct WithdrawCall { void* queue; void* request; };
std::vector<WithdrawCall> g_withdraw_calls;
bool g_withdraw_result = false;
struct CompleteCall { void* iface; void* request; uint32_t result; };
std::vector<CompleteCall> g_complete_calls;
std::vector<void*> g_payload_releases;
struct DataCompleteCall {
    void* request; void* handle; uint8_t result; uint32_t detail; void* payload; void* ranges; uint32_t count;
};
std::vector<DataCompleteCall> g_data_complete_calls;

static void fake_cancel_by_id(void* manager, uint64_t id) { g_cancel_calls.push_back({manager, id}); }

static bool fake_withdraw(void* queue, void* request) {
    g_withdraw_calls.push_back({queue, request});
    return g_withdraw_result;
}

static void fake_span_complete(void* iface, void* request, uint32_t result) {
    g_complete_calls.push_back({iface, request, result});
}

static void fake_payload_release(void* payload) { g_payload_releases.push_back(payload); }

static void fake_data_complete(void* request, void* handle, uint8_t result, uint32_t detail,
                               void* payload, void* ranges, uint32_t count) {
    g_data_complete_calls.push_back({request, handle, result, detail, payload, ranges, count});
}

static void reset_async_state() {
    g_cancel_calls.clear();
    g_withdraw_calls.clear();
    g_withdraw_result = false;
    g_complete_calls.clear();
    g_payload_releases.clear();
    g_data_complete_calls.clear();
    g_log_levels.clear();
    g_log_text.clear();
}

struct AsyncOptions {
    bool cancel_by_id = true;
    bool container_field = true;
    bool cancel_flag_field = true;
    bool span_fields = true;
    bool span_state_const = true;
    bool withdraw = true;
    bool span_complete = true;
    bool payload_release = true;
    bool data_complete = true;
};

static ol::cr::Bindings make_async_bindings(const AsyncOptions& o = {}) {
    ol::cr::Bindings b = make_task_bindings();
    if (o.cancel_by_id) b.set_fn("game.slot.async_cancel_by_id", reinterpret_cast<void(*)(void)>(&fake_cancel_by_id));
    if (o.container_field) b.set_field("game.field.async_manager.container", kManagerContainerOffset);
    if (o.cancel_flag_field) b.set_field("game.field.async_op.cancel_flag", kOpCancelFlagOffset);
    if (o.span_fields) {
        b.set_field("game.field.span_op.state", kSpanStateOffset);
        b.set_field("game.field.span_op.pending_request", kSpanPendingOffset);
        b.set_field("game.field.span_op.owner", kSpanOwnerOffset);
        b.set_field("game.field.span_op.completion_interface", kSpanCompletionOffset);
        b.set_field("game.field.span_owner.request_queue", kOwnerQueueOffset);
    }
    if (o.span_state_const) b.set_const("game.const.span_op_state_finished", kSpanStateFinished);
    if (o.withdraw) b.set_fn("game.fn.request_queue_withdraw", reinterpret_cast<void(*)(void)>(&fake_withdraw));
    if (o.span_complete) b.set_fn("game.fn.span_op_complete", reinterpret_cast<void(*)(void)>(&fake_span_complete));
    if (o.payload_release) b.set_fn("game.fn.payload_release", reinterpret_cast<void(*)(void)>(&fake_payload_release));
    if (o.data_complete) b.set_fn("game.slot.data_request_complete", reinterpret_cast<void(*)(void)>(&fake_data_complete));
    return b;
}

using CancelByIdExport = void(void*, uint64_t);

static void test_Q5_1362_forwards() {
    std::fprintf(stderr, "Q5-1362: cancel by id forwards unchanged\n");
    reset_state();
    reset_async_state();
    ol::cr::Bindings bind = make_async_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<CancelByIdExport>(1362);
    CR_CHECK(fn != nullptr);

    alignas(16) unsigned char manager[0x40] = {};
    const uint64_t wide_id = 0xFEDCBA9876543210ull;
    fn(manager, wide_id);
    CR_CHECK_EQ(g_cancel_calls.size(), size_t{1});
    CR_CHECK(g_cancel_calls[0].manager == manager);
    CR_CHECK_EQ(g_cancel_calls[0].id, wide_id);

    /* A null manager still goes to the game routine, which logs its own error. */
    fn(nullptr, 7);
    CR_CHECK_EQ(g_cancel_calls.size(), size_t{2});
    CR_CHECK(g_cancel_calls[1].manager == nullptr);
    CR_CHECK_EQ(g_cancel_calls[1].id, uint64_t{7});

    /* A full 64-bit manager pointer reaches the game unchanged. */
    void* wide_manager = reinterpret_cast<void*>(static_cast<uintptr_t>(sizeof(void*) == 8 ? 0x00007F1234567000ull : 0x12345000u));
    g_cancel_calls.clear();
    // Not draining it, so the game sees it without 1362 ever dereferencing it.
    fn(wide_manager, 0);
    CR_CHECK_EQ(g_cancel_calls.size(), size_t{1});
    CR_CHECK(g_cancel_calls[0].manager == wide_manager);
    CR_CHECK_EQ(g_cancel_calls[0].id, uint64_t{0});
    CR_CHECK(g_log_text.empty());
}

/* The manager the game would hold for a container that sits kManagerContainerOffset into it. */
static void* manager_of(const FakeContainer& fc) {
    return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(&fc) - static_cast<uintptr_t>(kManagerContainerOffset));
}

static std::vector<size_t> g_probe_calls_during;
static void (*g_probe_fn)(void*, uint64_t) = nullptr;
static void* g_probe_other_manager = nullptr;
static bool g_probe_other_thread_forwarded = false;
static bool g_probe_nested = false;

static void probe_1362_in_drain(FakeContainer& fc, FakeTask&) {
    void* manager = manager_of(fc);
    const size_t before = g_cancel_calls.size();
    g_probe_fn(manager, 1);
    g_probe_calls_during.push_back(g_cancel_calls.size() - before);
    const size_t before_other = g_cancel_calls.size();
    g_probe_fn(g_probe_other_manager, 2);
    g_probe_calls_during.push_back(g_cancel_calls.size() - before_other);
    std::thread t([&] {
        const size_t b = g_cancel_calls.size();
        g_probe_fn(manager, 3);
        g_probe_other_thread_forwarded = g_cancel_calls.size() == b + 1;
    });
    t.join();
}

static void test_Q5_1362_draining() {
    std::fprintf(stderr, "Q5-1362: skipped while this thread drains the manager's container\n");
    reset_state();
    reset_async_state();
    ol::cr::Bindings bind = make_async_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<CancelByIdExport>(1362);
    auto drain = exports.find_by_ordinal<DrainExport>(1361);
    g_probe_fn = fn;
    g_probe_calls_during.clear();
    g_probe_other_thread_forwarded = false;

    static FakeContainer fc;
    void* manager = manager_of(fc);
    unsigned char other_manager[0x40] = {};
    g_probe_other_manager = other_manager;

    g_container = &fc;
    fill_container(fc, 1);
    fc.on_cancel = &probe_1362_in_drain;
    drain(&fc);
    CR_CHECK_EQ(g_probe_calls_during.size(), size_t{2});
    CR_CHECK_EQ(g_probe_calls_during[0], size_t{0});   /* same manager, same thread: skipped */
    CR_CHECK_EQ(g_probe_calls_during[1], size_t{1});   /* another manager: forwarded */
    CR_CHECK(g_probe_other_thread_forwarded);          /* another thread: forwarded */

    /* After the drain the same call is forwarded again. */
    g_cancel_calls.clear();
    fn(manager, 5);
    CR_CHECK_EQ(g_cancel_calls.size(), size_t{1});
    g_container = nullptr;
    fc.on_cancel = nullptr;
}

static void nested_1362_probe(FakeContainer& fc, FakeTask&) {
    static FakeContainer inner;
    static FakeTask inner_task;
    if (g_probe_nested) {
        /* Inside the inner drain: both managers count as draining. */
        void* outer_mgr = g_probe_other_manager;
        void* inner_mgr = manager_of(fc);
        const size_t before = g_cancel_calls.size();
        g_probe_fn(outer_mgr, 1);
        g_probe_fn(inner_mgr, 2);
        g_probe_calls_during.push_back(g_cancel_calls.size() - before);
        return;
    }
    g_probe_nested = true;
    inner_task = FakeTask{};
    inner.items.assign(1, &inner_task);
    inner.on_cancel = &nested_1362_probe;
    FakeContainer* saved = g_container;
    g_container = &inner;
    g_inner_drain(&inner);
    g_container = saved;
    /* Back in the outer drain only the outer manager is marked. */
    void* outer_mgr = g_probe_other_manager;
    void* inner_mgr = manager_of(inner);
    const size_t before = g_cancel_calls.size();
    g_probe_fn(outer_mgr, 3);
    g_probe_fn(inner_mgr, 4);
    g_probe_calls_during.push_back(g_cancel_calls.size() - before);
    inner.on_cancel = nullptr;
}

static void test_Q5_1362_nested() {
    std::fprintf(stderr, "Q5-1362: nested drains mark both containers\n");
    reset_state();
    reset_async_state();
    ol::cr::Bindings bind = make_async_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<CancelByIdExport>(1362);
    auto drain = exports.find_by_ordinal<DrainExport>(1361);
    g_probe_fn = fn;
    g_inner_drain = drain;
    g_probe_calls_during.clear();
    g_probe_nested = false;

    static FakeContainer fc;
    g_probe_other_manager = manager_of(fc);
    g_container = &fc;
    fill_container(fc, 1);
    fc.on_cancel = &nested_1362_probe;
    drain(&fc);
    CR_CHECK_EQ(g_probe_calls_during.size(), size_t{2});
    CR_CHECK_EQ(g_probe_calls_during[0], size_t{0});   /* inner drain: both skipped */
    CR_CHECK_EQ(g_probe_calls_during[1], size_t{1});   /* outer again: outer skipped, inner forwarded */
    g_container = nullptr;
    fc.on_cancel = nullptr;
}

static void test_Q5_1362_unbound() {
    std::fprintf(stderr, "Q5-1362: unbound bindings\n");
    reset_state();
    reset_async_state();
    g_fatal_error_calls = 0;
    {
        AsyncOptions o;
        o.cancel_by_id = false;
        ol::cr::Bindings bind = make_async_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<CancelByIdExport>(1362);
        unsigned char manager[0x40] = {};
        fn(manager, 1);
        CR_CHECK(g_cancel_calls.empty());
        CR_CHECK(g_log_text.find("game.slot.async_cancel_by_id") != std::string::npos);
    }
    reset_async_state();
    {
        AsyncOptions o;
        o.container_field = false;
        ol::cr::Bindings bind = make_async_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<CancelByIdExport>(1362);
        unsigned char manager[0x40] = {};
        fn(manager, 1);
        CR_CHECK(g_cancel_calls.empty());
        CR_CHECK(g_log_text.find("game.field.async_manager.container") != std::string::npos);
        g_log_text.clear();
        fn(nullptr, 2);   /* no manager to inspect: the game routine still runs */
        CR_CHECK_EQ(g_cancel_calls.size(), size_t{1});
        CR_CHECK(g_log_text.empty());
    }
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

struct SpanOp {
    alignas(16) unsigned char bytes[0x100];
    unsigned char owner_bytes[0x100];
};

static void init_span_op(SpanOp& op, uint8_t state, void* request) {
    std::memset(op.bytes, 0xFF, sizeof(op.bytes));
    std::memset(op.owner_bytes, 0, sizeof(op.owner_bytes));
    op.bytes[kSpanStateOffset] = state;
    std::memcpy(op.bytes + kSpanPendingOffset, &request, sizeof(request));
    void* owner = op.owner_bytes;
    std::memcpy(op.bytes + kSpanOwnerOffset, &owner, sizeof(owner));
}

using SpanCancelExport = void(void*);

static void test_Q5_1367() {
    std::fprintf(stderr, "Q5-1367: span-stream cancel withdraws the request and completes the operation\n");
    reset_state();
    reset_async_state();
    ol::cr::Bindings bind = make_async_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<SpanCancelExport>(1367);
    CR_CHECK(fn != nullptr);

    int request_object = 0;
    void* request = &request_object;
    SpanOp op;

    /* Finished operation: nothing happens at all. */
    init_span_op(op, kSpanStateFinished, request);
    fn(op.bytes);
    CR_CHECK(g_withdraw_calls.empty());
    CR_CHECK(g_complete_calls.empty());

    /* No pending request: nothing happens. */
    init_span_op(op, 2, nullptr);
    fn(op.bytes);
    CR_CHECK(g_withdraw_calls.empty());
    CR_CHECK(g_complete_calls.empty());

    /* Request already handed to a worker: withdrawn is refused and the operation is left alone. */
    init_span_op(op, 2, request);
    g_withdraw_result = false;
    fn(op.bytes);
    CR_CHECK_EQ(g_withdraw_calls.size(), size_t{1});
    CR_CHECK(g_withdraw_calls[0].queue == op.owner_bytes + kOwnerQueueOffset);
    CR_CHECK(g_withdraw_calls[0].request == request);
    CR_CHECK(g_complete_calls.empty());

    /* Request still waiting: withdrawn, and the operation completes at once with result 0. */
    g_withdraw_calls.clear();
    g_withdraw_result = true;
    fn(op.bytes);
    CR_CHECK_EQ(g_withdraw_calls.size(), size_t{1});
    CR_CHECK_EQ(g_complete_calls.size(), size_t{1});
    CR_CHECK(g_complete_calls[0].iface == op.bytes + kSpanCompletionOffset);
    CR_CHECK(g_complete_calls[0].request == request);
    CR_CHECK_EQ(g_complete_calls[0].result, 0u);

    /* Any state byte other than the finished one takes the same path; only that one byte counts. */
    for (uint8_t state : {uint8_t{0}, uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{8}, uint8_t{10}, uint8_t{255}}) {
        g_withdraw_calls.clear();
        g_complete_calls.clear();
        init_span_op(op, state, request);
        fn(op.bytes);
        CR_CHECK_EQ(g_withdraw_calls.size(), size_t{1});
        CR_CHECK_EQ(g_complete_calls.size(), size_t{1});
    }

    /* No owner: nothing to ask. Null operation: tolerated. */
    g_withdraw_calls.clear();
    g_complete_calls.clear();
    init_span_op(op, 2, request);
    void* no_owner = nullptr;
    std::memcpy(op.bytes + kSpanOwnerOffset, &no_owner, sizeof(no_owner));
    fn(op.bytes);
    fn(nullptr);
    CR_CHECK(g_withdraw_calls.empty());
    CR_CHECK(g_complete_calls.empty());
    CR_CHECK(g_log_text.empty());
}

static void test_Q5_1367_unbound() {
    std::fprintf(stderr, "Q5-1367: unbound bindings are logged, never fatal\n");
    reset_state();
    g_fatal_error_calls = 0;
    int request_object = 0;
    SpanOp op;
    struct Case { AsyncOptions options; const char* name; };
    Case cases[4];
    cases[3].options.span_state_const = false;
    cases[3].name = "game.const.span_op_state_finished";
    cases[0].options.span_fields = false;
    cases[0].name = "game.field.span_op.state";
    cases[1].options.withdraw = false;
    cases[1].name = "game.fn.request_queue_withdraw";
    cases[2].options.span_complete = false;
    cases[2].name = "game.fn.span_op_complete";
    for (const Case& c : cases) {
        reset_async_state();
        ol::cr::Bindings bind = make_async_bindings(c.options);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<SpanCancelExport>(1367);
        init_span_op(op, 2, &request_object);
        g_withdraw_result = true;
        fn(op.bytes);
        CR_CHECK(g_withdraw_calls.empty());
        CR_CHECK(g_complete_calls.empty());
        CR_CHECK(g_log_text.find(c.name) != std::string::npos);
    }
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

/* A state byte of 0 must not read as "finished" when the finished-state constant is unbound. */
static void test_Q5_1367_unbound_constant() {
    std::fprintf(stderr, "Q5-1367: unbound finished-state constant never acts on 0, logged once\n");
    reset_state();
    reset_async_state();
    g_fatal_error_calls = 0;
    AsyncOptions options;
    options.span_state_const = false;
    ol::cr::Bindings bind = make_async_bindings(options);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<SpanCancelExport>(1367);
    int request_object = 0;
    SpanOp op;
    g_withdraw_result = true;
    for (uint8_t state : {uint8_t{0}, uint8_t{2}}) {
        init_span_op(op, state, &request_object);
        fn(op.bytes);
        fn(op.bytes);
    }
    CR_CHECK(g_withdraw_calls.empty());
    CR_CHECK(g_complete_calls.empty());
    size_t lines = 0;
    for (size_t at = g_log_text.find("game.const.span_op_state_finished"); at != std::string::npos;
         at = g_log_text.find("game.const.span_op_state_finished", at + 1))
        ++lines;
    CR_CHECK_EQ(lines, size_t{1});
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

using DataFilterExport = void(void*, void*, uint8_t, uint32_t, void*, void*, uint32_t);

static void test_Q5_1368() {
    std::fprintf(stderr, "Q5-1368: completion filter\n");
    reset_state();
    reset_async_state();
    ol::cr::Bindings bind = make_async_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<DataFilterExport>(1368);
    CR_CHECK(fn != nullptr);

    unsigned char request[0x80];
    int handle = 0, payload = 0, ranges = 0;

    /* Cancel flag clear (other bits of the byte may be set): the game's handler gets every argument unchanged. */
    for (uint8_t flag_byte : {uint8_t{0}, uint8_t{0xFE}, uint8_t{0x80}}) {
        g_data_complete_calls.clear();
        std::memset(request, 0, sizeof(request));
        request[kOpCancelFlagOffset] = flag_byte;
        fn(request, &handle, 0x11, 0xDEADBEEFu, &payload, &ranges, 3);
        CR_CHECK_EQ(g_data_complete_calls.size(), size_t{1});
        const DataCompleteCall& c = g_data_complete_calls[0];
        CR_CHECK(c.request == request);
        CR_CHECK(c.handle == &handle);
        CR_CHECK_EQ(c.result, uint8_t{0x11});
        CR_CHECK_EQ(c.detail, 0xDEADBEEFu);
        CR_CHECK(c.payload == &payload);
        CR_CHECK(c.ranges == &ranges);
        CR_CHECK_EQ(c.count, 3u);
        CR_CHECK(g_payload_releases.empty());
    }

    /* Cancel flag set: only the payload is freed, with no handler call. */
    for (uint8_t flag_byte : {uint8_t{1}, uint8_t{0xFF}, uint8_t{0x81}}) {
        g_data_complete_calls.clear();
        g_payload_releases.clear();
        std::memset(request, 0, sizeof(request));
        request[kOpCancelFlagOffset] = flag_byte;
        fn(request, &handle, 0, 0, &payload, &ranges, 3);
        CR_CHECK(g_data_complete_calls.empty());
        CR_CHECK_EQ(g_payload_releases.size(), size_t{1});
        CR_CHECK(g_payload_releases[0] == &payload);
    }

    /* Cancelled with no payload: nothing at all, and no fault. */
    g_payload_releases.clear();
    fn(request, &handle, 5, 6, nullptr, nullptr, 0);
    CR_CHECK(g_payload_releases.empty());
    CR_CHECK(g_data_complete_calls.empty());
    CR_CHECK(g_log_text.empty());
}

static void test_Q5_1368_unbound() {
    std::fprintf(stderr, "Q5-1368: unbound bindings are logged, never fatal\n");
    reset_state();
    g_fatal_error_calls = 0;
    unsigned char request[0x80] = {};
    int payload = 0;

    struct Case { AsyncOptions options; bool cancelled; const char* name; };
    Case cases[3];
    cases[0].options.cancel_flag_field = false;
    cases[0].cancelled = false;
    cases[0].name = "game.field.async_op.cancel_flag";
    cases[1].options.data_complete = false;
    cases[1].cancelled = false;
    cases[1].name = "game.slot.data_request_complete";
    cases[2].options.payload_release = false;
    cases[2].cancelled = true;
    cases[2].name = "game.fn.payload_release";
    for (const Case& c : cases) {
        reset_async_state();
        ol::cr::Bindings bind = make_async_bindings(c.options);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<DataFilterExport>(1368);
        request[kOpCancelFlagOffset] = c.cancelled ? 1 : 0;
        fn(request, nullptr, 0, 0, &payload, nullptr, 0);
        CR_CHECK(g_data_complete_calls.empty());
        CR_CHECK(g_payload_releases.empty());
        CR_CHECK(g_log_text.find(c.name) != std::string::npos);
    }
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

static void test_Q5_no_dead_ordinals() {
    std::fprintf(stderr, "Q5: ordinals 1363-1366 are not defined\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    for (uint32_t ord : {1363u, 1364u, 1365u, 1366u})
        CR_CHECK(exports.find_by_ordinal<void(void)>(ord) == nullptr);
}

/* ── Q5: 1370 monster-death hook ─────────────────────────────────────── */

constexpr intptr_t kDeathEventUnitOffset = 0x28;
constexpr intptr_t kDeathEventKillerOffset = 0x30;
constexpr intptr_t kGameIdOffset = 0x18;
constexpr intptr_t kGameDifficultyOffset = 0x44;
constexpr intptr_t kUnitKindOffset = 0x04;
constexpr intptr_t kUnitClassOffset = 0x10;
constexpr intptr_t kUnitIdOffset = 0x18;
constexpr intptr_t kUnitDataOffset = 0x20;
constexpr intptr_t kMonsterLevelOffset = 0x4C;
constexpr intptr_t kMonsterKind = 6;

struct FakeUnit {
    alignas(16) unsigned char bytes[0x80];
};

static void init_unit(FakeUnit& u, uint32_t kind, uint32_t cls, uint32_t id, void* data) {
    std::memset(u.bytes, 0xAA, sizeof(u.bytes));
    std::memcpy(u.bytes + kUnitKindOffset, &kind, 4);
    std::memcpy(u.bytes + kUnitClassOffset, &cls, 4);
    std::memcpy(u.bytes + kUnitIdOffset, &id, 4);
    std::memcpy(u.bytes + kUnitDataOffset, &data, sizeof(data));
}

struct DeathWorld {
    alignas(16) unsigned char game[0x100];
    alignas(16) unsigned char death_event[0x80];
    alignas(16) unsigned char monster_data[0x80];
    FakeUnit monster;
    FakeUnit killer;
};

static void init_world(DeathWorld& w, bool with_killer, bool with_monster_data) {
    std::memset(w.game, 0, sizeof(w.game));
    std::memset(w.monster_data, 0, sizeof(w.monster_data));
    const uint16_t game_id = 0x1234;
    const uint8_t difficulty = 2;
    const int32_t level = 83;
    std::memcpy(w.game + kGameIdOffset, &game_id, 2);
    std::memcpy(w.game + kGameDifficultyOffset, &difficulty, 1);
    std::memcpy(w.monster_data + kMonsterLevelOffset, &level, 4);
    init_unit(w.monster, static_cast<uint32_t>(kMonsterKind), 0x2A1, 0x7001, with_monster_data ? w.monster_data : nullptr);
    init_unit(w.killer, 0, 0x03, 0x9002, nullptr);
    void* unit = w.monster.bytes;
    void* killer = with_killer ? static_cast<void*>(w.killer.bytes) : nullptr;
    std::memset(w.death_event, 0, sizeof(w.death_event));
    std::memcpy(w.death_event + kDeathEventUnitOffset, &unit, sizeof(unit));
    std::memcpy(w.death_event + kDeathEventKillerOffset, &killer, sizeof(killer));
}

struct DeathTrace {
    std::vector<std::string> order;
    void* original_game = nullptr;
    void* original_event = nullptr;
    uint32_t words[14] = {};
    size_t dispatch_count = 0;
    DeathWorld* world = nullptr;
    bool mutate_in_original = false;
};
DeathTrace g_death;

static void fake_monster_death_original(void* game, void* event) {
    g_death.order.push_back("original");
    g_death.original_game = game;
    g_death.original_event = event;
    if (g_death.mutate_in_original && g_death.world) {
        const uint32_t other = 0xDEAD;
        std::memcpy(g_death.world->monster.bytes + kUnitClassOffset, &other, 4);
        std::memcpy(g_death.world->monster.bytes + kUnitIdOffset, &other, 4);
    }
}

static void fake_dispatch_monster_death(const void* event) {
    g_death.order.push_back("dispatch");
    ++g_death.dispatch_count;
    std::memcpy(g_death.words, event, sizeof(g_death.words));
}

struct DeathOptions {
    bool original = true;
    bool dispatch = true;
    bool fields = true;
    bool kind_const = true;
};

static ol::cr::Bindings make_death_bindings(const DeathOptions& o = {}) {
    ol::cr::Bindings b = make_bindings();
    if (o.original) b.set_fn("game.slot.monster_death_original", reinterpret_cast<void(*)(void)>(&fake_monster_death_original));
    if (o.dispatch) b.set_fn("core.fn.dispatch_monster_death", reinterpret_cast<void(*)(void)>(&fake_dispatch_monster_death));
    if (o.fields) {
        b.set_field("game.field.death_event.unit", kDeathEventUnitOffset);
        b.set_field("game.field.death_event.killer", kDeathEventKillerOffset);
        b.set_field("game.field.game.id", kGameIdOffset);
        b.set_field("game.field.game.difficulty", kGameDifficultyOffset);
        b.set_field("game.field.unit.kind", kUnitKindOffset);
        b.set_field("game.field.unit.class_id", kUnitClassOffset);
        b.set_field("game.field.unit.id", kUnitIdOffset);
        b.set_field("game.field.unit.data", kUnitDataOffset);
        b.set_field("game.field.monster_data.level_id", kMonsterLevelOffset);
    }
    if (o.kind_const) b.set_const("game.const.unit_kind_monster", kMonsterKind);
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    return b;
}

using MonsterDeathExport = void(void*, void*);

static void reset_death() {
    g_death = DeathTrace{};
    g_log_levels.clear();
    g_log_text.clear();
}

static void test_Q5_1370_event() {
    std::fprintf(stderr, "Q5-1370: original first, then the 0x38-byte event\n");
    reset_state();
    reset_death();
    ol::cr::Bindings bind = make_death_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
    CR_CHECK(fn != nullptr);

    DeathWorld w;
    init_world(w, true, true);
    g_death.world = &w;
    g_death.mutate_in_original = true;   /* the event holds the values from before the game's handler ran */
    fn(w.game, w.death_event);

    CR_CHECK_EQ(g_death.order.size(), size_t{2});
    CR_CHECK(g_death.order[0] == "original");
    CR_CHECK(g_death.order[1] == "dispatch");
    CR_CHECK(g_death.original_game == w.game);
    CR_CHECK(g_death.original_event == w.death_event);
    const uint32_t expected[14] = {
        0x38, 0, 0x1234, 2, 83, 0,
        1, 0x7001, 0x2A1, 0,
        0, 0x9002, 0x03, 0,
    };
    for (int i = 0; i < 14; ++i) CR_CHECK_EQ(g_death.words[i], expected[i]);
    CR_CHECK(g_log_text.empty());
}

static void test_Q5_1370_absent_parts() {
    std::fprintf(stderr, "Q5-1370: no killer, no monster data\n");
    reset_state();
    reset_death();
    ol::cr::Bindings bind = make_death_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);

    DeathWorld w;
    init_world(w, false, false);
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.dispatch_count, size_t{1});
    CR_CHECK_EQ(g_death.words[4], 0xFFFFFFFFu);          /* level */
    CR_CHECK_EQ(g_death.words[10], 0xFFFFFFFFu);         /* killer type */
    CR_CHECK_EQ(g_death.words[11], 0xFFFFFFFFu);         /* killer id */
    CR_CHECK_EQ(g_death.words[12], 0xFFFFFFFFu);         /* killer class */
    CR_CHECK_EQ(g_death.words[13], 0u);
}

static void test_Q5_1370_no_event() {
    std::fprintf(stderr, "Q5-1370: the game's handler still runs when no event is due\n");
    reset_state();
    reset_death();
    ol::cr::Bindings bind = make_death_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);

    DeathWorld w;
    /* A unit that is not a monster. */
    init_world(w, true, true);
    const uint32_t player = 0;
    std::memcpy(w.monster.bytes + kUnitKindOffset, &player, 4);
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.order.size(), size_t{1});
    CR_CHECK(g_death.order[0] == "original");

    /* Null game, null event, null dying unit. */
    reset_death();
    init_world(w, true, true);
    fn(nullptr, w.death_event);
    CR_CHECK(g_death.original_game == nullptr);
    CR_CHECK(g_death.original_event == w.death_event);
    fn(w.game, nullptr);
    CR_CHECK(g_death.original_game == w.game);
    CR_CHECK(g_death.original_event == nullptr);
    void* no_unit = nullptr;
    std::memcpy(w.death_event + kDeathEventUnitOffset, &no_unit, sizeof(no_unit));
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.order.size(), size_t{3});
    CR_CHECK_EQ(g_death.dispatch_count, size_t{0});
    CR_CHECK(g_log_text.empty());
}

static void test_Q5_1370_unbound() {
    std::fprintf(stderr, "Q5-1370: unbound bindings\n");
    reset_state();
    DeathWorld w;
    g_fatal_error_calls = 0;

    /* No plugin host: only the game's handler runs, silently. */
    reset_death();
    {
        DeathOptions o;
        o.dispatch = false;
        ol::cr::Bindings bind = make_death_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
        init_world(w, true, true);
        fn(w.game, w.death_event);
        CR_CHECK_EQ(g_death.order.size(), size_t{1});
        CR_CHECK(g_log_text.empty());
    }
    /* Layout fields missing: the game's handler runs, no event, one ERROR line. */
    reset_death();
    {
        DeathOptions o;
        o.fields = false;
        ol::cr::Bindings bind = make_death_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
        init_world(w, true, true);
        fn(w.game, w.death_event);
        CR_CHECK_EQ(g_death.order.size(), size_t{1});
        CR_CHECK_EQ(g_death.dispatch_count, size_t{0});
        CR_CHECK(g_log_text.find("game.field.death_event.unit") != std::string::npos);
    }
    /* The game's handler unbound: logged; no plugin event without the real death. */
    reset_death();
    {
        DeathOptions o;
        o.original = false;
        ol::cr::Bindings bind = make_death_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());
        auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
        init_world(w, true, true);
        fn(w.game, w.death_event);
        CR_CHECK(g_death.order.empty());
        CR_CHECK(g_log_text.find("game.slot.monster_death_original") != std::string::npos);
    }
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

/* A unit of kind 0 (a player) must not read as a monster when the monster-kind constant is unbound. */
static void test_Q5_1370_unbound_constant() {
    std::fprintf(stderr, "Q5-1370: unbound monster-kind constant never dispatches, logged once\n");
    reset_state();
    reset_death();
    g_fatal_error_calls = 0;
    DeathOptions o;
    o.kind_const = false;
    ol::cr::Bindings bind = make_death_bindings(o);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
    DeathWorld w;
    init_world(w, true, true);
    const uint32_t player = 0;
    std::memcpy(w.monster.bytes + kUnitKindOffset, &player, 4);
    fn(w.game, w.death_event);
    init_world(w, true, true);
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.order.size(), size_t{2});
    CR_CHECK(g_death.order[0] == "original");
    CR_CHECK(g_death.order[1] == "original");
    CR_CHECK_EQ(g_death.dispatch_count, size_t{0});
    size_t lines = 0;
    for (size_t at = g_log_text.find("game.const.unit_kind_monster"); at != std::string::npos;
         at = g_log_text.find("game.const.unit_kind_monster", at + 1))
        ++lines;
    CR_CHECK_EQ(lines, size_t{1});
    CR_CHECK_EQ(g_fatal_error_calls, 0);
}

static void test_Q5_1370_wire_layout_and_repeat() {
    std::fprintf(stderr, "Q5-1370: consecutive dispatches keep 0x38 wire layout with no stale fields\n");
    reset_state();
    reset_death();
    ol::cr::Bindings bind = make_death_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<MonsterDeathExport>(1370);
    CR_CHECK(fn != nullptr);

    DeathWorld w;
    init_world(w, true, true);
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.dispatch_count, size_t{1});
    CR_CHECK_EQ(g_death.words[0], 0x38u);
    CR_CHECK_EQ(g_death.words[1], 0u);
    CR_CHECK_EQ(g_death.words[5], 0u);
    CR_CHECK_EQ(g_death.words[9], 0u);
    CR_CHECK_EQ(g_death.words[13], 0u);

    init_world(w, false, false);
    fn(w.game, w.death_event);
    CR_CHECK_EQ(g_death.dispatch_count, size_t{2});
    CR_CHECK_EQ(g_death.words[0], 0x38u);
    CR_CHECK_EQ(g_death.words[4], 0xFFFFFFFFu);
    CR_CHECK_EQ(g_death.words[10], 0xFFFFFFFFu);
    CR_CHECK_EQ(g_death.words[11], 0xFFFFFFFFu);
    CR_CHECK_EQ(g_death.words[12], 0xFFFFFFFFu);
    CR_CHECK_EQ(g_death.words[13], 0u);
}

/* ── Q6: inventory-grid hooks (1047, 1051, 1052) with unbound constants ─ */

struct InventoryGridOptions {
    bool stash_const = true;
    bool sentinel_const = true;
    intptr_t stash_page = 12;
};

static ol::cr::Bindings make_inventory_grid_bindings(const InventoryGridOptions& o) {
    ol::cr::Bindings b;
    b.set_fn("game.slot.inventory_grid", reinterpret_cast<void(*)(void)>(&fake_inventory_grid));
    b.set_fn("svc.panel.classify_grid_widget", reinterpret_cast<void(*)(void)>(&fake_classify_grid_widget));
    b.set_fn("core.fn.check_inventory_page", reinterpret_cast<void(*)(void)>(&fake_check_inventory_page));
    if (o.stash_const) b.set_const("game.const.inventory_page_stash", o.stash_page);
    if (o.sentinel_const)
        b.set_const("game.const.inventory_grid_sentinel", static_cast<intptr_t>(0x80000000u));
    return b;
}

static void check_inventory_grid_hooks(const InventoryGridOptions& o, intptr_t page, uint32_t expected) {
    reset_state();
    reset_inventory_grid_fakes();
    ol::cr::Bindings bind = make_inventory_grid_bindings(o);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    const intptr_t local_player = reinterpret_cast<intptr_t>(&g_local_player);
    for (uint32_t ordinal : {1047u, 1051u, 1052u})
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, static_cast<uint32_t>(page), 0, &g_bound_widget), expected);
}

static void test_Q6_inventory_grid_bound() {
    std::fprintf(stderr, "Q6-1047/1051/1052: bound constants answer the stash page, pass other pages through\n");
    InventoryGridOptions o;
    check_inventory_grid_hooks(o, 12, 0x80000000u);
    check_inventory_grid_hooks(o, 5, 0x12345678u);
}

static void test_Q6_inventory_grid_unbound() {
    std::fprintf(stderr, "Q6-1047/1051/1052: an unbound constant never answers for the stash page\n");
    InventoryGridOptions o;
    o.sentinel_const = false;
    check_inventory_grid_hooks(o, 12, 0x12345678u);
    check_inventory_grid_hooks(o, 5, 0x12345678u);
    o = InventoryGridOptions{};
    o.stash_const = false;
    check_inventory_grid_hooks(o, 0, 0x12345678u);
    check_inventory_grid_hooks(o, 12, 0x12345678u);
    o.sentinel_const = false;
    check_inventory_grid_hooks(o, 0, 0x12345678u);
}

static void test_Q6_inventory_grid_check_inventory_page() {
    std::fprintf(stderr, "Q6-1047/1051/1052: widget classification, player unit check, swapped args, and unbound callbacks\n");
    int other_player_obj = 0;
    int native_widget_obj = 0;
    const intptr_t local_player = reinterpret_cast<intptr_t>(&g_local_player);
    const intptr_t other_player = reinterpret_cast<intptr_t>(&other_player_obj);
    for (uint32_t ordinal : {1047u, 1051u, 1052u}) {
        InventoryGridOptions o;
        ol::cr::Bindings bind = make_inventory_grid_bindings(o);
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), bind.get());

        // Bound widget (1) + local player returns sentinel without calling original.
        reset_state();
        reset_inventory_grid_fakes();
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, 12, 0, &g_bound_widget), 0x80000000u);
        CR_CHECK_EQ(g_classify_calls, 1);
        CR_CHECK_EQ(g_classified_widget, static_cast<void*>(&g_bound_widget));
        CR_CHECK(g_classified_out == nullptr);
        CR_CHECK_EQ(g_check_calls, 1);
        CR_CHECK_EQ(g_checked_unit, local_player);
        CR_CHECK_EQ(g_grid_call.calls, 0);

        // Non-bound widgets (Native=0, NativeWhileBound=2, Orphan=3) + local player fall through.
        for (void* non_bound : {static_cast<void*>(&native_widget_obj),
                                static_cast<void*>(&g_native_while_bound_widget),
                                static_cast<void*>(&g_orphan_widget)}) {
            reset_state();
            reset_inventory_grid_fakes();
            CR_CHECK_EQ(call_inventory_grid(exports, ordinal, local_player, 12, 0, non_bound), 0x12345678u);
            CR_CHECK_EQ(g_classify_calls, 1);
            CR_CHECK_EQ(g_classified_widget, non_bound);
            CR_CHECK_EQ(g_check_calls, 0);
            CR_CHECK_EQ(g_grid_call.calls, 1);
            CR_CHECK_EQ(g_grid_call.p1, local_player);
        }

        // Bound widget (1) + other player falls through.
        reset_state();
        reset_inventory_grid_fakes();
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, other_player, 12, 0, &g_bound_widget), 0x12345678u);
        CR_CHECK_EQ(g_classify_calls, 1);
        CR_CHECK_EQ(g_classified_widget, static_cast<void*>(&g_bound_widget));
        CR_CHECK_EQ(g_check_calls, 1);
        CR_CHECK_EQ(g_checked_unit, other_player);
        CR_CHECK_EQ(g_grid_call.calls, 1);
        CR_CHECK_EQ(g_grid_call.p1, other_player);

        // Swapped arguments (p1=bound_widget, widget=local_player) must fall through.
        reset_state();
        reset_inventory_grid_fakes();
        const intptr_t widget_as_p1 = reinterpret_cast<intptr_t>(&g_bound_widget);
        CR_CHECK_EQ(call_inventory_grid(exports, ordinal, widget_as_p1, 12, 0, &g_local_player), 0x12345678u);
        CR_CHECK_EQ(g_classify_calls, 1);
        CR_CHECK_EQ(g_classified_widget, static_cast<void*>(&g_local_player));
        CR_CHECK_EQ(g_check_calls, 0);
        CR_CHECK_EQ(g_grid_call.calls, 1);
        CR_CHECK_EQ(g_grid_call.p1, widget_as_p1);

        // Unbound svc.panel.classify_grid_widget falls through cleanly.
        reset_state();
        reset_inventory_grid_fakes();
        ol::cr::Bindings no_classify = make_inventory_grid_bindings(o);
        no_classify.set_fn("svc.panel.classify_grid_widget", nullptr);
        ol::cr::ExportTable no_classify_exports;
        ol_cr_register_noname(no_classify_exports.get(), no_classify.get());
        CR_CHECK_EQ(call_inventory_grid(no_classify_exports, ordinal, local_player, 12, 0, &g_bound_widget), 0x12345678u);
        CR_CHECK_EQ(g_classify_calls, 0);
        CR_CHECK_EQ(g_check_calls, 0);
        CR_CHECK_EQ(g_grid_call.calls, 1);

        // Unbound core.fn.check_inventory_page falls through cleanly.
        reset_state();
        reset_inventory_grid_fakes();
        ol::cr::Bindings no_check = make_inventory_grid_bindings(o);
        no_check.set_fn("core.fn.check_inventory_page", nullptr);
        ol::cr::ExportTable no_check_exports;
        ol_cr_register_noname(no_check_exports.get(), no_check.get());
        CR_CHECK_EQ(call_inventory_grid(no_check_exports, ordinal, local_player, 12, 0, &g_bound_widget), 0x12345678u);
        CR_CHECK_EQ(g_classify_calls, 1);
        CR_CHECK_EQ(g_check_calls, 0);
        CR_CHECK_EQ(g_grid_call.calls, 1);
    }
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

uint8_t g_open_tact_byte = 0;

static intptr_t fake_open_tact_slot(intptr_t a, intptr_t b, intptr_t c, intptr_t d, uint8_t e) {
    g_casc_calls[3].calls++;
    g_casc_calls[3].args[0] = a;
    g_casc_calls[3].args[1] = b;
    g_casc_calls[3].args[2] = c;
    g_casc_calls[3].args[3] = d;
    g_open_tact_byte = e;
    return 0x103;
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
    bind.set_fn(kCascForwards[3].slot, reinterpret_cast<void(*)(void)>(&fake_open_tact_slot));
    bind.set_fn(kArchiveForwards[0].slot, reinterpret_cast<void(*)(void)>(&fake_archive_slot<0>));
    bind.set_fn(kArchiveForwards[1].slot, reinterpret_cast<void(*)(void)>(&fake_archive_slot<1>));
    bind.set_fn(kArchiveForwards[2].slot, reinterpret_cast<void(*)(void)>(&fake_archive_slot<2>));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    for (int i = 0; i < 3; ++i) {
        auto fn = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t)>(kCascForwards[i].ordinal);
        CR_CHECK(fn != nullptr);
        CR_CHECK_EQ(fn(11 + i, 22, 33, 44), static_cast<intptr_t>(0x100 + i));
        CR_CHECK_EQ(g_casc_calls[i].calls, 1);
        CR_CHECK_EQ(g_casc_calls[i].args[0], static_cast<intptr_t>(11 + i));
        CR_CHECK_EQ(g_casc_calls[i].args[1], static_cast<intptr_t>(22));
        CR_CHECK_EQ(g_casc_calls[i].args[2], static_cast<intptr_t>(33));
        CR_CHECK_EQ(g_casc_calls[i].args[3], static_cast<intptr_t>(44));
    }

    // 181 takes a fifth argument, a byte on the stack, and hands it to the slot.
    auto open_tact = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t, uint8_t)>(181);
    CR_CHECK(open_tact != nullptr);
    CR_CHECK_EQ(open_tact(14, 22, 33, 44, 0x5A), static_cast<intptr_t>(0x103));
    CR_CHECK_EQ(g_casc_calls[3].calls, 1);
    CR_CHECK_EQ(g_casc_calls[3].args[0], static_cast<intptr_t>(14));
    CR_CHECK_EQ(g_casc_calls[3].args[3], static_cast<intptr_t>(44));
    CR_CHECK_EQ(g_open_tact_byte, uint8_t{0x5A});
    CR_CHECK_EQ(open_tact(14, 22, 33, 44, 0), static_cast<intptr_t>(0x103));
    CR_CHECK_EQ(g_open_tact_byte, uint8_t{0});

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

template <class Fifth>
struct CascFiveArgs {
    static inline int calls = 0;
    static inline intptr_t first[4] = {};
    static inline Fifth fifth{};

    static intptr_t slot(intptr_t a, intptr_t b, intptr_t c, intptr_t d, Fifth e) {
        ++calls;
        first[0] = a; first[1] = b; first[2] = c; first[3] = d;
        fifth = e;
        return 0x500;
    }
};

template <class Fifth>
static void check_casc_five_args(int ordinal, const char* slot, Fifth value) {
    using Fake = CascFiveArgs<Fifth>;
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn(slot, reinterpret_cast<void(*)(void)>(&Fake::slot));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t, Fifth)>(ordinal);
    CR_CHECK(fn != nullptr);
    Fake::calls = 0;
    CR_CHECK_EQ(fn(11, 22, 33, 44, value), static_cast<intptr_t>(0x500));
    CR_CHECK_EQ(Fake::calls, 1);
    for (int i = 0; i < 4; ++i) CR_CHECK_EQ(Fake::first[i], static_cast<intptr_t>(11 * (i + 1)));
    CR_CHECK(Fake::fifth == value);
}

static void test_V15_five_args() {
    std::fprintf(stderr, "V15-20: 167, 174 and 176 forward the fifth argument\n");
    int target = 0;
    check_casc_five_args<void*>(167, "game.slot.casc_fetch_keep", &target);
    check_casc_five_args<int32_t>(174, "game.slot.casc_metadata_batch", static_cast<int32_t>(0x80000003u));
    check_casc_five_args<intptr_t>(176, "game.slot.casc_make_resident_req", static_cast<intptr_t>(0x1234567890ABCDEFll));
}

static int32_t g_inbound_result = 0;
static intptr_t g_inbound_args[2] = {};

static int32_t fake_dispatch_inbound(intptr_t a, intptr_t b, intptr_t, intptr_t) {
    g_inbound_args[0] = a;
    g_inbound_args[1] = b;
    return g_inbound_result;
}

static void test_V15_inbound_result() {
    std::fprintf(stderr, "V15-21: 194 returns whether the dispatcher returned 1\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.slot.dispatch_inbound", reinterpret_cast<void(*)(void)>(&fake_dispatch_inbound));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn = exports.find_by_ordinal<int32_t(intptr_t, intptr_t)>(194);
    CR_CHECK(fn != nullptr);
    for (int32_t result : {1, 0, 2, -1}) {
        g_inbound_result = result;
        CR_CHECK_EQ(fn(11, 22), result == 1 ? 1 : 0);
        CR_CHECK_EQ(g_inbound_args[0], static_cast<intptr_t>(11));
        CR_CHECK_EQ(g_inbound_args[1], static_cast<intptr_t>(22));
    }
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
        if (c.ordinal == 181) continue;
        auto fn = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t)>(c.ordinal);
        CR_CHECK(fn != nullptr);
        CR_CHECK_EQ(fn(1, 2, 3, 4), static_cast<intptr_t>(0));
    }
    auto open_tact = exports.find_by_ordinal<intptr_t(intptr_t, intptr_t, intptr_t, intptr_t, uint8_t)>(181);
    CR_CHECK(open_tact != nullptr);
    CR_CHECK_EQ(open_tact(1, 2, 3, 4, 5), static_cast<intptr_t>(0));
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
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;ERROR;"));
    CR_CHECK(g_log_text.find("MainInit: game.var.debug_disabled is unbound") != std::string::npos);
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

/* ── Startup stages: every stage logs, then forwards each argument at its width and returns the original's result ── */

constexpr int kStageCount = 20;

struct StageSeen {
    int calls = 0;
    size_t arg_count = 0;
    std::array<int64_t, 3> args = {};
    int logged_before_call = 0;
    int64_t ret = 0;
};
StageSeen g_stage_seen[kStageCount];

template <class T>
static int64_t widen_arg(T v) {
    if constexpr (std::is_pointer_v<T>) return static_cast<int64_t>(reinterpret_cast<uintptr_t>(v));
    else return static_cast<int64_t>(v);
}

template <class R>
static R narrow_ret(int64_t v) {
    if constexpr (std::is_pointer_v<R>) return reinterpret_cast<R>(static_cast<uintptr_t>(v));
    else return static_cast<R>(v);
}

/* The fake game original of stage I: records each argument as the signed value its declared width holds. */
template <int I, class R, class... A>
struct StageFake {
    static R call(A... a) {
        StageSeen& seen = g_stage_seen[I];
        seen.calls++;
        seen.arg_count = sizeof...(A);
        seen.logged_before_call = g_init_stage_calls;
        if constexpr (sizeof...(A) > 0) {
            size_t k = 0;
            ((seen.args[k++] = widen_arg(a)), ...);
        }
        return narrow_ret<R>(seen.ret);
    }
};

/* The caller side: wire types stand for the register contents the game leaves, so a 32-bit parameter is a full 64-bit register here. */
template <class R, class... W, size_t... K>
static int64_t invoke_stage_impl(void* fn, const std::array<uint64_t, 3>& in, std::index_sequence<K...>) {
    auto f = reinterpret_cast<R (*)(W...)>(fn);
    if constexpr (sizeof...(W) == 0) {
        (void)in;
        return widen_arg(f());
    } else {
        auto conv = [](auto w, uint64_t raw) {
            using T = decltype(w);
            if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(static_cast<uintptr_t>(raw));
            else return static_cast<T>(raw);
        };
        return widen_arg(f(conv(W{}, in[K])...));
    }
}

template <class R, class... W>
static int64_t invoke_stage(void* fn, const std::array<uint64_t, 3>& in) {
    return invoke_stage_impl<R, W...>(fn, in, std::index_sequence_for<W...>{});
}

struct StageCase {
    int ordinal;
    const char* label;
    const char* binding;
    void (*fake)(void);
    int64_t (*invoke)(void*, const std::array<uint64_t, 3>&);
    /* Per argument: true for a 32-bit integer, false for a pointer. */
    std::array<bool, 3> is_int;
    size_t arg_count;
    /* How the return is read: 'p' pointer, 'b' bool (al), 'i' int32 (eax), 'q' a full register nobody reads. */
    char ret_kind;
};

#define STAGE_FAKE(I, R, ...) reinterpret_cast<void (*)(void)>(&StageFake<I, R, ##__VA_ARGS__>::call)

static const StageCase kStageCases[kStageCount] = {
    {106, "UIExtensions", "game.fn.stage_ui_extensions", STAGE_FAKE(0, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {144, "ConsoleAndPlugins", "game.fn.stage_console_and_plugins", STAGE_FAKE(1, intptr_t, int32_t, void*),
     &invoke_stage<intptr_t, uint64_t, void*>, {true, false, false}, 2, 'q'},
    {145, "MountArchives", "game.fn.stage_mount_archives", STAGE_FAKE(2, bool, void*), &invoke_stage<bool, void*>,
     {false, false, false}, 1, 'b'},
    {146, "CommonDataOverlay", "game.fn.stage_common_data_overlay", STAGE_FAKE(3, bool, void*),
     &invoke_stage<bool, void*>, {false, false, false}, 1, 'b'},
    {147, "FrontendLaunchTask", "game.fn.stage_frontend_launch_task", STAGE_FAKE(4, void*, void*, int32_t, void*),
     &invoke_stage<void*, void*, uint64_t, void*>, {false, true, false}, 3, 'p'},
    {148, "PlatformServices", "game.fn.stage_platform_services", STAGE_FAKE(5, intptr_t, int32_t, void*),
     &invoke_stage<intptr_t, uint64_t, void*>, {true, false, false}, 2, 'q'},
    {149, "NetworkInit", "game.fn.network_init", STAGE_FAKE(6, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {150, "TaskManager", "game.fn.stage_task_manager", STAGE_FAKE(7, intptr_t, void*, void*),
     &invoke_stage<intptr_t, void*, void*>, {}, 2, 'q'},
    {151, "JobSystem", "game.fn.stage_job_system", STAGE_FAKE(8, intptr_t, void*), &invoke_stage<intptr_t, void*>, {}, 1, 'q'},
    {152, "HuffmanTables", "game.fn.stage_huffman_tables", STAGE_FAKE(9, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {153, "LanguageSettings", "game.fn.stage_language_settings", STAGE_FAKE(10, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {154, "StartupAction", "game.fn.stage_startup_action", STAGE_FAKE(11, intptr_t, void*, void*),
     &invoke_stage<intptr_t, void*, void*>, {}, 2, 'q'},
    {155, "InputEvents", "game.fn.stage_input_events", STAGE_FAKE(12, intptr_t, void*, int32_t, int32_t),
     &invoke_stage<intptr_t, void*, uint64_t, uint64_t>, {false, true, true}, 3, 'q'},
    {156, "UISystem", "game.fn.stage_ui_system", STAGE_FAKE(13, bool), &invoke_stage<bool>, {}, 0, 'b'},
    {157, "SoundTables", "game.fn.stage_sound_tables", STAGE_FAKE(14, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {158, "UIPanels", "game.fn.stage_ui_panels", STAGE_FAKE(15, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {162, "StringTables", "game.fn.stage_string_tables", STAGE_FAKE(16, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
    {163, "GraphicsContext", "game.fn.stage_graphics_context", STAGE_FAKE(17, int32_t, void*, void*),
     &invoke_stage<int32_t, void*, void*>, {}, 2, 'i'},
    {164, "RenderContext", "game.fn.stage_render_context", STAGE_FAKE(18, intptr_t, void*), &invoke_stage<intptr_t, void*>, {}, 1, 'q'},
    {204, "Shutdown", "game.fn.stage_shutdown", STAGE_FAKE(19, intptr_t), &invoke_stage<intptr_t>, {}, 0, 'q'},
};

#undef STAGE_FAKE

/* Garbage in the upper half of a 32-bit register, and a full 64-bit pointer pattern. */
static std::array<uint64_t, 3> stage_wire_args(const StageCase& c, int salt) {
    std::array<uint64_t, 3> in = {};
    for (size_t k = 0; k < 3; ++k) {
        if (c.is_int[k]) in[k] = 0xDEADBEEF00000000ULL | static_cast<uint32_t>(-7 - salt - static_cast<int>(k));
        else in[k] = 0x00007F0123456780ULL + static_cast<uint64_t>(salt) * 0x100 + k * 8;
    }
    return in;
}

static int64_t stage_expected_arg(const StageCase& c, const std::array<uint64_t, 3>& in, size_t k) {
    if (c.is_int[k]) return static_cast<int32_t>(static_cast<uint32_t>(in[k]));
    return static_cast<int64_t>(in[k]);
}

static int64_t stage_return_value(const StageCase& c, bool alt) {
    switch (c.ret_kind) {
    case 'p': return alt ? 0 : 0x00007F00DEAD0010LL;
    case 'b': return alt ? 0 : 1;
    case 'i': return alt ? -3 : -123456;
    default: return alt ? 0x7FEDCBA987654321LL : 0x1122334455667788LL;
    }
}

static void reset_stage_seen() {
    for (auto& s : g_stage_seen) s = StageSeen{};
}

static ol::cr::Bindings make_stage_bindings() {
    ol::cr::Bindings b = make_bindings();
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    for (const StageCase& c : kStageCases) b.set_fn(c.binding, c.fake);
    return b;
}

static void test_stage_forwards() {
    std::fprintf(stderr, "Stages: arguments at their exact widths, results unchanged, logged before the call\n");
    reset_state();
    reset_stage_seen();
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_stage_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    for (size_t i = 0; i < kStageCount; ++i) {
        const StageCase& c = kStageCases[i];
        void* fn = exports.find_by_ordinal<void>(static_cast<uint32_t>(c.ordinal));
        CR_CHECK(fn != nullptr);
        if (!fn) continue;

        for (int round = 0; round < 2; ++round) {
            const bool alt = round == 1;
            const auto in = stage_wire_args(c, static_cast<int>(i) + round);
            g_stage_seen[i].ret = stage_return_value(c, alt);
            g_init_stage_calls = 0;
            g_last_init_stage.clear();
            const int64_t got = c.invoke(fn, in);

            const StageSeen& seen = g_stage_seen[i];
            CR_CHECK_EQ(seen.calls, round + 1);
            CR_CHECK_EQ(seen.arg_count, c.arg_count);
            for (size_t k = 0; k < c.arg_count; ++k) CR_CHECK_EQ(seen.args[k], stage_expected_arg(c, in, k));
            CR_CHECK_EQ(g_init_stage_calls, 1);
            CR_CHECK_EQ(seen.logged_before_call, 1);
            CR_CHECK_EQ(g_last_init_stage, std::string(c.label));

            /* The return is read at the width the game reads it: a pointer (rax), a bool (al) or an int32 (eax). */
            if (c.ret_kind == 'b') CR_CHECK_EQ(got != 0, seen.ret != 0);
            else if (c.ret_kind == 'i') CR_CHECK_EQ(got, static_cast<int64_t>(static_cast<int32_t>(seen.ret)));
            else CR_CHECK_EQ(got, seen.ret);
        }
    }
    CR_CHECK(g_log_levels.empty());
}

static void test_stage_unbound() {
    std::fprintf(stderr, "Stages: an unbound original logs ERROR, still logs the stage, returns zero\n");
    reset_state();
    reset_stage_seen();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    for (size_t i = 0; i < kStageCount; ++i) {
        const StageCase& c = kStageCases[i];
        void* fn = exports.find_by_ordinal<void>(static_cast<uint32_t>(c.ordinal));
        CR_CHECK(fn != nullptr);
        if (!fn) continue;
        g_log_levels.clear();
        g_log_text.clear();
        g_init_stage_calls = 0;
        const int64_t got = c.invoke(fn, stage_wire_args(c, 0));
        CR_CHECK(c.ret_kind == 'b' ? (got & 0xFF) == 0 : (c.ret_kind == 'i' ? static_cast<int32_t>(got) == 0 : got == 0));
        CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
        CR_CHECK(g_log_text.find(std::string(c.label) + ": " + c.binding + " is unbound") != std::string::npos);
        CR_CHECK_EQ(g_init_stage_calls, 1);
        CR_CHECK_EQ(g_stage_seen[i].calls, 0);
    }
}

/* A host that pre-registers its own stage export, or replaces the export after registration, wins; the wrapper never also runs. */
static int g_override_calls = 0;
static int g_override_log_at_call = 0;
static intptr_t host_stage_override(int32_t, void*) {
    g_override_calls++;
    g_override_log_at_call = g_init_stage_calls;
    return 77;
}

static void test_stage_override_precedence() {
    std::fprintf(stderr, "Stages: a host export for the same ordinal wins over the public wrapper\n");
    reset_state();
    reset_stage_seen();
    g_override_calls = 0;
    ol::cr::Bindings bind = make_stage_bindings();

    /* Registered first: the public registration for ordinal 144 is refused and the host's export stays. */
    ol::cr::ExportTable pre;
    CR_CHECK(pre.register_export(144, "HostConsoleAndPlugins", reinterpret_cast<void(*)(void)>(&host_stage_override)));
    ol_cr_register_noname(pre.get(), bind.get());
    ol::cr::ExportTable plain;
    ol_cr_register_noname(plain.get(), bind.get());
    CR_CHECK_EQ(pre.count(), plain.count());
    auto* pre_144 = pre.find_by_ordinal<intptr_t(int32_t, void*)>(144);
    CR_CHECK(pre_144 == &host_stage_override);
    g_init_stage_calls = 0;
    CR_CHECK_EQ(pre_144(1, nullptr), static_cast<intptr_t>(77));
    CR_CHECK_EQ(g_override_calls, 1);
    CR_CHECK_EQ(g_stage_seen[1].calls, 0);
    CR_CHECK_EQ(g_init_stage_calls, 0);
    /* The neighbouring stages keep their public wrappers. */
    CR_CHECK(pre.find_by_ordinal<void>(148) != nullptr);
    CR_CHECK(pre.find_by_ordinal<void>(148) != reinterpret_cast<void*>(&host_stage_override));

    /* Replaced after registration, as a host's slot table does: the dispatch reaches the host function, never the wrapper. */
    ol::cr::ExportTable post;
    ol_cr_register_noname(post.get(), bind.get());
    std::array<void (*)(void), 2> slots = {
        reinterpret_cast<void (*)(void)>(post.find_by_ordinal<void>(144)),
        reinterpret_cast<void (*)(void)>(post.find_by_ordinal<void>(148)),
    };
    slots[0] = reinterpret_cast<void (*)(void)>(&host_stage_override);
    g_override_calls = 0;
    g_init_stage_calls = 0;
    reset_stage_seen();
    CR_CHECK_EQ(reinterpret_cast<intptr_t (*)(int32_t, void*)>(slots[0])(5, nullptr), static_cast<intptr_t>(77));
    CR_CHECK_EQ(g_override_calls, 1);
    CR_CHECK_EQ(g_stage_seen[1].calls, 0);
    CR_CHECK_EQ(g_init_stage_calls, 0);
    /* The slot the host left alone still runs the public wrapper. */
    g_stage_seen[5].ret = 9;
    CR_CHECK_EQ(reinterpret_cast<intptr_t (*)(int32_t, void*)>(slots[1])(5, nullptr), static_cast<intptr_t>(9));
    CR_CHECK_EQ(g_stage_seen[5].calls, 1);
    CR_CHECK_EQ(g_init_stage_calls, 1);
}

/* ── Export count verification ───────────────────────────────────────── */

static void test_export_count() {
    std::fprintf(stderr, "Export count verification\n");
    reset_state();

    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    CR_CHECK_EQ(exports.count(), static_cast<size_t>(141));
}

} /* anonymous namespace */

/* ── Ordinal 1106: set and unique item rows ──────────────────────────── */

#if defined(_MSC_VER)
extern "C" const void* ol_cr_noname_1106_call_with_rdi(void* entry, uint32_t data_ctx, uint32_t id, void* item);
#endif

namespace item_rows {

constexpr size_t kSetRowSize = 0x30;
constexpr size_t kUniqueRowSize = 0x24;
constexpr intptr_t kQualitySet = 5;
constexpr intptr_t kQualityUnique = 7;

struct FakeItem {
    void* data;
};

struct World {
    std::vector<uint8_t> tables = std::vector<uint8_t>(0x40);
    std::vector<uint8_t> set_rows = std::vector<uint8_t>(4 * kSetRowSize);
    std::vector<uint8_t> unique_rows = std::vector<uint8_t>(3 * kUniqueRowSize);
    int32_t quality_data[2] = {0, 0};
    FakeItem item{quality_data};
    int last_ctx = -1;
};

World* g_world = nullptr;

static void* fake_get_data_tables(uint8_t ctx) {
    g_world->last_ctx = ctx;
    return g_world->tables.data();
}

static void* fake_item_get_data(void* item) {
    return static_cast<FakeItem*>(item)->data;
}

static void setup(World& w) {
    const uint64_t set_count = 4, unique_count = 3;
    void* set_base = w.set_rows.data();
    void* unique_base = w.unique_rows.data();
    std::memcpy(w.tables.data() + 0x08, &set_base, sizeof(set_base));
    std::memcpy(w.tables.data() + 0x10, &set_count, sizeof(set_count));
    std::memcpy(w.tables.data() + 0x18, &unique_base, sizeof(unique_base));
    std::memcpy(w.tables.data() + 0x20, &unique_count, sizeof(unique_count));
    g_world = &w;
}

static ol::cr::Bindings make_bindings(bool with_tables) {
    ol::cr::Bindings b = ::make_bindings();
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    b.set_const("game.const.item_quality_set", kQualitySet);
    b.set_const("game.const.item_quality_unique", kQualityUnique);
    if (!with_tables) return b;
    b.set_const("game.const.setitems_row_size", static_cast<intptr_t>(kSetRowSize));
    b.set_const("game.const.uniqueitems_row_size", static_cast<intptr_t>(kUniqueRowSize));
    b.set_field("game.field.item_data.quality", 0);
    b.set_field("game.field.data_tables.setitems_rows", 0x08);
    b.set_field("game.field.data_tables.setitems_count", 0x10);
    b.set_field("game.field.data_tables.uniqueitems_rows", 0x18);
    b.set_field("game.field.data_tables.uniqueitems_count", 0x20);
    b.set_fn("game.fn.get_data_tables", reinterpret_cast<void(*)(void)>(&fake_get_data_tables));
    b.set_fn("game.fn.item_get_data", reinterpret_cast<void(*)(void)>(&fake_item_get_data));
    return b;
}

/* On the Windows target the item reaches the entry only through rdi, as at the game's call site. */
static const void* call(ol::cr::ExportTable& exports, uint32_t ctx, uint32_t id, void* item) {
#if defined(_MSC_VER)
    auto* entry = exports.find_by_ordinal<void(void)>(1106);
    CR_CHECK(entry != nullptr);
    return ol_cr_noname_1106_call_with_rdi(reinterpret_cast<void*>(entry), ctx, id, item);
#else
    auto* fn = exports.find_by_ordinal<const void*(uint32_t, uint32_t, void*)>(1106);
    CR_CHECK(fn != nullptr);
    return fn(ctx, id, item);
#endif
}

} /* namespace item_rows */

static void test_1106_item_rows() {
    std::fprintf(stderr, "1106: set and unique item rows\n");
    reset_state();
    reset_factory_state();
    item_rows::World w;
    item_rows::setup(w);
    ol::cr::Bindings bind = item_rows::make_bindings(true);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK(exports.find_by_name<void(void)>("ItemQualityRecord") ==
             exports.find_by_ordinal<void(void)>(1106));

    w.quality_data[0] = static_cast<int32_t>(item_rows::kQualitySet);
    CR_CHECK(item_rows::call(exports, 3, 2, &w.item) == w.set_rows.data() + 2 * item_rows::kSetRowSize);
    CR_CHECK_EQ(w.last_ctx, 3);
    CR_CHECK(item_rows::call(exports, 0, 0, &w.item) == w.set_rows.data());
    CR_CHECK(item_rows::call(exports, 0, 3, &w.item) == w.set_rows.data() + 3 * item_rows::kSetRowSize);
    CR_CHECK(item_rows::call(exports, 0, 4, &w.item) == nullptr);

    w.quality_data[0] = static_cast<int32_t>(item_rows::kQualityUnique);
    CR_CHECK(item_rows::call(exports, 1, 2, &w.item) == w.unique_rows.data() + 2 * item_rows::kUniqueRowSize);
    CR_CHECK_EQ(w.last_ctx, 1);
    CR_CHECK(item_rows::call(exports, 0, 3, &w.item) == nullptr);

    /* Ids at or above 0x10000, a missing item and any other quality have no row. */
    CR_CHECK(item_rows::call(exports, 0, 0x10000, &w.item) == nullptr);
    CR_CHECK(item_rows::call(exports, 0, 1, nullptr) == nullptr);
    w.quality_data[0] = 2;
    CR_CHECK(item_rows::call(exports, 0, 1, &w.item) == nullptr);
    CR_CHECK(g_log_text.empty());
    item_rows::g_world = nullptr;
}

static void test_1106_item_rows_unbound() {
    std::fprintf(stderr, "1106: unbound bindings\n");
    reset_state();
    reset_factory_state();
    item_rows::World w;
    item_rows::setup(w);
    w.quality_data[0] = static_cast<int32_t>(item_rows::kQualitySet);
    ol::cr::Bindings bind = item_rows::make_bindings(false);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK(item_rows::call(exports, 0, 1, &w.item) == nullptr);
    CR_CHECK(g_log_text.find("ItemQualityRecord: game.field.item_data.quality is unbound") != std::string::npos);
    item_rows::g_world = nullptr;
}

/* ── 191: client-to-server packet hand-off ───────────────────────────── */

struct ClientMessageCall {
    int calls = 0;
    void* game = nullptr;
    void* client = nullptr;
    const uint8_t* packet = nullptr;
    int32_t size = 0;
    int32_t result = 0;
};
ClientMessageCall g_client_message;

static int32_t fake_server_dispatch_client_message(void* game, void* client, const uint8_t* packet, int32_t size) {
    g_client_message.calls++;
    g_client_message.game = game;
    g_client_message.client = client;
    g_client_message.packet = packet;
    g_client_message.size = size;
    return g_client_message.result;
}

static void test_191_forwards_and_returns() {
    std::fprintf(stderr, "191: packet and size forwarded, dispatcher result returned unchanged\n");
    reset_state();
    g_client_message = ClientMessageCall{};
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.fn.server_dispatch_client_message",
                reinterpret_cast<void(*)(void)>(&fake_server_dispatch_client_message));
    bind.set_const("game.const.plugin_channel_packet_id", 0xD0);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(void*, void*, const uint8_t*, int32_t)>(191);
    CR_CHECK(fn != nullptr);

    int game = 0, client = 0;
    const uint8_t packet[] = {0x03, 0x11, 0x22, 0x33};
    for (const int32_t result : {0, 4, 1, -1, 0x7fffffff, static_cast<int32_t>(0x80000001u)}) {
        g_client_message = ClientMessageCall{};
        g_client_message.result = result;
        CR_CHECK_EQ(fn(&game, &client, packet, 4), result);
        CR_CHECK_EQ(g_client_message.calls, 1);
        CR_CHECK(g_client_message.game == &game);
        CR_CHECK(g_client_message.client == &client);
        CR_CHECK(g_client_message.packet == packet);
        CR_CHECK_EQ(g_client_message.size, int32_t{4});
    }

    /* The size is a full 32-bit value, and a zero size or null packet is the game's to judge. */
    g_client_message = ClientMessageCall{};
    g_client_message.result = 4;
    CR_CHECK_EQ(fn(&game, &client, packet, 0x12345678), 4);
    CR_CHECK_EQ(g_client_message.size, int32_t{0x12345678});
    CR_CHECK_EQ(fn(&game, &client, nullptr, 0), 4);
    CR_CHECK(g_client_message.packet == nullptr);
    const uint8_t plugin_empty[] = {0xD0};
    CR_CHECK_EQ(fn(&game, &client, plugin_empty, 0), 4);
    CR_CHECK(g_client_message.packet == plugin_empty);
    CR_CHECK(g_log_levels.empty());
}

struct PluginServerCall {
    int calls = 0;
    uint32_t client_id = 0;
    std::vector<uint8_t> bytes;
    int32_t result = 1;
};
PluginServerCall g_plugin_server_call;

static int32_t fake_plugin_channel_server_packet(uint32_t client_id, const uint8_t* packet, uint32_t size) {
    g_plugin_server_call.calls++;
    g_plugin_server_call.client_id = client_id;
    g_plugin_server_call.bytes.assign(packet, packet + size);
    return g_plugin_server_call.result;
}

struct PluginClientCall {
    int calls = 0;
    std::vector<uint8_t> bytes;
    int result = 1;
};
PluginClientCall g_plugin_client_call;

static int fake_plugin_channel_client_packet(const uint8_t* packet, uint32_t size) {
    g_plugin_client_call.calls++;
    g_plugin_client_call.bytes.assign(packet, packet + size);
    return g_plugin_client_call.result;
}

struct TestPacketSpan {
    const uint8_t* begin;
    const uint8_t* end;
};

struct DispatchCapture {
    int calls = 0;
    intptr_t last_a = 0;
    intptr_t last_b = 0;
    intptr_t last_c = 0;
    intptr_t last_d = 0;
    std::vector<std::vector<uint8_t>> slices;
    int32_t result = 0;
    int fail_on_call = 0;
};
DispatchCapture g_outbound_capture;
DispatchCapture g_inbound_capture;

static int32_t fake_capture_outbound(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    g_outbound_capture.calls++;
    g_outbound_capture.last_a = a;
    g_outbound_capture.last_b = b;
    g_outbound_capture.last_c = c;
    g_outbound_capture.last_d = d;
    if (b != 0) {
        TestPacketSpan span{};
        std::memcpy(&span, reinterpret_cast<const void*>(b), sizeof(span));
        if (span.begin && span.end && span.end >= span.begin)
            g_outbound_capture.slices.emplace_back(span.begin, span.end);
    }
    if (g_outbound_capture.fail_on_call == g_outbound_capture.calls) return 1;
    return g_outbound_capture.result;
}

static int32_t fake_capture_inbound(intptr_t a, intptr_t b, intptr_t, intptr_t) {
    g_inbound_capture.calls++;
    g_inbound_capture.last_a = a;
    if (b != 0) {
        TestPacketSpan span{};
        std::memcpy(&span, reinterpret_cast<const void*>(b), sizeof(span));
        if (span.begin && span.end && span.end >= span.begin)
            g_inbound_capture.slices.emplace_back(span.begin, span.end);
    }
    return g_inbound_capture.result;
}

static std::vector<uint8_t> make_plugin_frame(std::initializer_list<uint8_t> payload) {
    const uint16_t inner_len = static_cast<uint16_t>(5u + payload.size());
    std::vector<uint8_t> out;
    out.push_back(0xD0);
    out.push_back(static_cast<uint8_t>(inner_len & 0xFFu));
    out.push_back(static_cast<uint8_t>((inner_len >> 8) & 0xFFu));
    out.push_back('D');
    out.push_back('2');
    out.push_back('R');
    out.push_back('L');
    out.push_back(0x01);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

static void test_191_plugin_channel_guard() {
    std::fprintf(stderr, "191: plugin-channel packets forward when bound, drop when unbound\n");
    reset_state();
    g_client_message = ClientMessageCall{};
    g_client_message.result = 4;
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.fn.server_dispatch_client_message",
                reinterpret_cast<void(*)(void)>(&fake_server_dispatch_client_message));
    bind.set_const("game.const.plugin_channel_packet_id", 0xD0);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(void*, void*, const uint8_t*, int32_t)>(191);

    int game = 0, client = 0;
    const std::vector<uint8_t> plugin = make_plugin_frame({0xAA, 0xBB});
    CR_CHECK_EQ(fn(&game, &client, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    CR_CHECK_EQ(fn(&game, &client, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    CR_CHECK_EQ(g_client_message.calls, 0);
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));

    const uint8_t neighbours[] = {0xCF, 0xD1, 0x00};
    for (const uint8_t id : neighbours) {
        const uint8_t pkt[] = {id, 0x01};
        CR_CHECK_EQ(fn(&game, &client, pkt, 2), 4);
    }
    CR_CHECK_EQ(g_client_message.calls, 3);

    g_client_message = ClientMessageCall{};
    g_client_message.result = 4;
    g_plugin_server_call = PluginServerCall{};
    g_plugin_server_call.result = 1;
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bound = make_bindings();
    bound.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bound.set_fn("game.fn.server_dispatch_client_message",
                 reinterpret_cast<void(*)(void)>(&fake_server_dispatch_client_message));
    bound.set_const("game.const.plugin_channel_packet_id", 0xD0);
    bound.set_fn("core.fn.plugin_channel_server_packet",
                 reinterpret_cast<void(*)(void)>(&fake_plugin_channel_server_packet));
    struct FakeClient {
        uint64_t pad[3];
        uint32_t id;
    };
    bound.set_field("game.field.client.id", offsetof(FakeClient, id));
    ol::cr::ExportTable bound_exports;
    ol_cr_register_noname(bound_exports.get(), bound.get());
    auto bound_fn = bound_exports.find_by_ordinal<int32_t(void*, void*, const uint8_t*, int32_t)>(191);

    FakeClient fake_client{{0, 0, 0}, 0x5A5A0007u};
    for (const int32_t core_result : {1, 0, 4}) {
        g_plugin_server_call.result = core_result;
        CR_CHECK_EQ(bound_fn(&game, &fake_client, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    }
    CR_CHECK_EQ(g_plugin_server_call.calls, 3);
    CR_CHECK_EQ(g_plugin_server_call.client_id, 0x5A5A0007u);
    CR_CHECK(g_plugin_server_call.bytes == plugin);
    CR_CHECK_EQ(g_client_message.calls, 0);
    CR_CHECK(g_log_levels.empty());

    /* A null client has no id to read: the packet is dropped with one warning. */
    CR_CHECK_EQ(bound_fn(&game, nullptr, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    CR_CHECK_EQ(bound_fn(&game, nullptr, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    CR_CHECK_EQ(g_plugin_server_call.calls, 3);
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));

    const uint8_t normal[] = {0x03, 0x42};
    CR_CHECK_EQ(bound_fn(&game, &fake_client, normal, 2), 4);
    CR_CHECK_EQ(g_client_message.calls, 1);
    CR_CHECK_EQ(g_plugin_server_call.calls, 3);

    /* Without game.field.client.id no offset is guessed: the packet is dropped. */
    g_plugin_server_call = PluginServerCall{};
    g_client_message = ClientMessageCall{};
    g_log_levels.clear();
    ol::cr::Bindings no_id = make_bindings();
    no_id.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    no_id.set_fn("game.fn.server_dispatch_client_message",
                 reinterpret_cast<void(*)(void)>(&fake_server_dispatch_client_message));
    no_id.set_const("game.const.plugin_channel_packet_id", 0xD0);
    no_id.set_fn("core.fn.plugin_channel_server_packet",
                 reinterpret_cast<void(*)(void)>(&fake_plugin_channel_server_packet));
    ol::cr::ExportTable no_id_exports;
    ol_cr_register_noname(no_id_exports.get(), no_id.get());
    auto no_id_fn = no_id_exports.find_by_ordinal<int32_t(void*, void*, const uint8_t*, int32_t)>(191);
    CR_CHECK_EQ(no_id_fn(&game, &fake_client, plugin.data(), static_cast<int32_t>(plugin.size())), 0);
    CR_CHECK_EQ(g_plugin_server_call.calls, 0);
    CR_CHECK_EQ(g_client_message.calls, 0);
    CR_CHECK_EQ(g_log_levels, std::string("WARN;"));
}

static void test_192_plugin_channel_client_packet() {
    std::fprintf(stderr, "192: forwards 0xd0 D2RL v1 frames to core.fn.plugin_channel_client_packet\n");
    reset_state();
    g_plugin_client_call = PluginClientCall{};
    g_plugin_client_call.result = 1;
    g_frame_passthrough_result = true;

    ol::cr::Bindings bind = make_bindings();
    bind.set_const("game.const.plugin_channel_packet_id", 0xD0);
    bind.set_fn("core.fn.is_loader_plugin_message",
                reinterpret_cast<void(*)(void)>(&fake_is_plugin_msg_false));
    bind.set_fn("core.fn.plugin_channel_client_packet",
                reinterpret_cast<void(*)(void)>(&fake_plugin_channel_client_packet));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<bool(void*)>(192);
    CR_CHECK(fn != nullptr);

    const std::vector<uint8_t> frame = make_plugin_frame({0x01, 0x02, 0x03});
    TestPacketSpan span{frame.data(), frame.data() + frame.size()};
    CR_CHECK_EQ(fn(&span), true);
    CR_CHECK_EQ(g_plugin_client_call.calls, 1);
    CR_CHECK(g_plugin_client_call.bytes == frame);
    CR_CHECK_EQ(g_frame_passthrough_calls, 0);

    const uint8_t normal[] = {0x03, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70};
    TestPacketSpan normal_span{normal, normal + sizeof(normal)};
    CR_CHECK_EQ(fn(&normal_span), true);
    CR_CHECK_EQ(g_plugin_client_call.calls, 1);
    CR_CHECK_EQ(g_frame_passthrough_calls, 1);

    std::vector<uint8_t> bad_version = frame;
    bad_version[7] = 0x02;
    TestPacketSpan bad_span{bad_version.data(), bad_version.data() + bad_version.size()};
    CR_CHECK_EQ(fn(&bad_span), true);
    CR_CHECK_EQ(g_plugin_client_call.calls, 1);
    CR_CHECK_EQ(g_frame_passthrough_calls, 2);
}

/* A connection node with the decoder embedded after the client id, laid out like the game's map node. */
struct FakeConnNode {
    uint64_t links[2];
    uint32_t client_id;
    uint32_t pad;
    uint64_t decoder[4];
};

static ol::cr::Bindings make_193_bindings(bool node_layout) {
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_const("game.const.plugin_channel_packet_id", 0xD0);
    bind.set_fn("game.slot.dispatch_outbound",
                reinterpret_cast<void(*)(void)>(&fake_capture_outbound));
    bind.set_fn("core.fn.plugin_channel_server_packet",
                reinterpret_cast<void(*)(void)>(&fake_plugin_channel_server_packet));
    if (node_layout) {
        bind.set_field("game.field.net_conn_node.client_id", offsetof(FakeConnNode, client_id));
        bind.set_field("game.field.net_conn_node.decoder", offsetof(FakeConnNode, decoder));
    }
    return bind;
}

static void test_193_plugin_channel_outbound() {
    std::fprintf(stderr, "193: splits frames, reads the node's client id and returns the stock decoder status\n");
    reset_state();
    g_plugin_server_call = PluginServerCall{};
    g_plugin_server_call.result = 1;
    g_outbound_capture = DispatchCapture{};
    g_log_levels.clear();
    g_log_text.clear();

    ol::cr::Bindings bind = make_193_bindings(true);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);
    CR_CHECK(fn != nullptr);

    FakeConnNode node{};
    node.client_id = 0x00C0FFEEu;
    const intptr_t decoder = reinterpret_cast<intptr_t>(&node.decoder);
    const std::vector<uint8_t> frame = make_plugin_frame({0x55, 0x66});
    std::vector<uint8_t> mixed = {0x01, 0x02};
    mixed.insert(mixed.end(), frame.begin(), frame.end());
    mixed.push_back(0x09);
    mixed.push_back(0x0A);
    TestPacketSpan mixed_span{mixed.data(), mixed.data() + mixed.size()};

    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&mixed_span), 0x31, 0x32), 0);
    CR_CHECK_EQ(g_plugin_server_call.calls, 1);
    CR_CHECK_EQ(g_plugin_server_call.client_id, 0x00C0FFEEu);
    CR_CHECK(g_plugin_server_call.bytes == frame);
    CR_CHECK_EQ(g_outbound_capture.calls, 2);
    CR_CHECK(g_outbound_capture.slices[0] == std::vector<uint8_t>({0x01, 0x02}));
    CR_CHECK(g_outbound_capture.slices[1] == std::vector<uint8_t>({0x09, 0x0A}));
    CR_CHECK_EQ(g_outbound_capture.last_a, decoder);
    CR_CHECK_EQ(g_outbound_capture.last_c, intptr_t{0x31});
    CR_CHECK_EQ(g_outbound_capture.last_d, intptr_t{0x32});

    /* A span of plugin frames only never reaches the stock dispatcher and never reports an error. */
    g_outbound_capture = DispatchCapture{};
    g_outbound_capture.result = 1;
    std::vector<uint8_t> frames_only = frame;
    frames_only.insert(frames_only.end(), frame.begin(), frame.end());
    TestPacketSpan only_span{frames_only.data(), frames_only.data() + frames_only.size()};
    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&only_span), 0, 0), 0);
    CR_CHECK_EQ(g_plugin_server_call.calls, 3);
    CR_CHECK_EQ(g_outbound_capture.calls, 0);

    /* A frame the core declines goes to the stock dispatcher, whose status is returned. */
    g_plugin_server_call.result = 0;
    g_outbound_capture = DispatchCapture{};
    TestPacketSpan one_frame{frame.data(), frame.data() + frame.size()};
    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&one_frame), 0, 0), 0);
    CR_CHECK_EQ(g_outbound_capture.calls, 1);
    CR_CHECK(g_outbound_capture.slices[0] == frame);
    g_outbound_capture = DispatchCapture{};
    g_outbound_capture.fail_on_call = 1;
    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&one_frame), 0, 0), 1);
    g_plugin_server_call.result = 1;

    /* No plugin frame: exactly one stock call over the whole span, its status returned. */
    const uint8_t normal[] = {0x15, 0x16, 0x17};
    TestPacketSpan normal_span{normal, normal + sizeof(normal)};
    for (const int32_t stock : {0, 1, 2}) {
        g_outbound_capture = DispatchCapture{};
        g_outbound_capture.result = stock;
        CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&normal_span), 0, 0), stock == 1 ? 1 : 0);
        CR_CHECK_EQ(g_outbound_capture.calls, 1);
        CR_CHECK(g_outbound_capture.slices[0] == std::vector<uint8_t>({0x15, 0x16, 0x17}));
    }
    g_outbound_capture = DispatchCapture{};
    TestPacketSpan empty_span{normal, normal};
    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&empty_span), 0, 0), 0);
    CR_CHECK_EQ(g_outbound_capture.calls, 1);
    CR_CHECK_EQ(g_plugin_server_call.calls, 5);
    CR_CHECK(g_log_levels.empty());
}

static void test_193_stock_error_stops_the_span() {
    std::fprintf(stderr, "193: a stock decoder error on the prefix, a declined frame or the tail returns 1 at once\n");
    reset_state();
    ol::cr::Bindings bind = make_193_bindings(true);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);

    FakeConnNode node{};
    node.client_id = 3;
    const intptr_t decoder = reinterpret_cast<intptr_t>(&node.decoder);
    const std::vector<uint8_t> frame = make_plugin_frame({0x42});
    std::vector<uint8_t> bytes = {0x01};
    bytes.insert(bytes.end(), frame.begin(), frame.end());
    bytes.push_back(0x02);
    bytes.insert(bytes.end(), frame.begin(), frame.end());
    bytes.push_back(0x03);
    TestPacketSpan span{bytes.data(), bytes.data() + bytes.size()};

    /* Stock calls in order: prefix {01}, frame, run {02}, frame, tail {03}; each frame is declined. */
    for (int fail = 1; fail <= 5; ++fail) {
        g_plugin_server_call = PluginServerCall{};
        g_plugin_server_call.result = 0;
        g_outbound_capture = DispatchCapture{};
        g_outbound_capture.fail_on_call = fail;
        CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 1);
        CR_CHECK_EQ(g_outbound_capture.calls, fail);
        CR_CHECK_EQ(g_plugin_server_call.calls, fail / 2);
    }

    /* Frames the core consumes leave only prefix, run and tail; the error still stops the scan. */
    for (int fail = 1; fail <= 3; ++fail) {
        g_plugin_server_call = PluginServerCall{};
        g_plugin_server_call.result = 1;
        g_outbound_capture = DispatchCapture{};
        g_outbound_capture.fail_on_call = fail;
        CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 1);
        CR_CHECK_EQ(g_outbound_capture.calls, fail);
        CR_CHECK_EQ(g_plugin_server_call.calls, fail - 1);
        CR_CHECK_EQ(g_plugin_server_call.client_id, fail == 1 ? 0u : 3u);
    }

    g_plugin_server_call = PluginServerCall{};
    g_outbound_capture = DispatchCapture{};
    CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 0);
    CR_CHECK_EQ(g_outbound_capture.calls, 3);
    CR_CHECK_EQ(g_plugin_server_call.calls, 2);
}

static void test_193_pass_through() {
    std::fprintf(stderr, "193: unbound node layout or core hook passes the span through untouched\n");
    reset_state();
    g_log_levels.clear();
    g_log_text.clear();
    g_plugin_server_call = PluginServerCall{};

    const std::vector<uint8_t> frame = make_plugin_frame({0x10});
    TestPacketSpan span{frame.data(), frame.data() + frame.size()};
    FakeConnNode node{};
    const intptr_t decoder = reinterpret_cast<intptr_t>(&node.decoder);

    ol::cr::Bindings no_layout = make_193_bindings(false);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), no_layout.get());
    auto fn = exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);
    for (const int32_t stock : {0, 1}) {
        g_outbound_capture = DispatchCapture{};
        g_outbound_capture.result = stock;
        CR_CHECK_EQ(fn(decoder, reinterpret_cast<intptr_t>(&span), 7, 8), stock);
        CR_CHECK_EQ(g_outbound_capture.calls, 1);
        CR_CHECK_EQ(g_outbound_capture.last_b, reinterpret_cast<intptr_t>(&span));
        CR_CHECK_EQ(g_outbound_capture.last_c, intptr_t{7});
        CR_CHECK_EQ(g_outbound_capture.last_d, intptr_t{8});
    }
    CR_CHECK_EQ(g_plugin_server_call.calls, 0);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("ServerReceive: game.field.net_conn_node.client_id is unbound") != std::string::npos);

    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings no_decoder = make_193_bindings(false);
    no_decoder.set_field("game.field.net_conn_node.client_id", offsetof(FakeConnNode, client_id));
    ol::cr::ExportTable no_decoder_exports;
    ol_cr_register_noname(no_decoder_exports.get(), no_decoder.get());
    auto no_decoder_fn = no_decoder_exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);
    g_outbound_capture = DispatchCapture{};
    CR_CHECK_EQ(no_decoder_fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 0);
    CR_CHECK_EQ(g_outbound_capture.calls, 1);
    CR_CHECK_EQ(g_plugin_server_call.calls, 0);
    CR_CHECK(g_log_text.find("ServerReceive: game.field.net_conn_node.decoder is unbound") != std::string::npos);

    /* Without the core hook, or with a null decoder or span, the stock status passes straight through. */
    ol::cr::Bindings no_core = make_bindings();
    no_core.set_fn("game.slot.dispatch_outbound", reinterpret_cast<void(*)(void)>(&fake_capture_outbound));
    ol::cr::ExportTable no_core_exports;
    ol_cr_register_noname(no_core_exports.get(), no_core.get());
    auto no_core_fn = no_core_exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);
    g_outbound_capture = DispatchCapture{};
    g_outbound_capture.result = 1;
    CR_CHECK_EQ(no_core_fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 1);
    CR_CHECK_EQ(g_outbound_capture.calls, 1);
    CR_CHECK_EQ(g_outbound_capture.last_b, reinterpret_cast<intptr_t>(&span));
    g_outbound_capture = DispatchCapture{};
    CR_CHECK_EQ(fn(0, reinterpret_cast<intptr_t>(&span), 0, 0), 0);
    CR_CHECK_EQ(fn(decoder, 0, 0, 0), 0);
    CR_CHECK_EQ(g_outbound_capture.calls, 2);

    ol::cr::Bindings no_stock = make_bindings();
    no_stock.set_const("game.const.plugin_channel_packet_id", 0xD0);
    no_stock.set_fn("core.fn.plugin_channel_server_packet",
                    reinterpret_cast<void(*)(void)>(&fake_plugin_channel_server_packet));
    no_stock.set_field("game.field.net_conn_node.client_id", offsetof(FakeConnNode, client_id));
    no_stock.set_field("game.field.net_conn_node.decoder", offsetof(FakeConnNode, decoder));
    ol::cr::ExportTable no_stock_exports;
    ol_cr_register_noname(no_stock_exports.get(), no_stock.get());
    auto no_stock_fn = no_stock_exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(193);
    const uint8_t normal[] = {0x15, 0x16};
    TestPacketSpan normal_span{normal, normal + sizeof(normal)};
    CR_CHECK_EQ(no_stock_fn(decoder, reinterpret_cast<intptr_t>(&normal_span), 0, 0), 0);
    CR_CHECK_EQ(no_stock_fn(decoder, reinterpret_cast<intptr_t>(&span), 0, 0), 0);
    CR_CHECK_EQ(g_plugin_server_call.calls, 1);
}

extern "C" uint32_t ol_compat_tcpip_join_attempts(void);

int g_session_start_calls = 0;
static void* fake_join_session_start(int32_t, const char*, uint16_t) {
    ++g_session_start_calls;
    return &g_session_start_calls;
}

static void test_206_counts_join_attempts() {
    std::fprintf(stderr, "206: every join attempt advances the counter, bound or not, across registrations\n");
    reset_state();
    g_log_levels.clear();
    g_session_start_calls = 0;
    const uint32_t before = ol_compat_tcpip_join_attempts();

    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("game.fn.net_client_session_start", reinterpret_cast<void(*)(void)>(&fake_join_session_start));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK_EQ(ol_compat_tcpip_join_attempts(), before);
    auto fn = exports.find_by_ordinal<void*(int32_t, const char*, uint16_t)>(206);
    CR_CHECK(fn(0, "127.0.0.1", 4000) == &g_session_start_calls);
    CR_CHECK_EQ(ol_compat_tcpip_join_attempts(), before + 1u);
    CR_CHECK(fn(1, nullptr, 4000) == &g_session_start_calls);
    CR_CHECK_EQ(ol_compat_tcpip_join_attempts(), before + 2u);
    CR_CHECK_EQ(g_session_start_calls, 2);

    ol::cr::Bindings unbound = make_bindings();
    unbound.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable unbound_exports;
    ol_cr_register_noname(unbound_exports.get(), unbound.get());
    CR_CHECK_EQ(ol_compat_tcpip_join_attempts(), before + 2u);
    auto unbound_fn = unbound_exports.find_by_ordinal<void*(int32_t, const char*, uint16_t)>(206);
    CR_CHECK(unbound_fn(0, "h", 4000) == nullptr);
    CR_CHECK_EQ(ol_compat_tcpip_join_attempts(), before + 3u);
    CR_CHECK_EQ(g_session_start_calls, 2);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
}

static void test_194_plugin_channel_inbound() {
    std::fprintf(stderr, "194: splits and forwards 0xd0 D2RL v1 frames when bound, passes through otherwise\n");
    reset_state();
    g_plugin_client_call = PluginClientCall{};
    g_plugin_client_call.result = 1;
    g_inbound_capture = DispatchCapture{};
    g_inbound_capture.result = 0;

    ol::cr::Bindings bind = make_bindings();
    bind.set_const("game.const.plugin_channel_packet_id", 0xD0);
    bind.set_fn("game.slot.dispatch_inbound",
                reinterpret_cast<void(*)(void)>(&fake_capture_inbound));
    bind.set_fn("core.fn.plugin_channel_client_packet",
                reinterpret_cast<void(*)(void)>(&fake_plugin_channel_client_packet));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(intptr_t, intptr_t, intptr_t, intptr_t)>(194);
    CR_CHECK(fn != nullptr);

    int ctx = 0;
    const std::vector<uint8_t> frame = make_plugin_frame({0x77, 0x88, 0x99});
    TestPacketSpan only_plugin{frame.data(), frame.data() + frame.size()};
    CR_CHECK_EQ(fn(reinterpret_cast<intptr_t>(&ctx), reinterpret_cast<intptr_t>(&only_plugin), 0, 0), 0);
    CR_CHECK_EQ(g_plugin_client_call.calls, 1);
    CR_CHECK(g_plugin_client_call.bytes == frame);
    CR_CHECK_EQ(g_inbound_capture.calls, 0);

    std::vector<uint8_t> mixed = {0x04, 0x05};
    mixed.insert(mixed.end(), frame.begin(), frame.end());
    mixed.push_back(0x0B);
    TestPacketSpan mixed_span{mixed.data(), mixed.data() + mixed.size()};
    CR_CHECK_EQ(fn(reinterpret_cast<intptr_t>(&ctx), reinterpret_cast<intptr_t>(&mixed_span), 0, 0), 0);
    CR_CHECK_EQ(g_plugin_client_call.calls, 2);
    CR_CHECK_EQ(g_inbound_capture.calls, 2);
    CR_CHECK(g_inbound_capture.slices[0] == std::vector<uint8_t>({0x04, 0x05}));
    CR_CHECK(g_inbound_capture.slices[1] == std::vector<uint8_t>({0x0B}));

    g_inbound_capture = DispatchCapture{};
    g_inbound_capture.result = 1;
    const uint8_t normal[] = {0x21, 0x22};
    TestPacketSpan normal_span{normal, normal + sizeof(normal)};
    CR_CHECK_EQ(fn(reinterpret_cast<intptr_t>(&ctx), reinterpret_cast<intptr_t>(&normal_span), 0, 0), 1);
    CR_CHECK_EQ(g_plugin_client_call.calls, 2);
    CR_CHECK_EQ(g_inbound_capture.calls, 1);
    CR_CHECK(g_inbound_capture.slices[0] == std::vector<uint8_t>({0x21, 0x22}));
}

static void test_191_unbound() {
    std::fprintf(stderr, "191: unbound dispatcher reports once and returns the gated-out value\n");
    reset_state();
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<int32_t(void*, void*, const uint8_t*, int32_t)>(191);
    int game = 0, client = 0;
    const uint8_t packet[] = {0x03};
    CR_CHECK_EQ(fn(&game, &client, packet, 1), 0);
    CR_CHECK_EQ(fn(&game, &client, packet, 1), 0);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("game.fn.server_dispatch_client_message is unbound") != std::string::npos);
}

/* ── 212: multiplayer panel game-name refresh ────────────────────────── */

struct PanelRefreshCall {
    int calls = 0;
    void* panel = nullptr;
};
PanelRefreshCall g_panel_refresh;

static void fake_mp_panel_refresh_game_name(void* panel) {
    g_panel_refresh.calls++;
    g_panel_refresh.panel = panel;
}

static void test_212_forwards_panel() {
    std::fprintf(stderr, "212: the panel is forwarded to the game's game-name refresh\n");
    reset_state();
    g_panel_refresh = PanelRefreshCall{};
    g_log_levels.clear();
    g_log_text.clear();
    ol::cr::Bindings bind = make_bindings();
    bind.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    bind.set_fn("game.fn.mp_panel_refresh_game_name",
                reinterpret_cast<void(*)(void)>(&fake_mp_panel_refresh_game_name));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<void(void*)>(212);
    CR_CHECK(fn != nullptr);

    int panel = 0, other = 0;
    fn(&panel);
    CR_CHECK_EQ(g_panel_refresh.calls, 1);
    CR_CHECK(g_panel_refresh.panel == &panel);
    fn(&other);
    CR_CHECK_EQ(g_panel_refresh.calls, 2);
    CR_CHECK(g_panel_refresh.panel == &other);
    CR_CHECK(g_log_levels.empty());

    /* An unbound refresh is reported once per registration and never faults. */
    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    ol::cr::ExportTable unbound;
    ol_cr_register_noname(unbound.get(), bare.get());
    auto bare_fn = unbound.find_by_ordinal<void(void*)>(212);
    bare_fn(&panel);
    bare_fn(&panel);
    CR_CHECK_EQ(g_log_levels, std::string("ERROR;"));
    CR_CHECK(g_log_text.find("game.fn.mp_panel_refresh_game_name is unbound") != std::string::npos);
    CR_CHECK_EQ(g_panel_refresh.calls, 2);
}

/* ── 220 and 221: render bounding-box maths ──────────────────────────── */

struct Float4 {
    float v[4];
};
struct Float4Box {
    Float4 min, max;
};
struct BoxMatrix {
    float m[16];
};

static constexpr float kCanary = 123456.0f;

/* A quarter turn about z and a translation, in the row-vector layout. */
static BoxMatrix quarter_turn_matrix() {
    return BoxMatrix{{0, 1, 0, 0,
                      -1, 0, 0, 0,
                      0, 0, 1, 0,
                      10, 20, 30, 1}};
}

static BoxMatrix mirrored_scale_matrix() {
    return BoxMatrix{{-2, 0, 0, 0,
                      0, 3, 0, 0,
                      0, 0, -1, 0,
                      0, 0, 0, 1}};
}

static bool box_is(const Float4Box& b, std::initializer_list<float> mn, std::initializer_list<float> mx) {
    const float* lo = mn.begin();
    const float* hi = mx.begin();
    for (size_t i = 0; i < 3; ++i)
        if (b.min.v[i] != lo[i] || b.max.v[i] != hi[i]) return false;
    return b.min.v[3] == 1.0f && b.max.v[3] == 1.0f;
}

static void test_220_box_transform() {
    std::fprintf(stderr, "220: a box through a matrix is the transformed centre plus and minus the rotated extents\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<void(const void*, const void*, void*)>(220);
    CR_CHECK(fn != nullptr);

    /* The input w values are not read. */
    const Float4Box in{{{1, 2, 3, 9}}, {{3, 6, 7, -9}}};

    {
        const BoxMatrix m = quarter_turn_matrix();
        struct { Float4Box box; float tail[4]; } out{};
        for (float& f : out.tail) f = kCanary;
        fn(&in, &m, &out.box);
        CR_CHECK(box_is(out.box, {4, 21, 33}, {8, 23, 37}));
        for (const float f : out.tail) CR_CHECK_EQ(f, kCanary);
    }
    {
        const BoxMatrix m = mirrored_scale_matrix();
        Float4Box out{};
        fn(&in, &m, &out);
        CR_CHECK(box_is(out, {-6, 6, -7}, {-2, 18, -3}));
    }
    {
        /* An identity matrix returns the box with w forced to 1. */
        const BoxMatrix m{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        Float4Box out{};
        fn(&in, &m, &out);
        CR_CHECK(box_is(out, {1, 2, 3}, {3, 6, 7}));
    }
}

static void test_221_plane_box_and_centre() {
    std::fprintf(stderr, "221: a reflection plane gives a world box and a transformed centre\n");
    reset_state();
    ol::cr::Bindings bind = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    auto fn = exports.find_by_ordinal<void(const void*, const void*, void*, void*)>(221);
    CR_CHECK(fn != nullptr);

    /* Only the centre (+0x00..+0x08), the width (+0x18) and the depth (+0x20) are read. */
    float plane[9];
    for (float& f : plane) f = 1.0e30f;
    plane[0] = 1; plane[1] = 2; plane[2] = 3;
    plane[6] = 4;
    plane[8] = 6;

    {
        const BoxMatrix m = quarter_turn_matrix();
        struct { Float4Box box; float tail[4]; } out_box{};
        struct { Float4 centre; float tail[4]; } out_centre{};
        for (float& f : out_box.tail) f = kCanary;
        for (float& f : out_centre.tail) f = kCanary;
        fn(plane, &m, &out_box.box, &out_centre.centre);
        CR_CHECK(box_is(out_box.box, {8, 19, 30}, {8, 23, 36}));
        CR_CHECK_EQ(out_centre.centre.v[0], 8.0f);
        CR_CHECK_EQ(out_centre.centre.v[1], 21.0f);
        CR_CHECK_EQ(out_centre.centre.v[2], 33.0f);
        CR_CHECK_EQ(out_centre.centre.v[3], 1.0f);
        for (const float f : out_box.tail) CR_CHECK_EQ(f, kCanary);
        for (const float f : out_centre.tail) CR_CHECK_EQ(f, kCanary);
    }
    {
        /* The plane is flat in local y, so a matrix that stretches y adds no extent from it. */
        const BoxMatrix m = mirrored_scale_matrix();
        Float4Box out_box{};
        Float4 out_centre{};
        fn(plane, &m, &out_box, &out_centre);
        CR_CHECK(box_is(out_box, {-6, 6, -6}, {2, 6, 0}));
        CR_CHECK_EQ(out_centre.v[0], -2.0f);
        CR_CHECK_EQ(out_centre.v[1], 6.0f);
        CR_CHECK_EQ(out_centre.v[2], -3.0f);
        CR_CHECK_EQ(out_centre.v[3], 1.0f);
    }
}

static void test_128_returns_success() {
    ol::cr::Bindings b;
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn = exports.find_by_ordinal<uint32_t(uint32_t)>(128);
    CR_CHECK(fn != nullptr);
    if (!fn) return;
    CR_CHECK_EQ(fn(0), uint32_t{1});
    CR_CHECK_EQ(fn(5), uint32_t{1});
}

struct FakeResourceEntry {
    std::string path;
    std::string body;
    bool grow_once = false;
    bool grew = false;
};

static std::vector<FakeResourceEntry> g_fake_resources;
static int g_102_fallback_calls = 0;
static bool g_102_fallback_result = false;
static int g_103_fallback_calls = 0;
static bool g_103_fallback_result = false;
static int g_build_layout_calls = 0;
static bool g_build_layout_result = true;
static intptr_t g_build_layout_a = 0;
static std::string g_build_layout_bytes;
static std::string g_build_layout_path;

static int32_t fake_read_plugin_resource(const char* path, void* buf, size_t cap, size_t* out_size) {
    if (!out_size) return -1;
    *out_size = 0;
    if (!path || (!buf && cap != 0)) return -1;
    for (auto& entry : g_fake_resources) {
        if (entry.path == path) {
            if (entry.grow_once && buf != nullptr && !entry.grew) {
                entry.grew = true;
                entry.body += "/*extra*/";
                *out_size = entry.body.size();
                return -8;
            }
            *out_size = entry.body.size();
            if (entry.body.size() > cap) return -8;
            if (!entry.body.empty()) {
                std::memcpy(buf, entry.body.data(), entry.body.size());
            }
            return 0;
        }
    }
    return -7;
}

static bool fake_slot_load_panel(intptr_t, intptr_t, intptr_t, intptr_t) {
    ++g_102_fallback_calls;
    return g_102_fallback_result;
}

static bool fake_slot_load_controller_layout(intptr_t, intptr_t, intptr_t, intptr_t) {
    ++g_103_fallback_calls;
    return g_103_fallback_result;
}

static bool fake_slot_build_layout(intptr_t a, intptr_t data, intptr_t size, intptr_t path) {
    ++g_build_layout_calls;
    g_build_layout_a = a;
    g_build_layout_bytes.assign(reinterpret_cast<const char*>(data), static_cast<size_t>(size));
    g_build_layout_path = path ? reinterpret_cast<const char*>(path) : "";
    return g_build_layout_result;
}

static void reset_panel_resource_fakes() {
    g_fake_resources.clear();
    g_102_fallback_calls = 0;
    g_102_fallback_result = false;
    g_103_fallback_calls = 0;
    g_103_fallback_result = false;
    g_build_layout_calls = 0;
    g_build_layout_result = true;
    g_build_layout_a = 0;
    g_build_layout_bytes.clear();
    g_build_layout_path.clear();
}

static void test_102_plugin_panel_resources() {
    using Fn102 = bool(intptr_t, intptr_t, intptr_t, intptr_t);

    /* Hit on hd.json and .json without falling through. */
    {
        reset_panel_resource_fakes();
        g_fake_resources.push_back({"data/global/ui/layouts/sample.plugin/panelahd.json", "{\"hd\":1}"});
        g_fake_resources.push_back({"data/global/ui/layouts/sample.plugin/panelb.json", "{\"sd\":1}"});
        g_fake_resources.push_back({"data/global/ui/layouts/sample.plugin/explicit.json", "{\"ex\":1}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("game.slot.load_panel", reinterpret_cast<void(*)(void)>(&fake_slot_load_panel));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn = exports.find_by_ordinal<Fn102>(102);
        CR_CHECK(fn != nullptr);
        if (!fn) return;

        const char* name_hd = "Sample.Plugin\\PanelA";
        CR_CHECK(fn(reinterpret_cast<intptr_t>(&name_hd), 0, 0, 0));
        CR_CHECK_EQ(g_102_fallback_calls, 0);

        const char* name_sd = "Sample.Plugin/PanelB";
        CR_CHECK(fn(reinterpret_cast<intptr_t>(&name_sd), 0, 0, 0));
        CR_CHECK_EQ(g_102_fallback_calls, 0);

        const char* name_json = "Sample.Plugin/Explicit.json";
        CR_CHECK(fn(reinterpret_cast<intptr_t>(&name_json), 0, 0, 0));
        CR_CHECK_EQ(g_102_fallback_calls, 0);

        /* Miss falls through to slot_load_panel. */
        g_102_fallback_result = true;
        const char* missing = "Sample.Plugin/Missing";
        CR_CHECK(fn(reinterpret_cast<intptr_t>(&missing), 0, 0, 0));
        CR_CHECK_EQ(g_102_fallback_calls, 1);
    }

    /* Unbound core_read_plugin_resource falls through to slot_load_panel. */
    {
        reset_panel_resource_fakes();
        g_102_fallback_result = true;
        ol::cr::Bindings b;
        b.set_fn("game.slot.load_panel", reinterpret_cast<void(*)(void)>(&fake_slot_load_panel));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn = exports.find_by_ordinal<Fn102>(102);
        CR_CHECK(fn != nullptr);
        if (!fn) return;

        const char* name = "Sample.Plugin/PanelA";
        CR_CHECK(fn(reinterpret_cast<intptr_t>(&name), 0, 0, 0));
        CR_CHECK_EQ(g_102_fallback_calls, 1);
    }
}

static void test_103_plugin_layout_serving() {
    using Fn103 = bool(intptr_t, intptr_t, intptr_t, intptr_t);

    /* Hit with path normalization, buffer growth retry, and return propagation. */
    {
        reset_panel_resource_fakes();
        g_fake_resources.push_back({"data/global/ui/layouts/sample.plugin/mainhd.json", "{\"name\":\"main\"}", true, false});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        b.set_fn("game.slot.load_controller_layout", reinterpret_cast<void(*)(void)>(&fake_slot_load_controller_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn = exports.find_by_ordinal<Fn103>(103);
        CR_CHECK(fn != nullptr);
        if (!fn) return;

        const char* raw_path = "\\Global\\UI\\Layouts\\Sample.Plugin\\MainHD.json";
        g_build_layout_result = true;
        CR_CHECK(fn(0x1234, reinterpret_cast<intptr_t>(&raw_path), 0, 0));
        CR_CHECK_EQ(g_build_layout_calls, 1);
        CR_CHECK_EQ(g_103_fallback_calls, 0);
        CR_CHECK_EQ(g_build_layout_a, intptr_t{0x1234});
        CR_CHECK_EQ(g_build_layout_path, std::string("data/global/ui/layouts/sample.plugin/mainhd.json"));
        CR_CHECK_EQ(g_build_layout_bytes, std::string("{\"name\":\"main\"}/*extra*/"));

        /* Propagates false from slot_build_layout without falling back. */
        g_build_layout_result = false;
        CR_CHECK(!fn(0x5678, reinterpret_cast<intptr_t>(&raw_path), 0, 0));
        CR_CHECK_EQ(g_build_layout_calls, 2);
        CR_CHECK_EQ(g_103_fallback_calls, 0);

        /* Miss falls through to slot_load_controller_layout. */
        g_103_fallback_result = true;
        const char* missing = "Global/UI/Layouts/Sample.Plugin/Missing.json";
        CR_CHECK(fn(0x1234, reinterpret_cast<intptr_t>(&missing), 0, 0));
        CR_CHECK_EQ(g_103_fallback_calls, 1);
    }

    /* Unbound slot_build_layout falls through to slot_load_controller_layout. */
    {
        reset_panel_resource_fakes();
        g_fake_resources.push_back({"data/global/ui/layouts/sample.plugin/mainhd.json", "{}"});
        g_103_fallback_result = true;

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("game.slot.load_controller_layout", reinterpret_cast<void(*)(void)>(&fake_slot_load_controller_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn = exports.find_by_ordinal<Fn103>(103);
        CR_CHECK(fn != nullptr);
        if (!fn) return;

        const char* raw_path = "Global/UI/Layouts/Sample.Plugin/MainHD.json";
        CR_CHECK(fn(0x1234, reinterpret_cast<intptr_t>(&raw_path), 0, 0));
        CR_CHECK_EQ(g_103_fallback_calls, 1);
    }
}

static std::vector<std::string> g_fake_child_layout_names;
static int g_visit_child_calls = 0;
static uint32_t g_visit_last_stock_panel = 0xFFFFFFFFu;
static uint8_t g_visit_last_controller = 0xFFu;
static std::vector<std::string> g_105_warn_logs;

static uint8_t fake_visit_child_layouts(uint32_t stock_panel, uint8_t controller_layout,
                                        void (*visitor)(const char*, void*), void* ud) {
    ++g_visit_child_calls;
    g_visit_last_stock_panel = stock_panel;
    g_visit_last_controller = controller_layout;
    if (visitor) {
        for (const auto& name : g_fake_child_layout_names) {
            visitor(name.c_str(), ud);
        }
    }
    return g_fake_child_layout_names.empty() ? 0u : 1u;
}

static void fake_105_log(const char* level, const char* msg) {
    if (level && std::strcmp(level, "WARN") == 0 && msg) {
        g_105_warn_logs.emplace_back(msg);
    }
}

static void reset_105_fakes() {
    reset_panel_resource_fakes();
    g_fake_child_layout_names.clear();
    g_visit_child_calls = 0;
    g_visit_last_stock_panel = 0xFFFFFFFFu;
    g_visit_last_controller = 0xFFu;
    g_105_warn_logs.clear();
}

static void test_105_child_layout_splicing() {
    using Fn103 = bool(intptr_t, intptr_t, intptr_t, intptr_t);
    using Fn105 = bool(intptr_t, intptr_t, intptr_t, intptr_t);

    /* Multi-plugin splice onto trailing-comma MXL-style parent layout. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"PluginA/PanelA", "PluginB/PanelB"};
        g_fake_resources.push_back({"data/global/ui/layouts/plugina/panelahd.json",
                                    "\xEF\xBB\xBF  {\"type\":\"Widget\",\"name\":\"ChildA\"} \n"});
        g_fake_resources.push_back({"data/global/ui/layouts/pluginb/panelbhd.json",
                                    "{\"type\":\"Widget\",\"name\":\"ChildB\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_105_log));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn105 = exports.find_by_ordinal<Fn105>(105);
        CR_CHECK(fn105 != nullptr);
        if (!fn105) return;

        const std::string parent =
            "{\n"
            "  // trailing comma in parent layout\n"
            "  \"type\": \"PlayerInventoryPanel\",\n"
            "  \"fields\": { \"children\": [\"nested_ignored\"] },\n"
            "  \"children\": [\n"
            "    { \"type\": \"ButtonWidget\", \"name\": \"ExistingChild\" }, /* keep */\n"
            "  ]\n"
            "}";
        const char* path = "Global\\UI\\Layouts\\PlayerInventoryExpansionLayoutHD.json";
        CR_CHECK(fn105(0x42, reinterpret_cast<intptr_t>(parent.data()),
                       static_cast<intptr_t>(parent.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_visit_child_calls, 1);
        CR_CHECK_EQ(g_visit_last_stock_panel, 1u);
        CR_CHECK_EQ(g_visit_last_controller, uint8_t{0});
        CR_CHECK_EQ(g_build_layout_calls, 1);
        CR_CHECK(g_build_layout_bytes.find("\"ExistingChild\"") != std::string::npos);
        CR_CHECK(g_build_layout_bytes.find("\"ChildA\"") != std::string::npos);
        CR_CHECK(g_build_layout_bytes.find("\"ChildB\"") != std::string::npos);
        CR_CHECK(g_build_layout_bytes.find(",,") == std::string::npos);
        CR_CHECK(g_105_warn_logs.empty());
    }

    /* Parent without trailing comma and parent with no top-level children key. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"PluginA/PanelA"};
        g_fake_resources.push_back({"data/global/ui/layouts/plugina/panelahd.json", "{\"name\":\"ChildA\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn105 = exports.find_by_ordinal<Fn105>(105);
        CR_CHECK(fn105 != nullptr);
        if (!fn105) return;

        const std::string parent_no_comma = "{\"children\":[{\"name\":\"Existing\"}]}";
        const char* path = "data/global/ui/layouts/playerinventoryoriginallayouthd.json";
        CR_CHECK(fn105(1, reinterpret_cast<intptr_t>(parent_no_comma.data()),
                       static_cast<intptr_t>(parent_no_comma.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_build_layout_bytes,
                    std::string("{\"children\":[{\"name\":\"Existing\"}, {\"name\":\"ChildA\"}]}"));

        const std::string parent_no_children = "{\"type\":\"Panel\",\"nested\":{\"children\":[]}}";
        CR_CHECK(fn105(1, reinterpret_cast<intptr_t>(parent_no_children.data()),
                       static_cast<intptr_t>(parent_no_children.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_build_layout_bytes,
                    std::string("{\"type\":\"Panel\",\"nested\":{\"children\":[]}, \"children\": [{\"name\":\"ChildA\"}]}"));
    }

    /* Controller path prefers controller/<child>hd.json and falls back to <child>hd.json. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"PluginA/CtrlSpecific", "PluginB/SharedChild"};
        g_fake_resources.push_back({"data/global/ui/layouts/controller/plugina/ctrlspecifichd.json",
                                    "{\"name\":\"CtrlOnly\"}"});
        g_fake_resources.push_back({"data/global/ui/layouts/plugina/ctrlspecifichd.json",
                                    "{\"name\":\"KbmShadowed\"}"});
        g_fake_resources.push_back({"data/global/ui/layouts/pluginb/sharedchildhd.json",
                                    "{\"name\":\"FallbackShared\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn105 = exports.find_by_ordinal<Fn105>(105);
        CR_CHECK(fn105 != nullptr);
        if (!fn105) return;

        const std::string parent = "{\"children\":[]}";
        const char* path = "data/global/ui/layouts/controller/playerinventoryexpansionlayouthd.json";
        CR_CHECK(fn105(2, reinterpret_cast<intptr_t>(parent.data()),
                       static_cast<intptr_t>(parent.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_visit_last_controller, uint8_t{1});
        CR_CHECK(g_build_layout_bytes.find("\"CtrlOnly\"") != std::string::npos);
        CR_CHECK(g_build_layout_bytes.find("\"KbmShadowed\"") == std::string::npos);
        CR_CHECK(g_build_layout_bytes.find("\"FallbackShared\"") != std::string::npos);
    }

    /* Missing and malformed children are skipped with WARN without breaking valid siblings. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"Plugin/Missing", "Plugin/Malformed", "Plugin/Good"};
        g_fake_resources.push_back({"data/global/ui/layouts/plugin/malformedhd.json", "not-an-object"});
        g_fake_resources.push_back({"data/global/ui/layouts/plugin/goodhd.json", "{\"name\":\"Good\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_105_log));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn105 = exports.find_by_ordinal<Fn105>(105);
        CR_CHECK(fn105 != nullptr);
        if (!fn105) return;

        const std::string parent = "{\"children\":[]}";
        const char* path = "data/global/ui/layouts/playerinventoryexpansionlayouthd.json";
        CR_CHECK(fn105(3, reinterpret_cast<intptr_t>(parent.data()),
                       static_cast<intptr_t>(parent.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_build_layout_bytes, std::string("{\"children\":[{\"name\":\"Good\"}]}"));
        CR_CHECK_EQ(g_105_warn_logs.size(), size_t{2});
    }

    /* Non-target layout passes through unmodified without visiting child layouts. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"Plugin/Good"};
        g_fake_resources.push_back({"data/global/ui/layouts/plugin/goodhd.json", "{\"name\":\"Good\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn105 = exports.find_by_ordinal<Fn105>(105);
        CR_CHECK(fn105 != nullptr);
        if (!fn105) return;

        const std::string parent = "{\"children\":[]}";
        const char* path = "data/global/ui/layouts/characterselectpanelhd.json";
        CR_CHECK(fn105(4, reinterpret_cast<intptr_t>(parent.data()),
                       static_cast<intptr_t>(parent.size()), reinterpret_cast<intptr_t>(path)));
        CR_CHECK_EQ(g_visit_child_calls, 0);
        CR_CHECK_EQ(g_build_layout_bytes, parent);
    }

    /* NONAME_103 plugin-overridden stock layout routes through NONAME_105 and gets child injection. */
    {
        reset_105_fakes();
        g_fake_child_layout_names = {"Plugin/Good"};
        g_fake_resources.push_back({"data/global/ui/layouts/playerinventoryoriginallayouthd.json",
                                    "{\"children\":[{\"name\":\"StockOverride\"}]}"});
        g_fake_resources.push_back({"data/global/ui/layouts/plugin/goodhd.json", "{\"name\":\"Good\"}"});

        ol::cr::Bindings b;
        b.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void(*)(void)>(&fake_read_plugin_resource));
        b.set_fn("svc.panel.visit_child_layouts", reinterpret_cast<void(*)(void)>(&fake_visit_child_layouts));
        b.set_fn("game.slot.build_layout", reinterpret_cast<void(*)(void)>(&fake_slot_build_layout));
        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn103 = exports.find_by_ordinal<Fn103>(103);
        CR_CHECK(fn103 != nullptr);
        if (!fn103) return;

        const char* raw_path = "Global\\UI\\Layouts\\PlayerInventoryOriginalLayoutHD.json";
        CR_CHECK(fn103(5, reinterpret_cast<intptr_t>(&raw_path), 0, 0));
        CR_CHECK_EQ(g_visit_child_calls, 1);
        CR_CHECK_EQ(g_build_layout_bytes,
                    std::string("{\"children\":[{\"name\":\"StockOverride\"}, {\"name\":\"Good\"}]}"));
    }
}

static bool g_qol_enable_respec = false;
static bool g_qol_always_new_maps = false;
static bool g_qol_rotw_legacy_keybind = false;
static ol::cr::noname::AutomapSettings g_qol_automap{};
static bool fake_qol_enable_respec() { return g_qol_enable_respec; }
static bool fake_qol_always_new_maps() { return g_qol_always_new_maps; }
static bool fake_qol_rotw_legacy_keybind() { return g_qol_rotw_legacy_keybind; }
static ol::cr::noname::AutomapSettings fake_qol_automap() { return g_qol_automap; }

static int32_t fake_qol_locale_lookup(const char* code) {
    if (!code) return -1;
    if (std::strcmp(code, "enUS") == 0) return 0;
    if (std::strcmp(code, "deDE") == 0) return 2;
    if (std::strcmp(code, "frFR") == 0) return 3;
    if (std::strcmp(code, "koKR") == 0) return 5;
    return -1;
}

static std::vector<int32_t> g_qol_set_text_calls;
static std::vector<int32_t> g_qol_set_audio_calls;
static uint32_t g_qol_cur_text_locale = 0xFFFFFFFFu;
static uint32_t g_qol_cur_audio_locale = 0xFFFFFFFFu;
static int32_t g_qol_default_text_locale = -1;
static int g_qol_text_locale_calls = 0;
static int g_qol_audio_locale_calls = 0;
static ol::cr::noname::LocaleCode g_qol_settings_text_locale{};
static ol::cr::noname::LocaleCode g_qol_settings_audio_locale{};
static void fake_qol_set_text_locale(int32_t idx) { g_qol_set_text_calls.push_back(idx); }
static void fake_qol_set_audio_locale(int32_t idx) { g_qol_set_audio_calls.push_back(idx); }
static uint32_t fake_qol_text_locale() { ++g_qol_text_locale_calls; return g_qol_cur_text_locale; }
static uint32_t fake_qol_audio_locale() { ++g_qol_audio_locale_calls; return g_qol_cur_audio_locale; }
static int32_t fake_qol_default_text_locale() { return g_qol_default_text_locale; }
static ol::cr::noname::LocaleCode fake_qol_settings_text_locale() { return g_qol_settings_text_locale; }
static ol::cr::noname::LocaleCode fake_qol_settings_audio_locale() { return g_qol_settings_audio_locale; }

struct FakeGameString {
    const char* data;
    size_t size;
    char buf[256];
};

struct FakeMpPanel {
    uint8_t flags[16];
    FakeGameString info_text;
};

static std::string g_qol_mp_initial_text;
static bool g_qol_mp_null_data = false;
static int g_qol_string_assign_calls = 0;
static const char* g_qol_mod_name = nullptr;
static const char* g_qol_session_game_id = nullptr;

static const char* fake_qol_mp_panel_build_text_buf(void* panel) {
    auto* p = static_cast<FakeMpPanel*>(panel);
    const size_t n = std::min(g_qol_mp_initial_text.size(), sizeof(p->info_text.buf) - 1);
    std::memcpy(p->info_text.buf, g_qol_mp_initial_text.data(), n);
    p->info_text.buf[n] = '\0';
    p->info_text.data = g_qol_mp_null_data ? nullptr : p->info_text.buf;
    p->info_text.size = n;
    return p->info_text.data ? p->info_text.data : "";
}

static void fake_qol_string_assign(void* str, const char* data, size_t size) {
    ++g_qol_string_assign_calls;
    auto* s = static_cast<FakeGameString*>(str);
    const size_t n = std::min(size, sizeof(s->buf) - 1);
    if (data && n > 0) std::memcpy(s->buf, data, n);
    s->buf[n] = '\0';
    s->data = s->buf;
    s->size = n;
}

static const char* fake_qol_mod_name() { return g_qol_mod_name; }
static const char* fake_qol_session_game_id() { return g_qol_session_game_id; }

static void* g_qol_render_ctx = nullptr;
static void* fake_qol_get_render_context() { return g_qol_render_ctx; }
static intptr_t fake_qol_stage_render_context(void* a) { return reinterpret_cast<intptr_t>(a) + 7; }

static void* g_qol_launch_params = nullptr;
static void* fake_qol_get_launch_params() { return g_qol_launch_params; }
static const char* fake_qol_mp_panel_build_text(void*) { return "panel-text"; }

static void test_111_launch_params_toggles() {
    std::fprintf(stderr, "111: Launch params toggles and CLI precedence\n");
    reset_state();
    reset_forward_state();

    ol::cr::Bindings b = make_bindings();
    bind_forwards(b);
    b.set_fn("core.settings.always_generate_new_maps", reinterpret_cast<void(*)(void)>(&fake_qol_always_new_maps));
    b.set_fn("core.settings.player_enable_respec", reinterpret_cast<void(*)(void)>(&fake_qol_enable_respec));
    b.set_fn("core.settings.player_always_enable_rotw_legacy_graphics_keybind",
             reinterpret_cast<void(*)(void)>(&fake_qol_rotw_legacy_keybind));
    b.set_field("game.field.launch_params.reset_offline_maps", 4);
    b.set_field("game.field.launch_params.enable_respec", 8);
    b.set_field("game.field.launch_params.rotw_legacy_graphics", 12);

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn_111 = exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
    CR_CHECK(fn_111 != nullptr);

    uint8_t params[64] = {};
    g_qol_always_new_maps = true;
    g_qol_enable_respec = true;
    g_qol_rotw_legacy_keybind = true;
    CR_CHECK_EQ(fn_111(1, nullptr, params), kParseResult);
    CR_CHECK_EQ(params[4], uint8_t{1});
    CR_CHECK_EQ(params[8], uint8_t{1});
    CR_CHECK_EQ(params[12], uint8_t{1});

    std::memset(params, 0, sizeof(params));
    g_qol_always_new_maps = false;
    g_qol_enable_respec = false;
    g_qol_rotw_legacy_keybind = false;
    CR_CHECK_EQ(fn_111(1, nullptr, params), kParseResult);
    CR_CHECK_EQ(params[4], uint8_t{0});
    CR_CHECK_EQ(params[8], uint8_t{0});
    CR_CHECK_EQ(params[12], uint8_t{0});

    params[4] = 2;
    params[8] = 3;
    params[12] = 4;
    g_qol_always_new_maps = true;
    g_qol_enable_respec = true;
    g_qol_rotw_legacy_keybind = true;
    CR_CHECK_EQ(fn_111(1, nullptr, params), kParseResult);
    CR_CHECK_EQ(params[4], uint8_t{2});
    CR_CHECK_EQ(params[8], uint8_t{3});
    CR_CHECK_EQ(params[12], uint8_t{4});

    CR_CHECK_EQ(fn_111(1, nullptr, nullptr), kParseResult);

    ol::cr::Bindings bare = make_bindings();
    bind_forwards(bare);
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    auto bare_111 = bare_exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
    std::memset(params, 0, sizeof(params));
    CR_CHECK_EQ(bare_111(1, nullptr, params), kParseResult);
    CR_CHECK_EQ(params[4], uint8_t{0});
    CR_CHECK_EQ(params[8], uint8_t{0});
    CR_CHECK_EQ(params[12], uint8_t{0});
}

static void test_111_locale_overrides() {
    std::fprintf(stderr, "111: Text and audio locale overrides\n");
    reset_state();
    reset_forward_state();

    char text_cfg[32] = {};
    char audio_cfg[32] = {};
    ol::cr::Bindings b = make_bindings();
    bind_forwards(b);
    b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
    b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
    b.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_text_locale));
    b.set_fn("game.fn.set_audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_audio_locale));
    b.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
    b.set_fn("game.fn.default_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_default_text_locale));
    b.set_field("game.field.launch_params.locale_code", 16);
    b.set_var("core.config.text_locale", text_cfg);
    b.set_var("core.config.audio_locale", audio_cfg);

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn_111 = exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
    CR_CHECK(fn_111 != nullptr);

    uint8_t params[64] = {};

    // Text locale only.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    std::strcpy(text_cfg, "frFR");
    audio_cfg[0] = '\0';
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 3);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{0});

    // Audio locale only preserves CLI locale_code first.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    text_cfg[0] = '\0';
    std::strcpy(audio_cfg, "koKR");
    std::strcpy(reinterpret_cast<char*>(params + 16), "deDE");
    g_qol_cur_text_locale = 3;
    g_qol_default_text_locale = 0;
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 2);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

    // Audio locale only falls back to current text_locale when CLI locale is empty.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    params[16] = 0;
    g_qol_cur_text_locale = 3;
    g_qol_default_text_locale = 0;
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 3);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

    // Audio locale only falls back to default_text_locale when current is invalid.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    g_qol_cur_text_locale = 0xFFFFFFFFu;
    g_qol_default_text_locale = 0;
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 0);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

    // Audio locale only defaults preserved text locale to 0 (enUS) when default_text_locale is also invalid.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    g_qol_cur_text_locale = 0xFFFFFFFFu;
    g_qol_default_text_locale = -1;
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 0);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

    // Settings-function locale bindings win over legacy config variables.
    {
        ol::cr::Bindings bs = make_bindings();
        bind_forwards(bs);
        bs.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
        bs.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_text_locale));
        bs.set_fn("game.fn.set_audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_audio_locale));
        bs.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
        bs.set_fn("core.settings.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_text_locale));
        bs.set_fn("core.settings.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_audio_locale));
        bs.set_var("core.config.text_locale", text_cfg);
        bs.set_var("core.config.audio_locale", audio_cfg);
        ol::cr::ExportTable exp_s;
        ol_cr_register_noname(exp_s.get(), bs.get());
        auto fn_111_s = exp_s.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
        CR_CHECK(fn_111_s != nullptr);
        std::strcpy(text_cfg, "deDE");
        std::strcpy(audio_cfg, "frFR");
        g_qol_cur_text_locale = 0xFFFFFFFFu;
        g_qol_settings_text_locale = {};
        g_qol_settings_audio_locale = {};
        std::strcpy(g_qol_settings_audio_locale.value, "koKR");
        g_qol_set_text_calls.clear();
        g_qol_set_audio_calls.clear();
        fn_111_s(0, nullptr, params);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_text_calls[0], 0);
        CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

        std::strcpy(g_qol_settings_text_locale.value, "frFR");
        g_qol_set_text_calls.clear();
        g_qol_set_audio_calls.clear();
        fn_111_s(0, nullptr, params);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_text_calls[0], 3);
        CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);
    }
    ol_cr_register_noname(exports.get(), b.get());

    // Both text_locale and audio_locale set: no extra preserve call.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    std::strcpy(text_cfg, "frFR");
    std::strcpy(audio_cfg, "koKR");
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_text_calls[0], 3);
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
    CR_CHECK_EQ(g_qol_set_audio_calls[0], 5);

    // Invalid codes log WARN and invoke neither setter.
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    g_log_levels.clear();
    g_log_text.clear();
    std::strcpy(text_cfg, "xxXX");
    std::strcpy(audio_cfg, "yyYY");
    fn_111(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{0});
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{0});
    CR_CHECK_EQ(g_log_levels, std::string("WARN;WARN;"));
    CR_CHECK(g_log_text.find("text_locale") != std::string::npos);
    CR_CHECK(g_log_text.find("audio_locale") != std::string::npos);

    // Unbound set_audio_locale does not trigger text-locale preservation.
    ol::cr::Bindings b_no_audio = make_bindings();
    bind_forwards(b_no_audio);
    b_no_audio.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
    b_no_audio.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_text_locale));
    b_no_audio.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
    b_no_audio.set_var("core.config.text_locale", text_cfg);
    b_no_audio.set_var("core.config.audio_locale", audio_cfg);
    ol::cr::ExportTable exports_no_audio;
    ol_cr_register_noname(exports_no_audio.get(), b_no_audio.get());
    auto fn_111_no_audio = exports_no_audio.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
    CR_CHECK(fn_111_no_audio != nullptr);
    g_qol_set_text_calls.clear();
    g_qol_set_audio_calls.clear();
    text_cfg[0] = '\0';
    std::strcpy(audio_cfg, "koKR");
    g_qol_cur_text_locale = 3;
    fn_111_no_audio(0, nullptr, params);
    CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{0});
    CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{0});
}

static void test_164_rotw_legacy_graphics_keybind() {
    std::fprintf(stderr, "164: RenderContext legacy graphics keybind\n");
    reset_state();

    ol::cr::Bindings b = make_bindings();
    b.set_fn("game.fn.stage_render_context", reinterpret_cast<void(*)(void)>(&fake_qol_stage_render_context));
    b.set_fn("game.fn.get_render_context", reinterpret_cast<void(*)(void)>(&fake_qol_get_render_context));
    b.set_fn("core.settings.player_always_enable_rotw_legacy_graphics_keybind",
             reinterpret_cast<void(*)(void)>(&fake_qol_rotw_legacy_keybind));
    b.set_field("game.field.render_context.rotw_legacy_graphics", 16);

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn_164 = exports.find_by_ordinal<intptr_t(void*)>(164);
    CR_CHECK(fn_164 != nullptr);

    uint8_t ctx[32] = {};
    int arg = 0;
    g_qol_render_ctx = ctx;

    g_qol_rotw_legacy_keybind = true;
    CR_CHECK_EQ(fn_164(&arg), reinterpret_cast<intptr_t>(&arg) + 7);
    CR_CHECK_EQ(ctx[16], uint8_t{1});

    ctx[16] = 0;
    g_qol_rotw_legacy_keybind = false;
    CR_CHECK_EQ(fn_164(&arg), reinterpret_cast<intptr_t>(&arg) + 7);
    CR_CHECK_EQ(ctx[16], uint8_t{0});

    g_qol_rotw_legacy_keybind = true;
    ol_cr_noname_apply_rotw_legacy_graphics_keybind();
    CR_CHECK_EQ(ctx[16], uint8_t{1});

    g_qol_render_ctx = nullptr;
    ol_cr_noname_apply_rotw_legacy_graphics_keybind();

    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("game.fn.stage_render_context", reinterpret_cast<void(*)(void)>(&fake_qol_stage_render_context));
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    auto bare_164 = bare_exports.find_by_ordinal<intptr_t(void*)>(164);
    ctx[16] = 0;
    g_qol_render_ctx = ctx;
    CR_CHECK_EQ(bare_164(&arg), reinterpret_cast<intptr_t>(&arg) + 7);
    CR_CHECK_EQ(ctx[16], uint8_t{0});
}

static void test_126_127_132_locale_settings() {
    std::fprintf(stderr, "126/127/132: Configured text/audio locale overrides\n");
    reset_state();
    reset_locale_state();

    char legacy_text[32] = {};
    char legacy_audio[32] = {};

    // Settings-function bindings override 126, 127, and 132 even when game getters are unbound.
    {
        ol::cr::Bindings b = make_bindings();
        b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
        b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
        b.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_set_text_locale));
        b.set_fn("game.fn.launcher_text_locale", reinterpret_cast<void(*)(void)>(&fake_launcher_locale));
        b.set_fn("core.settings.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_text_locale));
        b.set_fn("core.settings.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_audio_locale));
        b.set_var("core.config.text_locale", legacy_text);
        b.set_var("core.config.audio_locale", legacy_audio);

        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn_126 = exports.find_by_ordinal<uint32_t(void)>(126);
        auto fn_127 = exports.find_by_ordinal<uint32_t(void)>(127);
        auto fn_132 = exports.find_by_ordinal<ApplyLocaleExport>(132);
        CR_CHECK(fn_126 && fn_127 && fn_132);

        std::strcpy(legacy_text, "deDE");
        std::strcpy(legacy_audio, "deDE");
        g_qol_settings_text_locale = {};
        g_qol_settings_audio_locale = {};
        std::strcpy(g_qol_settings_text_locale.value, "frFR");
        std::strcpy(g_qol_settings_audio_locale.value, "koKR");
        g_launcher_locale = 8;

        CR_CHECK_EQ(fn_126(), static_cast<uint32_t>(3));
        CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(5));
        fn_132(1);
        CR_CHECK_EQ(g_locale_applied.size(), size_t{1});
        CR_CHECK_EQ(g_locale_applied[0], 3);
        CR_CHECK(g_log_text.empty());

        // Empty settings value does not fall back to legacy config variables.
        g_qol_settings_text_locale.value[0] = '\0';
        g_qol_settings_audio_locale.value[0] = '\0';
        fn_132(1);
        CR_CHECK_EQ(g_locale_applied.back(), 8);
        CR_CHECK_EQ(fn_126(), 0xFFFFFFFFu);
        CR_CHECK_EQ(fn_127(), 0xFFFFFFFFu);
    }

    // With game getters bound, empty settings fall through cleanly and valid settings short-circuit them.
    {
        g_log_levels.clear();
        g_log_text.clear();
        g_qol_text_locale_calls = 0;
        g_qol_audio_locale_calls = 0;
        g_qol_cur_text_locale = 4;
        g_qol_cur_audio_locale = 7;

        ol::cr::Bindings b = make_bindings();
        b.set_fn("core.fn.log", reinterpret_cast<void(*)(void)>(&fake_core_log));
        b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
        b.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
        b.set_fn("game.fn.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_audio_locale));
        b.set_fn("core.settings.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_text_locale));
        b.set_fn("core.settings.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_audio_locale));

        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn_126 = exports.find_by_ordinal<uint32_t(void)>(126);
        auto fn_127 = exports.find_by_ordinal<uint32_t(void)>(127);

        std::strcpy(g_qol_settings_text_locale.value, "deDE");
        std::strcpy(g_qol_settings_audio_locale.value, "frFR");
        CR_CHECK_EQ(fn_126(), static_cast<uint32_t>(2));
        CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(3));
        CR_CHECK_EQ(g_qol_text_locale_calls, 0);
        CR_CHECK_EQ(g_qol_audio_locale_calls, 0);

        g_qol_settings_text_locale.value[0] = '\0';
        g_qol_settings_audio_locale.value[0] = '\0';
        CR_CHECK_EQ(fn_126(), static_cast<uint32_t>(4));
        CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(7));
        CR_CHECK_EQ(g_qol_text_locale_calls, 1);
        CR_CHECK_EQ(g_qol_audio_locale_calls, 1);

        // Invalid codes warn and fall through to game getters (preserving kLocaleNone).
        g_qol_cur_text_locale = 0xFFFFFFFFu;
        g_qol_cur_audio_locale = 0xFFFFFFFFu;
        std::strcpy(g_qol_settings_text_locale.value, "xxXX");
        std::strcpy(g_qol_settings_audio_locale.value, "yyYY");
        CR_CHECK_EQ(fn_126(), 0xFFFFFFFFu);
        CR_CHECK_EQ(fn_127(), 0xFFFFFFFFu);
        CR_CHECK_EQ(g_log_levels, std::string("WARN;WARN;"));
    }

    // Legacy core.config.*_locale fallback works for 126 and 127 when settings functions are unbound.
    {
        g_qol_text_locale_calls = 0;
        g_qol_audio_locale_calls = 0;
        g_qol_cur_text_locale = 1;
        g_qol_cur_audio_locale = 2;

        ol::cr::Bindings b = make_bindings();
        b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
        b.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
        b.set_fn("game.fn.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_audio_locale));
        b.set_var("core.config.text_locale", legacy_text);
        b.set_var("core.config.audio_locale", legacy_audio);

        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn_126 = exports.find_by_ordinal<uint32_t(void)>(126);
        auto fn_127 = exports.find_by_ordinal<uint32_t(void)>(127);

        std::strcpy(legacy_text, "frFR");
        std::strcpy(legacy_audio, "koKR");
        CR_CHECK_EQ(fn_126(), static_cast<uint32_t>(3));
        CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(5));
        CR_CHECK_EQ(g_qol_text_locale_calls, 0);
        CR_CHECK_EQ(g_qol_audio_locale_calls, 0);

        legacy_text[0] = '\0';
        legacy_audio[0] = '\0';
        CR_CHECK_EQ(fn_126(), static_cast<uint32_t>(1));
        CR_CHECK_EQ(fn_127(), static_cast<uint32_t>(2));
    }

    // Audio-only override in 111 preserves text locale across the one-shot startup
    // audio->text sync call to 132, while still allowing subsequent explicit changes.
    {
        reset_forward_state();
        g_qol_settings_text_locale = {};
        g_qol_settings_audio_locale = {};
        g_qol_cur_text_locale = 0xFFFFFFFFu;
        g_qol_default_text_locale = -1;
        g_qol_set_text_calls.clear();
        g_qol_set_audio_calls.clear();

        ol::cr::Bindings b = make_bindings();
        bind_forwards(b);
        b.set_fn("game.fn.locale_code_to_index", reinterpret_cast<void(*)(void)>(&fake_qol_locale_lookup));
        b.set_fn("game.fn.set_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_text_locale));
        b.set_fn("game.fn.set_audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_set_audio_locale));
        b.set_fn("game.fn.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_text_locale));
        b.set_fn("game.fn.default_text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_default_text_locale));
        b.set_fn("core.settings.text_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_text_locale));
        b.set_fn("core.settings.audio_locale", reinterpret_cast<void(*)(void)>(&fake_qol_settings_audio_locale));

        ol::cr::ExportTable exports;
        ol_cr_register_noname(exports.get(), b.get());
        auto fn_111 = exports.find_by_ordinal<intptr_t(uint32_t, void*, void*)>(111);
        auto fn_132 = exports.find_by_ordinal<void(int32_t)>(132);
        CR_CHECK(fn_111 != nullptr);
        CR_CHECK(fn_132 != nullptr);

        uint8_t params[64] = {};
        std::strcpy(g_qol_settings_audio_locale.value, "deDE"); // index 2 in fake_qol_locale_lookup
        fn_111(0, nullptr, params);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_text_calls[0], 0);
        CR_CHECK_EQ(g_qol_set_audio_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_audio_calls[0], 2);

        // An earlier matching Settings load (0 == preserved) keeps the one-shot guard intact.
        fn_132(0);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{2});
        CR_CHECK_EQ(g_qol_set_text_calls[1], 0);

        // Startup audio->text sync (2 == audio_idx) is overridden back to preserved 0 and consumed.
        fn_132(2);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{3});
        CR_CHECK_EQ(g_qol_set_text_calls[2], 0);

        // A later explicit user change in Options to 2 succeeds now that the guard was consumed.
        fn_132(2);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{4});
        CR_CHECK_EQ(g_qol_set_text_calls[3], 2);

        // Re-arming via 111 followed by an unrelated explicit selection clears the guard.
        g_qol_set_text_calls.clear();
        fn_111(0, nullptr, params);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{1});
        CR_CHECK_EQ(g_qol_set_text_calls[0], 0);
        fn_132(3);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{2});
        CR_CHECK_EQ(g_qol_set_text_calls[1], 3);
        fn_132(2);
        CR_CHECK_EQ(g_qol_set_text_calls.size(), size_t{3});
        CR_CHECK_EQ(g_qol_set_text_calls[2], 2);
    }
}

static void test_214_automap_flags() {
    std::fprintf(stderr, "214: MultiplayerPanelText automap HUD flags\n");
    reset_state();

    ol::cr::Bindings b = make_bindings();
    b.set_fn("game.fn.mp_panel_build_text", reinterpret_cast<void(*)(void)>(&fake_qol_mp_panel_build_text));
    b.set_fn("game.fn.get_launch_parameters", reinterpret_cast<void(*)(void)>(&fake_qol_get_launch_params));
    b.set_fn("core.settings.automap", reinterpret_cast<void(*)(void)>(&fake_qol_automap));
    b.set_field("game.field.launch_params.game_mode", 5);
    b.set_field("game.field.mp_panel.show_area_name", 2);
    b.set_field("game.field.mp_panel.show_game_version", 4);
    b.set_field("game.field.mp_panel.show_game_difficulty", 6);
    b.set_field("game.field.mp_panel.show_game_ip_address", 8);
    b.set_field("game.field.mp_panel.show_game_type_expansion", 10);

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn_214 = exports.find_by_ordinal<const char*(void*)>(214);
    CR_CHECK(fn_214 != nullptr);

    uint8_t panel[32] = {};
    uint8_t lp[16] = {};
    g_qol_launch_params = lp;

    // TCP/IP and LAN host modes (5 and 7): show_game_ip_address is enabled.
    for (uint32_t mode : {5u, 7u}) {
        std::memset(lp, 0, sizeof(lp));
        std::memcpy(lp + 5, &mode, sizeof(mode));
        g_qol_automap = ol::cr::noname::AutomapSettings{false, true, false, true, true, true, true};
        std::memset(panel, 0x55, sizeof(panel));
        CR_CHECK(std::strcmp(fn_214(panel), "panel-text") == 0);
        CR_CHECK_EQ(panel[2], uint8_t{0});
        CR_CHECK_EQ(panel[4], uint8_t{1});
        CR_CHECK_EQ(panel[6], uint8_t{0});
        CR_CHECK_EQ(panel[8], uint8_t{1});
        CR_CHECK_EQ(panel[10], uint8_t{1});
    }

    // Other game modes (0, 1, 2, 8): show_game_ip_address is forced off.
    for (uint32_t mode : {0u, 1u, 2u, 8u}) {
        std::memset(lp, 0, sizeof(lp));
        std::memcpy(lp + 5, &mode, sizeof(mode));
        g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, true, false, true, true};
        std::memset(panel, 0x55, sizeof(panel));
        CR_CHECK(std::strcmp(fn_214(panel), "panel-text") == 0);
        CR_CHECK_EQ(panel[2], uint8_t{1});
        CR_CHECK_EQ(panel[4], uint8_t{0});
        CR_CHECK_EQ(panel[6], uint8_t{1});
        CR_CHECK_EQ(panel[8], uint8_t{0});
        CR_CHECK_EQ(panel[10], uint8_t{0});
    }

    // Unbound settings/fields leave panel untouched.
    ol::cr::Bindings bare = make_bindings();
    bare.set_fn("game.fn.mp_panel_build_text", reinterpret_cast<void(*)(void)>(&fake_qol_mp_panel_build_text));
    ol::cr::ExportTable bare_exports;
    ol_cr_register_noname(bare_exports.get(), bare.get());
    auto bare_214 = bare_exports.find_by_ordinal<const char*(void*)>(214);
    std::memset(panel, 0x77, sizeof(panel));
    CR_CHECK(std::strcmp(bare_214(panel), "panel-text") == 0);
    CR_CHECK_EQ(panel[2], uint8_t{0x77});
    CR_CHECK_EQ(panel[8], uint8_t{0x77});
}

static void test_214_automap_post_process() {
    std::fprintf(stderr, "214: MultiplayerPanelText post-processing (ROTW, game ID, current mod)\n");
    reset_state();

    auto make_post_bindings = [](bool bind_mod, bool bind_game_id, bool bind_string_ops) {
        ol::cr::Bindings b = make_bindings();
        b.set_fn("game.fn.mp_panel_build_text", reinterpret_cast<void(*)(void)>(&fake_qol_mp_panel_build_text_buf));
        b.set_fn("core.settings.automap", reinterpret_cast<void(*)(void)>(&fake_qol_automap));
        if (bind_string_ops) {
            b.set_field("game.field.mp_panel.info_text", static_cast<intptr_t>(offsetof(FakeMpPanel, info_text)));
            b.set_field("game.field.string.data", static_cast<intptr_t>(offsetof(FakeGameString, data)));
            b.set_field("game.field.string.size", static_cast<intptr_t>(offsetof(FakeGameString, size)));
            b.set_fn("game.fn.string_assign", reinterpret_cast<void(*)(void)>(&fake_qol_string_assign));
        }
        if (bind_mod) {
            b.set_fn("core.mod.name", reinterpret_cast<void(*)(void)>(&fake_qol_mod_name));
        }
        if (bind_game_id) {
            b.set_fn("core.session.game_id", reinterpret_cast<void(*)(void)>(&fake_qol_session_game_id));
        }
        return b;
    };

    ol::cr::Bindings b = make_post_bindings(true, true, true);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn_214 = exports.find_by_ordinal<const char*(void*)>(214);
    CR_CHECK(fn_214 != nullptr);

    FakeMpPanel panel{};
    g_qol_mp_null_data = false;

    // Exact-line "Garden" rewrites to "ROTW"; non-exact lines stay untouched.
    g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, true, false, false};
    g_qol_mod_name = "TestMod";
    g_qol_session_game_id = "4242";
    g_qol_mp_initial_text = "Rogue Encampment\nGarden\nNormal";
    g_qol_string_assign_calls = 0;
    const char* out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK(out == panel.info_text.data);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nROTW\nNormal"));

    g_qol_mp_initial_text = "Garden Path\nNormal";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 0);
    CR_CHECK_EQ(std::string(out), std::string("Garden Path\nNormal"));

    // show_game_id inserts right after "Game: " line when present, or appends when absent.
    g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, false, true, false};
    g_qol_session_game_id = "4242";
    g_qol_mp_initial_text = "Rogue Encampment\nGame: Room1\nNormal";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nGame: Room1\nID: 4242\nNormal"));

    g_qol_mp_initial_text = "Rogue Encampment\nNormal";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal\nID: 4242"));

    // Empty or null session game_id omits the ID line even when show_game_id is true.
    g_qol_session_game_id = "";
    g_qol_mp_initial_text = "Rogue Encampment\nNormal";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 0);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal"));

    g_qol_session_game_id = nullptr;
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 0);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal"));

    // show_current_mod appends active mod name, or "OpenLoader" when empty or null.
    g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, false, false, true};
    g_qol_mod_name = "TestMod";
    g_qol_mp_initial_text = "Rogue Encampment\nNormal";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal\nTestMod"));

    g_qol_mod_name = "";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal\nOpenLoader"));

    g_qol_mod_name = nullptr;
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Rogue Encampment\nNormal\nOpenLoader"));

    // Combined: Garden rewrite, trailing newline trim, show_game_id, and show_current_mod.
    g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, true, true, true};
    g_qol_mod_name = "TestMod";
    g_qol_session_game_id = "7777";
    g_qol_mp_initial_text = "Game: Alpha\nGarden\nHell\n";
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("Game: Alpha\nID: 7777\nROTW\nHell\nTestMod"));

    // Empty initial info_text (both empty string and null data pointer).
    g_qol_mp_initial_text.clear();
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("ID: 7777\nTestMod"));

    g_qol_mp_null_data = true;
    g_qol_string_assign_calls = 0;
    out = fn_214(&panel);
    g_qol_mp_null_data = false;
    CR_CHECK_EQ(g_qol_string_assign_calls, 1);
    CR_CHECK_EQ(std::string(out), std::string("ID: 7777\nTestMod"));

    // Unbound core.mod.name falls back to "OpenLoader"; unbound core.session.game_id omits ID.
    {
        ol::cr::Bindings b_unb = make_post_bindings(false, false, true);
        ol::cr::ExportTable exp_unb;
        ol_cr_register_noname(exp_unb.get(), b_unb.get());
        auto fn_unb = exp_unb.find_by_ordinal<const char*(void*)>(214);
        g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, false, true, true};
        g_qol_mp_initial_text = "Game: Beta\nNormal";
        g_qol_string_assign_calls = 0;
        out = fn_unb(&panel);
        CR_CHECK_EQ(g_qol_string_assign_calls, 1);
        CR_CHECK_EQ(std::string(out), std::string("Game: Beta\nNormal\nOpenLoader"));
    }

    // Unbound info_text/string_assign skips post-processing and returns raw builder text.
    {
        ol::cr::Bindings b_nostr = make_post_bindings(true, true, false);
        ol::cr::ExportTable exp_nostr;
        ol_cr_register_noname(exp_nostr.get(), b_nostr.get());
        auto fn_nostr = exp_nostr.find_by_ordinal<const char*(void*)>(214);
        g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, true, true, true};
        g_qol_mp_initial_text = "Garden";
        g_qol_string_assign_calls = 0;
        out = fn_nostr(&panel);
        CR_CHECK_EQ(g_qol_string_assign_calls, 0);
        CR_CHECK_EQ(std::string(out), std::string("Garden"));
    }

    // Localized string-table entries are used for game ID label, vanilla mod label, and game-name prefix.
    {
        struct StringStoreResetGuard {
            ~StringStoreResetGuard() {
                (void)ol_cr_set_plugin_string_sources(nullptr, 0);
                auto& st = ol::cr::tables::get_store(0);
                std::lock_guard<std::mutex> lk(st.mtx);
                st.by_key.clear();
                st.native_by_key.clear();
                st.id_to_key.clear();
                st.id_text_cache.clear();
                st.pool_cursor = 1;
                st.loaded = false;
            }
        } reset_guard;

        {
            auto& st = ol::cr::tables::get_store(0);
            std::lock_guard<std::mutex> lk(st.mtx);
            st.native_by_key["d2r:automapgame"] = {"Game: ", 1, true, true};
        }
        static constexpr char kLocJson[] =
            "["
            "{\"Key\":\"d2rloader:D2RLoaderAutomapGameId\",\"enUS\":\"Partie ID\"},"
            "{\"Key\":\"d2rloader:D2RLoaderAutomapVanilla\",\"enUS\":\"Mode Base\"},"
            "{\"Key\":\"d2r:automapgame\",\"enUS\":\"Partie : \"}"
            "]";
        const ol_plugin_string_source src[] = {{
            "testloc",
            "data/local/lng/strings/testloc/automap.json",
            kLocJson,
            sizeof(kLocJson) - 1,
        }};
        CR_CHECK_EQ(ol_cr_set_plugin_string_sources(src, 1), 1);

        ol::cr::ExportTable exp_loc;
        ol_cr_register_noname(exp_loc.get(), b.get());
        auto fn_loc = exp_loc.find_by_ordinal<const char*(void*)>(214);
        CR_CHECK(fn_loc != nullptr);

        g_qol_automap = ol::cr::noname::AutomapSettings{true, false, true, false, true, true, true};
        g_qol_session_game_id = "8888";
        g_qol_mod_name = "";
        g_qol_mp_initial_text = "Camp des Rogues\nPartie : Salon1\nGarden\nEnfer";
        g_qol_string_assign_calls = 0;
        out = fn_loc(&panel);
        CR_CHECK_EQ(g_qol_string_assign_calls, 1);
        CR_CHECK(out == panel.info_text.data);
        CR_CHECK_EQ(std::string(out),
                    std::string("Camp des Rogues\nPartie : Salon1\nPartie ID: 8888\nROTW\nEnfer\nMode Base"));

        // Non-matching English prefix appends the localized game ID instead of inserting after it.
        g_qol_mp_initial_text = "Camp des Rogues\nGame: Salon1\nEnfer";
        g_qol_string_assign_calls = 0;
        out = fn_loc(&panel);
        CR_CHECK_EQ(g_qol_string_assign_calls, 1);
        CR_CHECK_EQ(std::string(out),
                    std::string("Camp des Rogues\nGame: Salon1\nEnfer\nPartie ID: 8888\nMode Base"));
    }
    CR_CHECK(ol::cr::tables::text_lookup("d2r", "d2rloader:D2RLoaderAutomapGameId", true) == nullptr);
    CR_CHECK(ol::cr::tables::text_lookup("d2r", "d2rloader:D2RLoaderAutomapVanilla", true) == nullptr);
    CR_CHECK(ol::cr::tables::text_lookup("d2r", "d2r:automapgame", true) == nullptr);
}

namespace {

struct TestControllerRouteWire {
    uint32_t structSize;
    uint32_t placement;
    uint32_t flags;
    uint32_t reserved;
    const char* panelName;
    const char* labelKey;
    uint8_t dirty;
    uint8_t applied;
    uint8_t active;
    uint8_t reserved2[5];
};

using TestControllerRouteVisitorFn = void (*)(const TestControllerRouteWire*, void*);

constexpr intptr_t kCrStringInlineCap = 15;
constexpr intptr_t kCrAllocFreeSlot = 4;
constexpr int32_t kCrPanelChar = 10;
constexpr int32_t kCrPanelInventory = 11;
constexpr int32_t kCrPanelSkills = 12;
constexpr int32_t kCrPanelQuest = 13;
constexpr int32_t kCrPanelParty = 14;
constexpr int32_t kCrPanelMerc = 15;
constexpr int32_t kCrActionAccept = 0;
constexpr int32_t kCrActionCancel = 1;
constexpr int32_t kCrActionPrevTab = 19;
constexpr int32_t kCrActionNextTab = 20;
constexpr int32_t kCrActionToggleMenu = 21;

struct CrFakeGameString {
    char* data;
    uint64_t size;
    uint64_t capacity;
    char inline_buffer[kCrStringInlineCap + 1];
};

struct CrFakeTabBar {
    uint8_t visible;
    int32_t hovered_tab_index;
    int32_t tab_count;
    uint8_t tab_enabled[8];
};

struct CrFakeOverlay {
    uint8_t visible;
    uint32_t single_bg_frame;
    uint32_t dual_bg_frame;
    void* switcher_tabs;
};

struct CrFakeSwitcher {
    uint8_t visible;
    int32_t panels[8];
    int32_t panel_count;
    int32_t active_index;
};

struct CrFakeCustomPanel {
    uint8_t visible;
};
static_assert(offsetof(CrFakeSwitcher, visible) == offsetof(CrFakeCustomPanel, visible));

struct CrFakeFocusManager {
    uint8_t text_input_active;
};

struct CrFakeInputEvent {
    int32_t action;
    uint8_t is_repeat;
};

struct CrFakeUiMessage {
    char target[64];
    char command[64];
    void* text_payload;
};

struct CrAddedTab {
    bool is_custom = false;
    int32_t panel_id = -1;
    std::string panel_name;
    std::string label;
    bool opt_was_empty = false;
};

struct CrFixture {
    int root_sentinel = 1;
    void* root_ui = &root_sentinel;
    CrFakeTabBar tab_bar{};
    CrFakeOverlay overlay{};
    CrFakeSwitcher switcher{};
    CrFakeSwitcher alt_switcher{};
    CrFakeCustomPanel custom_panel{};
    CrFakeFocusManager focus_mgr{};

    bool has_route = false;
    uint32_t route_placement = 1u;
    uint32_t route_flags = 1u;
    std::string route_panel_name = "CustomPagePanel";
    std::string route_label_key = "test:CustomTabLabel";
    uint8_t route_dirty = 0u;
    uint8_t route_applied = 0u;
    uint8_t route_active = 1u;

    uint8_t set_route_active_return = 1u;
    bool modal_blocked = false;
    bool tab_bar_hovered = false;
    bool lookup_returns_value = true;
    std::string lookup_value = "Custom Tab";

    int visit_calls = 0;
    std::vector<uint8_t> visit_clear_dirty_args;
    std::vector<uint8_t> set_route_active_args;
    std::vector<CrAddedTab> tabs;
    int clear_tabs_calls = 0;
    int show_active_tab_bar_calls = 0;
    std::vector<uint32_t> refresh_frames;
    std::vector<void*> focus_calls;
    std::vector<void*> unfocus_calls;
    std::vector<std::pair<int32_t, bool>> select_tab_calls;
    std::vector<std::pair<int32_t, bool>> highlight_tab_calls;
    std::vector<std::pair<int32_t, bool>> set_active_index_calls;
    std::vector<std::pair<int32_t, bool>> open_panel_calls;
    std::vector<std::pair<int32_t, bool>> close_panel_calls;
    int consume_message_calls = 0;
    int fn_187_calls = 0;
    int fn_188_calls = 0;
    int fn_189_calls = 0;
    int fn_190_calls = 0;
    int fn_1068_calls = 0;
    int heap_allocs = 0;
    int heap_frees = 0;
    std::vector<std::string> log_levels;
    std::vector<std::string> log_messages;

    // Populated by fn_188 before RebuildSwitcherTabs snapshots stock_enabled.
    uint8_t stock_enabled_on_show[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    bool set_active_index_triggers_1068 = false;
    void (*hook_1068)(void*) = nullptr;
    bool use_alt_switcher = false;
};

CrFixture* g_cr = nullptr;

void cr_fake_alloc_free(void* /*allocator*/, void* ptr) {
    if (g_cr) ++g_cr->heap_frees;
    delete[] static_cast<char*>(ptr);
}

void* g_cr_alloc_vtable[kCrAllocFreeSlot + 1] = {};
void** g_cr_allocator = g_cr_alloc_vtable;

void* cr_fake_default_allocator() {
    g_cr_alloc_vtable[kCrAllocFreeSlot] = reinterpret_cast<void*>(&cr_fake_alloc_free);
    return &g_cr_allocator;
}

void cr_fake_string_assign(void* str, const char* data, size_t len) {
    auto* s = static_cast<CrFakeGameString*>(str);
    constexpr uint64_t kNotOwned = uint64_t{1} << 63;
    if (len > static_cast<size_t>(kCrStringInlineCap)) {
        char* heap = new char[len + 1];
        if (len > 0) std::memcpy(heap, data, len);
        heap[len] = '\0';
        s->data = heap;
        s->size = len;
        s->capacity = len;
        if (g_cr) ++g_cr->heap_allocs;
    } else {
        if (len > 0) std::memcpy(s->inline_buffer, data, len);
        s->inline_buffer[len] = '\0';
        s->data = s->inline_buffer;
        s->size = len;
        s->capacity = static_cast<uint64_t>(kCrStringInlineCap) | kNotOwned;
    }
}

const char* cr_fake_string_lookup(const char* /*ns*/, const char* /*key*/, bool /*platform*/) {
    if (!g_cr || !g_cr->lookup_returns_value) return nullptr;
    return g_cr->lookup_value.c_str();
}

uint8_t cr_fake_visit_routes(uint8_t clear_dirty, TestControllerRouteVisitorFn visitor, void* ud) {
    if (!g_cr) return 0u;
    ++g_cr->visit_calls;
    g_cr->visit_clear_dirty_args.push_back(clear_dirty);
    if (!g_cr->has_route) {
        if (clear_dirty != 0u) g_cr->route_dirty = 0u;
        return 0u;
    }
    TestControllerRouteWire wire{};
    wire.structSize = sizeof(TestControllerRouteWire);
    wire.placement = g_cr->route_placement;
    wire.flags = g_cr->route_flags;
    wire.panelName = g_cr->route_panel_name.c_str();
    wire.labelKey = g_cr->route_label_key.c_str();
    wire.dirty = g_cr->route_dirty;
    wire.applied = g_cr->route_applied;
    wire.active = g_cr->route_active;
    if (visitor) visitor(&wire, ud);
    if (clear_dirty != 0u) g_cr->route_dirty = 0u;
    return 1u;
}

uint8_t cr_fake_set_route_active(uint8_t active) {
    if (!g_cr) return 0u;
    g_cr->set_route_active_args.push_back(active);
    if (active != 0u) {
        if (g_cr->set_route_active_return == 0u) return 0u;
        g_cr->custom_panel.visible = 1u;
        return 1u;
    }
    g_cr->custom_panel.visible = 0u;
    return 1u;
}

void* cr_fake_ui_find_panel(void* root, const char* name) {
    if (!g_cr || !root || !name) return nullptr;
    if (std::strcmp(name, "ControllerOverlay") == 0) return &g_cr->overlay;
    if (std::strcmp(name, "UISwitcher") == 0) {
        return g_cr->use_alt_switcher ? &g_cr->alt_switcher : &g_cr->switcher;
    }
    if (std::strcmp(name, g_cr->route_panel_name.c_str()) == 0) return &g_cr->custom_panel;
    return nullptr;
}

void cr_fake_overlay_refresh(void* /*overlay*/, uint32_t frame) {
    if (g_cr) g_cr->refresh_frames.push_back(frame);
}

void cr_fake_panel_focus(void* panel) {
    if (g_cr) g_cr->focus_calls.push_back(panel);
}

void cr_fake_widget_unfocus(void* panel) {
    if (g_cr) g_cr->unfocus_calls.push_back(panel);
}

bool cr_fake_widget_is_hovered(void* widget) {
    return g_cr && widget == &g_cr->tab_bar && g_cr->tab_bar_hovered;
}

void cr_fake_tab_bar_select_tab(void* /*tab_bar*/, int32_t idx, bool play_sound) {
    if (g_cr) g_cr->select_tab_calls.emplace_back(idx, play_sound);
}

void cr_fake_tab_bar_set_highlight(void* /*tab_bar*/, int32_t idx, bool hl) {
    if (g_cr) g_cr->highlight_tab_calls.emplace_back(idx, hl);
}

void cr_fake_overlay_clear_tabs(void* /*overlay*/) {
    if (!g_cr) return;
    ++g_cr->clear_tabs_calls;
    g_cr->tabs.clear();
    std::memset(g_cr->tab_bar.tab_enabled, 0, sizeof(g_cr->tab_bar.tab_enabled));
}

void cr_fake_overlay_add_tab(void* /*overlay*/, int32_t panel_id) {
    if (!g_cr) return;
    CrAddedTab t{};
    t.is_custom = false;
    t.panel_id = panel_id;
    g_cr->tabs.push_back(std::move(t));
}

void cr_fake_overlay_add_custom_tab(void* /*overlay*/, const void* panel_name_str,
                                    const void* label_str, void* opt_panel_id) {
    if (!g_cr) return;
    const auto* pn = static_cast<const CrFakeGameString*>(panel_name_str);
    const auto* lb = static_cast<const CrFakeGameString*>(label_str);
    uint8_t opt_bytes[8] = {};
    if (opt_panel_id) std::memcpy(opt_bytes, opt_panel_id, sizeof(opt_bytes));
    bool all_zero = true;
    for (uint8_t b : opt_bytes) {
        if (b != 0u) all_zero = false;
    }
    CrAddedTab t{};
    t.is_custom = true;
    if (pn && pn->data) t.panel_name.assign(pn->data, static_cast<size_t>(pn->size));
    if (lb && lb->data) t.label.assign(lb->data, static_cast<size_t>(lb->size));
    t.opt_was_empty = all_zero;
    g_cr->tabs.push_back(std::move(t));
}

void cr_fake_overlay_set_tab_enabled(void* /*overlay*/, int32_t idx, bool enabled) {
    if (!g_cr || idx < 0 || idx >= 8) return;
    g_cr->tab_bar.tab_enabled[idx] = enabled ? 1u : 0u;
}

void cr_fake_overlay_show_active_tab_bar(void* /*overlay*/) {
    if (g_cr) ++g_cr->show_active_tab_bar_calls;
}

void cr_fake_uiswitcher_set_active_index(void* switcher, int32_t idx, bool forward) {
    if (!g_cr) return;
    g_cr->set_active_index_calls.emplace_back(idx, forward);
    static_cast<CrFakeSwitcher*>(switcher)->active_index = idx;
    if (g_cr->set_active_index_triggers_1068 && g_cr->hook_1068) {
        g_cr->hook_1068(&g_cr->overlay);
    }
}

bool cr_fake_panel_manager_open(int32_t panel_id, bool arg2) {
    if (g_cr) g_cr->open_panel_calls.emplace_back(panel_id, arg2);
    return true;
}

void cr_fake_panel_manager_close(int32_t panel_id, bool arg2) {
    if (g_cr) g_cr->close_panel_calls.emplace_back(panel_id, arg2);
}

void cr_fake_ui_consume_message() {
    if (g_cr) ++g_cr->consume_message_calls;
}

bool cr_fake_ui_modal_blocked() {
    return g_cr && g_cr->modal_blocked;
}

void* cr_fake_focus_manager_get() {
    return g_cr ? &g_cr->focus_mgr : nullptr;
}

void cr_fake_fn_187(void* /*panel*/, void* /*msg*/) {
    if (g_cr) ++g_cr->fn_187_calls;
}

void cr_fake_fn_188(void* panel) {
    if (!g_cr) return;
    ++g_cr->fn_188_calls;
    auto* sw = static_cast<CrFakeSwitcher*>(panel);
    g_cr->tabs.clear();
    for (int32_t i = 0; i < sw->panel_count && i < 8; ++i) {
        CrAddedTab t{};
        t.is_custom = false;
        t.panel_id = sw->panels[i];
        g_cr->tabs.push_back(std::move(t));
        g_cr->tab_bar.tab_enabled[i] = g_cr->stock_enabled_on_show[i];
    }
}

void cr_fake_fn_189(void* /*panel*/) {
    if (g_cr) ++g_cr->fn_189_calls;
}

void cr_fake_fn_190(void* /*panel*/, void* /*msg*/) {
    if (g_cr) ++g_cr->fn_190_calls;
}

void cr_fake_fn_1068(void* /*panel*/) {
    if (g_cr) ++g_cr->fn_1068_calls;
}

void cr_fake_log(const char* level, const char* msg) {
    if (!g_cr) return;
    g_cr->log_levels.emplace_back(level ? level : "");
    g_cr->log_messages.emplace_back(msg ? msg : "");
}

void init_cr_fixture(CrFixture& f) {
    f.root_ui = &f.root_sentinel;
    f.tab_bar = {};
    f.tab_bar.visible = 1u;
    f.tab_bar.hovered_tab_index = -1;
    f.tab_bar.tab_count = 8;
    for (uint8_t& en : f.tab_bar.tab_enabled) en = 1u;

    f.overlay = {};
    f.overlay.visible = 1u;
    f.overlay.single_bg_frame = 101u;
    f.overlay.dual_bg_frame = 202u;
    f.overlay.switcher_tabs = &f.tab_bar;

    f.switcher = {};
    f.switcher.visible = 1u;
    f.switcher.panels[0] = kCrPanelChar;
    f.switcher.panels[1] = kCrPanelInventory;
    f.switcher.panels[2] = kCrPanelSkills;
    f.switcher.panels[3] = kCrPanelQuest;
    f.switcher.panels[4] = kCrPanelParty;
    f.switcher.panels[5] = kCrPanelMerc;
    f.switcher.panel_count = 6;
    f.switcher.active_index = 1;

    f.alt_switcher = f.switcher;
    f.custom_panel = {};
    f.focus_mgr = {};
    f.has_route = true;
}

ol::cr::Bindings make_controller_route_bindings(CrFixture& f, const char* omit = nullptr) {
    ol::cr::Bindings b = make_bindings();
    auto keep = [&](const char* name) { return !omit || std::strcmp(omit, name) != 0; };
    auto bind_fn = [&](const char* name, auto* ptr) {
        if (keep(name)) b.set_fn(name, reinterpret_cast<void (*)(void)>(ptr));
    };
    auto bind_fld = [&](const char* name, size_t off) {
        if (keep(name)) b.set_field(name, static_cast<intptr_t>(off));
    };
    auto bind_cst = [&](const char* name, intptr_t val) {
        if (keep(name)) b.set_const(name, val);
    };

    bind_fn("core.fn.log", &cr_fake_log);
    bind_fn("game.fn.panel_187", &cr_fake_fn_187);
    bind_fn("game.fn.panel_188", &cr_fake_fn_188);
    bind_fn("game.fn.panel_189", &cr_fake_fn_189);
    bind_fn("game.fn.panel_190", &cr_fake_fn_190);
    bind_fn("game.fn.panel_1068", &cr_fake_fn_1068);

    bind_fn("svc.panel.visit_controller_routes", &cr_fake_visit_routes);
    bind_fn("svc.panel.set_controller_route_active", &cr_fake_set_route_active);
    if (keep("game.var.root_ui")) b.set_var("game.var.root_ui", &f.root_ui);
    bind_fn("game.fn.ui_find_panel", &cr_fake_ui_find_panel);
    bind_fn("game.fn.string_lookup_by_key", &cr_fake_string_lookup);
    bind_fn("game.fn.string_assign", &cr_fake_string_assign);
    bind_fn("game.fn.default_allocator", &cr_fake_default_allocator);
    bind_fn("game.fn.controller_overlay_refresh", &cr_fake_overlay_refresh);
    bind_fn("game.fn.panel_focus", &cr_fake_panel_focus);
    bind_fn("game.fn.tab_bar_select_tab", &cr_fake_tab_bar_select_tab);
    bind_fn("game.fn.controller_overlay_clear_tabs", &cr_fake_overlay_clear_tabs);
    bind_fn("game.fn.controller_overlay_add_tab", &cr_fake_overlay_add_tab);
    bind_fn("game.fn.controller_overlay_add_custom_tab", &cr_fake_overlay_add_custom_tab);
    bind_fn("game.fn.controller_overlay_set_tab_enabled", &cr_fake_overlay_set_tab_enabled);
    bind_fn("game.fn.controller_overlay_show_active_tab_bar", &cr_fake_overlay_show_active_tab_bar);
    bind_fn("game.fn.uiswitcher_set_active_index", &cr_fake_uiswitcher_set_active_index);
    bind_fn("game.fn.widget_unfocus", &cr_fake_widget_unfocus);
    bind_fn("game.fn.widget_is_hovered", &cr_fake_widget_is_hovered);
    bind_fn("game.fn.tab_bar_set_highlight", &cr_fake_tab_bar_set_highlight);
    bind_fn("game.fn.panel_manager_open_panel", &cr_fake_panel_manager_open);
    bind_fn("game.fn.panel_manager_close_panel", &cr_fake_panel_manager_close);
    bind_fn("game.fn.ui_consume_message", &cr_fake_ui_consume_message);
    bind_fn("game.fn.ui_modal_blocked", &cr_fake_ui_modal_blocked);
    bind_fn("game.fn.focus_manager_get", &cr_fake_focus_manager_get);

    bind_fld("game.field.controller_overlay.refresh_arg", offsetof(CrFakeOverlay, single_bg_frame));
    bind_fld("game.field.controller_overlay.dual_bg_frame", offsetof(CrFakeOverlay, dual_bg_frame));
    bind_fld("game.field.controller_overlay.switcher_tabs", offsetof(CrFakeOverlay, switcher_tabs));
    bind_fld("game.field.widget.visible", offsetof(CrFakeSwitcher, visible));
    bind_fld("game.field.ui_message.target", offsetof(CrFakeUiMessage, target));
    bind_fld("game.field.ui_message.command", offsetof(CrFakeUiMessage, command));
    bind_fld("game.field.ui_message.text", offsetof(CrFakeUiMessage, text_payload));
    bind_fld("game.field.string.data", offsetof(CrFakeGameString, data));
    bind_fld("game.field.string.size", offsetof(CrFakeGameString, size));
    bind_fld("game.field.string.capacity", offsetof(CrFakeGameString, capacity));
    bind_fld("game.field.string.inline_buffer", offsetof(CrFakeGameString, inline_buffer));
    bind_fld("game.field.uiswitcher.panels", offsetof(CrFakeSwitcher, panels));
    bind_fld("game.field.uiswitcher.panel_count", offsetof(CrFakeSwitcher, panel_count));
    bind_fld("game.field.uiswitcher.active_index", offsetof(CrFakeSwitcher, active_index));
    bind_fld("game.field.tab_bar.hovered_tab_index", offsetof(CrFakeTabBar, hovered_tab_index));
    bind_fld("game.field.tab_bar.tab_count", offsetof(CrFakeTabBar, tab_count));
    bind_fld("game.field.tab_bar.tab_enabled", offsetof(CrFakeTabBar, tab_enabled));
    bind_fld("game.field.focus_manager.text_input_active", offsetof(CrFakeFocusManager, text_input_active));
    bind_fld("game.field.input_event.action", offsetof(CrFakeInputEvent, action));
    bind_fld("game.field.input_event.is_repeat", offsetof(CrFakeInputEvent, is_repeat));

    bind_cst("game.const.string_inline_capacity", kCrStringInlineCap);
    bind_cst("game.const.allocator_free_slot", kCrAllocFreeSlot);
    bind_cst("game.const.ui_panel_inventory", kCrPanelInventory);
    bind_cst("game.const.ctrl_action_accept", kCrActionAccept);
    bind_cst("game.const.ctrl_action_cancel", kCrActionCancel);
    bind_cst("game.const.ctrl_action_prev_tab", kCrActionPrevTab);
    bind_cst("game.const.ctrl_action_next_tab", kCrActionNextTab);
    bind_cst("game.const.ctrl_action_toggle_menu", kCrActionToggleMenu);
    return b;
}

CrFakeUiMessage make_cr_msg(const char* target, const char* command, void* payload = nullptr) {
    CrFakeUiMessage m{};
    std::strncpy(m.target, target, sizeof(m.target) - 1);
    std::strncpy(m.command, command, sizeof(m.command) - 1);
    m.text_payload = payload;
    return m;
}

} // namespace

static void test_105_controller_overlay_tab_count() {
    std::fprintf(stderr, "105: ControllerOverlay UISwitcherTabs tabCount patch\n");
    using Fn105 = bool(intptr_t, intptr_t, intptr_t, intptr_t);
    CrFixture f{};
    init_cr_fixture(f);
    g_cr = &f;

    ol::cr::Bindings b;
    b.set_fn("game.slot.build_layout", reinterpret_cast<void (*)(void)>(&fake_slot_build_layout));
    b.set_fn("svc.panel.visit_controller_routes", reinterpret_cast<void (*)(void)>(&cr_fake_visit_routes));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn105 = exports.find_by_ordinal<Fn105>(105);
    CR_CHECK(fn105 != nullptr);

    const std::string layout_six =
        "\xEF\xBB\xBF{\n"
        "  // relaxed JSON with sibling TabBarWidget\n"
        "  \"type\": \"ControllerOverlayPanel\",\n"
        "  \"children\": [\n"
        "    { \"type\": \"TabBarWidget\", \"name\": \"OtherTabs\", \"fields\": { \"tabCount\": 4 } },\n"
        "    { \"type\": \"Widget\", \"name\": \"Container\", \"children\": [\n"
        "      { \"fields\": { \"tabCount\": 6, }, \"name\": \"UISwitcherTabs\", \"type\": \"TabBarWidget\" },\n"
        "    ] }\n"
        "  ]\n"
        "}";

    // Staged route (active == 0) still bumps tabCount 6 -> 8 without clearing dirty.
    reset_105_fakes();
    f.has_route = true;
    f.route_active = 0u;
    f.route_dirty = 1u;
    f.visit_clear_dirty_args.clear();
    const char* path_hd = "Global\\UI\\Layouts\\Controller\\ControllerOverlayHD.json";
    CR_CHECK(fn105(1, reinterpret_cast<intptr_t>(layout_six.data()),
                   static_cast<intptr_t>(layout_six.size()), reinterpret_cast<intptr_t>(path_hd)));
    CR_CHECK_EQ(g_build_layout_calls, 1);
    CR_CHECK(g_build_layout_bytes.find("\"OtherTabs\", \"fields\": { \"tabCount\": 4 }") != std::string::npos);
    CR_CHECK(g_build_layout_bytes.find("\"fields\": { \"tabCount\": 8, }") != std::string::npos);
    CR_CHECK_EQ(f.route_dirty, uint8_t{1});
    CR_CHECK_EQ(f.visit_clear_dirty_args.size(), size_t{1});
    CR_CHECK_EQ(f.visit_clear_dirty_args[0], uint8_t{0});

    // Active route patches controlleroverlaylayouthd.json too.
    reset_105_fakes();
    f.route_active = 1u;
    const char* path_layout = "data/global/ui/layouts/controller/controlleroverlaylayouthd.json";
    CR_CHECK(fn105(2, reinterpret_cast<intptr_t>(layout_six.data()),
                   static_cast<intptr_t>(layout_six.size()), reinterpret_cast<intptr_t>(path_layout)));
    CR_CHECK(g_build_layout_bytes.find("\"fields\": { \"tabCount\": 8, }") != std::string::npos);

    // Already 8: untouched.
    reset_105_fakes();
    const std::string layout_eight =
        "{\"children\":[{\"name\":\"UISwitcherTabs\",\"fields\":{\"tabCount\":8}}]}";
    CR_CHECK(fn105(3, reinterpret_cast<intptr_t>(layout_eight.data()),
                   static_cast<intptr_t>(layout_eight.size()), reinterpret_cast<intptr_t>(path_hd)));
    CR_CHECK_EQ(g_build_layout_bytes, layout_eight);

    // No route registered: untouched.
    reset_105_fakes();
    f.has_route = false;
    CR_CHECK(fn105(4, reinterpret_cast<intptr_t>(layout_six.data()),
                   static_cast<intptr_t>(layout_six.size()), reinterpret_cast<intptr_t>(path_hd)));
    CR_CHECK_EQ(g_build_layout_bytes, layout_six);

    // Non-overlay path: untouched even with route registered.
    reset_105_fakes();
    f.has_route = true;
    const char* other_path = "data/global/ui/layouts/controller/otherpanelhd.json";
    CR_CHECK(fn105(5, reinterpret_cast<intptr_t>(layout_six.data()),
                   static_cast<intptr_t>(layout_six.size()), reinterpret_cast<intptr_t>(other_path)));
    CR_CHECK_EQ(g_build_layout_bytes, layout_six);

    // NONAME_103 serving plugin-overridden ControllerOverlayHD.json routes through 105 and bumps tabCount.
    {
        using Fn103 = bool(intptr_t, intptr_t, intptr_t, intptr_t);
        reset_105_fakes();
        g_fake_resources.push_back({"data/global/ui/layouts/controller/controlleroverlayhd.json", layout_six});
        ol::cr::Bindings b103;
        b103.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void (*)(void)>(&fake_read_plugin_resource));
        b103.set_fn("game.slot.build_layout", reinterpret_cast<void (*)(void)>(&fake_slot_build_layout));
        b103.set_fn("svc.panel.visit_controller_routes", reinterpret_cast<void (*)(void)>(&cr_fake_visit_routes));
        ol::cr::ExportTable exp103;
        ol_cr_register_noname(exp103.get(), b103.get());
        auto fn103 = exp103.find_by_ordinal<Fn103>(103);
        CR_CHECK(fn103 != nullptr);
        const char* raw_override = "Global\\UI\\Layouts\\Controller\\ControllerOverlayHD.json";
        CR_CHECK(fn103(6, reinterpret_cast<intptr_t>(&raw_override), 0, 0));
        CR_CHECK(g_build_layout_bytes.find("\"fields\": { \"tabCount\": 8, }") != std::string::npos);
    }
    g_cr = nullptr;
}

namespace {

struct MiniJsonNode {
    enum Kind { kNull, kBool, kNumber, kString, kArray, kObject } kind = kNull;
    std::string str;
    std::vector<MiniJsonNode> arr;
    std::vector<std::pair<std::string, MiniJsonNode>> obj;

    const MiniJsonNode* get(std::string_view key) const {
        if (kind != kObject) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

struct MiniJsonParser {
    std::string_view s;
    bool relaxed = false;
    size_t pos = 0;

    void skip_ws() {
        while (pos < s.size()) {
            const char c = s[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos;
                continue;
            }
            if (relaxed && pos + 1 < s.size() && c == '/' && s[pos + 1] == '/') {
                pos += 2;
                while (pos < s.size() && s[pos] != '\n') ++pos;
                continue;
            }
            if (relaxed && pos + 1 < s.size() && c == '/' && s[pos + 1] == '*') {
                pos += 2;
                const size_t end = s.find("*/", pos);
                pos = (end == std::string_view::npos) ? s.size() : end + 2;
                continue;
            }
            break;
        }
    }

    bool parse_string(std::string& out) {
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            const char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= s.size()) return false;
                out.push_back(s[pos++]);
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_value(MiniJsonNode& out) {
        skip_ws();
        if (pos >= s.size()) return false;
        const char c = s[pos];
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') {
            out.kind = MiniJsonNode::kString;
            return parse_string(out.str);
        }
        if (s.compare(pos, 4, "true") == 0) {
            pos += 4;
            out.kind = MiniJsonNode::kBool;
            out.str = "true";
            return true;
        }
        if (s.compare(pos, 5, "false") == 0) {
            pos += 5;
            out.kind = MiniJsonNode::kBool;
            out.str = "false";
            return true;
        }
        if (s.compare(pos, 4, "null") == 0) {
            pos += 4;
            out.kind = MiniJsonNode::kNull;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t start = pos;
            if (s[pos] == '-') ++pos;
            if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
            if (pos < s.size() && s[pos] == '.') {
                ++pos;
                if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
                while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
            }
            out.kind = MiniJsonNode::kNumber;
            out.str = std::string(s.substr(start, pos - start));
            return true;
        }
        return false;
    }

    bool parse_array(MiniJsonNode& out) {
        out.kind = MiniJsonNode::kArray;
        out.arr.clear();
        ++pos;
        skip_ws();
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return true;
        }
        while (pos < s.size()) {
            MiniJsonNode elem;
            if (!parse_value(elem)) return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (pos < s.size() && s[pos] == ',') {
                ++pos;
                skip_ws();
                if (relaxed && pos < s.size() && s[pos] == ']') {
                    ++pos;
                    return true;
                }
                continue;
            }
            if (pos < s.size() && s[pos] == ']') {
                ++pos;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parse_object(MiniJsonNode& out) {
        out.kind = MiniJsonNode::kObject;
        out.obj.clear();
        ++pos;
        skip_ws();
        if (pos < s.size() && s[pos] == '}') {
            ++pos;
            return true;
        }
        while (pos < s.size()) {
            std::string key;
            if (!parse_string(key)) return false;
            for (const auto& kv : out.obj) {
                if (kv.first == key) return false;
            }
            skip_ws();
            if (pos >= s.size() || s[pos] != ':') return false;
            ++pos;
            MiniJsonNode val;
            if (!parse_value(val)) return false;
            out.obj.emplace_back(std::move(key), std::move(val));
            skip_ws();
            if (pos < s.size() && s[pos] == ',') {
                ++pos;
                skip_ws();
                if (relaxed && pos < s.size() && s[pos] == '}') {
                    ++pos;
                    return true;
                }
                continue;
            }
            if (pos < s.size() && s[pos] == '}') {
                ++pos;
                return true;
            }
            return false;
        }
        return false;
    }
};

bool parse_mini_json(std::string_view src, bool relaxed, MiniJsonNode& out) {
    size_t start = 0;
    if (relaxed && src.size() >= 3 &&
        static_cast<unsigned char>(src[0]) == 0xEF &&
        static_cast<unsigned char>(src[1]) == 0xBB &&
        static_cast<unsigned char>(src[2]) == 0xBF) {
        start = 3;
    }
    MiniJsonParser p{src, relaxed, start};
    if (!p.parse_value(out)) return false;
    p.skip_ws();
    return p.pos == src.size();
}

const MiniJsonNode* find_child_by_name(const MiniJsonNode& arr, std::string_view name) {
    if (arr.kind != MiniJsonNode::kArray) return nullptr;
    for (const auto& elem : arr.arr) {
        const MiniJsonNode* n = elem.get("name");
        if (n && n->kind == MiniJsonNode::kString && n->str == name) return &elem;
    }
    return nullptr;
}

} // namespace

static void test_105_controller_main_menu_settings_button() {
    std::fprintf(stderr, "105: Controller MainMenuPanelHD OnlinePlaySettingsButton re-parenting\n");
    using Fn103 = bool(intptr_t, intptr_t, intptr_t, intptr_t);
    using Fn105 = bool(intptr_t, intptr_t, intptr_t, intptr_t);

    // Only game.slot.build_layout bound (no svc.panel.* or plugin resource bindings).
    ol::cr::Bindings b;
    b.set_fn("game.slot.build_layout", reinterpret_cast<void (*)(void)>(&fake_slot_build_layout));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn105 = exports.find_by_ordinal<Fn105>(105);
    CR_CHECK(fn105 != nullptr);
    if (!fn105) return;

    const char* win_path = "Global\\UI\\Layouts\\Controller\\MainMenuPanelHD.json";
    const char* norm_path = "data/global/ui/layouts/controller/mainmenupanelhd.json";

    // OnlinePlaySettingsButton before QuickPlayButton with BOM, comments, and trailing commas.
    {
        const std::string layout_before =
            "\xEF\xBB\xBF{\n"
            "  // controller main menu override\n"
            "  \"type\": \"MainMenuPanel\",\n"
            "  \"basedOn\": \"MainMenuPanelHD.json\",\n"
            "  \"children\": [\n"
            "    { \"type\": \"Widget\", \"name\": \"TopBanner\" },\n"
            "    // misplaced sibling override\n"
            "    {\n"
            "      \"type\": \"ButtonWidget\",\n"
            "      \"fields\": {\n"
            "        \"focusIndicatorFilename\": \"Controller/Hover\",\n"
            "        \"focusIndicatorOffset\": { \"x\": -12, \"y\": 4 },\n"
            "        \"navigation\": { \"left\": { \"name\": \"QuickPlayButton\" } },\n"
            "        \"customOption\": true,\n"
            "      },\n"
            "      \"name\": \"OnlinePlaySettingsButton\",\n"
            "    }, // trailing comment\n"
            "    {\n"
            "      \"type\": \"ButtonWidget\",\n"
            "      \"name\": \"QuickPlayButton\",\n"
            "      \"fields\": { \"rect\": { \"x\": 10, \"y\": 20 }, },\n"
            "    },\n"
            "  ]\n"
            "}";

        reset_105_fakes();
        CR_CHECK(fn105(1, reinterpret_cast<intptr_t>(layout_before.data()),
                       static_cast<intptr_t>(layout_before.size()), reinterpret_cast<intptr_t>(win_path)));
        CR_CHECK_EQ(g_build_layout_calls, 1);
        CR_CHECK(g_build_layout_bytes.find(",,") == std::string::npos);

        MiniJsonNode root;
        CR_CHECK(parse_mini_json(g_build_layout_bytes, true, root));
        const MiniJsonNode* children = root.get("children");
        CR_CHECK(children != nullptr && children->kind == MiniJsonNode::kArray);
        CR_CHECK_EQ(children->arr.size(), size_t{2});
        CR_CHECK(find_child_by_name(*children, "TopBanner") != nullptr);
        CR_CHECK(find_child_by_name(*children, "OnlinePlaySettingsButton") == nullptr);

        const MiniJsonNode* quick = find_child_by_name(*children, "QuickPlayButton");
        CR_CHECK(quick != nullptr);
        const MiniJsonNode* quick_children = quick ? quick->get("children") : nullptr;
        CR_CHECK(quick_children != nullptr && quick_children->kind == MiniJsonNode::kArray);
        CR_CHECK_EQ(quick_children->arr.size(), size_t{1});

        const MiniJsonNode* settings = find_child_by_name(*quick_children, "OnlinePlaySettingsButton");
        CR_CHECK(settings != nullptr);
        const MiniJsonNode* fields = settings ? settings->get("fields") : nullptr;
        CR_CHECK(fields != nullptr);
        const MiniJsonNode* hover = fields ? fields->get("focusIndicatorFilename") : nullptr;
        CR_CHECK(hover != nullptr && hover->str == "Controller/Hover");
        const MiniJsonNode* offset = fields ? fields->get("focusIndicatorOffset") : nullptr;
        CR_CHECK(offset != nullptr && offset->get("x") != nullptr && offset->get("x")->str == "-12");
        const MiniJsonNode* nav = fields ? fields->get("navigation") : nullptr;
        CR_CHECK(nav != nullptr && nav->get("left") != nullptr);
        const MiniJsonNode* custom = fields ? fields->get("customOption") : nullptr;
        CR_CHECK(custom != nullptr && custom->str == "true");

        // Second pass on already-patched output is a no-op (idempotent).
        const std::string once_patched = g_build_layout_bytes;
        reset_105_fakes();
        CR_CHECK(fn105(2, reinterpret_cast<intptr_t>(once_patched.data()),
                       static_cast<intptr_t>(once_patched.size()), reinterpret_cast<intptr_t>(win_path)));
        CR_CHECK_EQ(g_build_layout_bytes, once_patched);
    }

    // OnlinePlaySettingsButton after QuickPlayButton as last element (strict JSON, no trailing comma).
    {
        const std::string layout_after_last =
            "{\"type\":\"MainMenuPanel\",\"basedOn\":\"MainMenuPanelHD.json\",\"children\":["
            "{\"type\":\"ButtonWidget\",\"name\":\"QuickPlayButton\",\"fields\":{\"rect\":{\"x\":0,\"y\":0}}},"
            "{\"type\":\"ButtonWidget\",\"name\":\"OnlinePlaySettingsButton\",\"fields\":"
            "{\"focusIndicatorFilename\":\"Controller/Hover\",\"focusIndicatorOffset\":{\"x\":5,\"y\":-3},"
            "\"navigation\":{\"left\":{\"name\":\"QuickPlayButton\"}}}}"
            "]}";

        reset_105_fakes();
        CR_CHECK(fn105(3, reinterpret_cast<intptr_t>(layout_after_last.data()),
                       static_cast<intptr_t>(layout_after_last.size()), reinterpret_cast<intptr_t>(norm_path)));

        MiniJsonNode root;
        CR_CHECK(parse_mini_json(g_build_layout_bytes, false, root));
        const MiniJsonNode* children = root.get("children");
        CR_CHECK(children != nullptr && children->arr.size() == size_t{1});
        CR_CHECK(find_child_by_name(*children, "OnlinePlaySettingsButton") == nullptr);
        const MiniJsonNode* quick = find_child_by_name(*children, "QuickPlayButton");
        CR_CHECK(quick != nullptr);
        const MiniJsonNode* quick_children = quick ? quick->get("children") : nullptr;
        CR_CHECK(quick_children != nullptr && quick_children->arr.size() == size_t{1});
        CR_CHECK(find_child_by_name(*quick_children, "OnlinePlaySettingsButton") != nullptr);

        const std::string once_patched = g_build_layout_bytes;
        reset_105_fakes();
        CR_CHECK(fn105(4, reinterpret_cast<intptr_t>(once_patched.data()),
                       static_cast<intptr_t>(once_patched.size()), reinterpret_cast<intptr_t>(norm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, once_patched);
    }

    // OnlinePlaySettingsButton after QuickPlayButton as last element with trailing comma and comments.
    {
        const std::string layout_after_trailing =
            "{\n"
            "  \"children\": [\n"
            "    { \"name\": \"QuickPlayButton\", \"fields\": { \"x\": 1 } }, // keep\n"
            "    { \"name\": \"Sibling\", \"fields\": {} },\n"
            "    { \"name\": \"OnlinePlaySettingsButton\", \"fields\": { \"focusIndicatorFilename\": \"F\" } }, // end\n"
            "  ]\n"
            "}";

        reset_105_fakes();
        CR_CHECK(fn105(5, reinterpret_cast<intptr_t>(layout_after_trailing.data()),
                       static_cast<intptr_t>(layout_after_trailing.size()), reinterpret_cast<intptr_t>(norm_path)));

        MiniJsonNode root;
        CR_CHECK(parse_mini_json(g_build_layout_bytes, true, root));
        const MiniJsonNode* children = root.get("children");
        CR_CHECK(children != nullptr && children->arr.size() == size_t{2});
        CR_CHECK(find_child_by_name(*children, "Sibling") != nullptr);
        CR_CHECK(find_child_by_name(*children, "OnlinePlaySettingsButton") == nullptr);
        const MiniJsonNode* quick = find_child_by_name(*children, "QuickPlayButton");
        CR_CHECK(quick != nullptr && quick->get("children") != nullptr);
        CR_CHECK(find_child_by_name(*quick->get("children"), "OnlinePlaySettingsButton") != nullptr);
    }

    // OnlinePlaySettingsButton after QuickPlayButton in the middle of children (strict JSON).
    {
        const std::string layout_after_mid =
            "{\"children\":["
            "{\"name\":\"QuickPlayButton\",\"fields\":{}},"
            "{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{\"focusIndicatorFilename\":\"Mid\"}},"
            "{\"name\":\"FooterWidget\"}"
            "]}";

        reset_105_fakes();
        CR_CHECK(fn105(6, reinterpret_cast<intptr_t>(layout_after_mid.data()),
                       static_cast<intptr_t>(layout_after_mid.size()), reinterpret_cast<intptr_t>(norm_path)));

        MiniJsonNode root;
        CR_CHECK(parse_mini_json(g_build_layout_bytes, false, root));
        const MiniJsonNode* children = root.get("children");
        CR_CHECK(children != nullptr && children->arr.size() == size_t{2});
        CR_CHECK(find_child_by_name(*children, "FooterWidget") != nullptr);
        CR_CHECK(find_child_by_name(*children, "OnlinePlaySettingsButton") == nullptr);
        const MiniJsonNode* quick = find_child_by_name(*children, "QuickPlayButton");
        CR_CHECK(quick != nullptr && quick->get("children") != nullptr);
        const MiniJsonNode* settings = find_child_by_name(*quick->get("children"), "OnlinePlaySettingsButton");
        const MiniJsonNode* fields = settings ? settings->get("fields") : nullptr;
        const MiniJsonNode* hover = fields ? fields->get("focusIndicatorFilename") : nullptr;
        CR_CHECK(hover != nullptr && hover->str == "Mid");
    }

    // QuickPlayButton already has children (non-empty or empty): untouched.
    {
        const std::string already_fixed =
            "{\"children\":["
            "{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{}},"
            "{\"name\":\"QuickPlayButton\",\"children\":[{\"name\":\"ExistingChild\"}]}"
            "]}";
        reset_105_fakes();
        CR_CHECK(fn105(7, reinterpret_cast<intptr_t>(already_fixed.data()),
                       static_cast<intptr_t>(already_fixed.size()), reinterpret_cast<intptr_t>(norm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, already_fixed);

        const std::string empty_children =
            "{\"children\":["
            "{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{}},"
            "{\"name\":\"QuickPlayButton\",\"children\":[]}"
            "]}";
        reset_105_fakes();
        CR_CHECK(fn105(7, reinterpret_cast<intptr_t>(empty_children.data()),
                       static_cast<intptr_t>(empty_children.size()), reinterpret_cast<intptr_t>(norm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, empty_children);
    }

    // KB/M MainMenuPanelHD path and missing sibling cases: untouched.
    {
        const std::string base_layout =
            "{\"children\":["
            "{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{}},"
            "{\"name\":\"QuickPlayButton\",\"fields\":{}}"
            "]}";
        const char* kbm_path = "data/global/ui/layouts/mainmenupanelhd.json";
        reset_105_fakes();
        CR_CHECK(fn105(8, reinterpret_cast<intptr_t>(base_layout.data()),
                       static_cast<intptr_t>(base_layout.size()), reinterpret_cast<intptr_t>(kbm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, base_layout);

        const std::string no_settings = "{\"children\":[{\"name\":\"QuickPlayButton\",\"fields\":{}}]}";
        reset_105_fakes();
        CR_CHECK(fn105(9, reinterpret_cast<intptr_t>(no_settings.data()),
                       static_cast<intptr_t>(no_settings.size()), reinterpret_cast<intptr_t>(norm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, no_settings);

        const std::string no_quick = "{\"children\":[{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{}}]}";
        reset_105_fakes();
        CR_CHECK(fn105(9, reinterpret_cast<intptr_t>(no_quick.data()),
                       static_cast<intptr_t>(no_quick.size()), reinterpret_cast<intptr_t>(norm_path)));
        CR_CHECK_EQ(g_build_layout_bytes, no_quick);
    }

    // NONAME_103 serving plugin-overridden Controller/MainMenuPanelHD.json routes through 105 without svc.panel.*.
    {
        const std::string plugin_layout =
            "{\"children\":["
            "{\"name\":\"OnlinePlaySettingsButton\",\"fields\":{\"focusIndicatorFilename\":\"PluginHover\"}},"
            "{\"name\":\"QuickPlayButton\",\"fields\":{}}"
            "]}";
        reset_105_fakes();
        g_fake_resources.push_back({norm_path, plugin_layout});
        ol::cr::Bindings b103;
        b103.set_fn("core.fn.read_plugin_resource", reinterpret_cast<void (*)(void)>(&fake_read_plugin_resource));
        b103.set_fn("game.slot.build_layout", reinterpret_cast<void (*)(void)>(&fake_slot_build_layout));
        ol::cr::ExportTable exp103;
        ol_cr_register_noname(exp103.get(), b103.get());
        auto fn103 = exp103.find_by_ordinal<Fn103>(103);
        CR_CHECK(fn103 != nullptr);
        const char* raw_override = "Global\\UI\\Layouts\\Controller\\MainMenuPanelHD.json";
        CR_CHECK(fn103(10, reinterpret_cast<intptr_t>(&raw_override), 0, 0));

        MiniJsonNode root;
        CR_CHECK(parse_mini_json(g_build_layout_bytes, false, root));
        const MiniJsonNode* children = root.get("children");
        CR_CHECK(children != nullptr && children->arr.size() == size_t{1});
        const MiniJsonNode* quick = find_child_by_name(*children, "QuickPlayButton");
        CR_CHECK(quick != nullptr && quick->get("children") != nullptr);
        const MiniJsonNode* settings = find_child_by_name(*quick->get("children"), "OnlinePlaySettingsButton");
        const MiniJsonNode* fields = settings ? settings->get("fields") : nullptr;
        const MiniJsonNode* hover = fields ? fields->get("focusIndicatorFilename") : nullptr;
        CR_CHECK(hover != nullptr && hover->str == "PluginHover");
    }
}

static void test_188_controller_route_inject_and_capacity() {
    std::fprintf(stderr, "188: Controller route tab injection, localization, allocator free, capacity guard\n");
    CrFixture f{};
    init_cr_fixture(f);
    g_cr = &f;

    ol::cr::Bindings b = make_controller_route_bindings(f);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn188 = exports.find_by_ordinal<void(void*)>(188);
    CR_CHECK(fn188 != nullptr);

    // Inject right after UI::Inventory (index 1 -> custom at index 2), preserving disabled stock tab 3 -> slot 4.
    f.stock_enabled_on_show[3] = 0u;
    f.route_panel_name = "LongCustomControllerPanelName";
    f.lookup_returns_value = true;
    f.lookup_value = "Localized Long Custom Tab Name";
    f.route_dirty = 1u;

    fn188(&f.switcher);
    CR_CHECK_EQ(f.fn_188_calls, 1);
    CR_CHECK_EQ(f.clear_tabs_calls, 1);
    CR_CHECK_EQ(f.route_dirty, uint8_t{0});
    CR_CHECK_EQ(f.tabs.size(), size_t{7});
    CR_CHECK(!f.tabs[0].is_custom && f.tabs[0].panel_id == kCrPanelChar);
    CR_CHECK(!f.tabs[1].is_custom && f.tabs[1].panel_id == kCrPanelInventory);
    CR_CHECK(f.tabs[2].is_custom);
    CR_CHECK_EQ(f.tabs[2].panel_name, std::string("LongCustomControllerPanelName"));
    CR_CHECK_EQ(f.tabs[2].label, std::string("Localized Long Custom Tab Name"));
    CR_CHECK(f.tabs[2].opt_was_empty);
    CR_CHECK(!f.tabs[3].is_custom && f.tabs[3].panel_id == kCrPanelSkills);
    CR_CHECK(!f.tabs[4].is_custom && f.tabs[4].panel_id == kCrPanelQuest);
    CR_CHECK_EQ(f.tab_bar.tab_enabled[2], uint8_t{1});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[4], uint8_t{0});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[3], uint8_t{1});
    CR_CHECK_EQ(f.heap_allocs, 2);
    CR_CHECK_EQ(f.heap_frees, 2);
    CR_CHECK_EQ(f.fn_1068_calls, 1);

    // Inline strings and localization fallback to raw labelKey when lookup returns null.
    f.heap_allocs = 0;
    f.heap_frees = 0;
    f.route_panel_name = "ShortPanel";
    f.route_label_key = "RawKey";
    f.lookup_returns_value = false;
    fn188(&f.switcher);
    CR_CHECK_EQ(f.tabs[2].panel_name, std::string("ShortPanel"));
    CR_CHECK_EQ(f.tabs[2].label, std::string("RawKey"));
    CR_CHECK_EQ(f.heap_allocs, 0);
    CR_CHECK_EQ(f.heap_frees, 0);

    // Non-AfterPlayerInventory placement appends at panelCount.
    f.route_placement = 0u;
    fn188(&f.switcher);
    CR_CHECK_EQ(f.tabs.size(), size_t{7});
    CR_CHECK(f.tabs[6].is_custom);
    f.route_placement = 1u;

    // Re-showing UISwitcher while custom route is open deactivates custom route before fn_188.
    auto fn187 = exports.find_by_ordinal<void(void*, void*)>(187);
    CR_CHECK(fn187 != nullptr);
    fn188(&f.switcher);
    f.switcher.active_index = 1;
    CrFakeInputEvent ev_next{kCrActionNextTab, 0u};
    CrFakeUiMessage msg_next = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_next);
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    f.unfocus_calls.clear();
    fn188(&f.switcher);
    CR_CHECK_EQ(f.unfocus_calls.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});

    // Insufficient tabBar capacity (panelCount 6 + 1 > tabCount 6): fail closed with one-shot WARN.
    f.tab_bar.tab_count = 6;
    f.clear_tabs_calls = 0;
    f.log_levels.clear();
    f.log_messages.clear();
    fn188(&f.switcher);
    CR_CHECK_EQ(f.clear_tabs_calls, 0);
    CR_CHECK_EQ(f.tabs.size(), size_t{6});
    CR_CHECK_EQ(f.log_levels.size(), size_t{1});
    CR_CHECK_EQ(f.log_levels[0], std::string("WARN"));

    fn188(&f.switcher);
    CR_CHECK_EQ(f.log_levels.size(), size_t{1});

    ol_cr_noname_reset_for_tests();
    g_cr = nullptr;
}

static void test_187_controller_route_cycling_and_guards() {
    std::fprintf(stderr, "187: PrevTab/NextTab cycling, companion pairing, rollback, cancel, FocusPanel\n");
    CrFixture f{};
    init_cr_fixture(f);
    g_cr = &f;

    ol::cr::Bindings b = make_controller_route_bindings(f);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn187 = exports.find_by_ordinal<void(void*, void*)>(187);
    auto fn188 = exports.find_by_ordinal<void(void*)>(188);
    auto fn1068 = exports.find_by_ordinal<void(void*)>(1068);
    CR_CHECK(fn187 && fn188 && fn1068);

    // Trigger re-entrant SyncActiveTab inside uiswitcher_set_active_index(-1) to verify crash prevention.
    f.set_active_index_triggers_1068 = true;
    f.hook_1068 = fn1068;
    // Disable Skills (stock index 2 -> virtual index 3) to verify skipping disabled tabs.
    f.stock_enabled_on_show[2] = 0u;
    f.switcher.active_index = 1;
    fn188(&f.switcher);
    f.fn_1068_calls = 0;
    f.show_active_tab_bar_calls = 0;

    // NextTab from Inventory (v=1) enters custom route (v=2), opens companion Inventory, uses dualBgFrame.
    CrFakeInputEvent ev_next{kCrActionNextTab, 0u};
    CrFakeUiMessage msg_next = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_next);
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.fn_187_calls, 0);
    CR_CHECK_EQ(f.consume_message_calls, 1);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    CR_CHECK_EQ(f.fn_1068_calls, 0);
    CR_CHECK_EQ(f.show_active_tab_bar_calls, 1);
    CR_CHECK_EQ(f.open_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.open_panel_calls[0].first, kCrPanelInventory);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{1});
    CR_CHECK_EQ(f.refresh_frames.size(), size_t{1});
    CR_CHECK_EQ(f.refresh_frames[0], 202u);
    CR_CHECK_EQ(f.focus_calls.size(), size_t{1});
    CR_CHECK(f.focus_calls[0] == &f.custom_panel);
    CR_CHECK_EQ(f.select_tab_calls.back().first, 2);
    CR_CHECK_EQ(f.highlight_tab_calls.back().first, 2);
    CR_CHECK(!f.highlight_tab_calls.back().second);

    // FocusPanel while route_open focuses custom panel before forwarding.
    CrFakeUiMessage msg_focus = make_cr_msg("InputMessage", "FocusPanel", nullptr);
    fn187(&f.switcher, &msg_focus);
    CR_CHECK_EQ(f.focus_calls.size(), size_t{2});
    CR_CHECK(f.focus_calls[1] == &f.custom_panel);
    CR_CHECK_EQ(f.fn_187_calls, 1);

    // NextTab from custom route skips disabled Skills (v=3) and lands on Quest (v=4 -> stockIdx 3).
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.fn_187_calls, 1);
    CR_CHECK_EQ(f.consume_message_calls, 2);
    CR_CHECK_EQ(f.unfocus_calls.size(), size_t{1});
    CR_CHECK(f.unfocus_calls[0] == &f.custom_panel);
    CR_CHECK_EQ(f.set_route_active_args.back(), uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.close_panel_calls[0].first, kCrPanelInventory);
    CR_CHECK_EQ(f.switcher.active_index, 3);

    // PrevTab from Quest (v=4) skips disabled Skills (v=3) and re-enters custom route (v=2) without pairing.
    f.route_flags = 0u;
    f.open_panel_calls.clear();
    f.refresh_frames.clear();
    CrFakeInputEvent ev_prev{kCrActionPrevTab, 0u};
    CrFakeUiMessage msg_prev = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_prev);
    fn187(&f.switcher, &msg_prev);
    CR_CHECK_EQ(f.open_panel_calls.size(), size_t{0});
    CR_CHECK_EQ(f.refresh_frames.size(), size_t{1});
    CR_CHECK_EQ(f.refresh_frames[0], 101u);
    CR_CHECK_EQ(f.switcher.active_index, -1);

    // PrevTab from custom route lands on Inventory (v=1 -> stockIdx 1); unpaired does not close Inventory.
    f.close_panel_calls.clear();
    fn187(&f.switcher, &msg_prev);
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{0});
    CR_CHECK_EQ(f.switcher.active_index, 1);

    // Circular wrap: PrevTab from Character (v=0) wraps to Mercenary (v=6 -> stockIdx 5).
    f.switcher.active_index = 0;
    fn187(&f.switcher, &msg_prev);
    CR_CHECK_EQ(f.switcher.active_index, 5);
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, 0);

    // Rollback when set_controller_route_active(1) returns 0.
    f.route_flags = 1u;
    f.switcher.active_index = 1;
    f.set_route_active_return = 0u;
    f.open_panel_calls.clear();
    f.close_panel_calls.clear();
    f.set_active_index_calls.clear();
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.open_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.switcher.active_index, 1);
    CR_CHECK_EQ(f.set_active_index_calls.back().first, 1);

    // Repeat, modal-blocked, and text-input-active events forward without hijacking.
    f.set_route_active_return = 1u;
    int prev_187 = f.fn_187_calls;
    CrFakeInputEvent ev_repeat{kCrActionNextTab, 1u};
    CrFakeUiMessage msg_repeat = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_repeat);
    fn187(&f.switcher, &msg_repeat);
    CR_CHECK_EQ(f.fn_187_calls, prev_187 + 1);

    f.modal_blocked = true;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.fn_187_calls, prev_187 + 2);
    f.modal_blocked = false;

    f.focus_mgr.text_input_active = 1u;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.fn_187_calls, prev_187 + 3);
    f.focus_mgr.text_input_active = 0u;

    // Cancel, ToggleMenu, and InputMethodChanged deactivate an open route and forward.
    for (int mode = 0; mode < 3; ++mode) {
        f.switcher.active_index = 1;
        fn187(&f.switcher, &msg_next);
        CR_CHECK_EQ(f.switcher.active_index, -1);
        f.close_panel_calls.clear();
        f.set_route_active_args.clear();
        prev_187 = f.fn_187_calls;
        if (mode == 0) {
            CrFakeInputEvent ev_cancel{kCrActionCancel, 0u};
            CrFakeUiMessage msg_c = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_cancel);
            fn187(&f.switcher, &msg_c);
        } else if (mode == 1) {
            CrFakeInputEvent ev_toggle{kCrActionToggleMenu, 0u};
            CrFakeUiMessage msg_t = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_toggle);
            fn187(&f.switcher, &msg_t);
        } else {
            CrFakeUiMessage msg_im = make_cr_msg("SystemMessage", "InputMethodChanged", nullptr);
            fn187(&f.switcher, &msg_im);
        }
        CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
        CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
        CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
        CR_CHECK_EQ(f.fn_187_calls, prev_187 + 1);
    }

    ol_cr_noname_reset_for_tests();
    g_cr = nullptr;
}

static void test_190_and_1068_controller_route() {
    std::fprintf(stderr, "190/1068: Hovered tab activation/deactivation and SyncActiveTab guard\n");
    CrFixture f{};
    init_cr_fixture(f);
    g_cr = &f;

    ol::cr::Bindings b = make_controller_route_bindings(f);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn188 = exports.find_by_ordinal<void(void*)>(188);
    auto fn190 = exports.find_by_ordinal<void(void*, void*)>(190);
    auto fn1068 = exports.find_by_ordinal<void(void*)>(1068);
    CR_CHECK(fn188 && fn190 && fn1068);

    fn188(&f.switcher);
    f.fn_1068_calls = 0;

    // Accept on hovered custom tab (index 2) activates route and consumes message.
    f.tab_bar_hovered = true;
    f.tab_bar.hovered_tab_index = 2;
    CrFakeInputEvent ev_accept{kCrActionAccept, 0u};
    CrFakeUiMessage msg_accept = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_accept);
    fn190(&f.overlay, &msg_accept);
    CR_CHECK_EQ(f.fn_190_calls, 0);
    CR_CHECK_EQ(f.consume_message_calls, 1);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{1});

    // Accept again while already open re-selects tab and consumes without re-activating.
    f.select_tab_calls.clear();
    fn190(&f.overlay, &msg_accept);
    CR_CHECK_EQ(f.fn_190_calls, 0);
    CR_CHECK_EQ(f.consume_message_calls, 2);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.select_tab_calls.size(), size_t{1});
    CR_CHECK_EQ(f.select_tab_calls[0].first, 2);

    // Non-hovered tab bar forwards directly to fn_190 without modifying route state.
    f.tab_bar_hovered = false;
    fn190(&f.overlay, &msg_accept);
    CR_CHECK_EQ(f.fn_190_calls, 1);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    f.tab_bar_hovered = true;
    f.fn_190_calls = 0;

    // 1068 while route_open syncs custom tab WITHOUT calling fn_panel_1068.
    f.show_active_tab_bar_calls = 0;
    f.select_tab_calls.clear();
    f.highlight_tab_calls.clear();
    fn1068(&f.overlay);
    CR_CHECK_EQ(f.fn_1068_calls, 0);
    CR_CHECK_EQ(f.show_active_tab_bar_calls, 1);
    CR_CHECK_EQ(f.select_tab_calls.size(), size_t{1});
    CR_CHECK_EQ(f.select_tab_calls[0].first, 2);
    CR_CHECK_EQ(f.highlight_tab_calls.size(), size_t{1});
    CR_CHECK_EQ(f.highlight_tab_calls[0].first, 2);
    CR_CHECK(!f.highlight_tab_calls[0].second);

    // Accept on a disabled hovered stock tab does NOT deactivate the active custom route.
    f.tab_bar.tab_enabled[4] = 0u;
    f.tab_bar.hovered_tab_index = 4;
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    f.fn_190_calls = 0;
    fn190(&f.overlay, &msg_accept);
    CR_CHECK(f.set_route_active_args.empty());
    CR_CHECK(f.close_panel_calls.empty());
    CR_CHECK_EQ(f.switcher.active_index, -1);
    CR_CHECK_EQ(f.fn_190_calls, 1);
    f.tab_bar.tab_enabled[4] = 1u;

    // Accept on an out-of-range hovered tab index does NOT deactivate the active custom route.
    f.tab_bar.hovered_tab_index = f.tab_bar.tab_count;
    f.fn_190_calls = 0;
    fn190(&f.overlay, &msg_accept);
    CR_CHECK(f.set_route_active_args.empty());
    CR_CHECK(f.close_panel_calls.empty());
    CR_CHECK_EQ(f.fn_190_calls, 1);

    // Accept on another hovered enabled stock tab (index 3) deactivates custom route before forwarding to fn_190.
    f.tab_bar.hovered_tab_index = 3;
    f.fn_190_calls = 0;
    fn190(&f.overlay, &msg_accept);
    CR_CHECK_EQ(f.set_route_active_args.back(), uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.fn_190_calls, 1);

    // 1068 when !route_open and activeIndex == -1 still skips fn_panel_1068 (prevents null-deref).
    f.switcher.active_index = -1;
    f.show_active_tab_bar_calls = 0;
    f.select_tab_calls.clear();
    fn1068(&f.overlay);
    CR_CHECK_EQ(f.fn_1068_calls, 0);
    CR_CHECK_EQ(f.show_active_tab_bar_calls, 1);
    CR_CHECK_EQ(f.select_tab_calls.size(), size_t{0});

    // 1068 when !route_open and activeIndex >= 0 forwards to fn_panel_1068.
    f.switcher.active_index = 1;
    fn1068(&f.overlay);
    CR_CHECK_EQ(f.fn_1068_calls, 1);

    ol_cr_noname_reset_for_tests();
    g_cr = nullptr;
}

static void test_189_controller_route_update_and_unbound() {
    std::fprintf(stderr, "189: Cleanup on external hide, live dirty rebuild, removal, and unbound fail-closed\n");
    CrFixture f{};
    init_cr_fixture(f);
    g_cr = &f;

    ol::cr::Bindings b = make_controller_route_bindings(f);
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());
    auto fn187 = exports.find_by_ordinal<void(void*, void*)>(187);
    auto fn188 = exports.find_by_ordinal<void(void*)>(188);
    auto fn189 = exports.find_by_ordinal<void(void*)>(189);
    auto fn190 = exports.find_by_ordinal<void(void*, void*)>(190);
    auto fn1068 = exports.find_by_ordinal<void(void*)>(1068);
    CR_CHECK(fn187 && fn188 && fn189 && fn190 && fn1068);

    f.stock_enabled_on_show[4] = 0u;
    fn188(&f.switcher);
    CrFakeInputEvent ev_next{kCrActionNextTab, 0u};
    CrFakeUiMessage msg_next = make_cr_msg("InputMessage", "ControllerActionBegin", &ev_next);
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);

    // While switcher and custom panel remain visible and activeIndex == -1, 189 keeps route open.
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    fn189(&f.overlay);
    CR_CHECK(f.set_route_active_args.empty());
    CR_CHECK_EQ(f.fn_189_calls, 1);

    // Switcher hides externally: 189 deactivates and closes companion inventory.
    f.switcher.visible = 0u;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});

    // Custom panel hides externally while switcher stays visible and route remains registered:
    // 189 deactivates, closes companion inventory, AND restores switcher to first enabled stock tab so LB/RB keeps working.
    f.switcher.visible = 1u;
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    f.tab_bar.tab_enabled[0] = 0u;
    f.custom_panel.visible = 0u;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.switcher.active_index, 1);
    f.tab_bar.tab_enabled[0] = 1u;
    f.custom_panel.visible = 1u;

    // Immediately after external hide recovery, LB/RB cycling works without any manual active_index reset.
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);

    // Live dirty rebuild hitting capacity guard while route_open deactivates and restores stock index.
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    f.route_dirty = 1u;
    f.tab_bar.tab_count = 6;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.switcher.active_index, 0);
    CR_CHECK_EQ(f.tabs.size(), size_t{6});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[4], uint8_t{0});
    f.tab_bar.tab_count = 8;
    f.route_dirty = 1u;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.tabs.size(), size_t{7});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[5], uint8_t{0});

    // External switch straight to Inventory (invIdx == 1): deactivates WITHOUT closing companion inventory.
    f.switcher.visible = 1u;
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    f.switcher.active_index = 1;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{0});
    CR_CHECK_EQ(f.switcher.active_index, 1);

    // Live routeDirty_ flip rebuilds tabs, updates label, consumes dirty, preserves disabled stock tab 4 -> slot 5.
    f.lookup_value = "Updated Live Label";
    f.route_dirty = 1u;
    f.clear_tabs_calls = 0;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.clear_tabs_calls, 1);
    CR_CHECK_EQ(f.route_dirty, uint8_t{0});
    CR_CHECK_EQ(f.tabs.size(), size_t{7});
    CR_CHECK_EQ(f.tabs[2].label, std::string("Updated Live Label"));
    CR_CHECK_EQ(f.tab_bar.tab_enabled[5], uint8_t{0});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[4], uint8_t{1});

    // Route removal while open: deactivates, restores stock index 0, rebuilds 6 stock tabs with disabled slot 4.
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    f.has_route = false;
    f.clear_tabs_calls = 0;
    f.set_route_active_args.clear();
    f.close_panel_calls.clear();
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    CR_CHECK_EQ(f.close_panel_calls.size(), size_t{1});
    CR_CHECK_EQ(f.switcher.active_index, 0);
    CR_CHECK_EQ(f.clear_tabs_calls, 1);
    CR_CHECK_EQ(f.tabs.size(), size_t{6});
    CR_CHECK_EQ(f.tab_bar.tab_enabled[4], uint8_t{0});

    // Switcher pointer change resets state and clears active route.
    f.has_route = true;
    f.route_active = 1u;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.tabs.size(), size_t{7});
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    f.set_route_active_args.clear();
    f.use_alt_switcher = true;
    fn189(&f.overlay);
    CR_CHECK_EQ(f.set_route_active_args.size(), size_t{1});
    CR_CHECK_EQ(f.set_route_active_args[0], uint8_t{0});
    f.use_alt_switcher = false;

    // Session reset (NONAME_108) resets controller route tracking state cleanly.
    auto fn108 = exports.find_by_ordinal<void*(void*, void*)>(108);
    CR_CHECK(fn108 != nullptr);
    fn188(&f.switcher);
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.switcher.active_index, -1);
    (void)fn108(nullptr, nullptr);
    f.fn_187_calls = 0;
    f.consume_message_calls = 0;
    f.switcher.active_index = 1;
    fn187(&f.switcher, &msg_next);
    CR_CHECK_EQ(f.fn_187_calls, 1);
    CR_CHECK_EQ(f.consume_message_calls, 0);

    // Missing any required route binding fails closed across 187/188/189/190/1068.
    for (const char* omit : {"svc.panel.visit_controller_routes", "game.fn.controller_overlay_add_custom_tab",
                             "game.field.ui_message.text", "game.const.ctrl_action_next_tab"}) {
        CrFixture uf{};
        init_cr_fixture(uf);
        g_cr = &uf;
        ol::cr::Bindings ub = make_controller_route_bindings(uf, omit);
        ol::cr::ExportTable uexp;
        ol_cr_register_noname(uexp.get(), ub.get());
        uf.switcher.active_index = -1;
        uexp.find_by_ordinal<void(void*)>(188)(&uf.switcher);
        uexp.find_by_ordinal<void(void*, void*)>(187)(&uf.switcher, &msg_next);
        uexp.find_by_ordinal<void(void*)>(189)(&uf.overlay);
        uexp.find_by_ordinal<void(void*, void*)>(190)(&uf.overlay, &msg_next);
        uexp.find_by_ordinal<void(void*)>(1068)(&uf.overlay);
        CR_CHECK_EQ(uf.fn_188_calls, 1);
        CR_CHECK_EQ(uf.fn_187_calls, 1);
        CR_CHECK_EQ(uf.fn_189_calls, 1);
        CR_CHECK_EQ(uf.fn_190_calls, 1);
        CR_CHECK_EQ(uf.fn_1068_calls, 1);
        CR_CHECK_EQ(uf.clear_tabs_calls, 0);
        CR_CHECK_EQ(uf.consume_message_calls, 0);
    }

    ol_cr_noname_reset_for_tests();
    g_cr = nullptr;
}

static int g_overlay_tick_panel_189_calls = 0;
static int g_overlay_tick_calls = 0;

static void fake_overlay_tick_panel_189(void* /*panel*/) {
    ++g_overlay_tick_panel_189_calls;
}

static void fake_overlay_tick(void) {
    ++g_overlay_tick_calls;
}

static void test_189_overlay_tick_callback() {
    std::fprintf(stderr, "189: Overlay tick callback runs unconditionally and resets for tests\n");
    ol_cr_noname_reset_for_tests();
    g_overlay_tick_panel_189_calls = 0;
    g_overlay_tick_calls = 0;

    ol::cr::Bindings bind;
    bind.set_fn("game.fn.panel_189", reinterpret_cast<void(*)(void)>(&fake_overlay_tick_panel_189));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());

    auto fn189 = exports.find_by_ordinal<void(void*)>(189);
    CR_CHECK(fn189 != nullptr);

    int dummy_overlay = 0;
    fn189(&dummy_overlay);
    CR_CHECK_EQ(g_overlay_tick_panel_189_calls, 1);
    CR_CHECK_EQ(g_overlay_tick_calls, 0);

    ol_cr_noname_set_overlay_tick(&fake_overlay_tick);
    fn189(&dummy_overlay);
    CR_CHECK_EQ(g_overlay_tick_panel_189_calls, 2);
    CR_CHECK_EQ(g_overlay_tick_calls, 1);

    fn189(nullptr);
    CR_CHECK_EQ(g_overlay_tick_panel_189_calls, 3);
    CR_CHECK_EQ(g_overlay_tick_calls, 2);

    ol_cr_noname_reset_for_tests();
    fn189(&dummy_overlay);
    CR_CHECK_EQ(g_overlay_tick_panel_189_calls, 4);
    CR_CHECK_EQ(g_overlay_tick_calls, 2);
}

int main() {
    test_export_count();
    test_stage_forwards();
    test_stage_unbound();
    test_stage_override_precedence();
    test_V15_01();
    test_118_forwards_float();
    test_V15_02();
    test_V15_03();
    test_V15_04();
    test_V15_05();
    test_V15_06();
    test_V15_07();
    test_V15_08();
    test_V15_08b();
    test_V15_08c();
    test_V15_09();
    test_V15_12();
    test_V15_13();
    test_V15_13_no_handle();
    test_V15_14();
    test_V15_15();
    test_V15_16();
    test_V15_17();
    test_name_icon_stubs();
    test_V15_18();
    test_V15_19();
    test_V15_15_data_path_length();
    test_V15_five_args();
    test_V15_inbound_result();
    test_V15_Z01();
    test_abi_133_134();
    test_V15_Z02();
    test_V15_Z03();
    test_V15_Z04();
    test_V15_Z06();
    test_V15_Z07();
    test_V15_Z08();
    test_V15_Z08_wrong_kind();
    test_V15_Z09();
    test_Q1_132_plain();
    test_Q1_132_launcher();
    test_Q1_132_config();
    test_Q1_132_unbound();
    test_Q3_1369();
    test_Q3_1369_bare_bindings();
    test_Q3_1361_drain();
    test_Q3_1361_states();
    test_Q3_1361_registered_during_drain();
    test_Q3_1361_registered_in_final_gap();
    test_Q3_1361_empty_on_return();
    test_Q3_1361_each_binding_required();
    test_Q3_1361_async_completion();
    test_Q3_1361_thread_mark();
    test_Q3_1361_nested();
    test_Q3_1361_never_fatal();
    test_Q3_1361_full_pointer();
    test_Q4_217();
    test_Q4_217_unbound();
    test_Q4_217_concurrent_reload();
    test_Q5_1362_forwards();
    test_Q5_1362_draining();
    test_Q5_1362_nested();
    test_Q5_1362_unbound();
    test_Q5_1367();
    test_Q5_1367_unbound();
    test_Q5_1367_unbound_constant();
    test_Q5_1368();
    test_Q5_1368_unbound();
    test_Q5_no_dead_ordinals();
    test_Q5_1370_event();
    test_Q5_1370_absent_parts();
    test_Q5_1370_no_event();
    test_Q5_1370_unbound();
    test_Q5_1370_unbound_constant();
    test_Q5_1370_wire_layout_and_repeat();
    test_Q6_inventory_grid_bound();
    test_Q6_inventory_grid_unbound();
    test_Q6_inventory_grid_check_inventory_page();

    test_1135_forwards_all_arguments();
    test_1106_item_rows();
    test_1106_item_rows_unbound();
    test_191_forwards_and_returns();
    test_191_plugin_channel_guard();
    test_191_unbound();
    test_192_plugin_channel_client_packet();
    test_193_plugin_channel_outbound();
    test_193_stock_error_stops_the_span();
    test_193_pass_through();
    test_206_counts_join_attempts();
    test_194_plugin_channel_inbound();
    test_212_forwards_panel();
    test_220_box_transform();
    test_221_plane_box_and_centre();
    test_128_returns_success();
    test_102_plugin_panel_resources();
    test_103_plugin_layout_serving();
    test_105_child_layout_splicing();
    test_111_launch_params_toggles();
    test_111_locale_overrides();
    test_126_127_132_locale_settings();
    test_164_rotw_legacy_graphics_keybind();
    test_214_automap_flags();
    test_214_automap_post_process();
    test_105_controller_overlay_tab_count();
    test_105_controller_main_menu_settings_button();
    test_188_controller_route_inject_and_capacity();
    test_187_controller_route_cycling_and_guards();
    test_190_and_1068_controller_route();
    test_189_controller_route_update_and_unbound();
    test_189_overlay_tick_callback();

    std::fprintf(stderr, "\n%d/%d passed\n",
                 cr_test::g_tests_run - cr_test::g_tests_failed,
                 cr_test::g_tests_run);

    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
