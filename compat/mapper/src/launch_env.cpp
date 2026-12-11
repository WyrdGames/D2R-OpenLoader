/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/launch_env.h"

#include <filesystem>
#include <windows.h>

namespace ol::mapper {

bool applyLaunchEnvironment(const CliArgs& args, std::string& gameRoot) {
    gameRoot.clear();
    if (!args.gameDir.empty()) {
        std::error_code ec;
        gameRoot = std::filesystem::absolute(args.gameDir, ec).string();
        if (ec || !SetCurrentDirectoryA(gameRoot.c_str())) return false;
        if (!SetEnvironmentVariableA("OPENLOADER_GAME_DIR", gameRoot.c_str())) return false;
    }
    return args.modName.empty() || SetEnvironmentVariableA("OPENLOADER_ACTIVE_MOD", args.modName.c_str()) != 0;
}

} // namespace ol::mapper
