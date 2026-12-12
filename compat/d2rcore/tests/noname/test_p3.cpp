/*
 * test_p3.cpp — Assert report (107), debug-menu (124, 218), key-binding panel (197-203), TCP/IP hosting (205, 206)
 * and multiplayer game panel (211, 213-215) exports.
 *
 * Test vectors from the released Q7 P3 spec, checked against fake game routines.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_record.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

extern "C" void ol_cr_register_noname(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

namespace {

using Fn = void (*)(void);

template <typename F>
Fn as_fn(F* f) {
    return reinterpret_cast<Fn>(f);
}

uintptr_t u(const void* p) { return reinterpret_cast<uintptr_t>(p); }
uintptr_t s(int64_t v) { return static_cast<uintptr_t>(static_cast<intptr_t>(v)); }

/* ── Log sink ────────────────────────────────────────────────────────── */

std::vector<std::string> g_log;
std::mutex g_log_mutex;
bool g_log_throws = false;
bool g_game_throws = false;

void fake_log(const char* level, const char* message) {
    if (g_log_throws) throw std::runtime_error("log sink failed");
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log.push_back(std::string(level ? level : "") + ": " + (message ? message : ""));
}

bool logged(const char* needle) {
    for (const auto& line : g_log)
        if (line.find(needle) != std::string::npos) return true;
    return false;
}

/* ── Argument capture ────────────────────────────────────────────────── */

struct Capture {
    int calls = 0;
    uintptr_t a[4] = {};
};

Capture g_cap;

void note(uintptr_t a0 = 0, uintptr_t a1 = 0, uintptr_t a2 = 0, uintptr_t a3 = 0) {
    ++g_cap.calls;
    g_cap.a[0] = a0;
    g_cap.a[1] = a1;
    g_cap.a[2] = a2;
    g_cap.a[3] = a3;
}

bool g_bool_result = false;
const char* g_text_result = nullptr;
void* g_ptr_result = nullptr;

void fake_build_list(void* panel) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    note(u(panel));
}
void fake_on_message(void* panel, const void* msg) { note(u(panel), u(msg)); }
bool fake_assign(int32_t action, int32_t slot, uint32_t key) {
    note(s(action), s(slot), key);
    return g_bool_result;
}
bool fake_clear(int32_t action, int32_t slot) {
    note(s(action), s(slot));
    return g_bool_result;
}
const char* fake_action_name(int32_t action) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    note(s(action));
    return g_text_result;
}
const char* fake_key_text(int32_t action, int32_t slot, bool flag) {
    note(s(action), s(slot), flag);
    return g_text_result;
}
bool fake_is_bound(int32_t action, int32_t slot) {
    note(s(action), s(slot));
    return g_bool_result;
}
void* fake_session_start(int32_t mode, const char* host, uint16_t port) {
    note(s(mode), u(host), port);
    return g_ptr_result;
}
void fake_refresh_password(void* panel, bool show_plain) { note(u(panel), show_plain); }
void fake_panel_message(void* panel, const void* msg) { note(u(panel), u(msg)); }
const char* fake_build_text(void* panel) {
    note(u(panel));
    return g_text_result;
}
const char* fake_address_text(char* buf, const void* addr) {
    note(u(buf), u(addr));
    return g_text_result;
}

struct LogMessage {
    int calls = 0;
    int32_t level = 0;
    int32_t line = 0;
    std::string file, category, text;
};

LogMessage g_logmsg;

void fake_log_message(const char* file, int32_t level, const char* category, int32_t line, const char* fmt, ...) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    char buf[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    ++g_logmsg.calls;
    g_logmsg.level = level;
    g_logmsg.line = line;
    g_logmsg.file = file ? file : "(null)";
    g_logmsg.category = category ? category : "(null)";
    g_logmsg.text = buf;
}

/* ── A server manager whose method table holds distinct methods ──────── */

int g_method_hits[4] = {};
void* g_method_result = nullptr;

template <int N>
void* fake_method(void* mgr, uint16_t port) {
    ++g_method_hits[N];
    note(u(mgr), port);
    return g_method_result;
}

void* g_method_table[4] = {reinterpret_cast<void*>(&fake_method<0>), reinterpret_cast<void*>(&fake_method<1>),
                           reinterpret_cast<void*>(&fake_method<2>), reinterpret_cast<void*>(&fake_method<3>)};

struct FakeManager {
    void** methods;
    uint64_t payload;
};

struct Fakes {
    const char* name;
    ol_cr_binding_kind_t kind;
    Fn fn;
};

const Fakes kAll[] = {
    {"game.fn.keybind_panel_build_list", OL_CR_BIND_FN, as_fn(&fake_build_list)},
    {"game.fn.keybind_panel_on_message", OL_CR_BIND_FN, as_fn(&fake_on_message)},
    {"game.fn.keybind_assign", OL_CR_BIND_FN, as_fn(&fake_assign)},
    {"game.fn.keybind_clear", OL_CR_BIND_FN, as_fn(&fake_clear)},
    {"game.fn.keybind_action_name", OL_CR_BIND_FN, as_fn(&fake_action_name)},
    {"game.fn.keybind_key_text", OL_CR_BIND_FN, as_fn(&fake_key_text)},
    {"game.fn.keybind_is_bound", OL_CR_BIND_FN, as_fn(&fake_is_bound)},
    {"game.const.server_manager.start_listener_slot", OL_CR_BIND_CONST, nullptr},
    {"game.fn.net_client_session_start", OL_CR_BIND_FN, as_fn(&fake_session_start)},
    {"game.fn.mp_panel_refresh_password", OL_CR_BIND_FN, as_fn(&fake_refresh_password)},
    {"game.fn.mp_panel_on_message", OL_CR_BIND_FN, as_fn(&fake_panel_message)},
    {"game.fn.mp_panel_build_text", OL_CR_BIND_FN, as_fn(&fake_build_text)},
    {"game.fn.net_address_to_text", OL_CR_BIND_FN, as_fn(&fake_address_text)},
    {"game.fn.log_message", OL_CR_BIND_FN, as_fn(&fake_log_message)},
};

