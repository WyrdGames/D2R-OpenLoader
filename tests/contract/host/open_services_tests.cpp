// Open API v1 service tables of OpenLoaderCore: queryService results, the UI tables' availability and
// thread rule, the net getters' structSize and what an unloaded plugin leaves behind.
// Host-neutral: builds on Linux against the same open_services.cpp the Windows core links.

#include "open_services.h"
#include "../../../services/chat/src/text_sink.h"

#include <openloader/api/ol_dispatch.h>
#include <openloader/client/ui_ext.h>
#include <openloader/client/client.h>
#include <openloader/core/session_policy.h>
#include <openloader/dev_session.h>
#include <openloader/host/backend/render_audio.h>
#include <openloader/gameplay.h>
#include <openloader/hooks.h>
#include <openloader/net.h>
#include <openloader/presentation.h>
#include <openloader/research.h>
#include <openloader/session_policy.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using openloader::core::OfflineNetTable;
using openloader::core::OpenServices;

int g_fail = 0;

void Check(bool condition, const char* text, int line) {
	if (!condition) {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, text);
		++g_fail;
	}
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

// The host's UI thread: backend calls that clean up must run on it, and queued tasks wait for Run().
struct UiHost {
	std::thread::id thread = std::this_thread::get_id();
	std::mutex mutex;
	std::vector<std::function<void()>> tasks;

	openloader::core::UiThread Binding() {
		return {thread, [this](std::function<void()> task) {
			        std::lock_guard lock(mutex);
			        tasks.push_back(std::move(task));
		        }};
	}
	void Run() {
		std::vector<std::function<void()>> queued;
		{
			std::lock_guard lock(mutex);
			queued.swap(tasks);
		}
		for (auto& task : queued) task();
	}
};

struct BackendLog {
	std::thread::id thread = std::this_thread::get_id();
	std::atomic<int> destroyed {0};
	std::atomic<int> offThread {0};
	std::atomic<uint32_t> eventMask {0};
	std::function<void()> reenter;

	void Called() {
		if (std::this_thread::get_id() != thread) ++offThread;
		if (reenter) reenter();
	}
};

BackendLog* g_backend = nullptr;

int32_t OL_CALL FakeCreatePanel(const char*, uint32_t, ol_ui_panel_id* outId, void*) OL_NOEXCEPT {
	static std::atomic<uint64_t> next {1};
	if (g_backend != nullptr) g_backend->Called();
	*outId = next++;
	return OL_OK;
}

int32_t OL_CALL FakeDestroyPanel(ol_ui_panel_id, void*) OL_NOEXCEPT {
	if (g_backend != nullptr) {
		g_backend->Called();
		++g_backend->destroyed;
	}
	return OL_OK;
}

int32_t OL_CALL FakeSetPanelVisible(ol_ui_panel_id, int32_t, void*) OL_NOEXCEPT {
	if (g_backend != nullptr) g_backend->Called();
	return OL_OK;
}

int32_t OL_CALL FakeGetMode(uint32_t* outMode, void*) OL_NOEXCEPT {
	if (g_backend != nullptr) g_backend->Called();
	*outMode = 1;
	return OL_OK;
}

int32_t OL_CALL FakeCreateOverlay(const char*, uint32_t, ol_ui_overlay_id* outId, void*) OL_NOEXCEPT {
	static std::atomic<uint64_t> next {1};
	if (g_backend != nullptr) g_backend->Called();
	*outId = next++;
	return OL_OK;
}

int32_t OL_CALL FakeDestroyOverlay(ol_ui_overlay_id, void*) OL_NOEXCEPT {
	if (g_backend != nullptr) {
		g_backend->Called();
		++g_backend->destroyed;
	}
	return OL_OK;
}

int32_t OL_CALL FakeSetEventMask(uint32_t mask, int32_t, void*) OL_NOEXCEPT {
	if (g_backend != nullptr) {
		g_backend->Called();
		g_backend->eventMask = mask;
	}
	return OL_OK;
}

ol_ui_ext_backend MakeExtBackend() {
	ol_ui_ext_backend backend {};
	backend.structSize         = OL_UI_EXT_BACKEND_V1_SIZE;
	backend.setWidgetEventMask = FakeSetEventMask;
	return backend;
}

ol_result AddListener(const ol_ui_ext_api* ext, ol_plugin self) {
	ol_uix_widget_listener_desc desc {};
	desc.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
	desc.eventMask  = OL_WIDGET_EV_CLICK;
	desc.callback   = [](const ol_uix_widget_event*, void*) OL_NOEXCEPT {};
	ol_widget_listener listener {};
	return ext->addWidgetListener(self, &desc, &listener);
}

const ol_ui_ext_api* UiExtTable(const OpenServices& services) {
	const void* table = nullptr;
	return services.Query(OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &table) == OL_OK ? static_cast<const ol_ui_ext_api*>(table)
	                                                                              : nullptr;
}

ol_ui_backend MakeBackend() {
	ol_ui_backend backend {};
	backend.structSize      = OL_UI_BACKEND_V1_SIZE;
	backend.createPanel     = FakeCreatePanel;
	backend.destroyPanel    = FakeDestroyPanel;
	backend.setPanelVisible = FakeSetPanelVisible;
	backend.getMode         = FakeGetMode;
	backend.createOverlay   = FakeCreateOverlay;
	backend.destroyOverlay  = FakeDestroyOverlay;
	return backend;
}

ol_result Query(const OpenServices& services, uint32_t id, uint32_t version, const void** table = nullptr) {
	const void* unused = nullptr;
	return services.Query(id, version, table != nullptr ? table : &unused);
}

const ol_ui_api* UiTable(const OpenServices& services) {
	const void* table = nullptr;
	return services.Query(OL_SERVICE_UI, OL_UI_VERSION, &table) == OL_OK ? static_cast<const ol_ui_api*>(table) : nullptr;
}

ol_result CreatePanel(const ol_ui_api* ui, ol_plugin self, const char* name, ol_panel* out = nullptr) {
	ol_panel_desc desc {};
	desc.structSize = OL_PANEL_DESC_V1_SIZE;
	desc.name       = name;
	ol_panel panel {};
	return ui->createPanel(self, &desc, out != nullptr ? out : &panel);
}

