/*
 * frontend.cpp — Clean-room character-launch exports 1103, 1066 and 1067 (group 09).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "frontend.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

const ol_cr_bindings_t* g_bind = nullptr;

constexpr uint32_t kCurrentVersion = 0x69;
constexpr uint32_t kExtendedVersion = 0x44520005;
constexpr uintmax_t kRetailSizeCap = 0xFFFF;
constexpr uintmax_t kExtendedSizeCap = 0x100000;
constexpr uint32_t kMaxLocalPlayers = 4;
constexpr uint8_t kUnknownLevel = 255;

// TODO(dirty addendum): the common prefix of the INFO "route=… result=…" lines (char-launch.md §4).
constexpr const char* kInfoPrefix = "";

constexpr const char* kRefreshBindings[] = {
    "game.fn.save_container_for_local_player",
    "game.fn.save_container_directory",
    "game.fn.save_summary_parse",
    "game.fn.save_cache_entry_count",
    "game.fn.save_cache_entry_name",
    "game.fn.save_cache_entry_tag",
    "game.fn.save_cache_entry_path",
    "game.fn.save_cache_entry_bytes",
    "game.fn.save_cache_entry_replace",
    "game.fn.frontend_character_apply_summary",
};

constexpr const char* kRefreshFields[] = {
    "game.field.save_summary.name",
    "game.field.save_summary.level",
};

struct PendingChoice {
    bool valid;
    uint8_t ref[OL_CR_FRONTEND_REF_MAX];
    char name[256];
    intptr_t tag;
};

PendingChoice g_pending = {};
char g_reselect[256] = {};
bool g_modal_open = false;
bool g_load_failed = false;
bool g_warned_unbound = false;

/* ── Binding access ─────────────────────────────────────────────────── */

template <typename Fn>
Fn* b_fn(const char* n) {
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(g_bind, n));
}

void* b_var(const char* n) { return ol_cr_bindings_get_var(g_bind, n); }
intptr_t b_fld(const char* n) { return ol_cr_bindings_get_field(g_bind, n); }
intptr_t b_cst(const char* n) { return ol_cr_bindings_get_const(g_bind, n); }

template <typename T>
T fld_rd(const void* base, intptr_t off) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return v;
}

template <typename T>
void fld_wr(void* base, intptr_t off, T v) {
    std::memcpy(static_cast<uint8_t*>(base) + off, &v, sizeof(T));
}

void log_line(const char* level, const char* text) {
    auto fn = b_fn<void(const char*, const char*)>("core.fn.log");
    if (fn) fn(level, text);
    else std::fprintf(stderr, "[%s] %s\n", level, text);
}

void log_unbound(const char* what, const char* binding) {
    char line[192];
    std::snprintf(line, sizeof(line), "%s: %s is unbound", what, binding);
    log_line("ERROR", line);
}

void log_route(const char* route, const char* result) {
    char line[256];
    std::snprintf(line, sizeof(line), "%sroute=%s result=%s.", kInfoPrefix, route, result);
    log_line("INFO", line);
}

/* ── Character reference and list entry ─────────────────────────────── */

size_t ref_size() {
    const intptr_t sz = b_cst("game.const.char_ref_size");
    return (sz > 0 && sz <= OL_CR_FRONTEND_REF_MAX) ? static_cast<size_t>(sz) : 0;
}

void copy_ref(uint8_t* dst, const void* src) { std::memcpy(dst, src, ref_size()); }

uint32_t ref_kind(const void* r) { return fld_rd<uint32_t>(r, b_fld("game.field.char_ref.kind")); }
uint64_t ref_index(const void* r) { return fld_rd<uint64_t>(r, b_fld("game.field.char_ref.index")); }
void ref_set_index(void* r, uint64_t i) { fld_wr<uint64_t>(r, b_fld("game.field.char_ref.index"), i); }

bool is_offline(const void* r) {
    return ref_kind(r) == static_cast<uint32_t>(b_cst("game.const.char_ref_kind_list"));
}

