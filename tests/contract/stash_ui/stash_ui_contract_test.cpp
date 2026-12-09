/* SPDX-License-Identifier: MIT
 * Contract tests for the stash UI service (ol_stash_ui_api, client v1.1).
 *
 * Gap IDs: SH-01 (plugin tabs), SH-05 (grid binding), SH-06 (navigation),
 * SH-12 (all-page iteration), IT-20 (belt). Also: caller structSize
 * truncation and array stride on every output struct, graceful degradation
 * (OL_ERR_UNAVAILABLE unbound, OL_ERR_UNSUPPORTED for a NULL slot), a host
 * that calls the core hooks inline from inside a backend call, event
 * handlers that call back into the table, plugin unload, and the UI-thread
 * rule. CHECK is always active (no assert), so -O2 -DNDEBUG runs every check.
 *
 * Run with no argument for every case, or with one case name.
 */
#include <openloader/stash_ui/stash_ui_service.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

// The fakegame site's host half (tests/fakegame/sites/stash_ui/stash_ui_site.cpp).
extern "C" const ol_stash_ui_backend ol_fakegame_stash_ui_backend;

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

using openloader::stash_ui::StashEventSink;
using openloader::stash_ui::StashUiService;
using openloader::stash_ui::StashUnitMapper;
using openloader::stash_ui::StashWidgetResolver;

constexpr ol_plugin kPluginA {11};
constexpr ol_plugin kPluginB {22};

// ---- a controllable host ------------------------------------------------------------

struct FakeTab {
    uint64_t id = 0;
    std::string name;
    std::string label;
    uint32_t pageId = 0;
    uint32_t flags = 0;
};

struct FakeHost {
    const ol_stash_ui_core_hooks* hooks = nullptr;
    void* core = nullptr;
    uint64_t nextId = 100;
    std::vector<FakeTab> tabs;
    std::map<uint64_t, ol_stash_ui_be_binding> bindings;
    std::map<uint64_t, std::string> bindingPaths;
    uint32_t sharedPages = 3;
    bool stashOpen = true;
    uint32_t activeKind = OL_STASH_TAB_PERSONAL;
    uint32_t activeIndex = 0;
    std::vector<std::pair<uint32_t, uint32_t>> selects;
    uint32_t lastFlashColor = 0;
    uint32_t lastFlashMs = 0;
    // Items per (location, page).
    std::map<std::pair<uint32_t, uint32_t>, std::vector<ol_unit_ref>> items;
    uint32_t beltColumns = 4;
    uint32_t beltRows = 2;
    ol_unit_ref belt[OL_BELT_MAX_SLOTS] {};
    // Re-entrancy probe: addTab reports a tab selection inline.
    bool selectOnAdd = false;
    // Items that appear between the service's size query and its fill.
    uint32_t growPerEnum = 0;
    int removeCalls = 0;
    int unbindCalls = 0;
};

FakeHost g_host;

