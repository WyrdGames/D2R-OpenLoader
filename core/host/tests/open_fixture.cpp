// Configurable Open API v1 test plugin; each fixture DLL is this file built with other OPEN_* definitions.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/api.h>
#include <openloader/client/ui_ext.h>
#include <openloader/dev_session.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <cstdio>
#include <string>
#include <thread>

#ifndef OPEN_ID
#define OPEN_ID "open.fixture"
#endif
#ifndef OPEN_API_VERSION
#define OPEN_API_VERSION OL_API_VERSION
#endif
// 0 manifest, 1 null, 2 short structSize, 3 access violation
#ifndef OPEN_QUERY
#define OPEN_QUERY 0
#endif
// 0 succeed, 1 refuse with OL_ERR_DENIED, 2 access violation
#ifndef OPEN_LOAD
#define OPEN_LOAD 0
#endif
// 0 records ALL_LOADED, 1 records it and then raises an access violation
#ifndef OPEN_EVENT
#define OPEN_EVENT 0
#endif
// 1 also subscribes to READY, and to a second, later ALL_LOADED subscription, each recording a line
#ifndef OPEN_SECOND
#define OPEN_SECOND 0
#endif
// 1 registers a UI-ext widget listener during load, which records each call
#ifndef OPEN_LISTEN
#define OPEN_LISTEN 0
#endif
// 1 on READY, 2 during load: emits a custom event whose callback faults, then subscribes again and records the result
#ifndef OPEN_NESTED
#define OPEN_NESTED 0
#endif
// 0 none (or OPEN_REQUIRES), 1 a count with a NULL array, 2 entries with an oversized stride
#ifndef OPEN_DEPS
#define OPEN_DEPS 0
#endif
// 0 none, 1 creates UI panels at load and in a READY callback that outlives the start of an unload
#ifndef OPEN_RACE
#define OPEN_RACE 0
#endif
// 0 none, 1 publishes a table, 2 leases it when published, never releases it and calls it in its unload,
// 3 publishes OPEN_PUBLISH, leases OPEN_ACQUIRE and never releases it
#ifndef OPEN_SERVICE
#define OPEN_SERVICE 0
#endif
// 0 none, 1 records OL_EVENT_GAME_FRAME, 2 records it and faults
#ifndef OPEN_FRAME
#define OPEN_FRAME 0
#endif
// 0 none, 1 registers overlay and records draw, 2 registers overlay, records draw and faults
#ifndef OPEN_OVERLAY
#define OPEN_OVERLAY 0
#endif
// 1 exercises configGetBool/Int/Float/String during load
#ifndef OPEN_CONFIG
#define OPEN_CONFIG 0
#endif
// 1 faults in ol_plugin_unload during shutdown
#ifndef OPEN_UNLOAD_FAULT
#define OPEN_UNLOAD_FAULT 0
#endif
#ifndef OPEN_REQUIRED_CAPS
#define OPEN_REQUIRED_CAPS 0
#endif
#ifndef OPEN_DEV_TOOL
#define OPEN_DEV_TOOL 0
#endif
#ifndef OPEN_DEV_PROBE
#define OPEN_DEV_PROBE 0
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);

const ol_core_api* g_api = nullptr;
ol_plugin          g_self {};

