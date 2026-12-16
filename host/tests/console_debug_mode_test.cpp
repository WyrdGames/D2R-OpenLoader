#include "console_debug_mode.hpp"

#include "host_internal.hpp"

#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace olp::host;

int g_failures = 0;
int g_warnLogs = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct MockConsole {
    alignas(16) uint8_t ctx[0x1600]{};
    char inputBuf[256]{};
    bool returnNullCtx = false;
    bool returnNullBuf = false;

    std::vector<std::string> callOrder;
    std::vector<std::pair<int32_t, std::string>> messages;
    std::vector<std::string> history;
    std::vector<int32_t> scrolls;
    std::vector<std::pair<int32_t, int32_t>> closeChatCalls;
    std::vector<std::string> handledArgs;
    std::vector<std::pair<int32_t, std::string>> logs;
    int32_t nextHandlerRc = 0;
    std::string nextHandlerReply;

    void reset(const char* input) {
        std::memset(ctx, 0xaa, sizeof(ctx));
        std::memset(inputBuf, 0, sizeof(inputBuf));
        if (input) {
            std::snprintf(inputBuf, sizeof(inputBuf), "%s", input);
        }
        char* const ptr = returnNullBuf ? nullptr : inputBuf;
        const uint64_t len = input ? std::strlen(input) : 0;
        const uint64_t cursor = len;
        const uint32_t sel = 7u;
        const uint32_t f1 = 0x11111111u;
        const uint32_t f2 = 0x22222222u;
        std::memcpy(ctx + kConsoleInputBufPtrOffset, &ptr, sizeof(ptr));
        std::memcpy(ctx + kConsoleInputLenOffset, &len, sizeof(len));
        std::memcpy(ctx + kConsoleCursorOffset, &cursor, sizeof(cursor));
        std::memcpy(ctx + kConsoleSelectionOffset, &sel, sizeof(sel));
        std::memcpy(ctx + kConsoleResetField1Offset, &f1, sizeof(f1));
        std::memcpy(ctx + kConsoleResetField2Offset, &f2, sizeof(f2));

        callOrder.clear();
        messages.clear();
        history.clear();
        scrolls.clear();
        closeChatCalls.clear();
        handledArgs.clear();
        logs.clear();
    }

    template <typename T>
    T readField(size_t offset) const {
        T val{};
        std::memcpy(&val, ctx + offset, sizeof(T));
        return val;
    }
};

MockConsole g_mock;
int g_origSubmitCalls = 0;
int g_origChatSubmitCalls = 0;
bool g_removeOnExitInStockSubmit = false;
bool g_removeOnExitInStockChat = false;
const char* g_lastOrigChatTarget = nullptr;
const char* g_lastOrigChatText = nullptr;
void* g_lastOrigChatExtra = nullptr;
int32_t g_lastOrigChatOffset = -999;

void* mockConsoleGet() {
    return g_mock.returnNullCtx ? nullptr : g_mock.ctx;
}

void mockConsoleSetScroll(int32_t scroll) {
    g_mock.callOrder.emplace_back("scroll");
    g_mock.scrolls.push_back(scroll);
}

void mockHistoryPush(const char* text) {
    g_mock.callOrder.emplace_back("history");
    g_mock.history.emplace_back(text ? text : "<null>");
}

void mockCloseChatInput(int32_t panelId, int32_t arg2) {
    g_mock.callOrder.emplace_back("closeChat");
    g_mock.closeChatCalls.emplace_back(panelId, arg2);
}

void mockAppendConsoleMessage(const char* text, int32_t level) {
    g_mock.callOrder.emplace_back(level == kConsoleLevelCmd ? "echo" : "reply");
    g_mock.messages.emplace_back(level, text ? text : "<null>");
}

int32_t mockHandleDebugModeCommand(const char* args, char* outMessage, size_t outSize) {
    g_mock.callOrder.emplace_back("handle");
    g_mock.handledArgs.emplace_back(args ? args : "<null>");
    if (outMessage && outSize > 0) {
        std::snprintf(outMessage, outSize, "%s", g_mock.nextHandlerReply.c_str());
    }
    return g_mock.nextHandlerRc;
}

void mockLogFn(int32_t level, const char* message) {
    g_mock.logs.emplace_back(level, message ? message : "");
}

bool mockStockSubmit() {
    ++g_origSubmitCalls;
    if (g_removeOnExitInStockSubmit) {
        g_removeOnExitInStockSubmit = false;
        removeConsoleDebugModeHook(true);
    }
    return false;
}

