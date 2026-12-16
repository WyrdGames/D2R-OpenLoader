/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "ol_mapper/cli.h"

#include <iterator>
#include <string>
#include <vector>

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
    for (const char* flag : {"--image", "--game-dir", "-mod <name>", "-txt",
                             "-no_debug_mode", "--no-debug-mode", "-debug_mode", "--debug-mode",
                             "--config", "--manifest", "identity manifest", "--log",
                             "--no-dialogs", "OPENLOADER_NO_DIALOGS", "--dry-run",
                             "-- <game args...>", "--help, -h"})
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

static void test_passthrough_separator() {
    const char* txtOnly[] = {"launch", "--image", "game.exe", "--", "-txt"};
    auto a = parseCli(static_cast<int>(std::size(txtOnly)), txtOnly);
    MT_CHECK(a.valid);
    MT_CHECK(a.modName.empty());
    MT_CHECK_EQ(a.gameArgs, (std::vector<std::string>{"-txt"}));

    const char* modAndTxt[] = {"launch", "--image", "game.exe", "--", "-mod", "SampleMod", "-txt"};
    auto b = parseCli(static_cast<int>(std::size(modAndTxt)), modAndTxt);
    MT_CHECK(b.valid);
    MT_CHECK_EQ(b.modName, std::string("SampleMod"));
    MT_CHECK_EQ(b.gameArgs, (std::vector<std::string>{"-mod", "SampleMod", "-txt"}));

    const char* launcherFlagsAfterSep[] = {
        "launch", "--image", "game.exe", "--", "--help", "--log", "after.log", "--no-dialogs", "--bogus"
    };
    auto c = parseCli(static_cast<int>(std::size(launcherFlagsAfterSep)), launcherFlagsAfterSep);
    MT_CHECK(c.valid);
    MT_CHECK(!c.helpRequested);
    MT_CHECK(c.logPath.empty());
    MT_CHECK(!c.noDialogs);
    MT_CHECK_EQ(c.gameArgs, (std::vector<std::string>{"--help", "--log", "after.log", "--no-dialogs", "--bogus"}));

    const char* trailingSep[] = {"launch", "--image", "game.exe", "--"};
    auto d = parseCli(static_cast<int>(std::size(trailingSep)), trailingSep);
    MT_CHECK(d.valid);
    MT_CHECK(d.gameArgs.empty());
}

static void test_direct_txt_and_dedup() {
    const char* directOnly[] = {"launch", "--image", "game.exe", "-txt"};
    auto a = parseCli(static_cast<int>(std::size(directOnly)), directOnly);
    MT_CHECK(a.valid);
    MT_CHECK_EQ(a.gameArgs, (std::vector<std::string>{"-txt"}));

    const char* directTwice[] = {"launch", "--image", "game.exe", "-txt", "-txt"};
    auto b = parseCli(static_cast<int>(std::size(directTwice)), directTwice);
    MT_CHECK(b.valid);
    MT_CHECK_EQ(b.gameArgs, (std::vector<std::string>{"-txt"}));

    const char* bothSides[] = {"launch", "--image", "game.exe", "-txt", "--", "-txt"};
    auto c = parseCli(static_cast<int>(std::size(bothSides)), bothSides);
    MT_CHECK(c.valid);
    MT_CHECK_EQ(c.gameArgs, (std::vector<std::string>{"-txt"}));

    const char* bothWithMod[] = {"launch", "--image", "game.exe", "-txt", "--", "-mod", "SampleMod", "-txt"};
    auto d = parseCli(static_cast<int>(std::size(bothWithMod)), bothWithMod);
    MT_CHECK(d.valid);
    MT_CHECK_EQ(d.modName, std::string("SampleMod"));
    MT_CHECK_EQ(d.gameArgs, (std::vector<std::string>{"-mod", "SampleMod", "-txt"}));

    const char* beforeWithModAfter[] = {"launch", "--image", "game.exe", "-txt", "--", "-mod", "SampleMod"};
    auto e = parseCli(static_cast<int>(std::size(beforeWithModAfter)), beforeWithModAfter);
    MT_CHECK(e.valid);
    MT_CHECK_EQ(e.modName, std::string("SampleMod"));
    MT_CHECK_EQ(e.gameArgs, (std::vector<std::string>{"-mod", "SampleMod", "-txt"}));
}

