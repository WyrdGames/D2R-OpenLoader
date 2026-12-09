/* SPDX-License-Identifier: MIT
 * Fakegame chat sites.
 *
 * The "game" half: exported, non-inlined chat routines (the message log, the
 * outgoing chat path, the chat box, item links and slash commands) that
 * sites/chat/sites.list names for the chat manifest section. Each routine
 * passes through a detour slot, the stand-in for a patched call site, so a
 * host can put its decision points in front of the stock behaviour.
 *
 * The "host" half: when the SDK headers are on the include path, an
 * ol_chat_backend wired to those routines plus a loopback WebSocket
 * transport, and the test controls of chat_site.h.
 */
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#define FG_CHAT_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_CHAT_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own chat records (not SDK types).
struct FgChatLine {
    uint32_t direction; // 1 incoming, 2 outgoing
    uint32_t channel;
    uint32_t type;
    uint32_t color;
    char sender[32];
    char target[32];
    char text[1024];
};

// Detour slots: where a host hooks the chat path. 0 = stock only.
struct FgChatDetours {
    uint32_t (*line)(FgChatLine* line); // 0 pass, 1 text rewritten in place, 2 drop
    void (*input)(uint32_t open, uint32_t channel);
    uint32_t (*link)(uint32_t kind, uint64_t linkId, uint32_t itemType, uint32_t itemId, uint32_t button);
    uint32_t (*command)(const char* name, const char* args); // 0 pass, 1 handled, 2 consume
};

