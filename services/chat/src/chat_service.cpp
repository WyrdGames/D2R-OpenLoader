/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/chat/chat_service.h>

#include "text_sink.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace openloader::chat {

using detail::IsValidUtf8;
using detail::TextSink;
using detail::Utf8Prefix;
using detail::WriteSink;

namespace {

ChatService* g_chat = nullptr;
thread_local uint32_t t_depth = 0;

struct DepthGuard {
    DepthGuard() noexcept { ++t_depth; }
    ~DepthGuard() { --t_depth; }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
};

constexpr uint32_t kHookMessage = 0x1u;
constexpr uint32_t kHookItemLink = 0x2u;
constexpr uint32_t kHookCommand = 0x4u;
constexpr uint32_t kChannelMaskAll = 0x3Fu; /* OL_CHAT_CH_SYSTEM..PLUGIN */
constexpr uint32_t kMaxArgs = 8;
constexpr size_t kMaxQueuedPerPlayer = 64;

const auto g_start = std::chrono::steady_clock::now();

#define OL_CHAT_ENTRY(expr)                                                                                  \
    do {                                                                                                     \
        try {                                                                                                \
            return g_chat ? (expr) : OL_ERR_UNSUPPORTED;                                                     \
        } catch (...) {                                                                                      \
            return OL_ERR_INTERNAL;                                                                          \
        }                                                                                                    \
    } while (0)

ol_result OL_CALL PostLineEntry(ol_plugin s, uint32_t t, ol_color c, const char* x) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->PostLine(s, t, c, x));
}
ol_result OL_CALL SendPlayerLineEntry(ol_plugin s, uint32_t p, uint32_t t, const char* k, const char* const* a,
                                      uint32_t n) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->SendPlayerLine(s, p, t, k, a, n));
}
ol_result OL_CALL SendEntry(ol_plugin s, uint32_t ch, const char* target, const char* text) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->Send(s, ch, target, text));
}
ol_result OL_CALL AddFilterEntry(ol_plugin s, uint32_t m, int32_t p, ol_chat_filter_fn f, void* u,
                                 ol_chat_hook* o) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->AddFilter(s, m, p, f, u, o));
}
ol_result OL_CALL AddTabEntry(ol_plugin s, const ol_chat_tab_desc* d, ol_chat_tab* o) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->AddTab(s, d, o));
}
ol_result OL_CALL RemoveTabEntry(ol_plugin s, ol_chat_tab t) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->RemoveTab(s, t));
}
ol_result OL_CALL AppendToTabEntry(ol_plugin s, ol_chat_tab t, uint32_t l, ol_color c,
                                   const char* x) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->AppendToTab(s, t, l, c, x));
}
ol_result OL_CALL EnumHistoryEntry(ol_plugin s, ol_chat_tab t, ol_chat_history_entry* o, uint32_t c,
                                   uint32_t* n) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->EnumHistory(s, t, o, c, n));
}
ol_result OL_CALL GetHistoryTextEntry(ol_plugin s, ol_chat_tab t, uint32_t i,
                                      const ol_uix_text_sink* x) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->GetHistoryText(s, t, i, x));
}
ol_result OL_CALL GetInputStateEntry(ol_plugin s, ol_chat_input_state* o) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->GetInputState(s, o));
}
ol_result OL_CALL InsertItemLinkEntry(ol_plugin s, ol_unit i) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->InsertItemLink(s, i));
}
ol_result OL_CALL AddItemLinkListenerEntry(ol_plugin s, int32_t p, ol_item_link_fn f, void* u,
                                           ol_chat_hook* o) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->AddItemLinkListener(s, p, f, u, o));
}
ol_result OL_CALL ShowItemLinkTooltipEntry(ol_plugin s, uint64_t l, int32_t x, int32_t y) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->ShowItemLinkTooltip(s, l, x, y));
}
ol_result OL_CALL RegisterCommandEntry(ol_plugin s, const ol_chat_command_desc* d,
                                       ol_chat_hook* o) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->RegisterCommand(s, d, o));
}
ol_result OL_CALL RemoveHookEntry(ol_plugin s, ol_chat_hook h) OL_NOEXCEPT_TYPE {
    OL_CHAT_ENTRY(g_chat->RemoveHook(s, h));
}

#undef OL_CHAT_ENTRY

bool ValidLineType(uint32_t t) noexcept { return t <= OL_CHAT_LINE_LOOT; }

