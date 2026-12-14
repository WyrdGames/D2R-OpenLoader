/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Game-data preflight tests (GD-*). Every install here is a synthetic directory tree with made-up build
// numbers and keys; no game data is read.
#include "test_harness.h"
#include "ol_mapper/cli.h"
#include "ol_mapper/game_data.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/utf8_path.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ol::mapper;
namespace fs = std::filesystem;

namespace {

const char* kHeader =
    "Branch!STRING:0|Active!DEC:1|Build Key!HEX:16|CDN Key!HEX:16|Version!STRING:0|Product!STRING:0\n";
const char* kKeyA = "0123456789abcdef0123456789abcdef";
const char* kKeyB = "fedcba9876543210fedcba9876543210";

std::string row(const char* active, const char* key, const char* version) {
    return std::string("eu|") + active + "|" + key + "|00000000000000000000000000000000|" + version + "|demo\n";
}

void writeText(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << text;
}

// A fake install: .build.info naming `key` at `version`, and Data/ holding a build configuration for
// `cfgKey` whose build-name is `cfgName` (an empty cfgName omits the line).
struct FakeInstall {
    fs::path root;

    explicit FakeInstall(const char* tag) {
        static std::atomic<int> n{0};
        root = fs::temp_directory_path() / pathFromUtf8("ol_gd_" + std::string(tag) + "_" + std::to_string(++n));
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~FakeInstall() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    FakeInstall& buildInfo(const std::string& text) {
        writeText(root / ".build.info", text);
        return *this;
    }
    FakeInstall& storage(const char* dataName = "Data") {
        fs::create_directories(root / dataName / "data");
        fs::create_directories(root / dataName / "indices");
        fs::create_directories(root / dataName / "config");
        return *this;
    }
    FakeInstall& config(const std::string& key, const std::string& buildName, const char* dataName = "Data") {
        std::string text = "# Build Configuration\n\nroot = 00\n";
        if (!buildName.empty()) text += "build-name = " + buildName + "\n";
        writeText(root / dataName / "config" / key.substr(0, 2) / key.substr(2, 2) / key, text);
        return *this;
    }
    // The usual healthy install: one active row, matching config.
    FakeInstall& healthy(const char* version, const char* buildName) {
        buildInfo(std::string(kHeader) + row("1", kKeyA, version));
        storage();
        config(kKeyA, buildName);
        return *this;
    }
    std::string dir() const { return pathToUtf8(root); }
};

DataPolicy policy(const char* text) {
    std::string err;
    auto p = parseDataPolicyText(text, err);
    MT_CHECK(err.empty());
    MT_CHECK(p.loaded);
    return p;
}

const char* kPolicy =
    "schema = 1\n"
    "image_build = 1000\n"
    "[[data]]\n"
    "build = 1100\n"
    "status = \"compatible\"\n"
    "note = \"tables and formats compared\"\n"
    "[[data]]\n"
    "build = 1200\n"
    "status = \"incompatible\"\n"
    "note = \"table layout changed\"\n";

} // namespace

// GD-01: .build.info rows are keyed by column name, and the Active row wins.
static void gd01_build_info_active_row() {
    auto bi = parseBuildInfo(std::string(kHeader) + row("0", kKeyB, "1.0.900") + row("1", kKeyA, "1.1.1000"));
    MT_CHECK(bi.ok);
    MT_CHECK_EQ(bi.rows.size(), static_cast<size_t>(2));
    MT_CHECK_EQ(bi.activeRow, 1);
    MT_CHECK_EQ(bi.rows[1].get("Build Key"), std::string(kKeyA));
    MT_CHECK_EQ(bi.rows[1].get("Version"), std::string("1.1.1000"));
    MT_CHECK_EQ(bi.rows[1].get("No Such Column"), std::string());
}

// GD-02: CRLF, a UTF-8 BOM and a single row without Active = 1 still parse.
static void gd02_build_info_crlf_bom_single_row() {
    std::string text = "\xEF\xBB\xBF" + std::string(kHeader) + row("0", kKeyA, "1.1.1000");
    std::string crlf;
    for (char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    auto bi = parseBuildInfo(crlf);
    MT_CHECK(bi.ok);
    MT_CHECK_EQ(bi.activeRow, 0);
    MT_CHECK_EQ(bi.rows[0].get("Branch"), std::string("eu"));
    MT_CHECK_EQ(bi.rows[0].get("Product"), std::string("demo"));
}

// GD-03: malformed tables are rejected with a reason.
static void gd03_build_info_malformed() {
    MT_CHECK(!parseBuildInfo("").ok);
    MT_CHECK(!parseBuildInfo(kHeader).ok);
    auto bad = parseBuildInfo(std::string(kHeader) + "eu|1|short\n");
    MT_CHECK(!bad.ok);
    MT_CHECK_STR_CONTAINS(bad.error, "cells");
    auto none = parseBuildInfo(std::string(kHeader) + row("0", kKeyA, "1.0.1") + row("0", kKeyB, "1.0.2"));
    MT_CHECK(!none.ok);
    MT_CHECK_STR_CONTAINS(none.error, "Active");
}

// GD-04: build numbers come from the last version component only.
static void gd04_build_number_from_version() {
    uint32_t b = 0;
    MT_CHECK(buildNumberFromVersion("1.2.345", b));
    MT_CHECK_EQ(b, 345u);
    MT_CHECK(buildNumberFromVersion(" 777 ", b));
    MT_CHECK_EQ(b, 777u);
    MT_CHECK(!buildNumberFromVersion("", b));
    MT_CHECK(!buildNumberFromVersion("1.2.", b));
    MT_CHECK(!buildNumberFromVersion("1.2.3a", b));
    MT_CHECK(!buildNumberFromVersion("1.2.1234567890", b));
}

// GD-05: build configuration values are read by key.
static void gd05_build_config_value() {
    const char* cfg = "# Build Configuration\n\nroot = aa\nbuild-name = 1000\r\nbuild-uid = demo\n";
    MT_CHECK_EQ(buildConfigValue(cfg, "build-name"), std::string("1000"));
    MT_CHECK_EQ(buildConfigValue(cfg, "build-uid"), std::string("demo"));
    MT_CHECK_EQ(buildConfigValue(cfg, "build"), std::string());
}

// GD-06: a valid policy loads; every malformed shape fails closed.
static void gd06_policy_parse() {
    auto p = policy(kPolicy);
    MT_CHECK_EQ(p.imageBuild, 1000u);
    MT_CHECK_EQ(p.data.size(), static_cast<size_t>(2));
    MT_CHECK(p.data.at(1100).compatible);
    MT_CHECK(!p.data.at(1200).compatible);
    MT_CHECK_EQ(p.data.at(1100).note, std::string("tables and formats compared"));
    MT_CHECK(!p.refuseUntested);
    MT_CHECK(policy("image_build = 1000\nuntested = \"refuse\"\n").refuseUntested);
    MT_CHECK(!policy("image_build = 1000\nuntested = \"warn\"\n").refuseUntested);

    const char* bad[] = {
        "image_build = 0\n",
        "schema = 2\nimage_build = 1000\n",
        "image_build = 1000\nextra = 1\n",
        "image_build = 1000\n[[data]]\nbuild = 1100\nstatus = \"maybe\"\n",
        "image_build = 1000\n[[data]]\nbuild = 1100\nstatus = \"compatible\"\nwhy = \"x\"\n",
        "image_build = 1000\n[[data]]\nstatus = \"compatible\"\n",
        "image_build = 1000\n[[data]]\nbuild = 1100\nstatus = \"compatible\"\n"
        "[[data]]\nbuild = 1100\nstatus = \"incompatible\"\n",
        "image_build = 1000\ndata = 5\n",
        "this is not toml = = =\n",
        "image_build = 1000\nuntested = \"maybe\"\n",
        "image_build = 1000\nuntested = 1\n",
    };
    for (const char* text : bad) {
        std::string err;
        auto q = parseDataPolicyText(text, err);
        MT_CHECK(!q.loaded);
        MT_CHECK(!err.empty());
    }
}

// GD-07: a healthy install with no policy passes, unpaired.
static void gd07_install_ok_without_policy() {
    FakeInstall inst("ok");
    inst.healthy("1.1.1100", "1100");
    auto r = checkGameData(inst.dir(), {});
    MT_CHECK(r.ok);
    MT_CHECK_EQ(r.dataBuild, 1100u);
    MT_CHECK_EQ(r.buildKey, std::string(kKeyA));
    MT_CHECK_EQ(r.configBuildName, std::string("1100"));
    MT_CHECK(r.pairing == DataPairing::NotChecked);
    MT_CHECK(r.warnings.empty());
    MT_CHECK_STR_CONTAINS(describeGameData(r), "OL-GAME-DATA status=ok version=1.1.1100 data_build=1100");
    MT_CHECK_STR_CONTAINS(describeGameData(r), "pairing=not-checked image_build=none");
}

// GD-08: a game dir without .build.info, or without CASC storage, is refused with exit 14.
static void gd08_missing_install_parts() {
    FakeInstall empty("empty");
    auto r = checkGameData(empty.dir(), {});
    MT_CHECK(!r.ok);
    MT_CHECK_EQ(r.exitCode, kExitGameData);
    MT_CHECK_STR_CONTAINS(r.diagnostic, ".build.info");

    auto r2 = checkGameData((empty.root / "nope").string(), {});
    MT_CHECK_EQ(r2.exitCode, kExitGameData);

    FakeInstall nostore("nostore");
    nostore.buildInfo(std::string(kHeader) + row("1", kKeyA, "1.1.1100"));
    auto r3 = checkGameData(nostore.dir(), {});
    MT_CHECK_EQ(r3.exitCode, kExitGameData);
    MT_CHECK_STR_CONTAINS(r3.diagnostic, "no CASC storage");

    FakeInstall badkey("badkey");
    badkey.buildInfo(std::string(kHeader) + row("1", "abc", "1.1.1100")).storage();
    MT_CHECK_EQ(checkGameData(badkey.dir(), {}).exitCode, kExitGameData);

    FakeInstall badver("badver");
    badver.buildInfo(std::string(kHeader) + row("1", kKeyA, "latest")).storage().config(kKeyA, "1100");
    MT_CHECK_EQ(checkGameData(badver.dir(), {}).exitCode, kExitGameData);
}

// GD-09: .build.info copied from another install names a build configuration Data/ does not have (exit 15).
static void gd09_build_info_from_other_build() {
    FakeInstall inst("mixed");
    inst.buildInfo(std::string(kHeader) + row("1", kKeyB, "1.0.1000")).storage().config(kKeyA, "1100");
    auto r = checkGameData(inst.dir(), {});
    MT_CHECK(!r.ok);
    MT_CHECK_EQ(r.exitCode, kExitBuildMetadata);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "different builds");
}

// GD-10: a build configuration whose build-name disagrees with .build.info Version is refused (exit 15);
// one with no build-name passes with a warning.
static void gd10_build_name_cross_check() {
    FakeInstall inst("name");
    inst.buildInfo(std::string(kHeader) + row("1", kKeyA, "1.1.1100")).storage().config(kKeyA, "1000");
    auto r = checkGameData(inst.dir(), {});
    MT_CHECK_EQ(r.exitCode, kExitBuildMetadata);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "build-name");

