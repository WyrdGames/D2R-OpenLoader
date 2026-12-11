/*
 * test_kernel32.cpp — All 16 synthetic test vectors for the KERNEL32
 * compatibility group (Group 03).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "kernel32.h"

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <set>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

/* ── V-03-FWD-1: forwarder table has 267 correct entries ────────────── */

static void test_fwd1_forwarder_table(void) {
    const ol_cr_k32_fwd_t *tbl = ol_cr_kernel32_fwd_table();
    size_t count = ol_cr_kernel32_fwd_count();

    CR_CHECK_EQ(count, size_t{267});

    std::set<uint32_t> seen_ordinals;
    for (size_t i = 0; i < count; ++i) {
        CR_CHECK(tbl[i].name != nullptr);
        CR_CHECK(tbl[i].target != nullptr);

        std::string expected_target = std::string("KERNEL32.") + tbl[i].name;
        CR_CHECK(expected_target == tbl[i].target);

        bool in_range =
            (tbl[i].ordinal >= 2008 && tbl[i].ordinal <= 2039) ||
            (tbl[i].ordinal >= 2043 && tbl[i].ordinal <= 2072) ||
            (tbl[i].ordinal >= 2075 && tbl[i].ordinal <= 2281);
        CR_CHECK(in_range);

        CR_CHECK(seen_ordinals.find(tbl[i].ordinal) == seen_ordinals.end());
        seen_ordinals.insert(tbl[i].ordinal);
    }

    CR_CHECK_EQ(seen_ordinals.size(), size_t{267});
}

/* ── V-03-FWD-2: representative subset registered and callable ──────── */

static void test_fwd2_representative_passthrough(void) {
    ol::cr::ExportTable exports;
    ol_cr_register_kernel32(exports.get(), nullptr);

    CR_CHECK_EQ(exports.count(), size_t{271});

    struct { const char *name; uint32_t ordinal; } subset[] = {
        {"GetCurrentProcessId",  2082},
        {"GetLastError",         2102},
        {"SetLastError",         2236},
        {"GetTickCount64",       2140},
        {"Sleep",                2245},
    };

    for (const auto &s : subset) {
        void *by_name = ol_cr_export_table_find_by_name(exports.get(), s.name);
        void *by_ord  = ol_cr_export_table_find_by_ordinal(exports.get(),
                                                            s.ordinal);
        CR_CHECK(by_name != nullptr);
        CR_CHECK(by_ord != nullptr);
        CR_CHECK(by_name == by_ord);
    }
}

/* ── V-03-FWD-3: ordinals 2040–2042 absent from forwarder table ────── */

static void test_fwd3_group01_gaps(void) {
    const ol_cr_k32_fwd_t *tbl = ol_cr_kernel32_fwd_table();
    size_t count = ol_cr_kernel32_fwd_count();

    for (size_t i = 0; i < count; ++i) {
        CR_CHECK(tbl[i].ordinal != 2040);
        CR_CHECK(tbl[i].ordinal != 2041);
        CR_CHECK(tbl[i].ordinal != 2042);
    }
}

/* ── V-03-FWD-4: ordinals 2073–2074 not in forwarder table, but ─────
 *                registered in export table as code                    */

static void test_fwd4_overrides_not_forwarders(void) {
    const ol_cr_k32_fwd_t *tbl = ol_cr_kernel32_fwd_table();
    size_t count = ol_cr_kernel32_fwd_count();

    for (size_t i = 0; i < count; ++i) {
        CR_CHECK(tbl[i].ordinal != 2073);
        CR_CHECK(tbl[i].ordinal != 2074);
        CR_CHECK(tbl[i].ordinal != 2108);
        CR_CHECK(tbl[i].ordinal != 2109);
    }

    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;
    ol_cr_register_kernel32(exports.get(), bindings.get());

    void *fn_a = ol_cr_export_table_find_by_ordinal(exports.get(), 2073);
    void *fn_w = ol_cr_export_table_find_by_ordinal(exports.get(), 2074);
    CR_CHECK(fn_a != nullptr);
    CR_CHECK(fn_w != nullptr);

    void *fwd_sample = ol_cr_export_table_find_by_ordinal(exports.get(), 2008);
    CR_CHECK(fn_a != fwd_sample);
    CR_CHECK(fn_w != fwd_sample);
    CR_CHECK(fn_a != fn_w);

    void *mod_a = ol_cr_export_table_find_by_ordinal(exports.get(), 2108);
    void *mod_w = ol_cr_export_table_find_by_ordinal(exports.get(), 2109);
    CR_CHECK(mod_a != nullptr);
    CR_CHECK(mod_w != nullptr);
    CR_CHECK(mod_a != fwd_sample);
    CR_CHECK(mod_w != fwd_sample);
    CR_CHECK(mod_a != mod_w);
}

