/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/launch_env.h"
#include "ol_mapper/utf8_path.h"

#include <filesystem>

namespace ol::mapper {

namespace {

bool setEnv(const wchar_t* name, const std::string& utf8Value) {
    const auto value = utf8ToWide(utf8Value);
    return value && SetEnvironmentVariableW(name, value->c_str()) != 0;
}

} // namespace

bool applyLaunchEnvironment(const CliArgs& args, std::string& gameRoot) {
    gameRoot.clear();
    if (!args.gameDir.empty()) {
        std::error_code ec;
        const std::filesystem::path root = std::filesystem::absolute(pathFromUtf8(args.gameDir), ec);
        if (ec) return false;
        gameRoot = pathToUtf8(root);
        if (!SetCurrentDirectoryW(root.c_str())) return false;
        if (!setEnv(L"OPENLOADER_GAME_DIR", gameRoot)) return false;
    }
    return args.modName.empty() || setEnv(L"OPENLOADER_ACTIVE_MOD", args.modName);
}

} // namespace ol::mapper
