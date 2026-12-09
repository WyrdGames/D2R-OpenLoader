/*
 * frontend.cpp — Clean-room frontend character-launch exports (Group 09).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "frontend.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

/* ── Global state ───────────────────────────────────────────────────── */

static const ol_cr_bindings_t* g_bind = nullptr;

static ol_cr_frontend_launch_ctx_t g_pending  = {};
static ol_cr_frontend_launch_ctx_t g_approved = {};
static ol_cr_frontend_launch_ctx_t g_warning  = {};
static char g_remembered[256] = {};
static bool g_diff_panel_open  = false;
static bool g_refresh_req      = false;

/* ── Binding access helpers ─────────────────────────────────────────── */

template <typename Fn>
static Fn* b_fn(const char* n) {
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(g_bind, n));
}

static void* b_var(const char* n) {
    return ol_cr_bindings_get_var(g_bind, n);
}

static intptr_t b_fld(const char* n) {
    return ol_cr_bindings_get_field(g_bind, n);
}

static intptr_t b_cst(const char* n) {
    return ol_cr_bindings_get_const(g_bind, n);
}

/* ── Field read/write ───────────────────────────────────────────────── */

template <typename T>
static T fld_rd(const void* base, intptr_t off) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return v;
}

template <typename T>
static void fld_wr(void* base, intptr_t off, T v) {
    std::memcpy(static_cast<uint8_t*>(base) + off, &v, sizeof(T));
}

/* ── CharRef helpers ────────────────────────────────────────────────── */

static intptr_t ref_size() { return b_cst("game.const.char_ref_size"); }

static void copy_ref(void* dst, const void* src) {
    auto sz = ref_size();
    if (sz > 0 && sz <= OL_CR_FRONTEND_REF_MAX)
        std::memcpy(dst, src, static_cast<size_t>(sz));
}

static uint32_t ref_kind(const void* r) {
    return fld_rd<uint32_t>(r, b_fld("game.field.char_ref.kind"));
}

static uint32_t ref_index(const void* r) {
    return fld_rd<uint32_t>(r, b_fld("game.field.char_ref.index"));
}

static void ref_set_index(void* r, uint32_t i) {
    fld_wr<uint32_t>(r, b_fld("game.field.char_ref.index"), i);
}

static uint32_t kind_list() {
    return static_cast<uint32_t>(b_cst("game.const.char_ref_kind_list"));
}

/* ── Character-entry field access ───────────────────────────────────── */

static const char* e_name(const void* e) {
    return reinterpret_cast<const char*>(
        static_cast<const uint8_t*>(e) + b_fld("game.field.frontend_character.name"));
}

static uint32_t e_source(const void* e) {
    return fld_rd<uint32_t>(e, b_fld("game.field.frontend_character.source"));
}

static intptr_t e_tag(const void* e) {
    return fld_rd<intptr_t>(e, b_fld("game.field.frontend_character.tag"));
}

static uint32_t e_progress(const void* e) {
    return fld_rd<uint32_t>(e, b_fld("game.field.frontend_character.progress_flags"));
}

static uint32_t e_mode(const void* e) {
    return fld_rd<uint32_t>(e, b_fld("game.field.frontend_character.mode"));
}

/* ── ASCII case-insensitive compare ─────────────────────────────────── */

static int ascii_casecmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return static_cast<int>(ca) - static_cast<int>(cb);
        if (ca == 0) return 0;
    }
    return 0;
}

/* ── Cross-group dispatch ───────────────────────────────────────────── */

static void cg_resolve(const void* ref, const char* hint, const char* label,
                       ol_cr_charenv_resolve_result_t* out) {
    auto fn = b_fn<void(const void*, const char*, const char*,
                        ol_cr_charenv_resolve_result_t*)>("charenv.resolve");
    if (fn) fn(ref, hint, label, out);
}

static void cg_check(const void* record, ol_cr_charenv_check_result_t* out) {
    auto fn = b_fn<void(const void*, ol_cr_charenv_check_result_t*)>(
        "charenv.check");
    if (fn) fn(record, out);
}

static void cg_arm(const void* record) {
    auto fn = b_fn<void(const void*)>("saves.arm_character_backups");
    if (fn) fn(record);
}

