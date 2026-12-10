/* SPDX-License-Identifier: MIT */
// Contract suite of openloader-menu: title detection, the layout patch, the four actions, Direct TCP/IP and teardown.
#include "menu_fake_host.hpp"

#include "endpoint.hpp"
#include "menu_controller.hpp"
#include "menu_strings.hpp"

#include <string>

using namespace menu_test;
using namespace openloader::menu;

extern "C" {
const ol_plugin_manifest* OL_CALL ol_plugin_query(void) noexcept;
ol_result OL_CALL ol_plugin_load(const ol_load_params* params) noexcept;
void OL_CALL ol_plugin_unload(ol_plugin self) noexcept;
}

namespace {

uint64_t g_titlePanel = 0;
uint64_t g_charPanel = 0;

void Reset() {
    g = Host {};
    g_titlePanel = g.AddStockPanel("MainMenu");
    g_charPanel = g.AddStockPanel("CharacterSelect");
}

ol_result Load(uint32_t phase = OL_PHASE_ATTACH) {
    g.phase = phase;
    ol_load_params p {};
    p.structSize = sizeof(p);
    p.apiVersion = OL_API_VERSION;
    p.self = kSelf;
    p.api = CoreTable();
    p.pluginPath = "openloader-menu";
    p.dataDir = "openloader-menu-data";
    p.phase = phase;
    return ol_plugin_load(&p);
}

void Unload() { ol_plugin_unload(kSelf); }

void Raise(const ol_event& event) {
    auto subs = g.subs;
    for (const auto& [id, s] : subs) {
        if (s.eventId == event.eventId && g.subs.count(id) != 0) s.fn(&event, s.userData);
    }
}

void Ready() {
    g.phase = OL_PHASE_RUNNING;
    ol_event e {};
    e.structSize = sizeof(e);
    e.eventId = OL_EVENT_READY;
    Raise(e);
}

void SetModes(uint64_t modes) {
    ol_event_ui_mode e {};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_UI_MODE;
    e.changed = g.modes ^ modes;
    e.modes = modes;
    g.modes = modes;
    Raise(e.header);
}

void JoinState(uint32_t state) {
    g.joinState = state;
    ol_event_join_state e {};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_JOIN_STATE;
    e.state = state;
    Raise(e.header);
}

void SettingsApplied(uint64_t page) {
    ol_event_settings e {};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_SETTINGS_APPLIED;
    e.page.value = page;
    e.action = OL_SETTINGS_APPLY;
    e.changed = 1;
    Raise(e.header);
}

bool Click(const std::string& panel, const std::string& path) {
    auto listeners = g.listeners;
    bool found = false;
    for (const auto& [id, l] : listeners) {
        if ((l.mask & OL_WIDGET_EV_CLICK) == 0 || l.panel != panel || !MatchPattern(l.pattern, path)) continue;
        if (g.listeners.count(id) == 0) continue;
        ol_uix_widget_event e {};
        e.structSize = sizeof(e);
        e.kind = OL_WIDGET_EV_CLICK;
        e.button = 1;
        std::snprintf(e.path, sizeof(e.path), "%s", path.c_str());
        l.fn(&e, l.userData);
        found = true;
    }
    return found;
}

std::string TitlePath(const char* name) { return std::string("Root/OpenLoaderMenu/") + name; }
bool ClickTitle(const char* name) { return Click("MainMenu", TitlePath(name)); }
bool ClickDialog(const char* name) { return Click(kDialogPanel, name); }

uint64_t DialogPanel() {
    for (const auto& p : g.panels) {
        if (p.second.name == kDialogPanel) return p.first;
    }
    return 0;
}

Widget* DialogWidget(const char* path) {
    uint64_t panel = DialogPanel();
    for (auto& w : g.widgets) {
        if (w.second.panel == panel && w.second.path == path) return &w.second;
    }
    return nullptr;
}

bool DialogVisible() {
    uint64_t panel = DialogPanel();
    return panel != 0 && g.panels[panel].visible;
}

std::string Status() {
    Widget* w = DialogWidget(kDialogStatus);
    return w != nullptr ? w->text : std::string("<no status>");
}

const Patch* OnlyPatch() { return g.patches.size() == 1 ? &g.patches.begin()->second : nullptr; }

uint64_t PageId() { return g.pages.empty() ? 0 : g.pages.begin()->first; }

void EnterTitle() {
    CHECK_EQ(Load(), OL_OK);
    g.modes = OL_UI_MODE_FRONTEND;
    Ready();
}

bool Emitted(const char* name) {
    auto it = g.eventIds.find(name);
    if (it == g.eventIds.end()) return false;
    for (uint32_t id : g.emitted) {
        if (id == it->second) return true;
    }
    return false;
}

bool HasLog(int32_t level, const char* fragment) {
    for (const auto& l : g.logs) {
        if (l.first == level && l.second.find(fragment) != std::string::npos) return true;
    }
    return false;
}

bool Subscribed(uint32_t eventId) {
    for (const auto& s : g.subs) {
        if (s.second.eventId == eventId) return s.second.deliverOn == OL_THREAD_UI;
    }
    return false;
}

std::string TypeAndJoin(const char* text) {
    Widget* address = DialogWidget(kDialogAddress);
    if (address == nullptr) return "<no address>";
    address->text = text;
    ClickDialog(kDialogJoin);
    return Status();
}

// ---- cases -------------------------------------------------------------------------

void test_manifest() {
    const ol_plugin_manifest* m = ol_plugin_query();
    CHECK(m != nullptr);
    CHECK_EQ(m->structSize, OL_PLUGIN_MANIFEST_V1_SIZE);
    CHECK_EQ(m->apiVersion, OL_API_VERSION);
    CHECK(std::string(m->id) == "openloader-menu");
    CHECK_EQ(m->flags, OL_PLUGIN_FLAG_NETWORK);
    CHECK_EQ(m->requiredCaps, 0u);
    CHECK_EQ(m->dependencyCount, 0u);
}

void test_title_phase_detection() {
    Reset();
    CHECK_EQ(Load(), OL_OK);
    CHECK(Subscribed(OL_EVENT_READY) && Subscribed(OL_EVENT_UI_MODE));
    CHECK(Subscribed(OL_EVENT_SETTINGS_APPLIED) && Subscribed(OL_EVENT_JOIN_STATE));
    CHECK(g.patches.empty());

    SetModes(OL_UI_MODE_FRONTEND);
    CHECK(g.patches.empty());
    g.modes = 0;
    Ready();
    CHECK(g.patches.empty());

    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.patches.size(), 1u);
    SetModes(OL_UI_MODE_FRONTEND | OL_UI_MODE_PANEL_OPEN);
    CHECK_EQ(g.patchAttempts, 1u);

