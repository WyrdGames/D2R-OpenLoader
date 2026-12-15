/* SPDX-License-Identifier: MIT
 * Contract tests for the UI-ext service (ol_ui_ext_api, client v1.1).
 *
 * Gap IDs: UI-01 (child layouts on stock panels), UI-03 (layout patches,
 * priority merge, all-or-nothing, rollback), UI-04 (widget setters, tabs,
 * hit-test of every widget, widget path), UI-06 (image updates, image
 * regions), UI-07 (the extended draw table), UI-08 (overlay layers, order,
 * user visibility), UI-09 (settings pages), UI-10 (limits), UI-11 (hover
 * blocking panel flags), UI-15 (widget listeners), TT-06 (hover-text
 * providers). Also: caller structSize truncation and array stride, graceful
 * degradation, a host that calls the core hooks inline from inside backend
 * calls, plugin callbacks that call back into the table, plugin unload and
 * the UI-thread rule. CHECK is always active (no assert), so -O2 -DNDEBUG
 * runs every check.
 *
 * Run with no argument for every case, or with one case name.
 */
#include <openloader/ui_ext/ui_ext_service.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// The fakegame site's host half (tests/fakegame/sites/stash_ui/ui_ext_site.cpp).
extern "C" const ol_ui_ext_backend ol_fakegame_ui_ext_backend;
extern "C" uint32_t ol_fakegame_ui_ext_event_mask() noexcept;
extern "C" int32_t ol_fakegame_ui_ext_hover_hooks() noexcept;
extern "C" void ol_fakegame_ui_ext_click(int32_t x, int32_t y) noexcept;

namespace {

int g_failed = 0;
int g_checks = 0;

void check(bool cond, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}
#define CHECK(cond) check((cond), #cond, __FILE__, __LINE__)

using namespace openloader::ui_ext;

constexpr ol_plugin kPluginA {11};
constexpr ol_plugin kPluginB {22};

// ---- a controllable host ------------------------------------------------------------

struct HostOp {
    uint32_t kind;
    std::string path, parent, property, value;
};

struct HostSetting {
    uint32_t kind;
    std::string key;
    std::vector<std::string> choices;
    std::string defaultValue;
};

struct FakeHost {
    const ol_ui_ext_core_hooks* hooks = nullptr;
    void* core = nullptr;
    ol_uix_limits limits {};
    bool limitsOk = true;
    std::set<uint32_t> stockPanels {OL_STOCK_PANEL_INVENTORY, OL_STOCK_PANEL_STASH, OL_STOCK_PANEL_MERCENARY,
                                    OL_STOCK_PANEL_OPTIONS};
    uint64_t nextPanel = 1000;
    std::vector<std::string> childNames;
    std::vector<std::string> childAnchors;
    int32_t failAttach = 0;
    // layout -> the op list the host built last
    std::map<std::string, std::vector<HostOp>> layoutOps;
    int setLayoutCalls = 0;
    int32_t failSetLayout = 0;
    // Called from inside setLayoutOps (re-entrancy probe).
    void (*onSetLayout)() = nullptr;
    std::map<uint64_t, float> opacity, scale;
    std::map<uint64_t, uint32_t> frame, selectedTab;
    std::map<uint64_t, std::map<uint32_t, int32_t>> tabEnabled;
    std::vector<uint64_t> hits {9001, 9002, 9003};
    std::map<uint64_t, std::string> paths {{9001, "Root/Gold"}, {9002, "Root/Grid"}, {9003, "Root"}};
    std::map<uint64_t, std::pair<uint32_t, uint32_t>> panelFlags; // flags, mask
    uint32_t eventMask = 0;
    int32_t hoverHooks = 0;
    int maskCalls = 0;
    struct Placement {
        uint32_t layer;
        int32_t z;
        uint64_t anchor;
    };
    std::map<uint64_t, Placement> placements;
    std::map<uint64_t, std::vector<uint32_t>> images;
    std::map<uint64_t, std::string> pageTitles;
    std::map<uint64_t, std::vector<HostSetting>> pages;
    uint64_t openedPage = 0;
    int pageRemovals = 0;
    int drawCalls = 0;
};

FakeHost g_host;

const std::set<std::string> kStockWidgets {"Root", "Root/Gold", "Root/Grid", "Root/Close", "Root/Tabs"};

int32_t OL_CALL hBindCore(const ol_ui_ext_core_hooks* hooks, void* core, void*) noexcept {
    g_host.hooks = hooks;
    g_host.core = core;
    return OL_OK;
}
int32_t OL_CALL hGetLimits(ol_uix_limits* out, void*) noexcept {
    if (!g_host.limitsOk) return OL_ERR_UNSUPPORTED;
    *out = g_host.limits;
    return OL_OK;
}
int32_t OL_CALL hAttachChild(const ol_uix_child_layout_desc* d, ol_ui_panel_id* out, void*) noexcept {
    if (g_host.failAttach != 0) return g_host.failAttach;
    g_host.childNames.emplace_back(d->name);
    g_host.childAnchors.emplace_back(d->anchor != nullptr ? d->anchor : "<root>");
    *out = g_host.nextPanel++;
    return OL_OK;
}
int32_t OL_CALL hGetStockPanel(uint32_t p, ol_ui_panel_id* out, void*) noexcept {
    if (g_host.stockPanels.count(p) == 0) return OL_ERR_NOT_FOUND;
    *out = 500 + p;
    return OL_OK;
}
int32_t OL_CALL hSetLayoutOps(const char* layout, const ol_uix_patch_op* ops, uint32_t count, uint32_t* failed,
                              void*) noexcept {
    ++g_host.setLayoutCalls;
    if (g_host.onSetLayout != nullptr) g_host.onSetLayout();
    if (g_host.failSetLayout != 0) return g_host.failSetLayout;
    std::set<std::string> tree = kStockWidgets;
    std::vector<HostOp> built;
    uint32_t miss = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const ol_uix_patch_op& op = ops[i];
        HostOp h {op.kind, op.path, op.parent ? op.parent : "", op.property ? op.property : "", op.value ? op.value : ""};
        built.push_back(h);
        if (op.kind == OL_PATCH_OP_ADD) {
            if (tree.count(h.parent) == 0) { ++miss; continue; }
            tree.insert(h.path);
        } else if (tree.count(h.path) == 0) {
            ++miss;
        } else if (op.kind == OL_PATCH_OP_REMOVE) {
            tree.erase(h.path);
        }
    }
    g_host.layoutOps[layout] = built;
    *failed = miss;
    return OL_OK;
}
int32_t OL_CALL hOpacity(uint64_t w, float v, void*) noexcept { g_host.opacity[w] = v; return OL_OK; }
int32_t OL_CALL hScale(uint64_t w, float v, void*) noexcept { g_host.scale[w] = v; return OL_OK; }
int32_t OL_CALL hFrame(uint64_t w, uint32_t f, void*) noexcept { g_host.frame[w] = f; return OL_OK; }
int32_t OL_CALL hSelectTab(uint64_t w, uint32_t i, void*) noexcept {
    if (i >= 4) return OL_ERR_INVALID_ARG;
    g_host.selectedTab[w] = i;
    return OL_OK;
}
int32_t OL_CALL hTabEnabled(uint64_t w, uint32_t i, int32_t e, void*) noexcept { g_host.tabEnabled[w][i] = e; return OL_OK; }
int32_t OL_CALL hSelectedTab(uint64_t w, uint32_t* out, void*) noexcept { *out = g_host.selectedTab[w]; return OL_OK; }
int32_t OL_CALL hHitTestAll(int32_t x, int32_t, uint64_t* out, uint32_t cap, uint32_t* count, void*) noexcept {
    const std::vector<uint64_t> hits = x < 0 ? std::vector<uint64_t> {} : g_host.hits;
    *count = static_cast<uint32_t>(hits.size());
    for (uint32_t i = 0; i < cap && i < hits.size(); ++i) out[i] = hits[i];
    return hits.size() > cap ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}
int32_t OL_CALL hWidgetPath(uint64_t w, char* buf, size_t cap, size_t* len, void*) noexcept {
    auto it = g_host.paths.find(w);
    if (it == g_host.paths.end()) return OL_ERR_NOT_FOUND;
    *len = it->second.size();
    if (cap < it->second.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, it->second.c_str(), it->second.size() + 1);
    return OL_OK;
}
int32_t OL_CALL hPanelFlags(ol_ui_panel_id p, uint32_t flags, uint32_t mask, void*) noexcept {
    g_host.panelFlags[p] = {flags, mask};
    return OL_OK;
}
int32_t OL_CALL hEventMask(uint32_t mask, int32_t hover, void*) noexcept {
    g_host.eventMask = mask;
    g_host.hoverHooks = hover;
    ++g_host.maskCalls;
    return OL_OK;
}
void OL_CALL dFillRoundRect(const ol_draw_context*, ol_rect, int32_t, ol_color) noexcept { ++g_host.drawCalls; }
void OL_CALL dDrawImageRegion(const ol_draw_context*, ol_image, ol_rect, ol_rect, ol_color) noexcept { ++g_host.drawCalls; }
ol_uix_draw_api makeDrawApi() {
    ol_uix_draw_api api {};
    api.structSize = OL_UIX_DRAW_API_V1_SIZE;
    api.version = OL_UI_EXT_VERSION;
    api.fillRoundRect = dFillRoundRect;
    api.drawImageRegion = dDrawImageRegion;
    return api;
}
const ol_uix_draw_api g_drawApi = makeDrawApi();
int32_t OL_CALL hDrawApi(const ol_uix_draw_api** out, void*) noexcept {
    *out = &g_drawApi;
    return OL_OK;
}
int32_t OL_CALL hPlacement(ol_ui_overlay_id ov, uint32_t layer, int32_t z, ol_ui_panel_id anchor, void*) noexcept {
    g_host.placements[ov] = {layer, z, anchor};
    return OL_OK;
}
int32_t OL_CALL hUpdateImage(uint64_t image, const uint32_t* px, uint32_t w, uint32_t h, void*) noexcept {
    g_host.images[image].assign(px, px + static_cast<size_t>(w) * h);
    return OL_OK;
}
int32_t OL_CALL hAddPage(uint64_t id, const ol_uix_settings_page_desc* d, void*) noexcept {
    g_host.pageTitles[id] = d->title != nullptr ? d->title : "<plugin>";
    std::vector<HostSetting> settings;
    for (uint32_t i = 0; i < d->settingCount; ++i) {
        const auto* s = reinterpret_cast<const ol_uix_setting_desc*>(reinterpret_cast<const unsigned char*>(d->settings) +
                                                                     static_cast<size_t>(i) * d->settings[0].structSize);
        HostSetting h {s->kind, s->key != nullptr ? s->key : "", {}, s->defaultValue != nullptr ? s->defaultValue : ""};
        for (uint32_t c = 0; c < s->choiceCount; ++c) h.choices.emplace_back(s->choices[c]);
        settings.push_back(h);
    }
    g_host.pages[id] = settings;
    // A host that reads the current values while it builds the page (inline hook).
    if (g_host.hooks != nullptr) {
        for (const auto& h : settings) {
            if (h.kind == OL_SETTING_HEADER) continue;
            struct Sink {
                static ol_result OL_CALL append(void*, const char*, size_t) noexcept { return OL_OK; }
            };
            ol_uix_text_sink sink {};
            sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
            sink.maxBytes = 65536;
            sink.append = Sink::append;
            g_host.hooks->settingValue(id, h.key.c_str(), &sink, g_host.core);
        }
    }
    return OL_OK;
}
int32_t OL_CALL hRemovePage(uint64_t id, void*) noexcept {
    ++g_host.pageRemovals;
    return g_host.pages.erase(id) != 0 ? OL_OK : OL_ERR_NOT_FOUND;
}
int32_t OL_CALL hOpenPage(uint64_t id, void*) noexcept { g_host.openedPage = id; return OL_OK; }

ol_ui_ext_backend fullBackend() {
    ol_ui_ext_backend b {};
    b.structSize = sizeof(b);
    b.bindCore = hBindCore;
    b.getLimits = hGetLimits;
    b.attachChildLayout = hAttachChild;
    b.getStockPanel = hGetStockPanel;
    b.setLayoutOps = hSetLayoutOps;
    b.setWidgetOpacity = hOpacity;
    b.setWidgetScale = hScale;
    b.setWidgetFrame = hFrame;
    b.selectTab = hSelectTab;
    b.setTabEnabled = hTabEnabled;
    b.getSelectedTab = hSelectedTab;
    b.hitTestAll = hHitTestAll;
    b.getWidgetPath = hWidgetPath;
    b.setPanelFlags = hPanelFlags;
    b.setWidgetEventMask = hEventMask;
    b.getDrawApi = hDrawApi;
    b.setOverlayPlacement = hPlacement;
    b.updateImage = hUpdateImage;
    b.addSettingsPage = hAddPage;
    b.removeSettingsPage = hRemovePage;
    b.openSettingsPage = hOpenPage;
    return b;
}

// ---- core-side fakes ----------------------------------------------------------------

struct Objects : UiExtObjects {
    std::map<uint64_t, ObjectRef> panels;  // handle -> ref
    std::map<uint64_t, ObjectRef> widgets;
    std::vector<OverlayRef> overlays;
    std::map<uint64_t, ImageRef> images;
    uint64_t next = 7000;
    Objects() {
        // Stock widgets of a stock panel (handle 300, host 512) and a plugin panel of A (handle 301, host 601).
        panels[300] = {512, 0, 0};
        panels[301] = {601, kPluginA.value, 0};
        panels[302] = {602, kPluginB.value, 0};
        widgets[40] = {9001, 0, 300};
        widgets[41] = {9002, 0, 300};
        widgets[42] = {9003, 0, 300};
        widgets[43] = {9100, kPluginA.value, 301}; // a tab strip
        overlays.push_back({60, 8060, kPluginA.value, OL_LAYER_HUD, 5, 1, "a.plugin", "a.minimap"});
        overlays.push_back({61, 8061, kPluginB.value, OL_LAYER_HUD, 1, 1, "b.plugin", "b.meter"});
        overlays.push_back({62, 8062, kPluginA.value, OL_LAYER_PANEL, 0, 0, "a.plugin", "a.panelfx"});
        overlays.push_back({63, 8063, kPluginB.value, OL_LAYER_UNDER_UI, 9, 1, "b.plugin", "b.ground"});
        images[70] = {8070, kPluginA.value, 4, 2};
        images[71] = {8071, kPluginB.value, 2, 2};
        images[72] = {8072, kPluginA.value, 8192, 8192};
    }
    bool panel(uint64_t h, ObjectRef& out) noexcept override {
        auto it = panels.find(h);
        if (it == panels.end()) return false;
        out = it->second;
        return true;
    }
    bool widget(uint64_t h, ObjectRef& out) noexcept override {
        auto it = widgets.find(h);
        if (it == widgets.end()) return false;
        out = it->second;
        return true;
    }
    bool overlay(uint64_t h, OverlayRef& out) noexcept override {
        for (const auto& o : overlays) {
            if (o.handle == h) { out = o; return true; }
        }
        return false;
    }
    bool image(uint64_t h, ImageRef& out) noexcept override {
        auto it = images.find(h);
        if (it == images.end()) return false;
        out = it->second;
        return true;
    }
    uint64_t panelForHost(uint64_t id) noexcept override {
        for (const auto& [h, r] : panels) {
            if (r.hostId == id) return h;
        }
        return 0;
    }
    uint64_t widgetForHost(uint64_t id) noexcept override {
        for (const auto& [h, r] : widgets) {
            if (r.hostId == id) return h;
        }
        return 0;
    }
    uint64_t adoptPanel(uint64_t owner, uint64_t hostId, const char*) noexcept override {
        const uint64_t existing = panelForHost(hostId);
        if (existing != 0) return existing;
        const uint64_t h = next++;
        panels[h] = {hostId, owner, 0};
        return h;
    }
    bool listOverlays(std::vector<OverlayRef>& out) noexcept override {
        out = overlays;
        return true;
    }
};

struct Config : UiExtConfig {
    std::map<std::pair<uint64_t, std::string>, ConfigValue> values;
    int sets = 0;
    std::vector<std::vector<std::string>> batches; // the keys of each setBatch
    ol_result batchResult = OL_OK;
    std::function<void()> probe; // runs inside get and set
    ConfigValue& at(ol_plugin p, const char* key) { return values[{p.value, key}]; }
    ol_result get(uint64_t plugin, const std::string& key, ConfigValue& out) noexcept override {
        if (probe) probe();
        auto it = values.find({plugin, key});
        if (it == values.end()) return OL_ERR_NOT_FOUND;
        out = it->second;
        return OL_OK;
    }
    ol_result set(uint64_t plugin, const std::string& key, const ConfigValue& v) noexcept override {
        if (probe) probe();
        values[{plugin, key}] = v;
        ++sets;
        return OL_OK;
    }
    ol_result setBatch(uint64_t owner, const std::vector<std::pair<std::string, ConfigValue>>& entries) noexcept override {
        std::vector<std::string> keys;
        for (const auto& entry : entries) keys.push_back(entry.first);
        batches.push_back(keys);
        return batchResult != OL_OK ? batchResult : UiExtConfig::setBatch(owner, entries);
    }
};