void Record(const std::string& line) {
	static const auto record = reinterpret_cast<RecordFn>(
	    reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	if (record != nullptr) {
		record(line.c_str());
	}
}

#ifdef OPEN_REQUIRES
const ol_dependency kDependencies[] = {{OL_DEPENDENCY_V1_SIZE, OL_DEP_REQUIRES, OPEN_REQUIRES, nullptr}};
#endif

#if OPEN_DEPS == 2
// Three entries 4096 bytes apart; the array is far smaller, so honoring the stride would read past it.
const ol_dependency kWideDependencies[] = {{4096u, OL_DEP_AFTER, "open.good", nullptr}};
#endif

ol_plugin_manifest MakeManifest() {
	ol_plugin_manifest manifest {};
	manifest.structSize   = OPEN_QUERY == 2 ? 16u : OL_PLUGIN_MANIFEST_V1_SIZE;
	manifest.apiVersion   = OPEN_API_VERSION;
	manifest.id           = OPEN_ID;
	manifest.name         = "Open Fixture";
	manifest.version      = "1.0.0";
	manifest.requiredCaps = OPEN_REQUIRED_CAPS;
#if OPEN_DEV_TOOL
	manifest.flags |= OL_PLUGIN_FLAG_DEV_TOOL;
#endif
#ifdef OPEN_REQUIRES
	manifest.dependencies    = kDependencies;
	manifest.dependencyCount = 1;
#endif
#ifdef OPEN_NULL_ID
	manifest.id = nullptr;
#endif
#if OPEN_DEPS == 1
	manifest.dependencies    = nullptr;
	manifest.dependencyCount = 2;
#elif OPEN_DEPS == 2
	manifest.dependencies    = kWideDependencies;
	manifest.dependencyCount = 3;
#endif
	return manifest;
}

const ol_plugin_manifest kManifest = MakeManifest();

#if OPEN_LISTEN
void OL_CALL OnWidget(const ol_uix_widget_event*, void*) OL_NOEXCEPT {
	Record("openwidget:" OPEN_ID);
}
#endif

void OL_CALL OnAllLoaded(const ol_event* event, void*) OL_NOEXCEPT {
	const auto* all = reinterpret_cast<const ol_event_all_loaded*>(event);
	Record("openall:" OPEN_ID ":" + std::to_string(all->loadedCount) + ":" + std::to_string(all->notLoadedCount));
	if (OPEN_EVENT == 1) {
		*static_cast<volatile int*>(nullptr) = 3;
	}
}

#if OPEN_SERVICE
struct AnswerTable {
	int (*answer)();
};
#endif
#if OPEN_SERVICE == 1 || OPEN_SERVICE == 3
// A leased function that needs its plugin's host state.
int Answer() {
	char   path[MAX_PATH * 3] {};
	size_t length = 0;
	const ol_result got = g_api->getPath(g_self, OL_PATH_PLUGIN_FILE, path, sizeof(path), &length);
	Record("openlease:" OPEN_ID ":path:" + std::to_string(got) + ":" + std::string(path, got == OL_OK ? length : 0));
	return 42;
}
const AnswerTable kAnswerTable {Answer};
#endif
#if OPEN_SERVICE == 3
bool g_leased = false;

void Lease() {
	ol_lease lease {};
	const void* table = nullptr;
	if (!g_leased && OL_SUCCEEDED(g_api->acquireService(g_self, OPEN_ACQUIRE, 1, &lease, &table))) {
		g_leased = true;
		Record("openlease:" OPEN_ID ":acquired:0");
	}
}

void OL_CALL OnPublished(const ol_event*, void*) OL_NOEXCEPT {
	Lease();
}
#elif OPEN_SERVICE == 2
const AnswerTable* g_answer = nullptr;

void OL_CALL OnPublished(const ol_event*, void*) OL_NOEXCEPT {
	ol_lease lease {};
	const void* table = nullptr;
	const ol_result got = g_api->acquireService(g_self, "open.answer", 1, &lease, &table);
	g_answer = static_cast<const AnswerTable*>(table);
	Record("openlease:" OPEN_ID ":acquired:" + std::to_string(got));
}
#endif

#if OPEN_RACE
const ol_ui_api* g_ui = nullptr;

std::string CreatePanel(const char* name) {
	ol_panel_desc desc {};
	desc.structSize = OL_PANEL_DESC_V1_SIZE;
	desc.name       = name;
	ol_panel panel {};
	return std::to_string(g_ui->createPanel(g_self, &desc, &panel));
}

// The callback is slow on purpose: an unload that starts meanwhile has to wait for it.
void OL_CALL OnReady(const ol_event*, void*) OL_NOEXCEPT {
	Record("openready:" OPEN_ID ":start");
	Sleep(300);
	Record("openready:" OPEN_ID ":late:" + CreatePanel("race.late"));
	Record("openready:" OPEN_ID ":end");
}

void RaceLoad() {
	const void* table = nullptr;
	const ol_result found = g_api->queryService(g_self, OL_SERVICE_UI, OL_UI_VERSION, &table);
	if (OL_FAILED(found)) {
		Record("openrace:" OPEN_ID ":noui:" + std::to_string(found));
		return;
	}
	g_ui = static_cast<const ol_ui_api*>(table);
	int32_t width = 0;
	int32_t height = 0;
	ol_result offThread = OL_OK;
	std::thread([&] { offThread = g_ui->getViewport(g_self, &width, &height); }).join();
	ol_subscription ready {};
	const ol_result subscribed = g_api->subscribe(g_self, OL_EVENT_READY, OL_THREAD_ANY, 0, &OnReady, nullptr, &ready);
	// The late panel exists only when an earlier load left it behind.
	ol_panel late {};
	const ol_result leftover = g_ui->findPanel(g_self, "race.late", &late);
	Record("openrace:" OPEN_ID ":load:" + CreatePanel("race.panel") + ":" + std::to_string(leftover) + ":"
	       + std::to_string(offThread) + ":" + std::to_string(subscribed));
}
#endif

void OL_CALL OnAllLoadedSecond(const ol_event* event, void*) OL_NOEXCEPT {
	const auto* all = reinterpret_cast<const ol_event_all_loaded*>(event);
	Record("openall2:" OPEN_ID ":" + std::to_string(all->loadedCount) + ":" + std::to_string(all->notLoadedCount));
}

void OL_CALL OnNestedCrash(const ol_event*, void*) OL_NOEXCEPT {
	*static_cast<volatile int*>(nullptr) = 4;
}

void OL_CALL OnLate(const ol_event*, void*) OL_NOEXCEPT {
	Record("openlate:" OPEN_ID);
}

// Faults inside a nested event, then tries to carry on as if nothing happened.
void NestedFault(const char* tag) {
	uint32_t        eventId = 0;
	ol_subscription sub {};
	(void)g_api->registerEvent(g_self, OPEN_ID ".nested", &eventId);
	(void)g_api->subscribe(g_self, eventId, OL_THREAD_ANY, 0, &OnNestedCrash, nullptr, &sub);
	(void)g_api->emitEvent(g_self, eventId, nullptr, 0);
	ol_subscription again {};
	const ol_result subscribed = g_api->subscribe(g_self, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 0, &OnLate, nullptr, &again);
	uint32_t        other = 0;
	const ol_result registered = g_api->registerEvent(g_self, OPEN_ID ".other", &other);
	Record(std::string(tag) + ":" OPEN_ID ":" + std::to_string(subscribed) + ":" + std::to_string(registered));
}

void OL_CALL OnGameFrame(const ol_event* event, void*) OL_NOEXCEPT {
	const auto* frame = reinterpret_cast<const ol_event_frame*>(event);
	Record("openframe:" OPEN_ID ":" + std::to_string(frame->frameIndex));
	if (OPEN_FRAME == 2) {
		*static_cast<volatile int*>(nullptr) = 5;
	}
}

void OL_CALL OnReadyNote(const ol_event*, void*) OL_NOEXCEPT {
	Record("openready:" OPEN_ID);
	if (OPEN_NESTED == 1) {
		NestedFault("opennested");
	}
}

}

