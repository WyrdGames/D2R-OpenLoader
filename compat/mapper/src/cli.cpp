/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/cli.h"

#include <cstddef>
#include <optional>
#include <string_view>

namespace ol::mapper {

namespace {

struct ValueFlag {
    std::string_view name;
    std::string CliArgs::*field;
};

constexpr ValueFlag kValueFlags[] = {
    {"--image", &CliArgs::imagePath},
    {"--manifest", &CliArgs::manifestPath},
    {"--config", &CliArgs::configPath},
    {"--plugin-dir", &CliArgs::pluginDir},
    {"--mod", &CliArgs::modName},
    {"-mod", &CliArgs::modName},
    {"--log", &CliArgs::logPath},
    {"--profile", &CliArgs::profileName},
    {"--game-dir", &CliArgs::gameDir},
    {"--data-policy", &CliArgs::dataPolicyPath},
};

struct SwitchFlag {
    std::string_view name;
    bool CliArgs::*field;
};

constexpr SwitchFlag kSwitchFlags[] = {
    {"--strict-data-build", &CliArgs::strictDataBuild},
    {"--no-dialogs", &CliArgs::noDialogs},
    {"--dry-run", &CliArgs::dryRun},
};

bool reconcileModName(std::string& current, std::string_view incoming, std::string& errorMsg) {
    if (current.empty()) {
        current.assign(incoming);
        return true;
    }
    if (current != incoming) {
        errorMsg = "conflicting mod names: '" + current + "' and '" + std::string(incoming) + "'";
        return false;
    }
    return true;
}

struct DebugModeFlag {
    std::string_view name;
    bool value;
};

constexpr DebugModeFlag kDebugModeFlags[] = {
    {"-debug_mode", true},
    {"--debug-mode", true},
    {"-no_debug_mode", false},
    {"--no-debug-mode", false},
};

bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    auto fold = [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (fold(a[i]) != fold(b[i])) return false;
    }
    return true;
}

std::optional<bool> matchDebugModeFlag(std::string_view arg) {
    for (const auto& f : kDebugModeFlags) {
        if (asciiEqualsIgnoreCase(arg, f.name)) return f.value;
    }
    return std::nullopt;
}

} // namespace

const char* cliUsage() {
    return "Usage: ol_mapper_launch --image <D2R.exe> [options] [-- <game args...>]\n"
           "\n"
           "  --image <path>          the retail game executable (D2R.exe) to run under OpenLoader (required)\n"
           "  --game-dir <dir>        the game install folder holding .build.info and Data/; checked before launch\n"
           "  --mod <name>, -mod <name>\n"
           "                          run the mod in <game-dir>/mods/<name>\n"
           "  -txt                    forward -txt to the game (also accepted after --)\n"
           "  -no_debug_mode, --no-debug-mode\n"
           "                          disable debug mode and refuse runtime toggling (overrides config; last flag wins)\n"
           "  -debug_mode, --debug-mode\n"
           "                          enable debug mode and start active at boot (overrides config; last flag wins;\n"
           "                          default allows runtime debug_mode toggle while starting off at boot)\n"
           "  --config <file>         OpenLoader.toml to use (default: OpenLoader.toml next to the launcher,\n"
           "                          then in --game-dir, else built-in defaults)\n"
           "  --manifest <path>       optional manifest file or directory (when omitted, checks <image folder>/manifest\n"
           "                          or auto-generates a local identity manifest)\n"
           "  --plugin-dir <dir>      plugin directory\n"
           "  --log <file>            also write the launcher and core log to this file\n"
           "  --profile <name>        handoff profile to use when several are built in\n"
           "  --data-policy <file>    data-build policy (needs --game-dir)\n"
           "  --strict-data-build     refuse a data build the policy does not list (needs --game-dir)\n"
           "  --no-dialogs            never show a dialog; errors go to stderr and --log only\n"
           "                          (OPENLOADER_NO_DIALOGS=1 does the same)\n"
           "  --dry-run               validate everything, then exit without starting the game\n"
           "  -- <game args...>       forward all remaining arguments verbatim to the game\n"
           "  --help, -h              show this help\n";
}

