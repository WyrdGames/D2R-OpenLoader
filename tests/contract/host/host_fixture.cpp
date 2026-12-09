// Plugin for the plugin-host contract tests. One DLL per FIXTURE_* set (tests/contract/host/CMakeLists.txt).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/lifecycle_events.h>
#include <D2RLPlugin/resources.h>
#include <D2RLPlugin/services.h>
#include <D2RLPlugin/shared_events.h>
#include <D2RLPlugin/plugin_communication.h>
#include <D2RLPlugin/threads.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "host.fixture"
#endif
#ifndef FIXTURE_ABI
#define FIXTURE_ABI 4
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);

void Record(const char* format, ...) {
	static RecordFn record = reinterpret_cast<RecordFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	if (record == nullptr) {
		return;
	}
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	record(line);
}

const D2RL::PluginInfo Info {
	.infoSize    = static_cast<uint32_t>(sizeof(D2RL::PluginInfo)),
	.abiVersion  = FIXTURE_ABI,
	.id          = FIXTURE_ID,
	.name        = "Host fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Plugin host contract fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext*     g_context   = nullptr;
const D2RL::ThreadService*     g_thread    = nullptr;
const char                     g_bytes[]   = FIXTURE_ID " bytes";

void __cdecl OnJoined(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* event, void*) noexcept {
	Record("event:%s:%u:%llu", FIXTURE_ID, static_cast<uint32_t>(event->kind), static_cast<unsigned long long>(event->sessionGeneration));
}

void __cdecl OnTask(const D2RL::PluginContext*, void* userData) noexcept {
	Record("task:%s:%s", FIXTURE_ID, userData != nullptr ? static_cast<const char*>(userData) : "null");
#ifdef FIXTURE_FAULT_TASK
	*static_cast<volatile int*>(nullptr) = 1;
#endif
}

template <typename T>
const T* Query(D2RL::ServiceId id, uint32_t version) {
	const void* table  = nullptr;
	const auto  result = g_context->QueryService(id, version, &table);
	Record("query:%s:%u:%u", FIXTURE_ID, static_cast<uint32_t>(id), static_cast<uint32_t>(result));
	return result == D2RL::ServiceQueryResult::Success ? static_cast<const T*>(table) : nullptr;
}

}

extern "C" {

__declspec(dllexport) const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

__declspec(dllexport) bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context = context;
	Record("load:%s:%u", FIXTURE_ID, context->abiVersion);
#ifdef FIXTURE_FAULT_LOAD
	*static_cast<volatile int*>(nullptr) = 1;
#endif
	// Every id the SDK defines for ABI 5; the host answers each one.
	for (uint32_t id = 1; id <= 24; ++id) {
		const void* table = nullptr;
		const auto  result = context->QueryService(static_cast<D2RL::ServiceId>(id), 1, &table);
		Record("query:%s:%u:%u:%d", FIXTURE_ID, id, static_cast<uint32_t>(result), table != nullptr ? 1 : 0);
	}
	static_cast<void>(context->EnsureConfig("[fixture]\nname = \"default\"\nlimit = 7\n"));
	if (const auto* lifecycle = Query<D2RL::LifecycleService>(D2RL::ServiceId::Lifecycle, 1)) {
		D2RL::Lifecycle::ListenerHandle handle = 0;
		for (const auto kind : {D2RL::Lifecycle::GameplayEventKind::GameJoined, D2RL::Lifecycle::GameplayEventKind::GameLeft}) {
			D2RL::Lifecycle::GameplayEventListener listener {D2RL::Lifecycle::GameplayEventListenerSize, 0, kind, 0, OnJoined, nullptr};
			const auto result = lifecycle->registerGameplayEventListener(context, &listener, &handle);
			Record("listen:%s:%u", FIXTURE_ID, static_cast<uint32_t>(result));
		}
	}
	if (const auto* resource = Query<D2RL::ResourceService>(D2RL::ServiceId::Resource, 1)) {
		D2RL::Resources::ResourceRegistration registration {D2RL::Resources::ResourceRegistrationSize, 0,
		                                                    "data/global/d2rloader/" FIXTURE_ID "/hello.txt", g_bytes,
		                                                    sizeof(g_bytes) - 1};
		D2RL::Resources::RegistrationHandle handle = 0;
		Record("resource:%s:%u", FIXTURE_ID, static_cast<uint32_t>(resource->registerResource(context, &registration, &handle)));
	}
	g_thread = Query<D2RL::ThreadService>(D2RL::ServiceId::Thread, 1);
	(void)Query<D2RL::SharedEventService>(D2RL::ServiceId::SharedEvent, 1);
	(void)Query<D2RL::PluginCommunicationService>(D2RL::ServiceId::PluginCommunication, 1);
	return true;
}

__declspec(dllexport) void __cdecl D2RLoaderUnloadPlugin() noexcept {
	Record("unload:%s", FIXTURE_ID);
}

// Test hooks: queue work as the plugin.
__declspec(dllexport) uint32_t __cdecl HostFixtureQueue(int game) noexcept {
	static char tag[] = "queued";
	return g_thread == nullptr ? 99u : static_cast<uint32_t>((game != 0 ? g_thread->runOnGameThread : g_thread->runOnUiThread)(g_context, OnTask, tag));
}

}
