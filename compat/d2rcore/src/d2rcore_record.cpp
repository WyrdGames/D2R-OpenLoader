// SPDX-License-Identifier: LGPL-3.0-or-later

#include "openloader/compat/d2rcore_record.hpp"

#include <atomic>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>

#if defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define OL_CR_RECORD_WALK_WIN64 1
#elif defined(__GNUC__) && __has_include(<unwind.h>) && __has_include(<dlfcn.h>)
#include <dlfcn.h>
#include <unwind.h>
#define OL_CR_RECORD_WALK_UNWIND 1
#endif

namespace {

constexpr size_t kMaxEntries = 4096;
constexpr size_t kMaxDetail = 512;
constexpr int kMaxFrames = 48;

struct Entry {
    uint64_t count = 0;
    std::string caller;
};

using Key = std::tuple<uint32_t, std::string, std::string>;
using Entries = std::map<Key, Entry>;

// A record without an explicit ordinal is resolved by a stack walk once per call site, kind and detail.
struct SiteKey {
    uintptr_t site;
    std::string kind, detail;
    bool operator==(const SiteKey &) const = default;
};

struct SiteHash {
    size_t operator()(const SiteKey &k) const noexcept {
        size_t h = std::hash<uintptr_t>{}(k.site);
        h ^= std::hash<std::string>{}(k.kind) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= std::hash<std::string>{}(k.detail) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

struct State {
    std::mutex mu;
    std::filesystem::path path;
    Entries entries;
    std::unordered_map<SiteKey, Entries::iterator, SiteHash> sites;
    uint64_t dropped = 0;
    std::unordered_map<uintptr_t, uint32_t> export_starts;
    bool write_failed = false;
};

std::atomic<bool> g_enabled{false};
std::once_flag g_init_once;
thread_local int t_guard_depth = 0;

State &state() {
    static State *s = new State;
    return *s;
}

bool is_power_of_two(uint64_t v) { return v && !(v & (v - 1)); }

std::string sanitize(const char *s) {
    std::string out = s ? s : "";
    if (out.size() > kMaxDetail) out.resize(kMaxDetail);
    for (char &c : out)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return out;
}

void write_locked(State &s) {
    if (s.path.empty()) return;
    std::filesystem::path tmp = s.path;
    tmp += ".tmp";
    std::FILE *f = nullptr;
#if defined(_WIN32)
    f = _wfopen(tmp.c_str(), L"wb");
#else
    f = std::fopen(tmp.c_str(), "wb");
#endif
    bool ok = f != nullptr;
    if (f) {
        std::fprintf(f, "# ordinal\tcount\tkind\tcaller\tdetail\n");
        for (const auto &[key, e] : s.entries)
            std::fprintf(f, "%" PRIu32 "\t%" PRIu64 "\t%s\t%s\t%s\n", std::get<0>(key), e.count,
                         std::get<1>(key).c_str(), e.caller.c_str(), std::get<2>(key).c_str());
        if (s.dropped)
            std::fprintf(f, "0\t%" PRIu64 "\toverflow\t-\tmore than %zu distinct records\n",
                         s.dropped, kMaxEntries);
        ok = std::fclose(f) == 0;
    }
    std::error_code ec;
    if (ok) std::filesystem::rename(tmp, s.path, ec);
    if ((!ok || ec) && !s.write_failed) {
        s.write_failed = true;
        std::fprintf(stderr, "[compat-record] cannot write the record file\n");
    }
}

template <typename Char>
bool is_off_word(const Char *v) {
    std::string word;
    for (; *v; ++v) {
        if (*v > 0x7f || word.size() > 5) return false;
        word += static_cast<char>(std::tolower(static_cast<unsigned char>(*v)));
    }
    return word == "0" || word == "off" || word == "false" || word == "no";
}

std::filesystem::path env_path() {
#if defined(_WIN32)
    const wchar_t *v = _wgetenv(L"" OL_CR_RECORD_ENV);
#else
    const char *v = std::getenv(OL_CR_RECORD_ENV);
#endif
    if (!v || !*v || is_off_word(v)) return {};
    return std::filesystem::path(v);
}

bool open_path(const std::filesystem::path &p) {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    std::filesystem::path old_path = std::exchange(s.path, p);
    auto old_entries = std::exchange(s.entries, {});
    auto old_sites = std::exchange(s.sites, {});
    uint64_t old_dropped = std::exchange(s.dropped, 0);
    bool old_failed = std::exchange(s.write_failed, false);
    write_locked(s);
    if (s.write_failed) {
        s.path = std::move(old_path);
        s.entries = std::move(old_entries);
        s.sites = std::move(old_sites);
        s.dropped = old_dropped;
        s.write_failed = old_failed;
        return false;
    }
    g_enabled.store(true, std::memory_order_release);
    return true;
}

void flush_at_exit() { ol_cr_record_flush(); }

void init_once() {
    std::call_once(g_init_once, [] {
        std::atexit(&flush_at_exit);
        std::filesystem::path p = env_path();
        if (!p.empty()) (void)open_path(p);
    });
}

uintptr_t function_start(uintptr_t pc) {
#if defined(OL_CR_RECORD_WALK_WIN64)
    DWORD64 base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(static_cast<DWORD64>(pc), &base, nullptr);
    return rf ? static_cast<uintptr_t>(base + rf->BeginAddress) : 0;
#elif defined(OL_CR_RECORD_WALK_UNWIND)
    return reinterpret_cast<uintptr_t>(_Unwind_FindEnclosingFunction(reinterpret_cast<void *>(pc)));
#else
    (void)pc;
    return 0;
#endif
}

uintptr_t code_start(void (*fn)(void)) {
    auto p = reinterpret_cast<uintptr_t>(fn);
#if defined(OL_CR_RECORD_WALK_WIN64)
    // An incremental-link thunk is a single jmp rel32 to the function.
    const auto *b = reinterpret_cast<const unsigned char *>(p);
    if (b[0] == 0xE9) {
        int32_t rel;
        std::memcpy(&rel, b + 1, sizeof rel);
        p = p + 5 + static_cast<intptr_t>(rel);
    }
#endif
    return p;
}

#if defined(OL_CR_RECORD_WALK_UNWIND)
struct Frames {
    uintptr_t pc[kMaxFrames];
    int n = 0;
};

_Unwind_Reason_Code collect(struct _Unwind_Context *ctx, void *arg) {
    auto *f = static_cast<Frames *>(arg);
    if (f->n >= kMaxFrames) return _URC_END_OF_STACK;
    f->pc[f->n++] = static_cast<uintptr_t>(_Unwind_GetIP(ctx));
    return _URC_NO_REASON;
}
#endif

int capture(uintptr_t *pcs) {
#if defined(OL_CR_RECORD_WALK_WIN64)
    void *raw[kMaxFrames];
    USHORT n = RtlCaptureStackBackTrace(0, kMaxFrames, raw, nullptr);
    for (USHORT i = 0; i < n; ++i) pcs[i] = reinterpret_cast<uintptr_t>(raw[i]);
    return n;
#elif defined(OL_CR_RECORD_WALK_UNWIND)
    Frames f;
    _Unwind_Backtrace(&collect, &f);
    std::memcpy(pcs, f.pc, sizeof(uintptr_t) * static_cast<size_t>(f.n));
    return f.n;
#else
    (void)pcs;
    return 0;
#endif
}

// Finds the innermost export frame: its ordinal and the return address into its caller.
void resolve(const State &s, uint32_t &ordinal, uintptr_t &caller) {
    if (s.export_starts.empty()) return;
    uintptr_t pcs[kMaxFrames];
    int n = capture(pcs);
    for (int i = 0; i < n; ++i) {
        if (pcs[i] == 0) continue;
        auto it = s.export_starts.find(function_start(pcs[i] - 1));
        if (it == s.export_starts.end()) continue;
        if (ordinal != 0 && it->second != ordinal) continue;
        ordinal = it->second;
        if (!caller && i + 1 < n) caller = pcs[i + 1];
        return;
    }
}

std::string describe(uintptr_t addr) {
    char buf[320];
    if (!addr) return "-";
#if defined(_WIN32)
    HMODULE mod = nullptr;
    wchar_t wname[MAX_PATH];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &mod) &&
        GetModuleFileNameW(mod, wname, MAX_PATH)) {
        const wchar_t *base = wname;
        for (const wchar_t *c = wname; *c; ++c)
            if (*c == L'\\' || *c == L'/') base = c + 1;
        char name[MAX_PATH * 3] = {};
        WideCharToMultiByte(CP_UTF8, 0, base, -1, name, sizeof name, nullptr, nullptr);
        std::snprintf(buf, sizeof buf, "%s+0x%" PRIxPTR, name,
                      addr - reinterpret_cast<uintptr_t>(mod));
        return buf;
    }
#elif defined(OL_CR_RECORD_WALK_UNWIND)
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(addr), &info) && info.dli_fname && info.dli_fbase) {
        std::string name = std::filesystem::path(info.dli_fname).filename().string();
        std::snprintf(buf, sizeof buf, "%s+0x%" PRIxPTR, name.c_str(),
                      addr - reinterpret_cast<uintptr_t>(info.dli_fbase));
        return buf;
    }
