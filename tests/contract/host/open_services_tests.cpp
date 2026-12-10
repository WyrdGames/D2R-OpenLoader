// Open API v1 service tables of OpenLoaderCore: queryService results, the UI tables' availability and
// thread rule, the net getters' structSize and what an unloaded plugin leaves behind.
// Host-neutral: builds on Linux against the same open_services.cpp the Windows core links.

#include "open_services.h"

#include <openloader/api/ol_dispatch.h>
#include <openloader/client/client.h>
#include <openloader/gameplay.h>
#include <openloader/hooks.h>
#include <openloader/net.h>
#include <openloader/presentation.h>
#include <openloader/research.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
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

int32_t OL_CALL FakeCreatePanel(const char*, uint32_t, ol_ui_panel_id* outId, void*) OL_NOEXCEPT {
	static std::atomic<uint64_t> next {1};
	*outId = next++;
	return OL_OK;
}

int32_t OL_CALL FakeDestroyPanel(ol_ui_panel_id, void*) OL_NOEXCEPT {
	return OL_OK;
}

ol_ui_backend MakeBackend() {
	ol_ui_backend backend {};
	backend.structSize   = OL_UI_BACKEND_V1_SIZE;
	backend.createPanel  = FakeCreatePanel;
	backend.destroyPanel = FakeDestroyPanel;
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
	for (const uint32_t id : {static_cast<uint32_t>(OL_SERVICE_HOOKS), static_cast<uint32_t>(OL_SERVICE_OVERLAY),
	                          static_cast<uint32_t>(OL_SERVICE_GAMEPLAY), static_cast<uint32_t>(OL_SERVICE_GAMEPLAY + 4u),
	                          static_cast<uint32_t>(OL_SERVICE_GAMEPLAY + 12u), static_cast<uint32_t>(OL_SERVICE_RESEARCH),
	                          static_cast<uint32_t>(OL_SERVICE_AUTOMAP)}) {
		CHECK(Query(services, id, OL_API_VERSION) == OL_ERR_UNSUPPORTED);
	}
	// Served ids still answer, and a version the table cannot meet is its own result.
	const void* table = nullptr;
	CHECK(Query(services, OL_SERVICE_CORE, OL_API_VERSION, &table) == OL_OK);
	CHECK(table == &session.Table());
	CHECK(Query(services, OL_SERVICE_NET, OL_NET_VERSION_1_1) == OL_OK);
	CHECK(Query(services, OL_SERVICE_NET, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
}

// Without a backend the UI tables are UNSUPPORTED, as presentation.h promises.
void TestUiWithoutBackend() {
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(Query(services, OL_SERVICE_UI, 1) == OL_ERR_UNSUPPORTED);
	CHECK(Query(services, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION) == OL_ERR_UNSUPPORTED);
	CHECK(UiTable(services) == nullptr);

	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, std::this_thread::get_id());
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_OK);
	CHECK(Query(services, OL_SERVICE_UI, OL_MAKE_VERSION(2, 0)) == OL_ERR_UNSUPPORTED_VERSION);
	// UI-ext has its own backend.
	CHECK(Query(services, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION) == OL_ERR_UNSUPPORTED);

	services.BindUi(nullptr, nullptr, std::thread::id {});
	CHECK(Query(services, OL_SERVICE_UI, OL_UI_VERSION) == OL_ERR_UNSUPPORTED);
}

// Every UI call from another thread is WRONG_THREAD and changes nothing.
void TestUiRejectsWorkerThreads() {
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, std::this_thread::get_id());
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
	openloader::api::OlSession session;
	OpenServices services(session.Table(), session.Phase());
	const ol_ui_backend backend = MakeBackend();
	services.BindUi(&backend, nullptr, std::this_thread::get_id());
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

} // namespace

int main(int argc, char** argv) {
	const std::vector<std::pair<const char*, void (*)()>> cases {
	    {"unknown_service_ids", TestUnknownServiceIds},
	    {"ui_without_backend", TestUiWithoutBackend},
	    {"ui_rejects_worker_threads", TestUiRejectsWorkerThreads},
	    {"unloaded_plugin_leaves_no_panels", TestUnloadedPluginLeavesNoPanels},
	    {"net_struct_size", TestNetStructSize},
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
