/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/preflight.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/utf8_path.h"

#include <cstring>

namespace ol::mapper {

namespace fs = std::filesystem;

namespace {

struct ErrorText {
    const char* headline;
    const char* label;
};

ErrorText errorText(PreflightError kind) {
    switch (kind) {
    case PreflightError::MissingImage:  return {"OpenLoader cannot use the game executable given with --image.", "Image"};
    case PreflightError::ImageMismatch: return {"The game executable does not match this OpenLoader release.", "Image"};
    case PreflightError::GameData:      return {"The game folder is not a usable retail install.", "Game folder"};
    case PreflightError::Manifest:      return {"OpenLoader cannot read its manifest.", "Manifest"};
    case PreflightError::Config:        return {"The configuration file given with --config does not exist.", "Config"};
    case PreflightError::Mod:           return {"The mod given with -mod cannot be used.", "Mod"};
    case PreflightError::CoreLoad:      return {"OpenLoader cannot load OpenLoaderCore.dll.", "Looked in"};
    }
    return {"OpenLoader cannot start.", "Path"};
}

std::string remediation(const PreflightFailure& f) {
    switch (f.kind) {
    case PreflightError::MissingImage:
        return "Point --image at the retail D2R.exe in your game install folder, for example "
               "--image \"C:\\Program Files (x86)\\Diablo II Resurrected\\D2R.exe\".";
    case PreflightError::ImageMismatch:
        if (f.exitCode == kExitKeyMismatch)
            return "Supply a build manifest that matches your D2R.exe (pass --manifest <path>, or place it next to "
                   "D2R.exe as manifest), and use a launcher built for this game; without a handoff profile the "
                   "manifest must pin [image] sha256.";
        return "Install the OpenLoader release made for your game version, or point --image at the D2R.exe build "
               "this release supports. Game updates change D2R.exe, and OpenLoader refuses one it was not made for.";
    case PreflightError::GameData:
        if (f.exitCode == kExitBuildMetadata)
            return "Repair the install with the Battle.net launcher (Scan and Repair); never copy .build.info from "
                   "another install.";
        if (f.exitCode == kExitDataBuildRefused)
            return "Update the game or OpenLoader so the builds match, or fix the --data-policy file after checking "
                   "the data with tools/datacompat.";
        return "Point --game-dir at your full retail game install: the folder that holds .build.info and Data/.";
    case PreflightError::Manifest:
        return "The release does not include a build manifest. Supply one that matches your D2R.exe: pass "
               "--manifest <path> (a file or folder), or place it next to D2R.exe as manifest.";
    case PreflightError::Config:
        return "Correct the --config path, copy OpenLoader.toml.example (next to the launcher) to that path, or omit "
               "--config to use OpenLoader.toml next to the launcher (or the built-in defaults).";
    case PreflightError::Mod:
        return "Pass only the name of a folder under <game folder>/mods (no path), for example -mod MyMod, and make "
               "sure the mod is installed there.";
    case PreflightError::CoreLoad:
        return "Re-extract the whole OpenLoader release so OpenLoaderCore.dll sits next to ol_mapper_launch.exe; "
               "if it disappears again, check your antivirus quarantine.";
    }
    return {};
}

PreflightFailure modFailure(std::string subject, std::string detail) {
    return {PreflightError::Mod, kExitUsage, std::move(subject), std::move(detail)};
}

bool isRegularFile(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

} // namespace

std::string formatPreflightError(const PreflightFailure& f) {
    const ErrorText t = errorText(f.kind);
    std::string s = t.headline;
    s += "\n";
    s += t.label;
    s += ": " + (f.subject.empty() ? std::string("(not given)") : f.subject) + "\n";
    if (!f.detail.empty()) s += "Reason: " + f.detail + "\n";
    s += "Fix: " + remediation(f);
    if (f.exitCode != 0) s += "\nExit code: " + std::to_string(f.exitCode);
    return s;
}

std::optional<PreflightFailure> validateModName(std::string_view modName) {
    const std::string name(modName);
    if (modName.empty()) return modFailure(name, "the mod name is empty");
    if (modName.find("..") != std::string_view::npos)
        return modFailure(name, "the mod name contains '..'; it must be a single folder name");
    for (char c : modName) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) return modFailure(name, "the mod name contains a control character");
        if (c == '/' || c == '\\') return modFailure(name, "the mod name contains a path separator; pass the folder name only");
        if (c == ':') return modFailure(name, "the mod name contains ':'; pass the folder name only");
        if (std::strchr("<>\"|?*", c)) return modFailure(name, std::string("the mod name contains '") + c +
                                                                   "', which a Windows folder name cannot hold");
    }
    if (modName.back() == '.' || modName.back() == ' ' || modName.front() == ' ')
        return modFailure(name, "the mod name starts with a space or ends with a space or '.', which Windows drops");
    return std::nullopt;
}

std::optional<PreflightFailure> validateModDirectory(const std::string& gameDirUtf8, std::string_view modName) {
    const fs::path modsDir = pathFromUtf8(gameDirUtf8) / "mods";
    const fs::path expected = modsDir / pathFromUtf8(modName);
    std::error_code ec;
    if (fs::is_directory(expected, ec)) return std::nullopt;
    const std::string name(modName);
    std::string detail = fs::exists(expected, ec) ? "'" + name + "' under " + pathToUtf8(modsDir) + " is not a folder"
                                                  : "there is no folder named '" + name + "' under " + pathToUtf8(modsDir);
    detail += " (a mod lives in mods/" + name + "/, usually as mods/" + name + "/" + name + ".mpq)";
    return modFailure(pathToUtf8(expected), std::move(detail));
}

std::optional<PreflightFailure> validateExplicitConfigPath(const std::string& configPathUtf8) {
    const fs::path p = pathFromUtf8(configPathUtf8);
    if (isRegularFile(p)) return std::nullopt;
    std::error_code ec;
    std::string detail = fs::is_directory(p, ec) ? "the path is a folder, not a file" : "the file does not exist";
    return PreflightFailure{PreflightError::Config, kExitUsage, configPathUtf8, std::move(detail)};
}

std::optional<std::string> discoverConfigPath(const std::string& launcherDirUtf8, const std::string& gameDirUtf8) {
    for (const std::string* dir : {&launcherDirUtf8, &gameDirUtf8}) {
        if (dir->empty()) continue;
        const fs::path candidate = pathFromUtf8(*dir) / "OpenLoader.toml";
        if (isRegularFile(candidate)) return pathToUtf8(candidate);
    }
    return std::nullopt;
}

std::optional<std::string> detectD2RLoaderConfig(const std::string& gameDirUtf8) {
    if (gameDirUtf8.empty()) return std::nullopt;
    const fs::path candidate = pathFromUtf8(gameDirUtf8) / "d2rloader" / "config" / "d2rloader.toml";
    if (isRegularFile(candidate)) return pathToUtf8(candidate);
    return std::nullopt;
}

void resolveCliPaths(CliArgs& args, const fs::path& baseDir) {
    for (std::string* v : {&args.imagePath, &args.manifestPath, &args.configPath, &args.pluginDir, &args.logPath,
                           &args.gameDir, &args.dataPolicyPath}) {
        if (v->empty()) continue;
        const fs::path p = pathFromUtf8(*v);
        if (p.is_relative()) *v = pathToUtf8((baseDir / p).lexically_normal());
    }
}

} // namespace ol::mapper
