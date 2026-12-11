/*
 * test_handoff.cpp — 19 synthetic test vectors for D2RCore handoff group.
 *
 * Covers D2RCore_PrepareGame (V-01-1..V-01-13),
 * D2RCore_InitializeGame (V-02-1..V-02-5) and
 * D2RCore_InitializeNgxD3D12 (V-03-1).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "handoff.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#ifndef FIXTURE_PLUGIN_PATH
#error "FIXTURE_PLUGIN_PATH must be defined by the build system"
#endif

namespace fs = std::filesystem;

using ol::cr::Bindings;
using ol::cr::ExportTable;
using namespace ol::cr::handoff;

/* ── Static TLS block probes ─────────────────────────────────────────── */

static int g_binder_calls = 0;
static void counting_binder(void*) { ++g_binder_calls; }

static bool usable_tls_index(uint32_t)   { return true; }
static bool unusable_tls_index(uint32_t) { return false; }

/* ── Function-pointer typedefs for the three exports ─────────────────── */

using PrepareFn  = int32_t(*)(void*, uint64_t, const wchar_t*, uint32_t);
using InitGameFn = int32_t(*)();
using InitNgxFn  = int32_t(*)(void*, void*, void*, void*, int32_t);

static PrepareFn get_prepare(ExportTable& t) {
    return reinterpret_cast<PrepareFn>(
        ol_cr_export_table_find_by_name(t.get(), "D2RCore_PrepareGame"));
}
static InitGameFn get_init_game(ExportTable& t) {
    return reinterpret_cast<InitGameFn>(
        ol_cr_export_table_find_by_name(t.get(), "D2RCore_InitializeGame"));
}
static InitNgxFn get_init_ngx(ExportTable& t) {
    return reinterpret_cast<InitNgxFn>(
        ol_cr_export_table_find_by_name(t.get(),
                                        "D2RCore_InitializeNgxD3D12"));
}

/* ── Portable environment helpers ────────────────────────────────────── */