static void cg_session_reset() {
    auto fn = b_fn<void()>("session.reset_launch_staging");
    if (fn) fn();
}

static void cg_session_stop() {
    auto fn = b_fn<void()>("session.stop_hosting_and_reset");
    if (fn) fn();
}

static void cg_trace(const char* label, const char* text) {
    auto fn = b_fn<void(const char*, const char*)>("trace.event");
    if (fn) fn(label, text);
}

static void cg_trace_end() {
    auto fn = b_fn<void()>("trace.end");
    if (fn) fn();
}

static void cg_log(const char* level, const char* text) {
    auto fn = b_fn<void(const char*, const char*)>("d2rloader.log");
    if (fn) fn(level, text);
}

static bool cg_devlog(const char* cat) {
    auto fn = b_fn<bool(const char*)>("d2rloader.devlog");
    return fn ? fn(cat) : false;
}

static bool cg_warn_fill(const void* record,
                         const ol_cr_charenv_check_result_t* chk,
                         const char* btn_continue,
                         const char* btn_cancel) {
    auto fn = b_fn<bool(const void*, const ol_cr_charenv_check_result_t*,
                        const char*, const char*)>("warning.fill_content");
    return fn ? fn(record, chk, btn_continue, btn_cancel) : false;
}

static const char* lookup_string(const char* key) {
    auto fn = b_fn<const char*(const char*, const char*, bool)>(
        "game.fn.string_lookup_by_key");
    const char* r = fn ? fn("d2r", key, true) : nullptr;
    if (!r) {
        auto** miss = static_cast<const char**>(
            b_var("game.var.missing_string_text"));
        r = (miss && *miss) ? *miss : "";
    }
    return r;
}

static void cg_warn_reset() {
    auto fn = b_fn<void()>("warning.reset_content");
    if (fn) fn();
}

/* ── Context helpers ────────────────────────────────────────────────── */

static void clear_ctx(ol_cr_frontend_launch_ctx_t* c) {
    std::memset(c, 0, sizeof(*c));
}

static ol_cr_frontend_launch_ctx_t take_ctx(ol_cr_frontend_launch_ctx_t* c) {
    ol_cr_frontend_launch_ctx_t t = *c;
    clear_ctx(c);
    return t;
}

/* ── EntryAt, NeedsDifficultyChoice, FindByName, DifficultyPanelActive */

static void* entry_at(const void* ref) {
    auto fn = b_fn<void*(const void*)>("game.fn.frontend_character_at");
    return fn ? fn(ref) : nullptr;
}

static bool needs_difficulty(const void* entry) {
    uint32_t prog = e_progress(entry);
    uint32_t mode = e_mode(entry);
    uint32_t mask = static_cast<uint32_t>(
        b_cst("game.const.progress_difficulty_mask"));
    uint32_t thr;
    if (mode == static_cast<uint32_t>(b_cst("game.const.frontend_mode_classic")))
        thr = static_cast<uint32_t>(
            b_cst("game.const.progress_difficulty_choice_classic"));
    else
        thr = static_cast<uint32_t>(
            b_cst("game.const.progress_difficulty_choice_other"));
    return (prog & mask) >= thr;
}

