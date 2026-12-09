// Loads the runtime fixture plugins through openloader::core and drives the runtime
// services from the game side. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/core.h>
#include <openloader/runtime/runtime_services.h>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <string>

#include "test_support.h"
#include "seam_fakes.h"
#include RUNTIME_FIXTURE_PATHS_HEADER

using namespace openloader::core;
using namespace openloader::runtime;
using openloader::test::FindRecord;
using openloader::test::HasRecord;
using openloader::test::Records;
using D2RL::LoadScope;
namespace fs = std::filesystem;

namespace {

struct FakeGame final : GameHooks {
	std::map<std::string, std::string> byKey;
	const char* StringByKey(std::string_view key) noexcept override {
		const auto it = byKey.find(std::string(key));
		return it != byKey.end() ? it->second.c_str() : nullptr;
	}
};

// What the plugin host does for a plugin that unloads or faults.
struct CancelQueues final : openloader::core::PluginObserver {
	openloader::fake::ThreadQueues& queues;
	explicit CancelQueues(openloader::fake::ThreadQueues& q) : queues(q) {}
	void OnPluginUnloading(const openloader::core::PluginRuntime& runtime) noexcept override {
		queues.cancelOwner(runtime.owner.generation);
	}
	void OnPluginRolledBack(const openloader::core::PluginRuntime& runtime) noexcept override {
		queues.cancelOwner(runtime.owner.generation);
	}
};

struct Host {
	FakeGame              game;
	openloader::fake::ThreadQueues queues;
	CancelQueues          cancel {queues};
	bool                  fatal = false;
	std::unique_ptr<Core> core;
	RuntimeServices*      rt = nullptr;

	Host() {
		CoreOptions options;
		options.fatalFault = [this] { fatal = true; };
		options.observer   = &cancel;
		core               = std::make_unique<Core>(options);
		rt                 = ActiveRuntimeServices();
		CHECK(rt != nullptr);
		rt->SetGameHooks(&game);
		rt->thread.Attach(&queues);
	}
	~Host() {
		if (core) {
			core->UnloadLoadedPlugins();
		}
	}
	const D2RL::PluginContext* Context(const char* id) const {
		for (const auto& plugin : core->LoadedPlugins()) {
			if (plugin.id == id) {
				return plugin.context;
			}
		}
		return nullptr;
	}
	OwnerState State(const char* id) const { return core->Owners().Find(Context(id))->state; }
};

struct Game {
	fs::path       root;
	LoaderSettings settings;

	explicit Game(const std::string& name) {
		root = fs::path(RUNTIME_FIXTURE_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root);
		settings.gameDirectory = root;
		settings.activeMod     = "testmod";
		settings.exeBase       = 0x140000000;
		settings.buildVersion  = "3.3";
		settings.buildName     = "test";
	}
	fs::path Put(const wchar_t* fixture, const std::wstring& fileName, LoadScope scope = LoadScope::Mod) const {
		const fs::path directory = ResolveScope(settings, scope).pluginDirectory;
		fs::create_directories(directory);
		const fs::path target = directory / fileName;
		openloader::test::CopyFile(fixture, target);
		return target;
	}
};

template <typename F>
F Export(const fs::path& module, const char* name) {
	const HMODULE handle = GetModuleHandleW(module.c_str());
	CHECK(handle != nullptr);
	const auto proc = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(handle, name)));
	CHECK(proc != nullptr);
	return proc;
}

using QueueFn   = uint32_t(__cdecl*)();
using StringFn  = uint32_t(__cdecl*)(const char*, char*, uint32_t);
using PublishFn = uint32_t(__cdecl*)(const char*);
using AcquireFn = uint32_t(__cdecl*)();

std::vector<std::string> RecordsMatching(const char* prefix) {
	std::vector<std::string> lines;
	for (const auto& record : Records()) {
		if (record.rfind(prefix, 0) == 0) {
			lines.push_back(record);
		}
	}
	return lines;
}

// --- scenarios ---------------------------------------------------------------