void mockStockChatSubmit(const char* target, const char* text, void* extra, int32_t offset) {
    ++g_origChatSubmitCalls;
    g_lastOrigChatTarget = target;
    g_lastOrigChatText = text;
    g_lastOrigChatExtra = extra;
    g_lastOrigChatOffset = offset;
    if (g_removeOnExitInStockChat) {
        g_removeOnExitInStockChat = false;
        removeConsoleDebugModeHook(true);
    }
}

ConsoleDebugModeHooks makeHooks(bool withHistory = true, bool withCloseChat = true) {
    ConsoleDebugModeHooks h{};
    h.consoleGet = &mockConsoleGet;
    h.consoleSetScroll = &mockConsoleSetScroll;
    h.historyPush = withHistory ? &mockHistoryPush : nullptr;
    h.closeChatInput = withCloseChat ? &mockCloseChatInput : nullptr;
    h.appendConsoleMessage = &mockAppendConsoleMessage;
    h.handleDebugModeCommand = &mockHandleDebugModeCommand;
    h.logFn = &mockLogFn;
    return h;
}

// Emits mov rax, imm64; jmp rax so synthetic image RVAs call into C++ mocks.
void writeAbsJump(uint8_t* dst, const void* fn) {
    const uint64_t addr = reinterpret_cast<uint64_t>(fn);
    dst[0] = 0x48;
    dst[1] = 0xb8;
    std::memcpy(dst + 2, &addr, sizeof(addr));
    dst[10] = 0xff;
    dst[11] = 0xe0;
}

void testMatchParser() {
    std::string args = "stale";
    check(matchDebugModeConsoleLine("debug_mode", args) && args.empty(), "parser: exact 'debug_mode'");

    check(matchDebugModeConsoleLine("  DEBUG_MODE  off ", args) && args == "off",
          "parser: case-insensitive + trimmed '  DEBUG_MODE  off '");

    check(matchDebugModeConsoleLine("debug_mode status", args) && args == "status", "parser: 'debug_mode status'");

    check(matchDebugModeConsoleLine("\t DeBuG_MoDe \r\n on \t", args) && args == "on",
          "parser: tabs/newlines around token and args");

    check(matchDebugModeConsoleLine("debug_mode on extra", args) && args == "on extra",
          "parser: preserves internal spaces in args");

    args = "stale";
    check(!matchDebugModeConsoleLine("debug_mode2", args) && args.empty(), "parser: rejects 'debug_mode2'");

    args = "stale";
    check(!matchDebugModeConsoleLine("debug_mode_off", args) && args.empty(), "parser: rejects 'debug_mode_off'");

    args = "stale";
    check(!matchDebugModeConsoleLine("help", args) && args.empty(), "parser: rejects 'help'");

    args = "stale";
    check(!matchDebugModeConsoleLine("help debug_mode", args) && args.empty(), "parser: rejects 'help debug_mode'");

    args = "stale";
    check(!matchDebugModeConsoleLine("", args) && args.empty(), "parser: rejects empty string");

    args = "stale";
    check(!matchDebugModeConsoleLine("   \t\r\n  ", args) && args.empty(), "parser: rejects whitespace only");

    args = "stale";
    check(!matchDebugModeConsoleLine(nullptr, args) && args.empty(), "parser: rejects nullptr");
}

void testChatMatchParser() {
    std::string args = "stale";
    check(matchChatDebugModeLine("/debug_mode", args) && args.empty(), "chat parser: exact '/debug_mode'");

    check(matchChatDebugModeLine("  /DEBUG_MODE  off ", args) && args == "off",
          "chat parser: case-insensitive + trimmed '  /DEBUG_MODE  off '");

    check(matchChatDebugModeLine("/debug_mode status", args) && args == "status",
          "chat parser: '/debug_mode status'");

    check(matchChatDebugModeLine("\t /DeBuG_MoDe \r\n on \t", args) && args == "on",
          "chat parser: tabs/newlines around token and args");

    check(matchChatDebugModeLine("/debug_mode on extra", args) && args == "on extra",
          "chat parser: preserves internal spaces in args");

    args = "stale";
    check(!matchChatDebugModeLine("/debug_mode2", args) && args.empty(), "chat parser: rejects '/debug_mode2'");

    args = "stale";
    check(!matchChatDebugModeLine("/debug_mode_off", args) && args.empty(), "chat parser: rejects '/debug_mode_off'");

    args = "stale";
    check(!matchChatDebugModeLine("/ debug_mode", args) && args.empty(), "chat parser: rejects '/ debug_mode'");

    args = "stale";
    check(!matchChatDebugModeLine("debug_mode", args) && args.empty(), "chat parser: rejects missing '/'");

    args = "stale";
    check(!matchChatDebugModeLine("//debug_mode", args) && args.empty(), "chat parser: rejects '//debug_mode'");

    args = "stale";
    check(!matchChatDebugModeLine("/players 8", args) && args.empty(), "chat parser: rejects '/players 8'");

    args = "stale";
    check(!matchChatDebugModeLine("hello /debug_mode", args) && args.empty(),
          "chat parser: rejects 'hello /debug_mode'");

    args = "stale";
    check(!matchChatDebugModeLine("/", args) && args.empty(), "chat parser: rejects bare '/'");

    args = "stale";
    check(!matchChatDebugModeLine("", args) && args.empty(), "chat parser: rejects empty string");

    args = "stale";
    check(!matchChatDebugModeLine("   \t\r\n  ", args) && args.empty(), "chat parser: rejects whitespace only");

    args = "stale";
    check(!matchChatDebugModeLine(nullptr, args) && args.empty(), "chat parser: rejects nullptr");
}