    FakeInstall noname("noname");
    noname.buildInfo(std::string(kHeader) + row("1", kKeyA, "1.1.1100")).storage().config(kKeyA, "");
    auto r2 = checkGameData(noname.dir(), {});
    MT_CHECK(r2.ok);
    MT_CHECK_EQ(r2.warnings.size(), static_cast<size_t>(1));
}

// GD-11: a lower-case data directory is found too (a case-sensitive view of a Windows install).
static void gd11_lowercase_data_dir() {
    FakeInstall inst("lower");
    inst.buildInfo(std::string(kHeader) + row("1", kKeyA, "1.1.1100")).storage("data").config(kKeyA, "1100", "data");
    MT_CHECK(checkGameData(inst.dir(), {}).ok);
}

// GD-12: the policy classifies the data build against the image build.
static void gd12_policy_pairings() {
    auto pol = policy(kPolicy);
    GameDataOptions opts;
    opts.policy = &pol;

    FakeInstall native("native");
    native.healthy("1.0.1000", "1000");
    auto rn = checkGameData(native.dir(), opts);
    MT_CHECK(rn.ok);
    MT_CHECK(rn.pairing == DataPairing::Native);
    MT_CHECK_STR_CONTAINS(describeGameData(rn), "pairing=native image_build=1000");

    FakeInstall compat("compat");
    compat.healthy("1.1.1100", "1100");
    auto rc = checkGameData(compat.dir(), opts);
    MT_CHECK(rc.ok);
    MT_CHECK(rc.pairing == DataPairing::Compatible);
    MT_CHECK_EQ(rc.policyNote, std::string("tables and formats compared"));
    MT_CHECK(rc.warnings.empty());

    FakeInstall bad("incompat");
    bad.healthy("1.2.1200", "1200");
    auto ri = checkGameData(bad.dir(), opts);
    MT_CHECK(!ri.ok);
    MT_CHECK_EQ(ri.exitCode, kExitDataBuildRefused);
    MT_CHECK(ri.pairing == DataPairing::Incompatible);
    MT_CHECK_STR_CONTAINS(ri.diagnostic, "table layout changed");
    MT_CHECK_STR_CONTAINS(describeGameData(ri), "status=refused");

    FakeInstall unknown("untested");
    unknown.healthy("1.3.1300", "1300");
    auto ru = checkGameData(unknown.dir(), opts);
    MT_CHECK(ru.ok);
    MT_CHECK(ru.pairing == DataPairing::Untested);
    MT_CHECK_EQ(ru.warnings.size(), static_cast<size_t>(1));
    MT_CHECK_STR_CONTAINS(ru.warnings[0], "tools/datacompat");

    opts.strict = true;
    auto rs = checkGameData(unknown.dir(), opts);
    MT_CHECK(!rs.ok);
    MT_CHECK_EQ(rs.exitCode, kExitDataBuildRefused);
    MT_CHECK_STR_CONTAINS(rs.diagnostic, "--strict-data-build");
    // strict never refuses a listed-compatible or native pairing
    MT_CHECK(checkGameData(compat.dir(), opts).ok);
    MT_CHECK(checkGameData(native.dir(), opts).ok);

    // untested = "refuse" in the policy fails closed without the flag, and still honours listed builds
    auto refusing = policy("image_build = 1000\nuntested = \"refuse\"\n"
                           "[[data]]\nbuild = 1100\nstatus = \"compatible\"\n");
    GameDataOptions polOpts;
    polOpts.policy = &refusing;
    auto rr = checkGameData(unknown.dir(), polOpts);
    MT_CHECK(!rr.ok);
    MT_CHECK_EQ(rr.exitCode, kExitDataBuildRefused);
    MT_CHECK_STR_CONTAINS(rr.diagnostic, "untested = \"refuse\"");
    MT_CHECK(checkGameData(compat.dir(), polOpts).ok);
    MT_CHECK(checkGameData(native.dir(), polOpts).ok);
}

