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
    CR_CHECK(state().plugins_loaded >= 1);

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

    CR_CHECK_EQ(do_prepare(t, pe), int32_t{1});
    CR_CHECK_EQ(get_init_game(t)(), int32_t{1});
    CR_CHECK(state().mod_dir_scanned);

    remove_temp_dir(tmp);
}

/* ════════════════════════════════════════════════════════════════════════
   D2RCore_InitializeNgxD3D12 — V-03-1 .. V-03-3
   ════════════════════════════════════════════════════════════════════ */

struct NgxCall {
    int count = 0;
    void* args[4] = {};
    int32_t flags = 0;
    int32_t result = 0;
};
static NgxCall g_ngx;

static int32_t mock_ngx_original(void* a, void* b, void* c, void* d, int32_t flags) {
    ++g_ngx.count;
    g_ngx.args[0] = a; g_ngx.args[1] = b; g_ngx.args[2] = c; g_ngx.args[3] = d;
    g_ngx.flags = flags;
    return g_ngx.result;
}

static void test_v03_1() {
    reset_state();
    g_ngx = NgxCall{};
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3, s4;
    const int32_t result = get_init_ngx(t)(&s1, &s2, &s3, &s4, 7);
    CR_CHECK_EQ(g_ngx.count, 0);
    // A failure the game's NVSDK_NGX_FAILED test counts, never 0 or 1.
    CR_CHECK_EQ(static_cast<uint32_t>(result) & 0xFFF00000u, 0xBAD00000u);
}

static void test_v03_2() {
    reset_state();
    g_ngx = NgxCall{};
    g_ngx.result = 1;
    Bindings b; ExportTable t;
    b.set_fn("game.fn.orig_InitializeNgxD3D12", reinterpret_cast<void(*)(void)>(&mock_ngx_original));
    ol_cr_register_handoff(t.get(), b.get());
    int s1, s2, s3, s4;
    CR_CHECK_EQ(get_init_ngx(t)(&s1, &s2, &s3, &s4, 7), int32_t{1});
    CR_CHECK_EQ(g_ngx.count, 1);
    CR_CHECK(g_ngx.args[0] == &s1);
    CR_CHECK(g_ngx.args[1] == &s2);
    CR_CHECK(g_ngx.args[2] == &s3);
    CR_CHECK(g_ngx.args[3] == &s4);
    CR_CHECK_EQ(g_ngx.flags, int32_t{7});
}

static void test_v03_3() {
    reset_state();
    g_ngx = NgxCall{};
    g_ngx.result = static_cast<int32_t>(0xBAD0000Cu);
    Bindings b; ExportTable t;
    b.set_fn("game.fn.orig_InitializeNgxD3D12", reinterpret_cast<void(*)(void)>(&mock_ngx_original));
    ol_cr_register_handoff(t.get(), b.get());
    CR_CHECK_EQ(get_init_ngx(t)(nullptr, nullptr, nullptr, nullptr, 0), static_cast<int32_t>(0xBAD0000Cu));
    CR_CHECK_EQ(g_ngx.count, 1);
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

    std::printf("cr_handoff: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