// An id the API never assigned is NOT_FOUND; UNSUPPORTED is for an assigned id the core does not serve.
void TestUnknownServiceIds() {
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	for (const uint32_t id : {0u, 2u, 99u, 204u, 303u, 513u, 600u, 1002u, 0xFFFFu, 0xFFFFFFFFu}) {
		CHECK(Query(services, id, OL_API_VERSION) == OL_ERR_NOT_FOUND);
	}
	for (const uint32_t id : {static_cast<uint32_t>(OL_SERVICE_HOOKS),
	                          static_cast<uint32_t>(OL_SERVICE_GAMEPLAY), static_cast<uint32_t>(OL_SERVICE_GAMEPLAY + 4u),
	                          static_cast<uint32_t>(OL_SERVICE_GAMEPLAY + 12u), static_cast<uint32_t>(OL_SERVICE_RESEARCH),
	                          static_cast<uint32_t>(OL_SERVICE_AUTOMAP)}) {
		CHECK(Query(services, id, OL_API_VERSION) == OL_ERR_UNSUPPORTED);
	}
	// Served ids still answer, and a version the table cannot meet is its own result.
	const void* table = nullptr;
	CHECK(Query(services, OL_SERVICE_CORE, OL_API_VERSION, &table) == OL_OK);
	CHECK(table == &session.Table());
	CHECK(Query(services, OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION) == OL_OK);
	CHECK(Query(services, OL_SERVICE_OVERLAY, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
	CHECK(Query(services, OL_SERVICE_NET, OL_NET_VERSION_1_1) == OL_OK);
	CHECK(Query(services, OL_SERVICE_NET, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
	CHECK(Query(services, OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION) == OL_OK);
	CHECK(Query(services, OL_SERVICE_DEV_SESSION, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
}

// Without a backend the UI tables are UNSUPPORTED, as presentation.h promises.
void TestUiWithoutBackend() {
	UiHost ui_host;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(Query(services, OL_SERVICE_UI, 1) == OL_ERR_UNSUPPORTED);
	CHECK(Query(services, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(UiTable(services) == nullptr);

	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_OK);
	CHECK(Query(services, OL_SERVICE_UI, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
	// UI-ext has its own backend.
	CHECK(Query(services, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION) == OL_ERR_UNSUPPORTED);

	services.BindUi(nullptr, nullptr, ui_host.Binding());
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_ERR_UNSUPPORTED);
}

// Every UI call from another thread is WRONG_THREAD and changes nothing.
void TestUiRejectsWorkerThreads() {
	UiHost ui_host;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	const ol_ui_api* ui = UiTable(services);
	CHECK(ui != nullptr);
	if (ui == nullptr) return;
	const ol_plugin self {7};

	ol_panel panel {};
	CHECK(CreatePanel(ui, self, "t.panel", &panel) == OL_OK);
	ol_widget widget {};
	int32_t visible = 0;
	int32_t width = 0;
	int32_t height = 0;
	uint64_t modes = 0;
	ol_widget_state state {};
	state.structSize = sizeof(state);
	char text[8] {};
	size_t length = 0;

	std::map<std::string, ol_result> off;
	std::thread([&] {
		ol_panel other {};
		off["findPanel"]         = ui->findPanel(self, "t.panel", &other);
		off["createPanel"]       = CreatePanel(ui, self, "t.other");
		off["destroyPanel"]      = ui->destroyPanel(self, panel);
		off["setPanelVisible"]   = ui->setPanelVisible(self, panel, 0);
		off["getPanelVisible"]   = ui->getPanelVisible(self, panel, &visible);
		off["findWidget"]        = ui->findWidget(self, panel, "a", &widget);
		off["getWidgetState"]    = ui->getWidgetState(self, widget, &state);
		off["setWidgetVisible"]  = ui->setWidgetVisible(self, widget, 1);
		off["setWidgetEnabled"]  = ui->setWidgetEnabled(self, widget, 1);
		off["setWidgetRect"]     = ui->setWidgetRect(self, widget, ol_rect {});
		off["setWidgetTextColor"] = ui->setWidgetTextColor(self, widget, 0);
		off["getWidgetText"]     = ui->getWidgetText(self, widget, text, sizeof(text), &length);
		off["setWidgetText"]     = ui->setWidgetText(self, widget, "x");
		off["setWidgetImage"]    = ui->setWidgetImage(self, widget, "i", 0);
		off["hitTest"]           = ui->hitTest(self, 0, 0, &widget);
		off["getUiModes"]        = ui->getUiModes(self, &modes);
		off["getViewport"]       = ui->getViewport(self, &width, &height);
	}).join();
	CHECK(off.size() == 17);
	for (const auto& [name, result] : off) {
		if (result != OL_ERR_WRONG_THREAD) std::fprintf(stderr, "  %s answered %d\n", name.c_str(), static_cast<int>(result));
		CHECK(result == OL_ERR_WRONG_THREAD);
	}
	// Nothing changed: the panel is still there and no second one was made.
	ol_panel found {};
	CHECK(ui->findPanel(self, "t.panel", &found) == OL_OK && found.value == panel.value);
	CHECK(ui->findPanel(self, "t.other", &found) == OL_ERR_NOT_FOUND);
	CHECK(ui->getPanelVisible(self, panel, &visible) == OL_OK && visible == 1);
}

// What a plugin left registered goes with it: the next plugin may take its names, and the old one cannot add more.
void TestUnloadedPluginLeavesNoPanels() {
	UiHost ui_host;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	const ol_ui_api* ui = UiTable(services);
	CHECK(ui != nullptr);
	if (ui == nullptr) return;
	const ol_plugin first {11};
	const ol_plugin second {12};

	CHECK(CreatePanel(ui, first, "shared.panel") == OL_OK);
	CHECK(CreatePanel(ui, second, "shared.panel") == OL_ERR_CONFLICT);
	services.RemovePlugin(first);
	// A late registration from the swept plugin (a straggling thread) is refused, not left behind.
	CHECK(CreatePanel(ui, first, "late.panel") == OL_ERR_STALE_HANDLE);
	ol_panel found {};
	CHECK(ui->findPanel(second, "late.panel", &found) == OL_ERR_NOT_FOUND);
	// The same plugin loaded again has a new handle and meets no conflict.
	CHECK(CreatePanel(ui, second, "shared.panel") == OL_OK);
}

// The offline net getters report the bytes they wrote, not the size the caller offered.
void TestNetStructSize() {
	const ol_net_api& net = OfflineNetTable();
	const ol_plugin self {1};

	alignas(8) unsigned char join[sizeof(ol_join_status) + 64];
	std::memset(join, 0xAB, sizeof(join));
	auto* status       = reinterpret_cast<ol_join_status*>(join);
	status->structSize = static_cast<uint32_t>(sizeof(join));
	CHECK(net.getJoinStatus(self, status) == OL_OK);
	CHECK(status->structSize == sizeof(ol_join_status));
	CHECK(status->state == OL_JOIN_IDLE);
	for (size_t i = sizeof(ol_join_status); i < sizeof(join); ++i) CHECK(join[i] == 0);

	alignas(8) unsigned char lua[sizeof(ol_lua_policy) + 64];
	std::memset(lua, 0xAB, sizeof(lua));
	auto* policy       = reinterpret_cast<ol_lua_policy*>(lua);
	policy->structSize = static_cast<uint32_t>(sizeof(lua));
	CHECK(net.getLuaPolicy(self, policy) == OL_OK);
	CHECK(policy->structSize == sizeof(ol_lua_policy));
	CHECK(policy->state == OL_LUA_POLICY_NONE);
	for (size_t i = sizeof(ol_lua_policy); i < sizeof(lua); ++i) CHECK(lua[i] == 0);

	// An exact-size caller sees its own size back; one too small is refused untouched.
	ol_join_status exact {};
	exact.structSize = sizeof(exact);
	CHECK(net.getJoinStatus(self, &exact) == OL_OK && exact.structSize == sizeof(exact));
	ol_lua_policy small {};
	small.structSize = static_cast<uint32_t>(sizeof(small) - 1);
	CHECK(net.getLuaPolicy(self, &small) == OL_ERR_BAD_STRUCT_SIZE);
	CHECK(small.structSize == sizeof(small) - 1);
	CHECK(net.getJoinStatus(self, nullptr) == OL_ERR_INVALID_ARG);
}

// An unload off the UI thread leaves the backend cleanup to the UI thread.
void TestCleanupRunsOnUiThread() {
	UiHost ui_host;
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	const ol_ui_ext_backend extBackend = MakeExtBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	CHECK(services.BindUiExt(&extBackend, nullptr, ui_host.Binding()) == OL_OK);
	const ol_ui_api* ui = UiTable(services);
	const ol_ui_ext_api* ext = UiExtTable(services);
	CHECK(ui != nullptr && ext != nullptr);
	if (ui == nullptr || ext == nullptr) return;
	const ol_plugin self {21};
	CHECK(CreatePanel(ui, self, "a.panel") == OL_OK);
	CHECK(CreatePanel(ui, self, "b.panel") == OL_OK);
	CHECK(AddListener(ext, self) == OL_OK);

	std::thread([&] { services.RemovePlugin(self); }).join();
	CHECK(log.offThread == 0);
	CHECK(log.destroyed == 0);
	ui_host.Run();
	CHECK(log.offThread == 0);
	CHECK(log.destroyed == 2);
	CHECK(log.eventMask == 0);

	// On the UI thread itself nothing is deferred.
	const ol_plugin second {22};
	CHECK(CreatePanel(ui, second, "a.panel") == OL_OK);
	services.RemovePlugin(second);
	CHECK(log.destroyed == 3);
	CHECK(ui_host.tasks.empty());
	g_backend = nullptr;
}

// A backend may call back into the services from any of its functions.
void BackendReentryBody() {
	UiHost ui_host;
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	const ol_ui_api* ui = UiTable(services);
	CHECK(ui != nullptr);
	if (ui == nullptr) return;
	int reentered = 0;
	log.reenter = [&] {
		CHECK(UiTable(services) == ui);
		++reentered;
	};
	const ol_plugin self {23};
	ol_panel panel {};
	CHECK(CreatePanel(ui, self, "a.panel", &panel) == OL_OK);
	CHECK(ui->setPanelVisible(self, panel, 0) == OL_OK);
	uint64_t modes = 0;
	CHECK(ui->getUiModes(self, &modes) == OL_OK);
	CHECK(ui->destroyPanel(self, panel) == OL_OK);
	CHECK(CreatePanel(ui, self, "b.panel") == OL_OK);
	services.RemovePlugin(self);
	CHECK(reentered == 6);
	g_backend = nullptr;
}

void RunWithDeadline(void (*body)()) {
	std::packaged_task<void()> task(body);
	auto done = task.get_future();
	std::thread worker(std::move(task));
	if (done.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
		std::fprintf(stderr, "FAIL: a backend that calls back into the services deadlocked\n");
		std::fflush(stderr);
		std::_Exit(2);
	}
	worker.join();
}

void TestBackendReentry() {
	RunWithDeadline(BackendReentryBody);
}

// A panel swept while the backend is still creating it does not stay behind on either side.
void PanelSweptDuringCreateBody() {
	UiHost ui_host;
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());
	const ol_ui_api* ui = UiTable(services);
	CHECK(ui != nullptr);
	if (ui == nullptr) return;
	const ol_plugin self {24};
	bool swept = false;
	log.reenter = [&] {
		if (!swept) {
			swept = true;
			services.RemovePlugin(self);
		}
	};
	CHECK(CreatePanel(ui, self, "a.panel") == OL_ERR_STALE_HANDLE);
	CHECK(log.destroyed == 1);
	ol_panel found {};
	CHECK(ui->findPanel(self, "a.panel", &found) == OL_ERR_NOT_FOUND);
	g_backend = nullptr;
}

void TestPanelSweptDuringCreate() {
	RunWithDeadline(PanelSweptDuringCreateBody);
}

// UI-ext bound on its own still refuses worker threads, and unbinding the v1 UI does not lift that.
void TestUiExtAloneRejectsWorkerThreads() {
	UiHost ui_host;
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_ext_backend extBackend = MakeExtBackend();
	CHECK(services.BindUiExt(&extBackend, nullptr, ui_host.Binding()) == OL_OK);
	const ol_ui_ext_api* ext = UiExtTable(services);
	CHECK(ext != nullptr);
	if (ext == nullptr) return;
	const ol_plugin self {25};
	const auto fromWorker = [&] {
		ol_result result = OL_OK;
		std::thread([&] { result = AddListener(ext, self); }).join();
		return result;
	};
	CHECK(fromWorker() == OL_ERR_WRONG_THREAD);
	services.BindUi(nullptr, nullptr, openloader::core::UiThread {});
	CHECK(fromWorker() == OL_ERR_WRONG_THREAD);
	CHECK(log.offThread == 0);
	CHECK(AddListener(ext, self) == OL_OK);
	services.RemovePlugin(self);
	g_backend = nullptr;
}

// Rebinding from the replacement's UI thread leaves the old backend's cleanup on the old one.
void UiExtRebindBody() {
	UiHost old_host;
	UiHost new_host; // outlives the services, which keep its post
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_ext_backend extBackend = MakeExtBackend();
	CHECK(services.BindUiExt(&extBackend, nullptr, old_host.Binding()) == OL_OK);
	const ol_ui_ext_api* ext = UiExtTable(services);
	CHECK(ext != nullptr);
	if (ext == nullptr) return;
	CHECK(AddListener(ext, ol_plugin {26}) == OL_OK);
	CHECK(log.eventMask != 0);

	ol_ui_ext_backend replacement = MakeExtBackend();
	replacement.setWidgetEventMask = [](uint32_t, int32_t, void*) OL_NOEXCEPT -> int32_t { return OL_OK; };
	std::atomic<bool> done {false};
	ol_result rebound = OL_ERR_INTERNAL;
	ol_result onNewThread = OL_ERR_INTERNAL;
	std::thread replacing([&] {
		new_host.thread = std::this_thread::get_id();
		rebound         = services.BindUiExt(&replacement, nullptr, new_host.Binding());
		onNewThread     = AddListener(ext, ol_plugin {27});
		// Leaves nothing for the last teardown to remove.
		services.RemovePlugin(ol_plugin {26});
		services.RemovePlugin(ol_plugin {27});
		done = true;
	});
	while (!done) {
		old_host.Run();
		std::this_thread::yield();
	}
	replacing.join();
	CHECK(rebound == OL_OK && onNewThread == OL_OK);
	CHECK(log.offThread == 0);
	CHECK(log.eventMask == 0);
	CHECK(AddListener(ext, ol_plugin {28}) == OL_ERR_WRONG_THREAD);
	g_backend = nullptr;
}

void TestUiExtRebindKeepsOldThread() {
	RunWithDeadline(UiExtRebindBody);
}

// The host's options menu behind the settings slots.
struct SettingsMenu {
	struct Page {
		uint64_t    id = 0;
		bool        hasTitle = false;
		std::string title;
	};
	const ol_ui_ext_core_hooks* hooks = nullptr;
	void*                       context = nullptr;
	std::vector<Page>           added;
	std::vector<uint64_t>       removed;
	std::thread::id             thread = std::this_thread::get_id();
	int                         offThread = 0;
};

SettingsMenu* g_menu = nullptr;

ol_ui_ext_backend MakeSettingsBackend() {
	ol_ui_ext_backend backend = MakeExtBackend();
	backend.structSize        = sizeof(backend);
	backend.bindCore          = [](const ol_ui_ext_core_hooks* hooks, void* context, void*) OL_NOEXCEPT -> int32_t {
		g_menu->hooks   = hooks;
		g_menu->context = context;
		return OL_OK;
	};
	backend.addSettingsPage = [](uint64_t page, const ol_uix_settings_page_desc* desc, void*) OL_NOEXCEPT -> int32_t {
		g_menu->added.push_back({page, desc->title != nullptr, desc->title != nullptr ? desc->title : ""});
		return OL_OK;
	};
	backend.removeSettingsPage = [](uint64_t page, void*) OL_NOEXCEPT -> int32_t {
		g_menu->offThread += std::this_thread::get_id() != g_menu->thread ? 1 : 0;
		g_menu->removed.push_back(page);
		return OL_OK;
	};
	backend.setLayoutOps = [](const char*, const ol_uix_patch_op*, uint32_t, uint32_t* failed, void*) OL_NOEXCEPT -> int32_t {
		*failed = 0;
		return OL_OK;
	};
	return backend;
}

class MapConfig final : public openloader::ui_ext::UiExtConfig {
public:
	using Values = std::map<std::pair<uint64_t, std::string>, openloader::ui_ext::ConfigValue>;
	explicit MapConfig(Values& values) : values_(values) {}

	ol_result get(uint64_t plugin, const std::string& name, openloader::ui_ext::ConfigValue& out) noexcept override {
		const auto it = values_.find({plugin, name});
		if (it == values_.end()) return OL_ERR_NOT_FOUND;
		out = it->second;
		return OL_OK;
	}
	ol_result set(uint64_t plugin, const std::string& name, const openloader::ui_ext::ConfigValue& value) noexcept override {
		values_[{plugin, name}] = value;
		return OL_OK;
	}

private:
	Values& values_;
};

struct SettingsEvents {
	std::vector<ol_event_settings> applied;
	int                            layouts = 0;
};

void OL_CALL OnSettingsEvent(const ol_event* event, void* userData) OL_NOEXCEPT {
	auto* seen = static_cast<SettingsEvents*>(userData);
	if (event->eventId == OL_EVENT_LAYOUT_PATCHED) {
		++seen->layouts;
		return;
	}
	ol_event_settings copy {};
	std::memcpy(&copy, event, sizeof(copy));
	seen->applied.push_back(copy);
}

void SubscribeSettingsEvents(openloader::api::OlSession& session, ol_plugin plugin, SettingsEvents& into) {
	for (const uint32_t id : {static_cast<uint32_t>(OL_EVENT_SETTINGS_APPLIED), static_cast<uint32_t>(OL_EVENT_LAYOUT_PATCHED)}) {
		ol_subscription sub {};
		CHECK(session.Events().Subscribe(plugin, id, OL_THREAD_ANY, 0, OnSettingsEvent, &into, &sub) == OL_OK);
	}
}

ol_result RegisterValuePage(const ol_ui_ext_api* ext, ol_plugin self, const char* title, ol_settings_page& out,
                            uint32_t kind = OL_SETTING_BOOL, const char* def = "false") {
	ol_uix_setting_desc toggle {static_cast<uint32_t>(sizeof(ol_uix_setting_desc)), kind, "value", "Value",
	                            nullptr, 0, 0, 0, nullptr, nullptr, 0, 0, def};
	ol_uix_settings_page_desc desc {};
	desc.structSize   = sizeof(desc);
	desc.title        = title;
	desc.settingCount = 1;
	desc.settings     = &toggle;
	return ext->registerSettingsPage(self, &desc, &out);
}

// Settings pages read and write the injected plugin tables with their types.
void TestUiExtConfig() {
	SettingsMenu menu;
	g_menu = &menu;
	openloader::api::OlSession session;
	MapConfig::Values values;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		services.SetUiExtConfig(std::make_unique<MapConfig>(values));
		const ol_ui_ext_backend backend = MakeSettingsBackend();
		UiHost ui_host;
		CHECK(services.BindUiExt(&backend, nullptr, ui_host.Binding()) == OL_OK);
		const ol_ui_ext_api* ext = UiExtTable(services);
		CHECK(ext != nullptr && menu.hooks != nullptr);
		if (ext == nullptr || menu.hooks == nullptr) return;

		openloader::ui_ext::ConfigValue text;
		text.type = openloader::ui_ext::ConfigType::String;
		text.s    = "x";
		values[{71, "value"}] = text;
		ol_settings_page page {};
		CHECK(RegisterValuePage(ext, ol_plugin {71}, "Bad", page, OL_SETTING_FLOAT, "1.0") == OL_ERR_TYPE_MISMATCH);
		CHECK(menu.added.empty());
		values.clear();
		CHECK(RegisterValuePage(ext, ol_plugin {71}, "Good", page, OL_SETTING_FLOAT, "1.0") == OL_OK);

		openloader::chat::detail::TextSink read(256);
		CHECK(menu.hooks->settingValue(page.value, "value", read.view(), menu.context) == OL_OK);
		CHECK(read.text() == "1.0");
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "value", "3", menu.context) == OL_OK);
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, menu.context) == OL_OK);
		const auto& stored = values[{71, "value"}];
		CHECK(stored.type == openloader::ui_ext::ConfigType::Float && stored.f == 3.0);
		read.reset();
		CHECK(menu.hooks->settingValue(page.value, "value", read.view(), menu.context) == OL_OK);
		CHECK(read.text() == "3.0");
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "value", "abc", menu.context) == OL_ERR_INVALID_ARG);
		CHECK(stored.f == 3.0);
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_RESET, nullptr, nullptr, menu.context) == OL_OK);
		CHECK(stored.f == 1.0);
	}
	g_menu = nullptr;
}