int32_t OL_CALL hBindCore(const ol_stash_ui_core_hooks* hooks, void* core, void*) noexcept {
    g_host.hooks = hooks;
    g_host.core = core;
    return OL_OK;
}
int32_t OL_CALL hAddTab(const ol_stash_tab_desc* d, uint64_t* out, void*) noexcept {
    FakeTab t;
    t.id = g_host.nextId++;
    t.name = d->name;
    t.label = d->label;
    t.pageId = d->pageId;
    t.flags = d->flags;
    g_host.tabs.push_back(t);
    *out = t.id;
    if (g_host.selectOnAdd && g_host.hooks != nullptr) {
        // Inline, from inside the backend call: the service must not hold its lock.
        g_host.hooks->tabSelected(OL_STASH_TAB_PLUGIN, t.pageId, t.id, g_host.core);
    }
    return OL_OK;
}
int32_t OL_CALL hRemoveTab(uint64_t id, void*) noexcept {
    ++g_host.removeCalls;
    for (auto it = g_host.tabs.begin(); it != g_host.tabs.end(); ++it) {
        if (it->id == id) {
            g_host.tabs.erase(it);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}
int32_t OL_CALL hSetTabLabel(uint64_t id, const char* label, void*) noexcept {
    for (auto& t : g_host.tabs) {
        if (t.id == id) { t.label = label; return OL_OK; }
    }
    return OL_ERR_NOT_FOUND;
}
int32_t OL_CALL hSetTabHidden(uint64_t id, int32_t hidden, void*) noexcept {
    for (auto& t : g_host.tabs) {
        if (t.id != id) continue;
        if (hidden != 0) t.flags |= OL_STASH_TAB_FLAG_HIDDEN;
        else t.flags &= ~OL_STASH_TAB_FLAG_HIDDEN;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}
std::vector<ol_stash_ui_be_tab> hostStrip() {
    std::vector<ol_stash_ui_be_tab> strip;
    ol_stash_ui_be_tab personal {};
    personal.structSize = sizeof(personal);
    personal.kind = OL_STASH_TAB_PERSONAL;
    personal.pageCount = 1;
    personal.itemCount = 2;
    std::strcpy(personal.label, "Personal");
    strip.push_back(personal);
    ol_stash_ui_be_tab shared {};
    shared.structSize = sizeof(shared);
    shared.kind = OL_STASH_TAB_SHARED;
    shared.pageCount = g_host.sharedPages;
    std::strcpy(shared.label, "Shared");
    strip.push_back(shared);
    for (const auto& t : g_host.tabs) {
        ol_stash_ui_be_tab p {};
        p.structSize = sizeof(p);
        p.kind = OL_STASH_TAB_PLUGIN;
        p.index = t.pageId;
        p.pageCount = 1;
        p.flags = t.flags;
        p.tabId = t.id;
        // The host's label is a full 64-byte field with no NUL: the service must stop at 63.
        std::memset(p.label, 'x', sizeof(p.label));
        std::memcpy(p.label, t.label.c_str(), std::min<size_t>(t.label.size(), sizeof(p.label)));
        if (t.label.size() < sizeof(p.label)) p.label[t.label.size()] = '\0';
        strip.push_back(p);
    }
    return strip;
}
int32_t OL_CALL hEnumTabs(ol_stash_ui_be_tab* out, uint32_t cap, uint32_t* count, void*) noexcept {
    const auto strip = hostStrip();
    *count = static_cast<uint32_t>(strip.size());
    for (uint32_t i = 0; i < cap && i < strip.size(); ++i) out[i] = strip[i];
    return strip.size() > cap ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}
int32_t OL_CALL hGetActiveTab(ol_stash_ui_be_tab* out, void*) noexcept {
    if (!g_host.stashOpen) return OL_ERR_UNAVAILABLE;
    for (const auto& t : hostStrip()) {
        if (t.kind == g_host.activeKind) {
            *out = t;
            out->index = g_host.activeIndex;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}
int32_t OL_CALL hSelectTab(uint32_t kind, uint32_t index, void*) noexcept {
    if (!g_host.stashOpen) return OL_ERR_UNAVAILABLE;
    g_host.selects.emplace_back(kind, index);
    g_host.activeKind = kind;
    g_host.activeIndex = index;
    return OL_OK;
}
int32_t OL_CALL hFlashTab(uint32_t, uint32_t, ol_color color, uint32_t ms, void*) noexcept {
    g_host.lastFlashColor = color;
    g_host.lastFlashMs = ms;
    return OL_OK;
}
int32_t OL_CALL hBindGrid(const ol_stash_ui_be_binding* b, uint64_t* out, void*) noexcept {
    const uint64_t id = g_host.nextId++;
    g_host.bindings[id] = *b;
    g_host.bindingPaths[id] = b->gridPath != nullptr ? b->gridPath : "";
    *out = id;
    return OL_OK;
}
int32_t OL_CALL hUnbindGrid(uint64_t id, void*) noexcept {
    ++g_host.unbindCalls;
    return g_host.bindings.erase(id) != 0 ? OL_OK : OL_ERR_NOT_FOUND;
}
int32_t OL_CALL hEnumPages(uint32_t location, uint32_t* out, uint32_t cap, uint32_t* count, void*) noexcept {
    std::vector<uint32_t> pages;
    if (location == OL_ITEM_LOC_STASH) pages = {0};
    if (location == OL_ITEM_LOC_SHARED_STASH) {
        for (uint32_t p = 0; p < g_host.sharedPages; ++p) pages.push_back(p);
    }
    if (location == OL_ITEM_LOC_CUSTOM) {
        for (const auto& t : g_host.tabs) pages.push_back(t.pageId);
    }
    *count = static_cast<uint32_t>(pages.size());
    for (uint32_t i = 0; i < cap && i < pages.size(); ++i) out[i] = pages[i];
    return pages.size() > cap ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}
int32_t OL_CALL hEnumPageItems(uint32_t location, uint32_t page, ol_unit_ref* out, uint32_t cap, uint32_t* count,
                               void*) noexcept {
    auto& list = g_host.items[{location, page}];
    if (out == nullptr || cap == 0) {
        *count = static_cast<uint32_t>(list.size());
        // Units enter between the size query and the fill.
        for (uint32_t i = 0; i < g_host.growPerEnum; ++i) list.push_back({4, 900 + static_cast<uint32_t>(list.size())});
        return list.empty() ? OL_OK : OL_ERR_BUFFER_TOO_SMALL;
    }
    *count = static_cast<uint32_t>(list.size());
    for (uint32_t i = 0; i < cap && i < list.size(); ++i) out[i] = list[i];
    return list.size() > cap ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}
int32_t OL_CALL hGetBelt(uint32_t* cols, uint32_t* rows, ol_unit_ref* slots, uint32_t cap, void*) noexcept {
    *cols = g_host.beltColumns;
    *rows = g_host.beltRows;
    for (uint32_t i = 0; i < cap && i < OL_BELT_MAX_SLOTS; ++i) slots[i] = g_host.belt[i];
    return OL_OK;
}
int32_t OL_CALL hRouteToBelt(ol_unit_ref item, uint32_t* col, uint32_t* row, void*) noexcept {
    if (item.type != 4) return OL_ERR_NOT_FOUND;
    for (uint32_t i = 0; i < g_host.beltColumns * g_host.beltRows; ++i) {
        if (g_host.belt[i].type == 0 && g_host.belt[i].id == 0) {
            *col = i % g_host.beltColumns;
            *row = i / g_host.beltColumns;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_stash_ui_backend fullBackend() {
    ol_stash_ui_backend b {};
    b.structSize = OL_STASH_UI_BACKEND_V1_SIZE;
    b.bindCore = hBindCore;
    b.addTab = hAddTab;
    b.removeTab = hRemoveTab;
    b.setTabLabel = hSetTabLabel;
    b.setTabHidden = hSetTabHidden;
    b.enumTabs = hEnumTabs;
    b.getActiveTab = hGetActiveTab;
    b.selectTab = hSelectTab;
    b.flashTab = hFlashTab;
    b.bindGrid = hBindGrid;
    b.unbindGrid = hUnbindGrid;
    b.enumPages = hEnumPages;
    b.enumPageItems = hEnumPageItems;
    b.getBelt = hGetBelt;
    b.routeToBelt = hRouteToBelt;
    return b;
}

// ---- core-side fakes ----------------------------------------------------------------

struct Mapper : StashUnitMapper {
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> handles;
    uint64_t next = 5000;
    uint64_t toHandle(ol_unit_ref u) noexcept override {
        auto& h = handles[{u.type, u.id}];
        if (h == 0) h = next++;
        return h;
    }
    bool fromHandle(uint64_t handle, ol_unit_ref& out) noexcept override {
        for (const auto& [k, v] : handles) {
            if (v == handle) {
                out = {k.first, k.second};
                return true;
            }
        }
        return false;
    }
};

struct Widgets : StashWidgetResolver {
    bool widgetHostId(uint64_t handle, uint64_t& out) noexcept override {
        if (handle == 77) { out = 7700; return true; }
        return false;
    }
};

struct Events : StashEventSink {
    StashUiService* svc = nullptr;
    std::vector<uint32_t> ids;
    std::vector<ol_event_stash_tab> tabEvents;
    std::vector<ol_event_belt> beltEvents;
    uint32_t reentrantCount = 0;
    void raise(const ol_event* e) noexcept override {
        ids.push_back(e->eventId);
        if (e->eventId == OL_EVENT_BELT_CHANGED) {
            beltEvents.push_back(*reinterpret_cast<const ol_event_belt*>(e));
        } else {
            tabEvents.push_back(*reinterpret_cast<const ol_event_stash_tab*>(e));
        }
        if (svc != nullptr) {
            // A handler that calls back into the table (non-recursive lock must be free).
            uint32_t n = 0;
            if (svc->Table()->enumTabs(kPluginA, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL) reentrantCount = n;
        }
    }
};

struct Rig {
    StashUiService svc;
    Mapper mapper;
    Widgets widgets;
    Events events;
    ol_stash_ui_backend backend = fullBackend();
    const ol_stash_ui_api* t = nullptr;
    explicit Rig(bool bind = true) {
        g_host = FakeHost {};
        svc.SetUnitMapper(&mapper);
        svc.SetWidgetResolver(&widgets);
        svc.SetEventSink(&events);
        svc.Install();
        t = svc.Table();
        if (bind) CHECK(svc.Bind(&backend, nullptr) == OL_OK);
    }
};

ol_stash_tab_desc tabDesc(const char* name, uint32_t pageId) {
    ol_stash_tab_desc d {};
    d.structSize = OL_STASH_TAB_DESC_V1_SIZE;
    d.name = name;
    d.label = "Runes";
    d.pageId = pageId;
    d.flags = OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT;
    d.depositHighlight = OL_COLOR_ARGB(255, 0, 255, 0);
    return d;
}

// ---- cases ----------------------------------------------------------------------------

void test_table_layout() {
    Rig r;
    CHECK(r.t->structSize == OL_STASH_UI_API_V1_SIZE);
    CHECK(r.t->version == OL_STASH_UI_VERSION);
    CHECK(r.t->registerTab != nullptr && r.t->routeToBelt != nullptr);
    CHECK(g_host.hooks != nullptr && g_host.hooks->structSize == OL_STASH_UI_CORE_HOOKS_V1_SIZE);
}

void test_unbound_unavailable() {
    Rig r(false);
    ol_stash_tab_desc d = tabDesc("a.runes", 1);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_UNAVAILABLE);
    uint32_t n = 0;
    CHECK(r.t->enumTabs(kPluginA, nullptr, 0, &n) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_SHARED, 1) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_STASH, nullptr, 0, &n) == OL_ERR_UNAVAILABLE);
    ol_belt_layout belt {};
    belt.structSize = sizeof(belt);
    CHECK(r.t->getBeltLayout(kPluginA, &belt) == OL_ERR_UNAVAILABLE);
    // No installed service at all.
    r.svc.Uninstall();
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->flashTab(kPluginA, OL_STASH_TAB_SHARED, 0, 0, 0) == OL_ERR_UNAVAILABLE);
}

void test_null_slot_unsupported() {
    Rig r(false);
    ol_stash_ui_backend partial {};
    partial.structSize = OL_STASH_UI_BACKEND_V1_SIZE;
    partial.bindCore = hBindCore;
    partial.enumTabs = hEnumTabs;
    CHECK(r.svc.Bind(&partial, nullptr) == OL_OK);
    ol_stash_tab_desc d = tabDesc("a.runes", 1);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_UNSUPPORTED);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_SHARED, 1) == OL_ERR_UNSUPPORTED);
    ol_unit item {1};
    uint32_t c = 0, w = 0;
    CHECK(r.t->routeToBelt(kPluginA, item, &c, &w) == OL_ERR_UNSUPPORTED);
    // A host table cut short after bindCore: every later slot is absent.
    ol_stash_ui_backend shortBe = fullBackend();
    shortBe.structSize = static_cast<uint32_t>(offsetof(ol_stash_ui_backend, addTab));
    CHECK(r.svc.Bind(&shortBe, nullptr) == OL_OK);
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_UNSUPPORTED);
    // Too short to hold bindCore, or a non-zero reserved field.
    shortBe.structSize = 4;
    CHECK(r.svc.Bind(&shortBe, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
    ol_stash_ui_backend bad = fullBackend();
    bad.reserved = 1;
    CHECK(r.svc.Bind(&bad, nullptr) == OL_ERR_INVALID_ARG);
}

void test_sh01_register_tab() {
    Rig r;
    ol_stash_tab_desc d = tabDesc("a.runes", 7);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_OK);
    CHECK(tab.value != 0);
    CHECK(g_host.tabs.size() == 1 && g_host.tabs[0].pageId == 7 && g_host.tabs[0].name == "a.runes");
    // Unique name and page.
    ol_stash_tab other {};
    CHECK(r.t->registerTab(kPluginB, &d, &other) == OL_ERR_CONFLICT);
    ol_stash_tab_desc d2 = tabDesc("b.gems", 7);
    CHECK(r.t->registerTab(kPluginB, &d2, &other) == OL_ERR_CONFLICT);
    d2.pageId = 8;
    CHECK(r.t->registerTab(kPluginB, &d2, &other) == OL_OK);
    CHECK(other.value != tab.value);
    // Label and hidden: owner only.
    CHECK(r.t->setTabLabel(kPluginA, tab, "Runes II") == OL_OK);
    CHECK(g_host.tabs[0].label == "Runes II");
    CHECK(r.t->setTabLabel(kPluginB, tab, "stolen") == OL_ERR_DENIED);
    CHECK(r.t->setTabHidden(kPluginA, tab, 1) == OL_OK);
    CHECK((g_host.tabs[0].flags & OL_STASH_TAB_FLAG_HIDDEN) != 0);
    CHECK(r.t->setTabHidden(kPluginA, tab, 0) == OL_OK);
    CHECK((g_host.tabs[0].flags & OL_STASH_TAB_FLAG_HIDDEN) == 0);
    // Removal: owner only, then stale; handles are not reused.
    CHECK(r.t->removeTab(kPluginB, tab) == OL_ERR_DENIED);
    CHECK(r.t->removeTab(kPluginA, tab) == OL_OK);
    CHECK(r.t->removeTab(kPluginA, tab) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->setTabLabel(kPluginA, tab, "x") == OL_ERR_STALE_HANDLE);
    ol_stash_tab again {};
    d.pageId = 9;
    CHECK(r.t->registerTab(kPluginA, &d, &again) == OL_OK);
    CHECK(again.value != tab.value);
}

void test_sh01_desc_validation() {
    Rig r;
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, nullptr, &tab) == OL_ERR_INVALID_ARG);
    ol_stash_tab_desc d = tabDesc("a.runes", 1);
    CHECK(r.t->registerTab(kPluginA, &d, nullptr) == OL_ERR_INVALID_ARG);
    d.structSize = OL_STASH_TAB_DESC_V1_SIZE - 1;
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_BAD_STRUCT_SIZE);
    d = tabDesc(nullptr, 1);
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_INVALID_ARG);
    d = tabDesc("", 1);
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_INVALID_ARG);
    d = tabDesc("a.runes", 1);
    d.label = nullptr;
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_INVALID_ARG);
    d = tabDesc("a.runes", 1);
    d.flags = 0x80;
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_INVALID_ARG);
    d = tabDesc("a.runes", 1);
    d.reserved = 1;
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_ERR_INVALID_ARG);
    CHECK(g_host.tabs.empty());
    CHECK(r.t->setTabLabel(kPluginA, ol_stash_tab {1}, nullptr) == OL_ERR_INVALID_ARG);
    // A larger caller struct (a later minor) is accepted.
    struct Bigger {
        ol_stash_tab_desc d;
        uint64_t extra;
    } big {};
    big.d = tabDesc("a.big", 3);
    big.d.structSize = sizeof(big);
    big.extra = 0xFFFFFFFFFFFFFFFFull;
    CHECK(r.t->registerTab(kPluginA, &big.d, &tab) == OL_OK);
}