// GD-13: the launcher step logs one OL-GAME-DATA line and maps every outcome to its exit code.
static void gd13_preflight_logs_and_exit_codes() {
    FakeInstall inst("preflight");
    inst.healthy("1.3.1300", "1300");
    fs::path polPath = inst.root / "policy.toml";
    writeText(polPath, kPolicy);
    fs::path logPath = inst.root / "preflight.log";

    auto run = [&](const std::string& pol, bool strict) {
        FILE* f = std::fopen(logPath.string().c_str(), "w");
        Logger log(f);
        int rc = runGameDataPreflight(inst.dir(), pol, strict, log);
        std::fclose(f);
        std::ifstream in(logPath);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return std::make_pair(rc, text);
    };

    auto [rc1, log1] = run(polPath.string(), false);
    MT_CHECK_EQ(rc1, kExitOk);
    MT_CHECK_STR_CONTAINS(log1, "OL-GAME-DATA status=ok version=1.3.1300 data_build=1300 config_build=1300 "
                                "pairing=untested image_build=1000");
    MT_CHECK_STR_CONTAINS(log1, "is not in the data policy");

    auto [rc2, log2] = run(polPath.string(), true);
    MT_CHECK_EQ(rc2, kExitDataBuildRefused);
    MT_CHECK_STR_CONTAINS(log2, "status=refused");

    auto [rc3, log3] = run((inst.root / "missing.toml").string(), false);
    MT_CHECK_EQ(rc3, kExitDataBuildRefused);
    MT_CHECK_STR_CONTAINS(log3, "reason=policy");

    auto [rc4, log4] = run(std::string(), false);
    MT_CHECK_EQ(rc4, kExitOk);
    MT_CHECK_STR_CONTAINS(log4, "pairing=not-checked");
}