    SetModes(OL_UI_MODE_FRONTEND | OL_UI_MODE_LOADING);
    CHECK(g.patches.empty() && g.listeners.empty() && g.OwnPanels() == 0);
    SetModes(OL_UI_MODE_IN_GAME);
    CHECK(g.patches.empty());
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.patches.size(), 1u);
    SetModes(OL_UI_MODE_IN_GAME | OL_UI_MODE_FRONTEND);
    CHECK(g.patches.empty());
    Unload();
}

void test_late_load_installs_on_ui_task() {
    Reset();
    g.modes = OL_UI_MODE_FRONTEND;
    CHECK_EQ(Load(OL_PHASE_RUNNING), OL_OK);
    CHECK(g.patches.empty());
    CHECK_EQ(g.tasks.size(), 1u);
    auto tasks = g.tasks;
    g.tasks.clear();
    for (auto& t : tasks) t.first(t.second);
    CHECK_EQ(g.patches.size(), 1u);
    Unload();
}

void test_layout_patch_registration() {
    Reset();
    EnterTitle();
    const Patch* p = OnlyPatch();
    CHECK(p != nullptr);
    if (p == nullptr) return;
    CHECK(p->layout == "MainMenu");
    CHECK_EQ(p->flags & OL_PATCH_FLAG_OPTIONAL, 0u);
    CHECK_EQ(p->ops.size(), 5u);
    if (p->ops.size() != 5u) return;
    CHECK(p->ops[0].kind == OL_PATCH_OP_ADD && p->ops[0].path == "Root/OpenLoaderMenu" && p->ops[0].parent == "Root");
    CHECK(p->ops[0].value.find("\"type\":\"Panel\"") != std::string::npos);
    const char* names[] = {kButtonOfflinePlay, kButtonDirectJoin, kButtonSettings, kButtonExit};
    const char* labels[] = {"\"Offline Play\"", "\"Direct TCP/IP\"", "\"Settings & Plugins\"", "\"Exit\""};
    for (size_t i = 0; i < 4; ++i) {
        const Op& op = p->ops[i + 1];
        CHECK(op.kind == OL_PATCH_OP_ADD);
        CHECK(op.path == TitlePath(names[i]));
        CHECK(op.parent == "Root/OpenLoaderMenu");
        CHECK(op.value.find("\"type\":\"Button\"") != std::string::npos);
        CHECK(op.value.find(labels[i]) != std::string::npos);
        CHECK(op.rect.height > 0 && op.rect.width > 0);
        if (i > 0) CHECK(op.rect.y >= p->ops[i].rect.y + p->ops[i].rect.height);
    }
    CHECK(p->ops[4].rect.y + p->ops[4].rect.height <= p->ops[0].rect.height);

    CHECK_EQ(g.listeners.size(), 2u);
    bool title = false;
    bool dialog = false;
    for (const auto& l : g.listeners) {
        title = title || (l.second.panel == "MainMenu" && l.second.pattern == "Root/OpenLoaderMenu/*");
        dialog = dialog || (l.second.panel == kDialogPanel && l.second.pattern == "*");
        CHECK_EQ(l.second.mask, static_cast<uint32_t>(OL_WIDGET_EV_CLICK));
    }
    CHECK(title && dialog);

    uint64_t panel = DialogPanel();
    CHECK(panel != 0 && g.panels[panel].own && !g.panels[panel].visible);
    CHECK(g.panels[panel].layoutPath == "openloader-menu/direct_join.json");
    CHECK_EQ(g.panels[panel].flags, OL_PANEL_FLAG_START_HIDDEN | OL_PANEL_FLAG_MODAL | OL_PANEL_FLAG_CLOSE_ON_ESC);

    CHECK_EQ(g.pages.size(), 1u);
    const Page& page = g.pages.begin()->second;
    CHECK(page.title == "OpenLoader Menu");
    CHECK(page.keys.size() == 8u && page.keys[0] == "enabled" && page.keys[1] == "wire_profile");
    CHECK_EQ(g.batches.size(), 1u);
    CHECK(g.joinRequests.empty());
    Unload();
}