namespace {

// Same values as OL_OK / OL_ERR_NOT_FOUND.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteNotFound = -7;
constexpr uint32_t kLogCapacity = 64;

FgChatDetours g_detours = {nullptr, nullptr, nullptr, nullptr};
FgChatLine g_log[kLogCapacity];
uint32_t g_logCount = 0;
FgChatLine g_wire[kLogCapacity];
uint32_t g_wireCount = 0;
uint32_t g_inputOpen = 0;
uint32_t g_inputChannel = 1;
char g_inputText[256] = {0};

const char* const g_stockCommands[] = {"help", "players", "nopickup", "fps"};

void CopyText(char* dst, size_t cap, const char* src) {
    if (src == nullptr) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void PushLine(FgChatLine* ring, uint32_t* count, const FgChatLine& line) {
    if (*count == kLogCapacity) {
        memmove(ring, ring + 1, sizeof(FgChatLine) * (kLogCapacity - 1));
        --*count;
    }
    ring[(*count)++] = line;
}

bool IsStockCommand(const char* name) {
    for (const char* s : g_stockCommands)
        if (strcmp(s, name) == 0) return true;
    return false;
}

} // namespace

FG_CHAT_SITE int32_t chat_site_post_line(uint32_t type, uint32_t color, const char* text) {
    FgChatLine line;
    memset(&line, 0, sizeof(line));
    line.direction = 1;
    line.channel = 5;
    line.type = type;
    line.color = color;
    CopyText(line.text, sizeof(line.text), text);
    PushLine(g_log, &g_logCount, line);
    return kSiteOk;
}

FG_CHAT_SITE int32_t chat_site_receive_line(uint32_t channel, const char* sender, const char* text) {
    FgChatLine line;
    memset(&line, 0, sizeof(line));
    line.direction = 1;
    line.channel = channel;
    CopyText(line.sender, sizeof(line.sender), sender);
    CopyText(line.text, sizeof(line.text), text);
    if (g_detours.line != nullptr && g_detours.line(&line) == 2) return 1; // dropped
    PushLine(g_log, &g_logCount, line);
    return kSiteOk;
}

FG_CHAT_SITE int32_t chat_site_send_line(uint32_t channel, const char* target, const char* text) {
    FgChatLine line;
    memset(&line, 0, sizeof(line));
    line.direction = 2;
    line.channel = channel;
    CopyText(line.sender, sizeof(line.sender), "Player");
    CopyText(line.target, sizeof(line.target), target);
    CopyText(line.text, sizeof(line.text), text);
    if (g_detours.line != nullptr && g_detours.line(&line) == 2) return 1; // not sent
    PushLine(g_wire, &g_wireCount, line);
    return kSiteOk;
}

FG_CHAT_SITE int32_t chat_site_set_input(uint32_t open, uint32_t channel) {
    g_inputOpen = open ? 1u : 0u;
    g_inputChannel = channel;
    if (!open) g_inputText[0] = '\0';
    if (g_detours.input != nullptr) g_detours.input(g_inputOpen, channel);
    return kSiteOk;
}

FG_CHAT_SITE uint32_t chat_site_link_event(uint32_t kind, uint64_t linkId, uint32_t itemType, uint32_t itemId,
                                           uint32_t button) {
    uint32_t r = 0;
    if (g_detours.link != nullptr) r = g_detours.link(kind, linkId, itemType, itemId, button);
    if (r == 2) return 2; // stock click/hover suppressed
    // Stock behaviour: a click puts the item name in the input box.
    if (kind == 1 && r == 0) CopyText(g_inputText, sizeof(g_inputText), "[linked item]");
    return r;
}

FG_CHAT_SITE int32_t chat_site_command(const char* line) {
    if (line == nullptr || line[0] != '/') return kSiteNotFound;
    char name[40];
    size_t n = 0;
    const char* p = line + 1;
    while (*p != '\0' && *p != ' ' && n + 1 < sizeof(name)) name[n++] = *p++;
    name[n] = '\0';
    while (*p == ' ') ++p;
    if (g_detours.command != nullptr) {
        const uint32_t r = g_detours.command(name, p);
        if (r != 0) return static_cast<int32_t>(r);
    }
    FgChatLine out;
    memset(&out, 0, sizeof(out));
    out.direction = 1;
    if (IsStockCommand(name)) {
        CopyText(out.text, sizeof(out.text), "stock:/");
        CopyText(out.text + 7, sizeof(out.text) - 7, name);
        PushLine(g_log, &g_logCount, out);
        return kSiteOk;
    }
    CopyText(out.text, sizeof(out.text), "unknown command");
    PushLine(g_log, &g_logCount, out);
    return kSiteNotFound;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/chat.h>)
#define FG_CHAT_HOST_HALF 1
#endif
#endif

#if defined(FG_CHAT_HOST_HALF)

#include "chat_site.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fakegame::chat {
namespace {

const ol_chat_core_hooks* g_core = nullptr;
void* g_coreContext = nullptr;
uint32_t g_activeMask = 0;

struct HostTab {
    uint64_t id = 0;
    std::string name;
    std::vector<std::string> lines;
};
std::vector<HostTab> g_tabs;
uint64_t g_nextTab = 100;
std::map<uint32_t, std::vector<std::string>> g_playerLines;
std::vector<std::string> g_commands;
std::string g_lastReply;
uint64_t g_lastTooltip = 0;

/* A host-side sink: the core writes rewrites and replies into it. */
struct HostSink {
    std::string text;
    ol_uix_text_sink view{};
    HostSink() {
        view.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        view.maxBytes = 65536;
        view.context = this;
        view.append = [](void* c, const char* t, size_t n) noexcept -> ol_result {
            auto* s = static_cast<HostSink*>(c);
            if (t == nullptr) return n == 0 ? OL_OK : OL_ERR_INVALID_ARG;
            if (n == OL_TEXT_NUL_TERMINATED) n = strlen(t);
            if (s->text.size() + n > 65536) return OL_ERR_LIMIT;
            s->text.append(t, n);
            return OL_OK;
        };
        view.clear = [](void* c) noexcept -> ol_result {
            static_cast<HostSink*>(c)->text.clear();
            return OL_OK;
        };
        view.length = [](void* c) noexcept -> size_t { return static_cast<HostSink*>(c)->text.size(); };
        view.read = nullptr;
    }
};

uint32_t DetourLine(FgChatLine* line) {
    if (g_core == nullptr || (g_activeMask & 0x1u) == 0 || g_core->message == nullptr) return 0;
    ol_chat_be_message m{};
    m.structSize = sizeof(m);
    m.direction = line->direction;
    m.channel = line->channel;
    m.lineType = line->type;
    m.color = line->color;
    m.senderName = line->sender;
    m.target = line->target;
    m.text = line->text;
    HostSink sink;
    const uint32_t r = g_core->message(&m, &sink.view, g_coreContext);
    if (r == OL_DECIDE_CONSUME) return 2;
    if (r == OL_DECIDE_HANDLED) {
        CopyText(line->text, sizeof(line->text), sink.text.c_str());
        return 1;
    }
    return 0;
}

void DetourInput(uint32_t open, uint32_t channel) {
    if (g_core != nullptr && g_core->inputState != nullptr) g_core->inputState(open, channel, g_coreContext);
}

uint32_t DetourLink(uint32_t kind, uint64_t linkId, uint32_t itemType, uint32_t itemId, uint32_t button) {
    if (g_core == nullptr || (g_activeMask & 0x2u) == 0 || g_core->itemLink == nullptr) return 0;
    return g_core->itemLink(kind, linkId, ol_unit_ref{itemType, itemId}, button, g_coreContext);
}

uint32_t DetourCommand(const char* name, const char* args) {
    if (g_core == nullptr || (g_activeMask & 0x4u) == 0 || g_core->command == nullptr) return 0;
    if (std::find(g_commands.begin(), g_commands.end(), name) == g_commands.end()) return 0;
    HostSink reply;
    const uint32_t r = g_core->command(name, args, &reply.view, g_coreContext);
    g_lastReply = reply.text;
    return r;
}

int32_t OL_CALL BindCore(const ol_chat_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (hooks == nullptr || hooks->structSize < OL_CHAT_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    g_core = hooks;
    g_coreContext = coreContext;
    g_detours.line = DetourLine;
    g_detours.input = DetourInput;
    g_detours.link = DetourLink;
    g_detours.command = DetourCommand;
    return OL_OK;
}
int32_t OL_CALL SetActiveHooks(uint32_t mask, void*) noexcept {
    g_activeMask = mask;
    return OL_OK;
}
int32_t OL_CALL PostLine(uint32_t type, ol_color color, const char* text, void*) noexcept {
    return chat_site_post_line(type, color, text);
}
int32_t OL_CALL SendPlayerLine(uint32_t playerId, uint32_t, const char* text, void*) noexcept {
    try {
        g_playerLines[playerId].push_back(text ? text : "");
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}
int32_t OL_CALL Send(uint32_t channel, const char* target, const char* text, void*) noexcept {
    chat_site_send_line(channel, target, text);
    return OL_OK;
}
int32_t OL_CALL AddTab(const char* name, const char*, uint64_t* outTabId, void*) noexcept {
    try {
        HostTab t;
        t.id = g_nextTab++;
        t.name = name;
        g_tabs.push_back(t);
        *outTabId = t.id;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}
int32_t OL_CALL RemoveTab(uint64_t tabId, void*) noexcept {
    const auto before = g_tabs.size();
    std::erase_if(g_tabs, [&](const HostTab& t) { return t.id == tabId; });
    return g_tabs.size() == before ? OL_ERR_NOT_FOUND : OL_OK;
}
int32_t OL_CALL AppendToTab(uint64_t tabId, uint32_t, ol_color, const char* text, void*) noexcept {
    for (auto& t : g_tabs) {
        if (t.id != tabId) continue;
        try {
            t.lines.push_back(text ? text : "");
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}
int32_t OL_CALL GetInputState(ol_chat_input_state* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    out->open = g_inputOpen;
    out->channel = g_inputChannel;
    out->textLength = static_cast<uint32_t>(strlen(g_inputText));
    return OL_OK;
}
int32_t OL_CALL InsertItemLink(ol_unit_ref item, void*) noexcept {
    std::string link;
    try {
        link = "[item:" + std::to_string(item.type) + ":" + std::to_string(item.id) + "]";
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    const size_t used = strlen(g_inputText);
    if (used + link.size() >= sizeof(g_inputText)) return OL_ERR_LIMIT;
    memcpy(g_inputText + used, link.c_str(), link.size() + 1);
    g_inputOpen = 1;
    return OL_OK;
}
int32_t OL_CALL ShowItemLinkTooltip(uint64_t linkId, int32_t, int32_t, void*) noexcept {
    g_lastTooltip = linkId;
    return OL_OK;
}
int32_t OL_CALL AddCommand(const char* name, int32_t overrideStock, void*) noexcept {
    if (IsStockCommand(name) && !overrideStock) return OL_ERR_CONFLICT;
    if (std::find(g_commands.begin(), g_commands.end(), name) != g_commands.end()) return OL_ERR_CONFLICT;
    try {
        g_commands.push_back(name);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}
int32_t OL_CALL RemoveCommand(const char* name, void*) noexcept {
    const auto before = g_commands.size();
    std::erase(g_commands, std::string(name));
    return g_commands.size() == before ? OL_ERR_NOT_FOUND : OL_OK;
}

/* ---- Loopback transport ------------------------------------------------- */

struct WsConn {
    const ol_chat_ws_events* events = nullptr;
    std::string url;
};
struct WsPending {
    uint64_t connection = 0;
    bool close = false;
    std::vector<uint8_t> data;
    int32_t isText = 0;
    uint32_t code = 0;
    std::string reason;
};

std::mutex g_wsMutex; // never held while an ol_chat_ws_events callback runs
WsKnobs g_knobs;
std::map<uint64_t, WsConn> g_conns;
std::vector<WsRequestSeen> g_requests;
std::vector<uint64_t> g_closedByCore;
uint32_t g_lastCloseCode = 0;
std::vector<WsPending> g_pending;
uint64_t g_nextConn = 7000;

const ol_chat_ws_events* EventsOf(uint64_t connection) {
    std::lock_guard lock(g_wsMutex);
    auto it = g_conns.find(connection);
    return it == g_conns.end() ? nullptr : it->second.events;
}

int32_t OL_CALL WsConnect(const ol_chat_ws_request* request, const ol_chat_ws_events* events, uint64_t* outConnection,
                          void*) noexcept {
    if (request == nullptr || events == nullptr || outConnection == nullptr ||
        request->structSize < OL_CHAT_WS_REQUEST_V1_SIZE)
        return OL_ERR_INVALID_ARG;
    uint64_t id = 0;
    bool openNow = false;
    void (*during)(void*) = nullptr;
    void* duringContext = nullptr;
    try {
        std::lock_guard lock(g_wsMutex);
        if (g_knobs.connectResult < 0) return g_knobs.connectResult;
        id = g_nextConn++;
        g_conns[id] = WsConn{events, request->url};
        WsRequestSeen seen;
        seen.url = request->url;
        seen.flags = request->flags;
        seen.headerCount = request->headerCount;
        seen.pingIntervalMs = request->pingIntervalMs;
        seen.maxMessageBytes = request->maxMessageBytes;
        seen.connectTimeoutMs = request->connectTimeoutMs;
        seen.connection = id;
        g_requests.push_back(seen);
        openNow = g_knobs.openInsideConnect;
        during = g_knobs.duringConnect;
        duringContext = g_knobs.duringConnectContext;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    if (during) during(duringContext);
    if (openNow) events->opened(id, "", events->coreContext); // before *outConnection is known
    *outConnection = id;
    return OL_OK;
}

int32_t OL_CALL WsSend(uint64_t connection, const void* data, size_t size, int32_t isText, void*) noexcept {
    try {
        std::lock_guard lock(g_wsMutex);
        if (g_conns.find(connection) == g_conns.end()) return OL_ERR_NOT_FOUND;
        if (!g_knobs.echo) return OL_OK;
        WsPending p;
        p.connection = connection;
        const auto* b = static_cast<const uint8_t*>(data);
        if (size) p.data.assign(b, b + size);
        p.isText = isText;
        g_pending.push_back(std::move(p));
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

int32_t OL_CALL WsClose(uint64_t connection, uint32_t code, const char* reason, void*) noexcept {
    try {
        std::lock_guard lock(g_wsMutex);
        g_closedByCore.push_back(connection);
        g_lastCloseCode = code;
        if (g_conns.find(connection) == g_conns.end()) return OL_ERR_NOT_FOUND;
        WsPending p;
        p.connection = connection;
        p.close = true;
        p.code = code;
        p.reason = reason ? reason : "";
        g_pending.push_back(std::move(p));
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

int32_t OL_CALL WsGetTlsVerified(uint64_t connection, int32_t* outVerified, void*) noexcept {
    if (outVerified == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(g_wsMutex);
    auto it = g_conns.find(connection);
    if (it == g_conns.end()) return OL_ERR_NOT_FOUND;
    *outVerified = (it->second.url.rfind("wss://", 0) == 0 && g_knobs.tlsVerified) ? 1 : 0;
    return OL_OK;
}

ol_chat_backend MakeBackend(bool transport) {
    ol_chat_backend b{};
    b.structSize = OL_CHAT_BACKEND_V1_SIZE;
    b.bindCore = BindCore;
    b.setActiveHooks = SetActiveHooks;
    b.postLine = PostLine;
    b.sendPlayerLine = SendPlayerLine;
    b.send = Send;
    b.addTab = AddTab;
    b.removeTab = RemoveTab;
    b.appendToTab = AppendToTab;
    b.getInputState = GetInputState;
    b.insertItemLink = InsertItemLink;
    b.showItemLinkTooltip = ShowItemLinkTooltip;
    b.addCommand = AddCommand;
    b.removeCommand = RemoveCommand;
    if (transport) {
        b.wsConnect = WsConnect;
        b.wsSend = WsSend;
        b.wsClose = WsClose;
        b.wsGetTlsVerified = WsGetTlsVerified;
    }
    return b;
}

ol_chat_backend g_backend = MakeBackend(true);
ol_chat_backend g_backendNoTransport = MakeBackend(false);

std::vector<std::string> Texts(const FgChatLine* ring, uint32_t count) {
    std::vector<std::string> out;
    for (uint32_t i = 0; i < count; ++i) out.emplace_back(ring[i].text);
    return out;
}

} // namespace

const ol_chat_backend* Backend() { return &g_backend; }
const ol_chat_backend* BackendWithoutTransport() { return &g_backendNoTransport; }

void Reset() {
    g_core = nullptr;
    g_coreContext = nullptr;
    g_activeMask = 0;
    g_detours = FgChatDetours{nullptr, nullptr, nullptr, nullptr};
    g_logCount = 0;
    g_wireCount = 0;
    g_inputOpen = 0;
    g_inputChannel = 1;
    g_inputText[0] = '\0';
    g_tabs.clear();
    g_playerLines.clear();
    g_commands.clear();
    g_lastReply.clear();
    g_lastTooltip = 0;
    g_backend = MakeBackend(true);
    std::lock_guard lock(g_wsMutex);
    g_knobs = WsKnobs{};
    g_conns.clear();
    g_requests.clear();
    g_closedByCore.clear();
    g_lastCloseCode = 0;
    g_pending.clear();
}

int32_t Receive(uint32_t channel, const char* sender, const char* text) {
    return chat_site_receive_line(channel, sender, text);
}
int32_t Type(uint32_t channel, const char* target, const char* text) { return chat_site_send_line(channel, target, text); }
void SetInput(uint32_t open, uint32_t channel) { chat_site_set_input(open, channel); }
uint32_t Link(uint32_t kind, uint64_t linkId, uint32_t itemType, uint32_t itemId, uint32_t button) {
    return chat_site_link_event(kind, linkId, itemType, itemId, button);
}
int32_t Command(const char* line) { return chat_site_command(line); }

std::vector<std::string> LogTexts() { return Texts(g_log, g_logCount); }
std::vector<std::string> WireTexts() { return Texts(g_wire, g_wireCount); }
std::vector<std::string> TabTexts(uint64_t hostTabId) {
    for (const auto& t : g_tabs)
        if (t.id == hostTabId) return t.lines;
    return {};
}
std::vector<uint64_t> TabIds() {
    std::vector<uint64_t> ids;
    for (const auto& t : g_tabs) ids.push_back(t.id);
    return ids;
}
std::vector<std::string> PlayerLines(uint32_t playerId) {
    auto it = g_playerLines.find(playerId);
    return it == g_playerLines.end() ? std::vector<std::string>{} : it->second;
}
std::string InputText() { return g_inputText; }
std::string LastCommandReply() { return g_lastReply; }
uint64_t LastTooltipLink() { return g_lastTooltip; }
uint32_t ActiveHookMask() { return g_activeMask; }
std::vector<std::string> Commands() { return g_commands; }

void SetWsKnobs(const WsKnobs& knobs) {
    {
        std::lock_guard lock(g_wsMutex);
        g_knobs = knobs;
    }
    g_backend.wsGetTlsVerified = knobs.tlsSlot ? WsGetTlsVerified : nullptr;
}
std::vector<WsRequestSeen> WsRequests() {
    std::lock_guard lock(g_wsMutex);
    return g_requests;
}
std::vector<uint64_t> WsClosedByCore() {
    std::lock_guard lock(g_wsMutex);
    return g_closedByCore;
}
uint32_t WsLastCloseCode() {
    std::lock_guard lock(g_wsMutex);
    return g_lastCloseCode;
}
void WsOpen(uint64_t connection, const char* subprotocol) {
    if (const auto* e = EventsOf(connection)) e->opened(connection, subprotocol, e->coreContext);
}
void WsServerMessage(uint64_t connection, const void* data, size_t size, int32_t isText) {
    if (const auto* e = EventsOf(connection)) e->message(connection, data, size, isText, e->coreContext);
}
void WsServerClose(uint64_t connection, uint32_t code, const char* reason, int32_t result) {
    const auto* e = EventsOf(connection);
    {
        std::lock_guard lock(g_wsMutex);
        g_conns.erase(connection);
    }
    if (e) e->closed(connection, code, reason, result, e->coreContext);
}
size_t WsPump() {
    std::vector<WsPending> batch;
    {
        std::lock_guard lock(g_wsMutex);
        batch.swap(g_pending);
    }
    for (const auto& p : batch) {
        if (p.close) {
            WsServerClose(p.connection, p.code, p.reason.c_str(), OL_OK);
        } else {
            WsServerMessage(p.connection, p.data.data(), p.data.size(), p.isText);
        }
    }
    return batch.size();
}

} // namespace fakegame::chat

#endif // FG_CHAT_HOST_HALF