#endif
    std::snprintf(buf, sizeof buf, "0x%" PRIxPTR, addr);
    return buf;
}

} // namespace

extern "C" bool ol_cr_record_enabled(void) {
    init_once();
    return g_enabled.load(std::memory_order_acquire);
}

extern "C" bool ol_cr_record_open(const char *path) {
    if (!path || !*path) return false;
    init_once();
    return open_path(std::filesystem::path(path));
}

extern "C" void ol_cr_record_close(void) {
    init_once();
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    write_locked(s);
    g_enabled.store(false, std::memory_order_release);
    s.path.clear();
}

extern "C" void ol_cr_record_flush(void) {
    if (!g_enabled.load(std::memory_order_acquire)) return;
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    write_locked(s);
}

extern "C" void ol_cr_record_attach(const ol_cr_export_table_t *exports) {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.export_starts.clear();
    size_t n = ol_cr_export_table_count(exports);
    for (size_t i = 0; i < n; ++i) {
        uint32_t ordinal = 0;
        const char *name = nullptr;
        if (!ol_cr_export_table_entry_at(exports, i, &ordinal, &name)) continue;
        auto fn = reinterpret_cast<void (*)(void)>(ol_cr_export_table_find_by_ordinal(exports, ordinal));
        if (fn) s.export_starts.emplace(code_start(fn), ordinal);
    }
}

