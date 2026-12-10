/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/cli.h"
#include <cstring>

namespace ol::mapper {

CliArgs parseCli(int argc, const char* const* argv) {
    CliArgs args;

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];

        auto nextArg = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                args.errorMsg = std::string("missing value for ") + name;
                return nullptr;
            }
            return argv[++i];
        };

        if (std::strcmp(a, "--image") == 0) {
            auto* v = nextArg("--image");
            if (!v) return args;
            args.imagePath = v;
        } else if (std::strcmp(a, "--manifest") == 0) {
            auto* v = nextArg("--manifest");
            if (!v) return args;
            args.manifestPath = v;
        } else if (std::strcmp(a, "--config") == 0) {
            auto* v = nextArg("--config");
            if (!v) return args;
            args.configPath = v;
        } else if (std::strcmp(a, "--plugin-dir") == 0) {
            auto* v = nextArg("--plugin-dir");
            if (!v) return args;
            args.pluginDir = v;
        } else if (std::strcmp(a, "--mod") == 0) {
            auto* v = nextArg("--mod");
            if (!v) return args;
            args.modName = v;
        } else if (std::strcmp(a, "--log") == 0) {
            auto* v = nextArg("--log");
            if (!v) return args;
            args.logPath = v;
        } else if (std::strcmp(a, "--profile") == 0) {
            auto* v = nextArg("--profile");
            if (!v) return args;
            args.profileName = v;
        } else if (std::strcmp(a, "--game-dir") == 0) {
            auto* v = nextArg("--game-dir");
            if (!v) return args;
            args.gameDir = v;
        } else if (std::strcmp(a, "--data-policy") == 0) {
            auto* v = nextArg("--data-policy");
            if (!v) return args;
            args.dataPolicyPath = v;
        } else if (std::strcmp(a, "--strict-data-build") == 0) {
            args.strictDataBuild = true;
        } else if (std::strcmp(a, "--no-dialogs") == 0) {
            args.noDialogs = true;
        } else if (std::strcmp(a, "--dry-run") == 0) {
            args.dryRun = true;
        } else {
            args.errorMsg = std::string("unrecognised argument: ") + a;
            return args;
        }
    }

    if (args.imagePath.empty()) {
        args.errorMsg = "missing required argument: --image <path>";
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