extern "C" {

#if OPEN_OVERLAY != 0
void OL_CALL OnOverlayDraw(const ol_draw_context* dc, void*) OL_NOEXCEPT {
	Record("openoverlay:" OPEN_ID ":" + std::to_string(dc != nullptr ? dc->frameIndex : 0));
	if (OPEN_OVERLAY == 2) {
		*static_cast<volatile int*>(nullptr) = 9;
	}
}
#endif

#if OPEN_CONFIG
void ProbeConfig() {
	int32_t b = -1;
	const ol_result rb = g_api->configGetBool(g_self, OL_CONFIG_PLUGIN, "hot_reload", &b);
	int64_t i = -1;
	const ol_result ri = g_api->configGetInt(g_self, OL_CONFIG_PLUGIN, "max_items", &i);
	double f = -1.0;
	const ol_result rf = g_api->configGetFloat(g_self, OL_CONFIG_PLUGIN, "scale", &f);
	size_t needed = 0;
	const ol_result rsSize = g_api->configGetString(g_self, OL_CONFIG_PLUGIN, "scripts", nullptr, 0, &needed);
	std::string s(needed, '\0');
	size_t gotLen = 0;
	const ol_result rs = g_api->configGetString(g_self, OL_CONFIG_PLUGIN, "scripts", s.data(), s.size() + 1, &gotLen);
	int32_t missing = 0;
	const ol_result rm = g_api->configGetBool(g_self, OL_CONFIG_PLUGIN, "absent_key", &missing);
	int64_t wrongType = 0;
	const ol_result rw = g_api->configGetInt(g_self, OL_CONFIG_PLUGIN, "scripts", &wrongType);
	char loaderBuf[64] {};
	size_t loaderLen = 0;
	const ol_result rl = g_api->configGetString(g_self, OL_CONFIG_LOADER, "core.log_level", loaderBuf, sizeof(loaderBuf), &loaderLen);
	char hostFallback[64] {};
	size_t hostFallbackLen = 0;
	const ol_result rh = g_api->configGetString(g_self, OL_CONFIG_PLUGIN, "from_host", hostFallback, sizeof(hostFallback), &hostFallbackLen);
	Record("openconfig:" OPEN_ID ":bool=" + std::to_string(rb) + ":" + std::to_string(b));
	Record("openconfig:" OPEN_ID ":int=" + std::to_string(ri) + ":" + std::to_string(i));
	Record("openconfig:" OPEN_ID ":float=" + std::to_string(rf) + ":" + std::to_string(static_cast<int>(f * 10.0 + 0.5)));
	Record("openconfig:" OPEN_ID ":str=" + std::to_string(rsSize) + ":" + std::to_string(needed) + ":" + std::to_string(rs) + ":" + std::string(s.data(), gotLen));
	Record("openconfig:" OPEN_ID ":missing=" + std::to_string(rm));
	Record("openconfig:" OPEN_ID ":wrong=" + std::to_string(rw));
	Record("openconfig:" OPEN_ID ":loader=" + std::to_string(rl) + ":" + std::string(loaderBuf, rl == OL_OK ? loaderLen : 0));
	Record("openconfig:" OPEN_ID ":host=" + std::to_string(rh) + ":" + std::string(hostFallback, rh == OL_OK ? hostFallbackLen : 0));
}
#endif

#if OPEN_DEV_TOOL || OPEN_DEV_PROBE
void ProbeDevSession() {
	const void* table = nullptr;
	const ol_result qRes = g_api->queryService(g_self, OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &table);
	if (OL_FAILED(qRes) || table == nullptr) {
		Record("opendev:" OPEN_ID ":query=" + std::to_string(qRes));
		return;
	}
	const auto* dev = static_cast<const ol_dev_session_api*>(table);
	ol_session_policy policy {};
	policy.structSize = sizeof(policy);
	const ol_result policyRes = dev->getSessionPolicy(g_self, &policy);
	uint8_t inGame = 0u;
	const ol_result inGameRes = dev->isInGame(g_self, &inGame);
	uint8_t debugEnabled = 0u;
	const ol_result debugRes = dev->isDebugModeEnabled(g_self, &debugEnabled);
	const ol_result execRes = dev->executeConsoleCommand(g_self, "fixture.probe");
	Record("opendev:" OPEN_ID ":query=" + std::to_string(qRes) + ":policy=" + std::to_string(policyRes) + ":"
	       + std::to_string(policy.sessionMode) + ":" + std::to_string(policy.allowDevTools) + ":"
	       + std::to_string(policy.serverManaged) + ":" + std::to_string(policy.policyFlags) + ":ingame="
	       + std::to_string(inGameRes) + ":" + std::to_string(inGame) + ":debug=" + std::to_string(debugRes) + ":"
	       + std::to_string(debugEnabled) + ":exec=" + std::to_string(execRes));
}
#endif

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) OL_NOEXCEPT {
	if (OPEN_QUERY == 1) {
		return nullptr;
	}
	if (OPEN_QUERY == 3) {
		*static_cast<volatile int*>(nullptr) = 1;
	}
	return &kManifest;
}