struct Events : UiExtEvents {
    std::vector<uint32_t> ids;
    std::vector<uint64_t> targets;
    std::vector<ol_event_settings> settings;
    std::vector<ol_event_layout> layouts;
    void raise(uint64_t target, const ol_event* e) noexcept override {
        ids.push_back(e->eventId);
        targets.push_back(target);
        if (e->eventId == OL_EVENT_SETTINGS_APPLIED) settings.push_back(*reinterpret_cast<const ol_event_settings*>(e));
        if (e->eventId == OL_EVENT_LAYOUT_PATCHED) layouts.push_back(*reinterpret_cast<const ol_event_layout*>(e));
    }
};

// A std::string text sink with a byte cap.
struct StringSink {
    std::string text;
    uint32_t cap = 65536;
    ol_uix_text_sink sink {};
    StringSink() {
        sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        sink.maxBytes = cap;
        sink.context = this;
        sink.append = &StringSink::append;
        sink.clear = &StringSink::clearFn;
        sink.length = &StringSink::lengthFn;
        sink.read = &StringSink::readFn;
    }
    static ol_result OL_CALL append(void* ctx, const char* t, size_t n) noexcept {
        auto* s = static_cast<StringSink*>(ctx);
        if (n == OL_TEXT_NUL_TERMINATED) n = std::strlen(t);
        const size_t room = s->cap - s->text.size();
        s->text.append(t, std::min(n, room));
        return n > room ? static_cast<ol_result>(OL_ERR_LIMIT) : static_cast<ol_result>(OL_OK);
    }
    static ol_result OL_CALL clearFn(void* ctx) noexcept {
        static_cast<StringSink*>(ctx)->text.clear();
        return OL_OK;
    }
    static size_t OL_CALL lengthFn(void* ctx) noexcept { return static_cast<StringSink*>(ctx)->text.size(); }
    static ol_result OL_CALL readFn(void* ctx, char* buf, size_t cap, size_t* len) noexcept {
        auto* s = static_cast<StringSink*>(ctx);
        *len = s->text.size();
        if (cap < s->text.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buf, s->text.c_str(), s->text.size() + 1);
        return OL_OK;
    }
};

struct Rig {
    UiExtService svc;
    Objects objects;
    Config config;
    Events events;
    ol_ui_ext_backend backend = fullBackend();
    const ol_ui_ext_api* t = nullptr;
    explicit Rig(bool bind = true) {
        g_host = FakeHost {};
        svc.SetObjects(&objects);
        svc.SetConfig(&config);
        svc.SetEvents(&events);
        svc.Install();
        t = svc.Table();
        if (bind) CHECK(svc.Bind(&backend, nullptr) == OL_OK);
    }
};

Rig* g_rig = nullptr; // for re-entrant callbacks

ol_uix_patch_op op(uint32_t kind, const char* path, const char* parent = nullptr, const char* property = nullptr,
                   const char* value = nullptr) {
    ol_uix_patch_op o {};
    o.structSize = OL_UIX_PATCH_OP_V1_SIZE;
    o.kind = kind;
    o.path = path;
    o.parent = parent;
    o.property = property;
    o.value = value;
    return o;
}

ol_uix_layout_patch_desc patchDesc(const char* layout, const ol_uix_patch_op* ops, uint32_t count, int32_t priority,
                                   uint32_t flags = 0) {
    ol_uix_layout_patch_desc d {};
    d.structSize = OL_UIX_LAYOUT_PATCH_DESC_V1_SIZE;
    d.layout = layout;
    d.ops = ops;
    d.opCount = count;
    d.priority = priority;
    d.flags = flags;
    return d;
}

ol_uix_setting_desc setting(uint32_t kind, const char* key, const char* label, const char* def = nullptr) {
    ol_uix_setting_desc s {};
    s.structSize = OL_UIX_SETTING_DESC_V1_SIZE;
    s.kind = kind;
    s.key = key;
    s.label = label;
    s.defaultValue = def;
    return s;
}

// ---- cases ----------------------------------------------------------------------------

void test_table_layout() {
    Rig r;
    CHECK(r.t->structSize == OL_UI_EXT_API_V1_SIZE);
    CHECK(r.t->version == OL_UI_EXT_VERSION);
    CHECK(r.t->getLimits != nullptr && r.t->openSettingsPage != nullptr);
    CHECK(g_host.hooks != nullptr && g_host.hooks->structSize == OL_UI_EXT_CORE_HOOKS_V1_SIZE);
    CHECK(g_host.hooks->widgetEvent != nullptr && g_host.hooks->settingValue != nullptr);
    // No listener yet: the host is not asked for widget events.
    CHECK(g_host.maskCalls == 0);
}

void test_unbound_unavailable() {
    Rig r(false);
    ol_panel p {};
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_STASH) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_STASH, &p) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->setWidgetOpacity(kPluginA, ol_widget {40}, 0.5f) == OL_ERR_UNAVAILABLE);
    const ol_uix_draw_api* api = nullptr;
    CHECK(r.t->getDrawApi(kPluginA, &api) == OL_ERR_UNAVAILABLE);
    uint32_t n = 0;
    CHECK(r.t->enumOverlays(kPluginA, nullptr, 0, &n) == OL_ERR_UNAVAILABLE);
    ol_uix_patch_op ops[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", ops, 1, 0);
    ol_layout_patch lp {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_ERR_UNAVAILABLE);
    // getLimits still answers: the documented minimums.
    ol_uix_limits l {};
    l.structSize = sizeof(l);
    CHECK(r.t->getLimits(kPluginA, &l) == OL_OK);
    CHECK(l.maxPanelsPerPlugin >= 1024 && l.maxTextSinkBytes >= 65536);
    // Not even installed.
    r.svc.Uninstall();
    CHECK(r.t->setWidgetFrame(kPluginA, ol_widget {40}, 1) == OL_ERR_UNAVAILABLE);
    l = ol_uix_limits {};
    l.structSize = sizeof(l);
    CHECK(r.t->getLimits(kPluginA, &l) == OL_OK && l.maxOverlaysPerPlugin >= 256);
    // No object map bound: handle calls cannot resolve.
    r.svc.Install();
    CHECK(r.svc.Bind(&r.backend, nullptr) == OL_OK);
    r.svc.SetObjects(nullptr);
    CHECK(r.t->setWidgetOpacity(kPluginA, ol_widget {40}, 0.5f) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_STASH, &p) == OL_ERR_UNAVAILABLE);
}

void test_null_slot_unsupported() {
    Rig r(false);
    ol_ui_ext_backend partial {};
    partial.structSize = OL_UI_EXT_BACKEND_V1_SIZE;
    partial.bindCore = hBindCore;
    partial.getLimits = hGetLimits;
    CHECK(r.svc.Bind(&partial, nullptr) == OL_OK);
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_STASH) == OL_ERR_UNSUPPORTED);
    CHECK(r.t->setWidgetScale(kPluginA, ol_widget {40}, 2.0f) == OL_ERR_UNSUPPORTED);
    const ol_uix_draw_api* api = nullptr;
    CHECK(r.t->getDrawApi(kPluginA, &api) == OL_ERR_UNSUPPORTED);
    ol_widget_listener wl {};
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.callback = [](const ol_uix_widget_event*, void*) noexcept {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_ERR_UNSUPPORTED);
    // A host table cut short after getLimits.
    ol_ui_ext_backend shortBe = fullBackend();
    shortBe.structSize = static_cast<uint32_t>(offsetof(ol_ui_ext_backend, attachChildLayout));
    CHECK(r.svc.Bind(&shortBe, nullptr) == OL_OK);
    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_STASH;
    cd.name = "a.child";
    ol_panel p {};
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &p) == OL_ERR_UNSUPPORTED);
    shortBe.structSize = 8;
    CHECK(r.svc.Bind(&shortBe, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
    ol_ui_ext_backend bad = fullBackend();
    bad.reserved = 3;
    CHECK(r.svc.Bind(&bad, nullptr) == OL_ERR_INVALID_ARG);
}

void test_ui10_limits() {
    g_host = FakeHost {};
    Rig r(false);
    g_host.limits.structSize = sizeof(ol_uix_limits);
    g_host.limits.maxPanelsPerPlugin = 10;    // below the minimum: ignored
    g_host.limits.maxOverlaysPerPlugin = 512; // above: raised
    g_host.limits.maxLayoutPatches = 300;
    g_host.limits.maxImageBytes = 1024;
    g_host.limits.maxSettingsPerPage = 1;
    g_host.limits.maxTextSinkBytes = 1 << 20;
    CHECK(r.svc.Bind(&r.backend, nullptr) == OL_OK);
    ol_uix_limits l {};
    l.structSize = sizeof(l);
    CHECK(r.t->getLimits(kPluginA, &l) == OL_OK);
    CHECK(l.structSize == sizeof(l));
    CHECK(l.maxPanelsPerPlugin == 1024);
    CHECK(l.maxOverlaysPerPlugin == 512);
    CHECK(l.maxLayoutPatches == 300);
    CHECK(l.maxImageBytes == 1024);
    CHECK(l.maxSettingsPerPage == 256);
    CHECK(l.maxTextSinkBytes == (1u << 20));
    // Truncation: a caller that knows only the first field.
    struct {
        uint32_t structSize;
        uint32_t maxPanels;
        uint32_t guard;
    } small {8, 0, 0xBEEFu};
    CHECK(r.t->getLimits(kPluginA, reinterpret_cast<ol_uix_limits*>(&small)) == OL_OK);
    CHECK(small.structSize == 8 && small.maxPanels == 1024 && small.guard == 0xBEEFu);
    l.structSize = 3;
    CHECK(r.t->getLimits(kPluginA, &l) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(r.t->getLimits(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

void test_ui01_stock_panels() {
    Rig r;
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_STASH) == OL_OK);
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_PARTY) == OL_ERR_NOT_FOUND);
    CHECK(r.t->canAttachToStockPanel(kPluginA, 0) == OL_ERR_INVALID_ARG);
    CHECK(r.t->canAttachToStockPanel(kPluginA, 13) == OL_ERR_INVALID_ARG);
    ol_panel stock {};
    CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_MERCENARY, &stock) == OL_OK);
    ol_panel stock2 {};
    CHECK(r.t->getStockPanel(kPluginB, OL_STOCK_PANEL_MERCENARY, &stock2) == OL_OK);
    CHECK(stock.value != 0 && stock.value == stock2.value);
    CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_PARTY, &stock) == OL_ERR_NOT_FOUND);

    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_STASH;
    cd.name = "a.stashinfo";
    cd.anchor = "Root/Grid";
    cd.rect = {10, 10, 100, 40};
    ol_panel child {};
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &child) == OL_OK);
    CHECK(child.value != 0 && g_host.childNames.size() == 1 && g_host.childAnchors[0] == "Root/Grid");
    ObjectRef ref;
    CHECK(r.objects.panel(child.value, ref) && ref.owner == kPluginA.value);
    // Its owner may set its flags.
    CHECK(r.t->setPanelFlags(kPluginA, child, OL_UIX_PANEL_BLOCK_HOVER, OL_UIX_PANEL_BLOCK_HOVER) == OL_OK);
    ol_panel dup {};
    CHECK(r.t->attachChildLayout(kPluginB, &cd, &dup) == OL_ERR_CONFLICT);
    // A host failure frees the name.
    cd.name = "a.fails";
    g_host.failAttach = OL_ERR_UNSUPPORTED;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_ERR_UNSUPPORTED);
    g_host.failAttach = 0;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_OK);
    // Validation.
    cd.name = "a.v";
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE - 4;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_ERR_BAD_STRUCT_SIZE);
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = 0;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_ERR_INVALID_ARG);
    cd.stockPanel = OL_STOCK_PANEL_STASH;
    cd.rect.width = -1;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_ERR_INVALID_ARG);
    cd.rect.width = 0;
    cd.name = nullptr;
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &dup) == OL_ERR_INVALID_ARG);
    // UI-10: more than 64 panels per plugin.
    char name[32];
    int ok = 0;
    for (int i = 0; i < 100; ++i) {
        std::snprintf(name, sizeof(name), "b.many%d", i);
        cd.name = name;
        ok += r.t->attachChildLayout(kPluginB, &cd, &dup) == OL_OK ? 1 : 0;
    }
    CHECK(ok == 100);
}

void test_ui01_child_limit() {
    Rig r;
    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_INVENTORY;
    char name[32];
    ol_panel p {};
    const uint32_t cap = r.svc.Limits().maxPanelsPerPlugin;
    uint32_t ok = 0;
    for (uint32_t i = 0; i < cap; ++i) {
        std::snprintf(name, sizeof(name), "a.c%u", i);
        cd.name = name;
        ok += r.t->attachChildLayout(kPluginA, &cd, &p) == OL_OK ? 1u : 0u;
    }
    CHECK(ok == cap);
    cd.name = "a.one-too-many";
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &p) == OL_ERR_LIMIT);
    cd.name = "b.other-plugin";
    CHECK(r.t->attachChildLayout(kPluginB, &cd, &p) == OL_OK);
    r.svc.OnPluginUnload(kPluginA);
    // The same plugin loaded again has a new handle and gets the name back.
    cd.name = "a.c0";
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &p) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->attachChildLayout(ol_plugin {33}, &cd, &p) == OL_OK);
}

void test_ui03_priority_merge() {
    Rig r;
    ol_uix_patch_op a[2] = {op(OL_PATCH_OP_HIDE, "Root/Gold"), op(OL_PATCH_OP_SET, "Root/Grid", nullptr, "color", "red")};
    ol_uix_patch_op b[1] = {op(OL_PATCH_OP_ADD, "Root/Extra", "Root", nullptr, "{\"type\":\"Text\"}")};
    ol_uix_patch_op c[1] = {op(OL_PATCH_OP_MOVE, "Root/Close")};
    ol_layout_patch pa {}, pb {}, pc {};
    ol_uix_layout_patch_desc da = patchDesc("Inventory", a, 2, 10);
    ol_uix_layout_patch_desc db = patchDesc("Inventory", b, 1, -5);
    ol_uix_layout_patch_desc dc = patchDesc("Inventory", c, 1, 10); // ties a: registration order
    CHECK(r.t->registerLayoutPatch(kPluginA, &da, &pa) == OL_OK);
    CHECK(r.t->registerLayoutPatch(kPluginB, &db, &pb) == OL_OK);
    CHECK(r.t->registerLayoutPatch(kPluginB, &dc, &pc) == OL_OK);
    const auto& built = g_host.layoutOps["Inventory"];
    CHECK(built.size() == 4);
    CHECK(built[0].kind == OL_PATCH_OP_ADD && built[0].path == "Root/Extra" && built[0].parent == "Root");
    CHECK(built[1].kind == OL_PATCH_OP_HIDE && built[1].path == "Root/Gold");
    CHECK(built[2].kind == OL_PATCH_OP_SET && built[2].property == "color" && built[2].value == "red");
    CHECK(built[3].kind == OL_PATCH_OP_MOVE && built[3].path == "Root/Close");
    // Events: one per (re)build.
    CHECK(r.events.layouts.size() == 3);
    CHECK(r.events.layouts[2].patchCount == 3 && r.events.layouts[2].failedCount == 0);
    CHECK(std::strcmp(r.events.layouts[2].layout, "Inventory") == 0);
    // Another layout is independent.
    ol_uix_layout_patch_desc other = patchDesc("Stash", a, 1, 0);
    ol_layout_patch po {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &other, &po) == OL_OK);
    CHECK(g_host.layoutOps["Stash"].size() == 1 && g_host.layoutOps["Inventory"].size() == 4);
    // Ops are copied: changing the caller's array later changes nothing.
    a[0].path = "Root/Changed";
    CHECK(r.t->removeLayoutPatch(kPluginB, pc) == OL_OK);
    CHECK(g_host.layoutOps["Inventory"].size() == 3 && g_host.layoutOps["Inventory"][1].path == "Root/Gold");
}

