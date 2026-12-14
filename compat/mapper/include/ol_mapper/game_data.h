/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_GAME_DATA_H
#define OL_MAPPER_GAME_DATA_H

// Game-data preflight: checks the CASC install the mapped image will read, before anything is mapped.
//
// The image's code and the install's data come from separate builds whenever the owner runs an older image
// against the current retail install. That pairing works as long as the data formats did not change, but two
// things must hold for any pairing: `.build.info` and `Data/` must describe the same build (CASC opens the build
// configuration named by `.build.info`), and the data build must not be one the owner has marked unusable for
// this image. See docs/user/guide/retail-data.md.

#include "ol_mapper/log.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ol::mapper {

// One row of `.build.info` (a pipe-separated table whose header cells read `Name!TYPE:size`).
struct BuildInfoRow {
    std::map<std::string, std::string> cells;  // keyed by column name without the `!TYPE:size` suffix
    std::string get(const std::string& column) const;
};

struct BuildInfo {
    bool        ok{false};
    std::string error;
    std::vector<BuildInfoRow> rows;
    int         activeRow{-1};  // first row with Active = 1; the only row when the table has one row
};

BuildInfo parseBuildInfo(std::string_view text);

// The build number of a version string: its last dot-separated component, which must be all digits.
// "1.2.345" -> 345. Returns false for an empty or malformed version.
bool buildNumberFromVersion(std::string_view version, uint32_t& out);

// Reads `key = value` from a CASC build configuration file. Returns an empty string when the key is absent.
std::string buildConfigValue(std::string_view configText, std::string_view key);

enum class DataPairing {
    NotChecked,    // no policy, or the policy names no image build
    Native,        // data build == image build
    Compatible,    // the policy lists the data build as compatible with this image
    Untested,      // the policy does not list the data build
    Incompatible,  // the policy lists the data build as incompatible with this image
};

const char* dataPairingName(DataPairing p);

struct DataPolicyEntry {
    bool        compatible{false};
    std::string note;
};

// Owner-supplied data-build policy (TOML). Real build numbers live only in the owner's file, never in this repo.
//   schema = 1
//   image_build = <build the image's code was built from>
//   untested = "warn" | "refuse"   (optional, default "warn": what to do with a data build not listed below)
//   [[data]]
//   build = <data build>
//   status = "compatible" | "incompatible"
//   note = "how this was checked"
struct DataPolicy {
    bool        loaded{false};
    uint32_t    imageBuild{0};
    bool        refuseUntested{false};
    std::map<uint32_t, DataPolicyEntry> data;
};

DataPolicy parseDataPolicy(const std::string& path, std::string& errOut);
DataPolicy parseDataPolicyText(std::string_view text, std::string& errOut);

struct GameDataOptions {
    const DataPolicy* policy{nullptr};
    bool strict{false};  // refuse an untested pairing instead of warning
};

struct GameDataReport {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;            // set when !ok
    std::vector<std::string> warnings;
    std::string version;               // `.build.info` Version of the active row
    uint32_t    dataBuild{0};
    std::string buildKey;
    std::string configBuildName;       // build-name from the active build configuration
    DataPairing pairing{DataPairing::NotChecked};
    uint32_t    imageBuild{0};         // from the policy, 0 without one
    std::string policyNote;
};

// gameDir is the install root that holds `.build.info` and `Data/`.
GameDataReport checkGameData(const std::string& gameDir, const GameDataOptions& opts);

// One `OL-GAME-DATA key=value ...` summary line for logs.
std::string describeGameData(const GameDataReport& r);

// The launcher step: loads the policy (if a path is given), checks gameDir, logs the summary line plus any
// warning or refusal, and returns kExitOk or the refusal's exit code. outReport, when set, receives the report.
int runGameDataPreflight(const std::string& gameDir, const std::string& policyPath, bool strict, Logger& log,
                         GameDataReport* outReport = nullptr);

} // namespace ol::mapper

#endif