/* ── V-03-CL-1: GetCommandLineW returns set launch command line ─────── */

static void test_cl1_get_cmdline_w(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t cmd[] = L"\"C:\\test\\game.exe\" -mod TestMod";
    bindings.set_var("game.var.launch_command_line_w",
                     static_cast<void *>(cmd));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<wchar_t *(void)>("GetCommandLineW");
    CR_CHECK(fn != nullptr);
    wchar_t *result = fn();
    CR_CHECK(result != nullptr);
    CR_CHECK(std::wcscmp(result,
                         L"\"C:\\test\\game.exe\" -mod TestMod") == 0);
}

/* ── V-03-CL-2: GetCommandLineW returns same pointer on two calls ───── */

static void test_cl2_cmdline_w_stable_ptr(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t cmd[] = L"\"C:\\test\\game.exe\" -mod TestMod";
    bindings.set_var("game.var.launch_command_line_w",
                     static_cast<void *>(cmd));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<wchar_t *(void)>("GetCommandLineW");
    CR_CHECK(fn != nullptr);
    wchar_t *r1 = fn();
    wchar_t *r2 = fn();
    CR_CHECK(r1 == r2);
}

/* ── V-03-CL-3: GetCommandLineA returns set launch command line ─────── */

static void test_cl3_get_cmdline_a(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static char cmd[] = "\"C:\\test\\game.exe\" -mod TestMod";
    bindings.set_var("game.var.launch_command_line_a",
                     static_cast<void *>(cmd));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<char *(void)>("GetCommandLineA");
    CR_CHECK(fn != nullptr);
    char *result = fn();
    CR_CHECK(result != nullptr);
    CR_CHECK(std::strcmp(result,
                        "\"C:\\test\\game.exe\" -mod TestMod") == 0);
}

/* ── V-03-CL-4: GetCommandLineA returns same pointer on two calls ───── */

static void test_cl4_cmdline_a_stable_ptr(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static char cmd[] = "\"C:\\test\\game.exe\" -mod TestMod";
    bindings.set_var("game.var.launch_command_line_a",
                     static_cast<void *>(cmd));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<char *(void)>("GetCommandLineA");
    CR_CHECK(fn != nullptr);
    char *r1 = fn();
    char *r2 = fn();
    CR_CHECK(r1 == r2);
}

/* ── V-03-CL-5: GetCommandLineW fallback when not set ──────────────── */

static void test_cl5_cmdline_w_fallback(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<wchar_t *(void)>("GetCommandLineW");
    CR_CHECK(fn != nullptr);
    wchar_t *result = fn();
    CR_CHECK(result != nullptr);

#ifdef _WIN32
    CR_CHECK(result == ::GetCommandLineW());
#endif
}

/* ── V-03-CL-6: GetCommandLineA fallback when not set ──────────────── */

static void test_cl6_cmdline_a_fallback(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<char *(void)>("GetCommandLineA");
    CR_CHECK(fn != nullptr);
    char *result = fn();
    CR_CHECK(result != nullptr);

#ifdef _WIN32
    CR_CHECK(result == ::GetCommandLineA());
#endif
}

/* ── V-03-CL-7: GetCommandLineW with empty string ──────────────────── */

static void test_cl7_cmdline_w_empty(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t empty[] = L"";
    bindings.set_var("game.var.launch_command_line_w",
                     static_cast<void *>(empty));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<wchar_t *(void)>("GetCommandLineW");
    CR_CHECK(fn != nullptr);
    wchar_t *result = fn();
    CR_CHECK(result != nullptr);
    CR_CHECK(result[0] == L'\0');
}

/* ── V-03-CL-8: non-ASCII wide + ACP ANSI conversion ───────────────── */

static void test_cl8_cmdline_non_ascii(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t cmd_w[] = L"game.exe -mod T\u00ebst";
    static char    cmd_a[] = "game.exe -mod T\xebst";

    bindings.set_var("game.var.launch_command_line_w",
                     static_cast<void *>(cmd_w));
    bindings.set_var("game.var.launch_command_line_a",
                     static_cast<void *>(cmd_a));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn_w = exports.find_by_name<wchar_t *(void)>("GetCommandLineW");
    CR_CHECK(fn_w != nullptr);
    wchar_t *rw = fn_w();
    CR_CHECK(rw != nullptr);
    CR_CHECK(std::wcscmp(rw, L"game.exe -mod T\u00ebst") == 0);

    auto *fn_a = exports.find_by_name<char *(void)>("GetCommandLineA");
    CR_CHECK(fn_a != nullptr);
    char *ra = fn_a();
    CR_CHECK(ra != nullptr);
    CR_CHECK(std::strcmp(ra, "game.exe -mod T\xebst") == 0);
}

/* ── V-03-MP-1: GetModuleFileNameW reports the game module path ─────── */