const char* e_name(const void* e) {
    return static_cast<const char*>(e) + b_fld("game.field.frontend_character.name");
}

void* entry_at(const void* ref) {
    auto fn = b_fn<void*(const void*)>("game.fn.frontend_character_at");
    return fn ? fn(ref) : nullptr;
}

bool can_choose_difficulty(const void* e) {
    const uint16_t prog = fld_rd<uint16_t>(e, b_fld("game.field.frontend_character.progress_flags"));
    const uint8_t mode = fld_rd<uint8_t>(e, b_fld("game.field.frontend_character.mode"));
    const auto mask = static_cast<uint32_t>(b_cst("game.const.progress_difficulty_mask"));
    const bool classic = mode == static_cast<uint8_t>(b_cst("game.const.frontend_mode_classic"));
    const auto thr = static_cast<uint32_t>(b_cst(classic ? "game.const.progress_difficulty_choice_classic"
                                                         : "game.const.progress_difficulty_choice_other"));
    return (prog & mask) >= thr;
}

int ascii_casecmp(const char* a, const char* b, size_t n) {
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

bool find_by_name(const char* name, bool exact, uint64_t* out) {
    auto* vec = static_cast<uint8_t*>(b_var("game.var.frontend_character_list"));
    if (!vec) return false;
    const auto data = fld_rd<void**>(vec, b_fld("game.field.vector.data"));
    const auto count = fld_rd<uint32_t>(vec, b_fld("game.field.vector.count"));
    for (uint32_t i = 0; data && i < count; ++i) {
        if (!data[i]) continue;
        const bool hit = exact ? std::strncmp(e_name(data[i]), name, 256) == 0
                               : ascii_casecmp(e_name(data[i]), name, 256) == 0;
        if (hit) {
            *out = i;
            return true;
        }
    }
    return false;
}

void select_character(uint64_t index) {
    if (index >= (1ull << 31)) return;
    auto sel = b_fn<void(int32_t)>("game.fn.frontend_select_character");
    if (sel) sel(static_cast<int32_t>(index));
    else log_unbound("Character launch", "game.fn.frontend_select_character");
}

bool difficulty_modal_active() {
    auto** root = static_cast<void**>(b_var("game.var.root_ui"));
    auto find = b_fn<void*(void*, const char*)>("game.fn.ui_find_panel");
    if (!root || !*root || !find) return false;
    void* p = find(*root, "CharacterDifficultyModal");
    return p && fld_rd<uint8_t>(p, b_fld("game.field.panel.active")) != 0;
}

void clear_reselect_if(const char* name) {
    if (g_reselect[0] != '\0' && ascii_casecmp(g_reselect, name, 256) == 0)
        std::memset(g_reselect, 0, sizeof(g_reselect));
}

void clear_pending() {
    g_pending = {};
    g_modal_open = false;
}

/* ── Character refresh (re-read from disk) ──────────────────────────── */

const char* result_name(int r) {
    static const char* const kNames[] = {
        "reloaded", "added", "online", "invalid-character", "character-changed", "disk-read-failed",
        "cache-file-not-found", "save-container-unavailable", "record-add-failed",
    };
    return (r >= 0 && r <= OL_CR_REFRESH_RECORD_ADD_FAILED) ? kNames[r] : "unknown";
}

bool refresh_available() {
    std::string missing;
    for (const char* n : kRefreshBindings)
        if (!ol_cr_bindings_is_bound(g_bind, n, OL_CR_BIND_FN)) missing += missing.empty() ? n : std::string(", ") + n;
    for (const char* n : kRefreshFields)
        if (!ol_cr_bindings_is_bound(g_bind, n, OL_CR_BIND_FIELD)) missing += missing.empty() ? n : std::string(", ") + n;
    if (!ol_cr_bindings_is_bound(g_bind, "game.const.save_summary_size", OL_CR_BIND_CONST))
        missing += missing.empty() ? "game.const.save_summary_size" : ", game.const.save_summary_size";
    if (missing.empty()) return true;
    if (!g_warned_unbound) {
        g_warned_unbound = true;
        log_line("WARN", ("pre-launch re-read unavailable: unbound " + missing).c_str());
    }
    return false;
}

std::filesystem::path u8_path(const char* s, size_t n) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s), n));
}

