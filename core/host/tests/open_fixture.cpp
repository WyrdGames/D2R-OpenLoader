// Configurable Open API v1 test plugin; each fixture DLL is this file built with other OPEN_* definitions.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/api.h>
#include <openloader/client/ui_ext.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <cstdio>
#include <string>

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
// 0 none (or OPEN_REQUIRES), 1 a count with a NULL array, 2 entries with an oversized stride
#ifndef OPEN_DEPS
#define OPEN_DEPS 0
#endif
#ifndef OPEN_REQUIRED_CAPS
#define OPEN_REQUIRED_CAPS 0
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

void OL_CALL OnAllLoaded(const ol_event* event, void*) OL_NOEXCEPT {
	const auto* all = reinterpret_cast<const ol_event_all_loaded*>(event);
	Record("openall:" OPEN_ID ":" + std::to_string(all->loadedCount) + ":" + std::to_string(all->notLoadedCount));
	if (OPEN_EVENT == 1) {
		*static_cast<volatile int*>(nullptr) = 3;
	}
}

}

extern "C" {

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
	const void* other = nullptr;
	const ol_result gameplayResult = g_api->queryService(g_self, OL_SERVICE_GAMEPLAY, OL_API_VERSION, &other);
	const ol_result oldUiResult = g_api->queryService(g_self, OL_SERVICE_UI, 1, &other);
	Record("openservices:" OPEN_ID ":" + std::to_string(subscribed) + ":" + std::to_string(coreResult) + ":"
	       + (core == params->api ? "same" : "other") + ":" + std::to_string(uiResult) + ":" + std::to_string(uiExtResult) + ":"
	       + std::to_string(gameplayResult) + ":" + std::to_string(oldUiResult));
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
	Record("openunload:" OPEN_ID ":" + std::string(self.value == g_self.value ? "self" : "other"));
}

}