struct Fixture {
    ol::cr::Bindings bind;
    ol::cr::ExportTable exports;

    explicit Fixture(const char* without = nullptr, intptr_t listener_offset = 16) {
        g_log.clear();
        g_log_throws = false;
        g_game_throws = false;
        g_cap = Capture{};
        g_logmsg = LogMessage{};
        std::memset(g_method_hits, 0, sizeof(g_method_hits));
        g_method_result = nullptr;
        g_bool_result = false;
        g_text_result = nullptr;
        g_ptr_result = nullptr;
        for (const auto& b : kAll) {
            if (without && std::strcmp(without, b.name) == 0) continue;
            if (b.kind == OL_CR_BIND_FN)
                bind.set_fn(b.name, b.fn);
            else
                bind.set_const(b.name, listener_offset);
        }
        bind.set_fn("core.fn.log", as_fn(&fake_log));
        ol_cr_register_noname(exports.get(), bind.get());
    }

    template <typename Sig>
    Sig* get(uint32_t ordinal) {
        Sig* f = exports.find_by_ordinal<Sig>(ordinal);
        CR_CHECK(f != nullptr);
        return f;
    }
};

/* ── 107, 124, 218 ───────────────────────────────────────────────────── */

void test_assert_report_107() {
    std::fprintf(stderr, "107: always false, whatever the arguments\n");
    Fixture f;
    const char* expr = "x != nullptr";
    CR_CHECK(!f.get<bool()>(107)());
    CR_CHECK(!f.get<bool(const char*, const char*, int, const char*)>(107)(expr, "game.cpp", 1234, nullptr));
    CR_CHECK(!f.get<bool(void*, void*, void*, void*, void*, void*)>(107)(nullptr, nullptr, nullptr, nullptr, nullptr,
                                                                             nullptr));
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK(g_log.empty());
}

void test_debug_no_ops() {
    std::fprintf(stderr, "124, 218: no-ops that touch nothing\n");
    Fixture f;
    unsigned char scratch[32], job[32];
    std::memset(scratch, 0x5A, sizeof(scratch));
    std::memset(job, 0xA5, sizeof(job));
    unsigned char scratch0[32], job0[32];
    std::memcpy(scratch0, scratch, sizeof(scratch));
    std::memcpy(job0, job, sizeof(job));
    f.get<void(void*, void*)>(124)(scratch, job);
    f.get<void(float, float)>(218)(0.0f, 8.0f);
    f.get<void(float, float)>(218)(-1.5f, 3.25f);
    CR_CHECK(std::memcmp(scratch0, scratch, sizeof(scratch)) == 0);
    CR_CHECK(std::memcmp(job0, job, sizeof(job)) == 0);
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK_EQ(g_logmsg.calls, 0);
    CR_CHECK(g_log.empty());
}

void test_no_binding_needed() {
    std::fprintf(stderr, "107, 124, 218, 222: need no binding\n");
    g_log.clear();
    ol::cr::Bindings bind;
    bind.set_fn("core.fn.log", as_fn(&fake_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    CR_CHECK(!exports.find_by_ordinal<bool()>(107)());
    exports.find_by_ordinal<void(void*, void*)>(124)(nullptr, nullptr);
    exports.find_by_ordinal<void(float, float)>(218)(0.5f, 2.0f);
    exports.find_by_ordinal<void(const char*, int32_t)>(222)("Moor", 3);
    CR_CHECK(g_log.empty());
}

/* ── Key-binding panel ───────────────────────────────────────────────── */

void test_keybind_panel() {
    std::fprintf(stderr, "197, 198: panel and message forwarded\n");
    Fixture f;
    int panel = 0, msg = 0;
    int other_panel = 0;
    f.get<void(void*)>(197)(&panel);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&panel));
    f.get<void(void*)>(197)(&other_panel);
    CR_CHECK_EQ(g_cap.a[0], u(&other_panel));
    f.get<void(void*, const void*)>(198)(&panel, &msg);
    CR_CHECK_EQ(g_cap.calls, 3);
    CR_CHECK_EQ(g_cap.a[0], u(&panel));
    CR_CHECK_EQ(g_cap.a[1], u(&msg));
    f.get<void(void*, const void*)>(198)(&msg, &panel);
    CR_CHECK_EQ(g_cap.a[0], u(&msg));
    CR_CHECK_EQ(g_cap.a[1], u(&panel));
}

void test_keybind_assign_199() {
    std::fprintf(stderr, "199: three arguments forwarded, result returned, err_out untouched\n");
    Fixture f;
    auto fn = f.get<bool(int32_t, int32_t, uint32_t, const char**)>(199);
    const char* err = reinterpret_cast<const char*>(uintptr_t{0xE44});
    for (bool result : {true, false}) {
        g_bool_result = result;
        CR_CHECK_EQ(fn(7, 1, 0x80000041u, &err), result);
        CR_CHECK_EQ(g_cap.a[0], uintptr_t{7});
        CR_CHECK_EQ(g_cap.a[1], uintptr_t{1});
        CR_CHECK_EQ(g_cap.a[2], uintptr_t{0x80000041u});
    }
    CR_CHECK_EQ(g_cap.calls, 2);
    CR_CHECK(err == reinterpret_cast<const char*>(uintptr_t{0xE44}));
    CR_CHECK_EQ(fn(-1, 0, 0, nullptr), false);
    CR_CHECK_EQ(g_cap.a[0], s(-1));
}