uint32_t d2s_version(const std::vector<uint8_t>& bytes) {
    uint32_t version = 0;
    std::memcpy(&version, bytes.data() + 4, sizeof(version));
    return version;
}

bool read_d2s(const std::filesystem::path& p, std::vector<uint8_t>* out) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(p, ec);
    if (ec || size < 8 || size > kExtendedSizeCap) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out->resize(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(out->data()), static_cast<std::streamsize>(size))) return false;
    return d2s_version(*out) == kExtendedVersion || size <= kRetailSizeCap;
}

bool ends_with_d2s(const std::string& s) {
    return s.size() >= 4 && ascii_casecmp(s.c_str() + s.size() - 4, ".d2s", 4) == 0;
}

bool path_names_character(const char* path, const char* name) {
    std::string stem(path ? path : "");
    const size_t slash = stem.find_last_of("/\\");
    if (slash != std::string::npos) stem.erase(0, slash + 1);
    if (!ends_with_d2s(stem)) return false;
    stem.resize(stem.size() - 4);
    return ascii_casecmp(stem.c_str(), name, 256) == 0;
}

/* Name first, then tag, then the only .d2s cached under this character's name; never another character's entry. */
uint32_t find_cache_entry(void* container, const char* name, intptr_t tag) {
    const uint32_t count = b_fn<uint32_t(void*)>("game.fn.save_cache_entry_count")(container);
    auto entry_name = b_fn<const char*(void*, uint32_t)>("game.fn.save_cache_entry_name");
    auto entry_tag = b_fn<intptr_t(void*, uint32_t)>("game.fn.save_cache_entry_tag");
    auto entry_path = b_fn<const char*(void*, uint32_t)>("game.fn.save_cache_entry_path");
    for (uint32_t i = 0; i < count; ++i) {
        const char* n = entry_name(container, i);
        if (n && ascii_casecmp(n, name, 256) == 0) return i;
    }
    for (uint32_t i = 0; i < count; ++i)
        if (entry_tag(container, i) == tag) return i;
    uint32_t only = count;
    for (uint32_t i = 0; i < count; ++i) {
        if (!path_names_character(entry_path(container, i), name)) continue;
        if (only != count) return count;
        only = i;
    }
    return only;
}

