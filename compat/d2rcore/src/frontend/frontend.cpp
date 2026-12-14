/*
 * frontend.cpp — Clean-room character-launch exports 1103, 1066 and 1067 (group 09).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "frontend.h"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_record.h"
#include "openloader/compat/d2rcore_tcpip.h"
#include "tables_text.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

/* Without every one of these an unbound field would read or write at offset 0, so the game launches untouched. */
extern "C" const ol_cr_required_binding_t ol_cr_frontend_launch_required[] = {
    {"game.fn.frontend_character_at", OL_CR_BIND_FN},
    {"game.fn.frontend_select_character", OL_CR_BIND_FN},
    {"game.fn.frontend_get_selected", OL_CR_BIND_FN},
    {"game.fn.ui_find_panel", OL_CR_BIND_FN},
    {"game.fn.ui_show_confirmation_modal", OL_CR_BIND_FN},
    {"game.fn.ui_name_token_init", OL_CR_BIND_FN},
    {"game.fn.ui_message_build", OL_CR_BIND_FN},
    {"game.fn.ui_message_set_argument", OL_CR_BIND_FN},
    {"game.fn.ui_free_block", OL_CR_BIND_FN},
    {"game.fn.save_system_get", OL_CR_BIND_FN},
    {"game.fn.save_container_open", OL_CR_BIND_FN},
    {"game.fn.save_container_wait_ready", OL_CR_BIND_FN},
    {"game.fn.save_handle_release", OL_CR_BIND_FN},
    {"game.fn.savefile_write", OL_CR_BIND_FN},
    {"core.fn.active_save_directory", OL_CR_BIND_FN},
    {"core.fn.leave_critical_section", OL_CR_BIND_FN},
    {"game.var.frontend_character_list", OL_CR_BIND_VAR},
    {"game.var.root_ui", OL_CR_BIND_VAR},
    {"game.var.main_menu_panel_vtable", OL_CR_BIND_VAR},
    {"game.field.char_ref.kind", OL_CR_BIND_FIELD},
    {"game.field.char_ref.index", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.name", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.tag", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.appearance", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.class", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.level", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.progress_flags", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.mode", OL_CR_BIND_FIELD},
    {"game.field.frontend_character.header_byte", OL_CR_BIND_FIELD},
    {"game.field.frontend_selection.ref", OL_CR_BIND_FIELD},
    {"game.field.frontend_selection.valid", OL_CR_BIND_FIELD},
    {"game.field.panel.active", OL_CR_BIND_FIELD},
    {"game.field.ui_message.argument", OL_CR_BIND_FIELD},
    {"game.field.widget.active", OL_CR_BIND_FIELD},
    {"game.field.widget.children", OL_CR_BIND_FIELD},
    {"game.field.widget.children_count", OL_CR_BIND_FIELD},
    {"game.field.vector.data", OL_CR_BIND_FIELD},
    {"game.field.vector.count", OL_CR_BIND_FIELD},
    {"game.field.save_handle.lock", OL_CR_BIND_FIELD},
    {"game.field.save_handle.container", OL_CR_BIND_FIELD},
    {"game.field.save_handle.engaged", OL_CR_BIND_FIELD},
    {"game.field.save_system.records", OL_CR_BIND_FIELD},
    {"game.field.save_system.record_count", OL_CR_BIND_FIELD},
    {"game.field.save_record.name", OL_CR_BIND_FIELD},
    {"game.field.save_record.files", OL_CR_BIND_FIELD},
    {"game.field.save_record.file_count", OL_CR_BIND_FIELD},
    {"game.field.savefile.data", OL_CR_BIND_FIELD},
    {"game.field.savefile.size", OL_CR_BIND_FIELD},
    {"game.field.savefile.name", OL_CR_BIND_FIELD},
    {"game.field.savefile.name_len", OL_CR_BIND_FIELD},
    {"game.field.savefile.kept", OL_CR_BIND_FIELD},
    {"game.field.savefile.tag", OL_CR_BIND_FIELD},
    {"game.const.char_ref_size", OL_CR_BIND_CONST},
    {"game.const.char_ref_kind_list", OL_CR_BIND_CONST},
    {"game.const.progress_difficulty_mask", OL_CR_BIND_CONST},
    {"game.const.progress_difficulty_choice_classic", OL_CR_BIND_CONST},
    {"game.const.progress_difficulty_choice_other", OL_CR_BIND_CONST},
    {"game.const.frontend_mode_classic", OL_CR_BIND_CONST},
    {"game.const.save_handle_size", OL_CR_BIND_CONST},
    {"game.const.save_system_slot_stride", OL_CR_BIND_CONST},
    {"game.const.ui_name_token_size", OL_CR_BIND_CONST},
    {"game.const.ui_message_size", OL_CR_BIND_CONST},
    {nullptr, OL_CR_BIND_FN},
};

/* The game's original of every wrapper export: with one unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_frontend_required[] = {
    {"game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning", OL_CR_BIND_FN},
    {"game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning", OL_CR_BIND_FN},
    {"game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

namespace {

const ol_cr_bindings_t* g_bind = nullptr;

constexpr uint32_t kD2sMagic = 0xAA55AA55;
constexpr uint32_t kCurrentVersion = 0x69;
constexpr uint32_t kExtendedVersion = 0x44520005;
constexpr uint32_t kExtendedVersionV6 = 0x44520006u;
constexpr uint32_t kOldestVersion = 0x47;
constexpr uintmax_t kRetailSizeCap = 0xFFFF;
constexpr uintmax_t kExtendedSizeCap = 0x100000;
constexpr uintmax_t kSharedStashSizeCap = 64u * 1024u * 1024u;
constexpr const char* kSharedStashNames[] = {
    "ModernSharedStashSoftCoreV2",
    "ModernSharedStashHardCoreV2",
    "SharedStashSoftCoreV2",
    "SharedStashHardCoreV2",
};
constexpr uint16_t kStatusHardcoreBit = 0x04u;
constexpr uint32_t kLocalSaveSlot = 0;
constexpr uint8_t kUnknownLevel = 255;
constexpr uint8_t kMaxClass = 7;
constexpr size_t kAppearanceLen = 11;
constexpr size_t kAppearancePad = 5;
constexpr uint64_t kMaxCachedNameLen = 1024;
constexpr size_t kMaxHandleSize = 64;
constexpr intptr_t kMaxNameTokenSize = 0x100;
constexpr intptr_t kMaxUiMessageSize = 0x200;

constexpr const char* kInfoPrefix = "Character environment launch check: ";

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

// A throwing log callback must not change what the caller does next.
void log_line(const char* level, const char* text) noexcept {
    try {
        auto fn = b_fn<void(const char*, const char*)>("core.fn.log");
        if (fn) fn(level, text);
        else std::fprintf(stderr, "[%s] %s\n", level, text);
    } catch (...) {
    }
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

void* entry_at(const void* ref) { return b_fn<void*(const void*)>("game.fn.frontend_character_at")(ref); }

uint8_t difficulty_unlock_mask(const void* e) {
    const uint16_t prog = fld_rd<uint16_t>(e, b_fld("game.field.frontend_character.progress_flags"));
    const uint8_t mode = fld_rd<uint8_t>(e, b_fld("game.field.frontend_character.mode"));
    const auto mask = static_cast<uint32_t>(b_cst("game.const.progress_difficulty_mask"));
    const bool classic = mode == static_cast<uint8_t>(b_cst("game.const.frontend_mode_classic"));
    const auto thr = static_cast<uint32_t>(b_cst(classic ? "game.const.progress_difficulty_choice_classic"
                                                         : "game.const.progress_difficulty_choice_other"));
    const uint32_t prog_val = static_cast<uint32_t>(prog) & mask;
    uint8_t unlocked = OL_COMPAT_TCPIP_DIFFICULTY_NORMAL;
    if (prog_val >= thr) unlocked |= OL_COMPAT_TCPIP_DIFFICULTY_NIGHTMARE;
    if (thr > 0 && prog_val >= thr * 2u) unlocked |= OL_COMPAT_TCPIP_DIFFICULTY_HELL;
    return unlocked;
}

bool can_choose_difficulty(const void* e) {
    return (difficulty_unlock_mask(e) & OL_COMPAT_TCPIP_DIFFICULTY_NIGHTMARE) != 0;
}

bool selected_query_bindings_bound() {
    static const ol_cr_required_binding_t kRequired[] = {
        {"game.fn.frontend_get_selected", OL_CR_BIND_FN},
        {"game.fn.frontend_character_at", OL_CR_BIND_FN},
        {"game.field.frontend_selection.valid", OL_CR_BIND_FIELD},
        {"game.field.frontend_selection.ref", OL_CR_BIND_FIELD},
        {"game.field.char_ref.kind", OL_CR_BIND_FIELD},
        {"game.field.frontend_character.name", OL_CR_BIND_FIELD},
        {"game.field.frontend_character.class", OL_CR_BIND_FIELD},
        {"game.field.frontend_character.level", OL_CR_BIND_FIELD},
        {"game.field.frontend_character.progress_flags", OL_CR_BIND_FIELD},
        {"game.field.frontend_character.mode", OL_CR_BIND_FIELD},
        {"game.const.char_ref_size", OL_CR_BIND_CONST},
        {"game.const.char_ref_kind_list", OL_CR_BIND_CONST},
        {"game.const.progress_difficulty_mask", OL_CR_BIND_CONST},
        {"game.const.progress_difficulty_choice_classic", OL_CR_BIND_CONST},
        {"game.const.progress_difficulty_choice_other", OL_CR_BIND_CONST},
        {"game.const.frontend_mode_classic", OL_CR_BIND_CONST},
    };
    for (const auto& r : kRequired)
        if (!ol_cr_bindings_is_bound(g_bind, r.name, r.kind)) return false;
    return true;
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

bool ascii_iequals(const char* a, const char* b) {
    for (size_t i = 0;; ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        if (ca == 0) return true;
    }
}

bool find_by_name(const char* name, bool exact, uint64_t* out) {
    auto* vec = static_cast<uint8_t*>(b_var("game.var.frontend_character_list"));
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
    b_fn<void(int32_t)>("game.fn.frontend_select_character")(static_cast<int32_t>(index));
}

bool difficulty_modal_active() {
    auto** root = static_cast<void**>(b_var("game.var.root_ui"));
    auto find = b_fn<void*(void*, const char*)>("game.fn.ui_find_panel");
    if (!*root) return false;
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

/* The dialog's UI messages live in fixed buffers here, so a larger game layout cannot be shown. */
bool dialog_layout_fits() {
    const intptr_t token = b_cst("game.const.ui_name_token_size");
    const intptr_t message = b_cst("game.const.ui_message_size");
    const intptr_t argument = b_fld("game.field.ui_message.argument");
    return token > 0 && token <= kMaxNameTokenSize && message > 0 && message <= kMaxUiMessageSize && argument >= 0 &&
           argument + static_cast<intptr_t>(sizeof(void*)) <= message;
}

bool handle_layout_fits() {
    const intptr_t sz = b_cst("game.const.save_handle_size");
    const intptr_t lock = b_fld("game.field.save_handle.lock");
    const intptr_t container = b_fld("game.field.save_handle.container");
    const intptr_t engaged = b_fld("game.field.save_handle.engaged");
    constexpr auto kPtr = static_cast<intptr_t>(sizeof(void*));
    if (sz <= 0 || sz > static_cast<intptr_t>(kMaxHandleSize)) return false;
    if (lock < 0 || lock > sz - kPtr) return false;
    if (container < 0 || container > sz - kPtr) return false;
    if (engaged < 0 || engaged >= sz) return false;
    if (engaged >= lock && engaged < lock + kPtr) return false;
    if (engaged >= container && engaged < container + kPtr) return false;
    return true;
}

bool widget_update_bound() {
    if (ol_cr_bindings_is_bound(g_bind, "game.const.widget_vtable_update", OL_CR_BIND_CONST)) {
        const intptr_t vslot = b_cst("game.const.widget_vtable_update");
        if (vslot >= 0 && vslot % static_cast<intptr_t>(sizeof(void*)) == 0) return true;
    }
    return ol_cr_bindings_is_bound(g_bind, "game.fn.widget_update", OL_CR_BIND_FN);
}

bool launch_bindings_bound() {
    for (const ol_cr_required_binding_t* r = ol_cr_frontend_launch_required; r->name; ++r)
        if (!ol_cr_bindings_is_bound(g_bind, r->name, r->kind)) return false;
    return widget_update_bound() && dialog_layout_fits() && handle_layout_fits();
}

bool refresh_available() {
    if (launch_bindings_bound()) return true;
    std::string missing;
    for (const ol_cr_required_binding_t* r = ol_cr_frontend_launch_required; r->name; ++r) {
        if (ol_cr_bindings_is_bound(g_bind, r->name, r->kind)) continue;
        (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, r->name, nullptr);
        missing += missing.empty() ? r->name : std::string(", ") + r->name;
    }
    if (!widget_update_bound()) {
        (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, "game.const.widget_vtable_update", nullptr);
        const char* label = "game.const.widget_vtable_update (or game.fn.widget_update)";
        missing += missing.empty() ? label : std::string(", ") + label;
    }
    if (!g_warned_unbound) {
        g_warned_unbound = true;
        std::string why;
        if (!missing.empty()) why = "unbound " + missing;
        else if (!dialog_layout_fits()) why = "the bound UI message layout does not fit";
        else why = "the bound save handle layout does not fit";
        log_line("WARN", ("pre-launch re-read unavailable: " + why).c_str());
    }
    return false;
}

/* ── .d2s summary reader (our own; the game has no routine for it) ──── */

struct D2sSummary {
    char name[49];
    uint8_t appearance[kAppearanceLen];
    uint8_t klass;
    uint8_t level;
    uint16_t status;
    uint8_t edition;
    uint8_t header_byte;
};

struct D2sLayout {
    size_t name, name_len, appearance, klass, level, status, edition, header_byte;
    bool has_edition, has_header_byte;
};

constexpr D2sLayout kLayoutCurrent = {0x12B, 48, 0x78, 0x18, 0x1B, 0x14, 0xF8, 0xF7, true, true};
constexpr D2sLayout kLayoutMiddle = {0x14, 16, 0x88, 0x28, 0x2B, 0x24, 0xD0, 0xCF, true, true};
constexpr D2sLayout kLayoutOldest = {0x08, 16, 0x26, 0x22, 0x24, 0x18, 0, 0, false, false};
constexpr uint32_t kMovedNameVersion = 0x63;
constexpr size_t kMovedNameAt = 0x10B;

template <typename T>
T rd(const std::vector<uint8_t>& b, size_t at) {
    T v;
    std::memcpy(&v, b.data() + at, sizeof(T));
    return v;
}

uint32_t d2s_checksum(const std::vector<uint8_t>& b) {
    uint32_t sum = 0;
    for (size_t i = 0; i < b.size(); ++i) {
        const uint8_t byte = (i >= 12 && i < 16) ? 0 : b[i];
        sum = ((sum << 1) | (sum >> 31)) + byte;
    }
    return sum;
}

uint8_t derive_edition(uint8_t klass, uint16_t status) {
    if (klass == kMaxClass) return 3;
    return (status & 0x20) ? 2 : 1;
}

bool parse_d2s_summary(const std::vector<uint8_t>& b, D2sSummary* out) {
    if (b.size() < 16 || rd<uint32_t>(b, 0) != kD2sMagic) return false;
    const uint32_t version = rd<uint32_t>(b, 4);
    const bool current = version == kCurrentVersion || version == kExtendedVersion;
    if (version == kExtendedVersion ? b.size() > kExtendedSizeCap
                                    : (b.size() > kRetailSizeCap || version < kOldestVersion || version > kCurrentVersion))
        return false;
    if (rd<uint32_t>(b, 8) != b.size() || rd<uint32_t>(b, 12) != d2s_checksum(b)) return false;
    const D2sLayout& l = current ? kLayoutCurrent : (version == kOldestVersion ? kLayoutOldest : kLayoutMiddle);
    if (b.size() < l.name + l.name_len || b.size() < l.edition + 1 || b.size() < l.appearance + kAppearanceLen)
        return false;
    size_t name_at = l.name;
    if (&l == &kLayoutMiddle && (version >= kMovedNameVersion || b[l.name] == 0)) name_at = kMovedNameAt;
    if (b.size() < name_at + l.name_len) return false;
    *out = {};
    std::memcpy(out->name, b.data() + name_at, l.name_len);
    std::memcpy(out->appearance, b.data() + l.appearance, kAppearanceLen);
    out->klass = b[l.klass];
    out->level = b[l.level];
    out->status = rd<uint16_t>(b, l.status);
    if (out->klass > kMaxClass) return false;
    if (current && out->level == 0) out->level = kUnknownLevel;
    out->header_byte = l.has_header_byte ? b[l.header_byte] : 0;
    out->edition = l.has_edition ? b[l.edition] : 0;
    if (out->edition < 1 || out->edition > 3) {
        if (current) return false;
        out->edition = derive_edition(out->klass, out->status);
    }
    return true;
}

/* ── The game's save system ─────────────────────────────────────────── */

class SaveHandle {
public:
    SaveHandle() { std::memset(bytes_, 0, sizeof(bytes_)); }
    ~SaveHandle() {
        if (locked_) {
            void* const lock = lock_;
            lock_ = nullptr;
            locked_ = false;
            try {
                b_fn<void(void*)>("core.fn.leave_critical_section")(lock);
            } catch (...) {
                log_line("ERROR", "Offline character load: unlocking the save container threw.");
            }
        }
        if (!opened_) return;
        opened_ = false;
        try {
            b_fn<void(void*)>("game.fn.save_handle_release")(bytes_);
        } catch (...) {
            log_line("ERROR", "Offline character load: releasing the save handle threw.");
        }
    }
    SaveHandle(const SaveHandle&) = delete;
    SaveHandle& operator=(const SaveHandle&) = delete;

    bool open(void* system, const char* name) {
        if (opened_ || !handle_layout_fits()) return false;
        b_fn<void*(void*, void*, uint32_t, const char*)>("game.fn.save_container_open")(system, bytes_, kLocalSaveSlot,
                                                                                      name);
        // Native open leaves the engaged flag clear; release is a no-op unless it is set.
        fld_wr<uint8_t>(bytes_, b_fld("game.field.save_handle.engaged"), 1);
        opened_ = true;
        void* const lock = fld_rd<void*>(bytes_, b_fld("game.field.save_handle.lock"));
        if (!lock || fld_rd<void*>(bytes_, b_fld("game.field.save_handle.container")) == nullptr) return false;
        const bool ready = b_fn<bool(void*, void*)>("game.fn.save_container_wait_ready")(bytes_, bytes_);
        if (!ready) return false;
        lock_ = lock;
        locked_ = true;
        return fld_rd<void*>(bytes_, b_fld("game.field.save_handle.container")) != nullptr;
    }

private:
    alignas(16) uint8_t bytes_[kMaxHandleSize];
    void* lock_ = nullptr;
    bool opened_ = false;
    bool locked_ = false;
};

const uint8_t* local_save_slot(const void* system) {
    return static_cast<const uint8_t*>(system) + kLocalSaveSlot * b_cst("game.const.save_system_slot_stride");
}

bool ends_with_ext(const std::string& s, const char* ext) {
    return s.size() >= 4 && ascii_casecmp(s.c_str() + s.size() - 4, ext, 4) == 0;
}

bool plain_save_name(const std::string& n, const char* ext) {
    return ends_with_ext(n, ext) && n.find("..") == std::string::npos && n.find_first_of("/\\:") == std::string::npos;
}

bool ends_with_d2s(const std::string& s) { return ends_with_ext(s, ".d2s"); }
bool ends_with_d2i(const std::string& s) { return ends_with_ext(s, ".d2i"); }
bool plain_d2s_name(const std::string& n) { return plain_save_name(n, ".d2s"); }
bool plain_d2i_name(const std::string& n) { return plain_save_name(n, ".d2i"); }

std::string cached_file_name(const void* file) {
    const auto* name = fld_rd<const char*>(file, b_fld("game.field.savefile.name"));
    const auto len = fld_rd<uint64_t>(file, b_fld("game.field.savefile.name_len"));
    if (!name || len == 0 || len > kMaxCachedNameLen) return {};
    if (std::memchr(name, '\0', static_cast<size_t>(len)) != nullptr) return {};
    return std::string(name, static_cast<size_t>(len));
}

/* Name (case-insensitive), then tag, then the only .d2s under that name; never another character's files. */
void* find_cached_file(void* system, const char* name, uint64_t tag) {
    const auto* slot = local_save_slot(system);
    const auto records = fld_rd<void**>(slot, b_fld("game.field.save_system.records"));
    const auto record_count = fld_rd<uint64_t>(slot, b_fld("game.field.save_system.record_count"));
    std::vector<void*> d2s;
    for (uint64_t r = 0; records && r < record_count; ++r) {
        if (!records[r]) continue;
        const char* rn = fld_rd<const char*>(records[r], b_fld("game.field.save_record.name"));
        if (!rn || ascii_casecmp(rn, name, 256) != 0) continue;
        const auto files = fld_rd<void**>(records[r], b_fld("game.field.save_record.files"));
        const auto file_count = fld_rd<uint64_t>(records[r], b_fld("game.field.save_record.file_count"));
        for (uint64_t f = 0; files && f < file_count; ++f)
            if (files[f] && ends_with_d2s(cached_file_name(files[f]))) d2s.push_back(files[f]);
    }
    if (tag != 0) {
        void* hit = nullptr;
        int hits = 0;
        for (void* f : d2s)
            if (fld_rd<uint64_t>(f, b_fld("game.field.savefile.tag")) == tag) {
                hit = f;
                ++hits;
            }
        if (hits == 1) return hit;
    }
    return d2s.size() == 1 ? d2s.front() : nullptr;
}

bool is_shared_stash_name(const char* name) {
    if (!name || !*name) return false;
    for (const char* known : kSharedStashNames)
        if (ascii_iequals(name, known)) return true;
    return false;
}

std::vector<std::string> collect_slot0_names(void* system, bool shared_stash_only) {
    const auto* slot = local_save_slot(system);
    const auto records = fld_rd<void**>(slot, b_fld("game.field.save_system.records"));
    const auto record_count = fld_rd<uint64_t>(slot, b_fld("game.field.save_system.record_count"));
    std::vector<std::string> names;
    for (uint64_t r = 0; records && r < record_count; ++r) {
        if (!records[r]) continue;
        const char* rn = fld_rd<const char*>(records[r], b_fld("game.field.save_record.name"));
        if (!rn || !*rn) continue;
        if (shared_stash_only && !is_shared_stash_name(rn)) continue;
        const bool seen = std::any_of(names.begin(), names.end(),
                                      [rn](const std::string& s) { return ascii_iequals(s.c_str(), rn); });
        if (!seen) names.emplace_back(rn);
    }
    return names;
}

void* find_cached_d2i_file(void* system, const char* name) {
    const auto* slot = local_save_slot(system);
    const auto records = fld_rd<void**>(slot, b_fld("game.field.save_system.records"));
    const auto record_count = fld_rd<uint64_t>(slot, b_fld("game.field.save_system.record_count"));
    void* hit = nullptr;
    int hits = 0;
    for (uint64_t r = 0; records && r < record_count; ++r) {
        if (!records[r]) continue;
        const char* rn = fld_rd<const char*>(records[r], b_fld("game.field.save_record.name"));
        if (!rn || !ascii_iequals(rn, name)) continue;
        const auto files = fld_rd<void**>(records[r], b_fld("game.field.save_record.files"));
        const auto file_count = fld_rd<uint64_t>(records[r], b_fld("game.field.save_record.file_count"));
        for (uint64_t f = 0; files && f < file_count; ++f) {
            if (!files[f] || !ends_with_d2i(cached_file_name(files[f]))) continue;
            hit = files[f];
            ++hits;
        }
    }
    if (hits != 1) return nullptr;
    return plain_d2i_name(cached_file_name(hit)) ? hit : nullptr;
}

const char* active_shared_stash_name(const D2sSummary& s) {
    const bool hardcore = (s.status & kStatusHardcoreBit) != 0;
    if (s.edition == 3) return hardcore ? "ModernSharedStashHardCoreV2" : "ModernSharedStashSoftCoreV2";
    if (s.edition == 2) return hardcore ? "SharedStashHardCoreV2" : "SharedStashSoftCoreV2";
    return nullptr;
}

bool validate_d2i_pages(const std::vector<uint8_t>& b) {
    if (b.size() < 0x40u) return false;
    size_t offset = 0;
    while (offset < b.size()) {
        const size_t remaining = b.size() - offset;
        if (remaining < 0x40u) return false;
        if (rd<uint32_t>(b, offset) != kD2sMagic) return false;
        if (rd<uint32_t>(b, offset + 4u) > 2u) return false;
        const uint32_t version = rd<uint32_t>(b, offset + 8u);
        const bool version_ok = (version >= kOldestVersion && version <= kCurrentVersion) ||
                                version == kExtendedVersion || version == kExtendedVersionV6;
        if (!version_ok) return false;
        if (rd<uint32_t>(b, offset + 0x0Cu) > 0x7FFFFFFFu) return false;
        const size_t page_len = rd<uint16_t>(b, offset + 0x10u);
        if (page_len < 0x40u || page_len > remaining) return false;
        if (b[offset + 0x14u] > 2) return false;
        offset += page_len;
    }
    return true;
}

bool read_file_capped(const std::filesystem::path& p, uintmax_t cap, std::vector<uint8_t>* out) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(p, ec);
    if (ec || size > cap) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out->resize(static_cast<size_t>(size));
    if (size == 0) return true;
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out->data()), static_cast<std::streamsize>(size)));
}