static void test_mod_reconciliation() {
    const char* launcherModOnly[] = {"launch", "--image", "game.exe", "--mod", "SampleMod", "--", "-txt"};
    auto a = parseCli(static_cast<int>(std::size(launcherModOnly)), launcherModOnly);
    MT_CHECK(a.valid);
    MT_CHECK_EQ(a.modName, std::string("SampleMod"));
    MT_CHECK_EQ(a.gameArgs, (std::vector<std::string>{"-txt"}));

    const char* matchingBoth[] = {
        "launch", "--image", "game.exe", "--mod", "SampleMod", "--", "-mod", "SampleMod", "-txt"
    };
    auto b = parseCli(static_cast<int>(std::size(matchingBoth)), matchingBoth);
    MT_CHECK(b.valid);
    MT_CHECK_EQ(b.modName, std::string("SampleMod"));
    MT_CHECK_EQ(b.gameArgs, (std::vector<std::string>{"-mod", "SampleMod", "-txt"}));

    const char* conflictAcrossSep[] = {
        "launch", "--image", "game.exe", "--mod", "SampleMod", "--", "-mod", "OtherMod"
    };
    auto c = parseCli(static_cast<int>(std::size(conflictAcrossSep)), conflictAcrossSep);
    MT_CHECK(!c.valid);
    MT_CHECK_STR_CONTAINS(c.errorMsg, "conflicting");
    MT_CHECK_STR_CONTAINS(c.errorMsg, "SampleMod");
    MT_CHECK_STR_CONTAINS(c.errorMsg, "OtherMod");

    const char* conflictAfterSep[] = {
        "launch", "--image", "game.exe", "--", "-mod", "SampleMod", "-mod", "OtherMod"
    };
    auto d = parseCli(static_cast<int>(std::size(conflictAfterSep)), conflictAfterSep);
    MT_CHECK(!d.valid);
    MT_CHECK_STR_CONTAINS(d.errorMsg, "conflicting");
    MT_CHECK_STR_CONTAINS(d.errorMsg, "SampleMod");
    MT_CHECK_STR_CONTAINS(d.errorMsg, "OtherMod");

    const char* matchingAfterSep[] = {
        "launch", "--image", "game.exe", "--", "-mod", "SampleMod", "-mod", "SampleMod"
    };
    auto e = parseCli(static_cast<int>(std::size(matchingAfterSep)), matchingAfterSep);
    MT_CHECK(e.valid);
    MT_CHECK_EQ(e.modName, std::string("SampleMod"));

    const char* conflictBeforeSep[] = {
        "launch", "--image", "game.exe", "--mod", "SampleMod", "-mod", "OtherMod"
    };
    auto f = parseCli(static_cast<int>(std::size(conflictBeforeSep)), conflictBeforeSep);
    MT_CHECK(!f.valid);
    MT_CHECK_STR_CONTAINS(f.errorMsg, "conflicting");
    MT_CHECK_STR_CONTAINS(f.errorMsg, "SampleMod");
    MT_CHECK_STR_CONTAINS(f.errorMsg, "OtherMod");

    const char* matchingBeforeSep[] = {
        "launch", "--image", "game.exe", "--mod", "SampleMod", "-mod", "SampleMod"
    };
    auto g = parseCli(static_cast<int>(std::size(matchingBeforeSep)), matchingBeforeSep);
    MT_CHECK(g.valid);
    MT_CHECK_EQ(g.modName, std::string("SampleMod"));

    const char* missingAfterSep[] = {"launch", "--image", "game.exe", "--", "-mod"};
    auto h = parseCli(static_cast<int>(std::size(missingAfterSep)), missingAfterSep);
    MT_CHECK(!h.valid);
    MT_CHECK_EQ(h.errorMsg, std::string("missing value for -mod after --"));

    const char* emptyAfterSep[] = {"launch", "--image", "game.exe", "--", "-mod", ""};
    auto k = parseCli(static_cast<int>(std::size(emptyAfterSep)), emptyAfterSep);
    MT_CHECK(!k.valid);
    MT_CHECK_EQ(k.errorMsg, std::string("missing value for -mod after --"));

    const char* logMissingBeforeSep[] = {"launch", "--image", "game.exe", "--log", "--", "-txt"};
    auto m = parseCli(static_cast<int>(std::size(logMissingBeforeSep)), logMissingBeforeSep);
    MT_CHECK(!m.valid);
    MT_CHECK_STR_CONTAINS(m.errorMsg, "missing value for --log");

    const char* emptyManifest[] = {"launch", "--image", "game.exe", "--manifest", ""};
    auto n = parseCli(static_cast<int>(std::size(emptyManifest)), emptyManifest);
    MT_CHECK(!n.valid);
    MT_CHECK_STR_CONTAINS(n.errorMsg, "missing value for --manifest");
}