void testChatExecuteDispatch() {
    const ConsoleDebugModeHooks hooks = makeHooks(true, true);

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode is now off";
    g_mock.reset("");
    check(executeChatDebugModeIfMatched(hooks, "  /DEBUG_MODE  off ", 0), "chat exec: matched '/DEBUG_MODE off'");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "off", "chat exec: handler received 'off'");
    check(g_mock.messages.size() == 1 && g_mock.messages[0].first == kConsoleLevelInf &&
              g_mock.messages[0].second == "debug_mode is now off",
          "chat exec: printed INF (1) reply");
    check(g_mock.closeChatCalls.size() == 1 && g_mock.closeChatCalls[0].first == 5 &&
              g_mock.closeChatCalls[0].second == 0,
          "chat exec: called closeChatInput(5, 0)");
    check(g_mock.logs.size() == 1 && g_mock.logs[0].first == OL_LOG_INFO &&
              g_mock.logs[0].second == "OLP-CONSOLE chat /debug_mode args='off' rc=0 reply='debug_mode is now off'",
          "chat exec: logged exact OLP-CONSOLE chat line");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode=on";
    g_mock.reset("");
    check(executeChatDebugModeIfMatched(hooks, "prefix:/debug_mode status", 7),
          "chat exec: non-zero offset matched '/debug_mode status'");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "status",
          "chat exec: offset handler received 'status'");
    check(g_mock.closeChatCalls.size() == 1 && g_mock.closeChatCalls[0].first == 5 &&
              g_mock.closeChatCalls[0].second == 0,
          "chat exec: offset match called closeChatInput(5, 0)");

    g_mock.nextHandlerRc = -1;
    g_mock.nextHandlerReply = "debug_mode disabled by policy";
    g_mock.reset("");
    check(executeChatDebugModeIfMatched(hooks, "/debug_mode on", 0), "chat exec: error rc still handled");
    check(g_mock.messages.size() == 1 && g_mock.messages[0].first == kConsoleLevelErr &&
              g_mock.messages[0].second == "debug_mode disabled by policy",
          "chat exec: error prints ERR (3)");
    check(g_mock.logs.size() == 1 && g_mock.logs[0].first == OL_LOG_WARN, "chat exec: error logs WARN");
    check(g_mock.closeChatCalls.size() == 1 && g_mock.closeChatCalls[0].first == 5 &&
              g_mock.closeChatCalls[0].second == 0,
          "chat exec: error still calls closeChatInput(5, 0)");

    g_mock.reset("");
    check(!executeChatDebugModeIfMatched(hooks, "/players 8", 0), "chat exec: '/players 8' falls through");
    check(!executeChatDebugModeIfMatched(hooks, "hello", 0), "chat exec: plain chat falls through");
    check(!executeChatDebugModeIfMatched(hooks, nullptr, 0), "chat exec: nullptr falls through");
    check(!executeChatDebugModeIfMatched(hooks, "/debug_mode off", -1), "chat exec: negative offset falls through");
    check(!executeChatDebugModeIfMatched(hooks, "/debug_mode off", INT_MIN), "chat exec: INT_MIN offset falls through");
    check(!executeChatDebugModeIfMatched(hooks, "/debug_mode", 11), "chat exec: offset at NUL falls through");
    check(!executeChatDebugModeIfMatched(hooks, "abc", 10), "chat exec: offset past NUL falls through");
    check(g_mock.handledArgs.empty() && g_mock.messages.empty() && g_mock.closeChatCalls.empty(),
          "chat exec: fallthrough cases invoke zero callbacks");

    // Place a NUL-terminated string flush against a PAGE_NOACCESS guard page so any read past NUL faults.
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const size_t pageSize = si.dwPageSize ? static_cast<size_t>(si.dwPageSize) : 4096u;
    auto* const guarded = static_cast<uint8_t*>(VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE, PAGE_NOACCESS));
    bool oobSafe = false;
    if (guarded && VirtualAlloc(guarded, pageSize, MEM_COMMIT, PAGE_READWRITE)) {
        char* const tailStr = reinterpret_cast<char*>(guarded + pageSize - 4);
        std::memcpy(tailStr, "abc", 4);
        oobSafe = !executeChatDebugModeIfMatched(hooks, tailStr, 64) &&
                  !executeChatDebugModeIfMatched(hooks, tailStr, 4);
    }
    if (guarded) VirtualFree(guarded, 0, MEM_RELEASE);
    check(oobSafe && g_mock.handledArgs.empty() && g_mock.closeChatCalls.empty(),
          "chat exec: OOB offset stops at NUL before guard page");
}