// SETTINGS_APPLIED goes to the page's owner; an event with target 0 goes to everyone.
void TestUiExtSettingsAppliedIsTargeted() {
	SettingsMenu menu;
	g_menu = &menu;
	openloader::api::OlSession session;
	MapConfig::Values values;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		services.SetUiExtConfig(std::make_unique<MapConfig>(values));
		const ol_ui_ext_backend backend = MakeSettingsBackend();
		UiHost ui_host;
		CHECK(services.BindUiExt(&backend, nullptr, ui_host.Binding()) == OL_OK);
		const ol_ui_ext_api* ext = UiExtTable(services);
		CHECK(ext != nullptr && menu.hooks != nullptr);
		if (ext == nullptr || menu.hooks == nullptr) return;

		SettingsEvents owner;
		SettingsEvents sibling;
		SubscribeSettingsEvents(session, ol_plugin {71}, owner);
		SubscribeSettingsEvents(session, ol_plugin {72}, sibling);
		ol_settings_page page {};
		CHECK(RegisterValuePage(ext, ol_plugin {71}, "Owner", page) == OL_OK);
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, "value", "true", menu.context) == OL_OK);
		CHECK(owner.applied.empty());
		CHECK(menu.hooks->settingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr, menu.context) == OL_OK);
		CHECK(sibling.applied.empty());
		CHECK(owner.applied.size() == 1);
		if (owner.applied.size() == 1) {
			CHECK(owner.applied[0].page.value == page.value && owner.applied[0].action == OL_SETTINGS_APPLY);
			CHECK(owner.applied[0].changed == 1);
			CHECK(owner.applied[0].header.source.value == 0 && owner.applied[0].header.sequence != 0);
		}

		ol_uix_patch_op op {};
		op.structSize = sizeof(op);
		op.kind       = OL_PATCH_OP_HIDE;
		op.path       = "Root/Gold";
		ol_uix_layout_patch_desc patch {};
		patch.structSize = sizeof(patch);
		patch.layout     = "Inventory";
		patch.opCount    = 1;
		patch.ops        = &op;
		ol_layout_patch handle {};
		CHECK(ext->registerLayoutPatch(ol_plugin {71}, &patch, &handle) == OL_OK);
		CHECK(owner.layouts == 1 && sibling.layouts == 1);
		CHECK(owner.applied.size() == 1 && sibling.applied.empty());
	}
	g_menu = nullptr;
}

// A page without a title is named after its plugin.
void TestUiExtPageTitleFallback() {
	SettingsMenu menu;
	g_menu = &menu;
	openloader::api::OlSession session;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		const ol_ui_ext_backend backend = MakeSettingsBackend();
		UiHost ui_host;
		CHECK(services.BindUiExt(&backend, nullptr, ui_host.Binding()) == OL_OK);
		const ol_ui_ext_api* ext = UiExtTable(services);
		CHECK(ext != nullptr);
		if (ext == nullptr) return;
		ol_settings_page page {};
		CHECK(RegisterValuePage(ext, ol_plugin {71}, nullptr, page) == OL_OK);
		services.SetUiExtOwnerNameResolver([](uint64_t owner) { return "Plugin " + std::to_string(owner); });
		CHECK(RegisterValuePage(ext, ol_plugin {71}, nullptr, page) == OL_OK);
		CHECK(RegisterValuePage(ext, ol_plugin {72}, "Titled", page) == OL_OK);
		CHECK(menu.added.size() == 3);
		if (menu.added.size() == 3) {
			CHECK(!menu.added[0].hasTitle);
			CHECK(menu.added[1].hasTitle && menu.added[1].title == "Plugin 71");
			CHECK(menu.added[2].title == "Titled");
		}
	}
	g_menu = nullptr;
}