#ifndef OPEN_NO_LOAD_EXPORT
OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) OL_NOEXCEPT {
	g_api  = params->api;
	g_self = params->self;
	Record("openload:" OPEN_ID ":" + std::to_string(params->apiVersion) + ":" + std::to_string(params->phase) + ":"
	       + (params->structSize >= OL_LOAD_PARAMS_V1_SIZE && !OL_HANDLE_IS_NULL(params->self) ? "ok" : "bad"));
	ol_subscription subscription {};
	const ol_result subscribed = g_api->subscribe(g_self, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 0, &OnAllLoaded, nullptr, &subscription);
#if OPEN_SERVICE == 1
	ol_service service {};
	g_api->publishService(g_self, "open.answer", 1, &kAnswerTable, &service);
#elif OPEN_SERVICE == 2
	ol_subscription published {};
	g_api->subscribe(g_self, OL_EVENT_SERVICE_PUBLISHED, OL_THREAD_ANY, 0, &OnPublished, nullptr, &published);
#elif OPEN_SERVICE == 3
	ol_service service {};
	g_api->publishService(g_self, OPEN_PUBLISH, 1, &kAnswerTable, &service);
	ol_subscription published {};
	g_api->subscribe(g_self, OL_EVENT_SERVICE_PUBLISHED, OL_THREAD_ANY, 0, &OnPublished, nullptr, &published);
	Lease();
#endif
	if (OPEN_SECOND == 1) {
		ol_subscription second {};
		(void)g_api->subscribe(g_self, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 1, &OnAllLoadedSecond, nullptr, &second);
		(void)g_api->subscribe(g_self, OL_EVENT_READY, OL_THREAD_ANY, 0, &OnReadyNote, nullptr, &second);
	}
	if (OPEN_NESTED == 1) {
		ol_subscription ready {};
		(void)g_api->subscribe(g_self, OL_EVENT_READY, OL_THREAD_ANY, 0, &OnReadyNote, nullptr, &ready);
	}
	if (OPEN_NESTED == 2) {
		NestedFault("openloadnested");
	}
	if (OPEN_FRAME != 0) {
		ol_subscription frameSub {};
		(void)g_api->subscribe(g_self, OL_EVENT_GAME_FRAME, OL_THREAD_GAME, 0, &OnGameFrame, nullptr, &frameSub);
	}
#if OPEN_OVERLAY != 0
	const void* overlayTable = nullptr;
	if (OL_SUCCEEDED(g_api->queryService(g_self, OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION, &overlayTable)) && overlayTable != nullptr) {
		ol_overlay_desc od {};
		od.structSize = OL_OVERLAY_DESC_V1_SIZE;
		od.layer      = OL_LAYER_HUD;
		od.name       = OPEN_ID ".overlay";
		od.draw       = &OnOverlayDraw;
		ol_overlay ov {};
		(void)static_cast<const ol_overlay_api*>(overlayTable)->addOverlay(g_self, &od, &ov);
	}
#endif
#if OPEN_CONFIG
	ProbeConfig();
#endif
#if OPEN_DEV_TOOL || OPEN_DEV_PROBE
	ProbeDevSession();
#endif
	if (OPEN_LOAD == 1) {
		return OL_ERR_DENIED;
	}
	if (OPEN_LOAD == 2) {
		*static_cast<volatile int*>(nullptr) = 2;
	}
	const void* core = nullptr;
	const ol_result coreResult = g_api->queryService(g_self, OL_SERVICE_CORE, OL_API_VERSION, &core);
	const void* ui = nullptr;
	const ol_result uiResult = g_api->queryService(g_self, OL_SERVICE_UI, OL_UI_VERSION, &ui);
	const void* uiExt = nullptr;
	const ol_result uiExtResult = g_api->queryService(g_self, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &uiExt);
#if OPEN_LISTEN
	ol_uix_widget_listener_desc listen {};
	listen.structSize = OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE;
	listen.eventMask  = OL_WIDGET_EV_CLICK;
	listen.callback   = &OnWidget;
	ol_widget_listener listener {};
	const ol_result listening = uiExt != nullptr
	    ? static_cast<const ol_ui_ext_api*>(uiExt)->addWidgetListener(g_self, &listen, &listener)
	    : uiExtResult;
	Record("openlisten:" OPEN_ID ":" + std::to_string(listening));
#endif
	const void* other = nullptr;
	const ol_result gameplayResult = g_api->queryService(g_self, OL_SERVICE_GAMEPLAY, OL_API_VERSION, &other);
	const ol_result oldUiResult = g_api->queryService(g_self, OL_SERVICE_UI, 1, &other);
	const ol_result unknownResult = g_api->queryService(g_self, 0xFFFFu, OL_API_VERSION, &other);
	Record("openservices:" OPEN_ID ":" + std::to_string(subscribed) + ":" + std::to_string(coreResult) + ":"
	       + (core == params->api ? "same" : "other") + ":" + std::to_string(uiResult) + ":" + std::to_string(uiExtResult) + ":"
	       + std::to_string(gameplayResult) + ":" + std::to_string(oldUiResult) + ":" + std::to_string(unknownResult));
#if OPEN_RACE
	RaceLoad();
#endif
	const void* netTable = nullptr;
	if (OL_SUCCEEDED(g_api->queryService(g_self, OL_SERVICE_NET, OL_NET_VERSION_1_1, &netTable))) {
		const auto* net = static_cast<const ol_net_api*>(netTable);
		ol_join_status join {};
		join.structSize = sizeof(join);
		const ol_result joinResult = net->getJoinStatus(g_self, &join);
		ol_lua_policy lua {};
		lua.structSize = sizeof(lua);
		const ol_result luaResult = net->getLuaPolicy(g_self, &lua);
		ol_direct_join_request request {};
		request.structSize = sizeof(request);
		Record("opennet:" OPEN_ID ":" + std::to_string(net->structSize) + ":" + std::to_string(joinResult) + ":"
		       + std::to_string(join.state) + ":" + std::to_string(luaResult) + ":" + std::to_string(lua.state) + ":"
		       + std::to_string(net->checkLuaScript(g_self, "main", "00", nullptr)) + ":"
		       + std::to_string(net->requestDirectJoin(g_self, &request)) + ":"
		       + std::to_string(net->send(g_self, ol_channel {}, 0, "x", 1)));
	}
	char   data[MAX_PATH * 3] {};
	size_t length = 0;
	if (OL_SUCCEEDED(g_api->getPath(g_self, OL_PATH_DATA_DIR, data, sizeof(data), &length))) {
		Record("opendata:" OPEN_ID ":" + std::string(data, length) + ":" + (std::string(params->dataDir) == data ? "same" : "other"));
	}
	g_api->log(g_self, OL_LOG_INFO, "hello from " OPEN_ID);
	return OL_OK;
}
#endif

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) OL_NOEXCEPT {
#if OPEN_SERVICE == 2
	if (g_answer != nullptr) {
		Record("openlease:" OPEN_ID ":answer:" + std::to_string(g_answer->answer()));
	}
#endif
	Record("openunload:" OPEN_ID ":" + std::string(self.value == g_self.value ? "self" : "other"));
#if OPEN_UNLOAD_FAULT
	*static_cast<volatile int*>(nullptr) = 13;
#endif
}

}