void test_keybind_clear_and_is_bound() {
    std::fprintf(stderr, "200, 203: action, slot and result forwarded (slots 0-5)\n");
    Fixture f;
    auto clear = f.get<bool(int32_t, int32_t)>(200);
    auto bound = f.get<bool(int32_t, int32_t)>(203);
    for (int slot = 0; slot < 6; ++slot) {
        g_bool_result = (slot & 1) != 0;
        CR_CHECK_EQ(clear(12, slot), g_bool_result);
        CR_CHECK_EQ(g_cap.a[0], uintptr_t{12});
        CR_CHECK_EQ(g_cap.a[1], static_cast<uintptr_t>(slot));
        CR_CHECK_EQ(bound(13, slot), g_bool_result);
        CR_CHECK_EQ(g_cap.a[0], uintptr_t{13});
        CR_CHECK_EQ(g_cap.a[1], static_cast<uintptr_t>(slot));
    }
    CR_CHECK_EQ(g_cap.calls, 12);
}

void test_keybind_text() {
    std::fprintf(stderr, "201, 202: strings returned unchanged\n");
    Fixture f;
    static const char name[] = "Skill 1";
    static const char key[] = "F1";
    g_text_result = name;
    CR_CHECK(f.get<const char*(int32_t)>(201)(3) == name);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{3});
    CR_CHECK(f.get<const char*(int32_t)>(201)(41) == name);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{41});
    g_text_result = key;
    auto text = f.get<const char*(int32_t, int32_t, bool)>(202);
    CR_CHECK(text(3, 1, false) == key);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{3});
    CR_CHECK_EQ(g_cap.a[1], uintptr_t{1});
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0});
    CR_CHECK(text(4, 0, true) == key);
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{1});
    g_text_result = nullptr;
    CR_CHECK(text(4, 0, true) == nullptr);
}

/* ── Plugin keybindings (197-203) ────────────────────────────────────── */

struct CoreKeybindState {
    int assign_calls = 0;
    int clear_calls = 0;
    int name_calls = 0;
    int text_calls = 0;
    int bound_calls = 0;
    int32_t last_action = 0;
    int32_t last_slot = 0;
    uint32_t last_key = 0;
    const char* err_to_write = nullptr;
    uint8_t bool_result = 1u;
    const char* name_result = "PluginAction";
    const char* text_result = "Ctrl+P";
    std::vector<std::pair<uint32_t, uint32_t>> panel_events;
};

CoreKeybindState g_core_kb;

uint8_t fake_core_kb_assign(int32_t action, int32_t slot, uint32_t key, const char** err_out) {
    ++g_core_kb.assign_calls;
    g_core_kb.last_action = action;
    g_core_kb.last_slot = slot;
    g_core_kb.last_key = key;
    if (err_out && g_core_kb.err_to_write) *err_out = g_core_kb.err_to_write;
    return g_core_kb.bool_result;
}

uint8_t fake_core_kb_clear(int32_t action, int32_t slot) {
    ++g_core_kb.clear_calls;
    g_core_kb.last_action = action;
    g_core_kb.last_slot = slot;
    return g_core_kb.bool_result;
}

const char* fake_core_kb_action_name(int32_t action) {
    ++g_core_kb.name_calls;
    g_core_kb.last_action = action;
    return g_core_kb.name_result;
}

const char* fake_core_kb_key_text(int32_t action, int32_t slot) {
    ++g_core_kb.text_calls;
    g_core_kb.last_action = action;
    g_core_kb.last_slot = slot;
    return g_core_kb.text_result;
}

uint8_t fake_core_kb_is_bound(int32_t action, int32_t slot) {
    ++g_core_kb.bound_calls;
    g_core_kb.last_action = action;
    g_core_kb.last_slot = slot;
    return g_core_kb.bool_result;
}

void fake_core_kb_panel_event(uint32_t kind, uint32_t arg) {
    g_core_kb.panel_events.emplace_back(kind, arg);
}

