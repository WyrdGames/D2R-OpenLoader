#include "console_debug_mode.hpp"

#include "host_internal.hpp"

#include "openloader/patching/patching.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace olp::host {
namespace {

using ConsoleSubmitCommandFn = bool (*)();
using HandleChatSubmitFn = void (*)(const char* targetOrChannel, const char* text, void* extra, int32_t offset);

constexpr char kDebugModeToken[] = "debug_mode";
constexpr size_t kDebugModeTokenLen = sizeof(kDebugModeToken) - 1;
constexpr ULONGLONG kDrainTimeoutMs = 2000;

std::mutex g_hookMutex;
uint8_t* g_target = nullptr;
std::atomic<void*> g_origSubmit{nullptr};
std::atomic<void*> g_targetFallback{nullptr};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_active{false};
std::atomic<uint32_t> g_inFlight{0};
uint8_t* g_chatTarget = nullptr;
std::atomic<void*> g_origChatSubmit{nullptr};
std::atomic<void*> g_chatTargetFallback{nullptr};
std::atomic<bool> g_chatInstalled{false};
std::atomic<bool> g_chatActive{false};
std::atomic<uint32_t> g_chatInFlight{0};
ConsoleDebugModeHooks g_hooks{};

bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

void hostLogAdapter(int32_t level, const char* message) {
    if (message) logf(level, "%s", message);
}

bool drainCounter(const std::atomic<uint32_t>& counter) noexcept {
    const ULONGLONG start = GetTickCount64();
    for (uint32_t pass = 0;; ++pass) {
        if (counter.load(std::memory_order_seq_cst) == 0) return true;
        if (GetTickCount64() - start >= kDrainTimeoutMs) return false;
        if (pass < 64) SwitchToThread();
        else Sleep(1);
    }
}

bool consoleSubmitDetour() noexcept {
    struct InFlightGuard {
        InFlightGuard() noexcept { g_inFlight.fetch_add(1, std::memory_order_seq_cst); }
        ~InFlightGuard() noexcept { g_inFlight.fetch_sub(1, std::memory_order_seq_cst); }
    } guard;

    if (g_active.load(std::memory_order_acquire)) {
        try {
            if (executeConsoleDebugModeIfMatched(g_hooks)) {
                return true;
            }
        } catch (...) {
        }
    }

    void* orig = g_origSubmit.load(std::memory_order_seq_cst);
    if (!orig) {
        orig = g_targetFallback.load(std::memory_order_acquire);
    }
    return orig ? reinterpret_cast<ConsoleSubmitCommandFn>(orig)() : false;
}

void chatSubmitDetour(const char* target, const char* text, void* extra, int32_t offset) noexcept {
    struct InFlightGuard {
        InFlightGuard() noexcept { g_chatInFlight.fetch_add(1, std::memory_order_seq_cst); }
        ~InFlightGuard() noexcept { g_chatInFlight.fetch_sub(1, std::memory_order_seq_cst); }
    } guard;

    if (g_chatActive.load(std::memory_order_acquire)) {
        try {
            if (executeChatDebugModeIfMatched(g_hooks, text, offset)) {
                return;
            }
        } catch (...) {
        }
    }

    void* orig = g_origChatSubmit.load(std::memory_order_seq_cst);
    if (!orig) {
        orig = g_chatTargetFallback.load(std::memory_order_acquire);
    }
    if (orig) {
        reinterpret_cast<HandleChatSubmitFn>(orig)(target, text, extra, offset);
    }
}

}  // namespace

bool isSupportedConsoleDebugModeImage(const std::string& imageKey) noexcept {
    return imageKey == "d2r-91923-clean";
}

bool verifyConsoleSubmitPrologue(const uint8_t* imageBase, size_t imageSize) noexcept {
    if (!imageBase || imageSize < static_cast<size_t>(kConsoleSubmitCommandRva) + sizeof(kConsoleSubmitPrologue)) {
        return false;
    }
    return std::memcmp(imageBase + kConsoleSubmitCommandRva, kConsoleSubmitPrologue, sizeof(kConsoleSubmitPrologue)) == 0;
}