void test_ui03_all_or_nothing() {
    Rig r;
    ol_uix_patch_op good[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_layout_patch pg {};
    ol_uix_layout_patch_desc dg = patchDesc("Inventory", good, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &dg, &pg) == OL_OK);
    const int callsBefore = g_host.setLayoutCalls;
    // One good op and one missing target: the call fails and changes nothing.
    ol_uix_patch_op mixed[2] = {op(OL_PATCH_OP_HIDE, "Root/Close"), op(OL_PATCH_OP_HIDE, "Root/Missing")};
    ol_layout_patch pm {};
    ol_uix_layout_patch_desc dm = patchDesc("Inventory", mixed, 2, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &dm, &pm) == OL_ERR_NOT_FOUND);
    CHECK(r.svc.PatchCount() == 1);
    CHECK(g_host.layoutOps["Inventory"].size() == 1 && g_host.layoutOps["Inventory"][0].path == "Root/Gold");
    CHECK(g_host.setLayoutCalls == callsBefore + 2); // tried, then restored
    CHECK(r.events.layouts.size() == 1);
    // The same ops marked optional: applied, the miss is counted.
    dm.flags = OL_PATCH_FLAG_OPTIONAL;
    CHECK(r.t->registerLayoutPatch(kPluginA, &dm, &pm) == OL_OK);
    CHECK(g_host.layoutOps["Inventory"].size() == 3);
    CHECK(r.events.layouts.back().failedCount == 1 && r.events.layouts.back().patchCount == 2);
    // A later non-optional patch is judged against that baseline, not zero.
    ol_uix_patch_op later[1] = {op(OL_PATCH_OP_HIDE, "Root/Tabs")};
    ol_layout_patch pl {};
    ol_uix_layout_patch_desc dl = patchDesc("Inventory", later, 1, 50);
    CHECK(r.t->registerLayoutPatch(kPluginB, &dl, &pl) == OL_OK);
    // A host error: nothing recorded.
    g_host.failSetLayout = OL_ERR_INTERNAL;
    ol_layout_patch pf {};
    CHECK(r.t->registerLayoutPatch(kPluginB, &dg, &pf) == OL_ERR_INTERNAL);
    CHECK(r.svc.PatchCount() == 3);
}

void test_ui03_required_ops_checked_alone() {
    Rig r;
    // Review probe: optional patch 1 hides Root/New, which the stock layout lacks (one miss).
    ol_uix_patch_op p1[1] = {op(OL_PATCH_OP_HIDE, "Root/New")};
    ol_layout_patch h1 {};
    ol_uix_layout_patch_desc d1 = patchDesc("Inventory", p1, 1, 0, OL_PATCH_FLAG_OPTIONAL);
    CHECK(r.t->registerLayoutPatch(kPluginA, &d1, &h1) == OL_OK);
    CHECK(r.events.layouts.back().failedCount == 1);
    // Required patch 2, applied first, adds Root/New (curing patch 1's miss) and hides
    // Root/Missing: the merged list has no more misses than before, yet patch 2 fails.
    ol_uix_patch_op p2[2] = {op(OL_PATCH_OP_ADD, "Root/New", "Root", nullptr, "{}"), op(OL_PATCH_OP_HIDE, "Root/Missing")};
    ol_layout_patch h2 {};
    ol_uix_layout_patch_desc d2 = patchDesc("Inventory", p2, 2, -10);
    CHECK(r.t->registerLayoutPatch(kPluginB, &d2, &h2) == OL_ERR_NOT_FOUND);
    CHECK(h2.value == 0);
    CHECK(r.svc.PatchCount() == 1);
    // Rolled back: the host holds patch 1's list again.
    CHECK(g_host.layoutOps["Inventory"].size() == 1 && g_host.layoutOps["Inventory"][0].path == "Root/New");
    CHECK(r.events.layouts.size() == 1);
    // The reverse: a valid required patch that breaks another plugin's op is accepted.
    ol_uix_patch_op p3[1] = {op(OL_PATCH_OP_HIDE, "Root/Close")};
    ol_layout_patch h3 {};
    ol_uix_layout_patch_desc d3 = patchDesc("Inventory", p3, 1, 10, OL_PATCH_FLAG_OPTIONAL);
    CHECK(r.t->registerLayoutPatch(kPluginA, &d3, &h3) == OL_OK);
    ol_uix_patch_op p4[1] = {op(OL_PATCH_OP_REMOVE, "Root/Close")};
    ol_layout_patch h4 {};
    ol_uix_layout_patch_desc d4 = patchDesc("Inventory", p4, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginB, &d4, &h4) == OL_OK);
    CHECK(r.svc.PatchCount() == 3);
    CHECK(g_host.layoutOps["Inventory"].size() == 3);
    CHECK(r.events.layouts.back().failedCount == 2); // Root/New and Root/Close (patch A's)
    // A required patch's own ops run in order: ADD then MOVE of the new widget is fine.
    ol_uix_patch_op p5[2] = {op(OL_PATCH_OP_ADD, "Root/Badge", "Root", nullptr, "{}"), op(OL_PATCH_OP_MOVE, "Root/Badge")};
    ol_layout_patch h5 {};
    ol_uix_layout_patch_desc d5 = patchDesc("Inventory", p5, 2, 5);
    CHECK(r.t->registerLayoutPatch(kPluginB, &d5, &h5) == OL_OK);
}

void test_ui03_rollback_remove() {
    Rig r;
    ol_uix_patch_op a[1] = {op(OL_PATCH_OP_REMOVE, "Root/Gold")};
    ol_uix_patch_op b[1] = {op(OL_PATCH_OP_HIDE, "Root/Grid")};
    ol_layout_patch pa {}, pb {};
    ol_uix_layout_patch_desc da = patchDesc("Inventory", a, 1, 1);
    ol_uix_layout_patch_desc db = patchDesc("Inventory", b, 1, 2);
    CHECK(r.t->registerLayoutPatch(kPluginA, &da, &pa) == OL_OK);
    CHECK(r.t->registerLayoutPatch(kPluginB, &db, &pb) == OL_OK);
    CHECK(r.t->removeLayoutPatch(kPluginB, pa) == OL_ERR_DENIED);
    CHECK(r.t->removeLayoutPatch(kPluginA, pa) == OL_OK);
    // Rebuilt from stock plus the remaining patch.
    CHECK(g_host.layoutOps["Inventory"].size() == 1 && g_host.layoutOps["Inventory"][0].path == "Root/Grid");
    CHECK(r.events.layouts.back().patchCount == 1);
    CHECK(r.t->removeLayoutPatch(kPluginA, pa) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->removeLayoutPatch(kPluginB, pb) == OL_OK);
    CHECK(g_host.layoutOps["Inventory"].empty()); // count 0 = stock
}

void test_ui03_validation_and_stride() {
    Rig r;
    ol_layout_patch lp {};
    // Caller ops with a larger stride (a later minor's op struct).
    struct WideOp {
        ol_uix_patch_op op;
        uint64_t extra[3];
    };
    WideOp wide[3] {};
    wide[0].op = op(OL_PATCH_OP_HIDE, "Root/Gold");
    wide[1].op = op(OL_PATCH_OP_SET, "Root/Grid", nullptr, "alpha", "0.5");
    wide[2].op = op(OL_PATCH_OP_REPARENT, "Root/Close", "Root/Grid");
    for (auto& w : wide) {
        w.op.structSize = sizeof(WideOp);
        w.extra[0] = w.extra[1] = w.extra[2] = 0xDEADBEEFDEADBEEFull;
    }
    ol_uix_layout_patch_desc d = patchDesc("Inventory", &wide[0].op, 3, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_OK);
    const auto& built = g_host.layoutOps["Inventory"];
    CHECK(built.size() == 3 && built[1].property == "alpha" && built[2].kind == OL_PATCH_OP_REPARENT &&
          built[2].parent == "Root/Grid");

    ol_uix_patch_op o[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc v = patchDesc("Inventory", o, 1, 0);
    v.structSize = 8;
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_BAD_STRUCT_SIZE);
    v = patchDesc(nullptr, o, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    v = patchDesc("Inventory", o, 0, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    v = patchDesc("Inventory", nullptr, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    v = patchDesc("Inventory", o, 1, 0, 0x10);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    v = patchDesc("Inventory", o, kMaxOpsPerPatch + 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_LIMIT);
    ol_uix_patch_op bad[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    bad[0].structSize = 16;
    v = patchDesc("Inventory", bad, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_BAD_STRUCT_SIZE);
    bad[0] = op(9, "Root/Gold");
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    bad[0] = op(OL_PATCH_OP_ADD, "Root/New", nullptr, nullptr, "{}"); // ADD without parent
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    bad[0] = op(OL_PATCH_OP_SET, "Root/Gold", nullptr, nullptr, "x"); // SET without property
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    bad[0] = op(OL_PATCH_OP_HIDE, "");
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    bad[0] = op(OL_PATCH_OP_MOVE, "Root/Gold");
    bad[0].rect.width = -3;
    CHECK(r.t->registerLayoutPatch(kPluginA, &v, &lp) == OL_ERR_INVALID_ARG);
    CHECK(r.svc.PatchCount() == 1);
}

void test_ui03_patch_limit() {
    Rig r;
    ol_uix_patch_op o[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", o, 1, 0);
    const uint32_t cap = r.svc.Limits().maxLayoutPatches;
    uint32_t ok = 0;
    ol_layout_patch lp {};
    for (uint32_t i = 0; i < cap; ++i) ok += r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_OK ? 1u : 0u;
    CHECK(ok == cap);
    CHECK(r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_ERR_LIMIT);
    CHECK(r.t->registerLayoutPatch(kPluginB, &d, &lp) == OL_OK);
}

ol_result g_reentrantSame = OL_OK;
ol_result g_reentrantOther = OL_OK;
int g_reentrantRuns = 0;

void reentrantSetLayout() {
    // From inside the host's rebuild: patch the same layout (busy) and another one.
    if (g_rig == nullptr || g_reentrantRuns++ > 0) return;
    ol_uix_patch_op o[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc same = patchDesc("Inventory", o, 1, 0);
    ol_uix_layout_patch_desc other = patchDesc("Stash", o, 1, 0);
    ol_layout_patch lp {};
    g_reentrantSame = g_rig->t->registerLayoutPatch(kPluginB, &same, &lp);
    g_reentrantOther = g_rig->t->registerLayoutPatch(kPluginB, &other, &lp);
    // The host also reports a widget event inline.
    ol_ui_ext_be_widget_event ev {};
    ev.structSize = sizeof(ev);
    ev.kind = OL_WIDGET_EV_CLICK;
    ev.panelId = 512;
    ev.widgetId = 9001;
    ev.panelName = "Inventory";
    ev.path = "Root/Gold";
    g_host.hooks->widgetEvent(&ev, g_host.core);
}

int g_clicks = 0;

void test_ui03_reentrant_host() {
    Rig r;
    g_rig = &r;
    g_reentrantRuns = 0;
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK;
    g_clicks = 0;
    ld.callback = [](const ol_uix_widget_event*, void*) noexcept { ++g_clicks; };
    ol_widget_listener wl {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_OK);
    g_host.onSetLayout = reentrantSetLayout;
    ol_uix_patch_op o[1] = {op(OL_PATCH_OP_HIDE, "Root/Close")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", o, 1, 0);
    ol_layout_patch lp {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_OK);
    CHECK(g_reentrantSame == OL_ERR_BUSY);
    CHECK(g_reentrantOther == OL_OK);
    CHECK(g_clicks == 1);
    CHECK(r.svc.PatchCount() == 2);
    g_host.onSetLayout = nullptr;
    g_rig = nullptr;
}

void test_ui04_widget_setters() {
    Rig r;
    const ol_widget gold {40};
    CHECK(r.t->setWidgetOpacity(kPluginA, gold, 0.25f) == OL_OK && g_host.opacity[9001] == 0.25f);
    CHECK(r.t->setWidgetOpacity(kPluginA, gold, 1.5f) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setWidgetOpacity(kPluginA, gold, -0.1f) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setWidgetOpacity(kPluginA, gold, std::numeric_limits<float>::quiet_NaN()) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setWidgetScale(kPluginA, gold, 2.0f) == OL_OK && g_host.scale[9001] == 2.0f);
    CHECK(r.t->setWidgetScale(kPluginA, gold, 0.0f) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setWidgetScale(kPluginA, gold, std::numeric_limits<float>::infinity()) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setWidgetFrame(kPluginA, gold, 3) == OL_OK && g_host.frame[9001] == 3);
    CHECK(r.t->setWidgetFrame(kPluginA, ol_widget {999}, 3) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->setWidgetFrame(kPluginA, ol_widget {0}, 3) == OL_ERR_STALE_HANDLE);
    const ol_widget strip {43};
    CHECK(r.t->selectTab(kPluginA, strip, 2) == OL_OK);
    uint32_t idx = 0;
    CHECK(r.t->getSelectedTab(kPluginA, strip, &idx) == OL_OK && idx == 2);
    CHECK(r.t->selectTab(kPluginA, strip, 9) == OL_ERR_INVALID_ARG); // the host's answer
    CHECK(r.t->setTabEnabled(kPluginA, strip, 1, 5) == OL_OK && g_host.tabEnabled[9100][1] == 1);
    CHECK(r.t->setTabEnabled(kPluginA, strip, 1, 0) == OL_OK && g_host.tabEnabled[9100][1] == 0);
    CHECK(r.t->getSelectedTab(kPluginA, strip, nullptr) == OL_ERR_INVALID_ARG);
}

void test_ui04_hit_test_all() {
    Rig r;
    ol_widget out[8] {};
    uint32_t n = 0;
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, out, 8, &n) == OL_OK);
    CHECK(n == 3 && out[0].value == 40 && out[1].value == 41 && out[2].value == 42);
    ol_widget two[2] {};
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, two, 2, &n) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 3 && two[0].value == 40 && two[1].value == 41);
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL && n == 3);
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, nullptr, 2, &n) == OL_ERR_INVALID_ARG);
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, out, 8, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(r.t->hitTestAll(kPluginA, -1, 5, out, 8, &n) == OL_OK && n == 0);
    // Host ids the object map does not know are dropped.
    g_host.hits = {9001, 123456, 9003};
    CHECK(r.t->hitTestAll(kPluginA, 5, 5, out, 8, &n) == OL_OK && n == 2 && out[1].value == 42);
}

void test_ui04_widget_path() {
    Rig r;
    char buf[64];
    size_t len = 0;
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, buf, sizeof(buf), &len) == OL_OK);
    CHECK(len == 9 && std::strcmp(buf, "Root/Gold") == 0);
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, nullptr, 0, &len) == OL_ERR_BUFFER_TOO_SMALL && len == 9);
    char small[4] = {'x', 'x', 'x', 'x'};
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, small, sizeof(small), &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == 9 && small[0] == 'x');
    char exact[10];
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, exact, sizeof(exact), &len) == OL_OK && exact[9] == '\0');
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, nullptr, 5, &len) == OL_ERR_INVALID_ARG);
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {40}, buf, sizeof(buf), nullptr) == OL_ERR_INVALID_ARG);
    CHECK(r.t->getWidgetPath(kPluginA, ol_widget {43}, buf, sizeof(buf), &len) == OL_ERR_NOT_FOUND);
}

void test_ui11_panel_flags() {
    Rig r;
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {301}, OL_UIX_PANEL_BLOCK_HOVER | OL_UIX_PANEL_BLOCK_WORLD,
                             OL_UIX_PANEL_BLOCK_HOVER) == OL_OK);
    // Only bits under the mask are set.
    CHECK(g_host.panelFlags[601].first == OL_UIX_PANEL_BLOCK_HOVER && g_host.panelFlags[601].second == OL_UIX_PANEL_BLOCK_HOVER);
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {301}, 0, OL_UIX_PANEL_BLOCK_HOVER) == OL_OK);
    CHECK(g_host.panelFlags[601].first == 0);
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {302}, OL_UIX_PANEL_BLOCK_HOVER, OL_UIX_PANEL_BLOCK_HOVER) == OL_ERR_DENIED);
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {300}, OL_UIX_PANEL_BLOCK_HOVER, OL_UIX_PANEL_BLOCK_HOVER) == OL_ERR_DENIED);
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {301}, 0, 0x1) == OL_ERR_INVALID_ARG);
    CHECK(r.t->setPanelFlags(kPluginA, ol_panel {999}, 0, OL_UIX_PANEL_BLOCK_HOVER) == OL_ERR_STALE_HANDLE);
}

struct ListenerProbe {
    std::vector<ol_uix_widget_event> seen;
    ol_widget_listener self {};
    ol_widget_listener other {};
    bool removeSelf = false;
    bool removeOther = false;
    bool callTable = false;
    ol_result tableResult = OL_OK;
};

void OL_CALL probeListener(const ol_uix_widget_event* e, void* ud) noexcept {
    auto* p = static_cast<ListenerProbe*>(ud);
    p->seen.push_back(*e);
    if (g_rig == nullptr) return;
    if (p->removeSelf) p->tableResult = g_rig->t->removeWidgetListener(kPluginA, p->self);
    if (p->removeOther) g_rig->t->removeWidgetListener(kPluginA, p->other);
    if (p->callTable) p->tableResult = g_rig->t->setWidgetFrame(kPluginA, e->widget, 7);
}

void sendEvent(uint32_t kind, uint64_t panelId, uint64_t widgetId, const char* panelName, const char* path,
               int32_t value = 0) {
    ol_ui_ext_be_widget_event ev {};
    ev.structSize = sizeof(ev);
    ev.kind = kind;
    ev.panelId = panelId;
    ev.widgetId = widgetId;
    ev.button = 1;
    ev.value = value;
    ev.x = 3;
    ev.y = 4;
    ev.panelName = panelName;
    ev.path = path;
    g_host.hooks->widgetEvent(&ev, g_host.core);
}