void test_offline_play_transition() {
    Reset();
    EnterTitle();
    CHECK(ClickTitle(kButtonOfflinePlay));
    CHECK(g.panels[g_charPanel].visible);
    CHECK(!g.panels[g_titlePanel].visible);
    CHECK(Emitted(kEventOfflinePlay));
    CHECK(g.joinRequests.empty() && g.leaves == 0);
    Unload();

    Reset();
    uint64_t solo = g.AddStockPanel("SoloSelect");
    g.configStrings["offline_panel"] = "SoloSelect";
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    CHECK(DialogVisible());
    ClickTitle(kButtonOfflinePlay);
    CHECK(g.panels[solo].visible && !g.panels[g_charPanel].visible);
    CHECK(!DialogVisible());
    Unload();
}

void test_offline_play_missing_panel_logs() {
    Reset();
    g.configStrings["offline_panel"] = "NoSuchPanel";
    EnterTitle();
    size_t before = g.LogsAtLeast(OL_LOG_WARN);
    CHECK(ClickTitle(kButtonOfflinePlay));
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), before + 1);
    CHECK(HasLog(OL_LOG_WARN, "Offline Play"));
    CHECK_EQ(g.patches.size(), 1u);
    Unload();
}

void test_endpoint_validation() {
    struct Good {
        const char* text;
        const char* host;
        uint32_t port;
        const char* canonical;
    };
    const Good good[] = {
        {"127.0.0.1:4000", "127.0.0.1", 4000, "127.0.0.1:4000"},
        {"  192.168.1.20:6112\t", "192.168.1.20", 6112, "192.168.1.20:6112"},
        {"localhost:1", "localhost", 1, "localhost:1"},
        {"my-host.lan:65535", "my-host.lan", 65535, "my-host.lan:65535"},
        {"[::1]:4000", "::1", 4000, "[::1]:4000"},
        {"[fe80::1:2]:7", "fe80::1:2", 7, "[fe80::1:2]:7"},
        {"[::ffff:10.0.0.1]:80", "::ffff:10.0.0.1", 80, "[::ffff:10.0.0.1]:80"},
        {"[2001:db8:0:0:0:0:0:1]:9", "2001:db8:0:0:0:0:0:1", 9, "[2001:db8:0:0:0:0:0:1]:9"},
    };
    for (const Good& c : good) {
        Endpoint e;
        EndpointError err = ParseEndpoint(c.text, e);
        CHECK(err == EndpointError::None);
        CHECK(e.host == c.host);
        CHECK_EQ(e.port, c.port);
        CHECK(FormatEndpoint(e) == c.canonical);
    }
    struct Bad {
        std::string text;
        EndpointError error;
    };
    const Bad bad[] = {
        {"", EndpointError::Empty},
        {"   ", EndpointError::Empty},
        {"localhost", EndpointError::MissingPort},
        {"localhost:", EndpointError::MissingPort},
        {"[::1]", EndpointError::MissingPort},
        {"localhost:0", EndpointError::BadPort},
        {"localhost:65536", EndpointError::BadPort},
        {"localhost:12a", EndpointError::BadPort},
        {"localhost:+1", EndpointError::BadPort},
        {"localhost:000001", EndpointError::BadPort},
        {"tcp://host:1", EndpointError::NotAnAddress},
        {"host:1/path", EndpointError::NotAnAddress},
        {"user@host:1", EndpointError::NotAnAddress},
        {"ho st:1", EndpointError::NotAnAddress},
        {std::string("host\x01:1"), EndpointError::NotAnAddress},
        {"::1:4000", EndpointError::Ipv6NeedsBrackets},
        {"[::1]4000", EndpointError::BadHost},
        {"[::g]:1", EndpointError::BadHost},
        {"[1:2:3:4:5:6:7:8:9]:1", EndpointError::BadHost},
        {"[1::2::3]:1", EndpointError::BadHost},
        {"[1:2:3:4:5:6:7]:1", EndpointError::BadHost},
        {"256.1.1.1:1", EndpointError::BadHost},
        {"1.2.3:1", EndpointError::BadHost},
        {"01.2.3.4:1", EndpointError::BadHost},
        {"-bad.host:1", EndpointError::BadHost},
        {"bad-.host:1", EndpointError::BadHost},
        {"a..b:1", EndpointError::BadHost},
        {":4000", EndpointError::BadHost},
        {"[]:1", EndpointError::BadHost},
        {std::string(300, 'a') + ":1", EndpointError::TooLong},
    };
    for (const Bad& c : bad) {
        Endpoint e;
        EndpointError err = ParseEndpoint(c.text, e);
        if (err != c.error) std::fprintf(stderr, "endpoint case '%s' gave %u\n", c.text.c_str(), static_cast<unsigned>(err));
        CHECK(err == c.error);
        CHECK(e.host.empty() && e.port == 0);
    }
    CHECK(std::string(EndpointErrorKey(EndpointError::BadPort)) != EndpointErrorKey(EndpointError::BadHost));
}