void test_sh06_enum_tabs_and_stride() {
    Rig r;
    ol_stash_tab_desc d = tabDesc("a.runes", 7);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_OK);
    // A label exactly 64 bytes long on the host side.
    std::string longLabel(64, 'L');
    CHECK(r.t->setTabLabel(kPluginA, tab, longLabel.c_str()) == OL_OK);

    uint32_t n = 0;
    // A size query: total > capacity, so BUFFER_TOO_SMALL with the count (api.h convention 5).
    CHECK(r.t->enumTabs(kPluginA, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 3);
    CHECK(r.t->enumTabs(kPluginA, nullptr, 2, &n) == OL_ERR_INVALID_ARG);
    CHECK(r.t->enumTabs(kPluginA, nullptr, 0, nullptr) == OL_ERR_INVALID_ARG);

    std::vector<ol_stash_tab_info> full(3);
    for (auto& i : full) i.structSize = sizeof(i);
    CHECK(r.t->enumTabs(kPluginA, full.data(), 3, &n) == OL_OK);
    CHECK(n == 3);
    CHECK(full[0].kind == OL_STASH_TAB_PERSONAL && std::strcmp(full[0].label, "Personal") == 0);
    CHECK(full[1].kind == OL_STASH_TAB_SHARED && full[1].pageCount == 3);
    CHECK(full[2].kind == OL_STASH_TAB_PLUGIN && full[2].tab.value == tab.value && full[2].index == 7);
    CHECK(full[2].label[63] == '\0' && std::strlen(full[2].label) == 63);
    CHECK(full[0].tab.value == 0);

    // Too small: the first `capacity` entries, total count, BUFFER_TOO_SMALL.
    std::vector<ol_stash_tab_info> two(2);
    for (auto& i : two) i.structSize = sizeof(i);
    CHECK(r.t->enumTabs(kPluginA, two.data(), 2, &n) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 3 && two[1].kind == OL_STASH_TAB_SHARED);

    // An older caller: stride 16 bytes (structSize..index + pageCount), nothing past it written.
    constexpr uint32_t kOld = 16;
    std::vector<unsigned char> raw(kOld * 3 + 8, 0xAB);
    uint32_t sz = kOld;
    std::memcpy(raw.data(), &sz, sizeof(sz));
    CHECK(r.t->enumTabs(kPluginA, reinterpret_cast<ol_stash_tab_info*>(raw.data()), 3, &n) == OL_OK);
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t s = 0, kind = 0;
        std::memcpy(&s, raw.data() + i * kOld, 4);
        std::memcpy(&kind, raw.data() + i * kOld + 4, 4);
        CHECK(s == kOld);
        CHECK(kind == static_cast<uint32_t>(i == 0 ? OL_STASH_TAB_PERSONAL : i == 1 ? OL_STASH_TAB_SHARED : OL_STASH_TAB_PLUGIN));
    }
    for (size_t i = kOld * 3; i < raw.size(); ++i) CHECK(raw[i] == 0xAB);

    // A newer caller: stride larger than the struct; the tail of each element is left alone.
    struct Newer {
        ol_stash_tab_info info;
        uint64_t tail;
    };
    Newer newer[3] {};
    for (auto& e : newer) e.tail = 0x1122334455667788ull;
    newer[0].info.structSize = sizeof(Newer);
    CHECK(r.t->enumTabs(kPluginA, &newer[0].info, 3, &n) == OL_OK);
    CHECK(newer[2].info.kind == OL_STASH_TAB_PLUGIN && newer[2].info.structSize == sizeof(ol_stash_tab_info));
    for (const auto& e : newer) CHECK(e.tail == 0x1122334455667788ull);

    // structSize below 4 is rejected and nothing is written.
    ol_stash_tab_info tiny {};
    tiny.structSize = 3;
    tiny.kind = 99;
    CHECK(r.t->enumTabs(kPluginA, &tiny, 1, &n) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(tiny.kind == 99);
}

