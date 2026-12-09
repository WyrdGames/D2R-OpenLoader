/*
 * test_frontend.cpp — Synthetic test vectors for the frontend exports
 * (Group 09, 22 vectors from the spec).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "frontend.h"

#include <cstdio>
#include <cstring>

/* ── Fakegame structures ────────────────────────────────────────────── */

struct FakeCharRef {
    uint32_t kind;
    uint32_t index;
};

struct FakeCharEntry {
    char     name[256];
    uint32_t source;
    uint32_t _pad0;
    intptr_t tag;
    uint32_t progress_flags;
    uint32_t mode;
};

struct FakeVector {
    FakeCharEntry** data;
    uint32_t        count;
};

struct FakePanel {
    uint8_t active;
};

struct FakeSelection {
    FakeCharRef ref;
    bool        valid;
};

static_assert(sizeof(FakeCharRef) <= OL_CR_FRONTEND_REF_MAX,
              "FakeCharRef must fit in ref buffer");

/* ── Test state ─────────────────────────────────────────────────────── */

namespace ts {
    static FakeVector char_list = {};
    static FakeCharEntry* char_ptrs[16] = {};

    static FakeCharEntry* resolve_record = nullptr;
    static uint8_t  resolve_status = 0;
    static int      resolve_calls  = 0;
    static char resolve_last_hint[256] = {};

    static uint32_t check_issues   = 0;
    static uint8_t  check_sidecar  = 0;
    static int      check_calls    = 0;

    static int      orig_prepare_calls = 0;
    static const void* orig_prepare_last_ref = nullptr;
    static uint8_t  orig_prepare_last_ref_data[OL_CR_FRONTEND_REF_MAX] = {};
    static int      orig_launch_calls  = 0;
    static uint32_t orig_launch_last_la = 0;
    static const void* orig_launch_last_ref = nullptr;
    static uint8_t  orig_launch_last_ref_data[OL_CR_FRONTEND_REF_MAX] = {};
    static int      orig_sel_calls     = 0;
    static uint64_t orig_sel_last_arg  = 0;
    static uint32_t orig_sel_last_la   = 0;

    static int      arm_calls          = 0;
    static int      session_reset_calls = 0;
    static int      session_stop_calls  = 0;
    static int      trace_event_calls   = 0;
    static int      trace_end_calls     = 0;

    static int      log_calls = 0;
    static char     last_log_level[32]  = {};
    static char     last_log_text[512]  = {};
    static bool     devlog_char_env     = false;

    static int      select_char_calls    = 0;
    static int32_t  select_char_last_idx = -1;

    static FakeSelection selection = {};

    static FakePanel panel = {};
    static int  dummy_root_ui = 1;
    static void* root_ui = nullptr;
    static bool diff_panel_active_flag = false;

    static int  msg_post_calls = 0;
    static char msg_last_target[256]  = {};
    static char msg_last_command[256] = {};
    static char msg_last_arg[256]     = {};

    static const char* string_lookup_result = nullptr;

    static bool warning_fill_ok     = true;
    static int  warning_fill_calls  = 0;
    static int  warning_reset_calls = 0;
    static char warn_fill_btn_continue[256] = {};
    static char warn_fill_btn_cancel[256]   = {};

    static bool orig_prepare_activates_panel = false;
}

/* ── Stub functions ─────────────────────────────────────────────────── */

static void* fake_char_at(const void* ref) {
    FakeCharRef cr;
    std::memcpy(&cr, ref, sizeof(cr));
    if (cr.kind != 1) return nullptr;
    if (cr.index >= ts::char_list.count) return nullptr;
    return ts::char_list.data[cr.index];
}

static void fake_resolve(const void* ref, const char* hint,
                         const char* /*label*/,
                         ol_cr_charenv_resolve_result_t* out) {
    ++ts::resolve_calls;
    if (hint) {
        std::strncpy(ts::resolve_last_hint, hint,
                     sizeof(ts::resolve_last_hint) - 1);
        ts::resolve_last_hint[sizeof(ts::resolve_last_hint) - 1] = '\0';
    } else {
        ts::resolve_last_hint[0] = '\0';
    }
    std::memset(out, 0, sizeof(*out));
    std::memcpy(out->ref, ref, sizeof(FakeCharRef));
    out->record = ts::resolve_record;
    out->status = ts::resolve_status;
}

