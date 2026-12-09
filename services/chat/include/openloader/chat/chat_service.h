/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * OL_SERVICE_CHAT (1300): chat, the message log, tabs, item links and
 * slash commands [CH-01..08], over the host's ol_chat_backend.
 *
 * The core keeps plugin ownership, handles, the priority chains (filters,
 * item-link listeners), commands, tabs and the history; the host gets
 * plain ids and merged decisions through ol_chat_core_hooks.
 *
 * Decision points (ol_chat_core_hooks, called by the host on the UI thread):
 *   message    every line before it is shown (incoming) or sent (outgoing).
 *              Lines a plugin sends with `send` [CH-08] go through the game's
 *              chat path, so they reach this hook like typed lines and the
 *              outgoing filters see them first.
 *   inputState the chat box opened or closed (OL_EVENT_CHAT_INPUT).
 *   itemLink   a click or hover on an item link.
 *   command    a slash command the core registered.
 *
 * Re-entrancy: no lock is held while a plugin callback or a backend slot
 * runs. A callback may call any chat function, including one that makes
 * the host call back into a decision point (a filter that sends); nesting
 * past kMaxDepth fails with OL_ERR_LIMIT instead of looping.
 */
#pragma once

#include <openloader/host/backend/chat.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::chat {

class ChatService {
public:
    static constexpr uint32_t kMaxDepth = 4;
    static constexpr uint32_t kMainHistoryLines = 1000;
    static constexpr uint32_t kDefaultTabLines = 200;
    static constexpr uint32_t kMaxTabLines = 10000;
    static constexpr size_t kMaxLineBytes = 65536;
    static constexpr uint32_t kSinkBytes = 65536;

    struct Config {
        /* OL_THREAD_* bits of the calling thread; unset = every thread passes. */
        std::function<uint32_t()> threadMask;
        /* Unit handles <-> the game's (type, id). */
        std::function<bool(ol_unit, ol_unit_ref*)> unitToRef;
        std::function<ol_unit(ol_unit_ref)> refToUnit;
        /* The plugin's id: tab names must start with it (unset = no check). */
        std::function<std::string(ol_plugin)> pluginId;
        /* [CH-02] The template of key in that player's language; {0}..{7}
         * are filled by the core. OL_ERR_NOT_FOUND for an unknown key. */
        std::function<ol_result(uint32_t playerId, const char* key, std::string* text)> playerString;
        /* 1 when this process runs the game (single player or host). */
        std::function<bool()> runsGame;
        std::function<void(const ol_event*)> emitEvent;
        std::function<void(const char*)> log;
        /* Milliseconds since the session started. */
        std::function<uint64_t()> clockMs;
    };

    ChatService();
    ~ChatService();
    ChatService(const ChatService&) = delete;
    ChatService& operator=(const ChatService&) = delete;

    void SetConfig(Config config);
    /* Binds the core hooks (bindCore) and the active-hook mask. NULL unbinds. */
    ol_result SetBackend(const ol_chat_backend* backend, void* userData);

    const ol_chat_api* Table() const noexcept { return &table_; }

    /* Remove the plugin's filters, listeners, commands and tabs (newest first). */
    void OnPluginUnload(ol_plugin plugin);

    /* [CH-02] NPC speech of a player started or ended; lines wait until it ends. */
    void SetPlayerInSpeech(uint32_t playerId, bool inSpeech);

    /* The hook mask last given to setActiveHooks. */
    uint32_t ActiveHookMask() const;

    /* Decision points (what ol_chat_core_hooks forwards to). */
    uint32_t OnMessage(const ol_chat_be_message* message, const ol_uix_text_sink* rewrite);
    void OnInputState(uint32_t open, uint32_t channel);
    uint32_t OnItemLink(uint32_t kind, uint64_t linkId, ol_unit_ref item, uint32_t button);
    uint32_t OnCommand(const char* name, const char* args, const ol_uix_text_sink* reply);