std::filesystem::path u8_path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool resolve_disk_file(const char* dir, const std::string& file_name, std::filesystem::path* out) {
    const std::filesystem::path dir_path = u8_path(dir);
    const std::filesystem::path exact = dir_path / u8_path(file_name);
    std::error_code ec;
    if (std::filesystem::is_regular_file(exact, ec)) {
        *out = exact;
        return true;
    }
    ec.clear();
    std::filesystem::directory_iterator it(dir_path, ec);
    for (std::filesystem::directory_iterator end; !ec && it != end; it.increment(ec)) {
        std::u8string entry_u8;
        try {
            entry_u8 = it->path().filename().u8string();
        } catch (...) {
            continue;
        }
        const std::string entry_name(reinterpret_cast<const char*>(entry_u8.data()), entry_u8.size());
        if (!ascii_iequals(entry_name.c_str(), file_name.c_str())) continue;
        std::error_code file_ec;
        if (std::filesystem::is_regular_file(it->path(), file_ec)) {
            *out = it->path();
            return true;
        }
    }
    return false;
}

/* Replaces the cached bytes through the game's writer and checks the result byte for byte. */
bool replace_cached_copy(void* file, const std::vector<uint8_t>& bytes) {
    const intptr_t kept_at = b_fld("game.field.savefile.kept");
    const uint32_t kept = fld_rd<uint32_t>(file, kept_at);
    const size_t wrote = b_fn<size_t(void*, const uint8_t*, size_t)>("game.fn.savefile_write")(file, bytes.data(),
                                                                                             bytes.size());
    fld_wr<uint32_t>(file, kept_at, kept);
    const auto* data = fld_rd<const uint8_t*>(file, b_fld("game.field.savefile.data"));
    const auto size = fld_rd<uint64_t>(file, b_fld("game.field.savefile.size"));
    return wrote == bytes.size() && size == bytes.size() && data &&
           std::memcmp(data, bytes.data(), bytes.size()) == 0;
}