void test_sh06_active_select_flash() {
    Rig r;
    ol_stash_tab_info info {};
    info.structSize = sizeof(info);
    CHECK(r.t->getActiveTab(kPluginA, &info) == OL_OK);
    CHECK(info.kind == OL_STASH_TAB_PERSONAL);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_SHARED, 2) == OL_OK);
    CHECK(g_host.selects.size() == 1 && g_host.selects[0].second == 2);
    CHECK(r.t->getActiveTab(kPluginA, &info) == OL_OK);
    CHECK(info.kind == OL_STASH_TAB_SHARED && info.index == 2);
    CHECK(r.t->selectTab(kPluginA, 0, 0) == OL_ERR_INVALID_ARG);
    CHECK(r.t->selectTab(kPluginA, 5, 0) == OL_ERR_INVALID_ARG);
    CHECK(r.t->flashTab(kPluginA, OL_STASH_TAB_SHARED, 1, 0xFFFF0000u, 1500) == OL_OK);
    CHECK(g_host.lastFlashColor == 0xFFFF0000u && g_host.lastFlashMs == 1500);
    CHECK(r.t->flashTab(kPluginA, 9, 1, 0, 0) == OL_ERR_INVALID_ARG);
    // Closed stash: selectTab opens nothing.
    g_host.stashOpen = false;
    CHECK(r.t->getActiveTab(kPluginA, &info) == OL_ERR_UNAVAILABLE);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_PERSONAL, 0) == OL_ERR_UNAVAILABLE);
    // Truncated output: an 8-byte caller gets structSize and kind only.
    g_host.stashOpen = true;
    struct {
        uint32_t structSize;
        uint32_t kind;
        uint32_t guard;
    } small {8, 0, 0xCAFEu};
    CHECK(r.t->getActiveTab(kPluginA, reinterpret_cast<ol_stash_tab_info*>(&small)) == OL_OK);
    CHECK(small.structSize == 8 && small.kind == OL_STASH_TAB_SHARED && small.guard == 0xCAFEu);
    ol_stash_tab_info bad {};
    bad.structSize = 2;
    CHECK(r.t->getActiveTab(kPluginA, &bad) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(r.t->getActiveTab(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

void test_sh05_bind_grid() {
    Rig r;
    ol_grid_binding_desc d {};
    d.structSize = OL_GRID_BINDING_DESC_V1_SIZE;
    d.location = OL_ITEM_LOC_SHARED_STASH;
    d.page = 2;
    d.widget.value = 77;
    d.cellX = 1;
    d.cellY = 2;
    d.cellWidth = 5;
    d.pageOffsetX = 3;
    ol_grid_binding b {};
    CHECK(r.t->bindGrid(kPluginA, &d, &b) == OL_OK);
    CHECK(b.value != 0 && g_host.bindings.size() == 1);
    const auto& hb = g_host.bindings.begin()->second;
    CHECK(hb.widgetId == 7700 && hb.page == 2 && hb.cellX == 1 && hb.cellY == 2 && hb.cellWidth == 5 &&
          hb.pageOffsetX == 3 && hb.stockPanel == 0);

    // A stock grid inside the mercenary panel.
    ol_grid_binding_desc m {};
    m.structSize = OL_GRID_BINDING_DESC_V1_SIZE;
    m.location = OL_ITEM_LOC_CUSTOM;
    m.page = 7;
    m.stockPanel = OL_STOCK_PANEL_MERCENARY;
    m.gridPath = "MercInventory/Grid";
    ol_grid_binding mb {};
    CHECK(r.t->bindGrid(kPluginA, &m, &mb) == OL_OK);
    CHECK(g_host.bindingPaths[g_host.bindings.rbegin()->first] == "MercInventory/Grid");

    // Validation.
    ol_grid_binding_desc v = d;
    v.widget.value = 78; // unknown widget handle
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_STALE_HANDLE);
    v = d;
    v.structSize = 8;
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_BAD_STRUCT_SIZE);
    v = d;
    v.location = 0;
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_INVALID_ARG);
    v = d;
    v.gridPath = "x"; // widget and path together
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_INVALID_ARG);
    v = m;
    v.gridPath = nullptr;
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_INVALID_ARG);
    v = m;
    v.stockPanel = 99;
    CHECK(r.t->bindGrid(kPluginA, &v, &b) == OL_ERR_INVALID_ARG);
    CHECK(r.t->bindGrid(kPluginA, nullptr, &b) == OL_ERR_INVALID_ARG);

    CHECK(r.t->unbindGrid(kPluginB, mb) == OL_ERR_DENIED);
    CHECK(r.t->unbindGrid(kPluginA, mb) == OL_OK);
    CHECK(r.t->unbindGrid(kPluginA, mb) == OL_ERR_STALE_HANDLE);
    CHECK(g_host.bindings.size() == 1);

    // No widget resolver bound: plugin widgets cannot be resolved.
    r.svc.SetWidgetResolver(nullptr);
    CHECK(r.t->bindGrid(kPluginA, &d, &b) == OL_ERR_UNAVAILABLE);
}

