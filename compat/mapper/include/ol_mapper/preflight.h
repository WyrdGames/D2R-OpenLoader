/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_PREFLIGHT_H
#define OL_MAPPER_PREFLIGHT_H

// First-run checks the launcher makes before it reads the game image, and the actionable messages it shows when a
// launch cannot go ahead. Every path here is UTF-8; nothing here needs Windows, so it is tested on every platform.

#include "ol_mapper/cli.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ol::mapper {

enum class PreflightError {
    MissingImage,   // --image names no readable 64-bit executable
    ImageMismatch,  // hash, build identity or image key disagree with the manifest (exit 10, 11, 13)
    GameData,       // --game-dir is not a usable retail install (exit 14, 15, 16)
    Manifest,       // the manifest is missing or does not parse (exit 12)
    Config,         // an explicit --config file does not exist
    Mod,            // the -mod name is unusable or its folder is missing
    CoreLoad,       // OpenLoaderCore.dll is missing or unusable (exit 30, 31)
};

struct PreflightFailure {
    PreflightError kind{PreflightError::MissingImage};
    int            exitCode{0};
    std::string    subject;  // the exact path or name that was checked
    std::string    detail;   // the underlying diagnostic
};

// Headline, the checked path or name, the reason and the fix, one per line.
std::string formatPreflightError(const PreflightFailure& f);

std::optional<PreflightFailure> validateModName(std::string_view modName);

// The game loads a mod from <game-dir>/mods/<name>; the name must already have passed validateModName.
std::optional<PreflightFailure> validateModDirectory(const std::string& gameDirUtf8, std::string_view modName);

// Only for a --config the user passed: a missing file is an error, never a silent switch to defaults.
std::optional<PreflightFailure> validateExplicitConfigPath(const std::string& configPathUtf8);

// <launcherDir>/OpenLoader.toml, else <gameDir>/OpenLoader.toml when gameDir is set; nullopt means built-in defaults.
std::optional<std::string> discoverConfigPath(const std::string& launcherDirUtf8, const std::string& gameDirUtf8);

// <gameDir>/d2rloader/config/d2rloader.toml when it exists. OpenLoader only ever reads it.
std::optional<std::string> detectD2RLoaderConfig(const std::string& gameDirUtf8);

// Makes every relative path argument absolute (and lexically normal) against baseDir, so entering --game-dir later
// cannot change its meaning.
void resolveCliPaths(CliArgs& args, const std::filesystem::path& baseDir);

} // namespace ol::mapper

#endif