static void env_set(const char* k, const char* v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static void env_unset(const char* k) {
#ifdef _WIN32
    _putenv_s(k, "");
#else
    unsetenv(k);
#endif
}

/* ── RAII guard for environment variables ────────────────────────────── */

struct EnvGuard {
    std::string key;
    std::string saved;
    bool had_value;

    EnvGuard(const char* k, const char* v) : key(k) {
        const char* old = std::getenv(k);
        had_value = (old != nullptr);
        if (had_value) saved = old;
        if (v) env_set(k, v);
        else   env_unset(k);
    }

    ~EnvGuard() {
        if (had_value) env_set(key.c_str(), saved.c_str());
        else           env_unset(key.c_str());
    }

    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;
};

/* ── Synthetic PE64 builder ──────────────────────────────────────────── */

struct SyntheticPe {
    std::vector<uint8_t> data;
    uint32_t tls_rva    = 0;
    uint32_t idx_offset = 0;

    void*    base() { return data.data(); }
    uint64_t size() { return data.size(); }

    uint32_t* tls_index_ptr() {
        return reinterpret_cast<uint32_t*>(data.data() + idx_offset);
    }
};

static SyntheticPe make_pe64(
    uint16_t dos_magic  = DOS_MAGIC,
    uint32_t nt_sig     = NT_SIGNATURE,
    uint16_t opt_magic  = OPT_MAGIC_PE32P,
    uint32_t num_dirs   = NUM_DATA_DIRS,
    uint32_t tls_rva    = 0x200,
    bool     idx_inside = true,
    uint32_t total_size = 0x1000)
{
    SyntheticPe pe;
    pe.tls_rva    = tls_rva;
    pe.idx_offset = tls_rva + static_cast<uint32_t>(sizeof(PeTlsDirectory64));
    pe.data.resize(total_size, 0);

    auto* buf = pe.data.data();

    std::memcpy(buf, &dos_magic, 2);
    uint32_t lfanew = sizeof(DosHeader);
    std::memcpy(buf + offsetof(DosHeader, e_lfanew), &lfanew, 4);

    std::memcpy(buf + lfanew, &nt_sig, 4);

    size_t opt_off = lfanew + 4 + sizeof(PeFileHeader);
    std::memcpy(buf + opt_off, &opt_magic, 2);

    size_t numrva_off =
        opt_off + offsetof(PeOptionalHeader64, NumberOfRvaAndSizes);
    std::memcpy(buf + numrva_off, &num_dirs, 4);

    if (num_dirs > TLS_DIR_INDEX && tls_rva != 0) {
        size_t dirs_off     = numrva_off + 4;
        size_t tls_ent_off  = dirs_off + TLS_DIR_INDEX * sizeof(PeDataDirectory);
        uint32_t tls_sz     = static_cast<uint32_t>(sizeof(PeTlsDirectory64));
        PeDataDirectory ent = {tls_rva, tls_sz};
        std::memcpy(buf + tls_ent_off, &ent, sizeof(ent));
    }

    if (tls_rva != 0 &&
        tls_rva + sizeof(PeTlsDirectory64) <= total_size) {
        PeTlsDirectory64 tls_dir{};
        if (idx_inside) {
            tls_dir.AddressOfIndex =
                reinterpret_cast<uint64_t>(buf + pe.idx_offset);
        }
        std::memcpy(buf + tls_rva, &tls_dir, sizeof(tls_dir));
    }

    return pe;
}

/* ── Temp directory helper ───────────────────────────────────────────── */

static fs::path make_temp_dir() {
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    if (ec) return {};
    std::random_device rd;
    std::mt19937_64 rng(rd());
    for (int attempt = 0; attempt < 64; ++attempt) {
        const fs::path dir =
            base / ("ol_cr_" + std::to_string(rng() & 0xFFFFFFFFFFull));
        if (fs::create_directory(dir, ec)) return dir;
    }
    return {};
}

/* ── File helpers ────────────────────────────────────────────────────── */

/* Byte copy through streams; std::filesystem::copy_file maps to CopyFile2 on
 * Windows, which some compatibility layers do not provide. */
static bool copy_file_bytes(const fs::path& from, const fs::path& to) {
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!in || !out) return false;
    out << in.rdbuf();
    return static_cast<bool>(out);
}

/* A loaded plugin stays mapped until exit, and Windows refuses to delete a
 * mapped DLL, so cleanup must not throw. */
static void remove_temp_dir(const fs::path& dir) {
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/* ── Helper: prepare a valid PE through the export table ─────────────── */

static int32_t do_prepare(ExportTable& t, SyntheticPe& pe) {
    auto fn = get_prepare(t);
    return fn(pe.base(), pe.size(), L"g.exe", pe.tls_rva);
}

/* ════════════════════════════════════════════════════════════════════════
   D2RCore_PrepareGame — V-01-1 .. V-01-11
   ════════════════════════════════════════════════════════════════════ */

static void test_v01_1() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    auto fn = get_prepare(t);
    CR_CHECK(fn != nullptr);
    CR_CHECK_EQ(fn(nullptr, 1024, L"g.exe", 0x200), int32_t{0});
}

static void test_v01_2() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    auto fn = get_prepare(t);
    uint8_t dummy[1024]{};
    CR_CHECK_EQ(fn(dummy, 1024, nullptr, 0x200), int32_t{0});
}

static void test_v01_3() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    auto fn = get_prepare(t);
    uint8_t dummy[64]{};
    CR_CHECK_EQ(fn(dummy, 32, L"g.exe", 0x200), int32_t{0});
}

static void test_v01_4() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64();
    CR_CHECK_EQ(*pe.tls_index_ptr(), uint32_t{0});
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(*pe.tls_index_ptr(), uint32_t{0});
}

static void test_v01_5() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64(0x5858);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
}

static void test_v01_6() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64(DOS_MAGIC, 0);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
}