// Closing a plugin takes its pages, and only its pages, out of the host on the UI thread.
void TestUiExtCloseRemovesPages() {
	for (const bool offThread : {false, true}) {
		SettingsMenu menu;
		g_menu = &menu;
		openloader::api::OlSession session;
		MapConfig::Values values;
		{
			OpenServices services(session.Table(), session.Phase());
			services.Connect(session);
			services.SetUiExtConfig(std::make_unique<MapConfig>(values));
			const ol_ui_ext_backend backend = MakeSettingsBackend();
			UiHost ui_host;
			CHECK(services.BindUiExt(&backend, nullptr, ui_host.Binding()) == OL_OK);
			const ol_ui_ext_api* ext = UiExtTable(services);
			CHECK(ext != nullptr && menu.hooks != nullptr);
			if (ext == nullptr || menu.hooks == nullptr) return;
			ol_settings_page first {};
			ol_settings_page other {};
			ol_settings_page second {};
			CHECK(RegisterValuePage(ext, ol_plugin {71}, "First", first) == OL_OK);
			CHECK(RegisterValuePage(ext, ol_plugin {72}, "Other", other) == OL_OK);
			CHECK(RegisterValuePage(ext, ol_plugin {71}, "Second", second) == OL_OK);

			if (offThread) {
				std::thread([&] { session.DetachPlugin(ol_plugin {71}); }).join();
				CHECK(menu.removed.empty());
				ui_host.Run();
			} else {
				session.DetachPlugin(ol_plugin {71});
			}
			CHECK((menu.removed == std::vector<uint64_t> {second.value, first.value}));
			CHECK(menu.offThread == 0);
			services.RemovePlugin(ol_plugin {71});
			ui_host.Run();
			CHECK(menu.removed.size() == 2);

			openloader::chat::detail::TextSink read(256);
			CHECK(menu.hooks->settingValue(first.value, "value", read.view(), menu.context) == OL_ERR_STALE_HANDLE);
			CHECK(menu.hooks->settingsAction(second.value, OL_SETTINGS_APPLY, "value", "true", menu.context)
			      == OL_ERR_STALE_HANDLE);
			CHECK(menu.hooks->settingsAction(other.value, OL_SETTINGS_APPLY, "value", "true", menu.context) == OL_OK);
			CHECK(menu.hooks->settingsAction(other.value, OL_SETTINGS_APPLY, nullptr, nullptr, menu.context) == OL_OK);
			CHECK(values.size() == 1);
			ol_settings_page again {};
			CHECK(RegisterValuePage(ext, ol_plugin {71}, "Again", again) == OL_ERR_STALE_HANDLE);
		}
		g_menu = nullptr;
	}
}

} // namespace

struct FaultedUi {
	openloader::api::OlSession* session = nullptr;
	const ol_ui_ext_api* ext = nullptr;
	const ol_ui_ext_core_hooks* hooks = nullptr;
	void* context = nullptr;
	ol_plugin plugin {61};
	int calls = 0;
	size_t pendingInside = 0;
	size_t leasesInside = 0;
	ol_result addedInside = OL_OK;
};

FaultedUi g_faultedUi;

// The plugin is stopped (a fault on another thread) while this listener of it runs.
void OL_CALL ListenerStoppedWhileRunning(const ol_uix_widget_event*, void*) OL_NOEXCEPT {
	++g_faultedUi.calls;
	g_faultedUi.session->DetachPlugin(g_faultedUi.plugin);
	g_faultedUi.session->SweepDetached();
	g_faultedUi.pendingInside = g_faultedUi.session->DetachedCount();
	g_faultedUi.leasesInside  = g_faultedUi.session->Leases().Held().size();
	g_faultedUi.addedInside   = AddListener(g_faultedUi.ext, g_faultedUi.plugin);
}

void TestUiExtStoppedPluginIsDrained() {
	g_faultedUi = FaultedUi {};
	BackendLog log;
	g_backend = &log;
	openloader::api::OlSession session;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		ol_ui_ext_backend backend = MakeExtBackend();
		backend.bindCore = [](const ol_ui_ext_core_hooks* hooks, void* context, void*) OL_NOEXCEPT -> int32_t {
			g_faultedUi.hooks   = hooks;
			g_faultedUi.context = context;
			return OL_OK;
		};
		backend.structSize = sizeof(backend);
		CHECK(services.BindUiExt(&backend, nullptr, UiHost {}.Binding()) == OL_OK);
		g_faultedUi.session = &session;
		g_faultedUi.ext     = UiExtTable(services);
		CHECK(g_faultedUi.ext != nullptr && g_faultedUi.hooks != nullptr);
		if (g_faultedUi.ext == nullptr || g_faultedUi.hooks == nullptr) return;

		// What the listener may be calling: a service the plugin holds a lease on.
		static const int kTable = 0;
		ol_service service {};
		ol_lease lease {};
		const void* out = nullptr;
		CHECK(session.Leases().Publish(ol_plugin {62}, "provider.svc", 1, &kTable, &service) == OL_OK);
		CHECK(session.Leases().Acquire(g_faultedUi.plugin, "provider.svc", 1, &lease, &out) == OL_OK);
		ol_uix_widget_listener_desc desc {};
		desc.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
		desc.eventMask  = OL_WIDGET_EV_CLICK;
		desc.callback   = ListenerStoppedWhileRunning;
		ol_widget_listener listener {};
		CHECK(g_faultedUi.ext->addWidgetListener(g_faultedUi.plugin, &desc, &listener) == OL_OK);

		ol_ui_ext_be_widget_event event {};
		event.structSize = sizeof(event);
		event.kind       = OL_WIDGET_EV_CLICK;
		g_faultedUi.hooks->widgetEvent(&event, g_faultedUi.context);
		CHECK(g_faultedUi.calls == 1);
		CHECK(g_faultedUi.pendingInside == 1 && g_faultedUi.leasesInside == 1);
		CHECK(g_faultedUi.addedInside == OL_ERR_STALE_HANDLE);
		// The listener's return finished the plugin; it is not called again.
		CHECK(session.DetachedCount() == 0 && session.Leases().Held().empty());
		g_faultedUi.hooks->widgetEvent(&event, g_faultedUi.context);
		CHECK(g_faultedUi.calls == 1);
		services.RemovePlugin(g_faultedUi.plugin);
	}
	g_backend = nullptr;
}

void TestOverlayAndCapabilities() {
	UiHost ui_host;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	CHECK(services.Capabilities() == OL_CAP_OVERLAY);
	CHECK((services.Capabilities() & (OL_CAP_UI | OL_CAP_UI_EXT | OL_CAP_DIRECT_JOIN | OL_CAP_HOOKS)) == 0);

	const void* table = nullptr;
	CHECK(services.Query(OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION, &table) == OL_OK);
	const auto* overlay = static_cast<const ol_overlay_api*>(table);
	CHECK(overlay != nullptr);
	if (overlay == nullptr) return;

	struct DrawLog {
		int calls = 0;
		bool apiNonNull = false;
		uint64_t lastFrame = 0;
	} drawLog;
	ol_overlay_desc desc {};
	desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
	desc.layer = OL_LAYER_HUD;
	desc.name = "test.hud";
	desc.draw = [](const ol_draw_context* dc, void* ud) OL_NOEXCEPT {
		auto* log = static_cast<DrawLog*>(ud);
		++log->calls;
		log->apiNonNull = dc != nullptr && dc->api != nullptr && dc->api->fillRect != nullptr && dc->api->drawText != nullptr;
		if (dc != nullptr) {
			log->lastFrame = dc->frameIndex;
			if (dc->api != nullptr && dc->api->fillRect != nullptr) {
				dc->api->fillRect(dc, ol_rect {0, 0, 10, 10}, OL_COLOR_ARGB(255, 255, 255, 255));
			}
		}
	};
	desc.userData = &drawLog;
	const ol_plugin self {41};
	ol_overlay handle {};
	CHECK(overlay->addOverlay(self, &desc, &handle) == OL_OK);
	services.RunOverlayFrame(7, 1920, 1080);
	CHECK(drawLog.calls == 1 && drawLog.apiNonNull && drawLog.lastFrame == 7);

	services.RemovePlugin(self);
	services.RunOverlayFrame(8, 1920, 1080);
	CHECK(drawLog.calls == 1);

	const ol_ui_backend uiBackend = MakeBackend();
	services.BindUi(&uiBackend, nullptr, ui_host.Binding());
	CHECK(services.Capabilities() == (OL_CAP_OVERLAY | OL_CAP_UI | OL_CAP_UI_THREAD));

	const ol_ui_ext_backend extBackend = MakeExtBackend();
	CHECK(services.BindUiExt(&extBackend, nullptr, ui_host.Binding()) == OL_OK);
	CHECK(services.Capabilities() == (OL_CAP_OVERLAY | OL_CAP_UI | OL_CAP_UI_EXT | OL_CAP_UI_THREAD));

	services.BindUi(nullptr, nullptr, ui_host.Binding());
	CHECK(services.Capabilities() == (OL_CAP_OVERLAY | OL_CAP_UI_EXT | OL_CAP_UI_THREAD));
	CHECK(services.BindUiExt(nullptr, nullptr, ui_host.Binding()) == OL_OK);
	CHECK(services.Capabilities() == OL_CAP_OVERLAY);
}

void TestOverlayQuiesceAndUiThreadDestroy() {
	UiHost ui_host;
	BackendLog log;
	g_backend = &log;

	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	services.Connect(session);
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, ui_host.Binding());

	const void* table = nullptr;
	CHECK(services.Query(OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION, &table) == OL_OK);
	const auto* overlay = static_cast<const ol_overlay_api*>(table);
	CHECK(overlay != nullptr);
	if (overlay == nullptr) {
		g_backend = nullptr;
		return;
	}

	struct Gate {
		std::promise<void> entered;
		std::promise<void> release;
		std::shared_future<void> waitRelease;
		std::atomic<int> calls {0};
		Gate() : waitRelease(release.get_future().share()) {}
	} gate;

	ol_overlay_desc desc {};
	desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
	desc.layer      = OL_LAYER_HUD;
	desc.name       = "quiesce.hud";
	desc.draw       = [](const ol_draw_context*, void* ud) OL_NOEXCEPT {
		auto* g = static_cast<Gate*>(ud);
		++g->calls;
		g->entered.set_value();
		g->waitRelease.wait();
	};
	desc.userData = &gate;

	const ol_plugin self {55};
	ol_overlay handle {};
	CHECK(overlay->addOverlay(self, &desc, &handle) == OL_OK);

	auto enteredFuture = gate.entered.get_future();
	std::thread worker([&] {
		enteredFuture.wait();
		CHECK(!session.onPluginIdle(self));
		session.DetachPlugin(self);
		CHECK(session.DetachedCount() == 1);
		CHECK(log.destroyed == 0);
		CHECK(log.offThread == 0);
		ol_overlay late {};
		CHECK(overlay->addOverlay(self, &desc, &late) == OL_ERR_STALE_HANDLE);
		gate.release.set_value();
	});

	services.RunOverlayFrame(1, 1280, 720);
	worker.join();

	CHECK(gate.calls == 1);
	CHECK(session.onPluginIdle(self));
	CHECK(session.DetachedCount() == 0);
	CHECK(log.destroyed == 0);
	ui_host.Run();
	CHECK(log.destroyed == 1);
	CHECK(log.offThread == 0);

	services.RunOverlayFrame(2, 1280, 720);
	CHECK(gate.calls == 1);
	g_backend = nullptr;
}