static int32_t find_by_name(const char* name) {
    auto* vec = static_cast<uint8_t*>(b_var("game.var.frontend_character_list"));
    if (!vec) return -1;
    intptr_t d_off = b_fld("game.field.vector.data");
    intptr_t c_off = b_fld("game.field.vector.count");
    void** data = nullptr;
    std::memcpy(&data, vec + d_off, sizeof(void**));
    uint32_t cnt = 0;
    std::memcpy(&cnt, vec + c_off, sizeof(uint32_t));
    for (uint32_t i = 0; i < cnt; ++i) {
        void* e = data[i];
        if (!e) continue;
        if (ascii_casecmp(e_name(e), name, 256) == 0) {
            if (i >= (1u << 31)) return -1;
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

static bool diff_panel_active() {
    auto** rp = static_cast<void**>(b_var("game.var.root_ui"));
    if (!rp || !*rp) return false;
    auto fn = b_fn<void*(void*, const char*)>("game.fn.ui_find_panel");
    if (!fn) return false;
    void* p = fn(*rp, "CharacterDifficultyModal");
    if (!p) return false;
    return fld_rd<uint8_t>(p, b_fld("game.field.panel.active")) != 0;
}

/* ── ClearRemembered ────────────────────────────────────────────────── */

static void clear_remembered(const char* name) {
    if (g_remembered[0] != '\0' && ascii_casecmp(g_remembered, name, 256) == 0)
        std::memset(g_remembered, 0, sizeof(g_remembered));
}

/* ── AbortLaunch (spec 2.4) ─────────────────────────────────────────── */

static void abort_launch() {
    clear_ctx(&g_warning);
    clear_ctx(&g_approved);
    clear_ctx(&g_pending);
    cg_warn_reset();
    g_diff_panel_open = false;
    cg_session_stop();
    g_refresh_req = true;
}

/* ── Result and Detail (spec 2.4) ───────────────────────────────────── */

static void result_log(const char* route, const char* result) {
    char buf[384];
    std::snprintf(buf, sizeof(buf),
        "Character environment launch check: route=%s result=%s.",
        route, result);
    cg_trace("Character launch", buf);
    if (cg_devlog("character_environment"))
        cg_log("INFO", buf);
}

static void detail_log(const char* route, const void* record,
                       const ol_cr_charenv_check_result_t* chk) {
    if (!cg_devlog("character_environment")) return;
    char buf[384];
    std::snprintf(buf, sizeof(buf),
        "Character environment launch check: route=%s "
        "name=\"%.256s\" source=%u "
        "sidecar-status=%u issues=0x%08X.",
        route, e_name(record), e_source(record),
        static_cast<unsigned>(chk->sidecar_status), chk->issues);
    cg_log("INFO", buf);
}

/* ── UsePending (spec 2.4) ──────────────────────────────────────────── */

static bool use_pending(ol_cr_frontend_launch_ctx_t* p) {
    void* e = entry_at(p->ref);
    if (e && std::strncmp(e_name(e), p->name, 256) == 0)
        return true;

    if (ref_kind(p->ref) != kind_list() || p->name[0] == '\0') {
        cg_log("WARN",
            "Offline character launch cancelled because the character "
            "chosen before difficulty selection is no longer available.");
        abort_launch();
        return false;
    }

    int32_t idx = find_by_name(p->name);
    if (idx < 0) {
        cg_log("WARN",
            "Offline character launch cancelled because the character "
            "chosen before difficulty selection is no longer available.");
        abort_launch();
        return false;
    }
    ref_set_index(p->ref, static_cast<uint32_t>(idx));
    return true;
}

/* ── ShowWarning (spec 4.1) ─────────────────────────────────────────── */

static void show_warning(uint8_t route, uint64_t arg, uint32_t la,
                         const ol_cr_charenv_resolve_result_t* R,
                         const ol_cr_charenv_check_result_t* chk) {
    clear_ctx(&g_warning);
    g_warning.route = route;
    copy_ref(g_warning.ref, R->ref);
    std::strncpy(g_warning.name, e_name(R->record), 255);
    g_warning.name[255] = '\0';
    g_warning.tag = e_tag(R->record);
    g_warning.arg = arg;
    g_warning.launchArg = la;

    const char* btn_continue = lookup_string("strContinue");
    const char* btn_cancel   = lookup_string("strCancel");

    if (!cg_warn_fill(R->record, chk, btn_continue, btn_cancel)) {
        clear_ctx(&g_warning);
        cg_warn_reset();
        cg_log("WARN",
            "Unable to show the character environment warning; "
            "the character was not loaded.");
        return;
    }

    auto mi = b_fn<void(void*)>("game.fn.ui_message_init");
    auto mt = b_fn<void(void*, const char*)>("game.fn.ui_message_set_target");
    auto mc = b_fn<void(void*, const char*)>("game.fn.ui_message_set_command");
    auto ma = b_fn<void(void*, const char*)>("game.fn.ui_message_set_argument");
    auto mp = b_fn<void(void*)>("game.fn.ui_message_post");

    if (!mi || !mt || !mc || !ma || !mp) {
        clear_ctx(&g_warning);
        cg_warn_reset();
        cg_log("WARN",
            "Unable to show the character environment warning; "
            "the character was not loaded.");
        return;
    }

    uint8_t msg[256] = {};
    mi(msg);
    mt(msg, "PanelManager");
    mc(msg, "OpenPanel");
    ma(msg, "D2RLoaderCharacterEnvironmentWarningModal");
    mp(msg);
}

/* ── Gate (spec 2.4) ────────────────────────────────────────────────── */

enum gate_result { GATE_LAUNCHED, GATE_WARNED };

static gate_result gate(const char* route_name,
                        ol_cr_charenv_resolve_result_t* R,
                        uint8_t route, uint64_t arg, uint32_t la) {
    ol_cr_charenv_check_result_t chk = {};
    cg_check(R->record, &chk);
    detail_log(route_name, R->record, &chk);

    if (chk.issues < 32) {
        clear_remembered(e_name(R->record));
        cg_arm(R->record);
        return GATE_LAUNCHED;
    }
    show_warning(route, arg, la, R, &chk);
    return GATE_WARNED;
}

/* ── Export 1103: Prepare (spec 3.1) ────────────────────────────────── */

static void prepare_export(void* ref) {
    cg_session_reset();
    clear_ctx(&g_approved);
    clear_ctx(&g_pending);
    g_diff_panel_open = false;

    if (!ref) {
        result_log("prepare", "no-character-index");
        return;
    }

    void* e = entry_at(ref);
    if (e && needs_difficulty(e)) {
        result_log("prepare", "waiting-for-difficulty");

        g_pending.route = 1;
        copy_ref(g_pending.ref, ref);
        std::strncpy(g_pending.name, e_name(e), 255);
        g_pending.name[255] = '\0';
        g_pending.tag = e_tag(e);

        auto orig = b_fn<void(void*)>(
            "game.fn.original_"
            "PrepareFrontendCharacterLaunchWithEnvironmentWarning");
        if (orig) orig(ref);

        if (diff_panel_active()) {
            g_diff_panel_open = true;
        } else {
            clear_ctx(&g_pending);
            g_diff_panel_open = false;
        }
        return;
    }

    ol_cr_charenv_resolve_result_t R = {};
    cg_resolve(ref, nullptr, "prepare", &R);
    bool usable = R.record && R.status <= 2;

    if (!usable) {
        result_log("prepare", "record-not-found");
        if (ref_kind(ref) != kind_list()) {
            auto orig = b_fn<void(void*)>(
                "game.fn.original_"
                "PrepareFrontendCharacterLaunchWithEnvironmentWarning");
            if (orig) orig(ref);
        }
        return;
    }

    auto orig = b_fn<void(void*)>(
        "game.fn.original_"
        "PrepareFrontendCharacterLaunchWithEnvironmentWarning");
    if (gate("prepare", &R, 1, 0, 0) == GATE_LAUNCHED) {
        if (orig) orig(R.ref);
    }
}

/* ── Export 1066: Launch direct (spec 3.2) ──────────────────────────── */

static bool launch_export(uint32_t launchArg, void* ref_in) {
    auto p = take_ctx(&g_pending);
    g_diff_panel_open = false;

    uint8_t local_ref[OL_CR_FRONTEND_REF_MAX] = {};
    const char* hint = nullptr;
    void* fallback_ref = nullptr;

    if (p.route == 0) {
        if (!ref_in) {
            result_log("direct", "no-character-index");
            return false;
        }
        copy_ref(local_ref, ref_in);
        fallback_ref = ref_in;
    } else {
        if (!use_pending(&p))
            return false;
        std::memcpy(local_ref, p.ref, sizeof(local_ref));
        hint = p.name;
        fallback_ref = local_ref;
    }

    ol_cr_charenv_resolve_result_t R = {};
    cg_resolve(local_ref, hint, "direct", &R);
    bool usable = R.record && R.status <= 2;

    if (!usable) {
        result_log("direct", "record-not-found");
        if (ref_kind(local_ref) == kind_list())
            return false;
        auto orig = b_fn<void(uint32_t, void*)>(
            "game.fn.original_"
            "LaunchFrontendCharacterWithEnvironmentWarning");
        if (orig) orig(launchArg, fallback_ref);
        return true;
    }

    if (p.route != 0 && ref_kind(R.ref) == kind_list()
        && ref_index(R.ref) < (1u << 31)) {
        auto sel = b_fn<void(int32_t)>("game.fn.frontend_select_character");
        if (sel) sel(static_cast<int32_t>(ref_index(R.ref)));
    }

    auto a = take_ctx(&g_approved);
    if (a.route != 0
        && ref_kind(a.ref) == ref_kind(R.ref)
        && ref_index(a.ref) == ref_index(R.ref)
        && std::strncmp(e_name(R.record), a.name, 256) == 0) {
        clear_remembered(e_name(R.record));
        cg_arm(R.record);
        auto orig = b_fn<void(uint32_t, void*)>(
            "game.fn.original_"
            "LaunchFrontendCharacterWithEnvironmentWarning");
        if (orig) orig(launchArg, R.ref);
        return true;
    }

    auto orig = b_fn<void(uint32_t, void*)>(
        "game.fn.original_"
        "LaunchFrontendCharacterWithEnvironmentWarning");
    if (gate("direct", &R, 2, 0, launchArg & 255) == GATE_LAUNCHED) {
        if (orig) orig(launchArg, R.ref);
    }
    return true;
}

/* ── Export 1067: Launch selected (spec 3.3) ────────────────────────── */

static void launch_selected_export(uint64_t arg, uint32_t launchArg) {
    cg_session_reset();
    auto p = take_ctx(&g_pending);
    g_diff_panel_open = false;

    uint8_t local_ref[OL_CR_FRONTEND_REF_MAX] = {};
    const char* hint = nullptr;

    if (p.route == 0) {
        uint8_t sel_buf[128] = {};
        auto gs = b_fn<void(void*)>("game.fn.frontend_get_selected");
        if (gs) gs(sel_buf);

        intptr_t v_off = b_fld("game.field.frontend_selection.valid");
        bool valid = fld_rd<bool>(sel_buf, v_off);

        if (!valid) {
            result_log("selected", "no-selected-character");
            auto orig = b_fn<void(uint64_t, uint32_t)>(
                "game.fn.original_"
                "LaunchSelectedFrontendCharacterWithEnvironmentWarning");
            if (orig) orig(arg, launchArg);
            return;
        }

        intptr_t r_off = b_fld("game.field.frontend_selection.ref");
        auto sz = ref_size();
        if (sz > 0 && sz <= OL_CR_FRONTEND_REF_MAX)
            std::memcpy(local_ref, sel_buf + r_off, static_cast<size_t>(sz));
    } else {
        if (!use_pending(&p))
            return;
        std::memcpy(local_ref, p.ref, sizeof(local_ref));
        hint = p.name;
    }

    ol_cr_charenv_resolve_result_t R = {};
    cg_resolve(local_ref, hint, "selected", &R);
    bool usable = R.record && R.status <= 2;

    if (!usable) {
        result_log("selected", "record-not-found");
        if (ref_kind(local_ref) != kind_list()) {
            auto orig = b_fn<void(uint64_t, uint32_t)>(
                "game.fn.original_"
                "LaunchSelectedFrontendCharacterWithEnvironmentWarning");
            if (orig) orig(arg, launchArg);
        }
        return;
    }

    if (p.route != 0 && ref_kind(R.ref) == kind_list()
        && ref_index(R.ref) < (1u << 31)) {
        auto sel = b_fn<void(int32_t)>("game.fn.frontend_select_character");
        if (sel) sel(static_cast<int32_t>(ref_index(R.ref)));
    }

    auto orig = b_fn<void(uint64_t, uint32_t)>(
        "game.fn.original_"
        "LaunchSelectedFrontendCharacterWithEnvironmentWarning");
    if (gate("selected", &R, 3, arg, launchArg) == GATE_LAUNCHED) {
        if (orig) orig(arg, launchArg);
    }
}

/* ── Continue handler (spec 4.2) ────────────────────────────────────── */

void ol_cr_frontend_on_continue(void) {
    cg_trace("Character launch",
        "Character environment warning confirmed; resuming launch.");

    auto w = take_ctx(&g_warning);
    cg_warn_reset();

    if (w.route == 0) {
        cg_log("WARN",
            "Character environment confirmation expired because "
            "no character load was pending.");
        return;
    }

    ol_cr_charenv_resolve_result_t R = {};
    cg_resolve(w.ref, w.name, "confirmation", &R);
    bool usable = R.record && R.status <= 2;

    if (!usable) {
        cg_session_stop();
        cg_log("WARN",
            "Character environment confirmation expired because the "
            "selected character changed or is no longer readable.");
        return;
    }

    clear_remembered(e_name(R.record));

    if (w.route == 3) {
        cg_arm(R.record);
        auto orig = b_fn<void(uint64_t, uint32_t)>(
            "game.fn.original_"
            "LaunchSelectedFrontendCharacterWithEnvironmentWarning");
        if (orig) orig(w.arg, w.launchArg);
    } else if (w.route == 1) {
        g_approved = w;
        cg_arm(R.record);
        auto orig = b_fn<void(void*)>(
            "game.fn.original_"
            "PrepareFrontendCharacterLaunchWithEnvironmentWarning");
        if (orig) orig(w.ref);
        if (!diff_panel_active())
            clear_ctx(&g_approved);
    } else {
        cg_arm(R.record);
        auto orig = b_fn<void(uint32_t, void*)>(
            "game.fn.original_"
            "LaunchFrontendCharacterWithEnvironmentWarning");
        if (orig) orig(w.launchArg & 255, w.ref);
    }
}

/* ── Cancel handler (spec 4.3) ──────────────────────────────────────── */

void ol_cr_frontend_on_cancel(void) {
    cg_trace("Character launch",
        "Character launch cancelled at the environment warning.");
    cg_trace_end();

    auto w = take_ctx(&g_warning);

    if (w.route != 0 && ref_kind(w.ref) == kind_list()) {
        int32_t idx = -1;
        void* e = entry_at(w.ref);
        if (e && std::strncmp(e_name(e), w.name, 256) == 0) {
            idx = static_cast<int32_t>(ref_index(w.ref));
        } else {
            idx = find_by_name(w.name);
        }

        if (idx >= 0) {
            auto sel = b_fn<void(int32_t)>(
                "game.fn.frontend_select_character");
            if (sel) sel(idx);
            std::strncpy(g_remembered, w.name, 255);
            g_remembered[255] = '\0';
        }
    }

    cg_warn_reset();
}

/* ── State accessors ────────────────────────────────────────────────── */

const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_pending(void) {
    return &g_pending;
}

const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_approved(void) {
    return &g_approved;
}

const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_warning(void) {
    return &g_warning;
}

const char* ol_cr_frontend_get_remembered_name(void) {
    return g_remembered;
}

bool ol_cr_frontend_get_difficulty_panel_open(void) {
    return g_diff_panel_open;
}

bool ol_cr_frontend_get_refresh_requested(void) {
    return g_refresh_req;
}

/* ── Reset ──────────────────────────────────────────────────────────── */

void ol_cr_frontend_reset_state(void) {
    clear_ctx(&g_pending);
    clear_ctx(&g_approved);
    clear_ctx(&g_warning);
    std::memset(g_remembered, 0, sizeof(g_remembered));
    g_diff_panel_open = false;
    g_refresh_req = false;
}

/* ── Registration ───────────────────────────────────────────────────── */

void ol_cr_register_frontend(ol_cr_export_table_t* exports,
                             const ol_cr_bindings_t* bindings) {
    g_bind = bindings;
    ol_cr_frontend_reset_state();

    if (!exports) return;

    ol_cr_export_table_register(exports, 1103,
        "PrepareFrontendCharacterLaunchWithEnvironmentWarning",
        reinterpret_cast<void(*)(void)>(prepare_export));

    ol_cr_export_table_register(exports, 1066,
        "LaunchFrontendCharacterWithEnvironmentWarning",
        reinterpret_cast<void(*)(void)>(launch_export));

    ol_cr_export_table_register(exports, 1067,
        "LaunchSelectedFrontendCharacterWithEnvironmentWarning",
        reinterpret_cast<void(*)(void)>(launch_selected_export));
}