/* Text a plugin hands in: UTF-8, bounded, one line. */
bool ValidLineText(const char* text) noexcept {
    if (text == nullptr) return false;
    const size_t n = std::strlen(text);
    if (n > ChatService::kMaxLineBytes) return false;
    if (std::memchr(text, '\n', n) != nullptr || std::memchr(text, '\r', n) != nullptr) return false;
    return IsValidUtf8(std::string_view(text, n));
}

bool ValidCommandName(const char* name) noexcept {
    if (name == nullptr) return false;
    size_t n = 0;
    for (const char* p = name; *p; ++p, ++n) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok || n >= 32) return false;
    }
    return n >= 1;
}

bool ValidTabName(const char* name) noexcept {
    if (name == nullptr) return false;
    const size_t n = std::strlen(name);
    if (n == 0 || n > 64) return false;
    for (size_t i = 0; i < n; ++i) {
        const auto u = static_cast<unsigned char>(name[i]);
        if (u <= 0x20 || u >= 0x7F) return false;
    }
    return true;
}

void CopyName(char (&dst)[64], std::string_view src) noexcept {
    const size_t n = Utf8Prefix(src, sizeof(dst) - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

/* {0}..{7} replaced by args; "{{" and "}}" are literal braces. */
std::string Format(std::string_view templ, const char* const* args, uint32_t argCount) {
    std::string out;
    out.reserve(templ.size());
    for (size_t i = 0; i < templ.size(); ++i) {
        const char c = templ[i];
        if (c == '{' && i + 1 < templ.size() && templ[i + 1] == '{') {
            out += '{';
            ++i;
            continue;
        }
        if (c == '}' && i + 1 < templ.size() && templ[i + 1] == '}') {
            out += '}';
            ++i;
            continue;
        }
        if (c == '{' && i + 2 < templ.size() && templ[i + 1] >= '0' && templ[i + 1] <= '7' && templ[i + 2] == '}') {
            const uint32_t k = static_cast<uint32_t>(templ[i + 1] - '0');
            if (k < argCount) out += args[k];
            i += 2;
            continue;
        }
        out += c;
    }
    return out;
}

} // namespace

ChatService::ChatService() {
    table_.structSize = OL_CHAT_API_V1_SIZE;
    table_.version = OL_CHAT_VERSION;
    table_.postLine = PostLineEntry;
    table_.sendPlayerLine = SendPlayerLineEntry;
    table_.send = SendEntry;
    table_.addFilter = AddFilterEntry;
    table_.addTab = AddTabEntry;
    table_.removeTab = RemoveTabEntry;
    table_.appendToTab = AppendToTabEntry;
    table_.enumHistory = EnumHistoryEntry;
    table_.getHistoryText = GetHistoryTextEntry;
    table_.getInputState = GetInputStateEntry;
    table_.insertItemLink = InsertItemLinkEntry;
    table_.addItemLinkListener = AddItemLinkListenerEntry;
    table_.showItemLinkTooltip = ShowItemLinkTooltipEntry;
    table_.registerCommand = RegisterCommandEntry;
    table_.removeHook = RemoveHookEntry;

    hooks_.structSize = OL_CHAT_CORE_HOOKS_V1_SIZE;
    hooks_.message = HookMessage;
    hooks_.inputState = HookInputState;
    hooks_.itemLink = HookItemLink;
    hooks_.command = HookCommand;
    g_chat = this;
}

ChatService::~ChatService() {
    if (g_chat == this) g_chat = nullptr;
}

void ChatService::SetConfig(Config config) {
    std::lock_guard lock(mutex_);
    config_ = std::move(config);
}

ChatService::Config ChatService::config() const {
    std::lock_guard lock(mutex_);
    return config_;
}

ChatService::Backend ChatService::backend() const {
    std::lock_guard lock(mutex_);
    return backend_;
}

bool ChatService::OnThread(uint32_t thread) const {
    std::function<uint32_t()> mask;
    {
        std::lock_guard lock(mutex_);
        mask = config_.threadMask;
    }
    return !mask || (mask() & thread) != 0;
}

uint64_t ChatService::Now() const {
    std::function<uint64_t()> clock;
    {
        std::lock_guard lock(mutex_);
        clock = config_.clockMs;
    }
    if (clock) return clock();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_start).count());
}

void ChatService::Log(const std::string& line) const {
    std::function<void(const char*)> log;
    {
        std::lock_guard lock(mutex_);
        log = config_.log;
    }
    if (log) log(line.c_str());
}

