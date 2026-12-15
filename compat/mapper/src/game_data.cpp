/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/game_data.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/utf8_path.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#ifdef __has_include
#  if __has_include(<toml++/toml.hpp>)
#    include <toml++/toml.hpp>
#    define OL_GD_HAS_TOML 1
#  elif __has_include(<toml.hpp>)
#    include <toml.hpp>
#    define OL_GD_HAS_TOML 1
#  else
#    define OL_GD_HAS_TOML 0
#  endif
#else
#  include <toml++/toml.hpp>
#  define OL_GD_HAS_TOML 1
#endif

namespace ol::mapper {

namespace fs = std::filesystem;

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    size_t start = 0;
    for (;;) {
        size_t pos = s.find(sep, start);
        if (pos == std::string_view::npos) {
            out.push_back(s.substr(start));
            return out;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
}

bool isHex32(std::string_view s) {
    if (s.size() != 32) return false;
    for (char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool readFile(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// The install keeps CASC under `Data/`. Windows does not care about case; a Linux view of a Wine prefix does.
fs::path dataDir(const fs::path& gameDir) {
    std::error_code ec;
    for (const char* name : {"Data", "data"}) {
        fs::path p = gameDir / name;
        if (fs::is_directory(p, ec)) return p;
    }
    return gameDir / "Data";
}

} // namespace

std::string BuildInfoRow::get(const std::string& column) const {
    auto it = cells.find(column);
    return it == cells.end() ? std::string() : it->second;
}

BuildInfo parseBuildInfo(std::string_view text) {
    BuildInfo bi;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);

    std::vector<std::string> header;
    for (std::string_view line : split(text, '\n')) {
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        auto cells = split(line, '|');
        if (header.empty()) {
            for (auto c : cells) {
                auto bang = c.find('!');
                header.emplace_back(trim(bang == std::string_view::npos ? c : c.substr(0, bang)));
            }
            continue;
        }
        if (cells.size() != header.size()) {
            bi.error = ".build.info row " + std::to_string(bi.rows.size() + 1) + " has " +
                       std::to_string(cells.size()) + " cells, header has " + std::to_string(header.size());
            return bi;
        }
        BuildInfoRow row;
        for (size_t i = 0; i < cells.size(); ++i) row.cells[header[i]] = std::string(trim(cells[i]));
        bi.rows.push_back(std::move(row));
    }

    if (header.empty()) {
        bi.error = ".build.info is empty";
        return bi;
    }
    if (bi.rows.empty()) {
        bi.error = ".build.info has a header but no rows";
        return bi;
    }
    for (size_t i = 0; i < bi.rows.size(); ++i) {
        if (bi.rows[i].get("Active") == "1") {
            bi.activeRow = static_cast<int>(i);
            break;
        }
    }
    if (bi.activeRow < 0 && bi.rows.size() == 1) bi.activeRow = 0;
    if (bi.activeRow < 0) {
        bi.error = ".build.info has several rows and none is Active";
        return bi;
    }
    bi.ok = true;
    return bi;
}

bool buildNumberFromVersion(std::string_view version, uint32_t& out) {
    version = trim(version);
    if (version.empty()) return false;
    auto dot = version.rfind('.');
    std::string_view last = dot == std::string_view::npos ? version : version.substr(dot + 1);
    if (last.empty() || last.size() > 9) return false;
    uint32_t v = 0;
    for (char c : last) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<uint32_t>(c - '0');
    }
    out = v;
    return true;
}

std::string buildConfigValue(std::string_view configText, std::string_view key) {
    for (std::string_view line : split(configText, '\n')) {
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        if (trim(line.substr(0, eq)) == key) return std::string(trim(line.substr(eq + 1)));
    }
    return {};
}

const char* dataPairingName(DataPairing p) {
    switch (p) {
    case DataPairing::NotChecked:   return "not-checked";
    case DataPairing::Native:       return "native";
    case DataPairing::Compatible:   return "compatible";
    case DataPairing::Untested:     return "untested";
    case DataPairing::Incompatible: return "incompatible";
    }
    return "?";
}

#if OL_GD_HAS_TOML

static DataPolicy policyFromTable(const toml::table& tbl, std::string& errOut) {
    DataPolicy pol;
    static const std::set<std::string> topKeys{"schema", "image_build", "untested", "data"};
    for (const auto& [k, v] : tbl) {
        (void)v;
        if (!topKeys.count(std::string(k.str()))) {
            errOut = "data policy: unknown key '" + std::string(k.str()) + "'";
            return {};
        }
    }
    if (auto schema = tbl["schema"]; schema) {
        auto s = schema.value<int64_t>();
        if (!s || *s != 1) {
            errOut = "data policy: schema must be 1";
            return {};
        }
    }
    auto ib = tbl["image_build"].value<int64_t>();
    if (!ib || *ib <= 0 || *ib > 0xFFFFFFFFLL) {
        errOut = "data policy: image_build must be a positive integer";
        return {};
    }
    pol.imageBuild = static_cast<uint32_t>(*ib);
    if (auto node = tbl["untested"]; node) {
        auto u = node.value<std::string>();
        if (!u || (*u != "warn" && *u != "refuse")) {
            errOut = "data policy: untested must be \"warn\" or \"refuse\"";
            return {};
        }
        pol.refuseUntested = *u == "refuse";
    }

    if (auto node = tbl["data"]; node) {
        auto* arr = node.as_array();
        if (!arr) {
            errOut = "data policy: data must be an array of tables ([[data]])";
            return {};
        }
        static const std::set<std::string> entryKeys{"build", "status", "note"};
        size_t idx = 0;
        for (const auto& item : *arr) {
            ++idx;
            const auto* e = item.as_table();
            if (!e) {
                errOut = "data policy: data entry " + std::to_string(idx) + " is not a table";
                return {};
            }
            for (const auto& [k, v] : *e) {
                (void)v;
                if (!entryKeys.count(std::string(k.str()))) {
                    errOut = "data policy: data entry " + std::to_string(idx) + " has unknown key '" +
                             std::string(k.str()) + "'";
                    return {};
                }
            }
            auto b = (*e)["build"].value<int64_t>();
            if (!b || *b <= 0 || *b > 0xFFFFFFFFLL) {
                errOut = "data policy: data entry " + std::to_string(idx) + " needs a positive build";
                return {};
            }
            auto st = (*e)["status"].value<std::string>();
            if (!st || (*st != "compatible" && *st != "incompatible")) {
                errOut = "data policy: data entry " + std::to_string(idx) +
                         " status must be \"compatible\" or \"incompatible\"";
                return {};
            }
            auto build = static_cast<uint32_t>(*b);
            if (pol.data.count(build)) {
                errOut = "data policy: build " + std::to_string(build) + " is listed twice";
                return {};
            }
            DataPolicyEntry entry;
            entry.compatible = *st == "compatible";
            entry.note = (*e)["note"].value_or(std::string());
            pol.data.emplace(build, std::move(entry));
        }
    }
    pol.loaded = true;
    return pol;
}

DataPolicy parseDataPolicyText(std::string_view text, std::string& errOut) {
    try {
        auto tbl = toml::parse(text);
        return policyFromTable(tbl, errOut);
    } catch (const toml::parse_error& e) {
        errOut = std::string("data policy: ") + std::string(e.description());
        return {};
    }
}

DataPolicy parseDataPolicy(const std::string& path, std::string& errOut) {
    std::string text;
    if (!readFile(pathFromUtf8(path), text)) {
        errOut = "data policy: cannot read " + path;
        return {};
    }
    return parseDataPolicyText(text, errOut);
}

#else

DataPolicy parseDataPolicyText(std::string_view, std::string& errOut) {
    errOut = "data policy: TOML parser not available";
    return {};
}

DataPolicy parseDataPolicy(const std::string&, std::string& errOut) {
    errOut = "data policy: TOML parser not available";
    return {};
}

#endif

GameDataReport checkGameData(const std::string& gameDirIn, const GameDataOptions& opts) {
    GameDataReport r;
    auto fail = [&r](int code, std::string msg) {
        r.ok = false;
        r.exitCode = code;
        r.diagnostic = std::move(msg);
        return r;
    };

    std::error_code ec;
    const fs::path gameDir = pathFromUtf8(gameDirIn);
    if (gameDirIn.empty() || !fs::is_directory(gameDir, ec))
        return fail(kExitGameData, "game dir is not a directory: " + gameDirIn);

    const fs::path biPath = gameDir / ".build.info";
    std::string biText;
    if (!readFile(biPath, biText))
        return fail(kExitGameData, "no .build.info at " + pathToUtf8(biPath) +
                                       " (--game-dir must be the install root that holds .build.info and Data/)");

    auto bi = parseBuildInfo(biText);
    if (!bi.ok) return fail(kExitGameData, bi.error);
    const auto& row = bi.rows[static_cast<size_t>(bi.activeRow)];

    r.version = row.get("Version");
    if (!buildNumberFromVersion(r.version, r.dataBuild))
        return fail(kExitGameData, ".build.info Version '" + r.version + "' has no build number");

    std::string key = row.get("Build Key");
    if (!isHex32(key)) return fail(kExitGameData, ".build.info Build Key is not 32 hex digits");
    r.buildKey = lower(key);

    fs::path data = dataDir(gameDir);
    for (const char* sub : {"data", "indices", "config"}) {
        if (!fs::is_directory(data / sub, ec))
            return fail(kExitGameData, "no CASC storage: " + pathToUtf8(data / sub) + " is missing");
    }

    fs::path cfg = data / "config" / r.buildKey.substr(0, 2) / r.buildKey.substr(2, 2) / r.buildKey;
    std::string cfgText;
    if (!readFile(cfg, cfgText))
        return fail(kExitBuildMetadata,
                    "build configuration " + r.buildKey + " named by .build.info (Version " + r.version +
                        ") is not in Data/config: .build.info and Data/ come from different builds. "
                        "Use the install's own .build.info; never copy one from another install");

    r.configBuildName = buildConfigValue(cfgText, "build-name");
    if (r.configBuildName.empty()) {
        r.warnings.push_back("build configuration has no build-name; .build.info Version not cross-checked");
    } else {
        uint32_t cfgBuild = 0;
        if (!buildNumberFromVersion(r.configBuildName, cfgBuild) || cfgBuild != r.dataBuild)
            return fail(kExitBuildMetadata, "build configuration build-name '" + r.configBuildName +
                                                "' does not match .build.info Version " + r.version);
    }

    const DataPolicy* pol = opts.policy;
    if (!pol || !pol->loaded) {
        r.pairing = DataPairing::NotChecked;
        r.ok = true;
        return r;
    }

    r.imageBuild = pol->imageBuild;
    if (r.dataBuild == pol->imageBuild) {
        r.pairing = DataPairing::Native;
    } else if (auto it = pol->data.find(r.dataBuild); it != pol->data.end()) {
        r.policyNote = it->second.note;
        r.pairing = it->second.compatible ? DataPairing::Compatible : DataPairing::Incompatible;
    } else {
        r.pairing = DataPairing::Untested;
    }

    std::string pair = "data build " + std::to_string(r.dataBuild) + " with image build " +
                       std::to_string(pol->imageBuild);
    if (r.pairing == DataPairing::Incompatible) {
        return fail(kExitDataBuildRefused,
                    pair + " is marked incompatible by the data policy" +
                        (r.policyNote.empty() ? std::string() : " (" + r.policyNote + ")"));
    }
    if (r.pairing == DataPairing::Untested) {
        std::string msg = pair + " is not in the data policy; check its data with tools/datacompat verify "
                                 "before relying on it";
        if (opts.strict) return fail(kExitDataBuildRefused, msg + " (--strict-data-build)");
        if (pol->refuseUntested) return fail(kExitDataBuildRefused, msg + " (policy untested = \"refuse\")");
        r.warnings.push_back(msg);
    }
    r.ok = true;
    return r;
}

std::string describeGameData(const GameDataReport& r) {
    std::string s = "OL-GAME-DATA status=";
    s += r.ok ? "ok" : "refused";
    s += " version=" + (r.version.empty() ? std::string("none") : r.version);
    s += " data_build=" + std::to_string(r.dataBuild);
    s += " config_build=" + (r.configBuildName.empty() ? std::string("none") : r.configBuildName);
    s += " pairing=";
    s += dataPairingName(r.pairing);
    s += " image_build=" + (r.imageBuild ? std::to_string(r.imageBuild) : std::string("none"));
    if (!r.ok) s += " exit=" + std::to_string(r.exitCode);
    return s;
}

int runGameDataPreflight(const std::string& gameDir, const std::string& policyPath, bool strict, Logger& log,
                         GameDataReport* outReport) {
    DataPolicy policy;
    if (!policyPath.empty()) {
        std::string err;
        policy = parseDataPolicy(policyPath, err);
        if (!err.empty()) {
            log.log(LogLevel::Error, "OL-GAME-DATA status=refused reason=policy exit=%d", kExitDataBuildRefused);
            log.log(LogLevel::Error, "%s", err.c_str());
            if (outReport) {
                *outReport = {};
                outReport->exitCode = kExitDataBuildRefused;
                outReport->diagnostic = err;
            }
            return kExitDataBuildRefused;
        }
    }
    GameDataOptions opts;
    opts.policy = policy.loaded ? &policy : nullptr;
    opts.strict = strict;
    auto r = checkGameData(gameDir, opts);
    if (outReport) *outReport = r;
    log.log(r.ok ? LogLevel::Info : LogLevel::Error, "%s", describeGameData(r).c_str());
    for (const auto& w : r.warnings) log.log(LogLevel::Warn, "game data: %s", w.c_str());
    if (!r.ok) {
        log.log(LogLevel::Error, "game data: %s", r.diagnostic.c_str());
        return r.exitCode;
    }
    if (r.pairing == DataPairing::Compatible && !r.policyNote.empty())
        log.log(LogLevel::Info, "game data: policy note: %s", r.policyNote.c_str());
    return kExitOk;
}

} // namespace ol::mapper