void Queries() {
	Game game("queries");
	game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	for (const char* name : {"lifecycle", "resource", "shared-event", "thread", "localization", "communication"}) {
		CHECK(HasRecord(std::string("query:rt.listener:") + name + ":0"));
	}
	const auto* context = host.Context("rt.listener");
	const void* table   = nullptr;
	CHECK(context->QueryService(D2RL::ServiceId::Localization, 1, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
	CHECK(context->QueryService(D2RL::ServiceId::Thread, 2, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
	CHECK(context->QueryService(D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::Success);
	CHECK_EQ(static_cast<const uint32_t*>(table)[0], 0x18u);
}

void Lifecycle() {
	Game game("lifecycle");
	game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK(HasRecord("lifecycle:rt.listener:0:0"));
	host.rt->lifecycle.DispatchDataTablesLoaded();
	CHECK(HasRecord("tables:rt.listener:1"));
	D2RL::Lifecycle::MonsterDeathEvent death {};
	death.monster.id = 77;
	host.rt->lifecycle.DispatchMonsterDeath(death);
	CHECK(HasRecord("death:rt.listener:77"));
	CHECK_EQ(host.rt->lifecycle.RegistrationCount(), size_t {2});
	host.core->UnloadLoadedPlugins();
	CHECK_EQ(host.rt->lifecycle.RegistrationCount(), size_t {0});
}

void Resources() {
	Game game("resources");
	game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	game.Put(RUNTIME_FIXTURE_DLL_provider, L"provider.dll", LoadScope::Global);
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK(HasRecord("resource:rt.listener:0:1"));
	CHECK(HasRecord("resource:rt.provider:0:2"));
	const auto bytes = host.rt->resource.Resolve("DATA\\GLOBAL\\D2RLOADER\\rt.listener\\Hello.txt");
	CHECK(bytes != nullptr && std::string(bytes->begin(), bytes->end()) == "rt.listener resource");
	CHECK(host.rt->resource.Resolve("data/global/d2rloader/rt.provider/hello.txt") != nullptr);
	host.core->UnloadLoadedPlugins();
	CHECK(host.rt->resource.Resolve("data/global/d2rloader/rt.listener/hello.txt") == nullptr);
	CHECK_EQ(host.rt->resource.EntryCount(), size_t {0});
}

void SharedEvents() {
	Game game("shared_events");
	game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	game.Put(RUNTIME_FIXTURE_DLL_consumer, L"consumer.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK(HasRecord("ui-register:rt.listener:0"));
	const bool consumed = host.rt->sharedEvent.DispatchUiMessage("Panel", "Open", nullptr, 1, 2,
	                                                             D2RL::SharedEvents::CharacterHardcoreMode::Unknown);
	CHECK(!consumed);
	CHECK(HasRecord("ui:rt.listener:Panel:Open"));
	CHECK(HasRecord("ui:rt.consumer:Panel:Open"));
	CHECK_EQ(host.rt->sharedEvent.RegistrationCount(), size_t {2});
	host.core->UnloadLoadedPlugins();
	CHECK_EQ(host.rt->sharedEvent.RegistrationCount(), size_t {0});
}

void Threads() {
	Game       game("threads");
	const auto module = game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	Host       host;
	host.core->LoadStartupPlugins(game.settings);
	// Queued from the load callback: the owner is not published yet.
	CHECK(HasRecord("thread-load:rt.listener:4"));
	const auto queue = Export<QueueFn>(module, "RuntimeFixtureQueueUi");
	CHECK_EQ(queue(), 0u);
	CHECK_EQ(queue(), 0u);
	host.queues.drain(openloader::internal::ThreadRole::Ui);
	CHECK_EQ(RecordsMatching("task:rt.listener:1").size(), size_t {2});
	CHECK_EQ(queue(), 0u);
	host.core->UnloadLoadedPlugins();
	CHECK_EQ(host.rt->thread.PendingUi(), size_t {0});
}

void Localization() {
	Game       game("localization");
	const auto module = game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	Host       host;
	host.game.byKey["rt.listener:Greeting"] = "Hello";
	host.game.byKey["d2r:Gold"]             = "Gold";
	host.core->LoadStartupPlugins(game.settings);
	const auto get = Export<StringFn>(module, "RuntimeFixtureString");
	char       out[16] {};
	CHECK_EQ(get("Greeting", out, sizeof(out)), 0u);
	CHECK_EQ(std::string(out), std::string("Hello"));
	CHECK_EQ(get("d2r:Gold", out, sizeof(out)), 0u);
	CHECK_EQ(get("Greeting", out, 2), 4u);
	CHECK(HasRecord("string:rt.listener:Greeting:4:6"));
	CHECK_EQ(get("Missing", out, sizeof(out)), 3u);
}

void Communication() {
	Game       game("communication");
	const auto consumer = game.Put(RUNTIME_FIXTURE_DLL_consumer, L"consumer.dll");
	const auto provider = game.Put(RUNTIME_FIXTURE_DLL_provider, L"provider.dll");
	Host       host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK(HasRecord("publish:rt.provider:0"));
	CHECK(HasRecord("subscribe:rt.consumer:0"));
	CHECK_EQ(Export<AcquireFn>(consumer, "RuntimeFixtureAcquire")(), 0u);
	CHECK(HasRecord("acquire:rt.consumer:0:5"));
	CHECK_EQ(Export<PublishFn>(provider, "RuntimeFixturePublishEvent")("hi"), 0u);
	CHECK(HasRecord("event:rt.consumer:rt.provider:ping:hi"));
	// The consumer loaded first, but holds the provider's service, so the
	// dependency source makes it unload first.
	CHECK(host.core->Options().dependencies == &host.rt->communication);
	openloader::test::ClearRecords();
	host.core->UnloadLoadedPlugins();
	CHECK((RecordsMatching("unload:") == std::vector<std::string> {"unload:rt.consumer:0", "unload:rt.provider:0"}));
	CHECK_EQ(host.rt->communication.PublicationCount(), size_t {0});
	CHECK_EQ(host.rt->communication.AcquisitionCount(), size_t {0});
	CHECK_EQ(host.rt->communication.SubscriptionCount(), size_t {0});
}

void CallbackFaults() {
	Game       game("callback_faults");
	const auto provider = game.Put(RUNTIME_FIXTURE_DLL_provider, L"provider.dll");
	game.Put(RUNTIME_FIXTURE_DLL_faulty, L"faulty.dll");
	game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK(host.State("rt.faulty") == OwnerState::Published);

	// A listener fault quiesces the plugin; the others still run.
	host.rt->sharedEvent.DispatchUiMessage("Panel", "Open", nullptr, 1, 2, D2RL::SharedEvents::CharacterHardcoreMode::Unknown);
	CHECK(HasRecord("ui:rt.faulty:Panel:Open"));
	CHECK(HasRecord("ui:rt.listener:Panel:Open"));
	CHECK(host.State("rt.faulty") == OwnerState::Quiesced);
	CHECK(!host.fatal);
	openloader::test::ClearRecords();
	host.rt->lifecycle.DispatchDataTablesLoaded();
	CHECK(FindRecord("tables:rt.faulty") < 0);
	CHECK(HasRecord("tables:rt.listener:1"));
	// The quiesced subscriber gets no events.
	CHECK_EQ(Export<PublishFn>(provider, "RuntimeFixturePublishEvent")("x"), 0u);
	CHECK(FindRecord("event:rt.faulty") < 0);
	host.core->UnloadLoadedPlugins();
	CHECK(HasRecord("unload:rt.faulty:0"));
}

void EventFault() {
	Game       game("event_fault");
	const auto provider = game.Put(RUNTIME_FIXTURE_DLL_provider, L"provider.dll");
	game.Put(RUNTIME_FIXTURE_DLL_faulty, L"faulty.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	// An inter-plugin event fault is reported back to the publisher.
	CHECK_EQ(Export<PublishFn>(provider, "RuntimeFixturePublishEvent")("x"),
	         static_cast<uint32_t>(D2RL::PluginCommunication::Result::CallbackFault));
	CHECK(HasRecord("event:rt.faulty:rt.provider:ping:x"));
	CHECK(host.State("rt.faulty") == OwnerState::Quiesced);
	CHECK(host.State("rt.provider") == OwnerState::Published);
}

void OwnerTeardown() {
	Game       game("owner_teardown");
	const auto listener = game.Put(RUNTIME_FIXTURE_DLL_listener, L"listener.dll");
	const auto consumer = game.Put(RUNTIME_FIXTURE_DLL_consumer, L"consumer.dll");
	game.Put(RUNTIME_FIXTURE_DLL_provider, L"provider.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(Export<AcquireFn>(consumer, "RuntimeFixtureAcquire")(), 0u);
	CHECK_EQ(Export<QueueFn>(listener, "RuntimeFixtureQueueUi")(), 0u);
	CHECK(host.rt->lifecycle.RegistrationCount() > 0);
	CHECK(host.rt->sharedEvent.RegistrationCount() > 0);
	CHECK(host.rt->resource.EntryCount() > 0);
	CHECK(host.rt->communication.PublicationCount() > 0);
	CHECK(host.rt->communication.SubscriptionCount() > 0);
	CHECK_EQ(host.rt->thread.PendingUi(), size_t {1});

	host.core->UnloadLoadedPlugins();
	CHECK_EQ(host.rt->lifecycle.RegistrationCount(), size_t {0});
	CHECK_EQ(host.rt->sharedEvent.RegistrationCount(), size_t {0});
	CHECK_EQ(host.rt->resource.EntryCount(), size_t {0});
	CHECK_EQ(host.rt->thread.PendingUi(), size_t {0});
	CHECK_EQ(host.rt->communication.PublicationCount(), size_t {0});
	CHECK_EQ(host.rt->communication.AcquisitionCount(), size_t {0});
	CHECK_EQ(host.rt->communication.SubscriptionCount(), size_t {0});
	// The discarded task never ran.
	CHECK(FindRecord("task:") < 0);
	// Dispatch after teardown reaches nobody.
	openloader::test::ClearRecords();
	host.rt->lifecycle.DispatchDataTablesLoaded();
	host.rt->sharedEvent.DispatchUiMessage("Panel", "Open", nullptr, 0, 0, D2RL::SharedEvents::CharacterHardcoreMode::Unknown);
	host.queues.drain(openloader::internal::ThreadRole::Ui);
	CHECK(Records().empty());
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 2) {
		std::fprintf(stderr, "usage: ol_runtime_plugin_tests <scenario>\n");
		return 2;
	}
	const std::map<std::string, std::function<void()>> scenarios {
		{"queries", Queries},
		{"lifecycle", Lifecycle},
		{"resources", Resources},
		{"shared_events", SharedEvents},
		{"threads", Threads},
		{"localization", Localization},
		{"communication", Communication},
		{"callback_faults", CallbackFaults},
		{"event_fault", EventFault},
		{"owner_teardown", OwnerTeardown},
	};
	const auto scenario = scenarios.find(argv[1]);
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "unknown scenario '%s'\n", argv[1]);
		return 2;
	}
	try {
		scenario->second();
	} catch (const std::exception& error) {
		std::fprintf(stderr, "uncaught exception: %s\n", error.what());
		return 1;
	}
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