static void fake_check(const void* /*record*/,
                       ol_cr_charenv_check_result_t* out) {
    ++ts::check_calls;
    out->sidecar_status = ts::check_sidecar;
    out->issues = ts::check_issues;
}

static void fake_arm(const void* /*record*/) { ++ts::arm_calls; }

static void fake_session_reset() { ++ts::session_reset_calls; }
static void fake_session_stop()  { ++ts::session_stop_calls;  }

static void fake_trace_event(const char* /*l*/, const char* /*t*/) {
    ++ts::trace_event_calls;
}

static void fake_trace_end() { ++ts::trace_end_calls; }

static void fake_log(const char* level, const char* text) {
    ++ts::log_calls;
    std::strncpy(ts::last_log_level, level, sizeof(ts::last_log_level) - 1);
    ts::last_log_level[sizeof(ts::last_log_level) - 1] = '\0';
    std::strncpy(ts::last_log_text, text, sizeof(ts::last_log_text) - 1);
    ts::last_log_text[sizeof(ts::last_log_text) - 1] = '\0';
}

static bool fake_devlog(const char* cat) {
    if (std::strcmp(cat, "character_environment") == 0)
        return ts::devlog_char_env;
    return false;
}

static void fake_orig_prepare(const void* ref) {
    ++ts::orig_prepare_calls;
    ts::orig_prepare_last_ref = ref;
    if (ref)
        std::memcpy(ts::orig_prepare_last_ref_data, ref, sizeof(FakeCharRef));
    if (ts::orig_prepare_activates_panel) {
        ts::diff_panel_active_flag = true;
        ts::panel.active = 1;
        ts::root_ui = &ts::dummy_root_ui;
    }
}

static void fake_orig_launch(uint32_t la, const void* ref) {
    ++ts::orig_launch_calls;
    ts::orig_launch_last_la = la;
    ts::orig_launch_last_ref = ref;
    if (ref)
        std::memcpy(ts::orig_launch_last_ref_data, ref, sizeof(FakeCharRef));
}

static void fake_orig_sel(uint64_t a, uint32_t la) {
    ++ts::orig_sel_calls;
    ts::orig_sel_last_arg = a;
    ts::orig_sel_last_la  = la;
}

static void fake_select_char(int32_t idx) {
    ++ts::select_char_calls;
    ts::select_char_last_idx = idx;
}

static void fake_get_selected(void* out) {
    std::memcpy(out, &ts::selection, sizeof(ts::selection));
}

static void* fake_find_panel(void* /*root*/, const char* name) {
    if (ts::diff_panel_active_flag
        && std::strcmp(name, "CharacterDifficultyModal") == 0)
        return &ts::panel;
    return nullptr;
}

static void fake_msg_init(void* m) { std::memset(m, 0, 256); }

static void fake_msg_target(void* /*m*/, const char* t) {
    std::strncpy(ts::msg_last_target, t, sizeof(ts::msg_last_target) - 1);
    ts::msg_last_target[sizeof(ts::msg_last_target) - 1] = '\0';
}

static void fake_msg_command(void* /*m*/, const char* c) {
    std::strncpy(ts::msg_last_command, c, sizeof(ts::msg_last_command) - 1);
    ts::msg_last_command[sizeof(ts::msg_last_command) - 1] = '\0';
}

static void fake_msg_arg(void* /*m*/, const char* a) {
    std::strncpy(ts::msg_last_arg, a, sizeof(ts::msg_last_arg) - 1);
    ts::msg_last_arg[sizeof(ts::msg_last_arg) - 1] = '\0';
}

static void fake_msg_post(void* /*m*/) { ++ts::msg_post_calls; }

static const char* fake_string_lookup(const char* /*domain*/,
                                      const char* /*key*/,
                                      bool /*fallback*/) {
    return ts::string_lookup_result;
}

static bool fake_warn_fill(const void* /*record*/,
                           const ol_cr_charenv_check_result_t* /*chk*/,
                           const char* btn_cont, const char* btn_canc) {
    ++ts::warning_fill_calls;
    std::strncpy(ts::warn_fill_btn_continue, btn_cont ? btn_cont : "",
                 sizeof(ts::warn_fill_btn_continue) - 1);
    ts::warn_fill_btn_continue[sizeof(ts::warn_fill_btn_continue) - 1] = '\0';
    std::strncpy(ts::warn_fill_btn_cancel, btn_canc ? btn_canc : "",
                 sizeof(ts::warn_fill_btn_cancel) - 1);
    ts::warn_fill_btn_cancel[sizeof(ts::warn_fill_btn_cancel) - 1] = '\0';
    return ts::warning_fill_ok;
}