bool verifyConsoleHistoryPushPrologue(const uint8_t* imageBase, size_t imageSize) noexcept {
    if (!imageBase || imageSize < static_cast<size_t>(kConsoleHistoryPushRva) + sizeof(kConsoleHistoryPushPrologue)) {
        return false;
    }
    return std::memcmp(imageBase + kConsoleHistoryPushRva, kConsoleHistoryPushPrologue,
                       sizeof(kConsoleHistoryPushPrologue)) == 0;
}

bool verifyHandleChatSubmitPrologue(const uint8_t* imageBase, size_t imageSize) noexcept {
    if (!imageBase || imageSize < static_cast<size_t>(kHandleChatSubmitRva) + sizeof(kHandleChatSubmitPrologue)) {
        return false;
    }
    return std::memcmp(imageBase + kHandleChatSubmitRva, kHandleChatSubmitPrologue,
                       sizeof(kHandleChatSubmitPrologue)) == 0;
}

bool verifyCloseChatInputPrologue(const uint8_t* imageBase, size_t imageSize) noexcept {
    if (!imageBase || imageSize < static_cast<size_t>(kCloseChatInputRva) + sizeof(kCloseChatInputPrologue)) {
        return false;
    }
    return std::memcmp(imageBase + kCloseChatInputRva, kCloseChatInputPrologue,
                       sizeof(kCloseChatInputPrologue)) == 0;
}

bool matchDebugModeConsoleLine(const char* rawInput, std::string& outArgs) {
    outArgs.clear();
    if (!rawInput) return false;

    const char* p = rawInput;
    while (*p != '\0' && isAsciiSpace(*p)) ++p;
    if (*p == '\0') return false;

    const char* const tokenStart = p;
    while (*p != '\0' && !isAsciiSpace(*p)) ++p;
    if (static_cast<size_t>(p - tokenStart) != kDebugModeTokenLen) return false;

    for (size_t i = 0; i < kDebugModeTokenLen; ++i) {
        if (asciiLower(tokenStart[i]) != kDebugModeToken[i]) return false;
    }

    while (*p != '\0' && isAsciiSpace(*p)) ++p;
    const char* end = p + std::strlen(p);
    while (end > p && isAsciiSpace(end[-1])) --end;

    outArgs.assign(p, static_cast<size_t>(end - p));
    return true;
}

bool matchChatDebugModeLine(const char* rawText, std::string& outArgs) {
    outArgs.clear();
    if (!rawText) return false;

    const char* p = rawText;
    while (*p != '\0' && isAsciiSpace(*p)) ++p;
    if (*p != '/') return false;
    ++p;
    if (*p == '\0' || isAsciiSpace(*p)) return false;

    return matchDebugModeConsoleLine(p, outArgs);
}