ol_result ChatService::SetBackend(const ol_chat_backend* table, void* userData) {
    if (table != nullptr && (table->structSize < OL_CHAT_BACKEND_V1_SIZE || table->reserved != 0))
        return OL_ERR_BAD_STRUCT_SIZE;
    {
        std::lock_guard lock(mutex_);
        backend_.table = table;
        backend_.userData = userData;
        activeMask_ = 0;
    }
    if (table != nullptr && table->bindCore != nullptr) {
        const int32_t r = table->bindCore(&hooks_, this, userData);
        if (OL_FAILED(r)) {
            std::lock_guard lock(mutex_);
            backend_ = Backend{};
            return r;
        }
    }
    RefreshActiveHooks();
    return OL_OK;
}

uint32_t ChatService::ActiveHookMask() const {
    std::lock_guard lock(mutex_);
    return activeMask_;
}

void ChatService::RefreshActiveHooks() {
    Backend b;
    uint32_t mask = kHookMessage; /* the message log history needs every line */
    {
        std::lock_guard lock(mutex_);
        b = backend_;
        for (const Hook& h : hooks_list_) {
            if (h.kind == HookKind::Link) mask |= kHookItemLink;
            if (h.kind == HookKind::Command) mask |= kHookCommand;
        }
        if (b.table == nullptr || mask == activeMask_) return;
        activeMask_ = mask;
    }
    if (b.table->setActiveHooks) b.table->setActiveHooks(mask, b.userData);
}

/* ---- Decision points ------------------------------------------------------ */