static void fake_warn_reset() { ++ts::warning_reset_calls; }

/* ── Binding setup ──────────────────────────────────────────────────── */

static const char* missing_str = nullptr;

static void setup_bindings(ol::cr::Bindings& b) {
    using V = void(*)(void);
    b.set_fn("game.fn.original_"
             "PrepareFrontendCharacterLaunchWithEnvironmentWarning",
             reinterpret_cast<V>(fake_orig_prepare));
    b.set_fn("game.fn.original_"
             "LaunchFrontendCharacterWithEnvironmentWarning",
             reinterpret_cast<V>(fake_orig_launch));
    b.set_fn("game.fn.original_"
             "LaunchSelectedFrontendCharacterWithEnvironmentWarning",
             reinterpret_cast<V>(fake_orig_sel));
    b.set_fn("game.fn.frontend_character_at",
             reinterpret_cast<V>(fake_char_at));
    b.set_fn("game.fn.frontend_select_character",
             reinterpret_cast<V>(fake_select_char));
    b.set_fn("game.fn.frontend_get_selected",
             reinterpret_cast<V>(fake_get_selected));
    b.set_fn("game.fn.ui_find_panel",
             reinterpret_cast<V>(fake_find_panel));
    b.set_fn("game.fn.ui_message_init",
             reinterpret_cast<V>(fake_msg_init));
    b.set_fn("game.fn.ui_message_set_target",
             reinterpret_cast<V>(fake_msg_target));
    b.set_fn("game.fn.ui_message_set_command",
             reinterpret_cast<V>(fake_msg_command));
    b.set_fn("game.fn.ui_message_set_argument",
             reinterpret_cast<V>(fake_msg_arg));
    b.set_fn("game.fn.ui_message_post",
             reinterpret_cast<V>(fake_msg_post));
    b.set_fn("game.fn.string_lookup_by_key",
             reinterpret_cast<V>(fake_string_lookup));

    b.set_var("game.var.frontend_character_list", &ts::char_list);
    b.set_var("game.var.root_ui", &ts::root_ui);
    b.set_var("game.var.missing_string_text", &missing_str);

    b.set_field("game.field.char_ref.kind",
                static_cast<intptr_t>(offsetof(FakeCharRef, kind)));
    b.set_field("game.field.char_ref.index",
                static_cast<intptr_t>(offsetof(FakeCharRef, index)));
    b.set_field("game.field.frontend_character.name",
                static_cast<intptr_t>(offsetof(FakeCharEntry, name)));
    b.set_field("game.field.frontend_character.source",
                static_cast<intptr_t>(offsetof(FakeCharEntry, source)));
    b.set_field("game.field.frontend_character.tag",
                static_cast<intptr_t>(offsetof(FakeCharEntry, tag)));
    b.set_field("game.field.frontend_character.progress_flags",
                static_cast<intptr_t>(offsetof(FakeCharEntry, progress_flags)));
    b.set_field("game.field.frontend_character.mode",
                static_cast<intptr_t>(offsetof(FakeCharEntry, mode)));
    b.set_field("game.field.frontend_selection.ref",
                static_cast<intptr_t>(offsetof(FakeSelection, ref)));
    b.set_field("game.field.frontend_selection.valid",
                static_cast<intptr_t>(offsetof(FakeSelection, valid)));
    b.set_field("game.field.panel.active",
                static_cast<intptr_t>(offsetof(FakePanel, active)));
    b.set_field("game.field.vector.data",
                static_cast<intptr_t>(offsetof(FakeVector, data)));
    b.set_field("game.field.vector.count",
                static_cast<intptr_t>(offsetof(FakeVector, count)));

    b.set_const("game.const.char_ref_size",
                static_cast<intptr_t>(sizeof(FakeCharRef)));
    b.set_const("game.const.char_ref_kind_list", 1);
    b.set_const("game.const.progress_difficulty_mask", 31);
    b.set_const("game.const.progress_difficulty_choice_classic", 4);
    b.set_const("game.const.progress_difficulty_choice_other", 5);
    b.set_const("game.const.frontend_mode_classic", 1);

    b.set_fn("charenv.resolve", reinterpret_cast<V>(fake_resolve));
    b.set_fn("charenv.check",   reinterpret_cast<V>(fake_check));
    b.set_fn("saves.arm_character_backups",
             reinterpret_cast<V>(fake_arm));
    b.set_fn("session.reset_launch_staging",
             reinterpret_cast<V>(fake_session_reset));
    b.set_fn("session.stop_hosting_and_reset",
             reinterpret_cast<V>(fake_session_stop));
    b.set_fn("trace.event", reinterpret_cast<V>(fake_trace_event));
    b.set_fn("trace.end",   reinterpret_cast<V>(fake_trace_end));
    b.set_fn("d2rloader.log",    reinterpret_cast<V>(fake_log));
    b.set_fn("d2rloader.devlog", reinterpret_cast<V>(fake_devlog));
    b.set_fn("warning.fill_content",
             reinterpret_cast<V>(fake_warn_fill));
    b.set_fn("warning.reset_content",
             reinterpret_cast<V>(fake_warn_reset));
}

