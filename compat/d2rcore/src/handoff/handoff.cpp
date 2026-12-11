/*
 * handoff.cpp — Clean-room D2RCore handoff group (Group 01) implementation.
 *
 * Implements D2RCore_PrepareGame (2042), D2RCore_InitializeGame (2040)
 * and D2RCore_InitializeNgxD3D12 (2041) against the neutral binding
 * registry defined in d2rcore_seam.h.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "handoff.hpp"
#include "session_config.hpp"

#include <openloader_internal/mod_name.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "ol_mapper/tls_host_abi.h"
#endif

namespace fs = std::filesystem;

namespace ol::cr::handoff {

static State g_state;

State& state()       { return g_state; }
void   reset_state() { g_state = State{}; }

#ifdef _WIN32
// Plain function without C++ objects: __try cannot share a frame with unwinding.
static bool teb_has_tls_block(uint32_t index) noexcept {
    constexpr size_t kTebTlsPointerOffset = 0x58;
    __try {
        auto* teb = reinterpret_cast<uint8_t*>(NtCurrentTeb());
        auto** slots = *reinterpret_cast<void***>(teb + kTebTlsPointerOffset);
        return slots && slots[index];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool tls_index_usable(uint32_t index) {
    HMODULE host = GetModuleHandleW(OL_TLS_HOST_DLL_NAME);
    if (!host)
        return teb_has_tls_block(index);
    auto query = reinterpret_cast<OlTlsHostQueryFn>(
        reinterpret_cast<void*>(GetProcAddress(host, "ol_tls_host_query")));
    if (!query) return false;
    OlTlsHostInfo info{};
    query(&info);
    return info.abiVersion == OL_TLS_HOST_ABI_VERSION && info.tlsIndex == index;
}
static TlsIndexCheck g_tls_index_check = tls_index_usable;
#else
static TlsIndexCheck g_tls_index_check = nullptr;
#endif

void set_tls_index_check(TlsIndexCheck check) { g_tls_index_check = check; }

/* ── Logging ─────────────────────────────────────────────────────────── */

#if defined(__GNUC__) || defined(__clang__)
#define OL_CR_PRINTF_FMT(fmt_idx, arg_idx) \
    __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define OL_CR_PRINTF_FMT(fmt_idx, arg_idx)
#endif

OL_CR_PRINTF_FMT(1, 2)
static void log_msg(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}

/* ── PE validation ───────────────────────────────────────────────────── */

static bool validate_pe(void* base, uint64_t size, uint32_t tls_rva) {
    auto* bytes = static_cast<const uint8_t*>(base);

    uint16_t dos_sig;
    std::memcpy(&dos_sig, bytes, sizeof(dos_sig));
    if (dos_sig != DOS_MAGIC) {
        log_msg("PrepareGame: bad DOS signature");
        return false;
    }

    uint32_t lfanew;
    std::memcpy(&lfanew, bytes + offsetof(DosHeader, e_lfanew),
                sizeof(lfanew));
    if (static_cast<uint64_t>(lfanew) + NT_HEADERS_SIZE > size) {
        log_msg("PrepareGame: NT headers overflow");
        return false;
    }

    uint32_t pe_sig;
    std::memcpy(&pe_sig, bytes + lfanew, sizeof(pe_sig));
    if (pe_sig != NT_SIGNATURE) {
        log_msg("PrepareGame: bad PE signature");
        return false;
    }

    size_t opt_off = lfanew + 4 + sizeof(PeFileHeader);
    uint16_t opt_magic;
    std::memcpy(&opt_magic, bytes + opt_off, sizeof(opt_magic));
    if (opt_magic != OPT_MAGIC_PE32P) {
        log_msg("PrepareGame: not PE32+");
        return false;
    }

    size_t numrva_off =
        opt_off + offsetof(PeOptionalHeader64, NumberOfRvaAndSizes);
    uint32_t num_dirs;
    std::memcpy(&num_dirs, bytes + numrva_off, sizeof(num_dirs));
    if (num_dirs != NUM_DATA_DIRS) {
        log_msg("PrepareGame: wrong number of data directories");
        return false;
    }

    if (static_cast<uint64_t>(tls_rva) + sizeof(PeTlsDirectory64) > size) {
        log_msg("PrepareGame: TLS directory overflow");
        return false;
    }

    PeTlsDirectory64 tls_dir;
    std::memcpy(&tls_dir, bytes + tls_rva, sizeof(tls_dir));
    auto base_va = reinterpret_cast<uintptr_t>(base);
    auto idx_va  = static_cast<uintptr_t>(tls_dir.AddressOfIndex);
    if (idx_va < base_va ||
        idx_va + sizeof(uint32_t) > base_va + size) {
        log_msg("PrepareGame: TLS index pointer outside image");
        return false;
    }

    return true;
}