void TestOverlayFaultIsolation() {
	UiHost ui_host;
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	services.Connect(session);

	const void* table = nullptr;
	CHECK(services.Query(OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION, &table) == OL_OK);
	const auto* overlay = static_cast<const ol_overlay_api*>(table);
	CHECK(overlay != nullptr);
	if (overlay == nullptr) return;

	struct State {
		bool shouldFault = false;
		int calls = 0;
	};
	State bad {true, 0};
	State good {false, 0};
	std::vector<uint64_t> faultedOwners;

	services.SetOverlayCallbackGuard(
	    [](ol_draw_fn cb, const ol_draw_context* dc, void* ud, openloader::api::FaultCapture* fault) noexcept {
		    auto* st = static_cast<State*>(ud);
		    cb(dc, ud);
		    if (st->shouldFault) {
			    fault->code = 0xC0000005u;
			    return false;
		    }
		    return true;
	    },
	    [&](ol_plugin owner, const openloader::api::FaultCapture& fault) {
		    CHECK(fault.code == 0xC0000005u);
		    faultedOwners.push_back(owner.value);
		    session.ClosePlugin(owner);
	    });

	auto draw = [](const ol_draw_context*, void* ud) OL_NOEXCEPT { ++static_cast<State*>(ud)->calls; };
	ol_overlay_desc desc {};
	desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
	desc.layer      = OL_LAYER_HUD;
	desc.name       = "bad";
	desc.draw       = draw;
	desc.userData   = &bad;
	ol_overlay hBad {};
	CHECK(overlay->addOverlay(ol_plugin {10}, &desc, &hBad) == OL_OK);

	desc.name     = "good";
	desc.userData = &good;
	ol_overlay hGood {};
	CHECK(overlay->addOverlay(ol_plugin {11}, &desc, &hGood) == OL_OK);

	services.RunOverlayFrame(1, 800, 600);
	CHECK(bad.calls == 1);
	CHECK(good.calls == 1);
	CHECK(faultedOwners.size() == 1 && faultedOwners[0] == 10);

	services.RunOverlayFrame(2, 800, 600);
	CHECK(bad.calls == 1);
	CHECK(good.calls == 2);
}

// A host render backend that records the effective aspect it was handed.
struct AspectHost {
	int calls = 0;
	bool hasAspect = false;
	ol_aspect_override last {};
	const ol_render_audio_core_hooks* hooks = nullptr;
	void* coreContext = nullptr;
	void* bindUserData = nullptr;
	void* aspectUserData = nullptr;
};

AspectHost* g_aspect = nullptr;

int32_t OL_CALL FakeSetAspect(const ol_aspect_override* aspect, void* userData) OL_NOEXCEPT {
	if (g_aspect == nullptr) return OL_OK;
	++g_aspect->calls;
	g_aspect->aspectUserData = userData;
	g_aspect->hasAspect = aspect != nullptr;
	g_aspect->last      = aspect != nullptr ? *aspect : ol_aspect_override {};
	return OL_OK;
}