void test_keybind_plugin_routing_199_203() {
    std::fprintf(stderr, "199-203: negative action ids route to core.keybind.*, non-negative to game\n");
    g_core_kb = CoreKeybindState{};
    g_log.clear();
    g_log_throws = false;
    g_game_throws = false;
    g_cap = Capture{};
    ol::cr::Bindings b;
    for (const auto& entry : kAll) {
        if (entry.kind == OL_CR_BIND_FN) b.set_fn(entry.name, entry.fn);
        else b.set_const(entry.name, 16);
    }
    b.set_fn("core.fn.log", as_fn(&fake_log));
    b.set_fn("core.keybind.assign", as_fn(&fake_core_kb_assign));
    b.set_fn("core.keybind.clear", as_fn(&fake_core_kb_clear));
    b.set_fn("core.keybind.action_name", as_fn(&fake_core_kb_action_name));
    b.set_fn("core.keybind.key_text", as_fn(&fake_core_kb_key_text));
    b.set_fn("core.keybind.is_bound", as_fn(&fake_core_kb_is_bound));

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());

    auto fn199 = exports.find_by_ordinal<bool(int32_t, int32_t, uint32_t, const char**)>(199);
    auto fn200 = exports.find_by_ordinal<bool(int32_t, int32_t)>(200);
    auto fn201 = exports.find_by_ordinal<const char*(int32_t)>(201);
    auto fn202 = exports.find_by_ordinal<const char*(int32_t, int32_t, bool)>(202);
    auto fn203 = exports.find_by_ordinal<bool(int32_t, int32_t)>(203);

    g_cap = Capture{};
    const char* err = nullptr;
    g_core_kb.err_to_write = "KeyConflict";
    g_core_kb.bool_result = 1u;
    CR_CHECK(fn199(-10, 0, 0x41u, &err));
    CR_CHECK_EQ(g_core_kb.assign_calls, 1);
    CR_CHECK_EQ(g_core_kb.last_action, -10);
    CR_CHECK_EQ(g_core_kb.last_slot, 0);
    CR_CHECK_EQ(g_core_kb.last_key, 0x41u);
    CR_CHECK(err && std::strcmp(err, "KeyConflict") == 0);
    CR_CHECK_EQ(g_cap.calls, 0);

    CR_CHECK(fn200(-10, 1));
    CR_CHECK_EQ(g_core_kb.clear_calls, 1);
    CR_CHECK_EQ(std::string(fn201(-10)), std::string("PluginAction"));
    CR_CHECK_EQ(g_core_kb.name_calls, 1);
    CR_CHECK_EQ(std::string(fn202(-10, 0, true)), std::string("Ctrl+P"));
    CR_CHECK_EQ(g_core_kb.text_calls, 1);
    CR_CHECK(fn203(-10, 0));
    CR_CHECK_EQ(g_core_kb.bound_calls, 1);
    CR_CHECK_EQ(g_cap.calls, 0);

    /* Null strings from core.keybind.* degrade to empty string. */
    g_core_kb.name_result = nullptr;
    g_core_kb.text_result = nullptr;
    CR_CHECK_EQ(std::string(fn201(-11)), std::string(""));
    CR_CHECK_EQ(std::string(fn202(-11, 0, false)), std::string(""));

    /* Non-negative action ids continue forwarding to game.fn.keybind_*. */
    g_bool_result = true;
    g_text_result = "Vanilla";
    CR_CHECK(fn199(5, 0, 0x42u, nullptr));
    CR_CHECK(fn200(5, 0));
    CR_CHECK_EQ(std::string(fn201(5)), std::string("Vanilla"));
    CR_CHECK_EQ(std::string(fn202(5, 0, false)), std::string("Vanilla"));
    CR_CHECK(fn203(5, 0));
    CR_CHECK_EQ(g_cap.calls, 5);
    CR_CHECK_EQ(g_core_kb.assign_calls, 1);
}

struct FakeKbWidget {
    int32_t rect[4] = {0, 0, 200, 40};
    void** children = nullptr;
    int32_t children_count = 0;
    void* binding_child = nullptr;
    int32_t set_y_value = -1;
};

struct FakeKbPanel {
    void* bindings_list = nullptr;
    int32_t rebind_action = 0x45;
};

struct FakeRowInitCall {
    void* binding;
    void* panel;
    int32_t row_index;
    int32_t action_id;
};

std::vector<FakeKbWidget*> g_kb_added_rows;
std::vector<int32_t> g_kb_row_ys;
std::vector<FakeRowInitCall> g_kb_row_inits;
FakeKbWidget g_kb_row_pool[8];
FakeKbWidget g_kb_binding_pool[8];
size_t g_kb_row_pool_next = 0;

uint32_t fake_kb_enum_actions(void (*visitor)(int32_t, const char*, const char*, void*), void* ud) {
    if (visitor) {
        visitor(-1, "CatA", "Action 1", ud);
        visitor(-2, "CatA", "Action 2", ud);
        visitor(-3, "CatB", "Action 3", ud);
    }
    return 3u;
}

void* fake_kb_list_add_item(void*) {
    if (g_kb_row_pool_next >= 8) return nullptr;
    FakeKbWidget* row = &g_kb_row_pool[g_kb_row_pool_next];
    row->rect[0] = 0;
    row->rect[1] = 0;
    row->rect[2] = 200;
    row->rect[3] = 40;
    row->binding_child = &g_kb_binding_pool[g_kb_row_pool_next];
    ++g_kb_row_pool_next;
    g_kb_added_rows.push_back(row);
    return row;
}

void fake_kb_widget_set_y(void* widget, int32_t y) {
    static_cast<FakeKbWidget*>(widget)->set_y_value = y;
    g_kb_row_ys.push_back(y);
}

void* fake_kb_widget_find_child(void* widget, const char* name) {
    if (!widget || !name) return nullptr;
    if (std::strcmp(name, "Binding") == 0) {
        return static_cast<FakeKbWidget*>(widget)->binding_child;
    }
    return nullptr;
}

void fake_kb_row_init(void* binding, void* panel, int32_t row_index, int32_t action_id) {
    g_kb_row_inits.push_back(FakeRowInitCall{binding, panel, row_index, action_id});
}