static void test_v01_7() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64(DOS_MAGIC, NT_SIGNATURE, OPT_MAGIC_PE32);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
}

static void test_v01_8() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64(DOS_MAGIC, NT_SIGNATURE, OPT_MAGIC_PE32P, 15);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
}

static void test_v01_9() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64();
    auto fn = get_prepare(t);
    CR_CHECK_EQ(fn(pe.base(), pe.size(), L"g.exe", 0), int32_t{0});
}

static void test_v01_10() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64(DOS_MAGIC, NT_SIGNATURE, OPT_MAGIC_PE32P,
                        NUM_DATA_DIRS, 0x200, false);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
}

static void test_v01_11() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64();
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    auto pe2 = make_pe64();
    CR_CHECK_EQ(do_prepare(t, pe2), int32_t{0});
}

static void test_v01_12() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe = make_pe64();
    const uint32_t mapper_index = 42;
    *pe.tls_index_ptr() = mapper_index;
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(*pe.tls_index_ptr(), mapper_index);
}

static void test_v01_13() {
    reset_state();
    Bindings b; ExportTable t;
    b.set_fn("game.fn.run_binders", reinterpret_cast<void (*)(void)>(&counting_binder));
    ol_cr_register_handoff(t.get(), b.get());
    g_binder_calls = 0;

    auto pe = make_pe64();
    *pe.tls_index_ptr() = 7;
    set_tls_index_check(unusable_tls_index);
    CR_CHECK_EQ(do_prepare(t, pe), int32_t{0});
    CR_CHECK(!state().prepared);
    CR_CHECK_EQ(g_binder_calls, 0);
    CR_CHECK_EQ(*pe.tls_index_ptr(), uint32_t{7});
    set_tls_index_check(usable_tls_index);
}

/* ════════════════════════════════════════════════════════════════════════
   D2RCore_InitializeGame — V-02-1 .. V-02-5
   ════════════════════════════════════════════════════════════════════ */

static void test_v02_1() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    CR_CHECK_EQ(get_init_game(t)(), int32_t{0});
}

static bool is_mapped(const fs::path& path) {
#ifdef _WIN32
    return GetModuleHandleW(path.wstring().c_str()) != nullptr;
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD) != nullptr;
#endif
}

using HasActiveModFn = bool(*)();

extern "C" void ol_cr_register_pluginsdk(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

/* The host loads plugins; InitializeGame must not map them a second time. */
static void test_v02_2() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe  = make_pe64();
    auto tmp = make_temp_dir();
    CR_CHECK(!tmp.empty());
    EnvGuard env("D2RCORE_GAME_DIR", tmp.string().c_str());

    auto plugin_dir = tmp / "d2rloader" / "plugins";
    fs::create_directories(plugin_dir);
#ifdef _WIN32
    const char* plugin_name = "fixture_plugin.dll";
#else
    const char* plugin_name = "fixture_plugin.so";
#endif
    CR_CHECK(copy_file_bytes(FIXTURE_PLUGIN_PATH, plugin_dir / plugin_name));

    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{1});
    CR_CHECK(!is_mapped(plugin_dir / plugin_name));

    remove_temp_dir(tmp);
}

static void test_v02_3() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe  = make_pe64();
    auto tmp = make_temp_dir();
    CR_CHECK(!tmp.empty());
    EnvGuard env("D2RCORE_GAME_DIR", tmp.string().c_str());

    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{0});

    remove_temp_dir(tmp);
}

static void test_v02_4() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe  = make_pe64();
    auto tmp = make_temp_dir();
    CR_CHECK(!tmp.empty());
    EnvGuard env("D2RCORE_GAME_DIR", tmp.string().c_str());

    auto patches_dir = tmp / "d2rloader" / "patches";
    fs::create_directories(patches_dir);
    {
        std::ofstream f(patches_dir / "test.json");
        f << "[{\"rva\": 768, \"bytes\": [204, 204, 204]}]\n";
    }

    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{1});
    CR_CHECK(state().patches_applied >= 1);

    auto* img = static_cast<uint8_t*>(pe.base());
    CR_CHECK_EQ(img[768], uint8_t{204});
    CR_CHECK_EQ(img[769], uint8_t{204});
    CR_CHECK_EQ(img[770], uint8_t{204});

    remove_temp_dir(tmp);
}