static void test_prescan_cli_logging() {
    const char* beforeUnknown[] = {"launch", "--log", "first.log", "--bogus", "--no-dialogs"};
    auto a = preScanCliLogging(static_cast<int>(std::size(beforeUnknown)), beforeUnknown);
    MT_CHECK_EQ(a.logPath, std::string("first.log"));
    MT_CHECK(a.noDialogs);

    const char* afterUnknown[] = {"launch", "--bogus", "--log", "second.log"};
    auto b = preScanCliLogging(static_cast<int>(std::size(afterUnknown)), afterUnknown);
    MT_CHECK_EQ(b.logPath, std::string("second.log"));
    MT_CHECK(!b.noDialogs);

    const char* lastWins[] = {"launch", "--log", "first.log", "--log", "second.log"};
    auto c = preScanCliLogging(static_cast<int>(std::size(lastWins)), lastWins);
    MT_CHECK_EQ(c.logPath, std::string("second.log"));

    const char* stopsAtSep[] = {"launch", "--log", "before.log", "--", "--log", "after.log", "--no-dialogs"};
    auto d = preScanCliLogging(static_cast<int>(std::size(stopsAtSep)), stopsAtSep);
    MT_CHECK_EQ(d.logPath, std::string("before.log"));
    MT_CHECK(!d.noDialogs);

    const char* onlyAfterSep[] = {"launch", "--", "--log", "after.log", "--no-dialogs"};
    auto e = preScanCliLogging(static_cast<int>(std::size(onlyAfterSep)), onlyAfterSep);
    MT_CHECK(e.logPath.empty());
    MT_CHECK(!e.noDialogs);

    const char* logAtEnd[] = {"launch", "--no-dialogs", "--log"};
    auto f = preScanCliLogging(static_cast<int>(std::size(logAtEnd)), logAtEnd);
    MT_CHECK(f.logPath.empty());
    MT_CHECK(f.noDialogs);

    const char* logBeforeSep[] = {"launch", "--log", "--", "--no-dialogs", "--log", "after.log"};
    auto g = preScanCliLogging(static_cast<int>(std::size(logBeforeSep)), logBeforeSep);
    MT_CHECK(g.logPath.empty());
    MT_CHECK(!g.noDialogs);

    const char* logEmptyValue[] = {"launch", "--log", "kept.log", "--log", "", "--no-dialogs"};
    auto h = preScanCliLogging(static_cast<int>(std::size(logEmptyValue)), logEmptyValue);
    MT_CHECK_EQ(h.logPath, std::string("kept.log"));
    MT_CHECK(h.noDialogs);
}