void test_ui15_widget_listeners() {
    Rig r;
    g_rig = &r;
    ListenerProbe all, grid, valueOnly;
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK | OL_WIDGET_EV_HOVER_ENTER;
    ld.callback = probeListener;
    ld.userData = &all;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &all.self) == OL_OK);
    CHECK(g_host.eventMask == (OL_WIDGET_EV_CLICK | OL_WIDGET_EV_HOVER_ENTER) && g_host.hoverHooks == 0);
    ld.panel = "Inventory";
    ld.pathPattern = "Root/*";
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.userData = &grid;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &grid.self) == OL_OK);
    ld.panel = nullptr;
    ld.pathPattern = "**/Grid";
    ld.eventMask = OL_WIDGET_EV_VALUE;
    ld.userData = &valueOnly;
    CHECK(r.t->addWidgetListener(kPluginB, &ld, &valueOnly.self) == OL_OK);
    CHECK(g_host.eventMask == (OL_WIDGET_EV_CLICK | OL_WIDGET_EV_HOVER_ENTER | OL_WIDGET_EV_VALUE));

    sendEvent(OL_WIDGET_EV_CLICK, 512, 9001, "Inventory", "Root/Gold");
    CHECK(all.seen.size() == 1 && grid.seen.size() == 1 && valueOnly.seen.empty());
    CHECK(all.seen[0].widget.value == 40 && all.seen[0].panel.value == 300);
    CHECK(std::strcmp(all.seen[0].path, "Root/Gold") == 0 && all.seen[0].button == 1 && all.seen[0].x == 3);
    CHECK(all.seen[0].structSize == sizeof(ol_uix_widget_event));
    sendEvent(OL_WIDGET_EV_CLICK, 512, 9001, "Stash", "Root/Gold");
    CHECK(all.seen.size() == 2 && grid.seen.size() == 1);
    sendEvent(OL_WIDGET_EV_VALUE, 512, 9002, "Stash", "Root/Panel/Grid", 4);
    CHECK(valueOnly.seen.size() == 1 && valueOnly.seen[0].value == 4 && all.seen.size() == 2);
    // Not a single bit, or unknown: dropped.
    sendEvent(OL_WIDGET_EV_CLICK | OL_WIDGET_EV_VALUE, 512, 9001, "Inventory", "Root/Gold");
    sendEvent(0x100, 512, 9001, "Inventory", "Root/Gold");
    CHECK(all.seen.size() == 2);
    // A listener that calls back into the table, and one that removes itself.
    all.callTable = true;
    sendEvent(OL_WIDGET_EV_CLICK, 512, 9001, "Inventory", "Root/Gold");
    CHECK(all.tableResult == OL_OK && g_host.frame[9001] == 7);
    all.callTable = false;
    grid.removeSelf = true;
    sendEvent(OL_WIDGET_EV_CLICK, 512, 9001, "Inventory", "Root/Gold");
    CHECK(grid.tableResult == OL_OK && r.svc.ListenerCount() == 2);
    sendEvent(OL_WIDGET_EV_CLICK, 512, 9001, "Inventory", "Root/Gold");
    CHECK(grid.seen.size() == 3);
    // A listener removed by an earlier callback of the same event is not called.
    ListenerProbe first, second;
    ld.panel = nullptr;
    ld.pathPattern = nullptr;
    ld.eventMask = OL_WIDGET_EV_FOCUS;
    ld.callback = probeListener;
    ld.userData = &first;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &first.self) == OL_OK);
    ld.userData = &second;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &second.self) == OL_OK);
    first.other = second.self;
    first.removeOther = true;
    sendEvent(OL_WIDGET_EV_FOCUS, 512, 9001, "Inventory", "Root/Gold");
    CHECK(first.seen.size() == 1 && second.seen.empty());
    // Removal: owner only; the mask shrinks.
    CHECK(r.t->removeWidgetListener(kPluginB, all.self) == OL_ERR_DENIED);
    CHECK(r.t->removeWidgetListener(kPluginA, all.self) == OL_OK);
    CHECK(r.t->removeWidgetListener(kPluginA, all.self) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->removeWidgetListener(kPluginA, first.self) == OL_OK);
    CHECK(g_host.eventMask == OL_WIDGET_EV_VALUE);
    // Validation.
    ol_widget_listener wl {};
    ld.callback = nullptr;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_ERR_INVALID_ARG);
    ld.callback = probeListener;
    ld.eventMask = 0;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_ERR_INVALID_ARG);
    ld.eventMask = 0x40;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_ERR_INVALID_ARG);
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.structSize = 8;
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_ERR_BAD_STRUCT_SIZE);
    g_rig = nullptr;
}

void test_ui15_path_patterns() {
    CHECK(MatchWidgetPath(nullptr, "a/b"));
    CHECK(!MatchWidgetPath("a", nullptr));
    CHECK(MatchWidgetPath("a/b", "a/b"));
    CHECK(!MatchWidgetPath("a/b", "a/b/c"));
    CHECK(MatchWidgetPath("a/*", "a/b"));
    CHECK(!MatchWidgetPath("a/*", "a/b/c"));
    CHECK(!MatchWidgetPath("a/*", "a"));
    CHECK(MatchWidgetPath("a/**", "a"));
    CHECK(MatchWidgetPath("a/**", "a/b/c"));
    CHECK(MatchWidgetPath("**/c", "c"));
    CHECK(MatchWidgetPath("**/c", "a/b/c"));
    CHECK(!MatchWidgetPath("**/c", "a/b/d"));
    CHECK(MatchWidgetPath("a/**/d", "a/b/c/d"));
    CHECK(MatchWidgetPath("a/**/**/d", "a/d"));
    CHECK(MatchWidgetPath("*/*/c", "a/b/c"));
    CHECK(MatchWidgetPath("**", ""));
    CHECK(!MatchWidgetPath("*", ""));
}

struct HoverProbe {
    const char* write = nullptr;
    uint32_t decision = OL_DECIDE_PASS;
    int calls = 0;
    std::vector<int>* order = nullptr;
    int id = 0;
    bool addAnother = false;
    ol_uix_hover_query last {};
};

uint32_t OL_CALL hoverProvider(const ol_uix_hover_query* q, const ol_uix_text_sink* text, void* ud) noexcept {
    auto* p = static_cast<HoverProbe*>(ud);
    ++p->calls;
    p->last = *q;
    if (p->order != nullptr) p->order->push_back(p->id);
    if (p->write != nullptr) {
        text->clear(text->context);
        text->append(text->context, p->write, OL_TEXT_NUL_TERMINATED);
    }
    if (p->addAnother && g_rig != nullptr) {
        // Registering from inside the chain: no deadlock; it joins the next hover.
        ol_hover_provider extra {};
        g_rig->t->addHoverTextProvider(kPluginB, nullptr, nullptr, 100, hoverProvider, p, &extra);
        p->addAnother = false;
    }
    return p->decision;
}

void test_tt06_hover_chain() {
    Rig r;
    g_rig = &r;
    std::vector<int> order;
    HoverProbe low {nullptr, OL_DECIDE_PASS, 0, &order, 1};
    HoverProbe mid {"Gold: 12 345", OL_DECIDE_HANDLED, 0, &order, 2};
    HoverProbe high {"never", OL_DECIDE_HANDLED, 0, &order, 3};
    HoverProbe tie {nullptr, OL_DECIDE_PASS, 0, &order, 4};
    ol_hover_provider hl {}, hm {}, hh {}, ht {};
    CHECK(r.t->addHoverTextProvider(kPluginA, "Inventory", "Root/*", 50, hoverProvider, &high, &hh) == OL_OK);
    CHECK(g_host.hoverHooks == 1);
    CHECK(r.t->addHoverTextProvider(kPluginA, "Inventory", "Root/*", 10, hoverProvider, &mid, &hm) == OL_OK);
    CHECK(r.t->addHoverTextProvider(kPluginB, nullptr, nullptr, -5, hoverProvider, &low, &hl) == OL_OK);
    CHECK(r.t->addHoverTextProvider(kPluginB, nullptr, "**", -5, hoverProvider, &tie, &ht) == OL_OK);
    StringSink sink;
    sink.text = "Gold";
    uint32_t d = g_host.hooks->hoverText("Inventory", "Root/Gold", 9001, &sink.sink, g_host.core);
    CHECK(d == OL_DECIDE_HANDLED);
    CHECK(sink.text == "Gold: 12 345");
    CHECK((order == std::vector<int> {1, 4, 2})); // priority, ties in registration order; HANDLED stops
    CHECK(high.calls == 0);
    CHECK(mid.last.widget.value == 40 && mid.last.panel.value == 300);
    CHECK(std::strcmp(mid.last.path, "Root/Gold") == 0 && std::strcmp(mid.last.panelName, "Inventory") == 0);
    CHECK(mid.last.structSize == sizeof(ol_uix_hover_query));
    // Another panel: only the unfiltered providers run, nobody handles it.
    order.clear();
    sink.text = "stock";
    d = g_host.hooks->hoverText("Stash", "Root/Gold", 9001, &sink.sink, g_host.core);
    CHECK(d == OL_DECIDE_PASS && sink.text == "stock" && (order == std::vector<int> {1, 4}));
    // CONSUME hides the hover text.
    low.decision = OL_DECIDE_CONSUME;
    d = g_host.hooks->hoverText("Stash", "Root/Gold", 9001, &sink.sink, g_host.core);
    CHECK(d == OL_DECIDE_CONSUME);
    low.decision = OL_DECIDE_PASS;
    // An unknown decision counts as PASS.
    tie.decision = 77;
    order.clear();
    d = g_host.hooks->hoverText("Inventory", "Root/Gold", 9001, &sink.sink, g_host.core);
    CHECK(d == OL_DECIDE_HANDLED && (order == std::vector<int> {1, 4, 2}));
    tie.decision = OL_DECIDE_PASS;
    // A provider that registers another one from inside the chain.
    low.addAnother = true;
    d = g_host.hooks->hoverText("Stash", "Root/Gold", 9001, &sink.sink, g_host.core);
    CHECK(r.svc.HoverProviderCount() == 5);
    // A bad sink from the host is ignored.
    ol_uix_text_sink badSink {};
    CHECK(g_host.hooks->hoverText("Inventory", "Root/Gold", 9001, &badSink, g_host.core) == OL_DECIDE_PASS);
    CHECK(g_host.hooks->hoverText("Inventory", "Root/Gold", 9001, nullptr, g_host.core) == OL_DECIDE_PASS);
    // Removal and the host's hover flag.
    CHECK(r.t->removeHoverTextProvider(kPluginB, hm) == OL_ERR_DENIED);
    CHECK(r.t->removeHoverTextProvider(kPluginA, hm) == OL_OK);
    CHECK(r.t->removeHoverTextProvider(kPluginA, hm) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->addHoverTextProvider(kPluginA, nullptr, nullptr, 0, nullptr, nullptr, &hm) == OL_ERR_INVALID_ARG);
    r.svc.OnPluginUnload(kPluginA);
    r.svc.OnPluginUnload(kPluginB);
    CHECK(r.svc.HoverProviderCount() == 0 && g_host.hoverHooks == 0);
    g_rig = nullptr;
}