/* ── Patch application ───────────────────────────────────────────────── */

struct PatchOp {
    uint64_t             rva;
    std::vector<uint8_t> bytes;
};

static std::vector<PatchOp> parse_patch_json(const std::string& text) {
    std::vector<PatchOp> ops;
    size_t pos = 0;
    size_t len = text.size();

    auto skip = [&]() {
        while (pos < len && (text[pos] == ' ' || text[pos] == '\t' ||
                             text[pos] == '\n' || text[pos] == '\r'))
            ++pos;
    };
    auto eat = [&](char c) -> bool {
        skip();
        if (pos < len && text[pos] == c) { ++pos; return true; }
        return false;
    };
    auto parse_int = [&]() -> int64_t {
        skip();
        int64_t v = 0;
        bool neg  = false;
        if (pos < len && text[pos] == '-') { neg = true; ++pos; }
        while (pos < len && text[pos] >= '0' && text[pos] <= '9')
            v = v * 10 + (text[pos++] - '0');
        return neg ? -v : v;
    };
    auto parse_str = [&]() -> std::string {
        skip();
        if (!eat('"')) return {};
        std::string s;
        while (pos < len && text[pos] != '"') s += text[pos++];
        eat('"');
        return s;
    };

    if (!eat('[')) return ops;
    skip();
    while (pos < len && text[pos] != ']') {
        if (!eat('{')) break;
        PatchOp op{};
        while (pos < len && text[pos] != '}') {
            auto key = parse_str();
            eat(':');
            if (key == "rva") {
                op.rva = static_cast<uint64_t>(parse_int());
            } else if (key == "bytes") {
                eat('[');
                skip();
                while (pos < len && text[pos] != ']') {
                    op.bytes.push_back(
                        static_cast<uint8_t>(parse_int()));
                    skip();
                    if (pos < len && text[pos] == ',') ++pos;
                }
                eat(']');
            }
            skip();
            if (pos < len && text[pos] == ',') ++pos;
        }
        eat('}');
        ops.push_back(std::move(op));
        skip();
        if (pos < len && text[pos] == ',') ++pos;
    }
    return ops;
}

static void apply_patches_from(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;

    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".json") continue;

        std::ifstream f(entry.path());
        std::string content((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
        auto patch_ops = parse_patch_json(content);
        g_state.patches_total += static_cast<int>(patch_ops.size());

        for (const auto& op : patch_ops) {
            if (op.rva + op.bytes.size() > g_state.image_size) {
                log_msg("Patch: operation overflows image at RVA %llu",
                        static_cast<unsigned long long>(op.rva));
                continue;
            }
            auto* target =
                static_cast<uint8_t*>(g_state.game_base) + op.rva;
            std::memcpy(target, op.bytes.data(), op.bytes.size());
            g_state.patches_applied++;
        }
    }
}

/* ── Game directory resolution ───────────────────────────────────────── */