bool executeConsoleDebugModeIfMatched(const ConsoleDebugModeHooks& hooks) {
    if (!hooks.consoleGet || !hooks.appendConsoleMessage || !hooks.handleDebugModeCommand) {
        return false;
    }

    auto* const ctx = static_cast<uint8_t*>(hooks.consoleGet());
    if (!ctx) return false;

    char* inputPtr = nullptr;
    std::memcpy(&inputPtr, ctx + kConsoleInputBufPtrOffset, sizeof(inputPtr));
    if (!inputPtr || inputPtr[0] == '\0') return false;

    // Copy before clearing ctx+0xf0 so echo, history, and argument parsing keep the original text.
    const std::string rawInput(inputPtr);
    std::string args;
    if (!matchDebugModeConsoleLine(rawInput.c_str(), args)) {
        return false;
    }

    hooks.appendConsoleMessage(rawInput.c_str(), kConsoleLevelCmd);
    if (hooks.historyPush) {
        hooks.historyPush(rawInput.c_str());
    }

    char* clearPtr = nullptr;
    std::memcpy(&clearPtr, ctx + kConsoleInputBufPtrOffset, sizeof(clearPtr));
    if (clearPtr) clearPtr[0] = '\0';

    const uint64_t zero64 = 0;
    const uint32_t zero32 = 0;
    const uint32_t reset1 = kConsoleResetField1Value;
    const uint32_t reset2 = kConsoleResetField2Value;
    std::memcpy(ctx + kConsoleInputLenOffset, &zero64, sizeof(zero64));
    std::memcpy(ctx + kConsoleCursorOffset, &zero64, sizeof(zero64));
    std::memcpy(ctx + kConsoleSelectionOffset, &zero32, sizeof(zero32));
    std::memcpy(ctx + kConsoleResetField1Offset, &reset1, sizeof(reset1));
    std::memcpy(ctx + kConsoleResetField2Offset, &reset2, sizeof(reset2));

    if (hooks.consoleSetScroll) {
        hooks.consoleSetScroll(0);
    }

    char reply[512] = {};
    const int32_t rc = hooks.handleDebugModeCommand(args.c_str(), reply, sizeof(reply));
    reply[sizeof(reply) - 1] = '\0';
    const char* const text = reply[0] != '\0' ? reply : (rc == 0 ? "debug_mode ok" : "debug_mode failed");
    hooks.appendConsoleMessage(text, rc == 0 ? kConsoleLevelInf : kConsoleLevelErr);

    if (hooks.logFn) {
        char line[640] = {};
        std::snprintf(line, sizeof(line), "OLP-CONSOLE debug_mode args=\"%s\" rc=%d msg=\"%s\"",
                      args.c_str(), static_cast<int>(rc), text);
        hooks.logFn(rc == 0 ? OL_LOG_INFO : OL_LOG_WARN, line);
    }
    return true;
}

bool executeChatDebugModeIfMatched(const ConsoleDebugModeHooks& hooks, const char* text, int32_t offset) {
    if (!hooks.appendConsoleMessage || !hooks.handleDebugModeCommand || !text || offset < 0) {
        return false;
    }

    for (int32_t i = 0; i < offset; ++i) {
        if (text[i] == '\0') return false;
    }

    std::string args;
    if (!matchChatDebugModeLine(text + offset, args)) {
        return false;
    }

    char reply[512] = {};
    const int32_t rc = hooks.handleDebugModeCommand(args.c_str(), reply, sizeof(reply));
    reply[sizeof(reply) - 1] = '\0';
    const char* const textOut = reply[0] != '\0' ? reply : (rc == 0 ? "debug_mode ok" : "debug_mode failed");

    if (hooks.logFn) {
        char line[640] = {};
        std::snprintf(line, sizeof(line), "OLP-CONSOLE chat /debug_mode args='%s' rc=%d reply='%s'",
                      args.c_str(), static_cast<int>(rc), textOut);
        hooks.logFn(rc == 0 ? OL_LOG_INFO : OL_LOG_WARN, line);
    }

    hooks.appendConsoleMessage(textOut, rc == 0 ? kConsoleLevelInf : kConsoleLevelErr);
    if (hooks.closeChatInput) {
        hooks.closeChatInput(kChatInputPanelId, 0);
    }
    return true;
}