/* ── Reset between tests ────────────────────────────────────────────── */

static void reset() {
    ts::char_list = {};
    std::memset(ts::char_ptrs, 0, sizeof(ts::char_ptrs));
    ts::resolve_record    = nullptr;
    ts::resolve_status    = 0;
    ts::resolve_calls     = 0;
    std::memset(ts::resolve_last_hint, 0, sizeof(ts::resolve_last_hint));
    ts::check_issues      = 0;
    ts::check_sidecar     = 0;
    ts::check_calls       = 0;
    ts::orig_prepare_calls = 0;
    ts::orig_prepare_last_ref = nullptr;
    std::memset(ts::orig_prepare_last_ref_data, 0,
                sizeof(ts::orig_prepare_last_ref_data));
    ts::orig_launch_calls  = 0;
    ts::orig_launch_last_la = 0;
    ts::orig_launch_last_ref = nullptr;
    std::memset(ts::orig_launch_last_ref_data, 0,
                sizeof(ts::orig_launch_last_ref_data));
    ts::orig_sel_calls     = 0;
    ts::orig_sel_last_arg  = 0;
    ts::orig_sel_last_la   = 0;
    ts::arm_calls          = 0;
    ts::session_reset_calls = 0;
    ts::session_stop_calls  = 0;
    ts::trace_event_calls   = 0;
    ts::trace_end_calls     = 0;
    ts::log_calls           = 0;
    std::memset(ts::last_log_level, 0, sizeof(ts::last_log_level));
    std::memset(ts::last_log_text, 0, sizeof(ts::last_log_text));
    ts::devlog_char_env      = true;
    ts::select_char_calls    = 0;
    ts::select_char_last_idx = -1;
    ts::selection = {};
    ts::panel = {};
    ts::root_ui = &ts::dummy_root_ui;
    ts::diff_panel_active_flag = false;
    ts::msg_post_calls = 0;
    std::memset(ts::msg_last_target, 0, sizeof(ts::msg_last_target));
    std::memset(ts::msg_last_command, 0, sizeof(ts::msg_last_command));
    std::memset(ts::msg_last_arg, 0, sizeof(ts::msg_last_arg));
    ts::string_lookup_result = nullptr;
    ts::warning_fill_ok     = true;
    ts::warning_fill_calls  = 0;
    ts::warning_reset_calls = 0;
    std::memset(ts::warn_fill_btn_continue, 0,
                sizeof(ts::warn_fill_btn_continue));
    std::memset(ts::warn_fill_btn_cancel, 0,
                sizeof(ts::warn_fill_btn_cancel));
    ts::orig_prepare_activates_panel = false;
    ol_cr_frontend_reset_state();
}

/* ── Helper: make a FakeCharEntry ───────────────────────────────────── */

static FakeCharEntry make_entry(const char* name, uint32_t source,
                                intptr_t tag, uint32_t progress,
                                uint32_t mode) {
    FakeCharEntry e = {};
    std::strncpy(e.name, name, 255);
    e.source = source;
    e.tag    = tag;
    e.progress_flags = progress;
    e.mode   = mode;
    return e;
}

static void set_list(FakeCharEntry** ptrs, uint32_t count) {
    ts::char_list.data  = ptrs;
    ts::char_list.count = count;
}

/* ── Globals ────────────────────────────────────────────────────────── */