static void test_v02_5() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());

    auto pe  = make_pe64();
    auto tmp = make_temp_dir();
    CR_CHECK(!tmp.empty());
    EnvGuard env1("D2RCORE_GAME_DIR",   tmp.string().c_str());
    EnvGuard env2("D2RCORE_ACTIVE_MOD", "testmod");

    auto mod_dir = tmp / "mods" / "testmod" / "d2rloader" / "plugins";
    fs::create_directories(mod_dir);
#ifdef _WIN32
    const char* plugin_name = "fixture_plugin.dll";
#else
    const char* plugin_name = "fixture_plugin.so";
#endif
    CR_CHECK(copy_file_bytes(FIXTURE_PLUGIN_PATH, mod_dir / plugin_name));
    ol_cr_register_pluginsdk(t.get(), b.get());
    auto has_active_mod = reinterpret_cast<HasActiveModFn>(
        ol_cr_export_table_find_by_ordinal(t.get(), 2));
    CR_CHECK(has_active_mod != nullptr);
    CR_CHECK(!has_active_mod());

    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{1});
    CR_CHECK_EQ(state().active_mod, std::string("testmod"));
    CR_CHECK(has_active_mod());
    CR_CHECK(!is_mapped(mod_dir / plugin_name));

    remove_temp_dir(tmp);
}

/* ════════════════════════════════════════════════════════════════════════
   D2RCore_InitializeNgxD3D12 — V-03-1 .. V-03-3
   ════════════════════════════════════════════════════════════════════ */

struct NgxMock {
    int prepare_count = 0;
    void* prepare_args[3] = {};
    int32_t prepare_flags = 0;
    int32_t prepare_result = 1;
    int plain_count = 0;
    void* plain_args[3] = {};
    int32_t plain_flags = 0;
    int32_t plain_result = 1;
    int ext_count = 0;
    void* ext_args[3] = {};
    int32_t ext_flags = 0;
    int32_t ext_result = 1;
    unsigned char ext_project[0x28] = {};
    void* ext_project_ptr = nullptr;
    uint16_t ext_project_word = 0xFFFF;
};
static NgxMock g_ngx;

static int32_t mock_ngx_prepare(void* b, void* c, void* d, int32_t flags) {
    ++g_ngx.prepare_count;
    g_ngx.prepare_args[0] = b; g_ngx.prepare_args[1] = c; g_ngx.prepare_args[2] = d;
    g_ngx.prepare_flags = flags;
    return g_ngx.prepare_result;
}

static int32_t mock_ngx_plain(void* a, void* b, void* c, int32_t flags) {
    ++g_ngx.plain_count;
    g_ngx.plain_args[0] = a; g_ngx.plain_args[1] = b; g_ngx.plain_args[2] = c;
    g_ngx.plain_flags = flags;
    return g_ngx.plain_result;
}

static int32_t mock_ngx_ext(void* a, void* b, void* c, int32_t flags, void* project) {
    ++g_ngx.ext_count;
    g_ngx.ext_args[0] = a; g_ngx.ext_args[1] = b; g_ngx.ext_args[2] = c;
    g_ngx.ext_flags = flags;
    std::memcpy(g_ngx.ext_project, project, sizeof g_ngx.ext_project);
    std::memcpy(&g_ngx.ext_project_ptr, g_ngx.ext_project + 0x10, sizeof g_ngx.ext_project_ptr);
    if (g_ngx.ext_project_ptr) std::memcpy(&g_ngx.ext_project_word, g_ngx.ext_project_ptr, sizeof g_ngx.ext_project_word);
    return g_ngx.ext_result;
}