// Never open absent containers: save_container_open allocates an empty slot-0 record when missing.
int refresh_cached_shared_stashes(void* system, const char* dir, const D2sSummary& summary) {
    if (!dir || !*dir) return OL_CR_REFRESH_RELOADED;
    const std::vector<std::string> stash_names = collect_slot0_names(system, true);
    if (stash_names.empty()) return OL_CR_REFRESH_RELOADED;
    const char* const active_name = active_shared_stash_name(summary);

    for (const std::string& record_name : stash_names) {
        const bool is_active = active_name != nullptr && ascii_iequals(record_name.c_str(), active_name);
        SaveHandle stash_handle;
        if (!stash_handle.open(system, record_name.c_str())) {
            if (is_active) return OL_CR_REFRESH_SAVE_CONTAINER_UNAVAILABLE;
            char line[512];
            std::snprintf(line, sizeof(line),
                          "Offline shared stash reload skipped: save container unavailable for \"%s\".",
                          record_name.c_str());
            log_line("WARN", line);
            continue;
        }

        void* file = find_cached_d2i_file(system, record_name.c_str());
        if (!file) continue;
        const std::string file_name = cached_file_name(file);

        std::filesystem::path path;
        if (!resolve_disk_file(dir, file_name, &path)) continue;

        std::vector<uint8_t> bytes;
        if (!read_file_capped(path, kSharedStashSizeCap, &bytes) || !validate_d2i_pages(bytes)) {
            const std::u8string shown = path.u8string();
            char line[512];
            std::snprintf(line, sizeof(line), "Offline shared stash load failed: could not read a valid D2I at \"%s\".",
                          reinterpret_cast<const char*>(shown.c_str()));
            log_line("WARN", line);
            if (is_active) return OL_CR_REFRESH_DISK_READ_FAILED;
            continue;
        }

        const auto* cached_data = fld_rd<const uint8_t*>(file, b_fld("game.field.savefile.data"));
        const auto cached_size = fld_rd<uint64_t>(file, b_fld("game.field.savefile.size"));
        if (cached_data && cached_size == static_cast<uint64_t>(bytes.size()) &&
            std::memcmp(cached_data, bytes.data(), bytes.size()) == 0)
            continue;

        if (!replace_cached_copy(file, bytes)) {
            char line[512];
            std::snprintf(line, sizeof(line),
                          "Offline shared stash reload failed: could not replace cached copy for \"%s\".",
                          file_name.c_str());
            log_line("WARN", line);
            if (is_active) return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;
            continue;
        }

        char line[512];
        std::snprintf(line, sizeof(line), "Offline shared stash reloaded from disk: file=\"%s\" bytes=%zu.",
                      file_name.c_str(), bytes.size());
        log_line("INFO", line);
    }
    return OL_CR_REFRESH_RELOADED;
}