bool installConsoleDebugModeHook(uint8_t* imageBase, size_t imageSize, HMODULE compatModule,
                                 const std::string& imageKey) {
    std::lock_guard lock(g_hookMutex);
    if (g_installed.load(std::memory_order_acquire)) {
        return true;
    }
    if (!isSupportedConsoleDebugModeImage(imageKey)) {
        return false;
    }
    if (!verifyConsoleSubmitPrologue(imageBase, imageSize)) {
        logf(OL_LOG_WARN, "OLP-CONSOLE debug_mode hook skipped: prologue mismatch at rva=0x%x for image=%s",
             kConsoleSubmitCommandRva, imageKey.c_str());
        return false;
    }
    if (!compatModule) {
        logf(OL_LOG_WARN, "OLP-CONSOLE debug_mode hook skipped: null compat module");
        return false;
    }

    const auto appendFn = reinterpret_cast<AppendConsoleMessageFn>(GetProcAddress(compatModule, "AppendConsoleMessage"));
    const auto handleFn =
        reinterpret_cast<HandleDebugModeCommandFn>(GetProcAddress(compatModule, "olp_handle_debug_mode_command"));
    if (!appendFn || !handleFn) {
        logf(OL_LOG_WARN,
             "OLP-CONSOLE debug_mode hook skipped: missing compat exports (AppendConsoleMessage=%d olp_handle_debug_mode_command=%d)",
             appendFn ? 1 : 0, handleFn ? 1 : 0);
        return false;
    }

    ConsoleDebugModeHooks hooks{};
    hooks.consoleGet = reinterpret_cast<ConsoleGetFn>(imageBase + kConsoleGetRva);
    hooks.consoleSetScroll = reinterpret_cast<ConsoleSetScrollFn>(imageBase + kConsoleSetScrollRva);
    if (verifyConsoleHistoryPushPrologue(imageBase, imageSize)) {
        hooks.historyPush = reinterpret_cast<ConsoleHistoryPushFn>(imageBase + kConsoleHistoryPushRva);
    } else {
        logf(OL_LOG_WARN, "OLP-CONSOLE historyPush skipped: prologue mismatch at rva=0x%x", kConsoleHistoryPushRva);
    }
    const bool chatSubmitPrologueOk = verifyHandleChatSubmitPrologue(imageBase, imageSize);
    const bool closeChatPrologueOk = verifyCloseChatInputPrologue(imageBase, imageSize);
    if (chatSubmitPrologueOk && closeChatPrologueOk) {
        hooks.closeChatInput = reinterpret_cast<CloseChatInputFn>(imageBase + kCloseChatInputRva);
    } else {
        logf(OL_LOG_WARN,
             "OLP-CONSOLE chat /debug_mode hook skipped: prologue mismatch (chat=0x%x:%d close=0x%x:%d) for image=%s",
             kHandleChatSubmitRva, chatSubmitPrologueOk ? 1 : 0, kCloseChatInputRva, closeChatPrologueOk ? 1 : 0,
             imageKey.c_str());
    }
    hooks.appendConsoleMessage = appendFn;
    hooks.handleDebugModeCommand = handleFn;
    hooks.logFn = &hostLogAdapter;

    uint8_t* const target = imageBase + kConsoleSubmitCommandRva;
    void* orig = nullptr;
    const int createRc = openloader::patching::CreateHostInlineHook(
        target, reinterpret_cast<void*>(&consoleSubmitDetour), &orig);
    if (createRc != 0 || !orig) {
        logf(OL_LOG_WARN, "OLP-CONSOLE debug_mode hook create failed (status %d)", createRc);
        return false;
    }

    // Publish hooks and trampoline before patching target so concurrent callers see valid state.
    g_hooks = hooks;
    g_target = target;
    g_targetFallback.store(target, std::memory_order_release);
    g_origSubmit.store(orig, std::memory_order_seq_cst);
    g_active.store(true, std::memory_order_release);

    const int enableRc = openloader::patching::EnableHostInlineHook(target);
    if (enableRc != 0) {
        g_active.store(false, std::memory_order_release);
        g_origSubmit.store(nullptr, std::memory_order_seq_cst);
        (void)openloader::patching::RemoveHostInlineHook(target);
        g_target = nullptr;
        g_hooks = {};
        logf(OL_LOG_WARN, "OLP-CONSOLE debug_mode hook enable failed (status %d)", enableRc);
        return false;
    }

    g_installed.store(true, std::memory_order_release);

    bool chatHookInstalled = false;
    if (chatSubmitPrologueOk && closeChatPrologueOk) {
        uint8_t* const chatTarget = imageBase + kHandleChatSubmitRva;
        void* origChat = nullptr;
        const int chatCreateRc = openloader::patching::CreateHostInlineHook(
            chatTarget, reinterpret_cast<void*>(&chatSubmitDetour), &origChat);
        if (chatCreateRc != 0 || !origChat) {
            logf(OL_LOG_WARN, "OLP-CONSOLE chat /debug_mode hook create failed (status %d)", chatCreateRc);
        } else {
            g_chatTarget = chatTarget;
            g_chatTargetFallback.store(chatTarget, std::memory_order_release);
            g_origChatSubmit.store(origChat, std::memory_order_seq_cst);
            g_chatActive.store(true, std::memory_order_release);

            const int chatEnableRc = openloader::patching::EnableHostInlineHook(chatTarget);
            if (chatEnableRc != 0) {
                g_chatActive.store(false, std::memory_order_release);
                g_origChatSubmit.store(nullptr, std::memory_order_seq_cst);
                (void)openloader::patching::RemoveHostInlineHook(chatTarget);
                g_chatTarget = nullptr;
                logf(OL_LOG_WARN, "OLP-CONSOLE chat /debug_mode hook enable failed (status %d)", chatEnableRc);
            } else {
                g_chatInstalled.store(true, std::memory_order_release);
                chatHookInstalled = true;
            }
        }
    }

    logf(OL_LOG_INFO, "OLP-CONSOLE debug_mode hook installed at rva=0x%x image=%s history=%d chat=%d",
         kConsoleSubmitCommandRva, imageKey.c_str(), hooks.historyPush ? 1 : 0, chatHookInstalled ? 1 : 0);
    return true;
}