CliLogPreScan preScanCliLogging(int argc, const char* const* argv) {
    CliLogPreScan out;
    if (argv == nullptr) return out;

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) continue;
        const std::string_view arg(argv[i]);
        if (arg == "--") break;
        if (arg == "--no-dialogs") {
            out.noDialogs = true;
            continue;
        }
        if (arg == "--log") {
            if (i + 1 < argc && argv[i + 1] != nullptr && argv[i + 1][0] != '\0' &&
                std::string_view(argv[i + 1]) != "--") {
                out.logPath = argv[++i];
            }
        }
    }

    return out;
}

CliArgs parseCli(int argc, const char* const* argv) {
    CliArgs args;
    bool hasDirectTxt = false;
    std::optional<bool> directDebugMode;

    if (argv != nullptr) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i] != nullptr ? std::string_view(argv[i]) : std::string_view{};

            if (arg == "--") {
                for (int j = i + 1; j < argc; ++j) {
                    args.gameArgs.emplace_back(argv[j] != nullptr ? argv[j] : "");
                }
                break;
            }

            if (arg == "--help" || arg == "-h") {
                CliArgs help;
                help.helpRequested = true;
                help.valid = true;
                return help;
            }

            if (arg == "-txt") {
                hasDirectTxt = true;
                continue;
            }

            bool matched = false;
            for (const auto& f : kValueFlags) {
                if (arg != f.name) continue;
                if (i + 1 >= argc || argv[i + 1] == nullptr || argv[i + 1][0] == '\0' || std::string_view(argv[i + 1]) == "--") {
                    args.errorMsg = "missing value for " + std::string(f.name);
                    return args;
                }
                const std::string_view val(argv[++i]);
                if (f.field == &CliArgs::modName) {
                    if (!reconcileModName(args.modName, val, args.errorMsg)) return args;
                } else {
                    args.*f.field = std::string(val);
                }
                matched = true;
                break;
            }
            for (const auto& f : kSwitchFlags) {
                if (matched) break;
                if (arg != f.name) continue;
                args.*f.field = true;
                matched = true;
            }
            if (!matched) {
                if (const auto dm = matchDebugModeFlag(arg)) {
                    directDebugMode = *dm;
                    matched = true;
                }
            }
            if (!matched) {
                args.errorMsg = "unrecognised argument: " + std::string(arg);
                return args;
            }
        }
    }

    bool hasTxtInGameArgs = false;
    std::optional<bool> passthroughDebugMode;
    for (std::size_t j = 0; j < args.gameArgs.size(); ++j) {
        if (args.gameArgs[j] == "-mod") {
            if (j + 1 >= args.gameArgs.size() || args.gameArgs[j + 1].empty()) {
                args.errorMsg = "missing value for -mod after --";
                return args;
            }
            const std::string& modVal = args.gameArgs[++j];
            if (!reconcileModName(args.modName, modVal, args.errorMsg)) return args;
        } else if (args.gameArgs[j] == "-txt") {
            hasTxtInGameArgs = true;
        } else if (const auto dm = matchDebugModeFlag(args.gameArgs[j])) {
            passthroughDebugMode = *dm;
        }
    }

    if (hasDirectTxt && !hasTxtInGameArgs) {
        args.gameArgs.emplace_back("-txt");
    }

    args.debugMode = passthroughDebugMode.has_value() ? passthroughDebugMode : directDebugMode;
    if (directDebugMode.has_value() && !passthroughDebugMode.has_value()) {
        args.gameArgs.emplace_back(*directDebugMode ? "-debug_mode" : "-no_debug_mode");
    }

    if (args.imagePath.empty()) {
        args.errorMsg = "missing required argument: --image <path to the retail D2R.exe>";
        return args;
    }

    if (args.gameDir.empty() && (!args.dataPolicyPath.empty() || args.strictDataBuild)) {
        args.errorMsg = "--data-policy and --strict-data-build need --game-dir <install root>";
        return args;
    }

    args.valid = true;
    return args;
}

} // namespace ol::mapper