void apply_summary(void* entry, const D2sSummary& s) {
    auto* e = static_cast<uint8_t*>(entry);
    const intptr_t app = b_fld("game.field.frontend_character.appearance");
    std::memcpy(e + app, s.appearance, kAppearanceLen);
    std::memset(e + app + kAppearanceLen, 0, kAppearancePad);
    fld_wr<uint8_t>(entry, b_fld("game.field.frontend_character.class"), s.klass);
    fld_wr<uint8_t>(entry, b_fld("game.field.frontend_character.level"), s.level);
    fld_wr<uint16_t>(entry, b_fld("game.field.frontend_character.progress_flags"), s.status);
    fld_wr<uint8_t>(entry, b_fld("game.field.frontend_character.mode"), s.edition);
    fld_wr<uint8_t>(entry, b_fld("game.field.frontend_character.header_byte"), s.header_byte);
}

int refresh_offline(void* entry) {
    void* system = b_fn<void*()>("game.fn.save_system_get")();
    if (!system) return OL_CR_REFRESH_SAVE_CONTAINER_UNAVAILABLE;
    const char* name = e_name(entry);
    std::string dir;
    D2sSummary summary{};
    {
        // Close the character SaveHandle before opening any shared-stash SaveHandle.
        SaveHandle handle;
        if (!handle.open(system, name)) return OL_CR_REFRESH_SAVE_CONTAINER_UNAVAILABLE;

        void* file = find_cached_file(system, name, fld_rd<uint64_t>(entry, b_fld("game.field.frontend_character.tag")));
        if (!file) return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;
        const std::string file_name = cached_file_name(file);
        const char* active_dir = b_fn<const char*()>("core.fn.active_save_directory")();
        if (!active_dir || !*active_dir || !plain_d2s_name(file_name)) {
            log_line("WARN", "Offline character load failed: the cached save filename or active save directory "
                             "could not be resolved.");
            return OL_CR_REFRESH_DISK_READ_FAILED;
        }
        dir = active_dir;
        const std::filesystem::path path = u8_path(dir) / u8_path(file_name);

        std::vector<uint8_t> bytes;
        if (!read_file_capped(path, kExtendedSizeCap, &bytes) || !parse_d2s_summary(bytes, &summary)) {
            const std::u8string shown = path.u8string();
            char line[512];
            std::snprintf(line, sizeof(line), "Offline character load failed: could not read a valid D2S at \"%s\".",
                          reinterpret_cast<const char*>(shown.c_str()));
            log_line("WARN", line);
            return OL_CR_REFRESH_DISK_READ_FAILED;
        }
        if (ascii_casecmp(summary.name, name, 256) != 0) return OL_CR_REFRESH_DISK_READ_FAILED;
        if (!replace_cached_copy(file, bytes)) return OL_CR_REFRESH_CACHE_FILE_NOT_FOUND;
    }
    const int stash_rc = refresh_cached_shared_stashes(system, dir.c_str(), summary);
    if (stash_rc != OL_CR_REFRESH_RELOADED) return stash_rc;
    apply_summary(entry, summary);
    return OL_CR_REFRESH_RELOADED;
}