void test_keybind_panel_build_list_197_plugins() {
    std::fprintf(stderr, "197: appends plugin rows with 1-row category gaps\n");
    g_cap = Capture{};
    g_kb_added_rows.clear();
    g_kb_row_ys.clear();
    g_kb_row_inits.clear();
    g_kb_row_pool_next = 0;

    FakeKbWidget existing0;
    existing0.rect[1] = 0;
    existing0.rect[3] = 40;
    FakeKbWidget existing1;
    existing1.rect[1] = 40;
    existing1.rect[3] = 40;
    void* existing_children[2] = {&existing0, &existing1};

    FakeKbWidget bindings_list;
    bindings_list.children = existing_children;
    bindings_list.children_count = 2;

    FakeKbPanel panel;
    panel.bindings_list = &bindings_list;

    ol::cr::Bindings b;
    for (const auto& entry : kAll) {
        if (entry.kind == OL_CR_BIND_FN) b.set_fn(entry.name, entry.fn);
        else b.set_const(entry.name, 16);
    }
    b.set_fn("core.fn.log", as_fn(&fake_log));
    b.set_fn("core.keybind.enum_actions", as_fn(&fake_kb_enum_actions));
    b.set_fn("game.fn.keybind_list_add_item", as_fn(&fake_kb_list_add_item));
    b.set_fn("game.fn.widget_set_y", as_fn(&fake_kb_widget_set_y));
    b.set_fn("game.fn.keybind_row_init", as_fn(&fake_kb_row_init));
    b.set_fn("game.fn.widget_find_child", as_fn(&fake_kb_widget_find_child));
    b.set_field("game.field.widget.rect", static_cast<intptr_t>(offsetof(FakeKbWidget, rect)));
    b.set_field("game.field.widget.children", static_cast<intptr_t>(offsetof(FakeKbWidget, children)));
    b.set_field("game.field.widget.children_count", static_cast<intptr_t>(offsetof(FakeKbWidget, children_count)));
    b.set_field("game.field.keybind_panel.bindings_list", static_cast<intptr_t>(offsetof(FakeKbPanel, bindings_list)));

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());

    auto fn197 = exports.find_by_ordinal<void(void*)>(197);
    CR_CHECK(fn197 != nullptr);
    fn197(&panel);

    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_kb_added_rows.size(), size_t{3});
    CR_CHECK_EQ(g_kb_row_ys.size(), size_t{3});
    CR_CHECK_EQ(g_kb_row_ys[0], 120);
    CR_CHECK_EQ(g_kb_row_ys[1], 160);
    CR_CHECK_EQ(g_kb_row_ys[2], 240);
    CR_CHECK_EQ(g_kb_row_inits.size(), size_t{3});
    CR_CHECK_EQ(g_kb_row_inits[0].row_index, 2);
    CR_CHECK_EQ(g_kb_row_inits[0].action_id, -1);
    CR_CHECK(g_kb_row_inits[0].panel == &panel);
    CR_CHECK_EQ(g_kb_row_inits[1].row_index, 3);
    CR_CHECK_EQ(g_kb_row_inits[1].action_id, -2);
    CR_CHECK_EQ(g_kb_row_inits[2].row_index, 4);
    CR_CHECK_EQ(g_kb_row_inits[2].action_id, -3);
}

struct FakeUiMsg {
    char target[64] = {};
    char command[64] = {};
};

void test_keybind_panel_message_198_events() {
    std::fprintf(stderr, "198: forwards capture state and reset/custom defaults to core.keybind.panel_event\n");
    g_cap = Capture{};
    g_core_kb = CoreKeybindState{};

    ol::cr::Bindings b;
    for (const auto& entry : kAll) {
        if (entry.kind == OL_CR_BIND_FN) b.set_fn(entry.name, entry.fn);
        else b.set_const(entry.name, 16);
    }
    b.set_fn("core.fn.log", as_fn(&fake_log));
    b.set_fn("core.keybind.panel_event", as_fn(&fake_core_kb_panel_event));
    b.set_field("game.field.keybind_panel.rebind_action", static_cast<intptr_t>(offsetof(FakeKbPanel, rebind_action)));
    b.set_const("game.const.keybind_action_none", 0x45);
    b.set_field("game.field.ui_message.target", static_cast<intptr_t>(offsetof(FakeUiMsg, target)));
    b.set_field("game.field.ui_message.command", static_cast<intptr_t>(offsetof(FakeUiMsg, command)));
    b.set_const("game.const.ui_message_name_size", 64);

    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), b.get());

    auto fn198 = exports.find_by_ordinal<void(void*, const void*)>(198);
    CR_CHECK(fn198 != nullptr);

    FakeKbPanel panel;
    panel.rebind_action = -1;
    FakeUiMsg msg{};
    std::strcpy(msg.target, "KeyBindingPanelMessage");
    std::strcpy(msg.command, "ResetToClassicDefaults");
    fn198(&panel, &msg);
    CR_CHECK_EQ(g_core_kb.panel_events.size(), size_t{2});
    CR_CHECK_EQ(g_core_kb.panel_events[0].first, 1u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].first, 0u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].second, 1u);

    g_core_kb.panel_events.clear();
    panel.rebind_action = 0x45;
    std::strcpy(msg.command, "ResetToCustomDefaults");
    fn198(&panel, &msg);
    CR_CHECK_EQ(g_core_kb.panel_events.size(), size_t{2});
    CR_CHECK_EQ(g_core_kb.panel_events[0].first, 3u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].first, 0u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].second, 0u);

    g_core_kb.panel_events.clear();
    std::strcpy(msg.command, "SaveCustomDefaultsConfirm");
    fn198(&panel, &msg);
    CR_CHECK_EQ(g_core_kb.panel_events.size(), size_t{2});
    CR_CHECK_EQ(g_core_kb.panel_events[0].first, 2u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].first, 0u);

    g_core_kb.panel_events.clear();
    std::strcpy(msg.command, "DeleteCustomDefaultsConfirm");
    fn198(&panel, &msg);
    CR_CHECK_EQ(g_core_kb.panel_events.size(), size_t{2});
    CR_CHECK_EQ(g_core_kb.panel_events[0].first, 4u);
    CR_CHECK_EQ(g_core_kb.panel_events[1].first, 0u);

    g_core_kb.panel_events.clear();
    std::strcpy(msg.target, "OtherPanelMessage");
    std::strcpy(msg.command, "ResetToClassicDefaults");
    fn198(&panel, &msg);
    CR_CHECK_EQ(g_core_kb.panel_events.size(), size_t{1});
    CR_CHECK_EQ(g_core_kb.panel_events[0].first, 0u);
}

/* ── TCP/IP hosting ──────────────────────────────────────────────────── */