void test_ui06_ui07_draw_and_images() {
    Rig r;
    const ol_uix_draw_api* api = nullptr;
    CHECK(r.t->getDrawApi(kPluginA, &api) == OL_OK);
    CHECK(api != nullptr && api->structSize == OL_UIX_DRAW_API_V1_SIZE && api->fillRoundRect != nullptr);
    api->fillRoundRect(nullptr, ol_rect {0, 0, 10, 10}, 3, 0xFF00FF00u);
    api->drawImageRegion(nullptr, ol_image {70}, ol_rect {0, 0, 2, 2}, ol_rect {5, 5, 20, 20}, 0xFFFFFFFFu);
    CHECK(g_host.drawCalls == 2);
    CHECK(r.t->getDrawApi(kPluginA, nullptr) == OL_ERR_INVALID_ARG);

    const uint32_t px[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(r.t->updateImage(kPluginA, ol_image {70}, px) == OL_OK);
    CHECK(g_host.images[8070].size() == 8 && g_host.images[8070][7] == 8);
    CHECK(r.t->updateImage(kPluginA, ol_image {71}, px) == OL_ERR_DENIED);
    CHECK(r.t->updateImage(kPluginA, ol_image {79}, px) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->updateImage(kPluginA, ol_image {70}, nullptr) == OL_ERR_INVALID_ARG);
    // Past maxImageBytes (8192 x 8192 x 4 = the default cap): within it.
    CHECK(r.svc.Limits().maxImageBytes == 8192u * 8192u * 4u);
}

void test_ui08_overlays() {
    Rig r;
    // Order within the layer.
    CHECK(r.t->setOverlayOrder(kPluginA, ol_overlay {60}, -3) == OL_OK);
    CHECK(g_host.placements[8060].layer == OL_LAYER_HUD && g_host.placements[8060].z == -3);
    CHECK(r.t->setOverlayOrder(kPluginA, ol_overlay {61}, 0) == OL_ERR_DENIED);
    CHECK(r.t->setOverlayOrder(kPluginA, ol_overlay {69}, 0) == OL_ERR_STALE_HANDLE);
    // A panel-anchored overlay needs its panel.
    ol_uix_overlay_ext ext {};
    ext.structSize = OL_UIX_OVERLAY_EXT_V1_SIZE;
    ext.flags = OL_UIX_OVERLAY_USER_TOGGLE;
    ext.settingsLabel = "Panel effects";
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {62}, &ext) == OL_ERR_INVALID_ARG);
    ext.anchorPanel = ol_panel {999};
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {62}, &ext) == OL_ERR_STALE_HANDLE);
    ext.anchorPanel = ol_panel {301};
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {62}, &ext) == OL_OK);
    CHECK(g_host.placements[8062].layer == OL_LAYER_PANEL && g_host.placements[8062].anchor == 601);
    // An anchor on another layer is refused; flags are checked; owner only.
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {60}, &ext) == OL_ERR_INVALID_ARG);
    ext.anchorPanel = ol_panel {0};
    ext.flags = 0x8;
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {60}, &ext) == OL_ERR_INVALID_ARG);
    ext.flags = OL_UIX_OVERLAY_USER_TOGGLE;
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {60}, &ext) == OL_OK);
    CHECK(g_host.placements[8060].z == -3); // the order set earlier is kept
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {61}, &ext) == OL_ERR_DENIED);
    ext.structSize = 8;
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {60}, &ext) == OL_ERR_BAD_STRUCT_SIZE);

    // Every plugin's overlays in draw order: layer, zOrder, creation.
    uint32_t n = 0;
    CHECK(r.t->enumOverlays(kPluginB, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL && n == 4);
    ol_uix_overlay_info info[4] {};
    for (auto& i : info) i.structSize = sizeof(i);
    CHECK(r.t->enumOverlays(kPluginB, info, 4, &n) == OL_OK && n == 4);
    CHECK(info[0].overlay.value == 60 && info[0].zOrder == -3); // HUD (1), z -3
    CHECK(info[1].overlay.value == 61);                          // HUD (1), z 1
    CHECK(info[2].overlay.value == 63);                          // UNDER_UI (5)
    CHECK(info[3].overlay.value == 62);                          // PANEL (7)
    CHECK(std::strcmp(info[0].pluginId, "a.plugin") == 0 && std::strcmp(info[0].name, "a.minimap") == 0);
    CHECK(info[0].flags == OL_UIX_OVERLAY_USER_TOGGLE && info[0].userVisible == 1 && info[0].enabled == 1);
    CHECK(info[3].enabled == 0);
    // The user hides one: event and userVisible.
    r.svc.SetOverlayUserVisible(ol_overlay {60}, false);
    r.svc.SetOverlayUserVisible(ol_overlay {60}, false); // no change, no event
    CHECK(std::count(r.events.ids.begin(), r.events.ids.end(), OL_EVENT_OVERLAY_VISIBILITY) == 1);
    CHECK(r.t->enumOverlays(kPluginB, info, 4, &n) == OL_OK && info[0].userVisible == 0);
    // Stride: an older caller that knows up to zOrder (12 bytes).
    unsigned char raw[12 * 4 + 4];
    std::memset(raw, 0x5A, sizeof(raw));
    uint32_t sz = 12;
    std::memcpy(raw, &sz, 4);
    CHECK(r.t->enumOverlays(kPluginB, reinterpret_cast<ol_uix_overlay_info*>(raw), 4, &n) == OL_OK);
    for (int i = 0; i < 4; ++i) {
        uint32_t s = 0, layer = 0;
        std::memcpy(&s, raw + i * 12, 4);
        std::memcpy(&layer, raw + i * 12 + 4, 4);
        CHECK(s == 12);
        const uint32_t want = i < 2 ? static_cast<uint32_t>(OL_LAYER_HUD)
                               : i == 2 ? static_cast<uint32_t>(OL_LAYER_UNDER_UI) : static_cast<uint32_t>(OL_LAYER_PANEL);
        CHECK(layer == want);
    }
    CHECK(raw[48] == 0x5A && raw[51] == 0x5A);
    ol_uix_overlay_info tiny {};
    tiny.structSize = 2;
    CHECK(r.t->enumOverlays(kPluginB, &tiny, 1, &n) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(r.t->enumOverlays(kPluginB, nullptr, 1, &n) == OL_ERR_INVALID_ARG);
    CHECK(r.t->enumOverlays(kPluginB, info, 4, nullptr) == OL_ERR_INVALID_ARG);
}

ol_uix_settings_page_desc pageDesc(const ol_uix_setting_desc* s, uint32_t count, const char* title = "My plugin") {
    ol_uix_settings_page_desc d {};
    d.structSize = OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE;
    d.title = title;
    d.settingCount = count;
    d.settings = s;
    return d;
}

void test_ui09_settings_register() {
    Rig r;
    static const char* const kChoices[] = {"small", "large"};
    ol_uix_setting_desc s[6] = {
        setting(OL_SETTING_HEADER, nullptr, "Display"),
        setting(OL_SETTING_BOOL, "display.enabled", "Enabled", "true"),
        setting(OL_SETTING_INT, "display.size", "Size", "3"),
        setting(OL_SETTING_FLOAT, "display.alpha", "Alpha", "0.5"),
        setting(OL_SETTING_CHOICE, "display.mode", "Mode", "\"small\""),
        setting(OL_SETTING_COLOR, "display.color", "Color", "0xFF00FF00"),
    };
    s[2].minValue = 1;
    s[2].maxValue = 10;
    s[3].maxValue = 1;
    s[4].choices = kChoices;
    s[4].choiceCount = 2;
    ol_uix_settings_page_desc d = pageDesc(s, 6);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &d, &page) == OL_OK);
    CHECK(page.value != 0 && g_host.pages.count(page.value) == 1);
    CHECK(g_host.pageTitles[page.value] == "My plugin");
    const auto& hs = g_host.pages[page.value];
    CHECK(hs.size() == 6 && hs[0].kind == OL_SETTING_HEADER && hs[4].choices.size() == 2 &&
          hs[5].defaultValue == "0xFF00FF00");
    CHECK(r.t->openSettingsPage(kPluginA, page) == OL_OK && g_host.openedPage == page.value);
    CHECK(r.t->openSettingsPage(kPluginB, page) == OL_ERR_DENIED);

    // Stride: settings in a wider caller struct.
    struct Wide {
        ol_uix_setting_desc s;
        uint64_t pad[2];
    };
    Wide w[2] {};
    w[0].s = setting(OL_SETTING_STRING, "name", "Name", "'literal'");
    w[1].s = setting(OL_SETTING_HOTKEY, "key", "Hotkey");
    w[0].s.structSize = w[1].s.structSize = sizeof(Wide);
    ol_uix_settings_page_desc wd = pageDesc(&w[0].s, 2, nullptr);
    ol_settings_page wp {};
    CHECK(r.t->registerSettingsPage(kPluginA, &wd, &wp) == OL_OK);
    CHECK(g_host.pages[wp.value].size() == 2 && g_host.pages[wp.value][1].key == "key");
    CHECK(g_host.pageTitles[wp.value] == "<plugin>");

    // Validation.
    ol_settings_page bad {};
    ol_uix_setting_desc v[2] = {setting(OL_SETTING_BOOL, "a", "A", "true"), setting(OL_SETTING_BOOL, "a", "dup")};
    ol_uix_settings_page_desc vd = pageDesc(v, 2);
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // duplicate key
    v[1] = setting(OL_SETTING_BOOL, "b", "B", "yes");
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // bad default
    v[1] = setting(OL_SETTING_INT, "b", "B", "11");
    v[1].minValue = 0;
    v[1].maxValue = 10;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // default out of range
    v[1] = setting(OL_SETTING_INT, "b", "B");
    v[1].minValue = 5;
    v[1].maxValue = 1;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // min > max
    v[1] = setting(OL_SETTING_CHOICE, "b", "B");
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // no choices
    v[1] = setting(9, "b", "B");
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG);
    v[1] = setting(OL_SETTING_BOOL, nullptr, "B");
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // no key
    v[1] = setting(OL_SETTING_BOOL, "b", nullptr);
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG); // no label
    v[1] = setting(OL_SETTING_BOOL, "b", "B");
    v[1].structSize = 16;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    v[0].structSize = 16;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    v[0] = setting(OL_SETTING_BOOL, "a", "A");
    v[1] = setting(OL_SETTING_BOOL, "b", "B");
    vd.settingCount = 0;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG);
    vd.settingCount = 2;
    vd.flags = 1;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_INVALID_ARG);
    vd.flags = 0;
    vd.structSize = 8;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    vd.structSize = OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE;
    // A key whose type in the plugin's table differs from the kind.
    ConfigValue str;
    str.type = ConfigType::String;
    str.s = "on";
    r.config.at(kPluginA, "b") = str;
    CHECK(r.t->registerSettingsPage(kPluginA, &vd, &bad) == OL_ERR_TYPE_MISMATCH);
    // Over the per-page cap.
    std::vector<ol_uix_setting_desc> many(r.svc.Limits().maxSettingsPerPage + 1, setting(OL_SETTING_HEADER, nullptr, "h"));
    ol_uix_settings_page_desc md = pageDesc(many.data(), static_cast<uint32_t>(many.size()));
    CHECK(r.t->registerSettingsPage(kPluginA, &md, &bad) == OL_ERR_LIMIT);
    CHECK(r.svc.SettingsPageCount() == 2);
    // Removal.
    CHECK(r.t->removeSettingsPage(kPluginB, page) == OL_ERR_DENIED);
    CHECK(r.t->removeSettingsPage(kPluginA, page) == OL_OK);
    CHECK(g_host.pages.count(page.value) == 0);
    CHECK(r.t->removeSettingsPage(kPluginA, page) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->openSettingsPage(kPluginA, page) == OL_ERR_STALE_HANDLE);
}

void test_ui09_settings_apply_reset() {
    Rig r;
    static const char* const kChoices[] = {"small", "large"};
    ol_uix_setting_desc s[7] = {
        setting(OL_SETTING_BOOL, "enabled", "Enabled", "true"),
        setting(OL_SETTING_INT, "size", "Size", "3"),
        setting(OL_SETTING_FLOAT, "alpha", "Alpha", "0.5"),
        setting(OL_SETTING_CHOICE, "mode", "Mode", "\"small\""),
        setting(OL_SETTING_STRING, "label", "Label", "\"hi\""),
        setting(OL_SETTING_BOOL, "locked", "Locked", "false"),
        setting(OL_SETTING_HEADER, nullptr, "Section"),
    };
    s[1].minValue = 1;
    s[1].maxValue = 10;
    s[2].maxValue = 1;
    s[3].choices = kChoices;
    s[3].choiceCount = 2;
    s[5].flags = OL_SETTING_FLAG_READONLY;
    // An integer already in the table for the FLOAT setting is accepted.
    ConfigValue one;
    one.type = ConfigType::Int;
    one.i = 1;
    r.config.at(kPluginA, "alpha") = one;
    ol_uix_settings_page_desc d = pageDesc(s, 7);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &d, &page) == OL_OK);
    const auto* hooks = g_host.hooks;
    void* core = g_host.core;

    // Values: from the table when set, else the default.
    StringSink v;
    CHECK(hooks->settingValue(page.value, "alpha", &v.sink, core) == OL_OK && v.text == "1");
    v.text.clear();
    CHECK(hooks->settingValue(page.value, "size", &v.sink, core) == OL_OK && v.text == "3");
    v.text.clear();
    CHECK(hooks->settingValue(page.value, "nope", &v.sink, core) == OL_ERR_NOT_FOUND);
    CHECK(hooks->settingValue(page.value, "size", nullptr, core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingValue(999999, "size", &v.sink, core) == OL_ERR_STALE_HANDLE);

    // APPLY: one call per edited setting, then the end of the apply.
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", "7", core) == OL_OK);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "enabled", "false", core) == OL_OK);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "alpha", "1.0", core) == OL_OK); // unchanged (1)
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "mode", "\"large\"", core) == OL_OK);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "label", "\"tab\\there \\u00e9\"", core) == OL_OK);
    CHECK(r.events.settings.empty());
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_OK);
    CHECK(r.events.settings.size() == 1);
    CHECK(r.events.settings[0].changed == 4 && r.events.settings[0].action == OL_SETTINGS_APPLY);
    CHECK(r.events.settings[0].page.value == page.value && r.events.targets.back() == kPluginA.value);
    CHECK(r.config.at(kPluginA, "size").i == 7);
    CHECK(r.config.at(kPluginA, "enabled").b == false);
    CHECK(r.config.at(kPluginA, "mode").s == "large");
    CHECK(r.config.at(kPluginA, "label").s == "tab\there \xC3\xA9");
    v.text.clear();
    CHECK(hooks->settingValue(page.value, "label", &v.sink, core) == OL_OK && v.text == "\"tab\\there \xC3\xA9\"");
    // Refused edits change nothing.
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", "11", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", "3.5", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", "03", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "alpha", "1.5", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "alpha", "nan", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "mode", "\"huge\"", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "label", "\"unterminated", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "enabled", "1", core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "locked", "true", core) == OL_ERR_DENIED);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "missing", "true", core) == OL_ERR_NOT_FOUND);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", nullptr, core) == OL_ERR_INVALID_ARG);
    CHECK(hooks->settingsAction(page.value, 9, "size", "1", core) == OL_ERR_INVALID_ARG);
    CHECK(r.config.at(kPluginA, "size").i == 7);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_OK);
    CHECK(r.events.settings.back().changed == 0);

    // RESET one setting, then the page.
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_RESET, "size", nullptr, core) == OL_OK);
    CHECK(r.config.at(kPluginA, "size").i == 3);
    CHECK(r.events.settings.back().action == OL_SETTINGS_RESET && r.events.settings.back().changed == 1);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_RESET, nullptr, nullptr, core) == OL_OK);
    // enabled, alpha (1 -> 0.5), mode and label; size is already 3, locked is read-only.
    CHECK(r.events.settings.back().changed == 4);
    CHECK(r.config.at(kPluginA, "alpha").type == ConfigType::Float && r.config.at(kPluginA, "alpha").f == 0.5);
    CHECK(r.config.at(kPluginA, "enabled").b && r.config.at(kPluginA, "label").s == "hi");
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_RESET, "locked", nullptr, core) == OL_ERR_DENIED);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_RESET, "nope", nullptr, core) == OL_ERR_NOT_FOUND);

    // A refused value drops the whole batch: nothing is written and no event fires.
    const size_t events = r.events.settings.size();
    size_t batches = r.config.batches.size();
    const int sets = r.config.sets;
    const auto apply = [&](const char* key, const char* value) {
        return hooks->settingsAction(page.value, OL_SETTINGS_APPLY, key, value, core);
    };
    CHECK(apply("size", "8") == OL_OK);
    CHECK(apply("alpha", "9") == OL_ERR_INVALID_ARG);
    CHECK(r.config.sets == sets && r.config.batches.size() == batches && r.events.settings.size() == events);
    CHECK(apply(nullptr, nullptr) == OL_OK);
    CHECK(r.events.settings.back().changed == 0 && r.config.at(kPluginA, "size").i == 3);

    // Accepted values are written by one setBatch: the last of a repeated key, unchanged ones left out.
    CHECK(apply("size", "8") == OL_OK && apply("alpha", "0.5") == OL_OK && apply("enabled", "false") == OL_OK);
    CHECK(apply("size", "9") == OL_OK);
    CHECK(r.config.sets == sets && r.config.at(kPluginA, "size").i == 3);
    CHECK(apply(nullptr, nullptr) == OL_OK);
    CHECK(r.config.batches.size() == batches + 1);
    CHECK((r.config.batches.back() == std::vector<std::string> {"size", "enabled"}));
    CHECK(r.config.at(kPluginA, "size").i == 9 && !r.config.at(kPluginA, "enabled").b);
    CHECK(r.events.settings.back().changed == 2);

    // A failed write is reported, raises nothing and is not retried by the next apply.
    const size_t raised = r.events.settings.size();
    r.config.batchResult = OL_ERR_INTERNAL;
    CHECK(apply("size", "2") == OL_OK);
    CHECK(apply(nullptr, nullptr) == OL_ERR_INTERNAL);
    CHECK(r.events.settings.size() == raised && r.config.at(kPluginA, "size").i == 9);
    r.config.batchResult = OL_OK;
    CHECK(apply(nullptr, nullptr) == OL_OK && r.events.settings.back().changed == 0);

    // A reset supersedes what was staged for its key only.
    CHECK(apply("size", "4") == OL_OK && apply("enabled", "true") == OL_OK);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_RESET, "size", nullptr, core) == OL_OK);
    CHECK(apply(nullptr, nullptr) == OL_OK);
    CHECK(r.config.at(kPluginA, "size").i == 3 && r.config.at(kPluginA, "enabled").b);
    CHECK((r.config.batches.back() == std::vector<std::string> {"enabled"}));

    // No config store: apply cannot write.
    r.svc.SetConfig(nullptr);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "size", "2", core) == OL_ERR_UNAVAILABLE);
}

void test_ui09_settings_owner_name() {
    Rig r;
    std::vector<uint64_t> asked;
    r.svc.SetOwnerNameResolver([&](uint64_t owner) {
        asked.push_back(owner);
        return owner == kPluginA.value ? std::string("Plugin A") : std::string();
    });
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc untitled = pageDesc(s, 1, nullptr);
    ol_uix_settings_page_desc titled = pageDesc(s, 1, "Own title");
    ol_settings_page named {}, own {}, nameless {};
    CHECK(r.t->registerSettingsPage(kPluginA, &untitled, &named) == OL_OK);
    CHECK(g_host.pageTitles[named.value] == "Plugin A");
    CHECK(r.t->registerSettingsPage(kPluginA, &titled, &own) == OL_OK);
    CHECK(g_host.pageTitles[own.value] == "Own title");
    CHECK(r.t->registerSettingsPage(kPluginB, &untitled, &nameless) == OL_OK);
    CHECK(g_host.pageTitles[nameless.value] == "<plugin>"); // no name known: still NULL
    CHECK((asked == std::vector<uint64_t> {kPluginA.value, kPluginB.value}));

    // Off the UI thread the name is asked when the host gets the page.
    std::vector<std::function<void()>> tasks;
    r.svc.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    asked.clear();
    ol_settings_page queued {};
    std::thread([&] { CHECK(r.t->registerSettingsPage(kPluginA, &untitled, &queued) == OL_OK); }).join();
    CHECK(asked.empty() && tasks.size() == 1);
    for (auto& task : tasks) task();
    CHECK(g_host.pageTitles[queued.value] == "Plugin A");

    r.svc.SetOwnerNameResolver({});
    ol_settings_page unset {};
    CHECK(r.t->registerSettingsPage(kPluginA, &untitled, &unset) == OL_OK);
    CHECK(g_host.pageTitles[unset.value] == "<plugin>");
}

void test_ui09_settings_closed_plugin() {
    Rig r;
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_INT, "size", "Size", "3")};
    s[0].maxValue = 10;
    ol_uix_settings_page_desc sd = pageDesc(s, 1);
    ol_settings_page a {}, b {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &a) == OL_OK);
    CHECK(r.t->registerSettingsPage(kPluginB, &sd, &b) == OL_OK);
    const auto* hooks = g_host.hooks;
    void* core = g_host.core;

    // A running settings call counts as a call of the plugin, so its unload waits for it.
    int busy = 0;
    r.config.probe = [&] { busy += r.svc.PluginIdle(kPluginA) ? 0 : 1; };
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_APPLY, "size", "7", core) == OL_OK);
    CHECK(busy == 1); // get
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_OK);
    CHECK(busy == 3); // get, set
    StringSink v;
    CHECK(hooks->settingValue(a.value, "size", &v.sink, core) == OL_OK && v.text == "7");
    CHECK(busy == 4 && r.svc.PluginIdle(kPluginA));
    r.config.probe = {};
    r.events.settings.clear();

    r.svc.ClosePlugin(kPluginA);
    const int sets = r.config.sets;
    v.text.clear();
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_APPLY, "size", "2", core) == OL_ERR_STALE_HANDLE);
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_ERR_STALE_HANDLE);
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_RESET, "size", nullptr, core) == OL_ERR_STALE_HANDLE);
    CHECK(hooks->settingsAction(a.value, OL_SETTINGS_RESET, nullptr, nullptr, core) == OL_ERR_STALE_HANDLE);
    CHECK(hooks->settingValue(a.value, "size", &v.sink, core) == OL_ERR_STALE_HANDLE && v.text.empty());
    CHECK(r.config.sets == sets && r.config.at(kPluginA, "size").i == 7);
    CHECK(r.events.settings.empty());

    // The other plugin's page works as before.
    CHECK(hooks->settingsAction(b.value, OL_SETTINGS_APPLY, "size", "2", core) == OL_OK);
    CHECK(hooks->settingsAction(b.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_OK);
    CHECK(r.events.settings.size() == 1 && r.events.settings[0].changed == 1);
}

