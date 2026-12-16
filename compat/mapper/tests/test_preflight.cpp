/* SPDX-License-Identifier: LGPL-3.0-or-later */
// First-run preflight tests (PF-*). Every folder is a synthetic tree under the temp directory whose name holds
// spaces, parentheses and non-ASCII characters, as a real install path can.
#include "test_harness.h"
#include "ol_mapper/cli.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/preflight.h"
#include "ol_mapper/utf8_path.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ol::mapper;
namespace fs = std::filesystem;

namespace {

const char* kUnicodeName = "Diablo II Resurrected (\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88) caf\xC3\xA9";

struct UnicodeDir {
    fs::path root;

    UnicodeDir() {
        static std::atomic<int> n{0};
        root = fs::temp_directory_path() /
               pathFromUtf8(std::string("ol_pf ") + kUnicodeName + " " + std::to_string(++n));
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~UnicodeDir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    std::string utf8() const { return pathToUtf8(root); }
    std::string utf8(const fs::path& rel) const { return pathToUtf8(root / rel); }
    void file(const fs::path& rel, const std::string& text = "x") const {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel, std::ios::binary) << text;
    }
};

} // namespace

// PF-01: UTF-8 path strings round-trip through std::filesystem and name real files.
static void pf01_utf8_path_round_trip() {
    const std::string name = kUnicodeName;
    MT_CHECK_EQ(pathToUtf8(pathFromUtf8(name)), name);
    MT_CHECK_EQ(pathToUtf8(pathFromUtf8("")), std::string());

    UnicodeDir d;
    MT_CHECK(fs::is_directory(pathFromUtf8(d.utf8())));
    MT_CHECK(d.utf8().find(name) != std::string::npos);
    d.file("sub dir/file (1).txt", "hello");
    std::ifstream in(pathFromUtf8(d.utf8("sub dir/file (1).txt")), std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    MT_CHECK_EQ(text, std::string("hello"));
}

// PF-02: a mod name must be one folder name; traversal, separators and control characters are refused.
static void pf02_mod_name_validation() {
    for (const char* good : {"MyMod", "my-mod_2", "Mod With Spaces", "\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88"})
        MT_CHECK(!validateModName(good).has_value());

    const char* bad[] = {"", "..", "../evil", "a/b", "a\\b", "C:", "C:evil", "x\x01y", "a..b", "mod.", " mod",
                         "mod ", "a|b", "a*b"};
    for (const char* name : bad) {
        auto f = validateModName(name);
        MT_CHECK(f.has_value());
        if (!f) continue;
        MT_CHECK(f->kind == PreflightError::Mod);
        MT_CHECK_EQ(f->exitCode, kExitUsage);
        MT_CHECK_EQ(f->subject, std::string(name));
    }

    auto trav = validateModName("../evil");
    MT_CHECK_STR_CONTAINS(trav->detail, "'..'");
    const std::string msg = formatPreflightError(*trav);
    MT_CHECK_STR_CONTAINS(msg, "The mod given with -mod cannot be used.");
    MT_CHECK_STR_CONTAINS(msg, "Mod: ../evil");
    MT_CHECK_STR_CONTAINS(msg, "Fix: Pass only the name of a folder under <game folder>/mods");
    MT_CHECK_STR_CONTAINS(validateModName("a/b")->detail, "path separator");
    MT_CHECK_STR_CONTAINS(validateModName("C:")->detail, "':'");
    MT_CHECK_STR_CONTAINS(validateModName("x\x01y")->detail, "control character");
    MT_CHECK_STR_CONTAINS(formatPreflightError(*validateModName("")), "Mod: (not given)");
}

// PF-03: the mod folder must exist under <game-dir>/mods; the message names the exact folder checked.
static void pf03_mod_directory() {
    UnicodeDir game;
    const std::string expected = game.utf8(fs::path("mods") / "MyMod");

    auto missing = validateModDirectory(game.utf8(), "MyMod");
    MT_CHECK(missing.has_value());
    MT_CHECK_EQ(missing->subject, expected);
    MT_CHECK_STR_CONTAINS(missing->detail, "no folder named 'MyMod'");
    MT_CHECK_STR_CONTAINS(missing->detail, "mods/MyMod/MyMod.mpq");
    MT_CHECK_STR_CONTAINS(formatPreflightError(*missing), ("Mod: " + expected).c_str());

    game.file(fs::path("mods") / "MyMod");
    auto notDir = validateModDirectory(game.utf8(), "MyMod");
    MT_CHECK(notDir.has_value());
    MT_CHECK_STR_CONTAINS(notDir->detail, "is not a folder");

    fs::create_directories(game.root / "mods" / pathFromUtf8("Caf\xC3\xA9 Mod"));
    MT_CHECK(!validateModDirectory(game.utf8(), "Caf\xC3\xA9 Mod").has_value());
}

// PF-04: an explicit --config that is missing (or a folder) fails with the exact path and a fix.
static void pf04_explicit_config() {
    UnicodeDir d;
    const std::string missingPath = d.utf8("OpenLoader.toml");
    auto f = validateExplicitConfigPath(missingPath);
    MT_CHECK(f.has_value());
    MT_CHECK(f->kind == PreflightError::Config);
    MT_CHECK_EQ(f->exitCode, kExitUsage);
    MT_CHECK_STR_CONTAINS(f->detail, "does not exist");
    const std::string msg = formatPreflightError(*f);
    MT_CHECK_STR_CONTAINS(msg, ("Config: " + missingPath).c_str());
    MT_CHECK_STR_CONTAINS(msg, "omit --config");
    MT_CHECK_STR_CONTAINS(msg, "OpenLoader.toml.example (next to the launcher)");
    MT_CHECK_STR_CONTAINS(msg, "Exit code: 1");

    fs::create_directories(d.root / "cfgdir");
    auto dir = validateExplicitConfigPath(d.utf8("cfgdir"));
    MT_CHECK(dir.has_value());
    MT_CHECK_STR_CONTAINS(dir->detail, "folder");

    d.file("OpenLoader.toml", "# empty\n");
    MT_CHECK(!validateExplicitConfigPath(missingPath).has_value());
}

// PF-05: OpenLoader.toml is found next to the launcher first, then in the game folder; none means defaults.
static void pf05_discover_config() {
    UnicodeDir launcher;
    UnicodeDir game;
    MT_CHECK(!discoverConfigPath(launcher.utf8(), game.utf8()).has_value());
    MT_CHECK(!discoverConfigPath(launcher.utf8(), "").has_value());
    MT_CHECK(!discoverConfigPath("", "").has_value());

    game.file("OpenLoader.toml");
    auto fromGame = discoverConfigPath(launcher.utf8(), game.utf8());
    MT_CHECK(fromGame.has_value());
    MT_CHECK_EQ(fromGame.value_or(""), game.utf8("OpenLoader.toml"));
    MT_CHECK(!discoverConfigPath(launcher.utf8(), "").has_value());

    launcher.file("OpenLoader.toml");
    MT_CHECK_EQ(discoverConfigPath(launcher.utf8(), game.utf8()).value_or(""), launcher.utf8("OpenLoader.toml"));

    fs::remove(launcher.root / "OpenLoader.toml");
    fs::create_directories(launcher.root / "OpenLoader.toml");
    MT_CHECK_EQ(discoverConfigPath(launcher.utf8(), game.utf8()).value_or(""), game.utf8("OpenLoader.toml"));
}

// PF-06: an existing D2RLoader configuration in the game folder is detected (never written).
static void pf06_detect_d2rloader_config() {
    UnicodeDir game;
    MT_CHECK(!detectD2RLoaderConfig(game.utf8()).has_value());
    MT_CHECK(!detectD2RLoaderConfig("").has_value());
    const fs::path rel = fs::path("d2rloader") / "config" / "d2rloader.toml";
    game.file(rel, "[d2rloader]\n");
    MT_CHECK_EQ(detectD2RLoaderConfig(game.utf8()).value_or(""), game.utf8(rel));
}

// PF-07: relative path arguments resolve against the launch folder; absolute ones and non-paths are untouched.
static void pf07_resolve_cli_paths() {
    UnicodeDir base;
    const std::string absImage = base.utf8(fs::path("Game Folder") / "D2R.exe");
    const char* argv[] = {"launch", "--image", absImage.c_str(), "--game-dir", "Game Folder", "--manifest",
                          "manifests/x", "--config", "OpenLoader.toml", "--plugin-dir", "plugins", "--log",
                          "logs/run (1).log", "--data-policy", "policy.toml", "--mod", "MyMod",
                          "--profile", "p"};
    auto args = parseCli(19, argv);
    MT_CHECK(args.valid);
    resolveCliPaths(args, base.root);
    auto under = [&](const char* rel) { return pathToUtf8((base.root / rel).lexically_normal()); };
    MT_CHECK_EQ(args.imagePath, absImage);
    MT_CHECK_EQ(args.gameDir, under("Game Folder"));
    MT_CHECK_EQ(args.manifestPath, under("manifests/x"));
    MT_CHECK_EQ(args.configPath, under("OpenLoader.toml"));
    MT_CHECK_EQ(args.pluginDir, under("plugins"));
    MT_CHECK_EQ(args.logPath, under("logs/run (1).log"));
    MT_CHECK_EQ(args.dataPolicyPath, under("policy.toml"));
    MT_CHECK_EQ(args.modName, std::string("MyMod"));
    MT_CHECK_EQ(args.profileName, std::string("p"));
    MT_CHECK(pathFromUtf8(args.gameDir).is_absolute());

    const char* dots[] = {"launch", "--image", "./bin/../D2R.exe", "--game-dir", "."};
    auto dotted = parseCli(5, dots);
    resolveCliPaths(dotted, base.root);
    MT_CHECK_EQ(dotted.imagePath, under("D2R.exe"));
    MT_CHECK(dotted.gameDir.find("/.") == std::string::npos && dotted.gameDir.find("\\.") == std::string::npos);
    MT_CHECK(fs::equivalent(pathFromUtf8(dotted.gameDir), base.root));

    CliArgs empty;
    resolveCliPaths(empty, base.root);
    MT_CHECK(empty.configPath.empty());
    MT_CHECK(empty.logPath.empty());

    const char* withGameArgs[] = {"launch", "--image", "D2R.exe", "-txt", "--", "-w", "relative/arg"};
    auto forwarded = parseCli(7, withGameArgs);
    MT_CHECK(forwarded.valid);
    resolveCliPaths(forwarded, base.root);
    MT_CHECK_EQ(forwarded.imagePath, under("D2R.exe"));
    const std::vector<std::string> expectedGameArgs{"-w", "relative/arg", "-txt"};
    MT_CHECK_EQ(forwarded.gameArgs, expectedGameArgs);
}

// PF-08: every failure kind gives a headline, the exact path checked, the reason, a fix and the exit code.
static void pf08_failure_messages() {
    const std::string img = std::string("C:/Games/") + kUnicodeName + "/D2R.exe";

    auto missing = formatPreflightError({PreflightError::MissingImage, kExitUsage, img, "cannot open image file"});
    MT_CHECK_STR_CONTAINS(missing, "OpenLoader cannot use the game executable given with --image.");
    MT_CHECK_STR_CONTAINS(missing, ("Image: " + img).c_str());
    MT_CHECK_STR_CONTAINS(missing, "Reason: cannot open image file");
    MT_CHECK_STR_CONTAINS(missing, "Fix: Point --image at the retail D2R.exe");

    for (int code : {kExitHashMismatch, kExitBuildMismatch}) {
        auto m = formatPreflightError({PreflightError::ImageMismatch, code, img, "image hash mismatch"});
        MT_CHECK_STR_CONTAINS(m, "does not match this OpenLoader release");
        MT_CHECK_STR_CONTAINS(m, "Install the OpenLoader release made for your game version");
        MT_CHECK_STR_CONTAINS(m, ("Exit code: " + std::to_string(code)).c_str());
    }
    auto key = formatPreflightError({PreflightError::ImageMismatch, kExitKeyMismatch, img, "image key mismatch"});
    MT_CHECK_STR_CONTAINS(key, "[image] sha256");
    MT_CHECK_STR_CONTAINS(key, "--manifest <path>");
    MT_CHECK(key.find("ships with") == std::string::npos);
    MT_CHECK_STR_CONTAINS(key, "Exit code: 13");

    const std::string dir = std::string("D:/") + kUnicodeName;
    auto gd = formatPreflightError({PreflightError::GameData, kExitGameData, dir, "no .build.info at ..."});
    MT_CHECK_STR_CONTAINS(gd, ("Game folder: " + dir).c_str());
    MT_CHECK_STR_CONTAINS(gd, "Point --game-dir at your full retail game install");
    MT_CHECK_STR_CONTAINS(gd, ".build.info and Data/");
    MT_CHECK_STR_CONTAINS(gd, "Exit code: 14");
    MT_CHECK_STR_CONTAINS(formatPreflightError({PreflightError::GameData, kExitBuildMetadata, dir, "x"}),
                          "Scan and Repair");
    MT_CHECK_STR_CONTAINS(formatPreflightError({PreflightError::GameData, kExitDataBuildRefused, dir, "x"}),
                          "--data-policy");

    auto man = formatPreflightError({PreflightError::Manifest, kExitManifestParse, dir + "/manifest", "no manifest"});
    MT_CHECK_STR_CONTAINS(man, "OpenLoader cannot read its manifest.");
    MT_CHECK_STR_CONTAINS(man, ("Manifest: " + dir + "/manifest").c_str());
    MT_CHECK_STR_CONTAINS(man, "The release does not include a build manifest.");
    MT_CHECK_STR_CONTAINS(man, "next to D2R.exe");
    MT_CHECK_STR_CONTAINS(man, "--manifest <path>");
    MT_CHECK(man.find("Re-extract") == std::string::npos);
    MT_CHECK_STR_CONTAINS(man, "Exit code: 12");

    auto core = formatPreflightError({PreflightError::CoreLoad, kExitCoreLoad, dir + "/OpenLoaderCore.dll",
                                      "failed to load OpenLoaderCore.dll"});
    MT_CHECK_STR_CONTAINS(core, ("Looked in: " + dir + "/OpenLoaderCore.dll").c_str());
    MT_CHECK_STR_CONTAINS(core, "Re-extract the whole OpenLoader release");
    MT_CHECK_STR_CONTAINS(core, "Exit code: 30");
}

void run_preflight_tests() {
    std::printf("Preflight Tests:\n");
    MT_RUN(pf01_utf8_path_round_trip);
    MT_RUN(pf02_mod_name_validation);
    MT_RUN(pf03_mod_directory);
    MT_RUN(pf04_explicit_config);
    MT_RUN(pf05_discover_config);
    MT_RUN(pf06_detect_d2rloader_config);
    MT_RUN(pf07_resolve_cli_paths);
    MT_RUN(pf08_failure_messages);
}