void test_listener_205() {
    std::fprintf(stderr, "205: method found at a byte offset in the manager's table\n");
    for (intptr_t offset : {intptr_t{0}, intptr_t{8}, intptr_t{16}, intptr_t{24}}) {
        Fixture f(nullptr, offset);
        FakeManager mgr{g_method_table, 0};
        int marker = 0;
        g_method_result = &marker;
        auto fn = f.get<void*(void*, uint16_t)>(205);
        CR_CHECK(fn(&mgr, 4000) == &marker);
        const int chosen = static_cast<int>(offset / 8);
        for (int i = 0; i < 4; ++i) CR_CHECK_EQ(g_method_hits[i], i == chosen ? 1 : 0);
        CR_CHECK_EQ(g_cap.a[0], u(&mgr));
        CR_CHECK_EQ(g_cap.a[1], uintptr_t{4000});
        CR_CHECK_EQ(mgr.payload, uint64_t{0});
        g_method_result = nullptr;
        CR_CHECK(fn(&mgr, 0xFFFF) == nullptr);
        CR_CHECK_EQ(g_cap.a[1], uintptr_t{0xFFFF});
    }
}

void test_listener_null_manager_205() {
    std::fprintf(stderr, "205: a null manager is refused without a call\n");
    Fixture f;
    CR_CHECK(f.get<void*(void*, uint16_t)>(205)(nullptr, 4000) == nullptr);
    FakeManager no_table{nullptr, 0};
    CR_CHECK(f.get<void*(void*, uint16_t)>(205)(&no_table, 4000) == nullptr);
    CR_CHECK_EQ(g_cap.calls, 0);
}

void test_join_206() {
    std::fprintf(stderr, "206: mode, host and port forwarded, session returned\n");
    Fixture f;
    auto fn = f.get<void*(int32_t, const char*, uint16_t)>(206);
    int session = 0;
    g_ptr_result = &session;
    const char host[] = "192.0.2.7";
    CR_CHECK(fn(0, host, 4000) == &session);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{0});
    CR_CHECK_EQ(g_cap.a[1], u(host));
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{4000});
    CR_CHECK(fn(2, nullptr, 0xFFFF) == &session);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{2});
    CR_CHECK_EQ(g_cap.a[1], uintptr_t{0});
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0xFFFF});
}

/* ── Multiplayer game panel ──────────────────────────────────────────── */

void test_mp_panel() {
    std::fprintf(stderr, "211, 213, 214: forwarded, panel memory untouched\n");
    Fixture f;
    unsigned char panel[64];
    std::memset(panel, 0x6C, sizeof(panel));
    unsigned char panel0[64];
    std::memcpy(panel0, panel, sizeof(panel));

    f.get<void(void*, bool)>(211)(panel, true);
    CR_CHECK_EQ(g_cap.a[0], u(panel));
    CR_CHECK_EQ(g_cap.a[1], uintptr_t{1});
    f.get<void(void*, bool)>(211)(panel, false);
    CR_CHECK_EQ(g_cap.a[1], uintptr_t{0});

    auto message = f.get<void(void*, const void*)>(213);
    int msgs[100];
    for (int& m : msgs) message(panel, &m);
    CR_CHECK_EQ(g_cap.calls, 102);
    CR_CHECK_EQ(g_cap.a[1], u(&msgs[99]));

    static const char text[] = "info";
    g_text_result = text;
    CR_CHECK(f.get<const char*(void*)>(214)(panel) == text);
    CR_CHECK_EQ(g_cap.a[0], u(panel));
    CR_CHECK(std::memcmp(panel0, panel, sizeof(panel)) == 0);
    CR_CHECK(g_log.empty());
}

void test_address_215() {
    std::fprintf(stderr, "215: forwarded when bound\n");
    Fixture f;
    char buf[32];
    std::memset(buf, 'x', sizeof(buf));
    int addr = 0;
    g_text_result = buf;
    CR_CHECK(f.get<const char*(char*, const void*)>(215)(buf, &addr) == buf);
    CR_CHECK_EQ(g_cap.a[0], u(buf));
    CR_CHECK_EQ(g_cap.a[1], u(&addr));
}

void test_address_unbound_215() {
    std::fprintf(stderr, "215: unbound gives one static empty string, buf alone, one log\n");
    Fixture f("game.fn.net_address_to_text");
    auto fn = f.get<const char*(char*, const void*)>(215);
    char buf[32];
    std::memset(buf, 'x', sizeof(buf));
    char before[32];
    std::memcpy(before, buf, sizeof(buf));
    int addr = 0;
    const char* first = fn(buf, &addr);
    CR_CHECK(first != nullptr);
    CR_CHECK(first && first[0] == '\0');
    CR_CHECK(first != buf);
    const char* second = fn(buf, nullptr);
    CR_CHECK(second == first);
    CR_CHECK(fn(nullptr, nullptr) == first);
    CR_CHECK(std::memcmp(before, buf, sizeof(buf)) == 0);
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK_EQ(g_log.size(), size_t{1});
    CR_CHECK(logged("game.fn.net_address_to_text"));
}

/* ── Required bindings unbound at call time ──────────────────────────── */

template <typename Sig, typename... A>
void expect_unbound(uint32_t ordinal, const char* binding, A... args) {
    Fixture f(binding);
    auto fn = f.get<Sig>(ordinal);
    using R = decltype(fn(args...));
    if constexpr (std::is_void_v<R>) {
        fn(args...);
    } else if constexpr (std::is_same_v<R, void*>) {
        CR_CHECK(fn(args...) == nullptr);
    } else if constexpr (std::is_pointer_v<R>) {
        R r = fn(args...);
        CR_CHECK(r != nullptr && r[0] == '\0');
    } else {
        CR_CHECK_EQ(fn(args...), R{});
    }
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK(logged(binding));
    CR_CHECK(logged("ERROR"));
}