void test_ui09_settings_remove_plugin_pages() {
    Rig r;
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(s, 1);
    ol_settings_page a1 {}, a2 {}, b {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &a1) == OL_OK);
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &a2) == OL_OK);
    CHECK(r.t->registerSettingsPage(kPluginB, &sd, &b) == OL_OK);

    r.svc.ClosePlugin(kPluginA);
    r.svc.RemovePluginPages(kPluginA);
    CHECK(g_host.pages.size() == 1 && g_host.pages.count(b.value) == 1);
    CHECK(g_host.pageRemovals == 2 && r.svc.SettingsPageCount() == 1);
    CHECK(g_host.hooks->settingsAction(a1.value, OL_SETTINGS_RESET, nullptr, nullptr, g_host.core) ==
          OL_ERR_STALE_HANDLE);
    r.svc.RemovePluginPages(kPluginA);
    r.svc.OnPluginUnload(kPluginA);
    CHECK(g_host.pageRemovals == 2 && r.svc.SettingsPageCount() == 1);

    // Off the UI thread the host removal is posted, and an unload before it runs does not repeat it.
    std::vector<std::function<void()>> tasks;
    r.svc.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    std::thread([&] {
        r.svc.RemovePluginPages(kPluginB);
        r.svc.OnPluginUnload(kPluginB);
    }).join();
    CHECK(r.svc.SettingsPageCount() == 0 && g_host.pageRemovals == 2 && g_host.pages.size() == 1);
    for (auto& task : tasks) task();
    CHECK(g_host.pageRemovals == 3 && g_host.pages.empty());
}

// A plugin closed and swept while its registration is under way leaves no page behind.
void test_ui09_settings_close_during_register() {
    Rig r;
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(s, 1);
    r.config.probe = [&] {
        r.svc.ClosePlugin(kPluginA);
        r.svc.RemovePluginPages(kPluginA);
    };
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &page) == OL_ERR_STALE_HANDLE);
    CHECK(page.value == 0 && g_host.pages.empty() && r.svc.SettingsPageCount() == 0);
}

void test_wrong_thread() {
    Rig r;
    // Records to remove, made on the UI thread.
    ol_uix_patch_op o[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc pd = patchDesc("Inventory", o, 1, 0);
    ol_layout_patch patch {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &pd, &patch) == OL_OK);
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.callback = [](const ol_uix_widget_event*, void*) noexcept {};
    ol_widget_listener listener {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &listener) == OL_OK);
    ol_hover_provider hover {};
    CHECK(r.t->addHoverTextProvider(kPluginA, nullptr, nullptr, 0,
                                    [](const ol_uix_hover_query*, const ol_uix_text_sink*, void*) noexcept {
                                        return OL_DECIDE_PASS;
                                    },
                                    nullptr, &hover) == OL_OK);
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &page) == OL_OK);

    r.svc.SetUiThread(std::this_thread::get_id(), [](std::function<void()>) {});
    ol_layout_patch attachPatch {};
    std::thread other([&] {
        CHECK(r.t->setWidgetFrame(kPluginA, ol_widget {40}, 1) == OL_ERR_WRONG_THREAD);
        ol_panel p {};
        CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_STASH, &p) == OL_ERR_WRONG_THREAD);
        // The five calls of the review: refused off the UI thread after attach.
        ol_layout_patch lp {};
        CHECK(r.t->registerLayoutPatch(kPluginA, &pd, &lp) == OL_ERR_WRONG_THREAD);
        CHECK(r.t->removeLayoutPatch(kPluginA, patch) == OL_ERR_WRONG_THREAD);
        CHECK(r.t->removeWidgetListener(kPluginA, listener) == OL_ERR_WRONG_THREAD);
        CHECK(r.t->removeHoverTextProvider(kPluginA, hover) == OL_ERR_WRONG_THREAD);
        CHECK(r.t->removeSettingsPage(kPluginA, page) == OL_ERR_WRONG_THREAD);
        // ANY functions still work.
        ol_uix_limits l {};
        l.structSize = sizeof(l);
        CHECK(r.t->getLimits(kPluginA, &l) == OL_OK);
        const ol_uix_draw_api* api = nullptr;
        CHECK(r.t->getDrawApi(kPluginA, &api) == OL_OK);
        uint32_t n = 0;
        CHECK(r.t->enumOverlays(kPluginA, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL);
        ol_settings_page anyPage {};
        CHECK(r.t->registerSettingsPage(kPluginB, &sd, &anyPage) == OL_OK); // ANY
    });
    other.join();
    // Nothing changed.
    CHECK(r.svc.PatchCount() == 1 && r.svc.ListenerCount() == 1 && r.svc.HoverProviderCount() == 1);
    CHECK(r.svc.SettingsPageCount() == 2);

    // During OL_PHASE_ATTACH, layout patches may come from any thread.
    r.svc.SetPhase(OL_PHASE_ATTACH);
    std::thread attach([&] {
        CHECK(r.t->registerLayoutPatch(kPluginA, &pd, &attachPatch) == OL_OK);
        CHECK(r.t->removeLayoutPatch(kPluginA, patch) == OL_OK);
        // Not the other UI calls.
        CHECK(r.t->removeWidgetListener(kPluginA, listener) == OL_ERR_WRONG_THREAD);
    });
    attach.join();
    CHECK(r.svc.PatchCount() == 1);
    // After attach: the UI thread only again.
    r.svc.SetPhase(OL_PHASE_RUNNING);
    std::thread late([&] {
        ol_layout_patch lp {};
        CHECK(r.t->registerLayoutPatch(kPluginA, &pd, &lp) == OL_ERR_WRONG_THREAD);
        CHECK(r.t->removeLayoutPatch(kPluginA, attachPatch) == OL_ERR_WRONG_THREAD);
    });
    late.join();
    // On the UI thread every call works.
    CHECK(r.t->setWidgetFrame(kPluginA, ol_widget {40}, 1) == OL_OK);
    CHECK(r.t->removeLayoutPatch(kPluginA, attachPatch) == OL_OK);
    CHECK(r.t->removeWidgetListener(kPluginA, listener) == OL_OK);
    CHECK(r.t->removeHoverTextProvider(kPluginA, hover) == OL_OK);
    CHECK(r.t->removeSettingsPage(kPluginA, page) == OL_OK);
}

void test_unload_cleanup() {
    Rig r;
    ol_uix_patch_op a[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_patch_op b[1] = {op(OL_PATCH_OP_HIDE, "Root/Grid")};
    ol_layout_patch pa {}, pb {};
    ol_uix_layout_patch_desc da = patchDesc("Inventory", a, 1, 0);
    ol_uix_layout_patch_desc db = patchDesc("Inventory", b, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &da, &pa) == OL_OK);
    CHECK(r.t->registerLayoutPatch(kPluginB, &db, &pb) == OL_OK);
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(s, 1);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &page) == OL_OK);
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_HOVER_LEAVE;
    ld.callback = [](const ol_uix_widget_event*, void*) noexcept {};
    ol_widget_listener wl {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_OK);
    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_STASH;
    cd.name = "a.child";
    ol_panel child {};
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &child) == OL_OK);
    CHECK(r.t->setOverlayOrder(kPluginA, ol_overlay {60}, 9) == OL_OK);

    r.svc.OnPluginUnload(kPluginA);
    CHECK(r.svc.PatchCount() == 1 && r.svc.SettingsPageCount() == 0 && r.svc.ListenerCount() == 0);
    CHECK(g_host.layoutOps["Inventory"].size() == 1 && g_host.layoutOps["Inventory"][0].path == "Root/Grid");
    CHECK(g_host.pages.empty() && g_host.eventMask == 0);
    CHECK(r.t->removeLayoutPatch(kPluginA, pa) == OL_ERR_STALE_HANDLE);
    // The child layout name is free again; the overlay order override is gone.
    CHECK(r.t->attachChildLayout(kPluginB, &cd, &child) == OL_OK);
    uint32_t n = 0;
    ol_uix_overlay_info info[4] {};
    info[0].structSize = sizeof(info[0]);
    CHECK(r.t->enumOverlays(kPluginB, info, 4, &n) == OL_OK);
    bool found = false;
    for (uint32_t i = 0; i < n; ++i) {
        if (info[i].overlay.value == 60) found = info[i].zOrder == 5;
    }
    CHECK(found);
}

std::vector<std::string> g_siteClicks;

// A listener or hover provider still running, even one that removed itself, is waited out by the unload.
struct SlowListener {
    std::atomic<bool> entered {false};
    std::atomic<bool> finished {false};
    ol_widget_listener self {};
    ol_hover_provider hover {};
    void run() {
        entered = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        finished = true;
    }
};

void test_unload_drains_listeners() {
    Rig r;
    for (const bool hover : {false, true}) {
        SlowListener slow;
        const ol_plugin plugin {hover ? uint64_t {71} : uint64_t {70}};
        std::thread firer;
        if (hover) {
            CHECK(r.t->addHoverTextProvider(plugin, nullptr, nullptr, 0,
                                            [](const ol_uix_hover_query*, const ol_uix_text_sink*, void* ud) noexcept {
                                                auto* s = static_cast<SlowListener*>(ud);
                                                CHECK(g_rig->t->removeHoverTextProvider(ol_plugin {71}, s->hover) == OL_OK);
                                                s->run();
                                                return static_cast<uint32_t>(OL_DECIDE_PASS);
                                            },
                                            &slow, &slow.hover) == OL_OK);
        } else {
            ol_uix_widget_listener_desc ld {};
            ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
            ld.eventMask = OL_WIDGET_EV_CLICK;
            ld.userData = &slow;
            ld.callback = [](const ol_uix_widget_event*, void* ud) noexcept {
                auto* s = static_cast<SlowListener*>(ud);
                CHECK(g_rig->t->removeWidgetListener(ol_plugin {70}, s->self) == OL_OK);
                s->run();
            };
            CHECK(r.t->addWidgetListener(plugin, &ld, &slow.self) == OL_OK);
        }
        g_rig = &r;
        firer = std::thread([&] {
            if (hover) {
                StringSink sink;
                g_host.hooks->hoverText("Inventory", "Root/Gold", 0, &sink.sink, g_host.core);
            } else {
                ol_ui_ext_be_widget_event ev {};
                ev.structSize = sizeof(ev);
                ev.kind = OL_WIDGET_EV_CLICK;
                g_host.hooks->widgetEvent(&ev, g_host.core);
            }
        });
        while (!slow.entered) std::this_thread::yield();
        r.svc.OnPluginUnload(plugin);
        CHECK(slow.finished.load());
        firer.join();
        g_rig = nullptr;
    }
}

// From the start of an unload the plugin registers nothing more, so the sweep leaves nothing behind.
void test_unload_closes_registration() {
    Rig r;
    r.svc.QuiescePlugin(kPluginA);
    ol_uix_patch_op ops[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc pd = patchDesc("Inventory", ops, 1, 0);
    ol_layout_patch patch {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &pd, &patch) == OL_ERR_STALE_HANDLE);
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.callback = [](const ol_uix_widget_event*, void*) noexcept {};
    ol_widget_listener listener {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &listener) == OL_ERR_STALE_HANDLE);
    ol_hover_provider hover {};
    CHECK(r.t->addHoverTextProvider(kPluginA, nullptr, nullptr, 0,
                                    [](const ol_uix_hover_query*, const ol_uix_text_sink*, void*) noexcept {
                                        return static_cast<uint32_t>(OL_DECIDE_PASS);
                                    },
                                    nullptr, &hover) == OL_ERR_STALE_HANDLE);
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &page) == OL_ERR_STALE_HANDLE);
    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_STASH;
    cd.name = "late.child";
    ol_panel child {};
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &child) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->setOverlayOrder(kPluginA, ol_overlay {60}, 9) == OL_ERR_STALE_HANDLE);
    ol_uix_overlay_ext ext {};
    ext.structSize = OL_UIX_OVERLAY_EXT_V1_SIZE;
    CHECK(r.t->setOverlayExt(kPluginA, ol_overlay {60}, &ext) == OL_ERR_STALE_HANDLE);
    CHECK(r.svc.PatchCount() == 0 && r.svc.ListenerCount() == 0 && r.svc.HoverProviderCount() == 0);
    CHECK(r.svc.SettingsPageCount() == 0);
    // Other plugins are unaffected.
    CHECK(r.t->addWidgetListener(kPluginB, &ld, &listener) == OL_OK);
}

void test_fakegame_site_backend() {
    // The service driven through the fakegame site's backend; the slots the
    // site leaves NULL answer OL_ERR_UNSUPPORTED.
    Rig r(false);
    CHECK(r.svc.Bind(&ol_fakegame_ui_ext_backend, nullptr) == OL_OK);
    r.objects.panels[310] = {0x6001, 0, 0};
    r.objects.widgets[50] = {0x9001, 0, 310};
    r.objects.widgets[51] = {0x9003, 0, 310};
    ol_uix_limits l {};
    l.structSize = sizeof(l);
    CHECK(r.t->getLimits(kPluginA, &l) == OL_OK && l.maxPanelsPerPlugin == 2048);
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_INVENTORY) == OL_OK);
    CHECK(r.t->canAttachToStockPanel(kPluginA, OL_STOCK_PANEL_PARTY) == OL_ERR_NOT_FOUND);
    ol_panel stock {};
    CHECK(r.t->getStockPanel(kPluginA, OL_STOCK_PANEL_INVENTORY, &stock) == OL_OK && stock.value == 310);
    ol_uix_child_layout_desc cd {};
    cd.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
    cd.stockPanel = OL_STOCK_PANEL_INVENTORY;
    cd.name = "a.site-child";
    ol_panel child {};
    CHECK(r.t->attachChildLayout(kPluginA, &cd, &child) == OL_OK && child.value != 0);
    // Layout patches against the site's stock Inventory layout.
    ol_uix_patch_op ok[2] = {op(OL_PATCH_OP_ADD, "Root/Badge", "Root", nullptr, "{}"), op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", ok, 2, 0);
    ol_layout_patch lp {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &d, &lp) == OL_OK);
    ol_uix_patch_op missing[1] = {op(OL_PATCH_OP_MOVE, "Root/Nope")};
    ol_uix_layout_patch_desc dm = patchDesc("Inventory", missing, 1, 0);
    ol_layout_patch lm {};
    CHECK(r.t->registerLayoutPatch(kPluginA, &dm, &lm) == OL_ERR_NOT_FOUND);
    ol_uix_layout_patch_desc dn = patchDesc("Unknown", ok, 1, 0);
    CHECK(r.t->registerLayoutPatch(kPluginA, &dn, &lm) == OL_ERR_NOT_FOUND);
    CHECK(r.t->removeLayoutPatch(kPluginA, lp) == OL_OK);
    // Hit-testing every widget under a point, topmost first.
    ol_widget hits[4] {};
    uint32_t n = 0;
    CHECK(r.t->hitTestAll(kPluginA, 30, 255, hits, 4, &n) == OL_OK && n == 2);
    CHECK(hits[0].value == 51 && hits[1].value == 50);
    char path[32];
    size_t len = 0;
    CHECK(r.t->getWidgetPath(kPluginA, hits[0], path, sizeof(path), &len) == OL_OK && std::strcmp(path, "Root/Gold") == 0);
    // A listener; the site reports clicks only while the core asks for them.
    g_siteClicks.clear();
    ol_uix_widget_listener_desc ld {};
    ld.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    ld.eventMask = OL_WIDGET_EV_CLICK;
    ld.panel = "Inventory";
    ld.pathPattern = "Root/*";
    ld.callback = [](const ol_uix_widget_event* e, void*) noexcept { g_siteClicks.emplace_back(e->path); };
    ol_widget_listener wl {};
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_OK);
    CHECK(ol_fakegame_ui_ext_event_mask() == OL_WIDGET_EV_CLICK && ol_fakegame_ui_ext_hover_hooks() == 0);
    ol_fakegame_ui_ext_click(30, 255);
    ol_fakegame_ui_ext_click(200, 290); // Root only: not under Root/*
    CHECK(g_siteClicks.size() == 1 && g_siteClicks[0] == "Root/Gold");
    CHECK(r.t->removeWidgetListener(kPluginA, wl) == OL_OK);
    CHECK(ol_fakegame_ui_ext_event_mask() == 0);
    ol_fakegame_ui_ext_click(30, 255);
    CHECK(g_siteClicks.size() == 1);
    // What this host leaves out.
    CHECK(r.t->setWidgetOpacity(kPluginA, hits[0], 0.5f) == OL_ERR_UNSUPPORTED);
    const ol_uix_draw_api* api = nullptr;
    CHECK(r.t->getDrawApi(kPluginA, &api) == OL_ERR_UNSUPPORTED);
    ol_uix_setting_desc s[1] = {setting(OL_SETTING_BOOL, "x", "X")};
    ol_uix_settings_page_desc sd = pageDesc(s, 1);
    ol_settings_page page {};
    CHECK(r.t->registerSettingsPage(kPluginA, &sd, &page) == OL_ERR_UNSUPPORTED);
    // Unbinding takes the hooks and the event mask back from the site.
    CHECK(r.t->addWidgetListener(kPluginA, &ld, &wl) == OL_OK);
    r.svc.Unbind();
    CHECK(ol_fakegame_ui_ext_event_mask() == 0);
    ol_fakegame_ui_ext_click(30, 255);
    CHECK(g_siteClicks.size() == 1);
}