static void* g_plain_var = nullptr;
static void* g_ext_var = nullptr;

static void bind_ngx(Bindings& b, bool prepare, bool plain, bool ext) {
    g_ngx = NgxMock{};
    g_plain_var = plain ? reinterpret_cast<void*>(&mock_ngx_plain) : nullptr;
    g_ext_var = ext ? reinterpret_cast<void*>(&mock_ngx_ext) : nullptr;
    if (prepare) b.set_fn("game.fn.ngx_init_prepare", reinterpret_cast<void(*)(void)>(&mock_ngx_prepare));
    b.set_var("game.var.ngx_init", &g_plain_var);
    b.set_var("game.var.ngx_init_ext", &g_ext_var);
}

static bool is_nvsdk_failure(int32_t r) {
    return (static_cast<uint32_t>(r) & 0xFFF00000u) == 0xBAD00000u;
}

/* V-03-1: a binding the body needs is missing. */
static void test_v03_1() {
    reset_state();
    int s1, s2, s3;
    unsigned char s4[0x28] = {};
    {
        Bindings b; ExportTable t;
        bind_ngx(b, /*prepare*/ false, true, true);
        ol_cr_register_handoff(t.get(), b.get());
        const int32_t r = get_init_ngx(t)(&s1, &s2, &s3, s4, 7);
        CR_CHECK(is_nvsdk_failure(r));
        CR_CHECK_EQ(g_ngx.plain_count + g_ngx.ext_count, 0);
    }
    {
        Bindings b; ExportTable t;
        g_ngx = NgxMock{};
        ol_cr_register_handoff(t.get(), b.get());
        CR_CHECK(is_nvsdk_failure(get_init_ngx(t)(&s1, &s2, &s3, s4, 7)));
        CR_CHECK_EQ(g_ngx.prepare_count, 0);
    }
    {
        /* Prepared, but neither initialiser pointer is set. */
        Bindings b; ExportTable t;
        bind_ngx(b, true, /*plain*/ false, /*ext*/ false);
        ol_cr_register_handoff(t.get(), b.get());
        CR_CHECK(is_nvsdk_failure(get_init_ngx(t)(&s1, &s2, &s3, s4, 7)));
        CR_CHECK_EQ(g_ngx.prepare_count, 1);
    }
}

/* V-03-2: the check succeeds and the plain initialiser is set: it receives a, b, c and the flags. */
static void test_v03_2() {
    reset_state();
    Bindings b; ExportTable t;
    bind_ngx(b, true, true, false);
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3;
    unsigned char s4[0x28] = {};
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, s4, 7), int32_t{1});
    CR_CHECK_EQ(g_ngx.prepare_count, 1);
    CR_CHECK(g_ngx.prepare_args[0] == &s2);
    CR_CHECK(g_ngx.prepare_args[1] == &s3);
    CR_CHECK(g_ngx.prepare_args[2] == s4);
    CR_CHECK_EQ(g_ngx.prepare_flags, int32_t{7});
    CR_CHECK_EQ(g_ngx.plain_count, 1);
    CR_CHECK(g_ngx.plain_args[0] == &s1);
    CR_CHECK(g_ngx.plain_args[1] == &s2);
    CR_CHECK(g_ngx.plain_args[2] == &s3);
    CR_CHECK_EQ(g_ngx.plain_flags, int32_t{7});
    CR_CHECK_EQ(g_ngx.ext_count, 0);

    /* The initialiser's failure is the result. */
    g_ngx.plain_result = static_cast<int32_t>(0xBAD00002u);
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, s4, 7), static_cast<int32_t>(0xBAD00002u));
}