int refresh_offline(void* entry) {
    uint32_t player = kMaxLocalPlayers;
    void* container = b_fn<void*(uint32_t*)>("game.fn.save_container_for_local_player")(&player);
    if (!container || player >= kMaxLocalPlayers) return OL_CR_REFRESH_SAVE_CONTAINER_UNAVAILABLE;

    const char* name = e_name(entry);
    const char* dir = b_fn<const char*(void*)>("game.fn.save_container_directory")(container);
    if (!dir || !*dir) {
        log_line("WARN", "Offline character load failed: the cached save filename or active save directory "
                         "could not be resolved.");
        return OL_CR_REFRESH_DISK_READ_FAILED;
    }
    const std::string file = std::string(name, strnlen(name, 256)) + ".d2s";
    const std::filesystem::path path = u8_path(dir, std::strlen(dir)) / u8_path(file.c_str(), file.size());

    std::vector<uint8_t> bytes;
    std::vector<uint8_t> summary(static_cast<size_t>(b_cst("game.const.save_summary_size")));
    auto parse = b_fn<bool(const uint8_t*, size_t, void*)>("game.fn.save_summary_parse");
    if (!read_d2s(path, &bytes) || !parse(bytes.data(), bytes.size(), summary.data())) {
        const std::u8string shown = path.u8string();
        char line[512];
        std::snprintf(line, sizeof(line), "Offline character load failed: could not read a valid D2S at \"%s\".",
                      reinterpret_cast<const char*>(shown.c_str()));
        log_line("WARN", line);
        return OL_CR_REFRESH_DISK_READ_FAILED;
    }
    const auto name_off = static_cast<size_t>(b_fld("game.field.save_summary.name"));
    const char* parsed = reinterpret_cast<const char*>(summary.data()) + name_off;
    if (ascii_casecmp(std::string(parsed, strnlen(parsed, summary.size() - name_off)).c_str(), name, 256) != 0)
        return OL_CR_REFRESH_DISK_READ_FAILED;
    const auto level_off = static_cast<size_t>(b_fld("game.field.save_summary.level"));
    const uint32_t version = d2s_version(bytes);
    if ((version == kCurrentVersion || version == kExtendedVersion) && summary[level_off] == 0)
        summary[level_off] = kUnknownLevel;

    const intptr_t tag = fld_rd<intptr_t>(entry, b_fld("game.field.frontend_character.tag"));
    const uint32_t slot = find_cache_entry(container, name, tag);
    if (slot == b_fn<uint32_t(void*)>("game.fn.save_cache_entry_count")(container))
        return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;
    auto replace = b_fn<bool(void*, uint32_t, const uint8_t*, size_t)>("game.fn.save_cache_entry_replace");
    if (!replace(container, slot, bytes.data(), bytes.size())) return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;
    size_t cached_len = 0;
    const uint8_t* cached =
        b_fn<const uint8_t*(void*, uint32_t, size_t*)>("game.fn.save_cache_entry_bytes")(container, slot, &cached_len);
    if (!cached || cached_len != bytes.size() || std::memcmp(cached, bytes.data(), bytes.size()) != 0)
        return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;

    b_fn<void(void*, const void*)>("game.fn.frontend_character_apply_summary")(entry, summary.data());
    return OL_CR_REFRESH_RELOADED;
}

int refresh_character(const uint8_t* ref, const char* expected) {
    if (!ref) return OL_CR_REFRESH_INVALID_CHARACTER;
    if (!is_offline(ref)) return OL_CR_REFRESH_ONLINE;
    void* entry = entry_at(ref);
    if (!entry || e_name(entry)[0] == '\0') return OL_CR_REFRESH_INVALID_CHARACTER;
    if (expected && ascii_casecmp(expected, e_name(entry), 256) != 0) return OL_CR_REFRESH_CHARACTER_CHANGED;
    if (!refresh_available()) return OL_CR_REFRESH_RELOADED;
    return refresh_offline(entry);
}

bool refresh_ok(int r) { return r <= OL_CR_REFRESH_ONLINE; }

/* Logs the cancellation and arms the load-failed modal; the TCP/IP launch reset has nothing to clear. */
void cancel_offline_launch(const char* route, int result) {
    char line[256];
    std::snprintf(line, sizeof(line), "Offline character launch cancelled: route=%s result=%s.", route,
                  result_name(result));
    log_line("WARN", line);
    clear_pending();
    g_load_failed = true;
}

/* ── Pending difficulty choice ──────────────────────────────────────── */

bool take_pending(PendingChoice* out) {
    *out = g_pending;
    clear_pending();
    return out->valid;
}

bool resolve_pending(PendingChoice* p) {
    void* e = entry_at(p->ref);
    if (e && std::strncmp(e_name(e), p->name, 256) == 0) return true;
    uint64_t idx = 0;
    if (is_offline(p->ref) && p->name[0] != '\0' && find_by_name(p->name, false, &idx)) {
        ref_set_index(p->ref, idx);
        return true;
    }
    log_line("WARN", "Offline character launch cancelled because the character chosen before difficulty "
                     "selection is no longer available.");
    g_load_failed = true;
    return false;
}

/* ── 1103 PrepareFrontendCharacterLaunchWithEnvironmentWarning ──────── */