void testExecuteFallthrough() {
    const ConsoleDebugModeHooks hooks = makeHooks(true);

    g_mock.returnNullCtx = false;
    g_mock.returnNullBuf = false;
    g_mock.reset("help");
    check(!executeConsoleDebugModeIfMatched(hooks), "exec: non-matching 'help' falls through");
    check(std::strcmp(g_mock.inputBuf, "help") == 0, "exec: non-matching leaves input buffer untouched");
    check(g_mock.readField<uint64_t>(kConsoleInputLenOffset) == 4, "exec: non-matching leaves +0xf8 untouched");
    check(g_mock.readField<uint64_t>(kConsoleCursorOffset) == 4, "exec: non-matching leaves +0x118 untouched");
    check(g_mock.readField<uint32_t>(kConsoleSelectionOffset) == 7u, "exec: non-matching leaves +0x120 untouched");
    check(g_mock.readField<uint32_t>(kConsoleResetField1Offset) == 0x11111111u,
          "exec: non-matching leaves +0x1570 untouched");
    check(g_mock.readField<uint32_t>(kConsoleResetField2Offset) == 0x22222222u,
          "exec: non-matching leaves +0x1574 untouched");
    check(g_mock.messages.empty() && g_mock.history.empty() && g_mock.scrolls.empty() && g_mock.handledArgs.empty(),
          "exec: non-matching invokes zero side-effect callbacks");

    g_mock.reset("debug_mode2 off");
    check(!executeConsoleDebugModeIfMatched(hooks), "exec: 'debug_mode2 off' falls through");
    check(std::strcmp(g_mock.inputBuf, "debug_mode2 off") == 0, "exec: 'debug_mode2 off' leaves input untouched");

    g_mock.reset("");
    check(!executeConsoleDebugModeIfMatched(hooks), "exec: empty input falls through");

    g_mock.returnNullBuf = true;
    g_mock.reset("debug_mode status");
    check(!executeConsoleDebugModeIfMatched(hooks), "exec: null input ptr falls through safely");
    g_mock.returnNullBuf = false;

    g_mock.returnNullCtx = true;
    g_mock.reset("debug_mode status");
    check(!executeConsoleDebugModeIfMatched(hooks), "exec: null ctx falls through safely");
    g_mock.returnNullCtx = false;
}

void verifyClearedState(const char* label) {
    check(g_mock.readField<char*>(kConsoleInputBufPtrOffset) == g_mock.inputBuf,
          std::string(label) + ": +0xf0 buffer pointer preserved");
    check(g_mock.inputBuf[0] == '\0', std::string(label) + ": input buffer first byte nulled");
    check(g_mock.readField<uint64_t>(kConsoleInputLenOffset) == 0, std::string(label) + ": +0xf8 cleared to 0");
    check(g_mock.readField<uint64_t>(kConsoleCursorOffset) == 0, std::string(label) + ": +0x118 cleared to 0");
    check(g_mock.readField<uint32_t>(kConsoleSelectionOffset) == 0, std::string(label) + ": +0x120 cleared to 0");
    check(g_mock.readField<uint32_t>(kConsoleResetField1Offset) == kConsoleResetField1Value,
          std::string(label) + ": +0x1570 set to 0x630000");
    check(g_mock.readField<uint32_t>(kConsoleResetField2Offset) == kConsoleResetField2Value,
          std::string(label) + ": +0x1574 set to 0x3e70000");
}