// The settings pages the fake menu saw, and from which thread.
std::vector<std::string> g_menu;
std::thread::id g_menuThread;
std::atomic<int> g_menuOffThread {0};
std::atomic<int32_t> g_menuAddResult {OL_OK};

void menuCall(const char* what, uint64_t page) {
    if (std::this_thread::get_id() != g_menuThread) ++g_menuOffThread;
    g_menu.push_back(std::string(what) + ":" + std::to_string(page));
}

// registerSettingsPage is ANY: off the UI thread the host builds the page only when that thread gets to it.
void test_ui09_settings_off_ui_thread() {
    ol_ui_ext_backend backend = fullBackend();
    backend.addSettingsPage = [](uint64_t page, const ol_uix_settings_page_desc*, void*) OL_NOEXCEPT -> int32_t {
        menuCall("add", page);
        return g_menuAddResult;
    };
    backend.removeSettingsPage = [](uint64_t page, void*) OL_NOEXCEPT -> int32_t {
        menuCall("remove", page);
        return OL_OK;
    };
    backend.openSettingsPage = [](uint64_t page, void*) OL_NOEXCEPT -> int32_t {
        menuCall("open", page);
        return OL_OK;
    };
    std::vector<std::function<void()>> tasks;
    const auto runUi = [&] {
        std::vector<std::function<void()>> queued;
        queued.swap(tasks);
        for (auto& task : queued) task();
    };
    UiExtService service;
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    g_menuThread = std::this_thread::get_id();
    service.SetUiThread(g_menuThread, [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    const auto registerOffThread = [&](ol_plugin self) {
        ol_settings_page page {};
        std::thread([&] { CHECK(service.RegisterSettingsPage(self, &sd, &page) == OL_OK); }).join();
        return page;
    };
    const auto entry = [](const char* what, ol_settings_page page) { return std::string(what) + ":" + std::to_string(page.value); };

    const ol_settings_page first = registerOffThread(kPluginA);
    CHECK(first.value != 0);
    CHECK(g_menu.empty());
    runUi();
    CHECK(g_menu == std::vector<std::string> {entry("add", first)});

    // Opened before its turn: added first, and not a second time.
    const ol_settings_page second = registerOffThread(kPluginA);
    g_menu.clear();
    CHECK(service.OpenSettingsPage(kPluginA, second) == OL_OK);
    runUi();
    CHECK((g_menu == std::vector<std::string> {entry("add", second), entry("open", second)}));

    // Removed or unloaded before its turn: the host never hears of the page.
    const ol_settings_page removed = registerOffThread(kPluginB);
    g_menu.clear();
    CHECK(service.RemoveSettingsPage(kPluginB, removed) == OL_OK);
    (void)registerOffThread(kPluginB);
    service.OnPluginUnload(kPluginB);
    runUi();
    CHECK(g_menu.empty());

    // A host refusal at that point drops the page.
    g_menuAddResult = OL_ERR_LIMIT;
    const ol_settings_page refused = registerOffThread(kPluginA);
    runUi();
    CHECK(service.OpenSettingsPage(kPluginA, refused) == OL_ERR_STALE_HANDLE);
    CHECK(service.SettingsPageCount() == 2);
    CHECK(g_menuOffThread == 0);
}

// A backend call a posted cleanup stops in, until the test lets it go.
std::atomic<bool> g_inRemovePage {false};
std::atomic<bool> g_releaseRemovePage {false};
std::atomic<int> g_pagesRemoved {0};

// Teardown races a cleanup queued for the UI thread: a running one finishes before the service goes, one
// that has not started does nothing, and the host drops what is left before teardown returns.
void test_unload_teardown_race() {
    ol_ui_ext_backend backend = fullBackend();
    backend.removeSettingsPage = [](uint64_t page, void*) OL_NOEXCEPT -> int32_t {
        g_inRemovePage = true;
        for (int i = 0; i < 2000 && !g_releaseRemovePage; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        g_pagesRemoved += static_cast<int>(g_host.pages.erase(page));
        return OL_OK;
    };
    backend.discardSessionUi = [](void*) OL_NOEXCEPT -> int32_t {
        g_pagesRemoved += static_cast<int>(g_host.pages.size());
        g_host.pages.clear();
        return OL_OK;
    };
    g_host = FakeHost {};
    std::vector<std::function<void()>> tasks;
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    service->SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(service->RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    CHECK(service->RegisterSettingsPage(kPluginB, &sd, &page) == OL_OK);
    // Unloads off the UI thread queue the host cleanup.
    std::thread([&] {
        service->OnPluginUnload(kPluginA);
        service->OnPluginUnload(kPluginB);
    }).join();
    CHECK(tasks.size() == 2);
    CHECK(g_host.pages.size() == 2);
    if (tasks.size() != 2) return;

    std::thread ui(tasks[0]);
    while (!g_inRemovePage) std::this_thread::yield();
    std::atomic<bool> destroyed {false};
    std::thread teardown([&] {
        service.reset();
        destroyed = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!destroyed);
    g_releaseRemovePage = true;
    ui.join();
    teardown.join();
    CHECK(g_pagesRemoved == 2);
    CHECK(g_host.pages.empty());
    tasks[1]();
    CHECK(g_pagesRemoved == 2);
}

// Teardown on the UI thread does the cancelled removals itself, and takes the live plugins' UI back too.
void test_teardown_on_ui_thread() {
    ol_ui_ext_backend backend = fullBackend();
    g_host = FakeHost {};
    std::vector<std::function<void()>> tasks;
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    service->SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(service->RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    CHECK(service->RegisterSettingsPage(kPluginB, &sd, &page) == OL_OK);
    CHECK(service->RegisterSettingsPage(ol_plugin {33}, &sd, &page) == OL_OK);
    ol_uix_patch_op hide[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", hide, 1, 0);
    ol_layout_patch patch {};
    CHECK(service->RegisterLayoutPatch(kPluginA, &d, &patch) == OL_OK);
    std::thread([&] {
        service->OnPluginUnload(kPluginA);
        service->OnPluginUnload(kPluginB);
    }).join();
    CHECK(tasks.size() == 2 && g_host.pages.size() == 3 && g_host.layoutOps["Inventory"].size() == 1);
    service.reset();
    CHECK(g_host.pages.empty());
    CHECK(g_host.layoutOps["Inventory"].empty());
}

// A host that outlives the service has no hooks left, and a late call reaches nothing.
void test_teardown_withdraws_hooks() {
    g_host = FakeHost {};
    ol_ui_ext_backend backend = fullBackend();
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(service->RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    ol_uix_text_sink sink {};
    sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
    sink.maxBytes = 65536;
    sink.append = [](void*, const char*, size_t) OL_NOEXCEPT -> ol_result { return OL_OK; };

    // What a call already on its way holds: the functions and the context.
    CHECK(g_host.hooks != nullptr);
    if (g_host.hooks == nullptr) return;
    const ol_ui_ext_core_hooks hooks = *g_host.hooks;
    void* context = g_host.core;
    CHECK(hooks.settingValue(page.value, "x", &sink, context) == OL_OK);

    // Binding again hands out a new context and ends the old one.
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    CHECK(g_host.core != context);
    context = g_host.core;
    CHECK(hooks.settingValue(page.value, "x", &sink, context) == OL_OK);

    service->Unbind();
    CHECK(g_host.hooks == nullptr);
    CHECK(hooks.settingValue(page.value, "x", &sink, context) == OL_ERR_UNAVAILABLE);

    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    context = g_host.core;
    service.reset();
    CHECK(g_host.hooks == nullptr);
    CHECK(hooks.settingValue(page.value, "x", &sink, context) == OL_ERR_UNAVAILABLE);
    CHECK(hooks.settingsAction(page.value, OL_SETTINGS_RESET, nullptr, nullptr, context) == OL_ERR_UNAVAILABLE);
    CHECK(hooks.hoverText("Inventory", "Root/Gold", 9001, &sink, context) == OL_DECIDE_PASS);
}

std::atomic<bool> g_inHover {false};
std::atomic<bool> g_releaseHover {false};

// Teardown waits for a hook call the host is still inside.
void test_teardown_drains_hooks() {
    g_host = FakeHost {};
    g_inHover = false;
    g_releaseHover = false;
    ol_ui_ext_backend backend = fullBackend();
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    ol_hover_provider provider {};
    const ol_uix_hover_fn block = [](const ol_uix_hover_query*, const ol_uix_text_sink*, void*) OL_NOEXCEPT -> uint32_t {
        g_inHover = true;
        for (int i = 0; i < 2000 && !g_releaseHover; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return OL_DECIDE_HANDLED;
    };
    CHECK(service->AddHoverTextProvider(kPluginA, nullptr, nullptr, 0, block, nullptr, &provider) == OL_OK);
    CHECK(g_host.hooks != nullptr);
    if (g_host.hooks == nullptr) return;
    const ol_ui_ext_core_hooks hooks = *g_host.hooks;
    void* const context = g_host.core;
    ol_uix_text_sink sink {};
    sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
    sink.append = [](void*, const char*, size_t) OL_NOEXCEPT -> ol_result { return OL_OK; };
    uint32_t decision = OL_DECIDE_PASS;
    std::thread host([&] { decision = hooks.hoverText("Inventory", "Root/Gold", 9001, &sink, context); });
    while (!g_inHover) std::this_thread::yield();
    std::atomic<bool> destroyed {false};
    std::thread teardown([&] {
        service.reset();
        destroyed = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!destroyed);
    g_releaseHover = true;
    host.join();
    teardown.join();
    CHECK(decision == OL_DECIDE_HANDLED);
}

// Off the UI thread (allowed during attach) a layout patch reaches the host only on that thread.
std::thread::id g_layoutThread;
std::atomic<int> g_layoutOffThread {0};

void test_ui03_attach_off_ui_thread() {
    g_host = FakeHost {};
    g_layoutThread = std::this_thread::get_id();
    g_layoutOffThread = 0;
    g_host.onSetLayout = [] {
        if (std::this_thread::get_id() != g_layoutThread) ++g_layoutOffThread;
    };
    ol_ui_ext_backend backend = fullBackend();
    std::vector<std::function<void()>> tasks;
    const auto runUi = [&] {
        std::vector<std::function<void()>> queued;
        queued.swap(tasks);
        for (auto& task : queued) task();
    };
    UiExtService service;
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    service.SetUiThread(g_layoutThread, [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    service.SetPhase(OL_PHASE_ATTACH);

    ol_uix_patch_op hide[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_patch_op missing[1] = {op(OL_PATCH_OP_MOVE, "Root/Nope")};
    const auto registerOffThread = [&](const ol_uix_patch_op* ops) {
        ol_uix_layout_patch_desc d = patchDesc("Inventory", ops, 1, 0);
        ol_layout_patch patch {};
        std::thread([&] { CHECK(service.RegisterLayoutPatch(kPluginA, &d, &patch) == OL_OK); }).join();
        return patch;
    };
    const auto removeOffThread = [&](ol_layout_patch patch) {
        std::thread([&] { CHECK(service.RemoveLayoutPatch(kPluginA, patch) == OL_OK); }).join();
    };
    const ol_layout_patch kept = registerOffThread(hide);
    const ol_layout_patch dropped = registerOffThread(missing);
    CHECK(g_host.setLayoutCalls == 0 && service.PatchCount() == 2);
    runUi();
    // The patch whose target is missing is dropped once the host says so.
    CHECK(g_host.layoutOps["Inventory"].size() == 1 && g_host.layoutOps["Inventory"][0].path == "Root/Gold");
    CHECK(service.PatchCount() == 1);
    CHECK(service.RemoveLayoutPatch(kPluginA, dropped) == OL_ERR_STALE_HANDLE);

    // Removed before its turn: the host never hears of it.
    const int calls = g_host.setLayoutCalls;
    removeOffThread(registerOffThread(hide));
    runUi();
    CHECK(g_host.setLayoutCalls == calls);

    removeOffThread(kept);
    CHECK(g_host.setLayoutCalls == calls);
    runUi();
    CHECK(g_host.layoutOps["Inventory"].empty() && service.PatchCount() == 0);
    CHECK(g_layoutOffThread == 0);
    g_host.onSetLayout = nullptr;
}

// A registration from another thread while teardown is under way queues nothing for the leaving backend.
struct RaceHost {
    std::function<void()> duringTeardown;
    std::atomic<int> adds {0};
};

void test_teardown_closes_admission() {
    g_host = FakeHost {};
    ol_ui_ext_backend backend = fullBackend();
    backend.addSettingsPage = [](uint64_t, const ol_uix_settings_page_desc*, void* ud) OL_NOEXCEPT -> int32_t {
        ++static_cast<RaceHost*>(ud)->adds;
        return OL_OK;
    };
    backend.discardSessionUi = [](void* ud) OL_NOEXCEPT -> int32_t {
        auto* host = static_cast<RaceHost*>(ud);
        if (host->duringTeardown) host->duringTeardown();
        return OL_OK;
    };
    RaceHost host;
    std::vector<std::function<void()>> tasks;
    const auto runUi = [&] {
        std::vector<std::function<void()>> queued;
        queued.swap(tasks);
        for (auto& task : queued) task();
    };
    UiExtService service;
    CHECK(service.Bind(&backend, &host) == OL_OK);
    service.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    service.SetPhase(OL_PHASE_ATTACH);
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_uix_patch_op hide[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", hide, 1, 0);
    ol_result page = OL_OK;
    ol_result patch = OL_OK;
    size_t queued = 0;
    host.duringTeardown = [&] {
        std::thread([&] {
            ol_settings_page p {};
            page = service.RegisterSettingsPage(kPluginA, &sd, &p);
            ol_layout_patch l {};
            patch = service.RegisterLayoutPatch(kPluginA, &d, &l);
        }).join();
        queued = tasks.size();
        runUi(); // the UI thread takes its turn before Unbind returns
    };
    service.Unbind();
    CHECK(page == OL_ERR_UNAVAILABLE && patch == OL_ERR_UNAVAILABLE);
    CHECK(queued == 0);
    runUi();
    CHECK(host.adds == 0 && g_host.setLayoutCalls == 0);
    CHECK(service.SettingsPageCount() == 0 && service.PatchCount() == 0);

    // A new bind reopens admission.
    host.duringTeardown = nullptr;
    CHECK(service.Bind(&backend, &host) == OL_OK);
    std::thread([&] {
        ol_settings_page p {};
        CHECK(service.RegisterSettingsPage(kPluginA, &sd, &p) == OL_OK);
    }).join();
    runUi();
    CHECK(host.adds == 1);
}

// A table that stops before the end of discardSessionUi has no such slot, and teardown off the UI thread
// then removes the pages on that thread before it returns.
void expectPagesRemovedOnUiThread(uint32_t structSize) {
    g_host = FakeHost {};
    g_menu.clear();
    g_menuOffThread = 0;
    g_menuThread = std::this_thread::get_id();
    ol_ui_ext_backend backend = fullBackend();
    backend.structSize = structSize;
    backend.removeSettingsPage = [](uint64_t page, void*) OL_NOEXCEPT -> int32_t {
        menuCall("remove", page);
        return OL_OK;
    };
    // Only the part inside structSize is the host's; the core must not call it.
    backend.discardSessionUi = [](void*) OL_NOEXCEPT -> int32_t {
        menuCall("discard", 0);
        return OL_OK;
    };
    std::mutex taskMutex;
    std::vector<std::function<void()>> tasks;
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    service->SetUiThread(g_menuThread, [&](std::function<void()> task) {
        std::lock_guard lock(taskMutex);
        tasks.push_back(std::move(task));
    });
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(service->RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    std::atomic<bool> done {false};
    std::thread teardown([&] {
        service->Unbind();
        done = true;
    });
    while (!done) {
        std::vector<std::function<void()>> queued;
        {
            std::lock_guard lock(taskMutex);
            queued.swap(tasks);
        }
        for (auto& task : queued) task();
        std::this_thread::yield();
    }
    teardown.join();
    CHECK(g_menu == std::vector<std::string> {"remove:" + std::to_string(page.value)});
    CHECK(g_menuOffThread == 0);
}

void test_teardown_partial_slot() {
    constexpr uint32_t first = static_cast<uint32_t>(offsetof(ol_ui_ext_backend, discardSessionUi));
    for (uint32_t extra = 1; extra < sizeof(void (*)(void)); ++extra) expectPagesRemovedOnUiThread(first + extra);
}

void test_teardown_v1_table() {
    CHECK(OL_UI_EXT_BACKEND_V1_SIZE == 184);
    expectPagesRemovedOnUiThread(OL_UI_EXT_BACKEND_V1_SIZE);
}

// A UI thread that never takes the removals does not hang teardown, and gets nothing to do later.
void test_teardown_ui_thread_gone() {
    g_host = FakeHost {};
    ol_ui_ext_backend backend = fullBackend();
    backend.structSize = OL_UI_EXT_BACKEND_V1_SIZE;
    std::vector<std::function<void()>> tasks;
    auto service = std::make_unique<UiExtService>();
    CHECK(service->Bind(&backend, nullptr) == OL_OK);
    service->SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    CHECK(service->RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    std::thread([&] { service.reset(); }).join();
    CHECK(tasks.size() == 1 && g_host.pages.size() == 1);
    for (auto& task : tasks) task();
    CHECK(g_host.pages.size() == 1);
}

// A patch whose commit was still queued at a rebind is gone, handle included; a committed one stays.
void test_rebind_drops_queued_patch() {
    g_host = FakeHost {};
    ol_ui_ext_backend backend = fullBackend();
    std::vector<std::function<void()>> tasks;
    UiExtService service;
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    service.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    service.SetPhase(OL_PHASE_ATTACH);
    ol_uix_patch_op hide[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", hide, 1, 0);
    ol_layout_patch committed {};
    CHECK(service.RegisterLayoutPatch(kPluginA, &d, &committed) == OL_OK);
    ol_layout_patch queued {};
    std::thread([&] { CHECK(service.RegisterLayoutPatch(kPluginA, &d, &queued) == OL_OK); }).join();
    CHECK(tasks.size() == 1 && service.PatchCount() == 2);

    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    CHECK(service.PatchCount() == 1);
    const int calls = g_host.setLayoutCalls;
    for (auto& task : tasks) task();
    CHECK(g_host.setLayoutCalls == calls);
    CHECK(service.RemoveLayoutPatch(kPluginA, queued) == OL_ERR_STALE_HANDLE);
    CHECK(service.RemoveLayoutPatch(kPluginA, committed) == OL_OK);
    CHECK(service.PatchCount() == 0);
}

// A host whose getDrawApi stays inside the backend until released, or tears the service down from there.
struct DrawHost {
    UiExtService* service = nullptr;
    std::atomic<bool> inside {false}, release {false}, discarded {false};
    bool unbindInside = false;
    ol_result duringDiscard = OL_OK;
};

ol_ui_ext_backend drawBackend() {
    ol_ui_ext_backend backend = fullBackend();
    backend.getDrawApi = [](const ol_uix_draw_api** out, void* ud) OL_NOEXCEPT -> int32_t {
        auto* host = static_cast<DrawHost*>(ud);
        host->inside = true;
        if (host->unbindInside) {
            host->service->Unbind();
        } else {
            while (!host->release) std::this_thread::yield();
        }
        *out = nullptr;
        return OL_ERR_NOT_FOUND;
    };
    backend.discardSessionUi = [](void* ud) OL_NOEXCEPT -> int32_t {
        auto* host = static_cast<DrawHost*>(ud);
        const ol_uix_draw_api* api = nullptr;
        host->duringDiscard = host->service->GetDrawApi(kPluginA, &api);
        host->discarded = true;
        return OL_OK;
    };
    return backend;
}

void test_teardown_drains_direct_calls() {
    g_host = FakeHost {};
    const ol_ui_ext_backend backend = drawBackend();
    UiExtService service;
    DrawHost host;
    host.service = &service;
    CHECK(service.Bind(&backend, &host) == OL_OK);
    ol_result drawn = OL_OK;
    std::thread caller([&] {
        const ol_uix_draw_api* api = nullptr;
        drawn = service.GetDrawApi(kPluginA, &api);
    });
    while (!host.inside) std::this_thread::yield();
    std::atomic<bool> done {false};
    std::thread teardown([&] {
        service.Unbind();
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!done && !host.discarded);
    host.release = true;
    teardown.join();
    caller.join();
    CHECK(drawn == OL_ERR_NOT_FOUND);
    // A call made from inside the teardown is refused, not waited for.
    CHECK(host.discarded && host.duringDiscard == OL_ERR_UNAVAILABLE);

    // A teardown from inside a call does not wait for that call.
    host.discarded = false;
    CHECK(service.Bind(&backend, &host) == OL_OK);
    host.unbindInside = true;
    const ol_uix_draw_api* api = nullptr;
    CHECK(service.GetDrawApi(kPluginA, &api) == OL_ERR_NOT_FOUND);
    CHECK(host.discarded && !service.Bound());
}

// A replacement whose bindCore refuses leaves the old backend, its hooks and its UI thread as they were.
void test_rebind_refused_keeps_backend() {
    g_host = FakeHost {};
    const ol_ui_ext_backend backend = fullBackend();
    std::vector<std::function<void()>> tasks;
    UiExtService service;
    Objects objects;
    service.SetObjects(&objects);
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    service.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    const ol_ui_ext_core_hooks* hooks = g_host.hooks;
    void* core = g_host.core;
    CHECK(hooks != nullptr);

    ol_ui_ext_backend busy = fullBackend();
    busy.bindCore = [](const ol_ui_ext_core_hooks*, void*, void*) OL_NOEXCEPT -> int32_t { return OL_ERR_BUSY; };
    bool moved = false;
    std::thread([&] { CHECK(service.Bind(&busy, nullptr, [&] { moved = true; }) == OL_ERR_BUSY); }).join();
    CHECK(!moved && service.Bound());
    CHECK(g_host.hooks == hooks && g_host.core == core);
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);
    ol_settings_page page {};
    // The old thread still builds at once, and the old context still answers.
    CHECK(service.RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK);
    CHECK(tasks.empty() && g_host.pages.size() == 1);
    CHECK(hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, core) == OL_OK);

    // The same host rebinding keeps the hooks it was just given.
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    CHECK(g_host.hooks != nullptr && g_host.core != core);
    CHECK(g_host.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, g_host.core) == OL_OK);
}

// A rebind from another thread tells the new backend about the registered listeners on its UI thread.
std::vector<std::thread::id> g_maskThreads;

void test_rebind_sends_mask_on_ui_thread() {
    g_host = FakeHost {};
    g_maskThreads.clear();
    ol_ui_ext_backend backend = fullBackend();
    backend.setWidgetEventMask = [](uint32_t, int32_t, void*) OL_NOEXCEPT -> int32_t {
        g_maskThreads.push_back(std::this_thread::get_id());
        return OL_OK;
    };
    // With this slot the old backend's teardown off the UI thread posts nothing there.
    backend.discardSessionUi = [](void*) OL_NOEXCEPT -> int32_t { return OL_OK; };
    std::vector<std::function<void()>> tasks;
    const auto post = [&](std::function<void()> task) { tasks.push_back(std::move(task)); };
    const std::thread::id ui = std::this_thread::get_id();
    UiExtService service;
    CHECK(service.Bind(&backend, nullptr) == OL_OK);
    service.SetUiThread(ui, post);
    ListenerProbe probe;
    ol_uix_widget_listener_desc d {};
    d.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
    d.eventMask = OL_WIDGET_EV_ALL;
    d.callback = [](const ol_uix_widget_event*, void*) OL_NOEXCEPT {};
    d.userData = &probe;
    ol_widget_listener listener {};
    CHECK(service.AddWidgetListener(kPluginA, &d, &listener) == OL_OK);
    CHECK(g_maskThreads.size() == 1 && tasks.empty());

    g_maskThreads.clear();
    std::thread([&] { CHECK(service.Bind(&backend, nullptr, [&] { service.SetUiThread(ui, post); }) == OL_OK); }).join();
    CHECK(g_maskThreads.empty() && tasks.size() == 1);
    for (auto& task : tasks) task();
    CHECK(g_maskThreads == std::vector<std::thread::id> {ui});
}

// A host that unbinds from inside one of its own backend functions and counts every call it gets afterwards,
// when it may have freed its userData.
struct RetiringHost {
    UiExtService* service = nullptr;
    std::string trigger; // the slot that unbinds, once
    bool retired = false;
    int late = 0;

    void Called(const char* slot) {
        if (retired) ++late;
        if (trigger != slot) return;
        trigger.clear();
        service->Unbind();
        retired = true;
    }
    static RetiringHost& Of(void* ud) { return *static_cast<RetiringHost*>(ud); }
};

ol_ui_ext_backend retiringBackend() {
    ol_ui_ext_backend b = fullBackend();
    b.addSettingsPage = [](uint64_t, const ol_uix_settings_page_desc*, void* ud) OL_NOEXCEPT -> int32_t {
        RetiringHost::Of(ud).Called("add");
        return OL_OK;
    };
    b.openSettingsPage = [](uint64_t, void* ud) OL_NOEXCEPT -> int32_t {
        RetiringHost::Of(ud).Called("open");
        return OL_OK;
    };
    b.removeSettingsPage = [](uint64_t, void* ud) OL_NOEXCEPT -> int32_t {
        RetiringHost::Of(ud).Called("remove");
        return OL_OK;
    };
    b.setLayoutOps = [](const char*, const ol_uix_patch_op*, uint32_t, uint32_t* failed, void* ud) OL_NOEXCEPT
        -> int32_t {
        *failed = 0;
        RetiringHost::Of(ud).Called("layout");
        return OL_OK;
    };
    b.hitTestAll = [](int32_t, int32_t, uint64_t*, uint32_t, uint32_t* count, void* ud) OL_NOEXCEPT -> int32_t {
        *count = 1;
        RetiringHost::Of(ud).Called("hit");
        return OL_OK;
    };
    b.getWidgetPath = [](uint64_t, char*, size_t, size_t* length, void* ud) OL_NOEXCEPT -> int32_t {
        *length = 3;
        RetiringHost::Of(ud).Called("path");
        return OL_OK;
    };
    b.discardSessionUi = [](void* ud) OL_NOEXCEPT -> int32_t {
        RetiringHost::Of(ud).Called("discard");
        return OL_OK;
    };
    return b;
}

void test_rebind_reentrant_unbind_stops_calls() {
    g_host = FakeHost {};
    const ol_ui_ext_backend backend = retiringBackend();
    Objects objects;
    std::vector<std::function<void()>> tasks;
    UiExtService service;
    service.SetObjects(&objects);
    RetiringHost host;
    host.service = &service;
    const auto bind = [&] {
        host.retired = false;
        CHECK(service.Bind(&backend, &host) == OL_OK);
    };
    bind();
    ol_uix_setting_desc st[1] = {setting(OL_SETTING_BOOL, "x", "X", "true")};
    ol_uix_settings_page_desc sd = pageDesc(st, 1);

    // addSettingsPage, reached through openSettingsPage, unbinds: the page is not opened on that backend.
    ol_settings_page page {};
    service.SetUiThread(std::this_thread::get_id(), [&](std::function<void()> task) { tasks.push_back(std::move(task)); });
    std::thread([&] { CHECK(service.RegisterSettingsPage(kPluginA, &sd, &page) == OL_OK); }).join();
    host.trigger = "add";
    CHECK(service.OpenSettingsPage(kPluginA, page) == OL_ERR_UNAVAILABLE);
    CHECK(host.retired && host.late == 0);

    // The first of a required patch's two builds unbinds.
    bind();
    ol_uix_patch_op hide[1] = {op(OL_PATCH_OP_HIDE, "Root/Gold")};
    ol_uix_layout_patch_desc d = patchDesc("Inventory", hide, 1, 0);
    ol_layout_patch patch {};
    host.trigger = "layout";
    CHECK(service.RegisterLayoutPatch(kPluginA, &d, &patch) == OL_ERR_UNAVAILABLE);
    CHECK(host.retired && host.late == 0 && service.PatchCount() == 0);

    // The size query of a two-call getter unbinds.
    bind();
    ol_widget out[2] {};
    uint32_t n = 0;
    host.trigger = "hit";
    CHECK(service.HitTestAll(kPluginA, 1, 1, out, 2, &n) == OL_ERR_UNAVAILABLE);
    CHECK(host.retired && host.late == 0);
    bind();
    char path[16];
    size_t length = 0;
    host.trigger = "path";
    CHECK(service.GetWidgetPath(kPluginA, ol_widget {40}, path, sizeof(path), &length) == OL_ERR_UNAVAILABLE);
    CHECK(host.retired && host.late == 0);

    // A teardown's own removal unbinds: the outer one calls the backend no further.
    bind();
    ol_settings_page second {};
    CHECK(service.OpenSettingsPage(kPluginA, page) == OL_OK);
    CHECK(service.RegisterSettingsPage(kPluginA, &sd, &second) == OL_OK);
    host.trigger = "remove";
    service.Unbind();
    CHECK(host.retired && host.late == 0 && !service.Bound());
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"unbound_unavailable", test_unbound_unavailable},
    {"null_slot_unsupported", test_null_slot_unsupported},
    {"ui10_limits", test_ui10_limits},
    {"ui01_stock_panels", test_ui01_stock_panels},
    {"ui01_child_limit", test_ui01_child_limit},
    {"ui03_priority_merge", test_ui03_priority_merge},
    {"ui03_all_or_nothing", test_ui03_all_or_nothing},
    {"ui03_required_ops_checked_alone", test_ui03_required_ops_checked_alone},
    {"ui03_rollback_remove", test_ui03_rollback_remove},
    {"ui03_validation_and_stride", test_ui03_validation_and_stride},
    {"ui03_patch_limit", test_ui03_patch_limit},
    {"ui03_reentrant_host", test_ui03_reentrant_host},
    {"ui04_widget_setters", test_ui04_widget_setters},
    {"ui04_hit_test_all", test_ui04_hit_test_all},
    {"ui04_widget_path", test_ui04_widget_path},
    {"ui11_panel_flags", test_ui11_panel_flags},
    {"ui15_widget_listeners", test_ui15_widget_listeners},
    {"ui15_path_patterns", test_ui15_path_patterns},
    {"tt06_hover_chain", test_tt06_hover_chain},
    {"ui06_ui07_draw_and_images", test_ui06_ui07_draw_and_images},
    {"ui08_overlays", test_ui08_overlays},
    {"ui09_settings_register", test_ui09_settings_register},
    {"ui09_settings_apply_reset", test_ui09_settings_apply_reset},
    {"ui09_settings_off_ui_thread", test_ui09_settings_off_ui_thread},
    {"ui09_settings_owner_name", test_ui09_settings_owner_name},
    {"ui09_settings_closed_plugin", test_ui09_settings_closed_plugin},
    {"ui09_settings_remove_plugin_pages", test_ui09_settings_remove_plugin_pages},
    {"ui09_settings_close_during_register", test_ui09_settings_close_during_register},
    {"wrong_thread", test_wrong_thread},
    {"unload_cleanup", test_unload_cleanup},
    {"unload_drains_listeners", test_unload_drains_listeners},
    {"unload_closes_registration", test_unload_closes_registration},
    {"unload_teardown_race", test_unload_teardown_race},
    {"teardown_on_ui_thread", test_teardown_on_ui_thread},
    {"teardown_withdraws_hooks", test_teardown_withdraws_hooks},
    {"teardown_drains_hooks", test_teardown_drains_hooks},
    {"teardown_drains_direct_calls", test_teardown_drains_direct_calls},
    {"teardown_closes_admission", test_teardown_closes_admission},
    {"teardown_partial_slot", test_teardown_partial_slot},
    {"teardown_v1_table", test_teardown_v1_table},
    {"teardown_ui_thread_gone", test_teardown_ui_thread_gone},
    {"rebind_drops_queued_patch", test_rebind_drops_queued_patch},
    {"rebind_refused_keeps_backend", test_rebind_refused_keeps_backend},
    {"rebind_sends_mask_on_ui_thread", test_rebind_sends_mask_on_ui_thread},
    {"rebind_reentrant_unbind_stops_calls", test_rebind_reentrant_unbind_stops_calls},
    {"ui03_attach_off_ui_thread", test_ui03_attach_off_ui_thread},
    {"fakegame_site_backend", test_fakegame_site_backend},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const auto& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int before = g_failed;
        c.fn();
        ++ran;
        std::printf("%s %s\n", g_failed == before ? "PASS" : "FAIL", c.name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "no case named %s\n", argc > 1 ? argv[1] : "(none)");
        return 2;
    }
    std::printf("%d case(s), %d check(s), %d failure(s)\n", ran, g_checks, g_failed);
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