void test_sh12_enum_pages_and_items() {
    Rig r;
    g_host.items[{OL_ITEM_LOC_SHARED_STASH, 1}] = {{4, 10}, {4, 11}, {4, 12}};
    uint32_t pages[8] {};
    uint32_t n = 0;
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_SHARED_STASH, pages, 8, &n) == OL_OK);
    CHECK(n == 3 && pages[0] == 0 && pages[2] == 2);
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_SHARED_STASH, pages, 1, &n) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 3);
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_INVENTORY, pages, 8, &n) == OL_ERR_INVALID_ARG);
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_STASH, nullptr, 4, &n) == OL_ERR_INVALID_ARG);

    ol_unit units[8] {};
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, units, 8, &n) == OL_OK);
    CHECK(n == 3 && units[0].value != 0 && units[0].value != units[1].value);
    // Same item, same handle.
    ol_unit again[8] {};
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, again, 8, &n) == OL_OK);
    CHECK(again[2].value == units[2].value);
    // Size query, then a closed page with nothing on it.
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(n == 3);
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 2, units, 8, &n) == OL_OK);
    CHECK(n == 0);
    // Items entering between the size query and the fill are picked up.
    g_host.growPerEnum = 2;
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, units, 8, &n) == OL_OK);
    CHECK(n >= 5);
    g_host.growPerEnum = 0;
    // No unit mapper: items cannot be named.
    r.svc.SetUnitMapper(nullptr);
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, units, 8, &n) == OL_ERR_UNAVAILABLE);
}

