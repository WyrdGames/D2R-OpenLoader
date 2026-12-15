/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "ol_mapper/cli.h"

#include <string>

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

// --help and -h win over everything else, even a missing --image.
static void test_help() {
    for (const char* flag : {"--help", "-h"}) {
        const char* alone[] = {"launch", flag};
        auto a = parseCli(2, alone);
        MT_CHECK(a.valid);
        MT_CHECK(a.helpRequested);

        const char* withOthers[] = {"launch", "--image", "game.exe", flag, "--dry-run"};
        auto b = parseCli(5, withOthers);
        MT_CHECK(b.valid);
        MT_CHECK(b.helpRequested);
    }
    const char* normal[] = {"launch", "--image", "game.exe"};
    MT_CHECK(!parseCli(3, normal).helpRequested);

    const std::string usage = cliUsage();
    for (const char* flag : {"--image", "--game-dir", "-mod <name>", "--config", "--manifest", "--log",
                             "--no-dialogs", "OPENLOADER_NO_DIALOGS", "--dry-run", "--help, -h"})
        MT_CHECK_STR_CONTAINS(usage, flag);
}

// -mod is the single-dash spelling D2RLoader users know; it fills the same field as --mod.
static void test_single_dash_mod() {
    const char* single[] = {"launch", "-mod", "MyMod", "--image", "game.exe"};
    auto a = parseCli(5, single);
    MT_CHECK(a.valid);
    MT_CHECK_EQ(a.modName, std::string("MyMod"));

    const char* dbl[] = {"launch", "--image", "game.exe", "--mod", "Other Mod"};
    auto b = parseCli(5, dbl);
    MT_CHECK(b.valid);
    MT_CHECK_EQ(b.modName, std::string("Other Mod"));

    const char* noValue[] = {"launch", "--image", "game.exe", "-mod"};
    auto c = parseCli(4, noValue);
    MT_CHECK(!c.valid);
    MT_CHECK_STR_CONTAINS(c.errorMsg, "missing value for -mod");

    const char* unicode[] = {"launch", "--image", "C:/Games/Diablo II Resurrected (\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88) caf\xC3\xA9/D2R.exe"};
    auto d = parseCli(3, unicode);
    MT_CHECK(d.valid);
    MT_CHECK_EQ(d.imagePath, std::string(unicode[2]));
}

static void test_missing_image_message() {
    const char* argv[] = {"launch", "--dry-run"};
    auto args = parseCli(2, argv);
    MT_CHECK(!args.valid);
    MT_CHECK_STR_CONTAINS(args.errorMsg, "--image <path to the retail D2R.exe>");
}

void run_cli_tests() {
    std::printf("CLI Tests:\n");
    MT_RUN(tv24_dry_run_valid);
    MT_RUN(tv25_dry_run_invalid);
    MT_RUN(test_missing_image);
    MT_RUN(test_unknown_arg);
    MT_RUN(test_all_args);
    MT_RUN(test_help);
    MT_RUN(test_single_dash_mod);
    MT_RUN(test_missing_image_message);
}