void test_direct_join_dispatch() {
    Reset();
    EnterTitle();
    CHECK(g.joinRequests.empty());
    CHECK(ClickTitle(kButtonDirectJoin));
    CHECK(DialogVisible());
    CHECK(DialogWidget(kDialogAddress) != nullptr && DialogWidget(kDialogAddress)->text.empty());

    CHECK(TypeAndJoin(" 192.168.1.20:4000 ") == "Connecting...");
    CHECK_EQ(g.joinRequests.size(), 1u);
    if (g.joinRequests.size() == 1u) {
        const ol_direct_join_request& r = g.joinRequests[0];
        CHECK_EQ(r.structSize, static_cast<uint32_t>(sizeof(ol_direct_join_request)));
        CHECK(g.joinHosts[0] == "192.168.1.20");
        CHECK_EQ(r.port, 4000u);
        CHECK_EQ(r.flags, 0u);
        CHECK_EQ(r.wireProfile, static_cast<uint32_t>(OL_WIRE_PROFILE_VANILLA));
    }
    CHECK(g.configStrings["last_endpoint"] == "192.168.1.20:4000");

    ClickDialog(kDialogCancel);
    CHECK_EQ(g.leaves, 1);
    CHECK(!DialogVisible());
    ClickTitle(kButtonDirectJoin);
    CHECK(DialogWidget(kDialogAddress)->text == "192.168.1.20:4000");
    CHECK(Status().empty());
    Unload();

    Reset();
    g.configStrings["wire_profile"] = "aligned_vitals";
    g.configStrings["last_endpoint"] = "10.0.0.5:4000";
    g.configBools["remember_endpoint"] = false;
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    CHECK(DialogWidget(kDialogAddress)->text.empty());
    TypeAndJoin("[::1]:4001");
    CHECK_EQ(g.joinRequests.size(), 1u);
    if (g.joinRequests.size() == 1u) {
        CHECK(g.joinHosts[0] == "::1");
        CHECK_EQ(g.joinRequests[0].port, 4001u);
        CHECK_EQ(g.joinRequests[0].wireProfile, static_cast<uint32_t>(OL_WIRE_PROFILE_ALIGNED_VITALS));
    }
    CHECK(g.configStrings["last_endpoint"] == "10.0.0.5:4000");
    Unload();
}

