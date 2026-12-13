/*
 * tables_core.cpp - Module state and core helpers for Group 06.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "tables_internal.h"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_record.hpp"
#include "../items/items_types.h"
#include <limits>
#include <new>
#include <type_traits>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ol::cr::tables {

const ol_cr_bindings_t* g_bind = nullptr;
TcsOps g_tcs{};
std::vector<std::string> g_tcs_log;

thread_local constinit std::jmp_buf g_intercept_jmp = {};
thread_local constinit bool g_intercept_active = false;
thread_local constinit char g_last_fatal[2048] = {};
thread_local constinit int g_last_exit_code = 0;

static thread_local ThreadState t_state{};
ThreadState& tls() { return t_state; }

// ── Error handling ──────────────────────────────────────────
#ifdef _WIN32
// Same switch the boot lane and the mapper launcher use: 1, true, yes or on, any case.
static bool DialogsSuppressed() {
    char v[8] = {};
    DWORD n = GetEnvironmentVariableA("OPENLOADER_NO_DIALOGS", v, sizeof(v));
    if (n == 0 || n >= sizeof(v)) return false;
    return iequals(v, "1") || iequals(v, "true") || iequals(v, "yes") || iequals(v, "on");
}
#endif

[[noreturn]] static void StopStartup(const char* title, int exit_code, bool hard = false) {
    TablesLog("ERROR", g_last_fatal);
    if (hard) ol::cr::record::fatal_hard(0, g_last_fatal);
    else ol::cr::record::fatal(0, g_last_fatal);
    g_last_exit_code = exit_code;
    if (g_intercept_active) std::longjmp(g_intercept_jmp, 1);
#ifdef _WIN32
    if (!DialogsSuppressed())
        MessageBoxA(nullptr, g_last_fatal, title,
                    MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exit_code));
#else
    (void)title;
#endif
    std::_Exit(exit_code);
}

static void FormatTableFatal(const char* table, int64_t row, const char* check) {
    if (!check) check = "an unspecified check failed";
    int n = 0;
    if (table && row >= 0)
        n = std::snprintf(g_last_fatal, sizeof(g_last_fatal),
            "Table check failed: %s, row %lld: %s.", table, static_cast<long long>(row), check);
    else if (table)
        n = std::snprintf(g_last_fatal, sizeof(g_last_fatal),
            "Table check failed: %s: %s.", table, check);
    else
        n = std::snprintf(g_last_fatal, sizeof(g_last_fatal), "Table check failed: %s.", check);
    if (n > 0 && static_cast<size_t>(n) < sizeof(g_last_fatal))
        std::snprintf(g_last_fatal + n, sizeof(g_last_fatal) - static_cast<size_t>(n),
            " D2RLoader stopped startup instead of running the game with this table.");
}

[[noreturn]] void TableFatal(const char* table, int64_t row, const char* check) {
    FormatTableFatal(table, row, check);
    StopStartup("D2RLoader Table Error", kTableCheckExitCode);
}

[[noreturn]] void TableFatalHard(const char* table, int64_t row, const char* check) {
    FormatTableFatal(table, row, check);
    StopStartup("D2RLoader Table Error", kTableCheckExitCode, true);
}

void TablesLog(const char* level, const char* msg) {
    auto log = g_bind ? bfn<void(const char*, const char*)>("core.fn.log") : nullptr;
    if (log) {
        log(level, msg ? msg : "");
        return;
    }
    // Without a host log the message still reaches stderr before an abort.
    std::fprintf(stderr, "[tables] %s: %s\n", level ? level : "", msg ? msg : "");
    std::fflush(stderr);
}

[[noreturn]] void ExcelDialogFatal(int kind, const char* table,
                                   const char* reason) {
    if (!reason)
        reason = (kind == 0) ? "unknown compatibility failure"
                             : "unknown compilation failure";
    if (kind == 0) {
        std::snprintf(g_last_fatal, sizeof(g_last_fatal),
            "Excel compiled-code page could not be loaded safely: %s (%s). "
            "D2RLoader stopped startup instead of using formula offsets "
            "with the wrong code.",
            table ? table : "", reason);
    } else {
        std::snprintf(g_last_fatal, sizeof(g_last_fatal),
            "Excel TXT table could not be loaded: %s (reason=%s). "
            "D2RLoader stopped startup instead of silently falling back "
            "to a BIN while full TXT loading is active.",
            table ? table : "", reason);
    }
    StopStartup("D2RLoader Excel Error", kExcelDialogExitCode);
}

// ── Table rows ──────────────────────────────────────────────
TableRows::TableRows(const char* table, const char* stride_const) : stride(0) {
    intptr_t s = bcon(stride_const);
    if (s <= 0) {
        char msg[256];
        std::snprintf(msg, sizeof(msg), "row stride %s is not bound", stride_const);
        TableFatal(table, kNoRow, msg);
    }
    stride = static_cast<size_t>(s);
}

// ── Game seed step ──────────────────────────────────────────
uint32_t SeedStep(void* sp) {
    auto lo_o = bfld("game.field.seed_pair.lo");
    auto hi_o = bfld("game.field.seed_pair.hi");
    uint32_t lo = fr<uint32_t>(sp, lo_o);
    uint32_t hi = fr<uint32_t>(sp, hi_o);
    uint64_t x = static_cast<uint64_t>(lo) * 1791398085ULL + hi;
    lo = static_cast<uint32_t>(x & 0xFFFFFFFFULL);
    hi = static_cast<uint32_t>(x >> 32);
    fw(sp, lo_o, lo);
    fw(sp, hi_o, hi);
    return lo;
}

// ── Game vector operations ──────────────────────────────────
int64_t VecCapacity(const void* v) {
    auto raw = fr<uint64_t>(v, bfld("game.field.vector.capacity"));
    return static_cast<int64_t>(raw & ~kVecExternalBit);
}

bool VecExternal(const void* v) {
    return (fr<uint64_t>(v, bfld("game.field.vector.capacity")) & kVecExternalBit) != 0;
}

void VecSetCapacity(void* v, int64_t cap, bool external) {
    uint64_t raw = static_cast<uint64_t>(cap) & ~kVecExternalBit;
    fw(v, bfld("game.field.vector.capacity"), external ? (raw | kVecExternalBit) : raw);
}

int64_t VecElemLimit(size_t es) {
    if (es == 0) return 0;
    return INT64_MAX / static_cast<int64_t>(es);
}

void VecGrow(void* v, int64_t n, size_t es) {
    auto dd = bfld("game.field.vector.data");
    auto cc = bfld("game.field.vector.count");
    int64_t cap = VecCapacity(v);
    if (n <= cap) return;
    int64_t lim = VecElemLimit(es);
    int64_t nc = cap + cap / 2;
    if (nc > lim) nc = lim;
    if (nc < n) nc = n;
    auto af = mem_alloc_fn();
    auto ff = mem_free_fn();
    void* nb = af(static_cast<size_t>(nc) * es, kTableAlign);
    if (!nb) TableFatalHard(nullptr, kNoRow, "game vector storage allocation failed");
    int64_t cnt = fr<int64_t>(v, cc);
    void* old = fr<void*>(v, dd);
    if (old && cnt > 0)
        std::memcpy(nb, old, static_cast<size_t>(cnt) * es);
    if (old && !VecExternal(v)) ff(old);
    fw(v, dd, nb);
    VecSetCapacity(v, nc, false);
}

void VecResize(void* v, int64_t n, size_t es) {
    if (n > VecElemLimit(es)) TableFatalHard(nullptr, kNoRow, "game vector element count exceeds the size limit");
    VecGrow(v, n, es);
    auto dd = bfld("game.field.vector.data");
    auto cc = bfld("game.field.vector.count");
    int64_t cnt = fr<int64_t>(v, cc);
    if (n > cnt) {
        void* d = fr<void*>(v, dd);
        std::memset(static_cast<char*>(d) + static_cast<size_t>(cnt) * es,
                    0, static_cast<size_t>(n - cnt) * es);
    }
    fw(v, cc, n);
}

// ── String store ────────────────────────────────────────────
static StringStore g_stores[13];

int current_language() {
    auto fn = bfn<int()>("game.fn.get_language");
    if (!fn) return 0;
    int l = fn();
    return (l >= 0 && l <= 12) ? l : 0;
}

StringStore& get_store(int lang) {
    return g_stores[(lang >= 0 && lang <= 12) ? lang : 0];
}
StringStore& get_store() { return get_store(current_language()); }

bool is_valid_namespace(const char* s, size_t len) {
    if (!s || len == 0) return false;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
            continue;
        if (c == '%' && i + 2 < len) {
            auto hx = [](char ch) {
                return (ch >= '0' && ch <= '9') ||
                       (ch >= 'A' && ch <= 'F') ||
                       (ch >= 'a' && ch <= 'f');
            };
            if (hx(s[i+1]) && hx(s[i+2])) { i += 2; continue; }
        }
        return false;
    }
    return true;
}

std::string qualify_key(const char* ns, const char* key, std::string* err) {
    if (!key || key[0] == '\0') {
        if (err) *err = "The key is empty.";
        return {};
    }
    for (const char* p = key; *p; ++p) {
        if (*p == '\0') break;
    }
    const char* colon = std::strchr(key, ':');
    if (colon) {
        size_t ns_len = static_cast<size_t>(colon - key);
        if (!is_valid_namespace(key, ns_len)) {
            if (err) *err = "The part before ':' is not a valid namespace. "
                            "Use a key such as d2r:Key or your_mod:Key.";
            return {};
        }
        const char* after = colon + 1;
        if (*after == '\0') {
            if (err) *err = "The string name after ':' is empty.";
            return {};
        }
        if (std::strchr(after, ':')) {
            if (err) *err = "The key contains more than one ':'. "
                            "Use namespace:Key with one separator.";
            return {};
        }
        return std::string(key);
    }
    if (!ns || !is_valid_namespace(ns, std::strlen(ns))) {
        if (err) *err = "The string key could not be qualified.";
        return {};
    }
    return std::string(ns) + ":" + key;
}

const char* missing_text() {
    auto* p = static_cast<const char**>(bvar("game.var.missing_text"));
    if (p && *p) return *p;
    return "";
}

const char* text_lookup(const char* ns, const char* key, bool platform) {
    std::string qk = qualify_key(ns, key);
    if (qk.empty()) return nullptr;
    auto& st = get_store();
    std::lock_guard lk(st.mtx);
    if (platform) {
        auto* ck = static_cast<int*>(bvar("game.var.controller_kind"));
        bool ctrl = false;
        auto glp = bfn<void*()>("game.fn.get_launch_parameters");
        if (glp) {
            void* lp = glp();
            if (lp) ctrl = fr<bool>(lp, bfld("game.field.launch_params.controller_ui"));
        }
        if (ctrl && ck) {
            const char* suf = nullptr;
            int k = *ck;
            if (k == 0 || k == 8) suf = "_xbox";
            else if (k == 2) suf = "_ps4";
            else if (k == 3) suf = "_ps5";
            else if (k >= 4 && k <= 7) suf = "_switch";
            if (suf) {
                size_t cp = qk.find(':');
                std::string pk = qk.substr(0, cp + 1) + qk.substr(cp + 1) + suf;
                auto it = st.by_key.find(pk);
                if (it != st.by_key.end() && it->second.has_text) return it->second.text.c_str();
            }
        }
    }
    auto it = st.by_key.find(qk);
    if (it != st.by_key.end() && it->second.has_text) return it->second.text.c_str();
    return nullptr;
}

uint32_t resolve_string_id(const char* qkey, const char*, bool* out_err) {
    auto& st = get_store();
    std::lock_guard lk(st.mtx);
    auto it = st.by_key.find(qkey);
    if (it != st.by_key.end() && it->second.has_id) return it->second.id;
    if (it != st.by_key.end()) {
        uint32_t mx = static_cast<uint32_t>(bcon("game.const.string_id_max"));
        uint32_t cur = st.pool_cursor;
        while (cur < mx && st.id_to_key.count(cur)) ++cur;
        if (cur >= mx) {
            if (out_err) *out_err = true;
            return 0;
        }
        it->second.has_id = true;
        it->second.id = cur;
        st.id_to_key[cur] = qkey;
        st.pool_cursor = cur + 1;
        return cur;
    }
    if (out_err) *out_err = true;
    return 0;
}

static_assert(std::is_standard_layout_v<ol::cr::items::ItemSettings>);
static_assert(std::is_trivially_copyable_v<ol::cr::items::ItemSettings>);

struct ShowLevelBankSnapshot {
    const void* rows_ptr = nullptr;
    size_t count = 0;
    bool applied = false;
    std::vector<uint8_t> orig_show_level;
};

static std::mutex g_show_level_mtx;
static ShowLevelBankSnapshot g_show_level_banks[4];
static bool g_show_level_logged_unbound = false;

static bool IsDisplayLevelMiscCode(const char code[4]) {
    if (code[3] != ' ' && code[3] != '\0') return false;
    constexpr const char* kCodes[] = {"cm1", "cm2", "cm3", "rin", "jew", "amu"};
    for (const char* want : kCodes) {
        if (std::memcmp(code, want, 3) == 0) return true;
    }
    return false;
}

void ResetDisplayItemLevels() {
    std::lock_guard lk(g_show_level_mtx);
    for (auto& snap : g_show_level_banks) snap = {};
    g_show_level_logged_unbound = false;
}

void ApplyDisplayItemLevels() {
    static constexpr ol_cr_required_binding_t kNeeded[] = {
        {"svc.settings.items",                    OL_CR_BIND_FN},
        {"game.fn.get_data_tables",               OL_CR_BIND_FN},
        {"game.field.tables.items.rows",          OL_CR_BIND_FIELD},
        {"game.field.tables.items.count",         OL_CR_BIND_FIELD},
        {"game.field.tables.items.weapons_begin", OL_CR_BIND_FIELD},
        {"game.field.tables.items.armor_begin",   OL_CR_BIND_FIELD},
        {"game.field.tables.items.misc_begin",    OL_CR_BIND_FIELD},
        {"game.const.item_record_stride",         OL_CR_BIND_CONST},
        {"game.field.item_record.code",           OL_CR_BIND_FIELD},
        {"game.field.item_record.show_level",     OL_CR_BIND_FIELD},
    };
    const char* missing = g_bind ? nullptr : "bindings";
    for (const auto& need : kNeeded) {
        if (!missing && !ol_cr_bindings_is_bound(g_bind, need.name, need.kind))
            missing = need.name;
    }
    if (missing) {
        bool should_log = false;
        {
            std::lock_guard lk(g_show_level_mtx);
            if (!g_show_level_logged_unbound) {
                g_show_level_logged_unbound = true;
                should_log = true;
            }
        }
        if (should_log) {
            char msg[256];
            std::snprintf(msg, sizeof(msg),
                "Display item levels skipped: %s is not bound.", missing);
            TablesLog("WARN", msg);
        }
        return;
    }

    auto get_settings = bfn<ol::cr::items::ItemSettings()>("svc.settings.items");
    auto get_data_tables = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    if (!get_settings || !get_data_tables) return;

    const intptr_t rows_off       = bfld("game.field.tables.items.rows");
    const intptr_t count_off      = bfld("game.field.tables.items.count");
    const intptr_t weapons_off    = bfld("game.field.tables.items.weapons_begin");
    const intptr_t armor_off      = bfld("game.field.tables.items.armor_begin");
    const intptr_t misc_off       = bfld("game.field.tables.items.misc_begin");
    const intptr_t raw_stride     = bcon("game.const.item_record_stride");
    const intptr_t code_off       = bfld("game.field.item_record.code");
    const intptr_t show_level_off = bfld("game.field.item_record.show_level");

    if (rows_off < 0 || count_off < 0 || weapons_off < 0 || armor_off < 0 || misc_off < 0 ||
        raw_stride <= 0 || code_off < 0 || show_level_off < 0)
        return;

    const size_t stride = static_cast<size_t>(raw_stride);
    const size_t code_u = static_cast<size_t>(code_off);
    const size_t show_u = static_cast<size_t>(show_level_off);
    if (show_u >= stride || code_u > stride || stride - code_u < 4) return;

    const bool enabled = get_settings().display_item_levels;

    std::lock_guard lk(g_show_level_mtx);
    for (uint8_t bank = 0; bank < 4; ++bank) {
        auto& snap = g_show_level_banks[bank];
        void* T = get_data_tables(static_cast<uint32_t>(bank));
        if (!T) {
            snap = {};
            continue;
        }
        auto* rows = fr<uint8_t*>(T, rows_off);
        const int32_t raw_count = fr<int32_t>(T, count_off);
        if (!rows || raw_count <= 0) {
            snap = {};
            continue;
        }
        const size_t count = static_cast<size_t>(raw_count);
        if (count > std::numeric_limits<size_t>::max() / stride) {
            snap = {};
            continue;
        }
        const size_t total_bytes = count * stride;
        const uintptr_t rows_addr = reinterpret_cast<uintptr_t>(rows);
        if (total_bytes > std::numeric_limits<uintptr_t>::max() - rows_addr) {
            snap = {};
            continue;
        }
        const uintptr_t end_addr = rows_addr + total_bytes;

        if (snap.rows_ptr != rows || snap.count != count || snap.orig_show_level.size() != count) {
            snap = {};
            if (!enabled) continue;
            snap.rows_ptr = rows;
            snap.count = count;
            snap.orig_show_level.resize(count);
            for (size_t i = 0; i < count; ++i) {
                snap.orig_show_level[i] = fr<uint8_t>(rows + i * stride, show_level_off);
            }
        } else if (!enabled && !snap.applied) {
            continue;
        }

        const auto* weapons_begin = fr<const uint8_t*>(T, weapons_off);
        const auto* armor_begin   = fr<const uint8_t*>(T, armor_off);
        const auto* misc_begin    = fr<const uint8_t*>(T, misc_off);
        const auto* items_end     = rows + total_bytes;

        bool wrote = false;
        auto apply_range = [&](const uint8_t* begin, const uint8_t* end, bool filter_misc) {
            if (!begin || !end) return;
            const uintptr_t b_addr = reinterpret_cast<uintptr_t>(begin);
            const uintptr_t e_addr = reinterpret_cast<uintptr_t>(end);
            if (b_addr < rows_addr || e_addr > end_addr || b_addr >= e_addr) return;
            const uintptr_t start_off = b_addr - rows_addr;
            const uintptr_t span_bytes = e_addr - b_addr;
            if ((start_off % stride) != 0 || (span_bytes % stride) != 0) return;
            const size_t first_idx = static_cast<size_t>(start_off / stride);
            const size_t range_count = static_cast<size_t>(span_bytes / stride);
            for (size_t i = 0; i < range_count; ++i) {
                const size_t idx = first_idx + i;
                uint8_t* p = rows + idx * stride;
                if (filter_misc) {
                    char code[4];
                    std::memcpy(code, p + code_u, sizeof(code));
                    if (!IsDisplayLevelMiscCode(code)) continue;
                }
                const uint8_t target = enabled ? uint8_t{1} : snap.orig_show_level[idx];
                if (fr<uint8_t>(p, show_level_off) != target) {
                    fw(p, show_level_off, target);
                    wrote = true;
                }
            }
        };

        apply_range(weapons_begin, armor_begin, false);
        apply_range(armor_begin, misc_begin, false);
        apply_range(misc_begin, items_end, true);
        if (enabled) {
            if (wrote) snap.applied = true;
        } else {
            snap.applied = false;
        }
    }
}

} // namespace ol::cr::tables

extern "C" const char* ol_cr_string_lookup_by_key(const char* ns, const char* key, bool platform) {
    try {
        return ol::cr::tables::text_lookup(ns, key, platform);
    } catch (...) {
        return nullptr;
    }
}

extern "C" void ol_cr_sync_display_item_levels(void) {
    try {
        ol::cr::tables::ApplyDisplayItemLevels();
    } catch (...) {
    }
}
