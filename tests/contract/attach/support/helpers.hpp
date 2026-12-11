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
    return callbacks.onFrame && callbacks.onUiFrame && callbacks.onGameCreate && callbacks.onGameDestroy && callbacks.onShutdown &&
           callbacks.onOverlayFrame && callbacks.onKeyEvent && callbacks.onUiMessage && callbacks.onItemGridEvent && callbacks.onPluginPacket &&
           callbacks.onSavedPageLoadBegin && callbacks.onSavedPagePlace && callbacks.onSavedPageLoadEnd && callbacks.onNativePageGridDimensions;
}

inline bool allCallbacksNull(const ol_core_callbacks& callbacks) {
    return !callbacks.onFrame && !callbacks.onUiFrame && !callbacks.onGameCreate && !callbacks.onGameDestroy && !callbacks.onShutdown &&
           !callbacks.onOverlayFrame && !callbacks.onKeyEvent && !callbacks.onUiMessage && !callbacks.onItemGridEvent && !callbacks.onPluginPacket &&
           !callbacks.onSavedPageLoadBegin && !callbacks.onSavedPagePlace && !callbacks.onSavedPageLoadEnd && !callbacks.onNativePageGridDimensions;
}

inline void poisonCallbacks(ol_core_callbacks& callbacks) {
    callbacks.onFrame = reinterpret_cast<ol_frame_cb>(&poisonCallbacks);
    callbacks.onUiFrame = reinterpret_cast<ol_ui_frame_cb>(&poisonCallbacks);
    callbacks.onGameCreate = reinterpret_cast<ol_game_lifecycle_cb>(&poisonCallbacks);
    callbacks.onGameDestroy = reinterpret_cast<ol_game_lifecycle_cb>(&poisonCallbacks);
    callbacks.onShutdown = reinterpret_cast<ol_shutdown_cb>(&poisonCallbacks);
    callbacks.onOverlayFrame = reinterpret_cast<ol_overlay_frame_cb>(&poisonCallbacks);
    callbacks.onKeyEvent = reinterpret_cast<ol_key_event_cb>(&poisonCallbacks);
    callbacks.onUiMessage = reinterpret_cast<ol_ui_message_cb>(&poisonCallbacks);
    callbacks.onItemGridEvent = reinterpret_cast<ol_item_grid_event_cb>(&poisonCallbacks);
    callbacks.onPluginPacket = reinterpret_cast<ol_plugin_packet_cb>(&poisonCallbacks);
    callbacks.onSavedPageLoadBegin = reinterpret_cast<ol_saved_page_load_begin_cb>(&poisonCallbacks);
    callbacks.onSavedPagePlace = reinterpret_cast<ol_saved_page_place_cb>(&poisonCallbacks);
    callbacks.onSavedPageLoadEnd = reinterpret_cast<ol_saved_page_load_end_cb>(&poisonCallbacks);
    callbacks.onNativePageGridDimensions = reinterpret_cast<ol_native_page_grid_dimensions_cb>(&poisonCallbacks);
}

} // namespace contract