void test_it20_belt() {
    Rig r;
    g_host.belt[0] = {4, 50};
    g_host.belt[5] = {4, 51};
    ol_belt_layout belt {};
    belt.structSize = sizeof(belt);
    CHECK(r.t->getBeltLayout(kPluginA, &belt) == OL_OK);
    CHECK(belt.columns == 4 && belt.rows == 2);
    CHECK(belt.slots[0].value != 0 && belt.slots[5].value != 0 && belt.slots[1].value == 0);
    // Truncation: an old caller that only knows columns and rows.
    struct {
        ol_belt_layout head;
    } holder {};
    std::memset(&holder, 0xEE, sizeof(holder));
    holder.head.structSize = 12;
    CHECK(r.t->getBeltLayout(kPluginA, &holder.head) == OL_OK);
    CHECK(holder.head.structSize == 12 && holder.head.columns == 4 && holder.head.rows == 2);
    CHECK(holder.head.reserved == 0xEEEEEEEEu);
    belt.structSize = 0;
    CHECK(r.t->getBeltLayout(kPluginA, &belt) == OL_ERR_BAD_STRUCT_SIZE);
    // A host reporting more slots than fit is refused.
    g_host.beltColumns = 5;
    g_host.beltRows = 4;
    belt.structSize = sizeof(belt);
    CHECK(r.t->getBeltLayout(kPluginA, &belt) == OL_ERR_INTERNAL);
    g_host.beltColumns = 4;
    g_host.beltRows = 2;

    // routeToBelt: the first empty cell.
    ol_unit potion {r.mapper.toHandle({4, 60})};
    uint32_t col = 99, row = 99;
    CHECK(r.t->routeToBelt(kPluginA, potion, &col, &row) == OL_OK);
    CHECK(col == 1 && row == 0);
    ol_unit sword {r.mapper.toHandle({1, 61})};
    CHECK(r.t->routeToBelt(kPluginA, sword, &col, &row) == OL_ERR_NOT_FOUND);
    CHECK(r.t->routeToBelt(kPluginA, ol_unit {424242}, &col, &row) == OL_ERR_STALE_HANDLE);
    CHECK(r.t->routeToBelt(kPluginA, potion, nullptr, &row) == OL_ERR_INVALID_ARG);
}

