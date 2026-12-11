/*
 * tables_internal.h - Internal types and helpers for Group 06 (tables).
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OL_CR_TABLES_INTERNAL_H
#define OL_CR_TABLES_INTERNAL_H

#include "openloader/compat/d2rcore_seam.h"
#include "tables_text.h"
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <csetjmp>
#include <climits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <mutex>
#include <algorithm>
#include <cctype>

namespace ol::cr::tables {

// ── Module state ────────────────────────────────────────────
extern const ol_cr_bindings_t* g_bind;

// ── Binding access helpers ──────────────────────────────────
template<typename Fn>
Fn* bfn(const char* n) {
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(g_bind, n));
}
inline void* bvar(const char* n) { return ol_cr_bindings_get_var(g_bind, n); }
inline intptr_t bfld(const char* n) { return ol_cr_bindings_get_field(g_bind, n); }
inline intptr_t bcon(const char* n) { return ol_cr_bindings_get_const(g_bind, n); }
inline ol_cr_mem_alloc_fn mem_alloc_fn() {
    return reinterpret_cast<ol_cr_mem_alloc_fn>(ol_cr_bindings_get_fn(g_bind, "game.fn.mem_alloc"));
}
inline ol_cr_mem_free_fn mem_free_fn() {
    return reinterpret_cast<ol_cr_mem_free_fn>(ol_cr_bindings_get_fn(g_bind, "game.fn.mem_free"));
}
// Game vectors and table rows are 16-byte aligned.
inline constexpr size_t kTableAlign = OL_CR_MEM_ALIGN_MAX;

// ── Field read/write through byte offsets ───────────────────
template<typename T>
T fr(const void* obj, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const char*>(obj) + off, sizeof(T));
    return v;
}
template<typename T>
void fw(void* obj, intptr_t off, T v) {
    std::memcpy(static_cast<char*>(obj) + off, &v, sizeof(T));
}

// ── Table rows ──────────────────────────────────────────────
// Rows of one game table, laid out stride bytes apart; an unbound stride is fatal.
struct TableRows {
    TableRows(const char* table, const char* stride_const);
    void* operator()(void* rows, int64_t i) const {
        return static_cast<char*>(rows) + static_cast<size_t>(i) * stride;
    }
    size_t stride;
};

// ── Error handling (interceptable for testing) ──────────────
extern thread_local constinit std::jmp_buf g_intercept_jmp;
extern thread_local constinit bool g_intercept_active;
extern thread_local constinit char g_last_fatal[2048];
extern thread_local constinit int g_last_exit_code;

inline constexpr int64_t kNoRow = -1;
inline constexpr int kExcelDialogExitCode = 210;
inline constexpr int kTableCheckExitCode = 211;

// Both stop startup: log at ERROR, show a modal error box unless OPENLOADER_NO_DIALOGS, then exit.
[[noreturn]] void TableFatal(const char* table, int64_t row, const char* check);
// The same for memory-safety checks: record mode records them but never recovers.
[[noreturn]] void TableFatalHard(const char* table, int64_t row, const char* check);
// kind 0=page, 1=txt
[[noreturn]] void ExcelDialogFatal(int kind, const char* table, const char* reason);
void TablesLog(const char* cat, const char* msg);

// ── Game seed step ──────────────────────────────────────────
uint32_t SeedStep(void* seed_pair);

// ── Game vector operations ──────────────────────────────────
// Capacity bit 63 marks storage the vector does not own, which is never freed.
inline constexpr uint64_t kVecExternalBit = 1ULL << 63;
int64_t VecCapacity(const void* vec);
bool VecExternal(const void* vec);
void VecSetCapacity(void* vec, int64_t capacity, bool external);
int64_t VecElemLimit(size_t elem_size);
void VecGrow(void* vec, int64_t n, size_t elem_size);
void VecResize(void* vec, int64_t n, size_t elem_size);

// ── TCS interface ───────────────────────────────────────────
struct TcsTablePaths { const char* path; const char* target; };

struct TcsCaptureStatus {
    bool ok;
    const char* source_kind;
    const char* reason;
    bool descriptor_hash;
    bool source_hash;
    bool container;
    const char* code_name;
};

struct TcsPendingPage {
    bool found;
    bool from_package;
    bool captured;
    const uint8_t* bytes;
    size_t size;
};

struct TcsMonPetCapture {
    bool found;
    void* rows;
    int32_t count;
    const uint8_t* code;
    size_t code_size;
};

struct TcsViewResult {
    bool found;
    void* rows;
    int32_t count;
    size_t row_size;
};

struct TcsOps {
    bool (*BaseSnapshotRequested)() = nullptr;
    bool (*DetachModOverlay)() = nullptr;
    bool (*ReattachModOverlay)() = nullptr;
    void (*BeginBank)() = nullptr;
    void (*ApplyBankFixups)() = nullptr;
    void (*ValidateBank)() = nullptr;
    void (*WriteDataVersionBuild)() = nullptr;
    void (*EndBaseSession)() = nullptr;
    void (*CommitBank)() = nullptr;
    void (*FinishLoad)() = nullptr;
    void (*WriteCompileStats)() = nullptr;
    void (*ReleaseScratch)() = nullptr;
    void (*PublishCompilePlan)() = nullptr;
    void (*LoadTable)(uint32_t, const char*, void*, void*, void*, size_t, void*) = nullptr;
    TcsTablePaths (*ResolveTablePaths)(uint8_t, const char*) = nullptr;
    void (*PrepareMonPet)(uint8_t, void*, void*, void*) = nullptr;
    void (*PrepareCharStats)(uint8_t, void*, void*, void*) = nullptr;
    const char* (*CheckLevels)(void*) = nullptr;
    void (*PrepareLevels)(uint8_t, void*, void*, void*) = nullptr;
    TcsCaptureStatus (*CaptureCompiledTable)(uint8_t, const char*, void*, size_t, int) = nullptr;
    TcsPendingPage (*FindPendingPage)(uint8_t, const char*) = nullptr;
    int (*ResolveSharedPage)(uint8_t, const char*, void*, const TcsPendingPage*,
                             const uint8_t** out_bytes, size_t* out_size) = nullptr;
    TcsMonPetCapture (*TakeMonPetCapture)(uint32_t) = nullptr;
    TcsViewResult (*ReadView)(uint32_t, const char*) = nullptr;
    bool (*PublishView)(uint32_t, const char*, void*, const void*) = nullptr;
    void (*UnpublishView)(uint32_t, const char*) = nullptr;
    uint32_t (*RebuildStringStore)() = nullptr;
};

extern TcsOps g_tcs;

// ── Per-thread state ────────────────────────────────────────
struct ThreadState {
    bool string_diag_active = false;
    bool string_diag_error = false;
    const char* string_diag_table = nullptr;
    bool startup_trace_active = false;
    int forced_txt_counter = 0;
    int base_pass_counter = 0;
    bool monpet_txt_forced = false;
};
ThreadState& tls();

// ── String store (section 6.1) ──────────────────────────────
struct StringEntry {
    std::string text;
    uint32_t id = 0;
    bool has_id = false;
    bool has_text = true;  // false: defined, but not translated into this language
};

struct StringStore {
    std::unordered_map<std::string, StringEntry> by_key;
    std::unordered_map<std::string, StringEntry> native_by_key;
    std::unordered_map<uint32_t, std::string> id_to_key;
    std::unordered_map<uint32_t, std::string> id_text_cache;
    uint32_t pool_cursor = 1;
    bool loaded = false;
    std::mutex mtx;
};

int current_language();
StringStore& get_store(int lang);
StringStore& get_store();

bool is_valid_namespace(const char* s, size_t len);
std::string qualify_key(const char* ns, const char* key, std::string* err = nullptr);
uint32_t resolve_string_id(const char* qkey, const char* module_name, bool* out_err);

// ── String JSON import (tables-compiler 5.17) ───────────────
enum class StringSourceKind { Loader, Plugin, Mod };  // later kinds win an override of the same key

struct StringSource {
    StringSourceKind kind;
    std::string ns;    // owner namespace; empty for a mod without one (only its ns:Key overrides apply)
    std::string path;  // for diagnostics
    std::string json;
};

bool is_strings_resource(std::string_view path);
const char* language_code(int lang);
bool read_mod_namespace(std::string_view metadata_json, std::string& ns, std::string& err);
// Caller holds st.mtx. On false nothing was changed and err names the file and record.
bool merge_string_sources(StringStore& st, const char* lang, const std::vector<StringSource>& sources,
                          std::string& err);
bool collect_mod_string_sources(std::vector<StringSource>& out, std::string& err);
uint32_t RebuildStringStore();

// case-insensitive string compare
inline bool iequals(const char* a, const char* b) {
    if (!a || !b) return a == b;
    for (;; ++a, ++b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b)))
            return false;
        if (*a == '\0') return true;
    }
}

// ── Logged call recorder for TCS testing ────────────────────
extern std::vector<std::string> g_tcs_log;

} // namespace ol::cr::tables

extern "C" {
void ol_cr_register_tables(ol_cr_export_table_t* exports,
                           const ol_cr_bindings_t* bindings);
}

#endif