uint32_t OL_CALL ChatService::HookMessage(const ol_chat_be_message* m, const ol_uix_text_sink* rewrite,
                                          void* ctx) OL_NOEXCEPT_TYPE {
    try {
        return ctx ? static_cast<ChatService*>(ctx)->OnMessage(m, rewrite) : OL_DECIDE_PASS;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

void OL_CALL ChatService::HookInputState(uint32_t open, uint32_t channel, void* ctx) OL_NOEXCEPT_TYPE {
    try {
        if (ctx) static_cast<ChatService*>(ctx)->OnInputState(open, channel);
    } catch (...) {
    }
}

uint32_t OL_CALL ChatService::HookItemLink(uint32_t kind, uint64_t linkId, ol_unit_ref item, uint32_t button,
                                           void* ctx) OL_NOEXCEPT_TYPE {
    try {
        return ctx ? static_cast<ChatService*>(ctx)->OnItemLink(kind, linkId, item, button) : OL_DECIDE_PASS;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

uint32_t OL_CALL ChatService::HookCommand(const char* name, const char* args, const ol_uix_text_sink* reply,
                                          void* ctx) OL_NOEXCEPT_TYPE {
    try {
        return ctx ? static_cast<ChatService*>(ctx)->OnCommand(name, args, reply) : OL_DECIDE_PASS;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

uint32_t ChatService::OnMessage(const ol_chat_be_message* m, const ol_uix_text_sink* rewrite) {
    if (m == nullptr || m->structSize < sizeof(ol_chat_be_message) || m->text == nullptr) return OL_DECIDE_PASS;
    if (m->direction != OL_CHAT_DIR_INCOMING && m->direction != OL_CHAT_DIR_OUTGOING) return OL_DECIDE_PASS;
    if (t_depth >= kMaxDepth) {
        Log("chat: decision points nested too deep; line passed unfiltered");
        return OL_DECIDE_PASS;
    }
    DepthGuard depth;
    const Config cfg = config();

    std::vector<Hook> chain;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_list_)
            if (h.kind == HookKind::Filter && (h.directionMask & m->direction) != 0) chain.push_back(h);
    }
    std::stable_sort(chain.begin(), chain.end(), [](const Hook& a, const Hook& b) { return a.priority < b.priority; });

    ol_chat_message msg{};
    msg.structSize = sizeof(msg);
    msg.direction = m->direction;
    msg.channel = m->channel;
    msg.lineType = m->lineType;
    msg.color = m->color;
    if ((m->sender.type != 0 || m->sender.id != 0) && cfg.refToUnit) msg.sender = cfg.refToUnit(m->sender);
    CopyName(msg.senderName, m->senderName ? m->senderName : "");
    CopyName(msg.target, m->target ? m->target : "");

    std::string text = m->text;
    uint32_t decision = OL_DECIDE_PASS;
    TextSink sink(kSinkBytes);
    for (const Hook& h : chain) {
        {
            /* Skip a filter removed by an earlier link of this chain. */
            std::lock_guard lock(mutex_);
            if (std::none_of(hooks_list_.begin(), hooks_list_.end(),
                             [&](const Hook& x) { return x.handle == h.handle; }))
                continue;
        }
        sink.reset();
        msg.text = text.c_str();
        const uint32_t r = h.filter(&msg, sink.view(), h.userData);
        if (r == OL_DECIDE_PASS) continue;
        if (r == OL_DECIDE_CONSUME) {
            decision = OL_DECIDE_CONSUME;
            break;
        }
        if (r == OL_DECIDE_HANDLED) {
            if (sink.text().empty()) {
                decision = OL_DECIDE_CONSUME;
            } else {
                text = sink.text();
                decision = OL_DECIDE_HANDLED;
            }
            break;
        }
        Log("chat: a filter returned an unknown decision; counted as PASS");
    }

    if (decision == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME;
    if (decision == OL_DECIDE_HANDLED && OL_FAILED(WriteSink(rewrite, text))) {
        Log("chat: the host's rewrite sink refused the text; the line passes unchanged");
        decision = OL_DECIDE_PASS;
        text = m->text;
    }
    if (m->direction == OL_CHAT_DIR_INCOMING) {
        Line line;
        line.channel = m->channel;
        line.lineType = m->lineType;
        line.color = m->color;
        line.timeMs = Now();
        line.senderName = msg.senderName;
        line.text = text;
        FileLine(line, true);
    }
    return decision;
}

void ChatService::Trim(std::deque<Line>* history, uint32_t capacity) {
    while (history->size() > capacity) history->pop_front();
}

void ChatService::FileLine(const Line& line, bool toMain) {
    struct Candidate {
        uint64_t handle;
        uint32_t channelMask;
        ol_chat_filter_fn match;
        void* userData;
    };
    std::vector<Candidate> candidates;
    {
        std::lock_guard lock(mutex_);
        if (toMain) {
            main_.push_back(line);
            Trim(&main_, kMainHistoryLines);
        }
        for (const Tab& t : tabs_) candidates.push_back({t.handle, t.channelMask, t.match, t.userData});
    }
    if (candidates.empty()) return;

    ol_chat_message msg{};
    msg.structSize = sizeof(msg);
    msg.direction = OL_CHAT_DIR_INCOMING;
    msg.channel = line.channel;
    msg.lineType = line.lineType;
    msg.color = line.color;
    CopyName(msg.senderName, line.senderName);
    msg.text = line.text.c_str();

    std::vector<uint64_t> chosen;
    TextSink scratch(kSinkBytes);
    for (const Candidate& c : candidates) {
        bool show = false;
        if (c.match != nullptr) {
            scratch.reset();
            show = c.match(&msg, scratch.view(), c.userData) == OL_DECIDE_HANDLED;
        } else {
            show = line.channel < 32 && (c.channelMask & (1u << line.channel)) != 0;
        }
        if (show) chosen.push_back(c.handle);
    }

    std::vector<uint64_t> hostIds;
    {
        std::lock_guard lock(mutex_);
        for (uint64_t handle : chosen) {
            for (Tab& t : tabs_) {
                if (t.handle != handle) continue;
                t.history.push_back(line);
                Trim(&t.history, t.capacity);
                hostIds.push_back(t.hostId);
            }
        }
    }
    const Backend b = backend();
    if (b.table && b.table->appendToTab)
        for (uint64_t id : hostIds) b.table->appendToTab(id, line.lineType, line.color, line.text.c_str(), b.userData);
}

void ChatService::OnInputState(uint32_t open, uint32_t channel) {
    const Config cfg = config();
    if (!cfg.emitEvent) return;
    ol_event_chat_input ev{};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_CHAT_INPUT;
    ev.open = open ? 1u : 0u;
    ev.channel = channel;
    cfg.emitEvent(&ev.header);
}

uint32_t ChatService::OnItemLink(uint32_t kind, uint64_t linkId, ol_unit_ref item, uint32_t button) {
    if (kind != OL_LINK_EV_CLICK && kind != OL_LINK_EV_HOVER) return OL_DECIDE_PASS;
    const Config cfg = config();
    std::vector<Hook> chain;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_list_)
            if (h.kind == HookKind::Link) chain.push_back(h);
    }
    std::stable_sort(chain.begin(), chain.end(), [](const Hook& a, const Hook& b) { return a.priority < b.priority; });
    ol_item_link_event ev{};
    ev.structSize = sizeof(ev);
    ev.kind = kind;
    ev.linkId = linkId;
    if ((item.type != 0 || item.id != 0) && cfg.refToUnit) ev.item = cfg.refToUnit(item);
    ev.button = kind == OL_LINK_EV_CLICK ? button : 0;
    for (const Hook& h : chain) {
        {
            std::lock_guard lock(mutex_);
            if (std::none_of(hooks_list_.begin(), hooks_list_.end(),
                             [&](const Hook& x) { return x.handle == h.handle; }))
                continue;
        }
        const uint32_t r = h.link(&ev, h.userData);
        if (r == OL_DECIDE_HANDLED || r == OL_DECIDE_CONSUME) return r;
    }
    return OL_DECIDE_PASS;
}

uint32_t ChatService::OnCommand(const char* name, const char* args, const ol_uix_text_sink* reply) {
    if (name == nullptr) return OL_DECIDE_PASS;
    ol_chat_command_fn handler = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_list_) {
            if (h.kind == HookKind::Command && h.name == name) {
                handler = h.command;
                userData = h.userData;
                break;
            }
        }
    }
    if (handler == nullptr) return OL_DECIDE_PASS;
    TextSink sink(kSinkBytes);
    const uint32_t r = handler(args ? args : "", sink.view(), userData);
    if (!sink.text().empty() && OL_FAILED(WriteSink(reply, sink.text())))
        Log(std::string("chat: /") + name + ": the host's reply sink refused the text");
    return r == OL_DECIDE_HANDLED || r == OL_DECIDE_CONSUME ? r : OL_DECIDE_PASS;
}

/* ---- ol_chat_api ---------------------------------------------------------- */

ol_result ChatService::PostLine(ol_plugin, uint32_t lineType, ol_color color, const char* text) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (!ValidLineType(lineType) || !ValidLineText(text)) return OL_ERR_INVALID_ARG;
    const Backend b = backend();
    if (b.table == nullptr || b.table->postLine == nullptr) return OL_ERR_UNSUPPORTED;
    const int32_t r = b.table->postLine(lineType, color, text, b.userData);
    if (OL_FAILED(r)) return r;
    Line line;
    line.channel = OL_CHAT_CH_PLUGIN;
    line.lineType = lineType;
    line.color = color;
    line.timeMs = Now();
    line.text = text;
    FileLine(line, true);
    return OL_OK;
}