static ol::cr::Bindings    g_bindings;
static ol::cr::ExportTable g_exports;

static void (*g_prepare)(void*)                      = nullptr;
static bool (*g_launch)(uint32_t, void*)             = nullptr;
static void (*g_launch_sel)(uint64_t, uint32_t)      = nullptr;

/* ── V1: prepare(null) → no-character-index, no orig ────────────────── */

static void test_v1() {
    reset();
    g_prepare(nullptr);
    CR_CHECK(std::strstr(ts::last_log_text, "route=prepare") != nullptr);
    CR_CHECK(std::strstr(ts::last_log_text, "result=no-character-index")
             != nullptr);
    CR_CHECK_EQ(ts::orig_prepare_calls, 0);
}

/* ── V2: prepare + difficulty → orig, Pending set, panel open ───────── */

static void test_v2() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 5, 2);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::orig_prepare_activates_panel = true;

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK_EQ(ts::orig_prepare_calls, 1);
    CR_CHECK_EQ(ts::orig_prepare_last_ref,
                static_cast<const void*>(&ref));
    auto* p = ol_cr_frontend_get_pending();
    CR_CHECK_EQ(p->route, uint8_t{1});
    CR_CHECK(std::strncmp(p->name, "Ann", 256) == 0);
    CR_CHECK(ol_cr_frontend_get_difficulty_panel_open());
}

/* ── V3: prepare + difficulty, panel does NOT open → Pending cleared ── */

static void test_v3() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 5, 2);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::orig_prepare_activates_panel = false;

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK_EQ(ts::orig_prepare_calls, 1);
    auto* p = ol_cr_frontend_get_pending();
    CR_CHECK_EQ(p->route, uint8_t{0});
    CR_CHECK(!ol_cr_frontend_get_difficulty_panel_open());
}

/* ── V4: prepare, resolve usable, issues 3 → arm, orig ─────────────── */

static void test_v4() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 3;

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK(ts::arm_calls > 0);
    CR_CHECK_EQ(ts::orig_prepare_calls, 1);
    FakeCharRef v4_got;
    std::memcpy(&v4_got, ts::orig_prepare_last_ref_data, sizeof(v4_got));
    CR_CHECK_EQ(v4_got.kind, 1u);
    CR_CHECK_EQ(v4_got.index, 0u);
    CR_CHECK_EQ(ts::msg_post_calls, 0);
}

/* ── V5: prepare, resolve usable, issues 32 → Warning.route 1, msg ── */

static void test_v5() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 32;

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK_EQ(ts::orig_prepare_calls, 0);
    auto* w = ol_cr_frontend_get_warning();
    CR_CHECK_EQ(w->route, uint8_t{1});
    CR_CHECK_EQ(ts::msg_post_calls, 1);
    CR_CHECK(std::strcmp(ts::msg_last_target, "PanelManager") == 0);
    CR_CHECK(std::strcmp(ts::msg_last_command, "OpenPanel") == 0);
    CR_CHECK(std::strcmp(ts::msg_last_arg,
        "D2RLoaderCharacterEnvironmentWarningModal") == 0);
    CR_CHECK(std::strcmp(ts::warn_fill_btn_continue, "") == 0);
    CR_CHECK(std::strcmp(ts::warn_fill_btn_cancel, "") == 0);
}

/* ── V6: prepare, resolve not usable, ref kind 1 → no orig ─────────── */

static void test_v6() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = nullptr;
    ts::resolve_status = 3;

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK(std::strstr(ts::last_log_text, "result=record-not-found")
             != nullptr);
    CR_CHECK_EQ(ts::orig_prepare_calls, 0);
}

/* ── V7: prepare, resolve not usable, ref kind 2 → orig(ref) ───────── */

static void test_v7() {
    reset();
    ts::resolve_record = nullptr;
    ts::resolve_status = 3;

    FakeCharRef ref = {2, 0};
    g_prepare(&ref);

    CR_CHECK(std::strstr(ts::last_log_text, "result=record-not-found")
             != nullptr);
    CR_CHECK_EQ(ts::orig_prepare_calls, 1);
    CR_CHECK_EQ(ts::orig_prepare_last_ref,
                static_cast<const void*>(&ref));
}

/* ── V8: direct, no pending, null ref → false ───────────────────────── */

static void test_v8() {
    reset();
    bool r = g_launch(7, nullptr);
    CR_CHECK(!r);
    CR_CHECK(std::strstr(ts::last_log_text, "result=no-character-index")
             != nullptr);
}