void test_direct_join_rejects_invalid_input() {
    Reset();
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    CHECK(TypeAndJoin("") == "Enter the server as host:port.");
    CHECK(TypeAndJoin("tcp://example.lan:4000") == "Enter only host:port, without a scheme or path.");
    CHECK(TypeAndJoin("example.lan") == "Add the port, as host:port.");
    CHECK(TypeAndJoin("example.lan:99999") == "The port must be a number from 1 to 65535.");
    CHECK(TypeAndJoin("::1:4000") == "Write an IPv6 address in brackets: [address]:port.");
    CHECK(TypeAndJoin("999.1.1.1:4000") == "The host is not a valid name or IP address.");
    CHECK(g.joinRequests.empty());
    CHECK(g.configStrings.count("last_endpoint") == 0);
    CHECK(DialogVisible());
    Unload();
}

void test_direct_join_busy_and_unsupported() {
    Reset();
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    g.joinResult = OL_ERR_BUSY;
    CHECK(TypeAndJoin("10.0.0.2:4000") == "A join is already in progress.");
    g.joinResult = OL_ERR_UNSUPPORTED;
    CHECK(TypeAndJoin("10.0.0.2:4000") == "Direct TCP/IP is not available in this session.");
    size_t warns = g.LogsAtLeast(OL_LOG_WARN);
    g.joinResult = OL_ERR_INTERNAL;
    CHECK(TypeAndJoin("10.0.0.2:4000") == "Could not join the server.");
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), warns + 1);
    CHECK_EQ(g.joinRequests.size(), 3u);
    CHECK(g.configStrings.count("last_endpoint") == 0);
    Unload();
}

void test_direct_join_state_updates() {
    Reset();
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    TypeAndJoin("10.0.0.3:4000");
    JoinState(OL_JOIN_HANDSHAKE);
    CHECK(Status() == "Checking the server's environment...");
    JoinState(OL_JOIN_REFUSED);
    CHECK(Status() == "The server refused this client's environment.");
    JoinState(OL_JOIN_FAILED);
    CHECK(Status() == "Could not join the server.");
    TypeAndJoin("10.0.0.3:4000");
    JoinState(OL_JOIN_ACCEPTED);
    CHECK(Status() == "Entering the game...");
    CHECK(DialogVisible());
    JoinState(OL_JOIN_IN_GAME);
    CHECK(!DialogVisible());
    SetModes(OL_UI_MODE_IN_GAME);
    CHECK(g.patches.empty() && DialogPanel() == 0);
    JoinState(OL_JOIN_CLOSED);
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.patches.size(), 1u);
    Unload();
}

void test_direct_join_cancel_leaves() {
    Reset();
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    ClickDialog(kDialogCancel);
    CHECK_EQ(g.leaves, 0);
    CHECK(!DialogVisible());
    ClickTitle(kButtonDirectJoin);
    TypeAndJoin("10.0.0.4:4000");
    JoinState(OL_JOIN_HANDSHAKE);
    ClickDialog(kDialogCancel);
    CHECK_EQ(g.leaves, 1);
    CHECK(!DialogVisible());
    Unload();
}

