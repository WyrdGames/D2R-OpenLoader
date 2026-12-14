/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/cli.h"
#include <cstring>

namespace ol::mapper {

namespace {

struct ValueFlag {
    const char*  name;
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
    const char* name;
    bool CliArgs::*field;
};

constexpr SwitchFlag kSwitchFlags[] = {
    {"--strict-data-build", &CliArgs::strictDataBuild},
    {"--no-dialogs", &CliArgs::noDialogs},
    {"--dry-run", &CliArgs::dryRun},
};

} // namespace

const char* cliUsage() {
    return "Usage: ol_mapper_launch --image <D2R.exe> [options]\n"
           "\n"
           "  --image <path>          the retail game executable (D2R.exe) to run under OpenLoader (required)\n"
           "  --game-dir <dir>        the game install folder holding .build.info and Data/; checked before launch\n"
           "  --mod <name>, -mod <name>\n"
           "                          run the mod in <game-dir>/mods/<name>\n"
           "  --config <file>         OpenLoader.toml to use (default: OpenLoader.toml next to the launcher,\n"
           "                          then in --game-dir, else built-in defaults)\n"
           "  --manifest <path>       manifest file or directory (default: <image folder>/manifest)\n"
           "  --plugin-dir <dir>      plugin directory\n"
           "  --log <file>            also write the launcher and core log to this file\n"
           "  --profile <name>        handoff profile to use when several are built in\n"
           "  --data-policy <file>    data-build policy (needs --game-dir)\n"
           "  --strict-data-build     refuse a data build the policy does not list (needs --game-dir)\n"
           "  --no-dialogs            never show a dialog; errors go to stderr and --log only\n"
           "                          (OPENLOADER_NO_DIALOGS=1 does the same)\n"
           "  --dry-run               validate everything, then exit without starting the game\n"
           "  --help, -h              show this help\n";
}

CliArgs parseCli(int argc, const char* const* argv) {
    CliArgs args;

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];

        if (std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0) {
            CliArgs help;
            help.helpRequested = true;
            help.valid = true;
            return help;
        }

        bool matched = false;
        for (const auto& f : kValueFlags) {
            if (std::strcmp(a, f.name) != 0) continue;
            if (i + 1 >= argc) {
                args.errorMsg = std::string("missing value for ") + f.name;
                return args;
            }
            args.*f.field = argv[++i];
            matched = true;
            break;
        }
        for (const auto& f : kSwitchFlags) {
            if (matched) break;
            if (std::strcmp(a, f.name) != 0) continue;
            args.*f.field = true;
            matched = true;
        }
        if (!matched) {
            args.errorMsg = std::string("unrecognised argument: ") + a;
            return args;
        }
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