int refresh_character(const uint8_t* ref, const char* expected) {
    if (!ref) return OL_CR_REFRESH_INVALID_CHARACTER;
    if (!is_offline(ref)) return OL_CR_REFRESH_ONLINE;
    void* entry = entry_at(ref);
    if (!entry || e_name(entry)[0] == '\0') return OL_CR_REFRESH_INVALID_CHARACTER;
    if (expected && ascii_casecmp(expected, e_name(entry), 256) != 0) return OL_CR_REFRESH_CHARACTER_CHANGED;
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

bool forward_launch(uint32_t difficulty, void* ref) {
    auto orig = b_fn<uintptr_t(uint32_t, void*)>("game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning");
    if (!orig) {
        log_line("ERROR", "Character launch: game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning is unbound");
        return false;
    }
    orig(difficulty, ref);
    return true;
}

/* ── 1103 PrepareFrontendCharacterLaunchWithEnvironmentWarning ──────── */

void prepare_launch(void* ref) {
    clear_pending();
    auto orig = b_fn<void(void*)>("game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning");

    if (!ref) {
        log_route("prepare", "no-character-index");
        return;
    }
    if (!refresh_available()) {
        if (orig) orig(ref);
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

bool launch_character(uint32_t difficulty, void* ref_in) {
    PendingChoice p = {};
    const bool pending = take_pending(&p);

    if (!pending && !ref_in) {
        log_route("direct", "no-character-index");
        return false;
    }
    if (!refresh_available()) return ref_in && forward_launch(difficulty, ref_in);

    uint8_t local[OL_CR_FRONTEND_REF_MAX] = {};
    if (pending) {
        if (!resolve_pending(&p)) return false;
        std::memcpy(local, p.ref, sizeof(local));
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
        return forward_launch(difficulty, pending ? static_cast<void*>(local) : ref_in);
    }
    if (pending && is_offline(local)) select_character(ref_index(local));
    if (void* fresh = entry_at(local)) clear_reselect_if(e_name(fresh));
    return forward_launch(difficulty, local);
}

/* ── 1067 LaunchSelectedFrontendCharacterWithEnvironmentWarning ─────── */

void launch_selected(uint64_t context, uint32_t difficulty) {
    PendingChoice p = {};
    const bool pending = take_pending(&p);
    auto orig = b_fn<void(uint64_t, uint32_t)>(
        "game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning");

    if (!refresh_available()) {
        if (orig) orig(context, difficulty);
        return;
    }
    uint8_t local[OL_CR_FRONTEND_REF_MAX] = {};
    if (pending) {
        if (!resolve_pending(&p)) return;
        std::memcpy(local, p.ref, sizeof(local));
    } else {
        uint8_t sel[128] = {};
        b_fn<void(void*)>("game.fn.frontend_get_selected")(sel);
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

/* ── Exception barrier: nothing may unwind into game frames ─────────── */

constexpr const char* kExceptionLine = "Offline character launch failed: an internal exception was caught.";

void prepare_export(void* ref) {
    try {
        prepare_launch(ref);
    } catch (...) {
        log_line("ERROR", kExceptionLine);
    }
}

bool launch_export(uint32_t difficulty, void* ref) {
    try {
        return launch_character(difficulty, ref);
    } catch (...) {
        log_line("ERROR", kExceptionLine);
        return false;
    }
}

void launch_selected_export(uint64_t context, uint32_t difficulty) {
    try {
        launch_selected(context, difficulty);
    } catch (...) {
        log_line("ERROR", kExceptionLine);
    }
}

/* ── Main-menu tick ─────────────────────────────────────────────────── */

/* A button action built by the game; the game allocates its argument and the caller frees it. */
class ClosePanelMessage {
public:
    explicit ClosePanelMessage(const char* panel) {
        auto token = b_fn<void*(void*, const char*)>("game.fn.ui_name_token_init");
        alignas(16) uint8_t target[kMaxNameTokenSize] = {};
        alignas(16) uint8_t command[kMaxNameTokenSize] = {};
        token(target, "PanelManager");
        token(command, "ClosePanel");
        b_fn<void*(void*, const void*, const void*)>("game.fn.ui_message_build")(bytes_, target, command);
        b_fn<void*(void*, const char*)>("game.fn.ui_message_set_argument")(bytes_, panel);
    }
    ~ClosePanelMessage() {
        uint8_t* slot = bytes_ + b_fld("game.field.ui_message.argument");
        void* argument = fld_rd<void*>(slot, 0);
        if (!argument) return;
        try {
            b_fn<void(void*, void*)>("game.fn.ui_free_block")(slot, argument);
        } catch (...) {
            log_line("ERROR", "Character load failed dialog: freeing a message argument threw.");
        }
        fld_wr<void*>(slot, 0, nullptr);
    }
    ClosePanelMessage(const ClosePanelMessage&) = delete;
    ClosePanelMessage& operator=(const ClosePanelMessage&) = delete;

    const void* get() const { return bytes_; }

private:
    alignas(16) uint8_t bytes_[kMaxUiMessageSize] = {};
};

std::string loader_text(const char* ns, const char* key) {
    const char* text = ol::cr::tables::text_lookup(ns, key, true);
    return text ? text : ol::cr::tables::missing_text();
}

/* The last child of the root UI is drawn on top. */
void bring_to_front(const char* name) {
    void* root = *static_cast<void**>(b_var("game.var.root_ui"));
    if (!root) return;
    void* panel = b_fn<void*(void*, const char*)>("game.fn.ui_find_panel")(root, name);
    void** children = fld_rd<void**>(root, b_fld("game.field.widget.children"));
    const int32_t count = fld_rd<int32_t>(root, b_fld("game.field.widget.children_count"));
    if (!panel || !children || count <= 0) return;
    void** end = children + count;
    void** at = std::find(children, end, panel);
    if (at != end) std::rotate(at, at + 1, end);
}

void show_load_failed() {
    const std::string prompt = loader_text("d2rloader", "d2rloader:D2RLoaderCharacterLoadFailed");
    const std::string confirm_label = loader_text("d2r", "strOk");
    const std::string dismiss_label = loader_text("d2r", "strClose");
    {
        const ClosePanelMessage on_confirm("ConfirmationModal");
        const ClosePanelMessage on_dismiss("ConfirmationModal");
        auto show = b_fn<void(const char*, const char*, const char*, const void*, const void*, uint8_t)>(
            "game.fn.ui_show_confirmation_modal");
        show(prompt.c_str(), confirm_label.c_str(), dismiss_label.c_str(), on_confirm.get(), on_dismiss.get(), 1);
    }
    bring_to_front("ConfirmationModal");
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

void update_launch_buttons(void* main_menu) {
    // TODO(dirty addendum): game routine that enables or disables a front-end button.
    auto set_enabled = b_fn<void(void*, bool)>("game.fn.ui_set_enabled");
    auto find = b_fn<void*(void*, const char*)>("game.fn.widget_find_child");
    if (!set_enabled || !find) return;
    void* quick = find(main_menu, "QuickPlayButton");
    void* tcp = find(main_menu, "TCP");
    if (!quick && !tcp) return;
    uint8_t sel[128] = {};
    b_fn<void(void*)>("game.fn.frontend_get_selected")(sel);
    const bool on = fld_rd<bool>(sel, b_fld("game.field.frontend_selection.valid")) &&
                    entry_at(sel + b_fld("game.field.frontend_selection.ref")) != nullptr;
    if (quick) set_enabled(quick, on);
    if (tcp) set_enabled(tcp, on);
}

} // namespace

/* ── Public entry points ────────────────────────────────────────────── */

extern "C" bool ol_compat_get_selected_offline_character(ol_compat_selected_character_t* out) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));
    try {
        if (!g_bind || !selected_query_bindings_bound()) return false;
        const size_t rsz = ref_size();
        if (rsz == 0 || rsz > OL_COMPAT_SELECTED_CHAR_REF_MAX) return false;
        const intptr_t valid_off = b_fld("game.field.frontend_selection.valid");
        const intptr_t ref_off = b_fld("game.field.frontend_selection.ref");
        uint8_t sel[128] = {};
        if (valid_off < 0 || static_cast<size_t>(valid_off) + sizeof(bool) > sizeof(sel)) return false;
        if (ref_off < 0 || static_cast<size_t>(ref_off) + rsz > sizeof(sel)) return false;
        b_fn<void(void*)>("game.fn.frontend_get_selected")(sel);
        if (!fld_rd<bool>(sel, valid_off)) return false;
        const uint8_t* ref = sel + ref_off;
        if (!is_offline(ref)) return false;
        void* e = entry_at(ref);
        if (!e) return false;
        out->selected = true;
        out->offline = true;
        out->class_id = fld_rd<uint8_t>(e, b_fld("game.field.frontend_character.class"));
        out->level = fld_rd<uint8_t>(e, b_fld("game.field.frontend_character.level"));
        out->difficulty_mask = difficulty_unlock_mask(e);
        out->ref_size = static_cast<uint8_t>(rsz);
        std::memcpy(out->ref, ref, rsz);
        std::strncpy(out->name, e_name(e), sizeof(out->name) - 1);
        out->name[sizeof(out->name) - 1] = '\0';
        return true;
    } catch (...) {
        std::memset(out, 0, sizeof(*out));
        return false;
    }
}

extern "C" void ol_cr_frontend_tick(void* main_menu) {
    try {
        if (!g_bind || !main_menu || !launch_bindings_bound()) return;
        if (g_load_failed) {
            g_load_failed = false;
            show_load_failed();
        }
        if (g_pending.valid && g_modal_open && !difficulty_modal_active()) cancel_closed_difficulty_modal();
        update_launch_buttons(main_menu);
    } catch (...) {
        log_line("ERROR", kExceptionLine);
    }
}

extern "C" bool ol_cr_frontend_save_system_idle(void) {
    try {
        if (!g_bind || !launch_bindings_bound()) return true;
        void* system = b_fn<void*()>("game.fn.save_system_get")();
        if (!system) return true;
        const std::vector<std::string> names = collect_slot0_names(system, false);
        const intptr_t kept_at = b_fld("game.field.savefile.kept");
        for (const std::string& name : names) {
            SaveHandle handle;
            if (!handle.open(system, name.c_str())) return false;
            const auto* slot = local_save_slot(system);
            const auto records = fld_rd<void**>(slot, b_fld("game.field.save_system.records"));
            const auto record_count = fld_rd<uint64_t>(slot, b_fld("game.field.save_system.record_count"));
            for (uint64_t r = 0; records && r < record_count; ++r) {
                if (!records[r]) continue;
                const char* rn = fld_rd<const char*>(records[r], b_fld("game.field.save_record.name"));
                if (!rn || !ascii_iequals(rn, name.c_str())) continue;
                const auto files = fld_rd<void**>(records[r], b_fld("game.field.save_record.files"));
                const auto file_count = fld_rd<uint64_t>(records[r], b_fld("game.field.save_record.file_count"));
                for (uint64_t f = 0; files && f < file_count; ++f) {
                    if (!files[f]) continue;
                    const uint32_t kept = fld_rd<uint32_t>(files[f], kept_at);
                    // States 1 (queued write), 4 (dirty in RAM), and 5 (pending delete) are busy.
                    if (kept == 1u || kept == 4u || kept == 5u) return false;
                }
            }
        }
        return true;
    } catch (...) {
        log_line("ERROR", "Save system idle probe threw.");
        return true;
    }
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