namespace {

Entries::iterator find_or_add(State &s, uint32_t ordinal, std::string kind, std::string detail,
                              uintptr_t caller) {
    if (ordinal == 0 || caller == 0) resolve(s, ordinal, caller);
    Key key{ordinal, std::move(kind), std::move(detail)};
    auto it = s.entries.find(key);
    if (it != s.entries.end() || s.entries.size() >= kMaxEntries) return it;
    return s.entries.emplace(std::move(key), Entry{0, describe(caller)}).first;
}

} // namespace

extern "C" bool ol_cr_record_at(uint32_t ordinal, const char *kind, const char *detail,
                                const void *caller, const void *site) {
    if (!ol_cr_record_enabled()) return false;
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    auto addr = reinterpret_cast<uintptr_t>(caller);
    Entries::iterator it;
    if (site && (ordinal == 0 || addr == 0)) {
        SiteKey sk{reinterpret_cast<uintptr_t>(site), sanitize(kind), sanitize(detail)};
        auto cached = s.sites.find(sk);
        if (cached != s.sites.end()) {
            it = cached->second;
        } else {
            it = find_or_add(s, ordinal, sk.kind, sk.detail, addr);
            if (it != s.entries.end()) s.sites.emplace(std::move(sk), it);
        }
    } else {
        it = find_or_add(s, ordinal, sanitize(kind), sanitize(detail), addr);
    }
    if (it == s.entries.end()) {
        if (is_power_of_two(++s.dropped)) write_locked(s);
        return true;
    }
    if (is_power_of_two(++it->second.count)) write_locked(s);
    return true;
}

extern "C" bool ol_cr_record(uint32_t ordinal, const char *kind, const char *detail,
                             const void *caller) {
    return ol_cr_record_at(ordinal, kind, detail, caller, nullptr);
}

namespace ol::cr::record {

void guard_enter() noexcept { ++t_guard_depth; }
void guard_leave() noexcept { --t_guard_depth; }

void fatal(uint32_t ordinal, const char *detail) {
    if (!ol_cr_record(ordinal, OL_CR_KIND_FATAL, detail, nullptr)) return;
    if (t_guard_depth > 0) throw Recover{};
}

void fatal_hard(uint32_t ordinal, const char *detail) {
    if (ol_cr_record(ordinal, OL_CR_KIND_ABORT, detail, nullptr)) ol_cr_record_flush();
}

} // namespace ol::cr::record