void removeConsoleDebugModeHook(bool skipRemoveOnExit) {
    std::lock_guard lock(g_hookMutex);
    const bool hasConsole = g_installed.load(std::memory_order_acquire) && g_target != nullptr;
    const bool hasChat = g_chatInstalled.load(std::memory_order_acquire) && g_chatTarget != nullptr;
    if (!hasConsole && !hasChat) {
        return;
    }

    if (hasConsole) {
        g_active.store(false, std::memory_order_seq_cst);
    }
    if (hasChat) {
        g_chatActive.store(false, std::memory_order_seq_cst);
    }

    if (skipRemoveOnExit) {
        return;
    }

    bool consoleRemoved = !hasConsole;
    if (hasConsole) {
        const int disableRc = openloader::patching::DisableHostInlineHook(g_target);
        if (disableRc != 0) {
            logf(OL_LOG_ERROR, "OLP-CONSOLE debug_mode hook disable failed (status %d)", disableRc);
        } else {
            g_origSubmit.store(nullptr, std::memory_order_seq_cst);
            if (!drainCounter(g_inFlight)) {
                logf(OL_LOG_WARN, "OLP-CONSOLE debug_mode hook drain timed out after %llu ms; retaining trampoline",
                     static_cast<unsigned long long>(kDrainTimeoutMs));
            } else {
                const int removeRc = openloader::patching::RemoveHostInlineHook(g_target);
                if (removeRc != 0) {
                    logf(OL_LOG_ERROR, "OLP-CONSOLE debug_mode hook remove failed (status %d)", removeRc);
                } else {
                    g_target = nullptr;
                    g_installed.store(false, std::memory_order_release);
                    consoleRemoved = true;
                }
            }
        }
    }

    bool chatRemoved = !hasChat;
    if (hasChat) {
        const int disableRc = openloader::patching::DisableHostInlineHook(g_chatTarget);
        if (disableRc != 0) {
            logf(OL_LOG_ERROR, "OLP-CONSOLE chat /debug_mode hook disable failed (status %d)", disableRc);
        } else {
            g_origChatSubmit.store(nullptr, std::memory_order_seq_cst);
            if (!drainCounter(g_chatInFlight)) {
                logf(OL_LOG_WARN,
                     "OLP-CONSOLE chat /debug_mode hook drain timed out after %llu ms; retaining trampoline",
                     static_cast<unsigned long long>(kDrainTimeoutMs));
            } else {
                const int removeRc = openloader::patching::RemoveHostInlineHook(g_chatTarget);
                if (removeRc != 0) {
                    logf(OL_LOG_ERROR, "OLP-CONSOLE chat /debug_mode hook remove failed (status %d)", removeRc);
                } else {
                    g_chatTarget = nullptr;
                    g_chatInstalled.store(false, std::memory_order_release);
                    chatRemoved = true;
                }
            }
        }
    }

    if (consoleRemoved && chatRemoved) {
        g_hooks = {};
    }
}

}  // namespace olp::host
