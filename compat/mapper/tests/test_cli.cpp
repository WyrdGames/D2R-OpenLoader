/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "ol_mapper/cli.h"

using namespace ol::mapper;

static void tv24_dry_run_valid() {
    const char* argv[] = {"launch", "--image", "test.exe", "--dry-run"};
    auto args = parseCli(4, argv);
    MT_CHECK(args.valid);
    MT_CHECK(args.dryRun);
    MT_CHECK_EQ(args.imagePath, std::string("test.exe"));
}

static void tv25_dry_run_invalid() {
    const char* argv[] = {"launch", "--image", "corrupt.exe", "--dry-run"};
    auto args = parseCli(4, argv);
    MT_CHECK(args.valid);
    MT_CHECK(args.dryRun);
}

static void test_missing_image() {
    const char* argv[] = {"launch"};
    auto args = parseCli(1, argv);
    MT_CHECK(!args.valid);
}

static void test_unknown_arg() {
    const char* argv[] = {"launch", "--image", "test.exe", "--bogus"};
    auto args = parseCli(4, argv);
    MT_CHECK(!args.valid);
    MT_CHECK_STR_CONTAINS(args.errorMsg, "unrecognised argument");
}

static void test_all_args() {
    const char* argv[] = {
        "launch", "--image", "game.exe",
        "--manifest", "m/", "--config", "OpenLoader.toml",
        "--plugin-dir", "plugins/", "--mod", "mymod",
        "--log", "out.log", "--profile", "default",
        "--no-dialogs", "--dry-run"
    };
    auto args = parseCli(17, argv);
    MT_CHECK(args.valid);
    MT_CHECK_EQ(args.imagePath, std::string("game.exe"));
    MT_CHECK_EQ(args.manifestPath, std::string("m/"));
    MT_CHECK_EQ(args.configPath, std::string("OpenLoader.toml"));
    MT_CHECK_EQ(args.pluginDir, std::string("plugins/"));
    MT_CHECK_EQ(args.modName, std::string("mymod"));
    MT_CHECK_EQ(args.logPath, std::string("out.log"));
    MT_CHECK_EQ(args.profileName, std::string("default"));
    MT_CHECK(args.noDialogs);
    MT_CHECK(args.dryRun);
}

void run_cli_tests() {
    std::printf("CLI Tests:\n");
    MT_RUN(tv24_dry_run_valid);
    MT_RUN(tv25_dry_run_invalid);
    MT_RUN(test_missing_image);
    MT_RUN(test_unknown_arg);
    MT_RUN(test_all_args);
}