void testExecuteMatchedCommands() {
    const ConsoleDebugModeHooks hooks = makeHooks(true);

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode is now off";
    g_mock.reset("  DEBUG_MODE  off ");
    check(executeConsoleDebugModeIfMatched(hooks), "exec: '  DEBUG_MODE  off ' handled");
    verifyClearedState("debug_mode off");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "off", "exec: handler received trimmed 'off'");
    check(g_mock.history.size() == 1 && g_mock.history[0] == "  DEBUG_MODE  off ",
          "exec: historyPush received original raw line before clear");
    check(g_mock.scrolls.size() == 1 && g_mock.scrolls[0] == 0, "exec: consoleSetScroll(0) called");
    check(g_mock.messages.size() == 2 && g_mock.messages[0].first == kConsoleLevelCmd &&
              g_mock.messages[0].second == "  DEBUG_MODE  off " && g_mock.messages[1].first == kConsoleLevelInf &&
              g_mock.messages[1].second == "debug_mode is now off",
          "exec: echoed CMD (0) and printed INF (1)");
    check(g_mock.callOrder == std::vector<std::string>{"echo", "history", "scroll", "handle", "reply"},
          "exec: call order matches ConsoleSubmitCommand");
    check(g_mock.logs.size() == 1 && g_mock.logs[0].first == OL_LOG_INFO, "exec: OK command logs INFO");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode is now on";
    g_mock.reset("debug_mode on");
    check(executeConsoleDebugModeIfMatched(hooks), "exec: 'debug_mode on' handled");
    verifyClearedState("debug_mode on");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "on", "exec: handler received 'on'");
    check(g_mock.messages.size() == 2 && g_mock.messages[1].first == kConsoleLevelInf, "exec: 'on' prints INF");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode=off (unlocked)";
    g_mock.reset("debug_mode status");
    check(executeConsoleDebugModeIfMatched(hooks), "exec: 'debug_mode status' handled");
    verifyClearedState("debug_mode status");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "status", "exec: handler received 'status'");

    g_mock.nextHandlerRc = -1;
    g_mock.nextHandlerReply = "debug_mode refused: usage debug_mode <on|off|status>";
    g_mock.reset("debug_mode bogus");
    check(executeConsoleDebugModeIfMatched(hooks), "exec: invalid 'debug_mode bogus' still handled");
    verifyClearedState("debug_mode bogus");
    check(g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "bogus", "exec: handler received 'bogus'");
    check(g_mock.messages.size() == 2 && g_mock.messages[0].first == kConsoleLevelCmd &&
              g_mock.messages[1].first == kConsoleLevelErr &&
              g_mock.messages[1].second == "debug_mode refused: usage debug_mode <on|off|status>",
          "exec: error/refused prints ERR (3)");
    check(g_mock.logs.size() == 1 && g_mock.logs[0].first == OL_LOG_WARN, "exec: error/refused logs WARN");

    const ConsoleDebugModeHooks noHistoryHooks = makeHooks(false);
    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode=on";
    g_mock.reset("debug_mode");
    check(executeConsoleDebugModeIfMatched(noHistoryHooks), "exec: optional historyPush=nullptr works");
    verifyClearedState("no-history");
    check(g_mock.history.empty() && g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0].empty(),
          "exec: no-history skipped historyPush and passed empty args");
}