ol_result ChatService::SendPlayerLine(ol_plugin, uint32_t playerId, uint32_t lineType, const char* key,
                                      const char* const* args, uint32_t argCount) {
    if (!OnThread(OL_THREAD_GAME)) return OL_ERR_WRONG_THREAD;
    if (key == nullptr || key[0] == '\0' || !ValidLineType(lineType) || argCount > kMaxArgs ||
        (argCount > 0 && args == nullptr))
        return OL_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < argCount; ++i)
        if (args[i] == nullptr || !IsValidUtf8(args[i])) return OL_ERR_INVALID_ARG;
    const Config cfg = config();
    if (!cfg.runsGame || !cfg.runsGame()) return OL_ERR_UNSUPPORTED;
    const Backend b = backend();
    if (b.table == nullptr || b.table->sendPlayerLine == nullptr || !cfg.playerString) return OL_ERR_UNSUPPORTED;
    std::string templ;
    const ol_result r = cfg.playerString(playerId, key, &templ);
    if (OL_FAILED(r)) return r;
    std::string text = Format(templ, args, argCount);
    if (text.size() > kMaxLineBytes) return OL_ERR_LIMIT;
    {
        std::lock_guard lock(mutex_);
        auto it = inSpeech_.find(playerId);
        if (it != inSpeech_.end() && it->second) {
            const size_t queued = static_cast<size_t>(std::count_if(
                pendingPlayerLines_.begin(), pendingPlayerLines_.end(),
                [&](const PendingPlayerLine& p) { return p.playerId == playerId; }));
            if (queued >= kMaxQueuedPerPlayer) return OL_ERR_LIMIT;
            pendingPlayerLines_.push_back({playerId, lineType, std::move(text)});
            return OL_OK;
        }
    }
    return b.table->sendPlayerLine(playerId, lineType, text.c_str(), b.userData);
}

void ChatService::SetPlayerInSpeech(uint32_t playerId, bool inSpeech) {
    std::vector<PendingPlayerLine> flush;
    {
        std::lock_guard lock(mutex_);
        inSpeech_[playerId] = inSpeech;
        if (inSpeech) return;
        for (auto it = pendingPlayerLines_.begin(); it != pendingPlayerLines_.end();) {
            if (it->playerId == playerId) {
                flush.push_back(std::move(*it));
                it = pendingPlayerLines_.erase(it);
            } else {
                ++it;
            }
        }
    }
    const Backend b = backend();
    if (b.table == nullptr || b.table->sendPlayerLine == nullptr) return;
    for (const PendingPlayerLine& p : flush) b.table->sendPlayerLine(p.playerId, p.lineType, p.text.c_str(), b.userData);
}