void test_unbound_at_call() {
    std::fprintf(stderr, "required bindings unbound at call time: logged, neutral result, nothing forwarded\n");
    int p = 0, q = 0;
    FakeManager mgr{g_method_table, 0};
    expect_unbound<void(void*)>(197, "game.fn.keybind_panel_build_list", &p);
    expect_unbound<void(void*, const void*)>(198, "game.fn.keybind_panel_on_message", &p, &q);
    expect_unbound<bool(int32_t, int32_t, uint32_t, const char**)>(199, "game.fn.keybind_assign", 1, 0, 5u,
                                                                  static_cast<const char**>(nullptr));
    expect_unbound<bool(int32_t, int32_t)>(200, "game.fn.keybind_clear", 1, 0);
    expect_unbound<const char*(int32_t)>(201, "game.fn.keybind_action_name", 1);
    expect_unbound<const char*(int32_t, int32_t, bool)>(202, "game.fn.keybind_key_text", 1, 0, false);
    expect_unbound<bool(int32_t, int32_t)>(203, "game.fn.keybind_is_bound", 1, 0);
    expect_unbound<void*(void*, uint16_t)>(205, "game.const.server_manager.start_listener_slot", &mgr, uint16_t{4000});
    CR_CHECK_EQ(g_method_hits[0] + g_method_hits[1] + g_method_hits[2] + g_method_hits[3], 0);
    expect_unbound<void*(int32_t, const char*, uint16_t)>(206, "game.fn.net_client_session_start", 0, "h", uint16_t{4000});
    expect_unbound<void(void*, bool)>(211, "game.fn.mp_panel_refresh_password", &p, true);
    expect_unbound<void(void*, const void*)>(213, "game.fn.mp_panel_on_message", &p, &q);
    expect_unbound<const char*(void*)>(214, "game.fn.mp_panel_build_text", &p);
}

/* ── Exceptions never leave an export ────────────────────────────────── */

template <typename F>
bool no_throw(F&& call) {
    try {
        call();
    } catch (...) {
        return false;
    }
    return true;
}

void test_throwing_log_contained() {
    std::fprintf(stderr, "a throwing log sink: no exception leaves, the failure value comes back\n");
    int p = 0, q = 0;
    FakeManager mgr{g_method_table, 0};
    auto contained = [&](const char* binding, auto call) {
        Fixture f(binding);
        g_log_throws = true;
        CR_CHECK(no_throw([&] { call(f); }));
        CR_CHECK_EQ(g_cap.calls, 0);
    };
    contained("game.fn.keybind_panel_build_list", [&](Fixture& f) { f.get<void(void*)>(197)(&p); });
    contained("game.fn.keybind_panel_on_message", [&](Fixture& f) { f.get<void(void*, const void*)>(198)(&p, &q); });
    contained("game.fn.keybind_assign", [&](Fixture& f) {
        CR_CHECK(!f.get<bool(int32_t, int32_t, uint32_t, const char**)>(199)(1, 0, 5, nullptr));
    });
    contained("game.fn.keybind_clear", [&](Fixture& f) { CR_CHECK(!f.get<bool(int32_t, int32_t)>(200)(1, 0)); });
    contained("game.fn.keybind_action_name", [&](Fixture& f) {
        const char* r = f.get<const char*(int32_t)>(201)(1);
        CR_CHECK(r != nullptr && r[0] == '\0');
    });
    contained("game.fn.keybind_key_text", [&](Fixture& f) {
        const char* r = f.get<const char*(int32_t, int32_t, bool)>(202)(1, 0, false);
        CR_CHECK(r != nullptr && r[0] == '\0');
    });
    contained("game.fn.keybind_is_bound", [&](Fixture& f) { CR_CHECK(!f.get<bool(int32_t, int32_t)>(203)(1, 0)); });
    contained("game.const.server_manager.start_listener_slot",
              [&](Fixture& f) { CR_CHECK(f.get<void*(void*, uint16_t)>(205)(&mgr, 4000) == nullptr); });
    contained("game.fn.net_client_session_start", [&](Fixture& f) {
        CR_CHECK(f.get<void*(int32_t, const char*, uint16_t)>(206)(0, "h", 4000) == nullptr);
    });
    contained("game.fn.mp_panel_refresh_password", [&](Fixture& f) { f.get<void(void*, bool)>(211)(&p, true); });
    contained("game.fn.mp_panel_on_message", [&](Fixture& f) { f.get<void(void*, const void*)>(213)(&p, &q); });
    contained("game.fn.mp_panel_build_text", [&](Fixture& f) {
        const char* r = f.get<const char*(void*)>(214)(&p);
        CR_CHECK(r != nullptr && r[0] == '\0');
    });
    contained("game.fn.net_address_to_text", [&](Fixture& f) {
        char buf[8] = {};
        const char* r = f.get<const char*(char*, const void*)>(215)(buf, &q);
        CR_CHECK(r != nullptr && r[0] == '\0');
    });
}

void test_throwing_game_routine_contained() {
    std::fprintf(stderr, "a throwing game routine: no exception leaves, the failure value comes back\n");
    Fixture f;
    int p = 0;
    g_game_throws = true;
    CR_CHECK(no_throw([&] { f.get<void(void*)>(197)(&p); }));
    const char* name = reinterpret_cast<const char*>(uintptr_t{1});
    CR_CHECK(no_throw([&] { name = f.get<const char*(int32_t)>(201)(1); }));
    CR_CHECK(name != nullptr && name[0] == '\0');
}

void test_address_unbound_concurrent_215() {
    std::fprintf(stderr, "215: unbound warns once across threads and always returns the same empty string\n");
    Fixture f("game.fn.net_address_to_text");
    auto fn = f.get<const char*(char*, const void*)>(215);
    std::atomic<bool> go{false};
    std::atomic<int> wrong{0};
    const char* first = fn(nullptr, nullptr);
    g_log.clear();
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&] {
            while (!go.load()) {
            }
            for (int i = 0; i < 200; ++i)
                if (fn(nullptr, nullptr) != first) ++wrong;
        });
    go.store(true);
    for (auto& th : threads) th.join();
    CR_CHECK_EQ(wrong.load(), 0);
    CR_CHECK(g_log.empty());
}

} // namespace