void testInstallFailClosedAndLiveDetour() {
    constexpr size_t kSyntheticImageSize = 0x00190000u;
    auto* const image = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, kSyntheticImageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    check(image != nullptr, "hook: synthetic executable image allocated");
    if (!image) return;
    std::memset(image, 0xcc, kSyntheticImageSize);

    // Safe no-op remove before anything is installed.
    removeConsoleDebugModeHook();

    const HMODULE selfMod = GetModuleHandleW(nullptr);
    const HMODULE k32Mod = GetModuleHandleW(L"kernel32.dll");

    check(isSupportedConsoleDebugModeImage("d2r-91923-clean"), "hook: accepts d2r-91923-clean");
    check(!isSupportedConsoleDebugModeImage("fakegame-phase0-x64"), "hook: rejects fakegame-phase0-x64");
    check(!isSupportedConsoleDebugModeImage(""), "hook: rejects empty image key");

    check(!verifyConsoleSubmitPrologue(image, kSyntheticImageSize), "hook: mismatched 0xa8700 prologue rejected");
    check(!verifyConsoleHistoryPushPrologue(image, kSyntheticImageSize), "hook: mismatched 0xa52b0 prologue rejected");
    check(!verifyHandleChatSubmitPrologue(image, kSyntheticImageSize), "hook: mismatched 0x188700 prologue rejected");
    check(!verifyCloseChatInputPrologue(image, kSyntheticImageSize), "hook: mismatched 0x0c7d30 prologue rejected");

    const int warnBefore = g_warnLogs;
    check(!installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: fail-closed on mismatched 0xa8700 bytes (d2r-91923-clean)");
    check(g_warnLogs > warnBefore, "hook: mismatch logged a warning");
    check(image[kConsoleSubmitCommandRva] == 0xcc, "hook: mismatched site untouched");

    // Build a valid executable stub at 0x000a8700 starting with the exact 11-byte prologue.
    uint8_t submitStub[32]{};
    std::memcpy(submitStub, kConsoleSubmitPrologue, sizeof(kConsoleSubmitPrologue));
    submitStub[11] = 0x48;
    submitStub[12] = 0x83;
    submitStub[13] = 0xc4;
    submitStub[14] = 0x50;
    submitStub[15] = 0x5f;
    submitStub[16] = 0x5b;
    submitStub[17] = 0x5d;
    writeAbsJump(submitStub + 18, reinterpret_cast<const void*>(&mockStockSubmit));
    std::memcpy(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub));
    writeAbsJump(image + kConsoleGetRva, reinterpret_cast<const void*>(&mockConsoleGet));
    writeAbsJump(image + kConsoleSetScrollRva, reinterpret_cast<const void*>(&mockConsoleSetScroll));
    FlushInstructionCache(GetCurrentProcess(), image, kSyntheticImageSize);

    check(verifyConsoleSubmitPrologue(image, kSyntheticImageSize), "hook: exact 11-byte prologue verified");
    check(!verifyConsoleSubmitPrologue(image, kConsoleSubmitCommandRva + 5), "hook: truncated imageSize rejected");

    check(!installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "fakegame-phase0-x64"),
          "hook: refuses unsupported image key");
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0,
          "hook: unsupported image key leaves bytes untouched");

    check(!installConsoleDebugModeHook(image, kSyntheticImageSize, nullptr, "d2r-91923-clean"),
          "hook: refuses null compatModule");
    check(!installConsoleDebugModeHook(image, kSyntheticImageSize, k32Mod, "d2r-91923-clean"),
          "hook: refuses compatModule missing exports");
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0,
          "hook: missing exports leaves bytes untouched");

    // Live install with exports from this test executable; historyPush & chat bytes intentionally mismatched.
    const int warnBeforeChatSkip = g_warnLogs;
    check(installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: installs console hook even when chat prologues mismatch");
    check(g_warnLogs > warnBeforeChatSkip, "hook: mismatched chat prologues logged a warning");
    check(image[kHandleChatSubmitRva] == 0xcc, "hook: mismatched 0x188700 left untouched");
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(kConsoleSubmitPrologue)) != 0,
          "hook: patched 0xa8700 entry");

    const auto submitFn = reinterpret_cast<bool (*)()>(image + kConsoleSubmitCommandRva);
    g_origSubmitCalls = 0;
    g_mock.reset("help");
    check(!submitFn() && g_origSubmitCalls == 1, "hook: non-matching command falls through to original stub");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "live debug_mode off";
    g_mock.reset("debug_mode off");
    check(submitFn() && g_origSubmitCalls == 1, "hook: matching command intercepted without calling original");
    verifyClearedState("live-detour");
    check(g_mock.history.empty(), "hook: mismatched 0xa52b0 skipped historyPush fail-closed");
    check(g_mock.messages.size() == 2 && g_mock.messages[1].first == kConsoleLevelInf &&
              g_mock.messages[1].second == "live debug_mode off",
          "hook: live detour printed INF reply");

    removeConsoleDebugModeHook();
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0,
          "hook: removeConsoleDebugModeHook restores every original byte");
    g_mock.reset("debug_mode off");
    check(!submitFn() && g_origSubmitCalls == 2, "hook: post-remove call reaches original stub directly");

    // Verify 0xa52b0 prologue enables historyPush on d2r-91923-clean and rejects 1-byte flip.
    uint8_t historyStub[36]{};
    std::memcpy(historyStub, kConsoleHistoryPushPrologue, sizeof(kConsoleHistoryPushPrologue));
    historyStub[15] = 0x48;
    historyStub[16] = 0x83;
    historyStub[17] = 0xc4;
    historyStub[18] = 0x60;
    historyStub[19] = 0x5f;
    writeAbsJump(historyStub + 20, reinterpret_cast<const void*>(&mockHistoryPush));
    std::memcpy(image + kConsoleHistoryPushRva, historyStub, sizeof(historyStub));
    FlushInstructionCache(GetCurrentProcess(), image, kSyntheticImageSize);
    check(verifyConsoleHistoryPushPrologue(image, kSyntheticImageSize), "hook: exact 15-byte 0xa52b0 prologue verified");

    check(installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: re-installs cleanly on d2r-91923-clean with verified historyPush");
    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "debug_mode=on";
    g_mock.reset("debug_mode status");
    check(submitFn(), "hook: d2r-91923-clean live detour handled command");
    check(g_mock.history.size() == 1 && g_mock.history[0] == "debug_mode status",
          "hook: verified 0xa52b0 invoked historyPush live");
    removeConsoleDebugModeHook();
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0,
          "hook: second remove restores every original byte");

    image[kConsoleHistoryPushRva + 14] ^= 0x01;
    check(!verifyConsoleHistoryPushPrologue(image, kSyntheticImageSize), "hook: 1-byte flip on 0xa52b0 rejected");

    // Build executable stubs for HandleChatSubmit (0x188700) and CloseChatInput (0x0c7d30).
    uint8_t chatSubmitStub[48]{};
    std::memcpy(chatSubmitStub, kHandleChatSubmitPrologue, sizeof(kHandleChatSubmitPrologue));
    const uint8_t chatEpilogue[] = {
        0x48, 0x81, 0xc4, 0x28, 0x08, 0x00, 0x00, 0x5f, 0x5e, 0x5b, 0x5d,
    };
    std::memcpy(chatSubmitStub + sizeof(kHandleChatSubmitPrologue), chatEpilogue, sizeof(chatEpilogue));
    writeAbsJump(chatSubmitStub + sizeof(kHandleChatSubmitPrologue) + sizeof(chatEpilogue),
                 reinterpret_cast<const void*>(&mockStockChatSubmit));

    uint8_t closeChatStub[80]{};
    std::memcpy(closeChatStub, kCloseChatInputPrologue, sizeof(kCloseChatInputPrologue));
    const uint8_t closeEpilogue[] = {
        0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5c, 0x5f, 0x5d,
        0x48, 0x8b, 0x5c, 0x24, 0x10,
        0x48, 0x8b, 0x74, 0x24, 0x18,
    };
    std::memcpy(closeChatStub + sizeof(kCloseChatInputPrologue), closeEpilogue, sizeof(closeEpilogue));
    writeAbsJump(closeChatStub + sizeof(kCloseChatInputPrologue) + sizeof(closeEpilogue),
                 reinterpret_cast<const void*>(&mockCloseChatInput));

    // Only 0x188700 matches while 0x0c7d30 still mismatches -> chat hook must stay skipped fail-closed.
    std::memcpy(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(chatSubmitStub));
    FlushInstructionCache(GetCurrentProcess(), image, kSyntheticImageSize);
    check(verifyHandleChatSubmitPrologue(image, kSyntheticImageSize), "hook: exact 20-byte 0x188700 prologue verified");
    check(!verifyHandleChatSubmitPrologue(image, kHandleChatSubmitRva + 10), "hook: truncated 0x188700 rejected");
    check(installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: console hook installs when 0x0c7d30 mismatches");
    check(std::memcmp(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(chatSubmitStub)) == 0,
          "hook: 0x188700 untouched when 0x0c7d30 prologue mismatches");
    removeConsoleDebugModeHook();

    // Both 0x188700 and 0x0c7d30 match -> both console and chat hooks install and work live.
    std::memcpy(image + kCloseChatInputRva, closeChatStub, sizeof(closeChatStub));
    FlushInstructionCache(GetCurrentProcess(), image, kSyntheticImageSize);
    check(verifyCloseChatInputPrologue(image, kSyntheticImageSize), "hook: exact 26-byte 0x0c7d30 prologue verified");
    check(!verifyCloseChatInputPrologue(image, kCloseChatInputRva + 16), "hook: truncated 0x0c7d30 rejected");

    check(installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: installs both console and chat hooks when prologues match");
    check(std::memcmp(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(kHandleChatSubmitPrologue)) != 0,
          "hook: patched 0x188700 entry");

    using ChatSubmitFn = void (*)(const char*, const char*, void*, int32_t);
    const auto chatSubmitFn = reinterpret_cast<ChatSubmitFn>(image + kHandleChatSubmitRva);

    g_origChatSubmitCalls = 0;
    g_mock.reset("");
    const char* kTarget = "all";
    const char* kPlayers = "/players 8";
    void* const kExtra = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1234));
    chatSubmitFn(kTarget, kPlayers, kExtra, 0);
    check(g_origChatSubmitCalls == 1 && g_lastOrigChatTarget == kTarget && g_lastOrigChatText == kPlayers &&
              g_lastOrigChatExtra == kExtra && g_lastOrigChatOffset == 0 && g_mock.closeChatCalls.empty(),
          "hook: chat non-matching '/players 8' falls through with all args intact");

    chatSubmitFn(kTarget, "/debug_mode off", kExtra, -1);
    chatSubmitFn(kTarget, "abc", kExtra, 10);
    check(g_origChatSubmitCalls == 3 && g_mock.handledArgs.empty() && g_mock.closeChatCalls.empty(),
          "hook: chat negative/OOB offset falls through safely");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "chat live debug_mode off";
    g_mock.reset("");
    chatSubmitFn(kTarget, "  /debug_mode off ", kExtra, 0);
    check(g_origChatSubmitCalls == 3 && g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "off",
          "hook: chat '/debug_mode off' intercepted without calling original");
    check(g_mock.messages.size() == 1 && g_mock.messages[0].first == kConsoleLevelInf &&
              g_mock.messages[0].second == "chat live debug_mode off",
          "hook: chat detour printed INF reply");
    check(g_mock.closeChatCalls.size() == 1 && g_mock.closeChatCalls[0].first == 5 &&
              g_mock.closeChatCalls[0].second == 0,
          "hook: chat detour called CloseChatInput(5, 0) live");

    g_mock.nextHandlerRc = 0;
    g_mock.nextHandlerReply = "chat offset status";
    g_mock.reset("");
    chatSubmitFn(kTarget, "xx/DEBUG_MODE status", kExtra, 2);
    check(g_origChatSubmitCalls == 3 && g_mock.handledArgs.size() == 1 && g_mock.handledArgs[0] == "status" &&
              g_mock.closeChatCalls.size() == 1 && g_mock.closeChatCalls[0].first == 5 &&
              g_mock.closeChatCalls[0].second == 0,
          "hook: chat non-zero offset intercepted live");

    removeConsoleDebugModeHook();
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0,
          "hook: remove restores 0xa8700 bytes");
    check(std::memcmp(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(chatSubmitStub)) == 0,
          "hook: remove restores 0x188700 bytes");
    g_mock.reset("");
    chatSubmitFn(kTarget, "/debug_mode off", kExtra, 0);
    check(g_origChatSubmitCalls == 4 && g_mock.handledArgs.empty() && g_mock.closeChatCalls.empty(),
          "hook: post-remove chat call reaches original stub directly");

    // ExitProcess teardown safety: synchronous remove(true) inside an in-flight detour never deadlocks and passes through.
    check(installConsoleDebugModeHook(image, kSyntheticImageSize, selfMod, "d2r-91923-clean"),
          "hook: reinstalls for ExitProcess skipRemoveOnExit test");
    g_origSubmitCalls = 0;
    g_origChatSubmitCalls = 0;
    g_removeOnExitInStockSubmit = true;
    g_mock.reset("quit");
    check(!submitFn() && g_origSubmitCalls == 1 && !g_removeOnExitInStockSubmit,
          "hook: synchronous removeConsoleDebugModeHook(true) inside console detour does not deadlock");
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(kConsoleSubmitPrologue)) != 0 &&
              std::memcmp(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(kHandleChatSubmitPrologue)) != 0,
          "hook: skipRemoveOnExit=true leaves inline hooks patched for dying threads");
    g_mock.reset("debug_mode off");
    check(!submitFn() && g_origSubmitCalls == 2 && g_mock.handledArgs.empty(),
          "hook: post-skipRemoveOnExit console call passes straight through to original");
    g_mock.reset("");
    g_removeOnExitInStockChat = true;
    chatSubmitFn(kTarget, "/debug_mode off", kExtra, 0);
    check(g_origChatSubmitCalls == 1 && !g_removeOnExitInStockChat && g_mock.handledArgs.empty() &&
              g_mock.closeChatCalls.empty(),
          "hook: post-skipRemoveOnExit chat call passes straight through and re-entrant remove(true) is safe");
    removeConsoleDebugModeHook(false);
    check(std::memcmp(image + kConsoleSubmitCommandRva, submitStub, sizeof(submitStub)) == 0 &&
              std::memcmp(image + kHandleChatSubmitRva, chatSubmitStub, sizeof(chatSubmitStub)) == 0,
          "hook: subsequent removeConsoleDebugModeHook(false) cleanly restores both sites");

    image[kHandleChatSubmitRva + 19] ^= 0x01;
    check(!verifyHandleChatSubmitPrologue(image, kSyntheticImageSize), "hook: 1-byte flip on 0x188700 rejected");
    image[kCloseChatInputRva + sizeof(kCloseChatInputPrologue) - 1] ^= 0x01;
    check(!verifyCloseChatInputPrologue(image, kSyntheticImageSize), "hook: 1-byte flip on 0x0c7d30 rejected");

    VirtualFree(image, 0, MEM_RELEASE);
}

}  // namespace

extern "C" __declspec(dllexport) void AppendConsoleMessage(const char* text, int32_t level) {
    mockAppendConsoleMessage(text, level);
}

extern "C" __declspec(dllexport) int32_t olp_handle_debug_mode_command(const char* args, char* outMessage,
                                                                        size_t outSize) {
    return mockHandleDebugModeCommand(args, outMessage, outSize);
}

namespace olp::host {
void logf(int32_t level, const char* fmt, ...) noexcept {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (level == OL_LOG_WARN) ++g_warnLogs;
    std::printf("     log[%d] %s\n", level, line);
}
}  // namespace olp::host

int main() {
    testMatchParser();
    testChatMatchParser();
    testExecuteFallthrough();
    testExecuteMatchedCommands();
    testChatExecuteDispatch();
    testInstallFailClosedAndLiveDetour();
    std::printf("%s console_debug_mode_test failures=%d\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