// GD-14: the CLI carries the game-data flags, and the policy flags need --game-dir.
static void gd14_cli_flags() {
    const char* ok[] = {"launch", "--image", "g.exe", "--game-dir", "C:/Games/X", "--data-policy", "p.toml",
                        "--strict-data-build"};
    auto a = parseCli(8, ok);
    MT_CHECK(a.valid);
    MT_CHECK_EQ(a.gameDir, std::string("C:/Games/X"));
    MT_CHECK_EQ(a.dataPolicyPath, std::string("p.toml"));
    MT_CHECK(a.strictDataBuild);

    const char* noDir[] = {"launch", "--image", "g.exe", "--data-policy", "p.toml"};
    auto b = parseCli(5, noDir);
    MT_CHECK(!b.valid);
    MT_CHECK_STR_CONTAINS(b.errorMsg, "--game-dir");

    const char* strictOnly[] = {"launch", "--image", "g.exe", "--strict-data-build"};
    MT_CHECK(!parseCli(4, strictOnly).valid);

    const char* missing[] = {"launch", "--image", "g.exe", "--game-dir"};
    MT_CHECK(!parseCli(4, missing).valid);
}

// GD-15: an install path with spaces, parentheses and non-ASCII characters is checked end to end, and every
// refusal names the exact UTF-8 path it looked at.
static void gd15_unicode_install_path() {
    const char* tag = "Diablo II Resurrected (\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88) caf\xC3\xA9";
    FakeInstall inst(tag);
    MT_CHECK(inst.dir().find(tag) != std::string::npos);

    auto noBi = checkGameData(inst.dir(), {});
    MT_CHECK_EQ(noBi.exitCode, kExitGameData);
    MT_CHECK_STR_CONTAINS(noBi.diagnostic, pathToUtf8(inst.root / ".build.info").c_str());

    inst.buildInfo(std::string(kHeader) + row("1", kKeyA, "1.1.1100"));
    auto noData = checkGameData(inst.dir(), {});
    MT_CHECK_EQ(noData.exitCode, kExitGameData);
    MT_CHECK_STR_CONTAINS(noData.diagnostic, "no CASC storage");
    MT_CHECK_STR_CONTAINS(noData.diagnostic, tag);

    inst.storage().config(kKeyA, "1100");
    auto ok = checkGameData(inst.dir(), {});
    MT_CHECK(ok.ok);
    MT_CHECK_EQ(ok.dataBuild, 1100u);

    fs::path polPath = inst.root / "data policy (1).toml";
    writeText(polPath, kPolicy);
    std::string err;
    auto pol = parseDataPolicy(pathToUtf8(polPath), err);
    MT_CHECK(err.empty());
    MT_CHECK(pol.loaded);
    MT_CHECK(!parseDataPolicy(pathToUtf8(inst.root / "missing.toml"), err).loaded);
    MT_CHECK_STR_CONTAINS(err, tag);
}

void run_game_data_tests() {
    std::printf("Game Data Tests:\n");
    MT_RUN(gd01_build_info_active_row);
    MT_RUN(gd02_build_info_crlf_bom_single_row);
    MT_RUN(gd03_build_info_malformed);
    MT_RUN(gd04_build_number_from_version);
    MT_RUN(gd05_build_config_value);
    MT_RUN(gd06_policy_parse);
    MT_RUN(gd07_install_ok_without_policy);
    MT_RUN(gd08_missing_install_parts);
    MT_RUN(gd09_build_info_from_other_build);
    MT_RUN(gd10_build_name_cross_check);
    MT_RUN(gd11_lowercase_data_dir);
    MT_RUN(gd12_policy_pairings);
    MT_RUN(gd13_preflight_logs_and_exit_codes);
    MT_RUN(gd14_cli_flags);
    MT_RUN(gd15_unicode_install_path);
}