/* ── V9: direct, no pending, issues 0 → true, orig(7, &R.ref) ──────── */

static void test_v9() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 0;

    FakeCharRef ref = {1, 0};
    bool r = g_launch(7, &ref);

    CR_CHECK(r);
    CR_CHECK_EQ(ts::orig_launch_calls, 1);
    CR_CHECK_EQ(ts::orig_launch_last_la, 7u);
}

/* ── V10: direct, no pending, issues 64 → true, Warning route 2 la 44 */

static void test_v10() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 64;

    FakeCharRef ref = {1, 0};
    bool r = g_launch(300, &ref);

    CR_CHECK(r);
    CR_CHECK_EQ(ts::orig_launch_calls, 0);
    auto* w = ol_cr_frontend_get_warning();
    CR_CHECK_EQ(w->route, uint8_t{2});
    CR_CHECK_EQ(w->launchArg, 44u);
}

/* ── V11: direct, pending Bob@0, list [Ann, bob] → select(1) ───────── */

static void test_v11() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    FakeCharEntry bob = make_entry("bob", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    ts::char_ptrs[1] = &bob;
    set_list(ts::char_ptrs, 2);

    ts::resolve_record = &bob;
    ts::resolve_status = 0;
    ts::check_issues   = 0;

    ol_cr_frontend_launch_ctx_t pend = {};
    pend.route = 1;
    FakeCharRef pref = {1, 0};
    std::memcpy(pend.ref, &pref, sizeof(pref));
    std::strncpy(pend.name, "Bob", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_pending())[0] = pend;

    FakeCharRef dummy = {1, 99};
    g_launch(7, &dummy);

    CR_CHECK_EQ(ts::select_char_calls, 1);
    CR_CHECK_EQ(ts::select_char_last_idx, 1);
    CR_CHECK(std::strcmp(ts::resolve_last_hint, "Bob") == 0);
}

/* ── V12: direct, pending Bob, list [Ann] → false, WARN, abort ──────── */

static void test_v12() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);

    ol_cr_frontend_launch_ctx_t pend = {};
    pend.route = 1;
    FakeCharRef pref = {1, 0};
    std::memcpy(pend.ref, &pref, sizeof(pref));
    std::strncpy(pend.name, "Bob", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_pending())[0] = pend;

    bool r = g_launch(7, nullptr);

    CR_CHECK(!r);
    CR_CHECK(std::strstr(ts::last_log_text,
        "character chosen before difficulty selection") != nullptr);
    CR_CHECK(ol_cr_frontend_get_refresh_requested());
}

/* ── V13: direct, Approved matches → true, orig, no check ──────────── */

static void test_v13() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 64;

    ol_cr_frontend_launch_ctx_t appr = {};
    appr.route = 2;
    FakeCharRef aref = {1, 0};
    std::memcpy(appr.ref, &aref, sizeof(aref));
    std::strncpy(appr.name, "Ann", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_approved())[0] = appr;

    FakeCharRef ref = {1, 0};
    bool r = g_launch(7, &ref);

    CR_CHECK(r);
    CR_CHECK_EQ(ts::orig_launch_calls, 1);
    CR_CHECK_EQ(ts::check_calls, 0);
}

/* ── V14: direct, no pending, not usable, kind 2 → true, orig ──────── */

static void test_v14() {
    reset();
    ts::resolve_record = nullptr;
    ts::resolve_status = 3;

    FakeCharRef ref = {2, 5};
    bool r = g_launch(7, &ref);

    CR_CHECK(r);
    CR_CHECK_EQ(ts::orig_launch_calls, 1);
    CR_CHECK_EQ(ts::orig_launch_last_la, 7u);
    CR_CHECK_EQ(ts::orig_launch_last_ref,
                static_cast<const void*>(&ref));
}

/* ── V15: selected, no pending, no selection → orig(A, 9) ──────────── */

static void test_v15() {
    reset();
    ts::selection.valid = false;

    g_launch_sel(0xAA, 9);

    CR_CHECK(std::strstr(ts::last_log_text,
        "result=no-selected-character") != nullptr);
    CR_CHECK_EQ(ts::orig_sel_calls, 1);
    CR_CHECK_EQ(ts::orig_sel_last_arg, uint64_t{0xAA});
    CR_CHECK_EQ(ts::orig_sel_last_la, 9u);
}