void test_no_direct_join_without_net() {
    Reset();
    g.netAvailable = false;
    EnterTitle();
    CHECK(HasLog(OL_LOG_INFO, "Direct TCP/IP is off"));
    CHECK(!Subscribed(OL_EVENT_JOIN_STATE));
    const Patch* p = OnlyPatch();
    CHECK(p != nullptr && p->ops.size() == 4u);
    if (p != nullptr) {
        for (const Op& op : p->ops) CHECK(op.path.find(kButtonDirectJoin) == std::string::npos);
    }
    CHECK(DialogPanel() == 0 && g.listeners.size() == 1u);
    ClickTitle(kButtonDirectJoin);
    CHECK(DialogPanel() == 0 && g.visibility.empty());
    CHECK(ClickTitle(kButtonOfflinePlay));
    CHECK(g.panels[g_charPanel].visible);
    Unload();
}

void DegradedRun() {
    CHECK_EQ(Load(), OL_OK);
    CHECK_EQ(g.logs.size(), 1u);
    CHECK(g.subs.empty() && g.batches.empty() && g.pages.empty());
    g.modes = OL_UI_MODE_FRONTEND;
    Ready();
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK(g.patches.empty() && g.listeners.empty() && g.OwnPanels() == 0 && g.tasks.empty());
    Unload();
    CHECK_EQ(g.logs.size(), 1u);
}

void test_degrade_without_ui_ext() {
    Reset();
    g.uiExtAvailable = false;
    DegradedRun();
    CHECK(HasLog(OL_LOG_INFO, "UI-ext service is unavailable"));
    Reset();
    g.uiExtAvailable = false;
    g.modes = OL_UI_MODE_FRONTEND;
    CHECK_EQ(Load(OL_PHASE_RUNNING), OL_OK);
    CHECK(g.tasks.empty() && g.logs.size() == 1u);
    Unload();
}

void test_degrade_without_ui() {
    Reset();
    g.uiAvailable = false;
    DegradedRun();
    CHECK(HasLog(OL_LOG_INFO, "the UI service is unavailable"));
}

void test_patch_failure_logs_once() {
    Reset();
    g.patchResult = OL_ERR_NOT_FOUND;
    EnterTitle();
    CHECK(g.patches.empty() && g.listeners.empty() && g.OwnPanels() == 0);
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), 1u);
    CHECK(HasLog(OL_LOG_WARN, "patching layout 'MainMenu' failed"));
    SetModes(OL_UI_MODE_IN_GAME);
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.patchAttempts, 2u);
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), 1u);
    g.patchResult = OL_OK;
    SetModes(OL_UI_MODE_IN_GAME);
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.patches.size(), 1u);
    CHECK(ClickTitle(kButtonOfflinePlay));
    Unload();
}

void test_dialog_failure_drops_direct_join() {
    Reset();
    g.dialogDeclaresWidgets = false;
    EnterTitle();
    const Patch* p = OnlyPatch();
    CHECK(p != nullptr && p->ops.size() == 4u);
    CHECK(g.OwnPanels() == 0 && g.listeners.size() == 1u);
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), 1u);
    SetModes(OL_UI_MODE_IN_GAME);
    SetModes(OL_UI_MODE_FRONTEND);
    CHECK_EQ(g.LogsAtLeast(OL_LOG_WARN), 1u);
    Unload();
}

void test_settings_opens_page() {
    Reset();
    EnterTitle();
    CHECK(PageId() != 0);
    CHECK(ClickTitle(kButtonSettings));
    CHECK(g.openedPages.size() == 1u && g.openedPages[0] == PageId());
    Unload();
}

void test_settings_applied_reinstalls() {
    Reset();
    g.AddStockPanel("TitleAlt");
    EnterTitle();
    g.configBools["enabled"] = false;
    SettingsApplied(PageId() + 999);
    CHECK_EQ(g.patches.size(), 1u);
    SettingsApplied(PageId());
    CHECK(g.patches.empty() && g.listeners.empty() && g.OwnPanels() == 0);
    g.configBools["enabled"] = true;
    g.configStrings["title_layout"] = "TitleAlt";
    g.configStrings["title_anchor"] = "Frame";
    SettingsApplied(PageId());
    const Patch* p = OnlyPatch();
    CHECK(p != nullptr && p->layout == "TitleAlt" && p->ops[0].path == "Frame/OpenLoaderMenu");
    CHECK(Click("TitleAlt", "Frame/OpenLoaderMenu/OfflinePlay"));
    CHECK(g.panels[g_charPanel].visible);
    Unload();
}