using ModulePathW = uint32_t(void *, wchar_t *, uint32_t);
using ModulePathA = uint32_t(void *, char *, uint32_t);

static void test_mp1_module_path_w(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t path[] = L"C:\\Games\\Game\\Game.exe";
    bindings.set_var("game.var.launch_module_path_w", static_cast<void *>(path));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<ModulePathW>("GetModuleFileNameW");
    CR_CHECK(fn != nullptr);
    wchar_t buf[64] = {};
    CR_CHECK_EQ(fn(nullptr, buf, 64), uint32_t{22});
    CR_CHECK(std::wcscmp(buf, path) == 0);
}

/* ── V-03-MP-2: GetModuleFileNameA reports the game module path ─────── */

static void test_mp2_module_path_a(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static char path[] = "C:\\Games\\Game\\Game.exe";
    bindings.set_var("game.var.launch_module_path_a", static_cast<void *>(path));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<ModulePathA>("GetModuleFileNameA");
    CR_CHECK(fn != nullptr);
    char buf[64] = {};
    CR_CHECK_EQ(fn(nullptr, buf, 64), uint32_t{22});
    CR_CHECK(std::strcmp(buf, path) == 0);
}

/* ── V-03-MP-3: a short buffer is truncated and terminated ──────────── */

static void test_mp3_module_path_truncated(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;

    static wchar_t path[] = L"C:\\Games\\Game\\Game.exe";
    bindings.set_var("game.var.launch_module_path_w", static_cast<void *>(path));
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<ModulePathW>("GetModuleFileNameW");
    CR_CHECK(fn != nullptr);
    wchar_t buf[8];
    std::wmemset(buf, L'x', 8);
    CR_CHECK_EQ(fn(nullptr, buf, 8), uint32_t{8});
    CR_CHECK(std::wcscmp(buf, L"C:\\Game") == 0);
#ifdef _WIN32
    CR_CHECK_EQ(::GetLastError(), static_cast<DWORD>(ERROR_INSUFFICIENT_BUFFER));
#endif
    CR_CHECK_EQ(fn(nullptr, buf, 0), uint32_t{0});
}

/* ── V-03-MP-4: no module path set, or another module, falls through ── */

static void test_mp4_module_path_fallback(void) {
    ol::cr::ExportTable exports;
    ol::cr::Bindings bindings;
    ol_cr_register_kernel32(exports.get(), bindings.get());

    auto *fn = exports.find_by_name<ModulePathW>("GetModuleFileNameW");
    CR_CHECK(fn != nullptr);
#ifdef _WIN32
    wchar_t got[MAX_PATH] = {}, real[MAX_PATH] = {};
    CR_CHECK_EQ(fn(nullptr, got, MAX_PATH), ::GetModuleFileNameW(nullptr, real, MAX_PATH));
    CR_CHECK(std::wcscmp(got, real) == 0);

    static wchar_t path[] = L"C:\\Games\\Game\\Game.exe";
    ol::cr::ExportTable exports2;
    ol::cr::Bindings bindings2;
    bindings2.set_var("game.var.launch_module_path_w", static_cast<void *>(path));
    ol_cr_register_kernel32(exports2.get(), bindings2.get());
    auto *fn2 = exports2.find_by_name<ModulePathW>("GetModuleFileNameW");
    HMODULE k32 = ::GetModuleHandleW(L"kernel32.dll");
    CR_CHECK_EQ(fn2(k32, got, MAX_PATH), ::GetModuleFileNameW(k32, real, MAX_PATH));
    CR_CHECK(std::wcscmp(got, real) == 0);
    CR_CHECK_EQ(fn2(::GetModuleHandleW(nullptr), got, MAX_PATH), uint32_t{22});
    CR_CHECK(std::wcscmp(got, path) == 0);
#else
    wchar_t buf[4] = {L'x'};
    CR_CHECK_EQ(fn(nullptr, buf, 4), uint32_t{0});
    CR_CHECK(buf[0] == L'\0');
#endif
}

/* ── main ───────────────────────────────────────────────────────────── */

int main(void) {
    test_fwd1_forwarder_table();
    test_fwd2_representative_passthrough();
    test_fwd3_group01_gaps();
    test_fwd4_overrides_not_forwarders();
    test_cl1_get_cmdline_w();
    test_cl2_cmdline_w_stable_ptr();
    test_cl3_get_cmdline_a();
    test_cl4_cmdline_a_stable_ptr();
    test_cl5_cmdline_w_fallback();
    test_cl6_cmdline_a_fallback();
    test_cl7_cmdline_w_empty();
    test_cl8_cmdline_non_ascii();
    test_mp1_module_path_w();
    test_mp2_module_path_a();
    test_mp3_module_path_truncated();
    test_mp4_module_path_fallback();

    std::printf("\nol_cr_kernel32_tests: %d tests run, %d failed\n",
                cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed > 0 ? 1 : 0;
}