void test_events_and_hooks() {
    Rig r;
    ol_stash_tab_desc d = tabDesc("a.runes", 7);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_OK);
    const uint64_t tabId = g_host.tabs[0].id;
    g_host.hooks->tabSelected(OL_STASH_TAB_PLUGIN, 7, tabId, g_host.core);
    CHECK(r.events.tabEvents.size() == 1);
    CHECK(r.events.tabEvents[0].header.eventId == OL_EVENT_STASH_TAB_SELECTED);
    CHECK(r.events.tabEvents[0].tab.value == tab.value);
    CHECK(r.events.tabEvents[0].header.structSize == sizeof(ol_event_stash_tab));
    g_host.hooks->pageChanged(OL_ITEM_LOC_CUSTOM, 7, g_host.core);
    CHECK(r.events.tabEvents.size() == 2 && r.events.tabEvents[1].kind == OL_STASH_TAB_PLUGIN &&
          r.events.tabEvents[1].tab.value == tab.value);
    g_host.hooks->pageChanged(OL_ITEM_LOC_SHARED_STASH, 2, g_host.core);
    CHECK(r.events.tabEvents.size() == 3 && r.events.tabEvents[2].kind == OL_STASH_TAB_SHARED &&
          r.events.tabEvents[2].index == 2);
    g_host.hooks->pageChanged(OL_ITEM_LOC_INVENTORY, 0, g_host.core); // not a stash page
    CHECK(r.events.tabEvents.size() == 3);
    g_host.hooks->beltChanged(OL_BELT_ITEM_ADDED, 1, 0, ol_unit_ref {4, 70}, g_host.core);
    CHECK(r.events.beltEvents.size() == 1 && r.events.beltEvents[0].item.value != 0 &&
          r.events.beltEvents[0].column == 1);
    g_host.hooks->beltChanged(OL_BELT_LAYOUT, 0, 0, ol_unit_ref {0, 0}, g_host.core);
    CHECK(r.events.beltEvents.size() == 2 && r.events.beltEvents[1].item.value == 0);
    g_host.hooks->beltChanged(77, 0, 0, ol_unit_ref {0, 0}, g_host.core);
    CHECK(r.events.beltEvents.size() == 2);
}

void test_reentrant_host_and_handlers() {
    Rig r;
    // The event handler calls enumTabs; the host reports a selection from inside addTab.
    r.events.svc = &r.svc;
    g_host.selectOnAdd = true;
    ol_stash_tab_desc d = tabDesc("a.runes", 7);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_OK);
    CHECK(r.events.tabEvents.size() == 1);
    CHECK(r.events.reentrantCount == 3); // personal, shared, the new tab
    // A hook from another thread while the UI thread is set: the service only raises the event.
    r.svc.SetUiThread(std::this_thread::get_id());
    std::thread other([&] {
        g_host.hooks->pageChanged(OL_ITEM_LOC_STASH, 0, g_host.core);
        uint32_t n = 0;
        CHECK(r.t->enumTabs(kPluginA, nullptr, 0, &n) == OL_ERR_WRONG_THREAD);
        ol_stash_tab_desc d2 = tabDesc("b.x", 9);
        ol_stash_tab t2 {};
        CHECK(r.t->registerTab(kPluginB, &d2, &t2) == OL_ERR_WRONG_THREAD);
    });
    other.join();
    CHECK(r.events.tabEvents.size() == 2);
    CHECK(g_host.tabs.size() == 1);
}