/* ── V16: selected, selection ref{1,2}, issues 0 → arm, orig(A, 9) ── */

static void test_v16() {
    reset();
    FakeCharEntry cc = make_entry("CC", 0, 0, 0, 0);
    ts::char_ptrs[0] = nullptr;
    ts::char_ptrs[1] = nullptr;
    ts::char_ptrs[2] = &cc;
    set_list(ts::char_ptrs, 3);
    ts::resolve_record = &cc;
    ts::resolve_status = 0;
    ts::check_issues   = 0;
    ts::selection.ref  = {1, 2};
    ts::selection.valid = true;

    g_launch_sel(0xAA, 9);

    CR_CHECK(ts::arm_calls > 0);
    CR_CHECK_EQ(ts::orig_sel_calls, 1);
    CR_CHECK_EQ(ts::orig_sel_last_arg, uint64_t{0xAA});
    CR_CHECK_EQ(ts::orig_sel_last_la, 9u);
}

/* ── V17: selected, selection, issues 32 → Warning route 3 ─────────── */

static void test_v17() {
    reset();
    FakeCharEntry cc = make_entry("CC", 0, 0, 0, 0);
    ts::char_ptrs[0] = &cc;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &cc;
    ts::resolve_status = 0;
    ts::check_issues   = 32;
    ts::selection.ref  = {1, 0};
    ts::selection.valid = true;

    g_launch_sel(0xAA, 9);

    auto* w = ol_cr_frontend_get_warning();
    CR_CHECK_EQ(w->route, uint8_t{3});
    CR_CHECK_EQ(w->arg, uint64_t{0xAA});
    CR_CHECK_EQ(w->launchArg, 9u);
    CR_CHECK_EQ(ts::orig_sel_calls, 0);
}

/* ── V18: Continue, Warning route 3 → orig selected(A, 9) ──────────── */

static void test_v18() {
    reset();
    FakeCharEntry cc = make_entry("CC", 0, 0, 0, 0);
    ts::resolve_record = &cc;
    ts::resolve_status = 0;

    ol_cr_frontend_launch_ctx_t w = {};
    w.route = 3;
    w.arg   = 0xAA;
    w.launchArg = 9;
    FakeCharRef wr = {1, 0};
    std::memcpy(w.ref, &wr, sizeof(wr));
    std::strncpy(w.name, "CC", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_warning())[0] = w;

    ol_cr_frontend_on_continue();

    CR_CHECK_EQ(ts::orig_sel_calls, 1);
    CR_CHECK_EQ(ts::orig_sel_last_arg, uint64_t{0xAA});
    CR_CHECK_EQ(ts::orig_sel_last_la, 9u);
    auto* ww = ol_cr_frontend_get_warning();
    CR_CHECK_EQ(ww->route, uint8_t{0});
}

/* ── V19: Continue, Warning empty → WARN no pending ─────────────────── */

static void test_v19() {
    reset();
    ol_cr_frontend_on_continue();

    CR_CHECK(std::strstr(ts::last_log_text,
        "no character load was pending") != nullptr);
}

/* ── V20: Continue, Warning route 1, panel active → Approved kept ──── */

static void test_v20() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 5, 2);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;

    ts::orig_prepare_activates_panel = true;

    ol_cr_frontend_launch_ctx_t w = {};
    w.route = 1;
    FakeCharRef wr = {1, 0};
    std::memcpy(w.ref, &wr, sizeof(wr));
    std::strncpy(w.name, "Ann", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_warning())[0] = w;

    ol_cr_frontend_on_continue();

    CR_CHECK_EQ(ts::orig_prepare_calls, 1);
    auto* ap = ol_cr_frontend_get_approved();
    CR_CHECK_EQ(ap->route, uint8_t{1});
}

/* ── V21: Cancel, Warning route 2, Ann@0 → select(0), Remembered ──── */

static void test_v21() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);

    ol_cr_frontend_launch_ctx_t w = {};
    w.route = 2;
    FakeCharRef wr = {1, 0};
    std::memcpy(w.ref, &wr, sizeof(wr));
    std::strncpy(w.name, "Ann", 255);
    const_cast<ol_cr_frontend_launch_ctx_t*>(
        ol_cr_frontend_get_warning())[0] = w;

    ol_cr_frontend_on_cancel();

    CR_CHECK_EQ(ts::select_char_calls, 1);
    CR_CHECK_EQ(ts::select_char_last_idx, 0);
    CR_CHECK(std::strcmp(ol_cr_frontend_get_remembered_name(), "Ann") == 0);
    CR_CHECK(ts::trace_end_calls > 0);
}