/* V-03-3: the check fails: its code is returned and no initialiser runs. */
static void test_v03_3() {
    reset_state();
    Bindings b; ExportTable t;
    bind_ngx(b, true, true, true);
    g_ngx.prepare_result = static_cast<int32_t>(0xBAD0000Fu);
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3;
    unsigned char s4[0x28] = {};
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, s4, 7), static_cast<int32_t>(0xBAD0000Fu));
    CR_CHECK_EQ(g_ngx.prepare_count, 1);
    CR_CHECK_EQ(g_ngx.plain_count + g_ngx.ext_count, 0);
}

/* V-03-4: the extended initialiser is preferred and gets a copy of the caller's block with a zero-word pointer at +0x10. */
static void test_v03_4() {
    reset_state();
    Bindings b; ExportTable t;
    bind_ngx(b, true, true, true);
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3;
    unsigned char info[0x28];
    for (size_t i = 0; i < sizeof info; ++i) info[i] = static_cast<unsigned char>(i + 1);
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, info, 9), int32_t{1});
    CR_CHECK_EQ(g_ngx.plain_count, 0);
    CR_CHECK_EQ(g_ngx.ext_count, 1);
    CR_CHECK(g_ngx.ext_args[0] == &s1);
    CR_CHECK(g_ngx.ext_args[1] == &s2);
    CR_CHECK(g_ngx.ext_args[2] == &s3);
    CR_CHECK_EQ(g_ngx.ext_flags, int32_t{9});
    for (size_t i = 0; i < sizeof info; ++i) {
        if (i >= 0x10 && i < 0x18) continue;
        CR_CHECK_EQ(static_cast<int>(g_ngx.ext_project[i]), static_cast<int>(info[i]));
    }
    CR_CHECK(g_ngx.ext_project_ptr != nullptr);
    CR_CHECK_EQ(static_cast<int>(g_ngx.ext_project_word), 0);
    CR_CHECK_EQ(static_cast<int>(info[0x10]), 0x11);   /* the caller's block is left alone */

    /* No block from the caller: the initialiser still gets a zeroed one. */
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, nullptr, 9), int32_t{1});
    CR_CHECK_EQ(g_ngx.ext_count, 2);
    CR_CHECK_EQ(static_cast<int>(g_ngx.ext_project[0]), 0);
    CR_CHECK_EQ(static_cast<int>(g_ngx.ext_project[0x27]), 0);
    CR_CHECK_EQ(static_cast<int>(g_ngx.ext_project_word), 0);

    g_ngx.ext_result = static_cast<int32_t>(0xBAD00005u);
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, nullptr, 9), static_cast<int32_t>(0xBAD00005u));
}

/* V-03-5: only the plain initialiser is set and the block names a project: refused. */
static void test_v03_5() {
    reset_state();
    Bindings b; ExportTable t;
    bind_ngx(b, true, true, false);
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3;
    unsigned char info[0x28] = {};
    const char* name = "project";
    std::memcpy(info, &name, sizeof name);
    const uint32_t count = 4;
    std::memcpy(info + 8, &count, sizeof count);
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, info, 9), static_cast<int32_t>(0xBAD0000Cu));
    CR_CHECK_EQ(g_ngx.plain_count, 0);

    /* A name with no count is not a project. */
    const uint32_t none = 0;
    std::memcpy(info + 8, &none, sizeof none);
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, info, 9), int32_t{1});
    CR_CHECK_EQ(g_ngx.plain_count, 1);
}

/* ── Entry point ─────────────────────────────────────────────────────── */

int main() {
    set_tls_index_check(usable_tls_index);
    test_v01_1();
    test_v01_2();
    test_v01_3();
    test_v01_4();
    test_v01_5();
    test_v01_6();
    test_v01_7();
    test_v01_8();
    test_v01_9();
    test_v01_10();
    test_v01_11();
    test_v01_12();
    test_v01_13();

    test_v02_1();
    test_v02_2();
    test_v02_3();
    test_v02_4();
    test_v02_5();

    test_v03_1();
    test_v03_2();
    test_v03_3();
    test_v03_4();
    test_v03_5();

    std::printf("cr_handoff: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