/* ── 222: renderer warning ───────────────────────────────────────────── */

void test_renderer_warning_222() {
    std::fprintf(stderr, "222: the mesh name and plane index reach the game's logger at warning level\n");
    Fixture f;
    auto fn = f.get<void(const char*, int32_t)>(222);
    fn("Moor", 7);
    CR_CHECK_EQ(g_logmsg.calls, 1);
    CR_CHECK_EQ(g_logmsg.level, 4);
    CR_CHECK(g_logmsg.text.find("plane 7") != std::string::npos);
    CR_CHECK(g_logmsg.text.find("'Moor'") != std::string::npos);
    CR_CHECK(g_logmsg.text.find("smaller than the minimum size") != std::string::npos);
    fn("Fen", -2);
    CR_CHECK_EQ(g_logmsg.calls, 2);
    CR_CHECK(g_logmsg.text.find("plane -2") != std::string::npos);
    CR_CHECK(g_logmsg.text.find("'Fen'") != std::string::npos);
    fn(nullptr, 0);
    CR_CHECK_EQ(g_logmsg.calls, 3);
    CR_CHECK(g_logmsg.text.find("'(null)'") != std::string::npos);
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK(g_log.empty());
}

void test_renderer_warning_unbound_222() {
    std::fprintf(stderr, "222: without a logger it is a silent no-op\n");
    Fixture f("game.fn.log_message");
    auto fn = f.get<void(const char*, int32_t)>(222);
    fn("Moor", 7);
    fn(nullptr, 1);
    CR_CHECK_EQ(g_logmsg.calls, 0);
    CR_CHECK(g_log.empty());
}

void test_renderer_warning_throwing_logger_222() {
    std::fprintf(stderr, "222: a throwing game logger does not escape\n");
    Fixture f;
    g_game_throws = true;
    f.get<void(const char*, int32_t)>(222)("Moor", 7);
    CR_CHECK_EQ(g_logmsg.calls, 0);
}

/* ── The recorded caller is the game's call site, not the export ─────── */

#if defined(_MSC_VER)
#define CR_NOINLINE __declspec(noinline)
#else
#define CR_NOINLINE __attribute__((noinline))
#endif

volatile uintptr_t g_sink = 0;
const void* g_anchor = nullptr;

CR_NOINLINE const void* where_called_from() { return OL_CR_RETURN_ADDRESS(); }

/* Stands in for the game's call site; the anchor is an address in the same function, a few bytes after the call. */
CR_NOINLINE const char* synthetic_caller_215(const char* (*fn)(char*, const void*), char* buf, const void* addr) {
    const char* const text = fn(buf, addr);
    g_anchor = where_called_from();
    g_sink = u(text);
    return text;
}

/* The caller column reads "module+0xOFFSET"; two rows of one module give the distance between their addresses. */
bool caller_offset(const std::string& line, uintptr_t& offset) {
    const size_t plus = line.find("+0x");
    if (plus == std::string::npos) return false;
    offset = static_cast<uintptr_t>(std::stoull(line.substr(plus + 3), nullptr, 16));
    return true;
}

void test_address_unbound_caller_215() {
    std::fprintf(stderr, "215: the unbound-address record names the caller of the export\n");
    const auto path = std::filesystem::current_path() / "p3_record.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));
    Fixture f("game.fn.net_address_to_text");
    auto fn = f.get<const char*(char*, const void*)>(215);
    char buf[64] = {};
    int addr = 0;
    (void)synthetic_caller_215(fn, buf, &addr);
    (void)synthetic_caller_215(fn, buf, &addr);
    (void)ol_cr_record(1, OL_CR_KIND_UNBOUND, "p3 anchor", g_anchor);
    ol_cr_record_close();

    std::ifstream in(path);
    std::string line, unbound, anchor_row;
    while (std::getline(in, line)) {
        if (line.rfind("215\t", 0) == 0 && line.find("net_address_to_text") != std::string::npos) unbound = line;
        if (line.find("p3 anchor") != std::string::npos) anchor_row = line;
    }
    uintptr_t at_unbound = 0, at_anchor = 0;
    CR_CHECK(caller_offset(unbound, at_unbound));
    CR_CHECK(caller_offset(anchor_row, at_anchor));
    /* The warning is once-only, so the row has one hit, a few bytes before the anchor in the same function. */
    CR_CHECK(unbound.rfind("215\t1\t", 0) == 0);
    CR_CHECK(at_anchor > at_unbound);
    CR_CHECK(at_anchor - at_unbound < 128);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

int main() {
    test_assert_report_107();
    test_debug_no_ops();
    test_no_binding_needed();
    test_keybind_panel();
    test_keybind_assign_199();
    test_keybind_clear_and_is_bound();
    test_keybind_text();
    test_keybind_plugin_routing_199_203();
    test_keybind_panel_build_list_197_plugins();
    test_keybind_panel_message_198_events();
    test_listener_205();
    test_listener_null_manager_205();
    test_join_206();
    test_mp_panel();
    test_address_215();
    test_address_unbound_215();
    test_unbound_at_call();
    test_throwing_log_contained();
    test_throwing_game_routine_contained();
    test_address_unbound_concurrent_215();
    test_renderer_warning_222();
    test_renderer_warning_unbound_222();
    test_renderer_warning_throwing_logger_222();
    test_address_unbound_caller_215();

    std::fprintf(stderr, "\n%d/%d passed\n", cr_test::g_tests_run - cr_test::g_tests_failed, cr_test::g_tests_run);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