void test_exit_emits_and_runs_command() {
    Reset();
    EnterTitle();
    CHECK(ClickTitle(kButtonExit));
    CHECK(Emitted(kEventExit));
    CHECK(g.commands.empty());
    Unload();

    Reset();
    g.configStrings["exit_command"] = "loader.quit";
    EnterTitle();
    CHECK(ClickTitle(kButtonExit));
    CHECK(g.commands.size() == 1u && g.commands[0] == "loader.quit");
    Unload();
}

void test_localized_text() {
    Reset();
    g.translations[kStrOfflinePlay] = "Hors ligne";
    g.translations[kStrExit] = "Say \"bye\"\\";
    EnterTitle();
    const Patch* p = OnlyPatch();
    CHECK(p != nullptr && p->ops.size() == 5u);
    if (p != nullptr && p->ops.size() == 5u) {
        CHECK(p->ops[1].value.find("\"text\":\"Hors ligne\"") != std::string::npos);
        CHECK(p->ops[4].value.find("\"text\":\"Say \\\"bye\\\"\\\\\"") != std::string::npos);
    }
    Unload();

    Reset();
    g.locAvailable = false;
    EnterTitle();
    p = OnlyPatch();
    CHECK(p != nullptr && p->ops.size() == 5u && p->ops[1].value.find("\"Offline Play\"") != std::string::npos);
    ClickTitle(kButtonDirectJoin);
    CHECK(TypeAndJoin("nope") == "Add the port, as host:port.");
    Unload();
}

void test_unload_removes_everything() {
    Reset();
    EnterTitle();
    ClickTitle(kButtonDirectJoin);
    TypeAndJoin("10.0.0.9:4000");
    CHECK(!g.patches.empty() && !g.listeners.empty() && g.OwnPanels() == 1 && !g.subs.empty());
    Unload();
    CHECK(g.patches.empty());
    CHECK(g.listeners.empty());
    CHECK_EQ(g.OwnPanels(), 0u);
    CHECK(g.subs.empty());
    CHECK(g.pages.empty());
    CHECK(g.batches.empty());
    CHECK_EQ(g.leaves, 0);
    Unload();
    CHECK(g.patches.empty());
}

void test_unload_off_ui_thread() {
    Reset();
    EnterTitle();
    g.threadMask = OL_THREAD_GAME;
    Unload();
    CHECK(g.subs.empty() && g.batches.empty());
    CHECK_EQ(g.patches.size(), 1u);
    CHECK_EQ(g.listeners.size(), 2u);
}

} // namespace

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"manifest", test_manifest},
        {"title_phase_detection", test_title_phase_detection},
        {"late_load_installs_on_ui_task", test_late_load_installs_on_ui_task},
        {"layout_patch_registration", test_layout_patch_registration},
        {"offline_play_transition", test_offline_play_transition},
        {"offline_play_missing_panel_logs", test_offline_play_missing_panel_logs},
        {"endpoint_validation", test_endpoint_validation},
        {"direct_join_dispatch", test_direct_join_dispatch},
        {"direct_join_rejects_invalid_input", test_direct_join_rejects_invalid_input},
        {"direct_join_busy_and_unsupported", test_direct_join_busy_and_unsupported},
        {"direct_join_state_updates", test_direct_join_state_updates},
        {"direct_join_cancel_leaves", test_direct_join_cancel_leaves},
        {"no_direct_join_without_net", test_no_direct_join_without_net},
        {"degrade_without_ui_ext", test_degrade_without_ui_ext},
        {"degrade_without_ui", test_degrade_without_ui},
        {"patch_failure_logs_once", test_patch_failure_logs_once},
        {"dialog_failure_drops_direct_join", test_dialog_failure_drops_direct_join},
        {"settings_opens_page", test_settings_opens_page},
        {"settings_applied_reinstalls", test_settings_applied_reinstalls},
        {"exit_emits_and_runs_command", test_exit_emits_and_runs_command},
        {"localized_text", test_localized_text},
        {"unload_removes_everything", test_unload_removes_everything},
        {"unload_off_ui_thread", test_unload_off_ui_thread},
    };
    return runCases(cases, argc, argv);
}