void prepare_export(void* ref) {
    clear_pending();
    auto orig = b_fn<void(void*)>("game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning");

    if (!ref) {
        log_route("prepare", "no-character-index");
        return;
    }

    void* e = entry_at(ref);
    if (e && can_choose_difficulty(e)) {
        log_route("prepare", "waiting-for-difficulty");
        g_pending.valid = true;
        copy_ref(g_pending.ref, ref);
        std::strncpy(g_pending.name, e_name(e), sizeof(g_pending.name) - 1);
        g_pending.tag = fld_rd<intptr_t>(e, b_fld("game.field.frontend_character.tag"));
        if (orig) orig(ref);
        if (difficulty_modal_active()) g_modal_open = true;
        else clear_pending();
        return;
    }

    uint8_t local[OL_CR_FRONTEND_REF_MAX] = {};
    copy_ref(local, ref);
    const int r = refresh_character(local, nullptr);
    if (!refresh_ok(r)) {
        log_route("prepare", "record-not-found");
        if (is_offline(ref)) cancel_offline_launch("prepare", r);
        else if (orig) orig(ref);
        return;
    }
    if (void* fresh = entry_at(local)) clear_reselect_if(e_name(fresh));
    if (orig) orig(local);
}

/* ── 1066 LaunchFrontendCharacterWithEnvironmentWarning ─────────────── */

bool launch_export(uint32_t difficulty, void* ref_in) {
    PendingChoice p = {};
    const bool pending = take_pending(&p);
    auto orig = b_fn<uintptr_t(uint32_t, void*)>("game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning");

    uint8_t local[OL_CR_FRONTEND_REF_MAX] = {};
    if (pending) {
        if (!resolve_pending(&p)) return false;
        std::memcpy(local, p.ref, sizeof(local));
    } else if (!ref_in) {
        log_route("direct", "no-character-index");
        return false;
    } else {
        copy_ref(local, ref_in);
    }

    const int r = refresh_character(local, pending ? p.name : nullptr);
    if (!refresh_ok(r)) {
        log_route("direct", "record-not-found");
        if (is_offline(local)) {
            cancel_offline_launch("direct", r);
            return false;
        }
        if (orig) orig(difficulty, pending ? static_cast<void*>(local) : ref_in);
        return true;
    }
    if (pending && is_offline(local)) select_character(ref_index(local));
    if (void* fresh = entry_at(local)) clear_reselect_if(e_name(fresh));
    if (orig) orig(difficulty, local);
    return true;
}

/* ── 1067 LaunchSelectedFrontendCharacterWithEnvironmentWarning ─────── */

void launch_selected_export(uint64_t context, uint32_t difficulty) {
    PendingChoice p = {};
    const bool pending = take_pending(&p);
    auto orig = b_fn<void(uint64_t, uint32_t)>(
        "game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning");

    uint8_t local[OL_CR_FRONTEND_REF_MAX] = {};
    if (pending) {
        if (!resolve_pending(&p)) return;
        std::memcpy(local, p.ref, sizeof(local));
    } else {
        uint8_t sel[128] = {};
        auto get = b_fn<void(void*)>("game.fn.frontend_get_selected");
        if (get) get(sel);
        if (!fld_rd<bool>(sel, b_fld("game.field.frontend_selection.valid"))) {
            log_route("selected", "no-selected-character");
            if (orig) orig(context, difficulty);
            return;
        }
        copy_ref(local, sel + b_fld("game.field.frontend_selection.ref"));
    }

    const int r = refresh_character(local, pending ? p.name : nullptr);
    if (!refresh_ok(r)) {
        log_route("selected", "record-not-found");
        if (is_offline(local)) cancel_offline_launch("selected", r);
        else if (orig) orig(context, difficulty);
        return;
    }
    if (pending && is_offline(local)) select_character(ref_index(local));
    if (void* fresh = entry_at(local)) clear_reselect_if(e_name(fresh));
    if (orig) orig(context, difficulty);
}