ol_result ChatService::Send(ol_plugin, uint32_t channel, const char* target, const char* text) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (channel != OL_CHAT_CH_SAY && channel != OL_CHAT_CH_WHISPER && channel != OL_CHAT_CH_PARTY)
        return OL_ERR_INVALID_ARG;
    if (!ValidLineText(text) || text[0] == '\0') return OL_ERR_INVALID_ARG;
    if (channel == OL_CHAT_CH_WHISPER) {
        if (target == nullptr || target[0] == '\0' || std::strlen(target) > 63 || !ValidLineText(target))
            return OL_ERR_INVALID_ARG;
    } else {
        target = "";
    }
    if (t_depth >= kMaxDepth) {
        Log("chat: send nested too deep inside chat callbacks; refused");
        return OL_ERR_LIMIT;
    }
    const Backend b = backend();
    if (b.table == nullptr || b.table->send == nullptr) return OL_ERR_UNSUPPORTED;
    return b.table->send(channel, target, text, b.userData);
}

ol_result ChatService::AddFilter(ol_plugin self, uint32_t directionMask, int32_t priority, ol_chat_filter_fn callback,
                                 void* userData, ol_chat_hook* outHook) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (callback == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    if (directionMask == 0 || (directionMask & ~(OL_CHAT_DIR_INCOMING | OL_CHAT_DIR_OUTGOING)) != 0)
        return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        Hook h;
        h.handle = nextHandle_++;
        h.plugin = self.value;
        h.kind = HookKind::Filter;
        h.priority = priority;
        h.directionMask = directionMask;
        h.filter = callback;
        h.userData = userData;
        hooks_list_.push_back(h);
        outHook->value = h.handle;
    }
    RefreshActiveHooks();
    return OL_OK;
}

ol_result ChatService::AddTab(ol_plugin self, const ol_chat_tab_desc* desc, ol_chat_tab* outTab) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outTab == nullptr) return OL_ERR_INVALID_ARG;
    outTab->value = 0;
    if (desc->structSize < OL_CHAT_TAB_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    ol_chat_tab_desc d{};
    std::memcpy(&d, desc, OL_CHAT_TAB_DESC_V1_SIZE);
    if (!ValidTabName(d.name) || d.label == nullptr || !IsValidUtf8(d.label) || d.reserved != 0 ||
        (d.channelMask & ~kChannelMaskAll) != 0)
        return OL_ERR_INVALID_ARG;
    const Config cfg = config();
    if (cfg.pluginId) {
        const std::string id = cfg.pluginId(self);
        if (!id.empty() && std::strncmp(d.name, id.c_str(), id.size()) != 0) return OL_ERR_INVALID_ARG;
    }
    {
        std::lock_guard lock(mutex_);
        for (const Tab& t : tabs_)
            if (t.name == d.name) return OL_ERR_CONFLICT;
    }
    const Backend b = backend();
    if (b.table == nullptr || b.table->addTab == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t hostId = 0;
    const int32_t r = b.table->addTab(d.name, d.label, &hostId, b.userData);
    if (OL_FAILED(r)) return r;
    {
        std::lock_guard lock(mutex_);
        const bool taken = std::any_of(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.name == d.name; });
        if (!taken) {
            Tab t;
            t.handle = nextHandle_++;
            t.plugin = self.value;
            t.hostId = hostId;
            t.name = d.name;
            t.channelMask = d.channelMask;
            t.match = d.match;
            t.userData = d.userData;
            t.capacity = d.historyLines == 0 ? kDefaultTabLines : std::min(d.historyLines, kMaxTabLines);
            outTab->value = t.handle;
            tabs_.push_back(std::move(t));
            return OL_OK;
        }
    }
    /* A callback of the host added the same name meanwhile. */
    if (b.table->removeTab) b.table->removeTab(hostId, b.userData);
    return OL_ERR_CONFLICT;
}

ol_result ChatService::RemoveTab(ol_plugin self, ol_chat_tab tab) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(tab)) return OL_ERR_INVALID_ARG;
    uint64_t hostId = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.handle == tab.value; });
        if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        hostId = it->hostId;
        tabs_.erase(it);
    }
    const Backend b = backend();
    if (b.table && b.table->removeTab) b.table->removeTab(hostId, b.userData);
    return OL_OK;
}