    /* ol_chat_api */
    ol_result PostLine(ol_plugin self, uint32_t lineType, ol_color color, const char* text);
    ol_result SendPlayerLine(ol_plugin self, uint32_t playerId, uint32_t lineType, const char* key,
                             const char* const* args, uint32_t argCount);
    ol_result Send(ol_plugin self, uint32_t channel, const char* target, const char* text);
    ol_result AddFilter(ol_plugin self, uint32_t directionMask, int32_t priority, ol_chat_filter_fn callback,
                        void* userData, ol_chat_hook* outHook);
    ol_result AddTab(ol_plugin self, const ol_chat_tab_desc* desc, ol_chat_tab* outTab);
    ol_result RemoveTab(ol_plugin self, ol_chat_tab tab);
    ol_result AppendToTab(ol_plugin self, ol_chat_tab tab, uint32_t lineType, ol_color color, const char* text);
    ol_result EnumHistory(ol_plugin self, ol_chat_tab tab, ol_chat_history_entry* out, uint32_t capacity,
                          uint32_t* outCount);
    ol_result GetHistoryText(ol_plugin self, ol_chat_tab tab, uint32_t index, const ol_uix_text_sink* text);
    ol_result GetInputState(ol_plugin self, ol_chat_input_state* out);
    ol_result InsertItemLink(ol_plugin self, ol_unit item);
    ol_result AddItemLinkListener(ol_plugin self, int32_t priority, ol_item_link_fn callback, void* userData,
                                  ol_chat_hook* outHook);
    ol_result ShowItemLinkTooltip(ol_plugin self, uint64_t linkId, int32_t x, int32_t y);
    ol_result RegisterCommand(ol_plugin self, const ol_chat_command_desc* desc, ol_chat_hook* outHook);
    ol_result RemoveHook(ol_plugin self, ol_chat_hook hook);

private:
    enum class HookKind : uint8_t { Filter, Link, Command };

    struct Hook {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        HookKind kind = HookKind::Filter;
        int32_t priority = 0;
        uint32_t directionMask = 0;
        ol_chat_filter_fn filter = nullptr;
        ol_item_link_fn link = nullptr;
        ol_chat_command_fn command = nullptr;
        uint32_t commandFlags = 0;
        std::string name; /* command */
        void* userData = nullptr;
    };

    struct Line {
        uint32_t channel = 0;
        uint32_t lineType = 0;
        ol_color color = 0;
        uint64_t timeMs = 0;
        std::string senderName;
        std::string text;
    };

    struct Tab {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        uint64_t hostId = 0;
        std::string name;
        uint32_t channelMask = 0;
        ol_chat_filter_fn match = nullptr;
        void* userData = nullptr;
        uint32_t capacity = kDefaultTabLines;
        std::deque<Line> history;
    };

    struct PendingPlayerLine {
        uint32_t playerId = 0;
        uint32_t lineType = 0;
        std::string text;
    };

    struct Backend {
        const ol_chat_backend* table = nullptr;
        void* userData = nullptr;
    };

    static uint32_t OL_CALL HookMessage(const ol_chat_be_message* m, const ol_uix_text_sink* rewrite,
                                        void* ctx) OL_NOEXCEPT_TYPE;
    static void OL_CALL HookInputState(uint32_t open, uint32_t channel, void* ctx) OL_NOEXCEPT_TYPE;
    static uint32_t OL_CALL HookItemLink(uint32_t kind, uint64_t linkId, ol_unit_ref item, uint32_t button,
                                         void* ctx) OL_NOEXCEPT_TYPE;
    static uint32_t OL_CALL HookCommand(const char* name, const char* args, const ol_uix_text_sink* reply,
                                        void* ctx) OL_NOEXCEPT_TYPE;

    bool OnThread(uint32_t thread) const;
    Backend backend() const;
    Config config() const;
    uint64_t Now() const;
    void Log(const std::string& line) const;
    void RefreshActiveHooks();
    void FileLine(const Line& line, bool toMain);
    static void Trim(std::deque<Line>* history, uint32_t capacity);

    mutable std::mutex mutex_;
    Config config_;
    Backend backend_;
    ol_chat_core_hooks hooks_{};
    std::vector<Hook> hooks_list_;
    std::vector<Tab> tabs_;
    std::deque<Line> main_;
    std::unordered_map<uint32_t, bool> inSpeech_;
    std::vector<PendingPlayerLine> pendingPlayerLines_;
    uint64_t nextHandle_ = 1;
    uint32_t activeMask_ = 0;
    ol_chat_api table_{};
};

} // namespace openloader::chat