/* ── Main-menu tick ─────────────────────────────────────────────────── */

void show_load_failed() {
    // TODO(dirty addendum): game routines that close ConfirmationModal and open a confirmation modal.
    auto close = b_fn<void(const char*)>("game.fn.ui_close_panel");
    auto open = b_fn<void(const char*, const char*, const char*)>("game.fn.ui_open_confirmation_modal");
    if (!close || !open) {
        log_unbound("Character load failed", !close ? "game.fn.ui_close_panel" : "game.fn.ui_open_confirmation_modal");
        return;
    }
    close("ConfirmationModal");
    open("d2rloader:D2RLoaderCharacterLoadFailed", "strOk", "strClose");
}

void cancel_closed_difficulty_modal() {
    PendingChoice p = {};
    take_pending(&p);
    if (!is_offline(p.ref)) return;
    uint64_t idx = 0;
    if (!find_by_name(p.name, true, &idx) && !find_by_name(p.name, false, &idx)) return;
    select_character(idx);
    std::memcpy(g_reselect, p.name, sizeof(g_reselect));
}

void update_launch_buttons() {
    // TODO(dirty addendum): game routine that enables or disables a front-end button.
    auto set_enabled = b_fn<void(void*, bool)>("game.fn.ui_set_enabled");
    auto** root = static_cast<void**>(b_var("game.var.root_ui"));
    auto find = b_fn<void*(void*, const char*)>("game.fn.ui_find_panel");
    if (!set_enabled || !root || !*root || !find) return;
    void* quick = find(*root, "QuickPlayButton");
    void* tcp = find(*root, "TCP");
    if (!quick && !tcp) return;
    uint8_t sel[128] = {};
    auto get = b_fn<void(void*)>("game.fn.frontend_get_selected");
    if (get) get(sel);
    const bool on = fld_rd<bool>(sel, b_fld("game.field.frontend_selection.valid")) &&
                    entry_at(sel + b_fld("game.field.frontend_selection.ref")) != nullptr;
    if (quick) set_enabled(quick, on);
    if (tcp) set_enabled(tcp, on);
}

} // namespace

/* ── Public entry points ────────────────────────────────────────────── */

extern "C" void ol_cr_frontend_tick(void) {
    if (!g_bind) return;
    if (g_load_failed) {
        g_load_failed = false;
        show_load_failed();
    }
    if (g_pending.valid && g_modal_open && !difficulty_modal_active()) cancel_closed_difficulty_modal();
    update_launch_buttons();
}

extern "C" bool ol_cr_frontend_has_pending(void) { return g_pending.valid; }
extern "C" const char* ol_cr_frontend_pending_name(void) { return g_pending.name; }
extern "C" const char* ol_cr_frontend_reselect_name(void) { return g_reselect; }
extern "C" bool ol_cr_frontend_difficulty_modal_open(void) { return g_modal_open; }
extern "C" bool ol_cr_frontend_load_failed(void) { return g_load_failed; }

extern "C" void ol_cr_frontend_reset_state(void) {
    clear_pending();
    std::memset(g_reselect, 0, sizeof(g_reselect));
    g_load_failed = false;
    g_warned_unbound = false;
}

extern "C" void ol_cr_register_frontend(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings) {
    g_bind = bindings;
    ol_cr_frontend_reset_state();
    if (!exports) return;
    ol_cr_export_table_register(exports, 1103, "PrepareFrontendCharacterLaunchWithEnvironmentWarning",
                                reinterpret_cast<void (*)(void)>(prepare_export));
    ol_cr_export_table_register(exports, 1066, "LaunchFrontendCharacterWithEnvironmentWarning",
                                reinterpret_cast<void (*)(void)>(launch_export));
    ol_cr_export_table_register(exports, 1067, "LaunchSelectedFrontendCharacterWithEnvironmentWarning",
                                reinterpret_cast<void (*)(void)>(launch_selected_export));
}