ol_result ChatService::AppendToTab(ol_plugin self, ol_chat_tab tab, uint32_t lineType, ol_color color,
                                   const char* text) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(tab) || !ValidLineType(lineType) || !ValidLineText(text)) return OL_ERR_INVALID_ARG;
    uint64_t hostId = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.handle == tab.value; });
        if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        hostId = it->hostId;
    }
    const Backend b = backend();
    if (b.table == nullptr || b.table->appendToTab == nullptr) return OL_ERR_UNSUPPORTED;
    const int32_t r = b.table->appendToTab(hostId, lineType, color, text, b.userData);
    if (OL_FAILED(r)) return r;
    Line line;
    line.channel = OL_CHAT_CH_PLUGIN;
    line.lineType = lineType;
    line.color = color;
    line.timeMs = Now();
    line.text = text;
    std::lock_guard lock(mutex_);
    auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.handle == tab.value; });
    if (it != tabs_.end()) {
        it->history.push_back(std::move(line));
        Trim(&it->history, it->capacity);
    }
    return OL_OK;
}

ol_result ChatService::EnumHistory(ol_plugin self, ol_chat_tab tab, ol_chat_history_entry* out, uint32_t capacity,
                                   uint32_t* outCount) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    uint32_t stride = 0;
    if (capacity > 0) {
        std::memcpy(&stride, out, sizeof(stride));
        if (stride < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    }
    std::vector<Line> lines;
    {
        std::lock_guard lock(mutex_);
        const std::deque<Line>* src = &main_;
        if (!OL_HANDLE_IS_NULL(tab)) {
            auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.handle == tab.value; });
            if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
            if (it->plugin != self.value) return OL_ERR_DENIED;
            src = &it->history;
        }
        lines.assign(src->begin(), src->end());
    }
    const uint32_t total = static_cast<uint32_t>(lines.size());
    *outCount = total;
    const uint32_t written = std::min(capacity, total);
    const uint32_t n = std::min<uint32_t>(stride, sizeof(ol_chat_history_entry));
    /* Array copy-out (api.h rule 5): entries 0..written-1, oldest first, so
     * an entry's position is its getHistoryText index. */
    auto* dst = reinterpret_cast<uint8_t*>(out);
    for (uint32_t i = 0; i < written; ++i) {
        const Line& l = lines[i];
        ol_chat_history_entry e{};
        e.structSize = n;
        e.channel = l.channel;
        e.lineType = l.lineType;
        e.color = l.color;
        e.timeMs = l.timeMs;
        CopyName(e.senderName, l.senderName);
        if (l.text.size() < sizeof(e.text)) {
            std::memcpy(e.text, l.text.data(), l.text.size());
        } else {
            const size_t keep = Utf8Prefix(l.text, sizeof(e.text) - 4);
            std::memcpy(e.text, l.text.data(), keep);
            std::memcpy(e.text + keep, "...", 4);
        }
        uint8_t* slot = dst + static_cast<size_t>(i) * stride;
        std::memset(slot, 0, stride); /* the whole element, also a newer caller's tail */
        std::memcpy(slot, &e, n);
    }
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result ChatService::GetHistoryText(ol_plugin self, ol_chat_tab tab, uint32_t index, const ol_uix_text_sink* text) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (!detail::SinkUsable(text)) return text == nullptr ? OL_ERR_INVALID_ARG : OL_ERR_BAD_STRUCT_SIZE;
    std::string copy;
    {
        std::lock_guard lock(mutex_);
        const std::deque<Line>* src = &main_;
        if (!OL_HANDLE_IS_NULL(tab)) {
            auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& t) { return t.handle == tab.value; });
            if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
            if (it->plugin != self.value) return OL_ERR_DENIED;
            src = &it->history;
        }
        if (index >= src->size()) return OL_ERR_NOT_FOUND;
        copy = (*src)[index].text;
    }
    return text->append(text->context, copy.data(), copy.size());
}

ol_result ChatService::GetInputState(ol_plugin, ol_chat_input_state* out) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    if (callerSize < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    const Backend b = backend();
    if (b.table == nullptr || b.table->getInputState == nullptr) return OL_ERR_UNSUPPORTED;
    ol_chat_input_state full{};
    full.structSize = sizeof(full);
    const int32_t r = b.table->getInputState(&full, b.userData);
    if (OL_FAILED(r)) return r;
    const uint32_t n = std::min<uint32_t>(callerSize, sizeof(full));
    full.structSize = n;
    std::memset(out, 0, callerSize); /* api.h rule 1: the callee zero-fills the caller's buffer */
    std::memcpy(out, &full, n);
    return OL_OK;
}

ol_result ChatService::InsertItemLink(ol_plugin, ol_unit item) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(item)) return OL_ERR_INVALID_ARG;
    const Config cfg = config();
    const Backend b = backend();
    if (b.table == nullptr || b.table->insertItemLink == nullptr || !cfg.unitToRef) return OL_ERR_UNSUPPORTED;
    ol_unit_ref ref{};
    if (!cfg.unitToRef(item, &ref)) return OL_ERR_STALE_HANDLE;
    return b.table->insertItemLink(ref, b.userData);
}

