// Test plugin for the runtime services. Each fixture DLL is this file built with
// a different set of FIXTURE_* definitions (see ../CMakeLists.txt).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/lifecycle_events.h>
#include <D2RLPlugin/localization.h>
#include <D2RLPlugin/plugin_communication.h>
#include <D2RLPlugin/resources.h>
#include <D2RLPlugin/services.h>
#include <D2RLPlugin/shared_events.h>
#include <D2RLPlugin/threads.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#ifndef FIXTURE_ID
#define FIXTURE_ID "rt.fixture"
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
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = FIXTURE_ID,
	.name        = "Runtime fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Runtime service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext*              g_context       = nullptr;
const D2RL::LifecycleService*           g_lifecycle     = nullptr;
const D2RL::ResourceService* g_resource      = nullptr;
const D2RL::SharedEventService*         g_sharedEvent   = nullptr;
const D2RL::ThreadService*              g_thread        = nullptr;
const D2RL::LocalizationService*        g_localization  = nullptr;
const D2RL::PluginCommunicationService* g_communication = nullptr;
D2RL::PluginCommunication::ServiceHandle g_acquired     = 0;

const char g_resourceBytes[] = FIXTURE_ID " resource";

template <typename T>
const T* Query(D2RL::ServiceId id, uint32_t version, const char* name) {
	const void* table  = nullptr;
	const auto  result = g_context->QueryService(id, version, &table);
	Record("query:%s:%s:%u", FIXTURE_ID, name, static_cast<uint32_t>(result));
	return result == D2RL::ServiceQueryResult::Success ? static_cast<const T*>(table) : nullptr;
}

#ifdef FIXTURE_FAULTY
void Crash() {
	*static_cast<volatile int*>(nullptr) = 1;
}
#endif

void __cdecl OnTables(const D2RL::PluginContext*, const D2RL::Lifecycle::DataTablesLoadedEvent* event, void*) noexcept {
	Record("tables:%s:%llu", FIXTURE_ID, static_cast<unsigned long long>(event->revision));
#ifdef FIXTURE_FAULTY
	Crash();
#endif
}

void __cdecl OnDeath(const D2RL::PluginContext*, const D2RL::Lifecycle::MonsterDeathEvent* event, void*) noexcept {
	Record("death:%s:%u", FIXTURE_ID, event->monster.id);
}

D2RL::SharedEvents::UiMessageAction __cdecl OnUi(const D2RL::PluginContext*, const D2RL::SharedEvents::UiMessageEvent* event,
                                                 void*) noexcept {
	Record("ui:%s:%s:%s", FIXTURE_ID, event->target, event->command);
#ifdef FIXTURE_FAULTY
	Crash();
#endif
	return D2RL::SharedEvents::UiMessageAction::Continue;
}

void __cdecl OnTask(const D2RL::PluginContext* context, void* userData) noexcept {
	Record("task:%s:%d", FIXTURE_ID, context == g_context && userData == &g_context ? 1 : 0);
}

#ifdef FIXTURE_PROVIDER
struct CalcTable {
	uint32_t size;
	int(__cdecl* add)(int, int) noexcept;
};
const CalcTable g_calc {sizeof(CalcTable), [](int a, int b) noexcept { return a + b; }};
#endif

void __cdecl OnEvent(const D2RL::PluginContext*, const D2RL::PluginCommunication::EventView* view, void*) noexcept {
	Record("event:%s:%s:%s:%.*s", FIXTURE_ID, view->publisherPluginId, view->name, static_cast<int>(view->dataSize),
	       static_cast<const char*>(view->data));
#ifdef FIXTURE_FAULTY
	Crash();
#endif
}