int32_t OL_CALL FakeBindRenderCore(const ol_render_audio_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT {
	if (g_aspect != nullptr) {
		g_aspect->hooks        = hooks;
		g_aspect->coreContext  = coreContext;
		g_aspect->bindUserData = userData;
	}
	return OL_OK;
}

int32_t OL_CALL FakeLookupSound(const char*, uint32_t* outSoundId, void*) OL_NOEXCEPT {
	*outSoundId = 1;
	return OL_OK;
}

ol_render_audio_backend MakeAspectBackend() {
	ol_render_audio_backend backend {};
	backend.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE;
	backend.bindCore   = FakeBindRenderCore;
	backend.setAspect  = FakeSetAspect;
	return backend;
}

ol_aspect_override Aspect(uint32_t numerator, uint32_t denominator, int32_t priority = 0, uint32_t flags = 0) {
	ol_aspect_override aspect {};
	aspect.structSize  = OL_ASPECT_OVERRIDE_V1_SIZE;
	aspect.priority    = priority;
	aspect.numerator   = numerator;
	aspect.denominator = denominator;
	aspect.flags       = flags;
	return aspect;
}

bool HostHolds(const AspectHost& host, uint32_t numerator, uint32_t denominator, uint32_t flags = 0) {
	return host.hasAspect && host.last.numerator == numerator && host.last.denominator == denominator && host.last.flags == flags;
}

const ol_render_api* RenderTable(const OpenServices& services) {
	const void* table = nullptr;
	return services.Query(OL_SERVICE_RENDER, OL_RENDER_VERSION, &table) == OL_OK ? static_cast<const ol_render_api*>(table)
	                                                                            : nullptr;
}

// Neither table is served, nor its capability set, until a backend fills one of its slots.
void TestRenderAudioCapabilities() {
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(Query(services, OL_SERVICE_AUDIO, OL_AUDIO_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK((services.Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == 0);

	const ol_render_audio_backend aspectOnly = MakeAspectBackend();
	CHECK(services.BindRenderAudio(&aspectOnly, nullptr) == OL_OK);
	const void* table = nullptr;
	CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION, &table) == OL_OK);
	CHECK(table != nullptr && static_cast<const ol_render_api*>(table)->pushAspect != nullptr);
	CHECK(Query(services, OL_SERVICE_RENDER, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
	CHECK(Query(services, OL_SERVICE_AUDIO, OL_AUDIO_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK((services.Capabilities() & OL_CAP_RENDER) != 0);
	CHECK((services.Capabilities() & OL_CAP_AUDIO) == 0);

	ol_render_audio_backend audioOnly {};
	audioOnly.structSize  = OL_RENDER_AUDIO_BACKEND_V1_SIZE;
	audioOnly.lookupSound = FakeLookupSound;
	CHECK(services.BindRenderAudio(&audioOnly, nullptr) == OL_OK);
	CHECK(Query(services, OL_SERVICE_AUDIO, OL_AUDIO_VERSION, &table) == OL_OK);
	CHECK(table != nullptr && static_cast<const ol_audio_api*>(table)->lookupSound != nullptr);
	CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK((services.Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == OL_CAP_AUDIO);

	ol_render_audio_backend both = MakeAspectBackend();
	both.lookupSound = FakeLookupSound;
	CHECK(services.BindRenderAudio(&both, nullptr) == OL_OK);
	CHECK((services.Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == (OL_CAP_RENDER | OL_CAP_AUDIO));

	// A backend the service refuses serves nothing new; null unbinds.
	ol_render_audio_backend shortTable = MakeAspectBackend();
	shortTable.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE - 8u;
	services.UnbindRenderAudio();
	CHECK(services.BindRenderAudio(&shortTable, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
	CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(services.BindRenderAudio(&both, nullptr) == OL_OK);
	CHECK(services.BindRenderAudio(nullptr, nullptr) == OL_OK);
	CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK((services.Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == 0);
}

// [RC-03] Plugin aspect overrides stack over the user's base aspect, which stays below them all.
void TestRenderAspectStacking() {
	AspectHost host;
	g_aspect = &host;
	openloader::api::OlSession session;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		const ol_aspect_override user = Aspect(21, 9, 0, OL_ASPECT_PILLARBOX);
		CHECK(services.SetUserAspect(&user) == OL_OK);
		CHECK(host.calls == 0); // nothing to hand over before a backend is bound
		const ol_render_audio_backend backend = MakeAspectBackend();
		int hostContext = 0;
		CHECK(services.BindRenderAudio(&backend, &hostContext) == OL_OK);
		CHECK(HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));
		// The host's userData reaches every backend slot unchanged.
		CHECK(host.bindUserData == &hostContext && host.aspectUserData == &hostContext);
		const ol_render_api* render = RenderTable(services);
		CHECK(render != nullptr);
		if (render == nullptr) return;

		const ol_plugin low {71};
		const ol_plugin high {72};
		ol_render_override lowRecord {};
		ol_render_override highRecord {};
		const ol_aspect_override lowAspect = Aspect(16, 9, 1);
		CHECK(render->pushAspect(low, &lowAspect, &lowRecord) == OL_OK);
		CHECK(HostHolds(host, 16, 9));
		const ol_aspect_override highAspect = Aspect(32, 9, 5, OL_ASPECT_PILLARBOX);
		CHECK(render->pushAspect(high, &highAspect, &highRecord) == OL_OK);
		CHECK(HostHolds(host, 32, 9, OL_ASPECT_PILLARBOX));
		// A lower priority pushed later does not win.
		const ol_aspect_override lowUpdate = Aspect(4, 3, 1);
		CHECK(render->updateAspect(low, lowRecord, &lowUpdate) == OL_OK);
		CHECK(HostHolds(host, 32, 9, OL_ASPECT_PILLARBOX));
		// Out-of-range and half-stock values are refused and change nothing.
		ol_render_override refused {};
		for (const ol_aspect_override bad : {Aspect(9, 1), Aspect(1, 5), Aspect(16, 0), Aspect(16, 9, 0, 0x2u)}) {
			CHECK(render->pushAspect(high, &bad, &refused) == OL_ERR_INVALID_ARG);
			CHECK(render->updateAspect(high, highRecord, &bad) == OL_ERR_INVALID_ARG);
			CHECK(services.SetUserAspect(&bad) == OL_ERR_INVALID_ARG);
		}
		CHECK(HostHolds(host, 32, 9, OL_ASPECT_PILLARBOX));
		// Another plugin's record is not this plugin's to change.
		CHECK(render->removeOverride(low, highRecord) == OL_ERR_DENIED);

		CHECK(render->removeOverride(high, highRecord) == OL_OK);
		CHECK(HostHolds(host, 4, 3));
		CHECK(render->removeOverride(high, highRecord) == OL_ERR_STALE_HANDLE);
		// Unloading the last plugin falls back to the user's base aspect.
		services.RemovePlugin(low);
		CHECK(HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));
		// A removed plugin's retained table records nothing new.
		int calls = host.calls;
		CHECK(render->pushAspect(low, &lowAspect, &refused) == OL_ERR_STALE_HANDLE);
		CHECK(OL_HANDLE_IS_NULL(refused) && host.calls == calls && HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));

		// A plugin stopped by the session (onClosePlugin) drops its overrides too.
		const ol_plugin faulted {73};
		ol_render_override faultedRecord {};
		const ol_aspect_override faultedAspect = Aspect(8, 1);
		CHECK(render->pushAspect(faulted, &faultedAspect, &faultedRecord) == OL_OK);
		CHECK(HostHolds(host, 8, 1));
		session.ClosePlugin(faulted);
		CHECK(HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));
		calls = host.calls;
		CHECK(render->pushAspect(faulted, &faultedAspect, &refused) == OL_ERR_STALE_HANDLE);
		CHECK(render->updateAspect(faulted, faultedRecord, &faultedAspect) == OL_ERR_STALE_HANDLE);
		CHECK(OL_HANDLE_IS_NULL(refused) && host.calls == calls && HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));
		CHECK(host.aspectUserData == &hostContext);

		// Clearing the user aspect hands the host back stock.
		CHECK(services.SetUserAspect(nullptr) == OL_OK);
		CHECK(!host.hasAspect);
		CHECK(services.SetUserAspect(&user) == OL_OK);
		CHECK(HostHolds(host, 21, 9, OL_ASPECT_PILLARBOX));

		const ol_aspect_override left = Aspect(16, 10, 2);
		CHECK(render->pushAspect(ol_plugin {74}, &left, &faultedRecord) == OL_OK);
		services.RemovePlugin(ol_plugin {74});
		services.UnbindRenderAudio();
		CHECK(!host.hasAspect);
		calls = host.calls;
		CHECK(Query(services, OL_SERVICE_RENDER, OL_RENDER_VERSION) == OL_ERR_UNSUPPORTED);
		// The table a plugin kept answers UNSUPPORTED once the backend is gone, and touches no host.
		CHECK(render->pushAspect(ol_plugin {75}, &left, &faultedRecord) == OL_ERR_UNSUPPORTED);
		CHECK(host.calls == calls);
	}
	g_aspect = nullptr;
}

// Render calls are UI-thread calls once the host's UI thread is known; any thread counts before.
void TestRenderWrongThread() {
	AspectHost host;
	g_aspect = &host;
	openloader::api::OlSession session;
	{
		OpenServices services(session.Table(), session.Phase());
		const ol_render_audio_backend backend = MakeAspectBackend();
		CHECK(services.BindRenderAudio(&backend, nullptr) == OL_OK);
		const ol_render_api* render = RenderTable(services);
		CHECK(render != nullptr);
		if (render == nullptr) return;
		const ol_plugin self {81};
		const ol_aspect_override aspect = Aspect(21, 9);
		ol_render_override record {};
		ol_result worker = OL_ERR_INTERNAL;
		std::thread([&] { worker = render->pushAspect(self, &aspect, &record); }).join();
		CHECK(worker == OL_OK);
		CHECK(HostHolds(host, 21, 9));

		services.SetRenderAudioUiThread(std::this_thread::get_id());
		const ol_aspect_override other = Aspect(32, 9);
		std::thread([&] { worker = render->updateAspect(self, record, &other); }).join();
		CHECK(worker == OL_ERR_WRONG_THREAD);
		std::thread([&] { worker = render->removeOverride(self, record); }).join();
		CHECK(worker == OL_ERR_WRONG_THREAD);
		CHECK(HostHolds(host, 21, 9));
		// An empty id does not clear the recorded thread.
		services.SetRenderAudioUiThread(std::thread::id {});
		std::thread([&] { worker = render->removeOverride(self, record); }).join();
		CHECK(worker == OL_ERR_WRONG_THREAD);
		CHECK(render->updateAspect(self, record, &other) == OL_OK);
		CHECK(HostHolds(host, 32, 9));
		CHECK(render->removeOverride(self, record) == OL_OK);
		CHECK(!host.hasAspect);
	}
	g_aspect = nullptr;
}

// The host's render events reach the session's subscribers with a core sequence.
void TestRenderEventsReachSession() {
	AspectHost host;
	g_aspect = &host;
	openloader::api::OlSession session;
	{
		OpenServices services(session.Table(), session.Phase());
		services.Connect(session);
		const ol_render_audio_backend backend = MakeAspectBackend();
		CHECK(services.BindRenderAudio(&backend, nullptr) == OL_OK);
		CHECK(host.hooks != nullptr && host.hooks->renderModeChanged != nullptr);
		if (host.hooks == nullptr || host.hooks->renderModeChanged == nullptr) return;
		struct Seen {
			int count = 0;
			uint64_t sequence = 0;
			uint64_t source = 1;
		} seen;
		ol_subscription sub {};
		CHECK(session.Events().Subscribe(ol_plugin {91}, OL_EVENT_RENDER_MODE, OL_THREAD_ANY, 0,
		                                 [](const ol_event* event, void* userData) OL_NOEXCEPT {
			                                 auto* out = static_cast<Seen*>(userData);
			                                 ++out->count;
			                                 out->sequence = event->sequence;
			                                 out->source   = event->source.value;
		                                 },
		                                 &seen, &sub)
		      == OL_OK);
		host.hooks->renderModeChanged(host.coreContext);
		host.hooks->renderModeChanged(host.coreContext);
		CHECK(seen.count == 2);
		CHECK(seen.sequence != 0 && seen.source == 0);
	}
	g_aspect = nullptr;
}

void CheckDevSessionMultiInstanceIsolation() {
	openloader::api::OlSession sessionA;
	openloader::api::OlSession sessionB;
	OpenServices servicesA(sessionA.Table(), sessionA.Phase());
	OpenServices servicesB(sessionB.Table(), sessionB.Phase());
	servicesA.Connect(sessionA);
	servicesB.Connect(sessionB);

	const ol_plugin pluginA {201};
	const ol_plugin pluginB {202};
	const ol_plugin unknown {9999};
	sessionA.AddPlugin({pluginA, "multi.a", "Multi A", "1.0", 0u, 0u, 0u, 0u, OL_OK});
	sessionB.AddPlugin({pluginB, "multi.b", "Multi B", "1.0", 0u, 0u, 0u, 0u, OL_OK});

	const ol_session_policy policyAllowed {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER),
	    1u,
	    0u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_ALL_DEV,
	};
	const ol_session_policy policyDenied {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
	    0u,
	    1u,
	    {0u, 0u},
	    0u,
	};
	servicesA.SetSessionPolicy(policyAllowed);
	servicesB.SetSessionPolicy(policyDenied);

	struct InstanceState {
		bool        inGame      = false;
		bool        debug       = false;
		int         inGameCalls = 0;
		int         debugCalls  = 0;
		int         execCalls   = 0;
		std::string lastCommand;
	};
	InstanceState stateA {true, true, 0, 0, 0, {}};
	InstanceState stateB {false, true, 0, 0, 0, {}};

	const auto makeCallbacks = [](InstanceState* st) {
		OpenServices::DevSessionCallbacks cb {};
		cb.userData = st;
		cb.isInGame = [](void* ud) noexcept -> bool {
			auto* s = static_cast<InstanceState*>(ud);
			++s->inGameCalls;
			return s->inGame;
		};
		cb.isDebugModeEnabled = [](void* ud) noexcept -> bool {
			auto* s = static_cast<InstanceState*>(ud);
			++s->debugCalls;
			return s->debug;
		};
		cb.executeConsoleCommand = [](void* ud, const char* command) noexcept -> ol_result {
			auto* s = static_cast<InstanceState*>(ud);
			++s->execCalls;
			s->lastCommand = command != nullptr ? command : "";
			return OL_OK;
		};
		cb.isUiThread = [](void*) noexcept -> bool { return true; };
		return cb;
	};
	servicesA.SetDevSessionCallbacks(makeCallbacks(&stateA));
	servicesB.SetDevSessionCallbacks(makeCallbacks(&stateB));

	const void* rawA = nullptr;
	const void* rawB = nullptr;
	CHECK(servicesA.Query(OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &rawA) == OL_OK);
	CHECK(servicesB.Query(OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &rawB) == OL_OK);
	const auto* devApi  = static_cast<const ol_dev_session_api*>(rawA);
	const auto* devApiB = static_cast<const ol_dev_session_api*>(rawB);
	CHECK(devApi != nullptr && devApiB != nullptr);
	if (devApi == nullptr || devApiB == nullptr) return;

	ol_session_policy outPolicy {};
	outPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
	CHECK(devApi->getSessionPolicy(pluginA, &outPolicy) == OL_OK);
	CHECK(outPolicy.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK(outPolicy.allowDevTools == 1u && outPolicy.serverManaged == 0u);
	CHECK(outPolicy.policyFlags == OL_POLICY_ALLOW_ALL_DEV);

	uint8_t flag = 99u;
	CHECK(devApi->isInGame(pluginA, &flag) == OL_OK && flag == 1u);
	CHECK(stateA.inGameCalls == 1 && stateB.inGameCalls == 0);
	flag = 99u;
	CHECK(devApi->isDebugModeEnabled(pluginA, &flag) == OL_OK && flag == 1u);
	CHECK(stateA.debugCalls == 1 && stateB.debugCalls == 0);
	CHECK(devApi->executeConsoleCommand(pluginA, "players 8") == OL_OK);
	CHECK(stateA.execCalls == 1 && stateA.lastCommand == "players 8" && stateB.execCalls == 0);

	outPolicy            = {};
	outPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
	CHECK(devApi->getSessionPolicy(pluginB, &outPolicy) == OL_OK);
	CHECK(outPolicy.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(outPolicy.allowDevTools == 0u && outPolicy.serverManaged == 1u && outPolicy.policyFlags == 0u);

	flag = 99u;
	CHECK(devApi->isInGame(pluginB, &flag) == OL_OK && flag == 0u);
	CHECK(stateA.inGameCalls == 1 && stateB.inGameCalls == 1);
	flag = 99u;
	CHECK(devApi->isDebugModeEnabled(pluginB, &flag) == OL_OK && flag == 0u);
	CHECK(stateA.debugCalls == 1 && stateB.debugCalls == 0);
	CHECK(devApi->executeConsoleCommand(pluginB, "players 8") == OL_ERR_DENIED);
	CHECK(stateA.execCalls == 1 && stateB.execCalls == 0);

	outPolicy            = {};
	outPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
	CHECK(devApiB->getSessionPolicy(pluginA, &outPolicy) == OL_OK);
	CHECK(outPolicy.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER) && outPolicy.allowDevTools == 1u);

	outPolicy            = {};
	outPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
	CHECK(devApi->getSessionPolicy(unknown, &outPolicy) == OL_ERR_INVALID_ARG);
	CHECK(devApi->isInGame(unknown, &flag) == OL_ERR_INVALID_ARG);
	CHECK(devApi->isDebugModeEnabled(unknown, &flag) == OL_ERR_INVALID_ARG);
	CHECK(devApi->executeConsoleCommand(unknown, "players 8") == OL_ERR_INVALID_ARG);
	CHECK(stateA.inGameCalls == 1 && stateB.inGameCalls == 1);
	CHECK(stateA.debugCalls == 1 && stateB.debugCalls == 0);
	CHECK(stateA.execCalls == 1 && stateB.execCalls == 0);
}

void TestDevSessionQueryAndPolicy() {
	{
		openloader::api::OlSession session;
		OpenServices services(session.Table(), session.Phase());
		session.onQueryService = [&services](ol_plugin, uint32_t id, uint32_t minVersion, const void** out) {
			return services.Query(id, minVersion, out);
		};

		CHECK(services.Capabilities() == OL_CAP_OVERLAY);

		const ol_plugin self {101};
		const void* rawTable = nullptr;
		CHECK(session.Table().queryService(self, OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &rawTable) == OL_OK);
		const auto* dev = static_cast<const ol_dev_session_api*>(rawTable);
		CHECK(dev != nullptr);
		if (dev == nullptr) return;
		CHECK(dev->structSize == OL_DEV_SESSION_API_V1_SIZE);
		CHECK(dev->version == OL_DEV_SESSION_VERSION);
		CHECK(dev->isInGame != nullptr && dev->isDebugModeEnabled != nullptr);
		CHECK(dev->executeConsoleCommand != nullptr && dev->getSessionPolicy != nullptr);

		const void* unused = nullptr;
		CHECK(session.Table().queryService(self, OL_SERVICE_DEV_SESSION, OL_MAKE_VERSION(2, 0), &unused) == OL_ERR_UNSUPPORTED_VERSION);
		CHECK(session.Table().queryService(self, OL_SERVICE_DEV_SESSION, OL_MAKE_VERSION(1, 1), &unused) == OL_ERR_UNSUPPORTED_VERSION);
		CHECK(session.Table().queryService(self, OL_SERVICE_DEV_SESSION, OL_MAKE_VERSION(0, 1), &unused) == OL_ERR_UNSUPPORTED_VERSION);

		ol_session_policy policy {};
		policy.structSize = OL_SESSION_POLICY_V1_SIZE;
		CHECK(dev->getSessionPolicy(self, &policy) == OL_OK);
		CHECK(policy.structSize == OL_SESSION_POLICY_V1_SIZE);
		CHECK(policy.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
		CHECK(policy.allowDevTools == 1u);
		CHECK(policy.serverManaged == 0u);
		CHECK(policy.policyFlags == OL_POLICY_ALLOW_ALL_DEV);
		CHECK(policy.reserved[0] == 0u && policy.reserved[1] == 0u);

		CHECK(dev->getSessionPolicy(self, nullptr) == OL_ERR_INVALID_ARG);
		CHECK(dev->getSessionPolicy(ol_plugin {0}, &policy) == OL_ERR_INVALID_ARG);

		ol_session_policy shortZero {};
		shortZero.structSize = 0u;
		CHECK(dev->getSessionPolicy(self, &shortZero) == OL_ERR_BAD_STRUCT_SIZE);
		CHECK(shortZero.structSize == 0u);

		ol_session_policy shortByOne {};
		shortByOne.structSize = OL_SESSION_POLICY_V1_SIZE - 1u;
		CHECK(dev->getSessionPolicy(self, &shortByOne) == OL_ERR_BAD_STRUCT_SIZE);
		CHECK(shortByOne.structSize == OL_SESSION_POLICY_V1_SIZE - 1u);

		alignas(8) unsigned char grownBuf[sizeof(ol_session_policy) + 32];
		std::memset(grownBuf, 0xAB, sizeof(grownBuf));
		auto* grown       = reinterpret_cast<ol_session_policy*>(grownBuf);
		grown->structSize = static_cast<uint32_t>(sizeof(grownBuf));
		CHECK(dev->getSessionPolicy(self, grown) == OL_OK);
		CHECK(grown->structSize == OL_SESSION_POLICY_V1_SIZE);
		CHECK(grown->sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
		CHECK(grown->allowDevTools == 1u && grown->serverManaged == 0u);
		CHECK(grown->policyFlags == OL_POLICY_ALLOW_ALL_DEV);
		CHECK(grown->reserved[0] == 0u && grown->reserved[1] == 0u);
		for (size_t i = sizeof(ol_session_policy); i < sizeof(grownBuf); ++i) {
			CHECK(grownBuf[i] == 0u);
		}

		ol_session_policy serverDenied {
		    OL_SESSION_POLICY_V1_SIZE,
		    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
		    0u,
		    1u,
		    {0x55u, 0xAAu},
		    OL_POLICY_ALLOW_ALL_DEV,
		};
		services.SetSessionPolicy(serverDenied);
		ol_session_policy updated {};
		updated.structSize = OL_SESSION_POLICY_V1_SIZE;
		CHECK(dev->getSessionPolicy(self, &updated) == OL_OK);
		CHECK(updated.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
		CHECK(updated.allowDevTools == 0u && updated.serverManaged == 1u);
		CHECK(updated.policyFlags == 0u);
		CHECK(updated.reserved[0] == 0u && updated.reserved[1] == 0u);

		uint8_t inGame = 99u;
		CHECK(dev->isInGame(self, &inGame) == OL_OK && inGame == 0u);
		CHECK(dev->isInGame(self, nullptr) == OL_ERR_INVALID_ARG);
		CHECK(dev->isInGame(ol_plugin {0}, &inGame) == OL_ERR_INVALID_ARG);

		struct InGameState {
			bool value = false;
			int  calls = 0;
		} inGameState;
		OpenServices::DevSessionCallbacks cb {};
		cb.userData = &inGameState;
		cb.isInGame = [](void* ud) noexcept -> bool {
			auto* st = static_cast<InGameState*>(ud);
			++st->calls;
			return st->value;
		};
		services.SetDevSessionCallbacks(cb);
		inGame = 99u;
		CHECK(dev->isInGame(self, &inGame) == OL_OK && inGame == 0u && inGameState.calls == 1);
		inGameState.value = true;
		CHECK(dev->isInGame(self, &inGame) == OL_OK && inGame == 1u && inGameState.calls == 2);

		CHECK(services.Capabilities() == OL_CAP_OVERLAY);
	}
	CheckDevSessionMultiInstanceIsolation();
}

void TestDevSessionDebugAndConsole() {
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const void* rawTable = nullptr;
	CHECK(services.Query(OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &rawTable) == OL_OK);
	const auto* dev = static_cast<const ol_dev_session_api*>(rawTable);
	CHECK(dev != nullptr);
	if (dev == nullptr) return;

	const ol_plugin self {102};
	uint8_t debugFlag = 99u;
	CHECK(dev->isDebugModeEnabled(self, nullptr) == OL_ERR_INVALID_ARG);
	CHECK(dev->isDebugModeEnabled(ol_plugin {0}, &debugFlag) == OL_ERR_INVALID_ARG);
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 0u);

	struct DevHostState {
		bool        debugEnabled = false;
		bool        onUiThread   = true;
		int         debugCalls   = 0;
		int         execCalls    = 0;
		std::string lastCommand;
		ol_result   execResult = OL_OK;
	} state;

	OpenServices::DevSessionCallbacks cb {};
	cb.userData = &state;
	cb.isDebugModeEnabled = [](void* ud) noexcept -> bool {
		auto* st = static_cast<DevHostState*>(ud);
		++st->debugCalls;
		return st->debugEnabled;
	};
	cb.executeConsoleCommand = [](void* ud, const char* command) noexcept -> ol_result {
		auto* st = static_cast<DevHostState*>(ud);
		++st->execCalls;
		st->lastCommand = command != nullptr ? command : "";
		return st->execResult;
	};
	cb.isUiThread = [](void* ud) noexcept -> bool {
		return static_cast<DevHostState*>(ud)->onUiThread;
	};
	services.SetDevSessionCallbacks(cb);

	state.debugEnabled = false;
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 0u && state.debugCalls == 1);
	state.debugEnabled = true;
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 1u && state.debugCalls == 2);

	// Denied by allowDevTools == 0 forces debug mode to 0 unconditionally without invoking callback.
	const ol_session_policy deniedAll {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
	    0u,
	    1u,
	    {0u, 0u},
	    0u,
	};
	services.SetSessionPolicy(deniedAll);
	debugFlag = 1u;
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 0u && state.debugCalls == 2);

	// Policy is checked before argument validation and thread checks on executeConsoleCommand.
	const std::string tooLong(OL_DEV_CONSOLE_COMMAND_MAX + 1u, 'a');
	state.onUiThread = false;
	CHECK(dev->executeConsoleCommand(self, "players 8") == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, nullptr) == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, "") == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, "   \t\r\n") == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, tooLong.c_str()) == OL_ERR_DENIED);
	ol_result workerDenied = OL_OK;
	std::thread([&] { workerDenied = dev->executeConsoleCommand(self, nullptr); }).join();
	CHECK(workerDenied == OL_ERR_DENIED);
	CHECK(state.execCalls == 0);

	// Clearing OL_POLICY_ALLOW_DEBUG_MODE alone forces debug mode to 0 even when allowDevTools == 1.
	const ol_session_policy consoleOnly {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER),
	    1u,
	    0u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEV_PLUGINS,
	};
	services.SetSessionPolicy(consoleOnly);
	debugFlag = 1u;
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 0u && state.debugCalls == 2);

	// Clearing OL_POLICY_ALLOW_CONSOLE_EXEC alone denies console exec even on invalid args or off-UI thread.
	const ol_session_policy debugOnly {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER),
	    1u,
	    0u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_DEBUG_MODE | OL_POLICY_ALLOW_DEV_PLUGINS,
	};
	services.SetSessionPolicy(debugOnly);
	CHECK(dev->isDebugModeEnabled(self, &debugFlag) == OL_OK && debugFlag == 1u && state.debugCalls == 3);
	CHECK(dev->executeConsoleCommand(self, "players 8") == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, nullptr) == OL_ERR_DENIED);
	CHECK(dev->executeConsoleCommand(self, "") == OL_ERR_DENIED);
	CHECK(state.execCalls == 0);

	// Allowed policy: validate arguments, UI thread, unavailable backend, boundary length and return propagation.
	services.SetSessionPolicy(consoleOnly);
	state.onUiThread = true;
	CHECK(dev->executeConsoleCommand(ol_plugin {0}, "players 8") == OL_ERR_INVALID_ARG);
	CHECK(dev->executeConsoleCommand(self, nullptr) == OL_ERR_INVALID_ARG);
	CHECK(dev->executeConsoleCommand(self, "") == OL_ERR_INVALID_ARG);
	CHECK(dev->executeConsoleCommand(self, "   ") == OL_ERR_INVALID_ARG);
	CHECK(dev->executeConsoleCommand(self, "\t\r\n ") == OL_ERR_INVALID_ARG);
	CHECK(dev->executeConsoleCommand(self, tooLong.c_str()) == OL_ERR_INVALID_ARG);
	CHECK(state.execCalls == 0);

	state.onUiThread = false;
	CHECK(dev->executeConsoleCommand(self, "players 8") == OL_ERR_WRONG_THREAD);
	CHECK(state.execCalls == 0);

	state.onUiThread = true;
	CHECK(dev->executeConsoleCommand(self, "players 8") == OL_OK);
	CHECK(state.execCalls == 1 && state.lastCommand == "players 8");

	const std::string maxCmd(OL_DEV_CONSOLE_COMMAND_MAX, 'z');
	CHECK(dev->executeConsoleCommand(self, maxCmd.c_str()) == OL_OK);
	CHECK(state.execCalls == 2 && state.lastCommand == maxCmd);

	state.execResult = OL_ERR_NOT_FOUND;
	CHECK(dev->executeConsoleCommand(self, "  unknown_cmd  ") == OL_ERR_NOT_FOUND);
	CHECK(state.execCalls == 3 && state.lastCommand == "  unknown_cmd  ");
	state.execResult = OL_OK;

	// Fallback UI-thread check (no custom isUiThread callback) rejects worker threads.
	OpenServices::DevSessionCallbacks noUiHook = cb;
	noUiHook.isUiThread = nullptr;
	services.SetDevSessionCallbacks(noUiHook);
	services.SetRenderAudioUiThread(std::this_thread::get_id());
	ol_result offThreadResult = OL_OK;
	std::thread([&] { offThreadResult = dev->executeConsoleCommand(self, "fps"); }).join();
	CHECK(offThreadResult == OL_ERR_WRONG_THREAD && state.execCalls == 3);
	CHECK(dev->executeConsoleCommand(self, "fps") == OL_OK && state.execCalls == 4);

	// Missing executeConsoleCommand callback on UI thread returns OL_ERR_UNAVAILABLE.
	OpenServices::DevSessionCallbacks noExec {};
	noExec.userData   = &state;
	noExec.isUiThread = cb.isUiThread;
	services.SetDevSessionCallbacks(noExec);
	CHECK(dev->executeConsoleCommand(self, "fps") == OL_ERR_UNAVAILABLE);
}