ol_result ChatService::AddItemLinkListener(ol_plugin self, int32_t priority, ol_item_link_fn callback, void* userData,
                                           ol_chat_hook* outHook) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (callback == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        Hook h;
        h.handle = nextHandle_++;
        h.plugin = self.value;
        h.kind = HookKind::Link;
        h.priority = priority;
        h.link = callback;
        h.userData = userData;
        hooks_list_.push_back(h);
        outHook->value = h.handle;
    }
    RefreshActiveHooks();
    return OL_OK;
}

ol_result ChatService::ShowItemLinkTooltip(ol_plugin, uint64_t linkId, int32_t x, int32_t y) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (linkId == 0) return OL_ERR_INVALID_ARG;
    const Backend b = backend();
    if (b.table == nullptr || b.table->showItemLinkTooltip == nullptr) return OL_ERR_UNSUPPORTED;
    return b.table->showItemLinkTooltip(linkId, x, y, b.userData);
}

ol_result ChatService::RegisterCommand(ol_plugin self, const ol_chat_command_desc* desc, ol_chat_hook* outHook) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    outHook->value = 0;
    if (desc->structSize < OL_CHAT_COMMAND_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    ol_chat_command_desc d{};
    std::memcpy(&d, desc, OL_CHAT_COMMAND_DESC_V1_SIZE);
    if (!ValidCommandName(d.name) || d.handler == nullptr || (d.flags & ~OL_CHAT_CMD_OVERRIDE_STOCK) != 0 ||
        (d.help != nullptr && !IsValidUtf8(d.help)))
        return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_list_)
            if (h.kind == HookKind::Command && h.name == d.name) return OL_ERR_CONFLICT;
    }
    const Backend b = backend();
    if (b.table == nullptr || b.table->addCommand == nullptr) return OL_ERR_UNSUPPORTED;
    const int32_t r = b.table->addCommand(d.name, (d.flags & OL_CHAT_CMD_OVERRIDE_STOCK) ? 1 : 0, b.userData);
    if (OL_FAILED(r)) return r;
    {
        std::lock_guard lock(mutex_);
        Hook h;
        h.handle = nextHandle_++;
        h.plugin = self.value;
        h.kind = HookKind::Command;
        h.command = d.handler;
        h.commandFlags = d.flags;
        h.name = d.name;
        h.userData = d.userData;
        hooks_list_.push_back(std::move(h));
        outHook->value = hooks_list_.back().handle;
    }
    RefreshActiveHooks();
    return OL_OK;
}

ol_result ChatService::RemoveHook(ol_plugin self, ol_chat_hook hook) {
    if (!OnThread(OL_THREAD_UI)) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(hook)) return OL_ERR_INVALID_ARG;
    std::string command;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(hooks_list_.begin(), hooks_list_.end(),
                               [&](const Hook& h) { return h.handle == hook.value; });
        if (it == hooks_list_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        if (it->kind == HookKind::Command) command = it->name;
        hooks_list_.erase(it);
    }
    if (!command.empty()) {
        const Backend b = backend();
        if (b.table && b.table->removeCommand) b.table->removeCommand(command.c_str(), b.userData);
    }
    RefreshActiveHooks();
    return OL_OK;
}

void ChatService::OnPluginUnload(ol_plugin plugin) {
    struct Undo {
        uint64_t handle;
        bool isTab;
        uint64_t hostId;
        std::string command;
    };
    std::vector<Undo> undo;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_list_)
            if (h.plugin == plugin.value)
                undo.push_back({h.handle, false, 0, h.kind == HookKind::Command ? h.name : std::string()});
        for (const Tab& t : tabs_)
            if (t.plugin == plugin.value) undo.push_back({t.handle, true, t.hostId, std::string()});
        std::erase_if(hooks_list_, [&](const Hook& h) { return h.plugin == plugin.value; });
        std::erase_if(tabs_, [&](const Tab& t) { return t.plugin == plugin.value; });
    }
    /* Reverse order of creation (api.h rule 8). */
    std::sort(undo.begin(), undo.end(), [](const Undo& a, const Undo& b) { return a.handle > b.handle; });
    const Backend b = backend();
    if (b.table != nullptr) {
        for (const Undo& u : undo) {
            if (u.isTab && b.table->removeTab) b.table->removeTab(u.hostId, b.userData);
            if (!u.command.empty() && b.table->removeCommand) b.table->removeCommand(u.command.c_str(), b.userData);
        }
    }
    RefreshActiveHooks();
}

} // namespace openloader::chat
