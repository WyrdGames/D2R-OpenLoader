#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace olp::host {

inline constexpr uint32_t kConsoleSubmitCommandRva = 0x000a8700u;
inline constexpr uint32_t kConsoleGetRva = 0x000a8650u;
inline constexpr uint32_t kConsoleSetScrollRva = 0x000a7a60u;
inline constexpr uint32_t kConsoleHistoryPushRva = 0x000a52b0u;
inline constexpr uint32_t kHandleChatSubmitRva = 0x00188700u;
inline constexpr uint32_t kCloseChatInputRva = 0x000c7d30u;

inline constexpr uint8_t kConsoleSubmitPrologue[11] = {
    0x40, 0x55, 0x53, 0x57, 0x48, 0x8b, 0xec, 0x48, 0x83, 0xec, 0x50,
};

inline constexpr uint8_t kConsoleHistoryPushPrologue[15] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x60,
};

inline constexpr uint8_t kHandleChatSubmitPrologue[20] = {
    0x40, 0x55, 0x53, 0x56, 0x57, 0x48, 0x8d, 0xac, 0x24, 0xd8,
    0xf8, 0xff, 0xff, 0x48, 0x81, 0xec, 0x28, 0x08, 0x00, 0x00,
};

inline constexpr uint8_t kCloseChatInputPrologue[26] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55,
    0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xac, 0x24,
    0xe0, 0xfd, 0xff, 0xff,
};

inline constexpr int32_t kConsoleLevelCmd = 0;
inline constexpr int32_t kConsoleLevelInf = 1;
inline constexpr int32_t kConsoleLevelErr = 3;
inline constexpr int32_t kChatInputPanelId = 5;

inline constexpr size_t kConsoleInputBufPtrOffset = 0x00f0u;
inline constexpr size_t kConsoleInputLenOffset = 0x00f8u;
inline constexpr size_t kConsoleCursorOffset = 0x0118u;
inline constexpr size_t kConsoleSelectionOffset = 0x0120u;
inline constexpr size_t kConsoleResetField1Offset = 0x1570u;
inline constexpr size_t kConsoleResetField2Offset = 0x1574u;
inline constexpr uint32_t kConsoleResetField1Value = 0x00630000u;
inline constexpr uint32_t kConsoleResetField2Value = 0x03e70000u;

using ConsoleGetFn = void* (*)();
using ConsoleSetScrollFn = void (*)(int32_t scroll);
using ConsoleHistoryPushFn = void (*)(const char* text);
using CloseChatInputFn = void (*)(int32_t panelId, int32_t arg2);
using AppendConsoleMessageFn = void (*)(const char* text, int32_t level);
using HandleDebugModeCommandFn = int32_t (*)(const char* args, char* outMessage, size_t outSize);
using ConsoleLogFn = void (*)(int32_t level, const char* message);

struct ConsoleDebugModeHooks {
    ConsoleGetFn consoleGet = nullptr;
    ConsoleSetScrollFn consoleSetScroll = nullptr;
    ConsoleHistoryPushFn historyPush = nullptr;
    CloseChatInputFn closeChatInput = nullptr;
    AppendConsoleMessageFn appendConsoleMessage = nullptr;
    HandleDebugModeCommandFn handleDebugModeCommand = nullptr;
    ConsoleLogFn logFn = nullptr;
};

bool isSupportedConsoleDebugModeImage(const std::string& imageKey) noexcept;
bool verifyConsoleSubmitPrologue(const uint8_t* imageBase, size_t imageSize) noexcept;
bool verifyConsoleHistoryPushPrologue(const uint8_t* imageBase, size_t imageSize) noexcept;
bool verifyHandleChatSubmitPrologue(const uint8_t* imageBase, size_t imageSize) noexcept;
bool verifyCloseChatInputPrologue(const uint8_t* imageBase, size_t imageSize) noexcept;
bool matchDebugModeConsoleLine(const char* rawInput, std::string& outArgs);
bool matchChatDebugModeLine(const char* rawText, std::string& outArgs);
bool executeConsoleDebugModeIfMatched(const ConsoleDebugModeHooks& hooks);
bool executeChatDebugModeIfMatched(const ConsoleDebugModeHooks& hooks, const char* text, int32_t offset);

bool installConsoleDebugModeHook(uint8_t* imageBase, size_t imageSize, HMODULE compatModule, const std::string& imageKey);
void removeConsoleDebugModeHook(bool skipRemoveOnExit = false);

}  // namespace olp::host