void TestResolveSessionPolicyTruthTable() {
	using openloader::core::DefaultSessionPolicy;
	using openloader::core::PolicyAllowsConsoleExec;
	using openloader::core::PolicyAllowsDebugMode;
	using openloader::core::PolicyAllowsDevPlugins;
	using openloader::core::ResolveSessionPolicy;
	using openloader::core::ServerPolicyOverride;

	const ol_session_policy def = DefaultSessionPolicy();
	CHECK(def.structSize == OL_SESSION_POLICY_V1_SIZE);
	CHECK(def.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK(def.allowDevTools == 1u && def.serverManaged == 0u);
	CHECK(def.policyFlags == OL_POLICY_ALLOW_ALL_DEV);
	CHECK(def.reserved[0] == 0u && def.reserved[1] == 0u);

	// SinglePlayer default ON.
	const ol_session_policy spDefault = ResolveSessionPolicy(nullptr, nullptr, true);
	CHECK(spDefault.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK(spDefault.allowDevTools == 1u && spDefault.serverManaged == 0u);
	CHECK(spDefault.policyFlags == OL_POLICY_ALLOW_ALL_DEV);
	CHECK(PolicyAllowsConsoleExec(spDefault) && PolicyAllowsDebugMode(spDefault) && PolicyAllowsDevPlugins(spDefault));

	// Local tighten-only OFF.
	const ol_session_policy spLocalOff = ResolveSessionPolicy(nullptr, nullptr, false);
	CHECK(spLocalOff.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK(spLocalOff.allowDevTools == 0u && spLocalOff.serverManaged == 0u && spLocalOff.policyFlags == 0u);
	CHECK(!PolicyAllowsConsoleExec(spLocalOff) && !PolicyAllowsDebugMode(spLocalOff) && !PolicyAllowsDevPlugins(spLocalOff));

	// ServerManaged OFF cannot be weakened by local true.
	const ol_session_policy attachServerOff {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
	    0u,
	    1u,
	    {0u, 0u},
	    0u,
	};
	const ol_session_policy serverOff = ResolveSessionPolicy(&attachServerOff, nullptr, true);
	CHECK(serverOff.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(serverOff.serverManaged == 1u && serverOff.allowDevTools == 0u && serverOff.policyFlags == 0u);

	// ServerManaged ON allows unless local false.
	const ol_session_policy attachServerOn {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
	    1u,
	    1u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_ALL_DEV,
	};
	const ol_session_policy serverOnLocalOn = ResolveSessionPolicy(&attachServerOn, nullptr, true);
	CHECK(serverOnLocalOn.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(serverOnLocalOn.serverManaged == 1u && serverOnLocalOn.allowDevTools == 1u);
	CHECK(serverOnLocalOn.policyFlags == OL_POLICY_ALLOW_ALL_DEV);

	const ol_session_policy serverOnLocalOff = ResolveSessionPolicy(&attachServerOn, nullptr, false);
	CHECK(serverOnLocalOff.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(serverOnLocalOff.serverManaged == 1u && serverOnLocalOff.allowDevTools == 0u && serverOnLocalOff.policyFlags == 0u);

	// d2rgs join tightens local session OFF when server bit clear and reverts on leave.
	const ol_session_policy localLan {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST),
	    1u,
	    0u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_ALL_DEV,
	};
	const ServerPolicyOverride joinedDenied {true, false};
	const ServerPolicyOverride joinedAllowed {true, true};
	const ServerPolicyOverride left {false, false};

	const ol_session_policy spJoinedDenied = ResolveSessionPolicy(nullptr, &joinedDenied, true);
	CHECK(spJoinedDenied.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(spJoinedDenied.serverManaged == 1u && spJoinedDenied.allowDevTools == 0u && spJoinedDenied.policyFlags == 0u);

	const ol_session_policy spLeft = ResolveSessionPolicy(nullptr, &left, true);
	CHECK(spLeft.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK(spLeft.serverManaged == 0u && spLeft.allowDevTools == 1u && spLeft.policyFlags == OL_POLICY_ALLOW_ALL_DEV);

	const ol_session_policy lanJoinedDenied = ResolveSessionPolicy(&localLan, &joinedDenied, true);
	CHECK(lanJoinedDenied.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(lanJoinedDenied.serverManaged == 1u && lanJoinedDenied.allowDevTools == 0u && lanJoinedDenied.policyFlags == 0u);

	const ol_session_policy lanJoinedAllowed = ResolveSessionPolicy(&localLan, &joinedAllowed, true);
	CHECK(lanJoinedAllowed.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(lanJoinedAllowed.serverManaged == 1u && lanJoinedAllowed.allowDevTools == 1u);
	CHECK(lanJoinedAllowed.policyFlags == OL_POLICY_ALLOW_ALL_DEV);

	const ol_session_policy lanJoinedAllowedLocalOff = ResolveSessionPolicy(&localLan, &joinedAllowed, false);
	CHECK(lanJoinedAllowedLocalOff.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(lanJoinedAllowedLocalOff.serverManaged == 1u && lanJoinedAllowedLocalOff.allowDevTools == 0u);
	CHECK(lanJoinedAllowedLocalOff.policyFlags == 0u);

	const ol_session_policy lanReverted = ResolveSessionPolicy(&localLan, &left, true);
	CHECK(lanReverted.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST));
	CHECK(lanReverted.serverManaged == 0u && lanReverted.allowDevTools == 1u);
	CHECK(lanReverted.policyFlags == OL_POLICY_ALLOW_ALL_DEV);

	// Contradictory attach policy fails closed even with localAllowDevTools == true.
	const ol_session_policy mismatch {
	    OL_SESSION_POLICY_V1_SIZE,
	    static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED),
	    1u,
	    0u,
	    {0u, 0u},
	    OL_POLICY_ALLOW_ALL_DEV,
	};
	const ol_session_policy failedClosed = ResolveSessionPolicy(&mismatch, nullptr, true);
	CHECK(failedClosed.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK(failedClosed.serverManaged == 1u && failedClosed.allowDevTools == 0u && failedClosed.policyFlags == 0u);
}

int main(int argc, char** argv) {
	const std::vector<std::pair<const char*, void (*)()>> cases {
	    {"unknown_service_ids", TestUnknownServiceIds},
	    {"ui_without_backend", TestUiWithoutBackend},
	    {"ui_rejects_worker_threads", TestUiRejectsWorkerThreads},
	    {"unloaded_plugin_leaves_no_panels", TestUnloadedPluginLeavesNoPanels},
	    {"net_struct_size", TestNetStructSize},
	    {"cleanup_runs_on_ui_thread", TestCleanupRunsOnUiThread},
	    {"backend_reentry", TestBackendReentry},
	    {"panel_swept_during_create", TestPanelSweptDuringCreate},
	    {"ui_ext_alone_rejects_worker_threads", TestUiExtAloneRejectsWorkerThreads},
	    {"ui_ext_rebind_keeps_old_thread", TestUiExtRebindKeepsOldThread},
	    {"ui_ext_stopped_plugin_is_drained", TestUiExtStoppedPluginIsDrained},
	    {"overlay_and_capabilities", TestOverlayAndCapabilities},
	    {"overlay_quiesce_and_ui_thread_destroy", TestOverlayQuiesceAndUiThreadDestroy},
	    {"overlay_fault_isolation", TestOverlayFaultIsolation},
	    {"render_audio_capabilities", TestRenderAudioCapabilities},
	    {"render_aspect_stacking", TestRenderAspectStacking},
	    {"render_wrong_thread", TestRenderWrongThread},
	    {"render_events_reach_session", TestRenderEventsReachSession},
	    {"ui_ext_config", TestUiExtConfig},
	    {"ui_ext_settings_applied_is_targeted", TestUiExtSettingsAppliedIsTargeted},
	    {"ui_ext_page_title_fallback", TestUiExtPageTitleFallback},
	    {"ui_ext_close_removes_pages", TestUiExtCloseRemovesPages},
	    {"dev_session_query_and_policy", TestDevSessionQueryAndPolicy},
	    {"dev_session_debug_and_console", TestDevSessionDebugAndConsole},
	    {"resolve_session_policy_truth_table", TestResolveSessionPolicyTruthTable},
	};
	const char* filter = argc > 1 ? argv[1] : nullptr;
	bool ran = false;
	for (const auto& [name, fn] : cases) {
		if (filter == nullptr || std::strcmp(filter, name) == 0) {
			std::fprintf(stderr, "--- %s ---\n", name);
			fn();
			ran = true;
		}
	}
	if (!ran) {
		std::fprintf(stderr, "unknown case '%s'\n", filter);
		return 2;
	}
	std::fprintf(stderr, "%s\n", g_fail == 0 ? "passed" : "FAILED");
	return g_fail == 0 ? 0 : 1;
}