void RegisterAll() {
	namespace L  = D2RL::Lifecycle;
	namespace S  = D2RL::SharedEvents;
	namespace R  = D2RL::Resources;
	namespace PC = D2RL::PluginCommunication;

	if (g_lifecycle != nullptr) {
		L::ListenerHandle             handle = 0;
		L::DataTablesLoadedListener   tables {L::DataTablesLoadedListenerSize, 0, OnTables, nullptr};
		const auto                    a = g_lifecycle->registerDataTablesLoadedListener(g_context, &tables, &handle);
		L::MonsterDeathListener       death {L::MonsterDeathListenerSize, 0, OnDeath, nullptr};
		const auto                    b = g_lifecycle->registerMonsterDeathListener(g_context, &death, &handle);
		Record("lifecycle:%s:%u:%u", FIXTURE_ID, static_cast<uint32_t>(a), static_cast<uint32_t>(b));
	}
	if (g_resource != nullptr) {
		R::ResourceRegistration registration {R::ResourceRegistrationSize, 0, "data/global/d2rloader/" FIXTURE_ID "/hello.txt",
		                                      g_resourceBytes, sizeof(g_resourceBytes) - 1};
		R::RegistrationHandle handle = 0;
		const auto            result = g_resource->registerResource(g_context, &registration, &handle);
		Record("resource:%s:%u:%llu", FIXTURE_ID, static_cast<uint32_t>(result), static_cast<unsigned long long>(handle));
	}
	if (g_sharedEvent != nullptr) {
		S::UiMessageListener listener {S::UiMessageListenerSize, 0, 0, 0, OnUi, nullptr};
		S::ListenerHandle    handle = 0;
		Record("ui-register:%s:%u", FIXTURE_ID, static_cast<uint32_t>(g_sharedEvent->registerUiMessageListener(g_context, &listener, &handle)));
	}
	if (g_thread != nullptr) {
		// Owners still loading cannot queue work.
		Record("thread-load:%s:%u", FIXTURE_ID, static_cast<uint32_t>(g_thread->runOnUiThread(g_context, OnTask, &g_context)));
	}
	if (g_communication != nullptr) {
#ifdef FIXTURE_PROVIDER
		PC::PublishServiceRequest publish {PC::PublishServiceRequestSize, 0, "calc", 1, sizeof(g_calc), &g_calc};
		Record("publish:%s:%u", FIXTURE_ID, static_cast<uint32_t>(g_communication->publishService(g_context, &publish)));
#endif
#if defined(FIXTURE_CONSUMER) || defined(FIXTURE_FAULTY)
		PC::EventSubscription subscription {PC::EventSubscriptionSize, 0, "rt.provider", "ping", 1, 0, OnEvent, nullptr};
		PC::SubscriptionHandle handle = 0;
		Record("subscribe:%s:%u", FIXTURE_ID, static_cast<uint32_t>(g_communication->subscribeEvent(g_context, &subscription, &handle)));
#endif
	}
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context       = context;
	g_lifecycle     = Query<D2RL::LifecycleService>(D2RL::ServiceId::Lifecycle, 1, "lifecycle");
	g_resource      = Query<D2RL::ResourceService>(D2RL::ServiceId::Resource, 1, "resource");
	g_sharedEvent   = Query<D2RL::SharedEventService>(D2RL::ServiceId::SharedEvent, 1, "shared-event");
	g_thread        = Query<D2RL::ThreadService>(D2RL::ServiceId::Thread, 1, "thread");
	g_localization  = Query<D2RL::LocalizationService>(D2RL::ServiceId::Localization, 2, "localization");
	g_communication = Query<D2RL::PluginCommunicationService>(D2RL::ServiceId::PluginCommunication, 1, "communication");
	RegisterAll();
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	uint32_t released = 0;
	if (g_acquired != 0 && g_communication != nullptr) {
		released = static_cast<uint32_t>(g_communication->releaseService(g_context, g_acquired));
		g_acquired = 0;
	}
	Record("unload:%s:%u", FIXTURE_ID, released);
	g_context = nullptr;
}

// Entry points the test drives after load.
extern "C" __declspec(dllexport) uint32_t __cdecl RuntimeFixtureQueueUi() noexcept {
	return static_cast<uint32_t>(g_thread->runOnUiThread(g_context, OnTask, &g_context));
}

extern "C" __declspec(dllexport) uint32_t __cdecl RuntimeFixtureString(const char* key, char* out, uint32_t size) noexcept {
	uint32_t   required = 0;
	const auto result   = g_localization->getStringByKey(g_context, key, out, size, &required);
	Record("string:%s:%s:%u:%u", FIXTURE_ID, key, static_cast<uint32_t>(result), required);
	return static_cast<uint32_t>(result);
}

extern "C" __declspec(dllexport) uint32_t __cdecl RuntimeFixturePublishEvent(const char* text) noexcept {
	D2RL::PluginCommunication::PublishEventRequest request {D2RL::PluginCommunication::PublishEventRequestSize, 0, "ping", 1,
	                                                        static_cast<uint32_t>(std::strlen(text)), text};
	return static_cast<uint32_t>(g_communication->publishEvent(g_context, &request));
}

extern "C" __declspec(dllexport) uint32_t __cdecl RuntimeFixtureAcquire() noexcept {
	namespace PC = D2RL::PluginCommunication;
	PC::AcquireServiceRequest request {PC::AcquireServiceRequestSize, 0, "rt.provider", "calc", 1, 16};
	PC::AcquiredService       acquired {PC::AcquiredServiceSize};
	const auto                result = g_communication->acquireService(g_context, &request, &acquired);
	int                       sum    = -1;
	if (result == PC::Result::Success) {
		g_acquired = acquired.handle;
		using AddFn = int(__cdecl*)(int, int) noexcept;
		sum = (*reinterpret_cast<const AddFn*>(static_cast<const uint8_t*>(acquired.table) + 8))(2, 3);
	}
	Record("acquire:%s:%u:%d", FIXTURE_ID, static_cast<uint32_t>(result), sum);
	return static_cast<uint32_t>(result);
}