/* ── V22: RememberedName=ann, launch Ann passes gate → cleared ──────── */

static void test_v22() {
    reset();
    FakeCharEntry ann = make_entry("Ann", 0, 0, 0, 0);
    ts::char_ptrs[0] = &ann;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &ann;
    ts::resolve_status = 0;
    ts::check_issues   = 0;

    {
        ol_cr_frontend_launch_ctx_t w = {};
        w.route = 2;
        FakeCharRef wr = {1, 0};
        std::memcpy(w.ref, &wr, sizeof(wr));
        std::strncpy(w.name, "Ann", 255);
        const_cast<ol_cr_frontend_launch_ctx_t*>(
            ol_cr_frontend_get_warning())[0] = w;
        ol_cr_frontend_on_cancel();
    }

    CR_CHECK(std::strcmp(ol_cr_frontend_get_remembered_name(), "Ann") == 0);

    char* rn = const_cast<char*>(ol_cr_frontend_get_remembered_name());
    std::strncpy(rn, "ann", 255);
    rn[255] = '\0';
    CR_CHECK(std::strcmp(ol_cr_frontend_get_remembered_name(), "ann") == 0);

    FakeCharRef ref = {1, 0};
    g_prepare(&ref);

    CR_CHECK(ol_cr_frontend_get_remembered_name()[0] == '\0');
}

/* ── String-lookup coverage: (a) found, (b) missing_text, (c) null ── */

static void trigger_show_warning() {
    FakeCharEntry e = make_entry("X", 0, 0, 0, 0);
    ts::char_ptrs[0] = &e;
    set_list(ts::char_ptrs, 1);
    ts::resolve_record = &e;
    ts::resolve_status = 0;
    ts::check_issues   = 32;
    FakeCharRef ref = {1, 0};
    g_prepare(&ref);
}

static void test_string_lookup_found() {
    reset();
    ts::string_lookup_result = "Go";
    trigger_show_warning();
    CR_CHECK(std::strcmp(ts::warn_fill_btn_continue, "Go") == 0);
    CR_CHECK(std::strcmp(ts::warn_fill_btn_cancel, "Go") == 0);
}

static void test_string_lookup_missing_text() {
    reset();
    ts::string_lookup_result = nullptr;
    missing_str = "???";
    trigger_show_warning();
    CR_CHECK(std::strcmp(ts::warn_fill_btn_continue, "???") == 0);
    CR_CHECK(std::strcmp(ts::warn_fill_btn_cancel, "???") == 0);
    missing_str = nullptr;
}

static void test_string_lookup_null_fallback() {
    reset();
    ts::string_lookup_result = nullptr;
    missing_str = nullptr;
    trigger_show_warning();
    CR_CHECK(std::strcmp(ts::warn_fill_btn_continue, "") == 0);
    CR_CHECK(std::strcmp(ts::warn_fill_btn_cancel, "") == 0);
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main() {
    setup_bindings(g_bindings);
    ol_cr_register_frontend(g_exports.get(), g_bindings.get());

    g_prepare   = g_exports.find_by_ordinal<void(void*)>(1103);
    g_launch    = g_exports.find_by_ordinal<bool(uint32_t, void*)>(1066);
    g_launch_sel = g_exports.find_by_ordinal<void(uint64_t, uint32_t)>(1067);

    CR_CHECK(g_prepare   != nullptr);
    CR_CHECK(g_launch    != nullptr);
    CR_CHECK(g_launch_sel != nullptr);
    CR_CHECK_EQ(ol_cr_export_table_count(g_exports.get()), size_t{3});

    test_v1();
    test_v2();
    test_v3();
    test_v4();
    test_v5();
    test_v6();
    test_v7();
    test_v8();
    test_v9();
    test_v10();
    test_v11();
    test_v12();
    test_v13();
    test_v14();
    test_v15();
    test_v16();
    test_v17();
    test_v18();
    test_v19();
    test_v20();
    test_v21();
    test_v22();

    test_string_lookup_found();
    test_string_lookup_missing_text();
    test_string_lookup_null_fallback();

    std::printf("cr_frontend: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