static void test_debug_mode_flags() {
    const char* unset[] = {"launch", "--image", "game.exe"};
    auto a = parseCli(static_cast<int>(std::size(unset)), unset);
    MT_CHECK(a.valid);
    MT_CHECK(!a.debugMode.has_value());
    MT_CHECK(a.gameArgs.empty());

    for (const char* flag : {"-no_debug_mode", "--no-debug-mode", "-NO_DEBUG_MODE", "--No-Debug-Mode"}) {
        const char* argv[] = {"launch", "--image", "game.exe", flag};
        auto args = parseCli(static_cast<int>(std::size(argv)), argv);
        MT_CHECK(args.valid);
        MT_CHECK(args.debugMode.has_value());
        MT_CHECK(!*args.debugMode);
        MT_CHECK_EQ(args.gameArgs, (std::vector<std::string>{"-no_debug_mode"}));
    }

    for (const char* flag : {"-debug_mode", "--debug-mode", "-DEBUG_MODE", "--Debug-Mode"}) {
        const char* argv[] = {"launch", "--image", "game.exe", flag};
        auto args = parseCli(static_cast<int>(std::size(argv)), argv);
        MT_CHECK(args.valid);
        MT_CHECK(args.debugMode.has_value());
        MT_CHECK(*args.debugMode);
        MT_CHECK_EQ(args.gameArgs, (std::vector<std::string>{"-debug_mode"}));
    }

    const char* offThenOn[] = {"launch", "--image", "game.exe", "-no_debug_mode", "-debug_mode"};
    auto b = parseCli(static_cast<int>(std::size(offThenOn)), offThenOn);
    MT_CHECK(b.valid);
    MT_CHECK(b.debugMode.has_value());
    MT_CHECK(*b.debugMode);
    MT_CHECK_EQ(b.gameArgs, (std::vector<std::string>{"-debug_mode"}));

    const char* onThenOff[] = {"launch", "--image", "game.exe", "-debug_mode", "-no_debug_mode"};
    auto c = parseCli(static_cast<int>(std::size(onThenOff)), onThenOff);
    MT_CHECK(c.valid);
    MT_CHECK(c.debugMode.has_value());
    MT_CHECK(!*c.debugMode);
    MT_CHECK_EQ(c.gameArgs, (std::vector<std::string>{"-no_debug_mode"}));

    const char* mixed[] = {"launch", "--no-debug-mode", "--image", "game.exe", "-DEBUG_MODE", "--no-debug-mode"};
    auto d = parseCli(static_cast<int>(std::size(mixed)), mixed);
    MT_CHECK(d.valid);
    MT_CHECK(d.debugMode.has_value());
    MT_CHECK(!*d.debugMode);
    MT_CHECK_EQ(d.gameArgs, (std::vector<std::string>{"-no_debug_mode"}));

    const char* beforeAndAfter[] = {"launch", "--image", "game.exe", "-no_debug_mode", "--", "-debug_mode"};
    auto f = parseCli(static_cast<int>(std::size(beforeAndAfter)), beforeAndAfter);
    MT_CHECK(f.valid);
    MT_CHECK(f.debugMode.has_value());
    MT_CHECK(*f.debugMode);
    MT_CHECK_EQ(f.gameArgs, (std::vector<std::string>{"-debug_mode"}));

    const char* afterOnly[] = {"launch", "--image", "game.exe", "--", "-no_debug_mode"};
    auto g = parseCli(static_cast<int>(std::size(afterOnly)), afterOnly);
    MT_CHECK(g.valid);
    MT_CHECK(g.debugMode.has_value());
    MT_CHECK(!*g.debugMode);
    MT_CHECK_EQ(g.gameArgs, (std::vector<std::string>{"-no_debug_mode"}));

    const char* afterLastWins[] = {"launch", "--image", "game.exe", "--", "-debug_mode", "-NO_DEBUG_MODE"};
    auto h = parseCli(static_cast<int>(std::size(afterLastWins)), afterLastWins);
    MT_CHECK(h.valid);
    MT_CHECK(h.debugMode.has_value());
    MT_CHECK(!*h.debugMode);
    MT_CHECK_EQ(h.gameArgs, (std::vector<std::string>{"-debug_mode", "-NO_DEBUG_MODE"}));

    const char* modValueSkipped[] = {"launch", "--image", "game.exe", "--", "-mod", "-no_debug_mode"};
    auto k = parseCli(static_cast<int>(std::size(modValueSkipped)), modValueSkipped);
    MT_CHECK(k.valid);
    MT_CHECK(!k.debugMode.has_value());
    MT_CHECK_EQ(k.modName, std::string("-no_debug_mode"));
    MT_CHECK_EQ(k.gameArgs, (std::vector<std::string>{"-mod", "-no_debug_mode"}));

    const char* suffix[] = {"launch", "--image", "game.exe", "-debug_modes"};
    auto e = parseCli(static_cast<int>(std::size(suffix)), suffix);
    MT_CHECK(!e.valid);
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
    MT_RUN(test_passthrough_separator);
    MT_RUN(test_direct_txt_and_dedup);
    MT_RUN(test_mod_reconciliation);
    MT_RUN(test_prescan_cli_logging);
    MT_RUN(test_debug_mode_flags);
}