// UTF-8 value, empty when unset; Windows reads the process block, which getenv's copy can lag behind.
static std::string env_utf8(const char* name) {
#ifdef _WIN32
    const std::wstring wide_name(name, name + std::strlen(name));
    const DWORD size = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(wide_name.c_str(), value.data(), size);
    if (length == 0 || length >= size) return {};
    value.resize(length);
    const std::u8string utf8 = fs::path(value).u8string();
    return std::string(utf8.begin(), utf8.end());
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

static fs::path utf8_path(const std::string& value) {
    return fs::path(std::u8string(value.begin(), value.end()));
}

static fs::path resolve_game_dir() {
    // OPENLOADER_GAME_DIR is what the open launcher sets from --game-dir; the older name still works.
    for (const char* name : {"OPENLOADER_GAME_DIR", "D2RCORE_GAME_DIR"}) {
        const std::string dir = env_utf8(name);
        if (!dir.empty()) return utf8_path(dir);
    }
    return fs::path(g_state.game_path).parent_path();
}

static std::string resolve_active_mod() {
    std::string name = env_utf8("OPENLOADER_ACTIVE_MOD");
    if (name.empty()) name = env_utf8("D2RCORE_ACTIVE_MOD");
    if (!name.empty() && !openloader::internal::IsValidModName(name)) {
        log_msg("InitializeGame: ignoring active mod '%s': it is not a single folder name", name.c_str());
        return {};
    }
    return name;
}

// HasActiveMod must match the host, which loads a mod scope only with both of these variables.
static bool host_loads_mod_scope(const std::string& mod) {
    if (mod.empty()) return false;
    if (env_utf8("OPENLOADER_ACTIVE_MOD").empty()) {
        log_msg("InitializeGame: old launcher, OPENLOADER_ACTIVE_MOD is not set; mod plugins will not load");
        return false;
    }
    if (env_utf8("OPENLOADER_GAME_DIR").empty()) {
        log_msg("InitializeGame: OPENLOADER_GAME_DIR is not set; mod plugins will not load");
        return false;
    }
    return true;
}

/* ── Export: D2RCore_PrepareGame (ordinal 2042) ──────────────────────── */

static int32_t prepare_game(void* game_base, uint64_t image_size,
                             const wchar_t* game_path,
                             uint32_t tls_dir_rva) {
    try {
        if (!game_base)       { log_msg("PrepareGame: null gameBase");  return 0; }
        if (!game_path)       { log_msg("PrepareGame: null gamePath");  return 0; }
        if (image_size < 64)  { log_msg("PrepareGame: imageSize < 64"); return 0; }
        if (g_state.prepared) { log_msg("PrepareGame: already prepared"); return 0; }
        if (tls_dir_rva == 0) { log_msg("PrepareGame: null TLS RVA");  return 0; }

        if (!validate_pe(game_base, image_size, tls_dir_rva))
            return 0;

        auto* img_bytes = static_cast<uint8_t*>(game_base);
        PeTlsDirectory64 tls_dir;
        std::memcpy(&tls_dir, img_bytes + tls_dir_rva, sizeof(tls_dir));
        auto* idx_ptr = reinterpret_cast<uint32_t*>(
            static_cast<uintptr_t>(tls_dir.AddressOfIndex));
        // The image mapper owns the slot; index 0 is as valid as any other.
        if (!g_tls_index_check || !g_tls_index_check(*idx_ptr)) {
            log_msg("PrepareGame: TLS index %u is not the static TLS host's or has no block on this thread",
                    *idx_ptr);
            return 0;
        }

        if (g_state.bindings) {
            auto* run_binders = reinterpret_cast<void(*)(void*)>(
                ol_cr_bindings_get_fn(g_state.bindings,
                                      "game.fn.run_binders"));
            if (run_binders) run_binders(game_base);
        }

        g_state.game_base   = game_base;
        g_state.image_size  = image_size;
        g_state.game_path   = game_path;
        g_state.tls_dir_rva = tls_dir_rva;
        g_state.prepared    = true;

        log_msg("PrepareGame: success (tls_index=%u)", *idx_ptr);
        return 1;
    } catch (...) {
        log_msg("PrepareGame: unhandled exception");
        return 0;
    }
}

/* ── Export: D2RCore_InitializeGame (ordinal 2040) ───────────────────── */

static int32_t initialize_game() {
    try {
        if (!g_state.prepared) {
            log_msg("InitializeGame: PrepareGame was not called");
            return 0;
        }
        if (g_state.initialized) {
            log_msg("InitializeGame: already initialised");
            return 0;
        }

        const fs::path gd = resolve_game_dir();
        g_state.active_mod = resolve_active_mod();

        const std::u8string shown_dir = gd.u8string();
        log_msg("InitializeGame: game_dir=%s mod=%s",
                reinterpret_cast<const char*>(shown_dir.c_str()),
                g_state.active_mod.empty() ? "(none)"
                                           : g_state.active_mod.c_str());

        if (g_state.bindings) {
            auto stamp = ol_cr_bindings_get_const(
                g_state.bindings, "game.const.expected_build_stamp");
            if (stamp) {
                auto* img = static_cast<const uint8_t*>(g_state.game_base);
                uint32_t lfanew;
                std::memcpy(&lfanew,
                            img + offsetof(DosHeader, e_lfanew),
                            sizeof(lfanew));
                PeFileHeader fh;
                std::memcpy(&fh, img + lfanew + 4, sizeof(fh));
                if (static_cast<intptr_t>(fh.TimeDateStamp) == stamp)
                    log_msg("InitializeGame: build stamp matches");
            }
        }

        ol::cr::pluginsdk::set_active_mod(host_loads_mod_scope(g_state.active_mod) ? g_state.active_mod : std::string());

        /* The OpenLoader host loads the plugins of both scopes; loading them here too would map each twice. */
        apply_patches_from(gd / "d2rloader" / "patches");
        if (!g_state.active_mod.empty()) {
            apply_patches_from(
                gd / "mods" / utf8_path(g_state.active_mod) / "d2rloader" / "patches");
        }

        g_state.initialized = true;
        log_msg("InitializeGame: success");
        return 1;
    } catch (...) {
        log_msg("InitializeGame: unhandled exception");
        return 0;
    }
}

/* ── Export: D2RCore_InitializeNgxD3D12 (ordinal 2041) ───────────────── */

/* The game's NGX wrapper takes four pointers and the NGX version flags and returns an NVSDK NGX result: 1 is success and
   a code whose top twelve bits are 0xBAD is a failure (what NVSDK_NGX_FAILED() tests). The export has the wrapper's own
   body: no original is bound, because the game entry is the call into this export. */
using NgxPrepareFn = int32_t (*)(void* b, void* c, void* d, int32_t flags);
using NgxInitPlainFn = int32_t (*)(void* a, void* b, void* c, int32_t flags);
using NgxInitExtFn = int32_t (*)(void* a, void* b, void* c, int32_t flags, void* project);

static constexpr int32_t kNvsdkResultOk = 1;
static constexpr int32_t kNvsdkResultNotInitialized = static_cast<int32_t>(0xBAD00007u);
static constexpr int32_t kNvsdkResultOutOfDate = static_cast<int32_t>(0xBAD0000Cu);

/* The 40-byte block the extended initialiser takes: the caller's block, with the pointer at +0x10 replaced by one to a
   zero 16-bit value. The caller's block is zeros when it passes none. */
struct NgxProjectBlock {
    unsigned char bytes[0x28];
};

static int32_t initialize_ngx_d3d12(void* a, void* b, void* c, void* d, int32_t flags) {
    try {
        if (!g_state.bindings) {
            log_msg("InitializeNgxD3D12: no bindings");
            return kNvsdkResultNotInitialized;
        }
        auto* prepare = reinterpret_cast<NgxPrepareFn>(
            ol_cr_bindings_get_fn(g_state.bindings, "game.fn.ngx_init_prepare"));
        void* const* plain_var = static_cast<void* const*>(
            ol_cr_bindings_get_var(g_state.bindings, "game.var.ngx_init"));
        void* const* ext_var = static_cast<void* const*>(
            ol_cr_bindings_get_var(g_state.bindings, "game.var.ngx_init_ext"));
        if (!prepare || !plain_var || !ext_var) {
            log_msg("InitializeNgxD3D12: the game's NGX routines are not bound");
            return kNvsdkResultNotInitialized;
        }

        /* Loads the NGX runtime and fills the game's pointers; its result is returned as it is unless it is success. */
        const int32_t prepared = prepare(b, c, d, flags);
        if (prepared != kNvsdkResultOk) return prepared;

        if (void* ext = *ext_var) {
            NgxProjectBlock project{};
            if (d) std::memcpy(project.bytes, d, sizeof project.bytes);
            uint16_t zero = 0;
            void* zero_ptr = &zero;
            std::memcpy(project.bytes + 0x10, &zero_ptr, sizeof zero_ptr);
            return reinterpret_cast<NgxInitExtFn>(ext)(a, b, c, flags, &project);
        }

        /* The plain initialiser has no way to take a project: the game refuses a block that names one. */
        if (d) {
            void* name = nullptr;
            uint32_t count = 0;
            std::memcpy(&name, d, sizeof name);
            std::memcpy(&count, static_cast<const unsigned char*>(d) + 8, sizeof count);
            if (name && count > 0) return kNvsdkResultOutOfDate;
        }
        void* plain = *plain_var;
        if (!plain) {
            log_msg("InitializeNgxD3D12: the game's NGX initialiser pointer is not set");
            return kNvsdkResultNotInitialized;
        }
        return reinterpret_cast<NgxInitPlainFn>(plain)(a, b, c, flags);
    } catch (...) {
        log_msg("InitializeNgxD3D12: unhandled exception");
        return kNvsdkResultNotInitialized;
    }
}

} // namespace ol::cr::handoff

/* ── Registration ────────────────────────────────────────────────────── */

extern "C" void ol_cr_register_handoff(ol_cr_export_table_t* exports,
                                       const ol_cr_bindings_t* bindings) {
    if (!exports) return;
    ol::cr::handoff::g_state.bindings = bindings;

    ol_cr_export_table_register(
        exports, 2042, "D2RCore_PrepareGame",
        reinterpret_cast<void(*)(void)>(
            &ol::cr::handoff::prepare_game));
    ol_cr_export_table_register(
        exports, 2040, "D2RCore_InitializeGame",
        reinterpret_cast<void(*)(void)>(
            &ol::cr::handoff::initialize_game));
    ol_cr_export_table_register(
        exports, 2041, "D2RCore_InitializeNgxD3D12",
        reinterpret_cast<void(*)(void)>(
            &ol::cr::handoff::initialize_ngx_d3d12));
}
