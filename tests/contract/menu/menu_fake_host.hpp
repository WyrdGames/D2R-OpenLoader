/* SPDX-License-Identifier: MIT */
// A clean-room fake host for the openloader-menu suite: core, UI, UI-ext, net and localization tables over plain records.
#pragma once

#include <openloader/api.h>
#include <openloader/client/ui_ext.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace menu_test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void check(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}

#define CHECK(expr) ::menu_test::check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(a, b) ::menu_test::check((a) == (b), #a " == " #b, __FILE__, __LINE__)

struct Case {
    const char* name;
    void (*fn)();
};

template <size_t N>
int runCases(const Case (&cases)[N], int argc, char** argv) {
    int ran = 0;
    for (const Case& c : cases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        c.fn();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "no such case: %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    std::printf("%d case(s), %d check(s), %d failure(s)\n", ran, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

inline constexpr ol_plugin kSelf {42};

struct Op {
    uint32_t kind = 0;
    std::string path, parent, value;
    ol_rect rect {};
};

struct Patch {
    std::string layout;
    uint32_t flags = 0;
    std::vector<Op> ops;
};

struct Listener {
    uint32_t mask = 0;
    std::string panel, pattern;
    ol_uix_widget_fn fn = nullptr;
    void* userData = nullptr;
};

struct Panel {
    std::string name;
    bool own = false;
    bool visible = false;
    uint32_t flags = 0;
    std::string layoutPath;
};

struct Widget {
    uint64_t panel = 0;
    std::string path;
    std::string text;
};

struct Subscription {
    uint32_t eventId = 0;
    uint32_t deliverOn = 0;
    ol_event_fn fn = nullptr;
    void* userData = nullptr;
};

struct Page {
    std::string title;
    std::vector<std::string> keys;
};

struct Host {
    bool uiAvailable = true;
    bool uiExtAvailable = true;
    bool netAvailable = true;
    bool locAvailable = true;
    ol_result patchResult = OL_OK;
    ol_result joinResult = OL_OK;
    bool dialogDeclaresWidgets = true;
    uint32_t phase = OL_PHASE_ATTACH;
    uint64_t modes = 0;
    uint32_t threadMask = OL_THREAD_GAME | OL_THREAD_UI;
    uint64_t nextId = 1000;

    std::vector<std::pair<int32_t, std::string>> logs;
    std::map<uint64_t, Subscription> subs;
    std::vector<std::pair<ol_task_fn, void*>> tasks;
    std::map<std::string, uint32_t> eventIds;
    std::vector<uint32_t> emitted;
    std::map<std::string, std::string> configStrings;
    std::map<std::string, bool> configBools;
    std::vector<std::string> commands;

    std::map<uint64_t, Panel> panels;
    std::map<uint64_t, Widget> widgets;
    std::vector<std::pair<uint64_t, int32_t>> visibility;
    std::map<uint64_t, Patch> patches;
    size_t patchAttempts = 0;
    std::map<uint64_t, Listener> listeners;
    std::map<uint64_t, Page> pages;
    std::vector<uint64_t> openedPages;

    std::vector<ol_direct_join_request> joinRequests;
    std::vector<std::string> joinHosts;
    uint32_t joinState = OL_JOIN_IDLE;
    int leaves = 0;

    std::map<uint64_t, std::vector<std::pair<std::string, std::string>>> batches;
    std::map<std::string, std::string> translations;

    uint64_t Id() { return nextId++; }
    uint64_t AddStockPanel(const std::string& name) {
        uint64_t id = Id();
        panels[id] = Panel {name, false, false, 0, {}};
        return id;
    }
    size_t LogsAtLeast(int32_t level) const {
        size_t n = 0;
        for (const auto& l : logs) n += l.first >= level ? 1u : 0u;
        return n;
    }
    size_t OwnPanels() const {
        size_t n = 0;
        for (const auto& p : panels) n += p.second.own ? 1u : 0u;
        return n;
    }
};

inline Host g;

inline ol_result Ok() { return OL_OK; }
inline ol_result Fail(int32_t code) { return static_cast<ol_result>(code); }

inline std::string Text(const char* buffer, size_t capacity) { return std::string(buffer, strnlen(buffer, capacity)); }

inline ol_result CopyOut(const std::string& text, char* buffer, size_t capacity, size_t* outLength) {
    if (outLength != nullptr) *outLength = text.size();
    if (capacity < text.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return OL_OK;
}

// '*' matches one path segment.
inline bool MatchPattern(std::string_view pattern, std::string_view path) {
    while (true) {
        size_t ps = pattern.find('/');
        size_t ws = path.find('/');
        std::string_view p = pattern.substr(0, ps);
        std::string_view w = path.substr(0, ws);
        if (p != "*" && p != w) return false;
        if (ps == std::string_view::npos || ws == std::string_view::npos) return ps == ws;
        pattern.remove_prefix(ps + 1);
        path.remove_prefix(ws + 1);
    }
}

// ---- core ---------------------------------------------------------------------------

inline ol_result OL_CALL cGetLastDetail(ol_plugin, ol_detail*) noexcept { return OL_ERR_NOT_FOUND; }
inline ol_result OL_CALL cGetCapabilities(ol_plugin, uint64_t* out) noexcept {
    *out = OL_CAP_UI | OL_CAP_LOCALIZATION | (g.uiExtAvailable ? OL_CAP_UI_EXT : 0) |
           (g.netAvailable ? (OL_CAP_DIRECT_JOIN | OL_CAP_NET_CHANNEL) : 0);
    return OL_OK;
}
inline ol_result OL_CALL cGetPhase(ol_plugin, uint32_t* out) noexcept {
    *out = g.phase;
    return OL_OK;
}
inline void OL_CALL cLog(ol_plugin, int32_t level, const char* text) noexcept { g.logs.emplace_back(level, text); }

inline const ol_ui_api* UiTable();
inline const ol_ui_ext_api* UiExtTable();
inline const ol_net_api* NetTable();
inline const ol_localization_api* LocTable();

inline ol_result OL_CALL cQueryService(ol_plugin, uint32_t id, uint32_t, const void** out) noexcept {
    *out = nullptr;
    switch (id) {
    case OL_SERVICE_UI:
        if (!g.uiAvailable) return OL_ERR_UNSUPPORTED;
        *out = UiTable();
        return OL_OK;
    case OL_SERVICE_UI_EXT:
        if (!g.uiExtAvailable) return OL_ERR_NOT_FOUND;
        *out = UiExtTable();
        return OL_OK;
    case OL_SERVICE_NET:
        if (!g.netAvailable) return OL_ERR_UNSUPPORTED;
        *out = NetTable();
        return OL_OK;
    case OL_SERVICE_LOCALIZATION:
        if (!g.locAvailable) return OL_ERR_UNSUPPORTED;
        *out = LocTable();
        return OL_OK;
    default: return OL_ERR_NOT_FOUND;
    }
}
inline ol_result OL_CALL cSubscribe(ol_plugin, uint32_t eventId, uint32_t deliverOn, int32_t, ol_event_fn fn, void* ud,
                                    ol_subscription* out) noexcept {
    uint64_t id = g.Id();
    g.subs[id] = Subscription {eventId, deliverOn, fn, ud};
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL cUnsubscribe(ol_plugin, ol_subscription s) noexcept {
    return g.subs.erase(s.value) == 1 ? Ok() : Fail(OL_ERR_STALE_HANDLE);
}
inline ol_result OL_CALL cRegisterEvent(ol_plugin, const char* name, uint32_t* out) noexcept {
    auto it = g.eventIds.find(name);
    if (it == g.eventIds.end()) it = g.eventIds.emplace(name, OL_EVENT_CUSTOM_FIRST + static_cast<uint32_t>(g.eventIds.size())).first;
    *out = it->second;
    return OL_OK;
}
inline ol_result OL_CALL cEmitEvent(ol_plugin, uint32_t id, const void*, uint32_t) noexcept {
    g.emitted.push_back(id);
    return OL_OK;
}
inline uint32_t OL_CALL cCurrentThread(ol_plugin) noexcept { return g.threadMask; }
inline ol_result OL_CALL cPostTask(ol_plugin, uint32_t, ol_task_fn task, void* ctx) noexcept {
    g.tasks.emplace_back(task, ctx);
    return OL_OK;
}
inline ol_result OL_CALL cConfigGetBool(ol_plugin, uint32_t, const char* key, int32_t* out) noexcept {
    auto it = g.configBools.find(key);
    if (it == g.configBools.end()) return g.configStrings.count(key) ? Fail(OL_ERR_TYPE_MISMATCH) : Fail(OL_ERR_NOT_FOUND);
    *out = it->second ? 1 : 0;
    return OL_OK;
}
inline ol_result OL_CALL cConfigGetString(ol_plugin, uint32_t, const char* key, char* buffer, size_t capacity,
                                          size_t* outLength) noexcept {
    auto it = g.configStrings.find(key);
    if (it == g.configStrings.end()) return g.configBools.count(key) ? Fail(OL_ERR_TYPE_MISMATCH) : Fail(OL_ERR_NOT_FOUND);
    return CopyOut(it->second, buffer, capacity, outLength);
}
inline ol_result OL_CALL cConfigSetString(ol_plugin, const char* key, const char* value) noexcept {
    g.configStrings[key] = value;
    return OL_OK;
}
inline ol_result OL_CALL cRunCommand(ol_plugin, const char* line, char* buffer, size_t capacity, size_t* outLength) noexcept {
    g.commands.emplace_back(line);
    return CopyOut("ok", buffer, capacity, outLength);
}

inline const ol_core_api* CoreTable() {
    static ol_core_api t = [] {
        ol_core_api c {};
        c.structSize = sizeof(c);
        c.version = OL_API_VERSION;
        c.getLastDetail = cGetLastDetail;
        c.getCapabilities = cGetCapabilities;
        c.getPhase = cGetPhase;
        c.log = cLog;
        c.queryService = cQueryService;
        c.subscribe = cSubscribe;
        c.unsubscribe = cUnsubscribe;
        c.registerEvent = cRegisterEvent;
        c.emitEvent = cEmitEvent;
        c.currentThread = cCurrentThread;
        c.postTask = cPostTask;
        c.configGetBool = cConfigGetBool;
        c.configGetString = cConfigGetString;
        c.configSetString = cConfigSetString;
        c.runCommand = cRunCommand;
        return c;
    }();
    return &t;
}

// ---- UI -----------------------------------------------------------------------------

inline ol_result OL_CALL uFindPanel(ol_plugin, const char* name, ol_panel* out) noexcept {
    for (const auto& p : g.panels) {
        if (p.second.name == name) {
            out->value = p.first;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}
inline ol_result OL_CALL uCreatePanel(ol_plugin, const ol_panel_desc* desc, ol_panel* out) noexcept {
    uint64_t id = g.Id();
    g.panels[id] = Panel {desc->name, true, (desc->flags & OL_PANEL_FLAG_START_HIDDEN) == 0, desc->flags,
                          desc->layoutPath != nullptr ? desc->layoutPath : ""};
    if (g.dialogDeclaresWidgets) {
        for (const char* path : {"Title", "Address", "Status", "Join", "Cancel"}) g.widgets[g.Id()] = Widget {id, path, {}};
    }
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL uDestroyPanel(ol_plugin, ol_panel panel) noexcept {
    auto it = g.panels.find(panel.value);
    if (it == g.panels.end() || !it->second.own) return OL_ERR_STALE_HANDLE;
    g.panels.erase(it);
    for (auto w = g.widgets.begin(); w != g.widgets.end();) w = w->second.panel == panel.value ? g.widgets.erase(w) : std::next(w);
    return OL_OK;
}
inline ol_result OL_CALL uSetPanelVisible(ol_plugin, ol_panel panel, int32_t visible) noexcept {
    auto it = g.panels.find(panel.value);
    if (it == g.panels.end()) return OL_ERR_STALE_HANDLE;
    it->second.visible = visible != 0;
    g.visibility.emplace_back(panel.value, visible);
    return OL_OK;
}
inline ol_result OL_CALL uFindWidget(ol_plugin, ol_panel panel, const char* path, ol_widget* out) noexcept {
    for (const auto& w : g.widgets) {
        if (w.second.panel == panel.value && w.second.path == path) {
            out->value = w.first;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}
inline ol_result OL_CALL uGetWidgetText(ol_plugin, ol_widget widget, char* buffer, size_t capacity, size_t* outLength) noexcept {
    auto it = g.widgets.find(widget.value);
    if (it == g.widgets.end()) return OL_ERR_STALE_HANDLE;
    return CopyOut(it->second.text, buffer, capacity, outLength);
}
inline ol_result OL_CALL uSetWidgetText(ol_plugin, ol_widget widget, const char* text) noexcept {
    auto it = g.widgets.find(widget.value);
    if (it == g.widgets.end()) return OL_ERR_STALE_HANDLE;
    it->second.text = text;
    return OL_OK;
}
inline ol_result OL_CALL uGetUiModes(ol_plugin, uint64_t* out) noexcept {
    *out = g.modes;
    return OL_OK;
}

inline const ol_ui_api* UiTable() {
    static ol_ui_api t = [] {
        ol_ui_api u {};
        u.structSize = sizeof(u);
        u.version = OL_UI_VERSION;
        u.findPanel = uFindPanel;
        u.createPanel = uCreatePanel;
        u.destroyPanel = uDestroyPanel;
        u.setPanelVisible = uSetPanelVisible;
        u.findWidget = uFindWidget;
        u.getWidgetText = uGetWidgetText;
        u.setWidgetText = uSetWidgetText;
        u.getUiModes = uGetUiModes;
        return u;
    }();
    return &t;
}

// ---- UI-ext -------------------------------------------------------------------------

inline ol_result OL_CALL xRegisterLayoutPatch(ol_plugin, const ol_uix_layout_patch_desc* desc, ol_layout_patch* out) noexcept {
    ++g.patchAttempts;
    if (OL_FAILED(g.patchResult)) return g.patchResult;
    Patch p;
    p.layout = desc->layout;
    p.flags = desc->flags;
    const auto* base = reinterpret_cast<const uint8_t*>(desc->ops);
    for (uint32_t i = 0; i < desc->opCount; ++i) {
        const auto* op = reinterpret_cast<const ol_uix_patch_op*>(base + static_cast<size_t>(i) * desc->ops[0].structSize);
        p.ops.push_back(Op {op->kind, op->path ? op->path : "", op->parent ? op->parent : "", op->value ? op->value : "", op->rect});
    }
    uint64_t id = g.Id();
    g.patches[id] = std::move(p);
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL xRemoveLayoutPatch(ol_plugin, ol_layout_patch patch) noexcept {
    return g.patches.erase(patch.value) == 1 ? Ok() : Fail(OL_ERR_STALE_HANDLE);
}
inline ol_result OL_CALL xAddWidgetListener(ol_plugin, const ol_uix_widget_listener_desc* desc, ol_widget_listener* out) noexcept {
    uint64_t id = g.Id();
    g.listeners[id] = Listener {desc->eventMask, desc->panel ? desc->panel : "", desc->pathPattern ? desc->pathPattern : "",
                                desc->callback, desc->userData};
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL xRemoveWidgetListener(ol_plugin, ol_widget_listener listener) noexcept {
    return g.listeners.erase(listener.value) == 1 ? Ok() : Fail(OL_ERR_STALE_HANDLE);
}
inline ol_result OL_CALL xRegisterSettingsPage(ol_plugin, const ol_uix_settings_page_desc* desc, ol_settings_page* out) noexcept {
    Page page;
    page.title = desc->title ? desc->title : "";
    const auto* base = reinterpret_cast<const uint8_t*>(desc->settings);
    for (uint32_t i = 0; i < desc->settingCount; ++i) {
        const auto* s = reinterpret_cast<const ol_uix_setting_desc*>(base + static_cast<size_t>(i) * desc->settings[0].structSize);
        if (s->key != nullptr) page.keys.emplace_back(s->key);
    }
    uint64_t id = g.Id();
    g.pages[id] = std::move(page);
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL xRemoveSettingsPage(ol_plugin, ol_settings_page page) noexcept {
    return g.pages.erase(page.value) == 1 ? Ok() : Fail(OL_ERR_STALE_HANDLE);
}
inline ol_result OL_CALL xOpenSettingsPage(ol_plugin, ol_settings_page page) noexcept {
    if (g.pages.count(page.value) == 0) return OL_ERR_STALE_HANDLE;
    g.openedPages.push_back(page.value);
    return OL_OK;
}

inline const ol_ui_ext_api* UiExtTable() {
    static ol_ui_ext_api t = [] {
        ol_ui_ext_api x {};
        x.structSize = sizeof(x);
        x.version = OL_UI_EXT_VERSION;
        x.registerLayoutPatch = xRegisterLayoutPatch;
        x.removeLayoutPatch = xRemoveLayoutPatch;
        x.addWidgetListener = xAddWidgetListener;
        x.removeWidgetListener = xRemoveWidgetListener;
        x.registerSettingsPage = xRegisterSettingsPage;
        x.removeSettingsPage = xRemoveSettingsPage;
        x.openSettingsPage = xOpenSettingsPage;
        return x;
    }();
    return &t;
}

// ---- net ----------------------------------------------------------------------------

inline ol_result OL_CALL nRequestDirectJoin(ol_plugin, const ol_direct_join_request* request) noexcept {
    g.joinRequests.push_back(*request);
    g.joinHosts.emplace_back(request->host);
    if (OL_SUCCEEDED(g.joinResult)) g.joinState = OL_JOIN_CONNECTING;
    return g.joinResult;
}
inline ol_result OL_CALL nLeave(ol_plugin) noexcept {
    ++g.leaves;
    g.joinState = OL_JOIN_LEAVING;
    return OL_OK;
}
inline ol_result OL_CALL nGetJoinStatus(ol_plugin, ol_join_status* out) noexcept {
    *out = {};
    out->structSize = sizeof(*out);
    out->state = g.joinState;
    return OL_OK;
}

inline const ol_net_api* NetTable() {
    static ol_net_api t = [] {
        ol_net_api n {};
        n.structSize = OL_NET_API_V1_SIZE;
        n.version = OL_NET_VERSION;
        n.requestDirectJoin = nRequestDirectJoin;
        n.leave = nLeave;
        n.getJoinStatus = nGetJoinStatus;
        return n;
    }();
    return &t;
}

// ---- localization -------------------------------------------------------------------

inline ol_result OL_CALL lGetStringByKey(ol_plugin, const char* key, const char*, char* buffer, size_t capacity,
                                         size_t* outLength) noexcept {
    auto t = g.translations.find(key);
    if (t != g.translations.end()) return CopyOut(t->second, buffer, capacity, outLength);
    for (const auto& b : g.batches) {
        for (const auto& e : b.second) {
            if (e.first == key) return CopyOut(e.second, buffer, capacity, outLength);
        }
    }
    return CopyOut(key, buffer, capacity, outLength);
}
inline ol_result OL_CALL lRegisterStrings(ol_plugin, const ol_string_entry* entries, uint32_t count, uint32_t*,
                                          ol_string_batch* out) noexcept {
    std::vector<std::pair<std::string, std::string>> batch;
    const auto* base = reinterpret_cast<const uint8_t*>(entries);
    for (uint32_t i = 0; i < count; ++i) {
        const auto* e = reinterpret_cast<const ol_string_entry*>(base + static_cast<size_t>(i) * entries[0].structSize);
        batch.emplace_back(e->key, e->text);
    }
    uint64_t id = g.Id();
    g.batches[id] = std::move(batch);
    out->value = id;
    return OL_OK;
}
inline ol_result OL_CALL lUnregisterStrings(ol_plugin, ol_string_batch batch) noexcept {
    return g.batches.erase(batch.value) == 1 ? Ok() : Fail(OL_ERR_STALE_HANDLE);
}

inline const ol_localization_api* LocTable() {
    static ol_localization_api t = [] {
        ol_localization_api l {};
        l.structSize = sizeof(l);
        l.version = OL_LOCALIZATION_VERSION;
        l.getStringByKey = lGetStringByKey;
        l.registerStrings = lRegisterStrings;
        l.unregisterStrings = lUnregisterStrings;
        return l;
    }();
    return &t;
}

} // namespace menu_test
