/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include <cstdio>
#include <cstring>

extern void run_pe_validate_tests();
extern void run_relocation_tests();
extern void run_image_guard_tests();
extern void run_cli_tests();
extern void run_core_loader_tests();
extern void run_game_data_tests();
extern void run_preflight_tests();
extern void run_import_tests();
extern void run_mapping_tests();
extern void runImageViewTests();
extern void runIdentityTests();
extern void runCmdlineHookTests();
extern void run_exception_tests();
extern void run_tls_tests();
extern void run_integration_tests();
extern void install_crash_report();
#ifdef _WIN32
extern int map_static_tls_fixture();
#endif

int main(int argc, char* argv[]) {
    install_crash_report();
#ifdef _WIN32
    if (argc == 2 && std::strcmp(argv[1], "--map-static-tls-fixture") == 0)
        return map_static_tls_fixture();
#endif
    bool runAll = (argc < 2);
    auto want = [&](const char* name) {
        if (runAll) return true;
        for (int i = 1; i < argc; ++i)
            if (std::strcmp(argv[i], name) == 0) return true;
        return false;
    };

    std::printf("ol_mapper_tests\n");
    std::printf("===============\n");

    if (want("validate"))    run_pe_validate_tests();
    if (want("relocations")) run_relocation_tests();
    if (want("image_guard")) run_image_guard_tests();
    if (want("cli"))         run_cli_tests();
    if (want("core_loader")) run_core_loader_tests();
    if (want("game_data"))   run_game_data_tests();
    if (want("preflight"))   run_preflight_tests();
    if (want("imports"))     run_import_tests();
    if (want("mapping"))     run_mapping_tests();
    if (want("image_view"))  runImageViewTests();
    if (want("identity"))    runIdentityTests();
    if (want("cmdline_hook")) runCmdlineHookTests();
    if (want("exceptions"))  run_exception_tests();
    if (want("tls"))         run_tls_tests();
    if (want("integration")) run_integration_tests();

    std::printf("\n========================================\n");
    std::printf("Results: %d/%d passed",
                mt::g_run - mt::g_fail, mt::g_run);
    if (mt::g_skip > 0)
        std::printf(", %d skipped", mt::g_skip);
    std::printf("\n");

    return mt::g_fail ? 1 : 0;
}
