#pragma once

#include "check.hpp"
#include "doubles.hpp"

#include <windows.h>

#include <fstream>
#include <string>

namespace contract {

inline ol_host_stats readStats() {
    ol_host_stats stats{};
    stats.structSize = sizeof(stats);
    if (ol_host_get_stats(&stats) != OL_OK) {
        throw TestFailure{"ol_host_get_stats failed"};
    }
    return stats;
}

// Writes a file under the temp directory (unique per process) and returns its path.
inline std::string tempFile(const std::string& name, const std::string& content) {
    char dir[MAX_PATH]{};
    GetTempPathA(MAX_PATH, dir);
    const std::string path = std::string(dir) + "ol-contract-" + std::to_string(GetCurrentProcessId()) + "-" + name;
    std::ofstream out(path, std::ios::binary);
    out << content;
    return path;
}

inline bool ordered(const std::string& first, const std::string& second) {
    const int a = events().find(first);
    return a >= 0 && events().find(second, a + 1) > a;
}

inline bool allCallbacksSet(const ol_core_callbacks& callbacks) {
    return callbacks.onFrame && callbacks.onUiFrame && callbacks.onGameCreate && callbacks.onGameDestroy && callbacks.onShutdown;
}

inline bool allCallbacksNull(const ol_core_callbacks& callbacks) {
    return !callbacks.onFrame && !callbacks.onUiFrame && !callbacks.onGameCreate && !callbacks.onGameDestroy && !callbacks.onShutdown;
}

inline void poisonCallbacks(ol_core_callbacks& callbacks) {
    callbacks.onFrame = reinterpret_cast<ol_frame_cb>(&poisonCallbacks);
    callbacks.onUiFrame = reinterpret_cast<ol_ui_frame_cb>(&poisonCallbacks);
    callbacks.onGameCreate = reinterpret_cast<ol_game_lifecycle_cb>(&poisonCallbacks);
    callbacks.onGameDestroy = reinterpret_cast<ol_game_lifecycle_cb>(&poisonCallbacks);
    callbacks.onShutdown = reinterpret_cast<ol_shutdown_cb>(&poisonCallbacks);
}

} // namespace contract