void test_unload_cleanup() {
    Rig r;
    ol_stash_tab_desc d = tabDesc("a.one", 1);
    ol_stash_tab t1 {}, t2 {}, t3 {};
    CHECK(r.t->registerTab(kPluginA, &d, &t1) == OL_OK);
    d = tabDesc("a.two", 2);
    CHECK(r.t->registerTab(kPluginA, &d, &t2) == OL_OK);
    d = tabDesc("b.one", 3);
    CHECK(r.t->registerTab(kPluginB, &d, &t3) == OL_OK);
    ol_grid_binding_desc g {};
    g.structSize = OL_GRID_BINDING_DESC_V1_SIZE;
    g.location = OL_ITEM_LOC_STASH;
    g.widget.value = 77;
    ol_grid_binding b {};
    CHECK(r.t->bindGrid(kPluginA, &g, &b) == OL_OK);
    r.svc.OnPluginUnload(kPluginA);
    CHECK(r.svc.TabCount() == 1 && r.svc.BindingCount() == 0);
    CHECK(g_host.tabs.size() == 1 && g_host.tabs[0].name == "b.one");
    CHECK(g_host.bindings.empty() && g_host.unbindCalls == 1 && g_host.removeCalls == 2);
    CHECK(r.t->removeTab(kPluginA, t1) == OL_ERR_STALE_HANDLE);
    // The freed name and page can be taken again.
    d = tabDesc("a.one", 1);
    CHECK(r.t->registerTab(kPluginB, &d, &t1) == OL_OK);
}

void test_fakegame_site_backend() {
    // The service driven through the fakegame site's backend, which reports
    // a tab selection inline from inside selectTab.
    Rig r(false);
    r.events.svc = &r.svc;
    CHECK(r.svc.Bind(&ol_fakegame_stash_ui_backend, nullptr) == OL_OK);
    ol_stash_tab_desc d = tabDesc("a.site", 40);
    ol_stash_tab tab {};
    CHECK(r.t->registerTab(kPluginA, &d, &tab) == OL_OK);
    std::vector<ol_stash_tab_info> infos(4);
    for (auto& i : infos) i.structSize = sizeof(i);
    uint32_t n = 0;
    CHECK(r.t->enumTabs(kPluginA, infos.data(), 4, &n) == OL_OK);
    CHECK(n == 3 && infos[2].kind == OL_STASH_TAB_PLUGIN && infos[2].tab.value == tab.value &&
          std::strcmp(infos[2].label, "Runes") == 0);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_PLUGIN, 40) == OL_OK);
    CHECK(r.events.tabEvents.size() == 1 && r.events.tabEvents[0].tab.value == tab.value);
    CHECK(r.events.reentrantCount == 3);
    ol_stash_tab_info active {};
    active.structSize = sizeof(active);
    CHECK(r.t->getActiveTab(kPluginA, &active) == OL_OK && active.kind == OL_STASH_TAB_PLUGIN && active.index == 40);
    CHECK(r.t->selectTab(kPluginA, OL_STASH_TAB_PLUGIN, 41) == OL_ERR_NOT_FOUND);
    uint32_t pages[4] {};
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_CUSTOM, pages, 4, &n) == OL_OK && n == 1 && pages[0] == 40);
    ol_unit items[4] {};
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_SHARED_STASH, 1, items, 4, &n) == OL_OK && n == 3);
    CHECK(r.t->enumPageItems(kPluginA, OL_ITEM_LOC_STASH, 0, items, 1, &n) == OL_ERR_BUFFER_TOO_SMALL && n == 2);
    ol_belt_layout belt {};
    belt.structSize = sizeof(belt);
    CHECK(r.t->getBeltLayout(kPluginA, &belt) == OL_OK && belt.columns == 4 && belt.rows == 2);
    CHECK(belt.slots[0].value != 0 && belt.slots[5].value != 0 && belt.slots[1].value == 0);
    uint32_t col = 0, row = 0;
    CHECK(r.t->routeToBelt(kPluginA, ol_unit {r.mapper.toHandle({4, 33})}, &col, &row) == OL_OK && col == 1 && row == 0);
    CHECK(r.t->routeToBelt(kPluginA, ol_unit {r.mapper.toHandle({4, 20})}, &col, &row) == OL_ERR_NOT_FOUND);
    ol_grid_binding_desc g {};
    g.structSize = OL_GRID_BINDING_DESC_V1_SIZE;
    g.location = OL_ITEM_LOC_CUSTOM;
    g.page = 40;
    g.stockPanel = OL_STOCK_PANEL_MERCENARY;
    g.gridPath = "Grid";
    ol_grid_binding b {};
    CHECK(r.t->bindGrid(kPluginA, &g, &b) == OL_OK);
    r.svc.OnPluginUnload(kPluginA);
    CHECK(r.t->enumPages(kPluginA, OL_ITEM_LOC_CUSTOM, pages, 4, &n) == OL_OK && n == 0);
    r.svc.Unbind();
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"unbound_unavailable", test_unbound_unavailable},
    {"null_slot_unsupported", test_null_slot_unsupported},
    {"sh01_register_tab", test_sh01_register_tab},
    {"sh01_desc_validation", test_sh01_desc_validation},
    {"sh06_enum_tabs_and_stride", test_sh06_enum_tabs_and_stride},
    {"sh06_active_select_flash", test_sh06_active_select_flash},
    {"sh05_bind_grid", test_sh05_bind_grid},
    {"sh12_enum_pages_and_items", test_sh12_enum_pages_and_items},
    {"it20_belt", test_it20_belt},
    {"events_and_hooks", test_events_and_hooks},
    {"reentrant_host_and_handlers", test_reentrant_host_and_handlers},
    {"unload_cleanup", test_unload_cleanup},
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
