// Unit tests for the runtime services, driven through their plugin tables with
// owners registered straight in the core's owner registry and a fake game.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/compat/lifecycle_v2.hpp>
#include <openloader/core/core.h>
#include <openloader/core/crash_dump.h>
#include <openloader/runtime/runtime_services.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "test_support.h"
#include "seam_fakes.h"

using namespace openloader::core;
using namespace openloader::runtime;
using D2RL::ServiceId;
using D2RL::ServiceQueryResult;

namespace {

struct CaptureLog final : LogSink {
	std::mutex               mutex;
	std::vector<std::string> lines;
	void Write(LogLevel, std::string_view message) noexcept override {
		std::lock_guard lock(mutex);
		lines.emplace_back(message);
	}
	bool Has(std::string_view text) {
		std::lock_guard lock(mutex);
		for (const auto& line : lines) {
			if (line.find(text) != std::string::npos) {
				return true;
			}
		}
		return false;
	}
};

struct FakeGame final : GameHooks {
	std::map<uint32_t, std::string>    byId;
	std::map<std::string, std::string> byKey;
	bool                               controller = false;
	uint32_t                           platform   = 0;
	bool                               refreshOk  = true;
	int                                refreshes  = 0;
	int                                removals   = 0;
	GameplaySnapshot                   gameplay;

	const char* StringById(uint32_t id) noexcept override {
		const auto it = byId.find(id);
		return it != byId.end() ? it->second.c_str() : nullptr;
	}
	const char* StringByKey(std::string_view key) noexcept override {
		const auto it = byKey.find(std::string(key));
		return it != byKey.end() ? it->second.c_str() : nullptr;
	}
	bool     UseControllerStrings() noexcept override { return controller; }
	uint32_t ControllerPlatform() noexcept override { return platform; }
	bool     RefreshStrings() noexcept override {
		++refreshes;
		return refreshOk;
	}
	void RefreshStringsAfterRemoval() noexcept override { ++removals; }
	D2RL::ItemHandle ItemHandleFor(const OwnerKey& owner, const void* item) noexcept override {
		return reinterpret_cast<uintptr_t>(item) + owner.generation;
	}
	GameplaySnapshot ReadGameplay() noexcept override { return gameplay; }
};

// What the dump helper would have been asked to dump, read from this process while the faulting thread waits.
struct DumpRequest {
	bool          hasException = false;
	unsigned long code         = 0;
	uintptr_t     address      = 0;
	unsigned long threadId     = 0;
};
std::vector<DumpRequest> g_dumpRequests;

void* RecordingSpawn(const DumpTarget& request, const std::filesystem::path&) {
	DumpRequest seen;
	seen.threadId = request.threadId;
	if (request.exceptionPointers != 0) {
		const auto* pointers = reinterpret_cast<const EXCEPTION_POINTERS*>(request.exceptionPointers);
		seen.hasException    = true;
		seen.code            = pointers->ExceptionRecord->ExceptionCode;
		seen.address         = reinterpret_cast<uintptr_t>(pointers->ExceptionRecord->ExceptionAddress);
	}
	g_dumpRequests.push_back(seen);
	return CreateEventW(nullptr, TRUE, TRUE, nullptr); // a helper that has already finished
}

void NoEnd() {}

struct Env {
	CaptureLog            log;
	FakeGame              game;
	openloader::fake::ThreadQueues queues;
	std::unique_ptr<Core> core;
	RuntimeServices*      rt = nullptr;
	bool                  fatal      = false;

	// `realFatalPath`: the default gameplay-fault path runs, with the dump helper's spawn and the process end replaced
	// (RecordingSpawn, NoEnd) so a test can read the request it would have sent.
	explicit Env(bool realFatalPath = false) {
		CoreOptions options;
		options.log = &log;
		options.isInGameplay = [this] { return rt != nullptr && rt->lifecycle.InActiveGame(); };
		if (realFatalPath) {
			options.crashDump.helperPath = L"unused-helper.exe";
			options.crashDump.timeout    = std::chrono::seconds(30);
			options.crashDump.spawn      = &RecordingSpawn;
			options.crashDump.endProcess = &NoEnd;
		} else {
			options.fatalFault = [this] { fatal = true; };
		}
		core        = std::make_unique<Core>(options);
		rt          = ActiveRuntimeServices();
		CHECK(rt != nullptr);
		rt->SetGameHooks(&game);
		rt->thread.Attach(&queues);
	}
	template <typename T>
	const T* Table(ServiceId id, uint32_t version, const D2RL::PluginContext* context) {
		const void* table = nullptr;
		CHECK(core->Services().Query(context, id, version, &table) == ServiceQueryResult::Success);
		return static_cast<const T*>(table);
	}
};

struct Owner {
	D2RL::PluginContext context {};
	std::string         id;
	OwnerKey            key;
	Env&                env;

	Owner(Env& e, const char* pluginId, D2RL::LoadScope scope = D2RL::LoadScope::Mod) : id(pluginId), env(e) {
		context.contextSize = sizeof(context);
		context.pluginId    = id.c_str();
		context.loadScope   = scope;
		const auto registered = env.core->Owners().Register(&context);
		CHECK(registered.has_value());
		key = *registered;
	}
	void Publish() { CHECK(env.core->Owners().Publish(key)); }
	void Unload() {
		CHECK(env.core->Owners().Drain(key));
		CHECK(env.core->Owners().Finalize(key));
	}
	OwnerState State() const { return env.core->Owners().Find(&context)->state; }
	const D2RL::PluginContext* operator&() const { return &context; }
};

int g_failures = 0;

// --- tables -----------------------------------------------------------------

void Tables() {
	Env   env;
	Owner owner(env, "tables.alpha");
	struct Expect {
		ServiceId id;
		uint32_t  version;
		uint32_t  size;
		size_t    slots;
	};
	const Expect expected[] = {
		{ServiceId::Lifecycle, 1, 0x38, 6},
		{ServiceId::Lifecycle, 2, 0x58, 10},
		{ServiceId::Resource, 1, 0x20, 3},
		{ServiceId::SharedEvent, 1, 0x28, 4},
		{ServiceId::Thread, 1, 0x18, 2},
		{ServiceId::Localization, 2, 0x18, 2},
		{ServiceId::PluginCommunication, 1, 0x38, 6},
	};
	for (const auto& e : expected) {
		const void* table = nullptr;
		CHECK(env.core->Services().Query(&owner.context, e.id, e.version, &table) == ServiceQueryResult::Success);
		const auto* header = static_cast<const uint32_t*>(table);
		CHECK_EQ(header[0], e.size);
		CHECK_EQ(header[1], e.version);
		const auto* slots = reinterpret_cast<const void* const*>(static_cast<const uint8_t*>(table) + 8);
		for (size_t i = 0; i < e.slots; ++i) {
			CHECK(slots[i] != nullptr);
		}
		if (e.id == ServiceId::Lifecycle) {
			const uint32_t unsupportedVersion = e.version == 1 ? 0u : 3u;
			CHECK(env.core->Services().Query(&owner.context, e.id, unsupportedVersion, &table)
			      == ServiceQueryResult::UnsupportedVersion);
			CHECK(table == nullptr);
		} else {
			CHECK(env.core->Services().Query(&owner.context, e.id, e.version + 1, &table)
			      == ServiceQueryResult::UnsupportedVersion);
		}
	}
	CHECK(env.core->Options().dependencies == &env.rt->communication);
}

// --- lifecycle --------------------------------------------------------------

namespace L = D2RL::Lifecycle;

struct LifecycleLog {
	std::vector<std::string> lines;
};

void __cdecl OnTables(const D2RL::PluginContext* context, const L::DataTablesLoadedEvent* event, void* userData) noexcept {
	static_cast<LifecycleLog*>(userData)->lines.push_back(std::string("tables:") + context->pluginId + ":"
	                                                      + std::to_string(event->revision) + ":" + std::to_string(event->structSize));
}

void __cdecl OnGameplay(const D2RL::PluginContext*, const L::GameplayEvent* event, void* userData) noexcept {
	char line[128];
	std::snprintf(line, sizeof(line), "gp:%u:%u:%llu:%d:%d:%u:%u", static_cast<uint32_t>(event->kind), event->playerId,
	              static_cast<unsigned long long>(event->sessionGeneration), event->previousValue, event->currentValue,
	              event->difficulty, event->questRecordId);
	static_cast<LifecycleLog*>(userData)->lines.push_back(line);
}

void __cdecl OnDeath(const D2RL::PluginContext*, const L::MonsterDeathEvent* event, void* userData) noexcept {
	static_cast<LifecycleLog*>(userData)->lines.push_back("death:" + std::to_string(event->monster.id) + ":"
	                                                      + std::to_string(event->levelId));
}

void __cdecl OnTablesCrash(const D2RL::PluginContext*, const L::DataTablesLoadedEvent*, void*) noexcept {
	*static_cast<volatile int*>(nullptr) = 1;
}

struct FlagProbe {
	Env*              env = nullptr;
	std::vector<bool> seen;
};

void __cdecl OnGameplayFlagProbe(const D2RL::PluginContext*, const L::GameplayEvent*, void* userData) noexcept {
	auto* probe = static_cast<FlagProbe*>(userData);
	probe->seen.push_back(probe->env->rt->lifecycle.InActiveGame());
}

void __cdecl OnGameplayCrash(const D2RL::PluginContext*, const L::GameplayEvent*, void*) noexcept {
	*static_cast<volatile int*>(nullptr) = 1;
}

void __cdecl OnDeathCrash(const D2RL::PluginContext*, const L::MonsterDeathEvent*, void*) noexcept {
	*static_cast<volatile int*>(nullptr) = 1;
}

constexpr unsigned long kSecondFaultCode = 0xE0D2F002;

void __cdecl OnDeathRaise(const D2RL::PluginContext*, const L::MonsterDeathEvent*, void*) noexcept {
	RaiseException(kSecondFaultCode, 0, 0, nullptr);
}

struct SelfRemove {
	const D2RL::LifecycleService* table   = nullptr;
	const D2RL::PluginContext*    context = nullptr;
	L::ListenerHandle             handle  = 0;
	L::Result                     result  = L::Result::Busy;
};

void __cdecl OnTablesSelfRemove(const D2RL::PluginContext*, const L::DataTablesLoadedEvent*, void* userData) noexcept {
	auto* self   = static_cast<SelfRemove*>(userData);
	self->result = self->table->unregisterDataTablesLoadedListener(self->context, self->handle);
}

void Lifecycle() {
	Env          env;
	Owner        alpha(env, "life.alpha");
	Owner        beta(env, "life.beta");
	const auto*  table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &alpha.context);
	LifecycleLog log;

	L::DataTablesLoadedListener tables {L::DataTablesLoadedListenerSize, 0, OnTables, &log};
	L::ListenerHandle           handle = 99;
	CHECK(table->registerDataTablesLoadedListener(nullptr, &tables, &handle) == L::Result::InvalidArgument);
	CHECK_EQ(handle, 99ull);
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &tables, nullptr) == L::Result::InvalidArgument);
	auto shortListener       = tables;
	shortListener.structSize = 0x17;
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &shortListener, &handle) == L::Result::InvalidArgument);
	CHECK_EQ(handle, 0ull);
	auto flagged  = tables;
	flagged.flags = 1;
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &flagged, &handle) == L::Result::Unsupported);
	auto noCallback     = tables;
	noCallback.callback = nullptr;
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &noCallback, &handle) == L::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(table->registerDataTablesLoadedListener(&stranger, &tables, &handle) == L::Result::OwnerInactive);

	L::ListenerHandle first = 0;
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &tables, &first) == L::Result::Success);
	CHECK_EQ(first, 1ull);

	L::GameplayEventListener gameplay {L::GameplayEventListenerSize, 0, L::GameplayEventKind::LevelChanged, 0, OnGameplay, &log};
	auto badKind = gameplay;
	badKind.kind = static_cast<L::GameplayEventKind>(9);
	CHECK(table->registerGameplayEventListener(&alpha.context, &badKind, &handle) == L::Result::Unsupported);
	auto reserved     = gameplay;
	reserved.reserved = 1;
	CHECK(table->registerGameplayEventListener(&alpha.context, &reserved, &handle) == L::Result::Unsupported);
	auto shortGameplay       = gameplay;
	shortGameplay.structSize = 0x1f;
	CHECK(table->registerGameplayEventListener(&alpha.context, &shortGameplay, &handle) == L::Result::InvalidArgument);
	std::vector<L::ListenerHandle> gameplayHandles;
	for (uint32_t kind = 1; kind <= 8; ++kind) {
		auto listener = gameplay;
		listener.kind = static_cast<L::GameplayEventKind>(kind);
		CHECK(table->registerGameplayEventListener(&alpha.context, &listener, &handle) == L::Result::Success);
		gameplayHandles.push_back(handle);
	}
	// One counter across kinds.
	CHECK_EQ(gameplayHandles.front(), 2ull);

	L::MonsterDeathListener death {L::MonsterDeathListenerSize, 0, OnDeath, &log};
	L::ListenerHandle       deathHandle = 0;
	CHECK(table->registerMonsterDeathListener(&alpha.context, &death, &deathHandle) == L::Result::Success);

	// Unregister checks.
	CHECK(table->unregisterDataTablesLoadedListener(&alpha.context, 0) == L::Result::InvalidArgument);
	CHECK(table->unregisterDataTablesLoadedListener(&alpha.context, 999) == L::Result::NotFound);
	CHECK(table->unregisterGameplayEventListener(&alpha.context, first) == L::Result::NotFound);
	CHECK(table->unregisterDataTablesLoadedListener(&beta.context, first) == L::Result::OwnerMismatch);
	CHECK(table->unregisterDataTablesLoadedListener(&stranger, first) == L::Result::OwnerInactive);

	// Staged listeners do not run before publication.
	env.rt->lifecycle.DispatchDataTablesLoaded();
	CHECK(log.lines.empty());
	CHECK_EQ(env.rt->lifecycle.DataTablesRevision(), 1ull);
	alpha.Publish();
	// Registration is for the load callback only.
	CHECK(table->registerDataTablesLoadedListener(&alpha.context, &tables, &handle) == L::Result::Busy);
	env.rt->lifecycle.DispatchDataTablesLoaded();
	CHECK((log.lines == std::vector<std::string> {"tables:life.alpha:2:16"}));
	CHECK(env.rt->lifecycle.DataTablesReady());

	// Gameplay poll.
	log.lines.clear();
	GameplaySnapshot snapshot;
	snapshot.game = 0x10;
	env.rt->lifecycle.PollGameplay(snapshot);
	CHECK((log.lines == std::vector<std::string> {"gp:1:4294967295:2:0:0:0:0"})); // GameJoined, no player yet
	log.lines.clear();
	snapshot.hasPlayer      = true;
	snapshot.playerId       = 7;
	snapshot.act            = 0;
	snapshot.level          = 1;
	snapshot.characterLevel = 1;
	snapshot.mode           = 1;
	snapshot.quests[0][3]   = QuestPrimaryGoalDone; // baseline, not reported
	env.rt->lifecycle.PollGameplay(snapshot);
	snapshot.level          = 2;
	snapshot.act            = 1;
	snapshot.characterLevel = 2;
	snapshot.quests[1][5]   = QuestPrimaryGoalDone;
	snapshot.mode           = 0;
	env.rt->lifecycle.PollGameplay(snapshot);
	snapshot.mode = 1;
	env.rt->lifecycle.PollGameplay(snapshot);
	snapshot.game = 0;
	env.rt->lifecycle.PollGameplay(snapshot);
	const std::vector<std::string> expected {
		"gp:3:7:2:0:0:0:0",  // LocalPlayerReady
		"gp:4:7:2:-1:0:0:0", // ActChanged initial
		"gp:5:7:2:-1:1:0:0", // LevelChanged initial
		"gp:4:7:2:0:1:0:0",
		"gp:5:7:2:1:2:0:0",
		"gp:7:7:2:1:2:0:0",
		"gp:8:7:2:0:0:1:5",
		"gp:6:7:2:0:0:0:0",  // resurrected
		"gp:2:7:2:0:0:0:0",  // GameLeft, old session
	};
	if (log.lines != expected) {
		for (const auto& line : log.lines) {
			std::printf("  got %s\n", line.c_str());
		}
	}
	CHECK_EQ(log.lines.size(), expected.size());
	CHECK(log.lines == expected);
	CHECK_EQ(env.rt->lifecycle.SessionGeneration(), 3ull);

	log.lines.clear();
	L::MonsterDeathEvent deathEvent {};
	deathEvent.monster = {L::UnitType::Monster, 42, 5, 0};
	deathEvent.levelId = -1;
	env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
	CHECK((log.lines == std::vector<std::string> {"death:42:-1"}));

	// Unregister while active; removal from inside the callback.
	CHECK(table->unregisterDataTablesLoadedListener(&alpha.context, first) == L::Result::Success);
	CHECK(table->unregisterDataTablesLoadedListener(&alpha.context, first) == L::Result::NotFound);

	Owner      gamma(env, "life.gamma");
	SelfRemove self {table, &gamma.context};
	L::DataTablesLoadedListener selfListener {L::DataTablesLoadedListenerSize, 0, OnTablesSelfRemove, &self};
	CHECK(table->registerDataTablesLoadedListener(&gamma.context, &selfListener, &self.handle) == L::Result::Success);
	L::DataTablesLoadedListener crash {L::DataTablesLoadedListenerSize, 0, OnTablesCrash, nullptr};
	CHECK(table->registerDataTablesLoadedListener(&gamma.context, &crash, &handle) == L::Result::Success);
	L::DataTablesLoadedListener after {L::DataTablesLoadedListenerSize, 0, OnTables, &log};
	CHECK(table->registerDataTablesLoadedListener(&gamma.context, &after, &handle) == L::Result::Success);
	gamma.Publish();
	log.lines.clear();
	env.rt->lifecycle.DispatchDataTablesLoaded();
	CHECK(self.result == L::Result::Success);
	CHECK(env.log.Has("Plugin 'life.gamma' data-tables-loaded listener raised a structured exception."));
	// The fault quiesces gamma, so its later listener is skipped.
	CHECK(log.lines.empty());
	CHECK(gamma.State() == OwnerState::Quiesced);

	// Quiesce stops dispatch; finalize erases.
	CHECK(env.rt->lifecycle.RegistrationCount(alpha.key) == 9);
	CHECK(env.core->Owners().QuiescePublished(alpha.key));
	log.lines.clear();
	env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
	CHECK(log.lines.empty());
	// Removal still works while the owner is tearing down.
	CHECK(table->unregisterMonsterDeathListener(&alpha.context, deathHandle) == L::Result::Success);
	alpha.Unload();
	CHECK_EQ(env.rt->lifecycle.RegistrationCount(alpha.key), size_t {0});
	CHECK(table->unregisterGameplayEventListener(&alpha.context, gameplayHandles[0]) == L::Result::OwnerInactive);
}

// A monster-death listener that faults. Outside gameplay the plugin is stopped and the game
// carries on; during gameplay the fatal path (a local dump and the end of the process) runs.
void MonsterDeathFault() {
	L::MonsterDeathEvent deathEvent {};
	deathEvent.monster = {L::UnitType::Monster, 42, 5, 0};
	deathEvent.levelId = -1;
	{
		Env          env;
		Owner        faulty(env, "death.faulty");
		Owner        healthy(env, "death.healthy");
		const auto*  table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &faulty.context);
		LifecycleLog log;
		L::ListenerHandle handle = 0;
		L::MonsterDeathListener crash {L::MonsterDeathListenerSize, 0, OnDeathCrash, nullptr};
		CHECK(table->registerMonsterDeathListener(&faulty.context, &crash, &handle) == L::Result::Success);
		L::MonsterDeathListener ok {L::MonsterDeathListenerSize, 0, OnDeath, &log};
		CHECK(table->registerMonsterDeathListener(&healthy.context, &ok, &handle) == L::Result::Success);
		faulty.Publish();
		healthy.Publish();

		env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
		CHECK(!env.fatal);
		CHECK(env.log.Has("Plugin 'death.faulty' monster-death listener raised a structured exception."));
		CHECK(faulty.State() == OwnerState::Quiesced);
		CHECK(healthy.State() == OwnerState::Published);
		CHECK((log.lines == std::vector<std::string> {"death:42:-1"}));

		// The stopped plugin is skipped from now on; the other listener still runs.
		log.lines.clear();
		env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
		CHECK(!env.fatal);
		CHECK((log.lines == std::vector<std::string> {"death:42:-1"}));
	}
	{
		Env          env;
		Owner        faulty(env, "death.fatal");
		const auto*  table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &faulty.context);
		L::ListenerHandle handle = 0;
		L::MonsterDeathListener crash {L::MonsterDeathListenerSize, 0, OnDeathCrash, nullptr};
		CHECK(table->registerMonsterDeathListener(&faulty.context, &crash, &handle) == L::Result::Success);
		faulty.Publish();

		// A game is active: the fault takes the fatal path, which here is only recorded.
		env.rt->lifecycle.OnGameCreate(1);
		CHECK(env.rt->lifecycle.InActiveGame());
		env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
		CHECK(env.fatal);
		CHECK(env.log.Has("A plugin faulted during gameplay; writing a local crash dump"));

		env.rt->lifecycle.OnGameDestroy(1);
		CHECK(!env.rt->lifecycle.InActiveGame());
	}
}

// The dump request of a gameplay fault describes that fault: an earlier fault on the same thread, which the dump
// helper was also asked about, leaves nothing behind that the next one could be mistaken for.
void FatalDumpCarriesOwnFault() {
	L::MonsterDeathEvent deathEvent {};
	deathEvent.monster = {L::UnitType::Monster, 42, 5, 0};
	deathEvent.levelId = -1;
	Env         env(true);
	Owner       first(env, "dump.first");
	Owner       second(env, "dump.second");
	const auto* firstTable  = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &first.context);
	const auto* secondTable = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &second.context);
	L::ListenerHandle       handle = 0;
	L::MonsterDeathListener access {L::MonsterDeathListenerSize, 0, OnDeathCrash, nullptr};
	L::MonsterDeathListener raise {L::MonsterDeathListenerSize, 0, OnDeathRaise, nullptr};
	CHECK(firstTable->registerMonsterDeathListener(&first.context, &access, &handle) == L::Result::Success);
	CHECK(secondTable->registerMonsterDeathListener(&second.context, &raise, &handle) == L::Result::Success);
	first.Publish();
	second.Publish();

	g_dumpRequests.clear();
	env.rt->lifecycle.OnGameCreate(1);
	env.rt->lifecycle.DispatchMonsterDeath(deathEvent);
	CHECK_EQ(g_dumpRequests.size(), size_t {2});
	if (g_dumpRequests.size() == 2) {
		const DumpRequest& a = g_dumpRequests[0];
		const DumpRequest& b = g_dumpRequests[1];
		CHECK(a.hasException && b.hasException);
		CHECK_EQ(a.code, static_cast<unsigned long>(EXCEPTION_ACCESS_VIOLATION));
		// The second request is the second fault's code and address, not the first's.
		CHECK_EQ(b.code, kSecondFaultCode);
		CHECK(a.address != 0 && b.address != 0 && a.address != b.address);
		CHECK_EQ(a.threadId, GetCurrentThreadId());
		CHECK_EQ(b.threadId, GetCurrentThreadId());
	}
	env.rt->lifecycle.OnGameDestroy(1);
}

// The gameplay window opens before the GameJoined listeners and closes after the GameLeft listeners.
void GameplayFaultWindow() {
	{
		Env         env;
		Owner       alpha(env, "window.probe");
		const auto* table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &alpha.context);
		FlagProbe   probe;
		probe.env = &env;
		L::ListenerHandle handle = 0;
		for (auto kind : {L::GameplayEventKind::GameJoined, L::GameplayEventKind::GameLeft}) {
			L::GameplayEventListener listener {L::GameplayEventListenerSize, 0, kind, 0, OnGameplayFlagProbe, &probe};
			CHECK(table->registerGameplayEventListener(&alpha.context, &listener, &handle) == L::Result::Success);
		}
		alpha.Publish();
		CHECK(!env.rt->lifecycle.InActiveGame());
		env.rt->lifecycle.OnGameCreate(1);
		CHECK((probe.seen == std::vector<bool> {true}));
		env.rt->lifecycle.OnGameDestroy(1);
		CHECK((probe.seen == std::vector<bool> {true, true}));
		CHECK(!env.rt->lifecycle.InActiveGame());
	}
	for (auto kind : {L::GameplayEventKind::GameJoined, L::GameplayEventKind::GameLeft}) {
		Env         env;
		Owner       alpha(env, "window.fault");
		const auto* table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &alpha.context);
		L::ListenerHandle handle = 0;
		L::GameplayEventListener crash {L::GameplayEventListenerSize, 0, kind, 0, OnGameplayCrash, nullptr};
		CHECK(table->registerGameplayEventListener(&alpha.context, &crash, &handle) == L::Result::Success);
		alpha.Publish();
		env.rt->lifecycle.OnGameCreate(1);
		CHECK_EQ(env.fatal, kind == L::GameplayEventKind::GameJoined);
		env.fatal = false;
		env.rt->lifecycle.OnGameDestroy(1);
		CHECK_EQ(env.fatal, kind == L::GameplayEventKind::GameLeft);
	}
	// Shutdown ends the window even when no game-destroy came.
	Env env;
	env.rt->lifecycle.OnGameCreate(1);
	CHECK(env.rt->lifecycle.InActiveGame());
	env.rt->lifecycle.Shutdown();
	CHECK(!env.rt->lifecycle.InActiveGame());
}

void GameplayJoin() {
	Env          env;
	Owner        alpha(env, "life.join");
	const auto*  table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &alpha.context);
	LifecycleLog log;
	L::ListenerHandle handle = 0;
	for (auto kind : {L::GameplayEventKind::GameJoined, L::GameplayEventKind::GameLeft}) {
		L::GameplayEventListener listener {L::GameplayEventListenerSize, 0, kind, 0, OnGameplay, &log};
		CHECK(table->registerGameplayEventListener(&alpha.context, &listener, &handle) == L::Result::Success);
	}
	alpha.Publish();
	GameplaySnapshot snapshot;
	snapshot.game = 0x20;
	env.game.gameplay = snapshot;
	env.rt->lifecycle.PollGameplay(env.game.ReadGameplay());
	env.rt->lifecycle.PollGameplay(env.game.ReadGameplay()); // no change, no event
	snapshot.game = 0x30;
	env.rt->lifecycle.PollGameplay(snapshot);
	CHECK((log.lines == std::vector<std::string> {"gp:1:4294967295:2:0:0:0:0", "gp:2:4294967295:2:0:0:0:0",
	                                              "gp:1:4294967295:3:0:0:0:0"}));
}

// Records every gameplay event with the in-game flag its listener saw; `hook` runs inside the listener.
struct GameplayRecorder {
	Env*                                          env = nullptr;
	std::vector<std::string>                      lines;
	std::vector<bool>                             inGame;
	std::function<void(const L::GameplayEvent&)> hook;

	void Expect(const std::vector<std::string>& expected) {
		if (lines != expected) {
			for (const auto& line : lines) {
				std::printf("  got %s\n", line.c_str());
			}
		}
		CHECK(lines == expected);
		lines.clear();
		inGame.clear();
	}
};

void __cdecl OnGameplayRecord(const D2RL::PluginContext*, const L::GameplayEvent* event, void* userData) noexcept {
	auto* recorder = static_cast<GameplayRecorder*>(userData);
	char  line[128];
	std::snprintf(line, sizeof(line), "gp:%u:%u:%llu:%d:%d:%u:%u", static_cast<uint32_t>(event->kind), event->playerId,
	              static_cast<unsigned long long>(event->sessionGeneration), event->previousValue, event->currentValue,
	              event->difficulty, event->questRecordId);
	recorder->lines.push_back(line);
	recorder->inGame.push_back(recorder->env->rt->lifecycle.InActiveGame());
	if (recorder->hook) {
		recorder->hook(*event);
	}
}

void ListenToAllGameplay(Env& env, Owner& owner, GameplayRecorder& recorder) {
	recorder.env      = &env;
	const auto* table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &owner.context);
	for (uint32_t kind = 1; kind <= 8; ++kind) {
		L::GameplayEventListener listener {L::GameplayEventListenerSize, 0, static_cast<L::GameplayEventKind>(kind), 0,
		                                   OnGameplayRecord, &recorder};
		L::ListenerHandle handle = 0;
		CHECK(table->registerGameplayEventListener(&owner.context, &listener, &handle) == L::Result::Success);
	}
	owner.Publish();
}

GameplaySnapshot InGame(uintptr_t game, uint32_t player, int32_t act, int32_t level, int32_t characterLevel = 1) {
	GameplaySnapshot snapshot;
	snapshot.game           = game;
	snapshot.hasPlayer      = true;
	snapshot.playerId       = player;
	snapshot.act            = act;
	snapshot.level          = level;
	snapshot.characterLevel = characterLevel;
	snapshot.mode           = 1;
	return snapshot;
}

// A host session and the poll agree on one game: one generation bump, one GameJoined, and the in-game window
// covers both the GameJoined and the GameLeft listeners.
void GameplayHostSession() {
	Env              env;
	Owner            owner(env, "life.host");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	lifecycle.BeginGameSession();
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);
	CHECK(lifecycle.InActiveGame());
	lifecycle.PollGameplay(GameplaySnapshot {}); // client pointer not set yet
	recorder.Expect({});
	GameplaySnapshot snapshot;
	snapshot.game = 0x40;
	lifecycle.PollGameplay(snapshot);
	CHECK((recorder.inGame == std::vector<bool> {true}));
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	CHECK(env.log.Has("OL-LIFECYCLE event=GameJoined tid="));
	CHECK(env.log.Has(" gen=2 player=4294967295 prev=0 curr=0"));

	lifecycle.EndGameSession();
	CHECK(lifecycle.InActiveGame()); // the poll has not seen the leave yet
	lifecycle.PollGameplay(GameplaySnapshot {});
	CHECK((recorder.inGame == std::vector<bool> {true}));
	recorder.Expect({"gp:2:4294967295:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({});
}

// EndGameSession while the client still names the old game: one GameLeft, no rejoin of the stale pointer, and a
// clean join when the host creates a game at the same address.
void GameplayEndBeforeClientClears() {
	Env              env;
	Owner            owner(env, "life.retire");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	lifecycle.BeginGameSession();
	const GameplaySnapshot snapshot = InGame(0x50, 9, 0, 1);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:9:2:0:0:0:0", "gp:4:9:2:-1:0:0:0", "gp:5:9:2:-1:1:0:0"});

	lifecycle.EndGameSession();
	lifecycle.PollGameplay(snapshot);
	CHECK((recorder.inGame == std::vector<bool> {true}));
	recorder.Expect({"gp:2:9:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
	lifecycle.PollGameplay(snapshot);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	CHECK(!lifecycle.InActiveGame());

	lifecycle.BeginGameSession();
	CHECK_EQ(lifecycle.SessionGeneration(), 4ull);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:4:0:0:0:0", "gp:3:9:4:0:0:0:0", "gp:4:9:4:-1:0:0:0", "gp:5:9:4:-1:1:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 4ull);
	lifecycle.EndGameSession();
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({"gp:2:9:4:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
}

// The client clears its game before EndGameSession: one GameLeft, and the later EndGameSession adds none.
void GameplayClientClearsBeforeEnd() {
	Env              env;
	Owner            owner(env, "life.clear");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	lifecycle.BeginGameSession();
	GameplaySnapshot snapshot;
	snapshot.game = 0x60;
	lifecycle.PollGameplay(snapshot);
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:2:4294967295:2:0:0:0:0"});
	CHECK(lifecycle.InActiveGame()); // the host session is still open
	lifecycle.EndGameSession();
	CHECK(!lifecycle.InActiveGame());
	lifecycle.PollGameplay(GameplaySnapshot {});
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({});
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
}

// Save & Exit then re-enter between two polls, with the game at the same address: the old session leaves, the new one
// joins with the host's generation, and the player and quests start over.
void GameplayFastReenter() {
	Env              env;
	Owner            owner(env, "life.reenter");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	lifecycle.BeginGameSession();
	GameplaySnapshot snapshot = InGame(0x70, 5, 0, 1);
	snapshot.quests[0][1]     = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:5:2:0:0:0:0", "gp:4:5:2:-1:0:0:0", "gp:5:5:2:-1:1:0:0"});

	lifecycle.EndGameSession();
	lifecycle.BeginGameSession();
	snapshot.quests[0][2] = QuestPrimaryGoalDone; // completed in the meantime: part of the new baseline
	lifecycle.PollGameplay(snapshot);
	CHECK((recorder.inGame == std::vector<bool> {true, true, true, true, true}));
	recorder.Expect({"gp:2:5:2:0:0:0:0", "gp:1:4294967295:3:0:0:0:0", "gp:3:5:3:0:0:0:0", "gp:4:5:3:-1:0:0:0",
	                 "gp:5:5:3:-1:1:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
	CHECK(lifecycle.InActiveGame());

	snapshot.quests[0][4] = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:8:5:3:0:0:0:4"});
	CHECK(env.log.Has("OL-LIFECYCLE event=QuestCompleted"));
	CHECK(env.log.Has(" gen=3 player=5 prev=0 curr=0 diff=0 quest=4"));
}

// Quests not yet readable when the player appears are baselined on first sight, not reported.
void GameplayDeferredQuestBaseline() {
	Env              env;
	Owner            owner(env, "life.quests");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot snapshot = InGame(0x80, 3, 0, 1);
	snapshot.hasQuests        = {false, false, false};
	snapshot.quests[1][1]     = QuestPrimaryGoalDone; // ignored while hasQuests is false
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:3:2:0:0:0:0", "gp:4:3:2:-1:0:0:0", "gp:5:3:2:-1:1:0:0"});
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});

	snapshot.hasQuests    = {true, true, true};
	snapshot.quests[2][7] = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	snapshot.hasQuests = {false, false, false}; // a frame where the buffers vanish keeps the baseline
	snapshot.quests    = {};
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	snapshot.hasQuests    = {true, true, true};
	snapshot.quests[1][1] = QuestPrimaryGoalDone;
	snapshot.quests[2][7] = QuestPrimaryGoalDone;
	snapshot.quests[2][8] = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:8:3:2:0:0:2:8"});
}

// Each difficulty is baselined when its own buffer first appears and keeps its baseline while that buffer is missing.
void GameplayPerDifficultyQuests() {
	Env              env;
	Owner            owner(env, "life.quests.split");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot snapshot = InGame(0x82, 3, 0, 1);
	snapshot.hasQuests        = {true, false, false};
	snapshot.quests[0][1]     = QuestPrimaryGoalDone;
	snapshot.quests[1][3]     = QuestPrimaryGoalDone; // completed before this difficulty's buffer is readable
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:3:2:0:0:0:0", "gp:4:3:2:-1:0:0:0", "gp:5:3:2:-1:1:0:0"});

	snapshot.hasQuests[1] = true;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});

	snapshot.hasQuests[1] = false;
	snapshot.quests[1]    = {};
	snapshot.quests[0][2] = QuestPrimaryGoalDone; // a readable difficulty still reports while another is missing
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:8:3:2:0:0:0:2"});

	snapshot.hasQuests[1] = true;
	snapshot.quests[1][3] = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});

	snapshot.quests[1][5] = QuestPrimaryGoalDone;
	lifecycle.PollGameplay(snapshot);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:8:3:2:0:0:1:5"});
}

// The poll joins first, then the host creates and ends that same game before the next poll: one GameLeft and no rejoin.
void GameplayPollThenHostCreateAndEnd() {
	Env              env;
	Owner            owner(env, "life.poll.first");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot snapshot;
	snapshot.game = 0x84;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0"});

	lifecycle.BeginGameSession();
	lifecycle.EndGameSession();
	lifecycle.PollGameplay(snapshot);
	CHECK((recorder.inGame == std::vector<bool> {true}));
	recorder.Expect({"gp:2:4294967295:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
	lifecycle.PollGameplay(snapshot);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	CHECK(!lifecycle.InActiveGame());

	lifecycle.BeginGameSession();
	const uint64_t next = lifecycle.SessionGeneration();
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:" + std::to_string(next) + ":0:0:0:0"});
}

// Fresh provider where BeginGameSession + EndGameSession complete before any poll sees the stale client pointer:
// the stale pointer is retired without emitting GameJoined, while a later distinct game or new host session joins.
void GameplayUnobservedHostCreateAndEnd() {
	Env              env;
	Owner            owner(env, "life.unobserved.pair");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	lifecycle.BeginGameSession();
	lifecycle.EndGameSession();
	GameplaySnapshot stale;
	stale.game = 0x85;
	lifecycle.PollGameplay(stale);
	lifecycle.PollGameplay(stale);
	recorder.Expect({});
	CHECK(!lifecycle.InActiveGame());

	// A poll-only joiner with a distinct game pointer still joins cleanly.
	GameplaySnapshot fresh;
	fresh.game = 0x87;
	lifecycle.PollGameplay(fresh);
	CHECK(lifecycle.InActiveGame());
	CHECK_EQ(recorder.lines.size(), size_t {1});
	CHECK(recorder.lines[0].rfind("gp:1:4294967295:", 0) == 0);
	recorder.lines.clear();
	recorder.inGame.clear();

	// Leave and verify a new host session reusing the previously retired pointer joins.
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.lines.clear();
	recorder.inGame.clear();
	lifecycle.BeginGameSession();
	const uint64_t gen = lifecycle.SessionGeneration();
	lifecycle.PollGameplay(stale);
	recorder.Expect({"gp:1:4294967295:" + std::to_string(gen) + ":0:0:0:0"});
	CHECK(lifecycle.InActiveGame());
}

// A host create that lands after the poll already joined the game keeps that game's generation.
void GameplayLateHostCreate() {
	Env              env;
	Owner            owner(env, "life.late.create");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot snapshot = InGame(0x86, 7, 0, 1);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:7:2:0:0:0:0", "gp:4:7:2:-1:0:0:0", "gp:5:7:2:-1:1:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);

	lifecycle.BeginGameSession();
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	snapshot.level = 3;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:5:7:2:1:3:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);

	lifecycle.EndGameSession();
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({"gp:2:7:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
}

// The poll joined without a host create, then the host ends and recreates the game at the same address before the
// next poll: the old game leaves and the new one joins under a fresh generation.
void GameplayPollThenHostReenter() {
	Env              env;
	Owner            owner(env, "life.poll.reenter");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot snapshot;
	snapshot.game = 0x88;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0"});

	lifecycle.EndGameSession();
	lifecycle.BeginGameSession();
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
	lifecycle.PollGameplay(snapshot);
	CHECK((recorder.inGame == std::vector<bool> {true, true}));
	recorder.Expect({"gp:2:4294967295:2:0:0:0:0", "gp:1:4294967295:3:0:0:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 3ull);
	CHECK(lifecycle.InActiveGame());
}

struct ShutdownGate {
	std::mutex              mutex;
	std::condition_variable changed;
	bool                    entered                = false;
	bool                    release                = false;
	bool                    returned               = false;
	bool                    returnedSeenByListener = true;
	int                     secondRuns             = 0;
};

void __cdecl OnJoinedBlock(const D2RL::PluginContext*, const L::GameplayEvent*, void* userData) noexcept {
	auto*            gate = static_cast<ShutdownGate*>(userData);
	std::unique_lock lock(gate->mutex);
	gate->entered = true;
	gate->changed.notify_all();
	gate->changed.wait(lock, [&] { return gate->release; });
	gate->returnedSeenByListener = gate->returned;
}

void __cdecl OnJoinedSecond(const D2RL::PluginContext*, const L::GameplayEvent*, void* userData) noexcept {
	auto*           gate = static_cast<ShutdownGate*>(userData);
	std::lock_guard lock(gate->mutex);
	++gate->secondRuns;
}

// Shutdown on another thread blocks later listeners at once and returns only after the in-flight one has finished.
void LifecycleShutdownDrainsInFlight() {
	Env          env;
	Owner        owner(env, "life.shutdown.drain");
	const auto*  table = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &owner.context);
	ShutdownGate gate;
	for (auto callback : {OnJoinedBlock, OnJoinedSecond}) {
		L::GameplayEventListener listener {L::GameplayEventListenerSize, 0, L::GameplayEventKind::GameJoined, 0, callback, &gate};
		L::ListenerHandle        handle = 0;
		CHECK(table->registerGameplayEventListener(&owner.context, &listener, &handle) == L::Result::Success);
	}
	owner.Publish();
	auto& lifecycle = env.rt->lifecycle;

	std::thread dispatcher([&] { lifecycle.DispatchGameJoined(); });
	{
		std::unique_lock lock(gate.mutex);
		gate.changed.wait(lock, [&] { return gate.entered; });
	}
	bool        shutdownStarted = false;
	std::thread stopper([&] {
		{
			std::lock_guard lock(gate.mutex);
			shutdownStarted = true;
			gate.changed.notify_all();
		}
		lifecycle.Shutdown();
		std::lock_guard lock(gate.mutex);
		gate.returned = true;
		gate.changed.notify_all();
	});
	{
		std::unique_lock lock(gate.mutex);
		gate.changed.wait(lock, [&] { return shutdownStarted; });
		// Shutdown must still be waiting on the blocked listener when this bounded wait expires.
		CHECK(!gate.changed.wait_for(lock, std::chrono::milliseconds(200), [&] { return gate.returned; }));
		gate.release = true;
		gate.changed.notify_all();
	}
	dispatcher.join();
	stopper.join();
	CHECK(!gate.returnedSeenByListener);
	CHECK(gate.returned);
	CHECK_EQ(gate.secondRuns, 0);
	lifecycle.DispatchGameJoined();
	CHECK_EQ(gate.secondRuns, 0);
}

// A faulting in-game listener keeps Shutdown() waiting through ReportRuntimeFault so the fault is still classified
// as in-game (fatal), and a re-entrant Shutdown() from inside fault handling does not self-deadlock.
void LifecycleShutdownWaitsForFaultClassification() {
	struct FaultGate {
		std::mutex              mutex;
		std::condition_variable changed;
		bool                    inFault            = false;
		bool                    releaseFault       = false;
		bool                    shutdownReturned   = false;
		bool                    inGameDuringFault  = false;
		bool                    returnedDuringFault = true;
	} gate;

	// Case 1: Concurrent Shutdown() waits until fatalFault completes with InActiveGame() still true.
	{
		CaptureLog                     log;
		openloader::fake::ThreadQueues queues;
		RuntimeServices*               rt = nullptr;
		CoreOptions                    options;
		options.log          = &log;
		options.isInGameplay = [&] { return rt != nullptr && rt->lifecycle.InActiveGame(); };
		options.fatalFault   = [&] {
			std::unique_lock lock(gate.mutex);
			gate.inGameDuringFault = (rt != nullptr && rt->lifecycle.InActiveGame());
			gate.inFault           = true;
			gate.changed.notify_all();
			gate.changed.wait(lock, [&] { return gate.releaseFault; });
			gate.returnedDuringFault = gate.shutdownReturned;
		};
		Core core(options);
		rt = ActiveRuntimeServices();
		CHECK(rt != nullptr);
		rt->thread.Attach(&queues);

		D2RL::PluginContext ctx {};
		ctx.contextSize = sizeof(ctx);
		ctx.pluginId    = "life.shutdown.fault";
		ctx.loadScope   = D2RL::LoadScope::Mod;
		const auto key  = core.Owners().Register(&ctx);
		CHECK(key.has_value());
		const void* rawTable = nullptr;
		CHECK(core.Services().Query(&ctx, ServiceId::Lifecycle, 1, &rawTable)
		      == ServiceQueryResult::Success);
		const auto* table = static_cast<const D2RL::LifecycleService*>(rawTable);
		L::GameplayEventListener crash {L::GameplayEventListenerSize, 0, L::GameplayEventKind::GameJoined, 0,
		                                OnGameplayCrash, nullptr};
		L::ListenerHandle        handle = 0;
		CHECK(table->registerGameplayEventListener(&ctx, &crash, &handle) == L::Result::Success);
		CHECK(core.Owners().Publish(*key));

		rt->lifecycle.BeginGameSession();
		std::thread dispatcher([&] {
			GameplaySnapshot snap;
			snap.game = 0x99;
			rt->lifecycle.PollGameplay(snap);
		});
		{
			std::unique_lock lock(gate.mutex);
			gate.changed.wait(lock, [&] { return gate.inFault; });
		}
		bool        shutdownStarted = false;
		std::thread stopper([&] {
			{
				std::lock_guard lock(gate.mutex);
				shutdownStarted = true;
				gate.changed.notify_all();
			}
			rt->lifecycle.Shutdown();
			std::lock_guard lock(gate.mutex);
			gate.shutdownReturned = true;
			gate.changed.notify_all();
		});
		{
			std::unique_lock lock(gate.mutex);
			gate.changed.wait(lock, [&] { return shutdownStarted; });
			CHECK(!gate.changed.wait_for(lock, std::chrono::milliseconds(200), [&] { return gate.shutdownReturned; }));
			gate.releaseFault = true;
			gate.changed.notify_all();
		}
		dispatcher.join();
		stopper.join();
		CHECK(gate.inGameDuringFault);
		CHECK(!gate.returnedDuringFault);
		CHECK(gate.shutdownReturned);
		CHECK(!rt->lifecycle.InActiveGame());
	}

	// Case 2: Re-entrant Shutdown() triggered from inside fault handling returns without self-deadlock.
	{
		CaptureLog                     log;
		openloader::fake::ThreadQueues queues;
		RuntimeServices*               rt = nullptr;
		bool                           reentrantFinished = false;
		CoreOptions                    options;
		options.log          = &log;
		options.isInGameplay = [&] { return rt != nullptr && rt->lifecycle.InActiveGame(); };
		options.fatalFault   = [&] {
			rt->lifecycle.Shutdown();
			reentrantFinished = true;
		};
		Core core(options);
		rt = ActiveRuntimeServices();
		CHECK(rt != nullptr);
		rt->thread.Attach(&queues);

		D2RL::PluginContext ctx {};
		ctx.contextSize = sizeof(ctx);
		ctx.pluginId    = "life.shutdown.reentrant";
		ctx.loadScope   = D2RL::LoadScope::Mod;
		const auto key  = core.Owners().Register(&ctx);
		CHECK(key.has_value());
		const void* rawTable = nullptr;
		CHECK(core.Services().Query(&ctx, ServiceId::Lifecycle, 1, &rawTable)
		      == ServiceQueryResult::Success);
		const auto* table = static_cast<const D2RL::LifecycleService*>(rawTable);
		L::GameplayEventListener crash {L::GameplayEventListenerSize, 0, L::GameplayEventKind::GameJoined, 0,
		                                OnGameplayCrash, nullptr};
		L::ListenerHandle        handle = 0;
		CHECK(table->registerGameplayEventListener(&ctx, &crash, &handle) == L::Result::Success);
		CHECK(core.Owners().Publish(*key));

		rt->lifecycle.BeginGameSession();
		GameplaySnapshot snap;
		snap.game = 0x9a;
		rt->lifecycle.PollGameplay(snap);
		CHECK(reentrantFinished);
		CHECK(!rt->lifecycle.InActiveGame());
	}
}

// A faulted read is skipped; unknown act, level and character level never produce events or overwrite known ones.
void GameplayInvalidAndTransient() {
	Env              env;
	Owner            owner(env, "life.transient");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	GameplaySnapshot invalid = InGame(0x90, 4, 0, 1);
	invalid.valid            = false;
	lifecycle.PollGameplay(invalid);
	recorder.Expect({});
	CHECK_EQ(lifecycle.SessionGeneration(), 1ull);
	CHECK(!lifecycle.InActiveGame());

	GameplaySnapshot snapshot = InGame(0x90, 4, -1, -1, -1);
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:4:2:0:0:0:0"});
	snapshot.act            = 0;
	snapshot.level          = 2;
	snapshot.characterLevel = 5;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:4:4:2:-1:0:0:0", "gp:5:4:2:-1:2:0:0"});
	snapshot.act            = -1;
	snapshot.level          = -1;
	snapshot.characterLevel = -1;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	snapshot.act            = 0;
	snapshot.level          = 2;
	snapshot.characterLevel = 6;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:7:4:2:5:6:0:0"});

	snapshot.mode = 0;
	lifecycle.PollGameplay(snapshot);
	invalid       = GameplaySnapshot {};
	invalid.valid = false;
	lifecycle.PollGameplay(invalid); // a faulted read of "no game" is not a leave
	snapshot.mode = 1;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({"gp:6:4:2:0:0:0:0"});
	CHECK(lifecycle.InActiveGame());
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({"gp:2:4:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
}

// A listener that polls again from inside its callback is ignored and leaves the tracked state intact.
void GameplayReentrantPoll() {
	Env              env;
	Owner            owner(env, "life.reentrant");
	GameplayRecorder recorder;
	ListenToAllGameplay(env, owner, recorder);
	auto& lifecycle = env.rt->lifecycle;

	int nested    = 0;
	recorder.hook = [&](const L::GameplayEvent&) {
		++nested;
		lifecycle.PollGameplay(GameplaySnapshot {});
		lifecycle.PollGameplay(InGame(0xA1, 8, 2, 3));
	};
	const GameplaySnapshot snapshot = InGame(0xA0, 6, 0, 1);
	lifecycle.PollGameplay(snapshot);
	CHECK_EQ(nested, 4);
	recorder.Expect({"gp:1:4294967295:2:0:0:0:0", "gp:3:6:2:0:0:0:0", "gp:4:6:2:-1:0:0:0", "gp:5:6:2:-1:1:0:0"});
	CHECK_EQ(lifecycle.SessionGeneration(), 2ull);
	recorder.hook = nullptr;
	lifecycle.PollGameplay(snapshot);
	recorder.Expect({});
	lifecycle.PollGameplay(GameplaySnapshot {});
	recorder.Expect({"gp:2:6:2:0:0:0:0"});
	CHECK(!lifecycle.InActiveGame());
}

struct FakeGameplay final : GameplayHooks {
	GameplaySnapshot snapshot;
	int              reads = 0;
	GameplaySnapshot ReadGameplay() noexcept override {
		++reads;
		return snapshot;
	}
};

// The gameplay reader installs apart from the game hooks: neither replaces the other.
void GameplayHooksIndependent() {
	Env env;
	env.game.byId[1]       = "one";
	env.game.gameplay.game = 0x11;
	CHECK(!env.rt->HasGameplayHooks());
	CHECK_EQ(env.rt->ReadGameplay().game, uintptr_t {0x11});

	FakeGameplay reader;
	reader.snapshot.game = 0x22;
	env.rt->SetGameplayHooks(&reader);
	CHECK(env.rt->HasGameplayHooks());
	CHECK_EQ(env.rt->ReadGameplay().game, uintptr_t {0x22});
	CHECK_EQ(reader.reads, 1);
	CHECK(&env.rt->Hooks() == &env.game);
	CHECK(std::strcmp(env.rt->Hooks().StringById(1), "one") == 0);

	env.rt->SetGameHooks(nullptr);
	CHECK(&env.rt->Hooks() != &env.game);
	CHECK(env.rt->HasGameplayHooks());
	CHECK_EQ(env.rt->ReadGameplay().game, uintptr_t {0x22});

	env.rt->SetGameplayHooks(nullptr);
	CHECK(!env.rt->HasGameplayHooks());
	CHECK_EQ(env.rt->ReadGameplay().game, uintptr_t {0});
	env.rt->SetGameHooks(&env.game);
	CHECK_EQ(env.rt->ReadGameplay().game, uintptr_t {0x11});
	CHECK_EQ(reader.reads, 2);
}

void LifecycleV2AbiAndCoexistence() {
	static_assert(sizeof(D2RL::LifecycleService) == 56);
	static_assert(sizeof(D2RL::LifecycleServiceV2) == 88);
	static_assert(sizeof(D2RL::Lifecycle::SessionPolicy) == 16);
	static_assert(offsetof(D2RL::LifecycleServiceV2, serviceSize) == offsetof(D2RL::LifecycleService, serviceSize));
	static_assert(offsetof(D2RL::LifecycleServiceV2, serviceVersion) == offsetof(D2RL::LifecycleService, serviceVersion));
	static_assert(offsetof(D2RL::LifecycleServiceV2, registerDataTablesLoadedListener)
	              == offsetof(D2RL::LifecycleService, registerDataTablesLoadedListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, unregisterDataTablesLoadedListener)
	              == offsetof(D2RL::LifecycleService, unregisterDataTablesLoadedListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, registerGameplayEventListener)
	              == offsetof(D2RL::LifecycleService, registerGameplayEventListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, unregisterGameplayEventListener)
	              == offsetof(D2RL::LifecycleService, unregisterGameplayEventListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, registerMonsterDeathListener)
	              == offsetof(D2RL::LifecycleService, registerMonsterDeathListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, unregisterMonsterDeathListener)
	              == offsetof(D2RL::LifecycleService, unregisterMonsterDeathListener));
	static_assert(offsetof(D2RL::LifecycleServiceV2, isInGame) == sizeof(D2RL::LifecycleService));

	const uint32_t isInGameEnd =
	    static_cast<uint32_t>(offsetof(D2RL::LifecycleServiceV2, isInGame) + sizeof(L::IsInGameFn));
	const uint32_t debugEnd =
	    static_cast<uint32_t>(offsetof(D2RL::LifecycleServiceV2, isDebugModeEnabled) + sizeof(L::IsDebugModeEnabledFn));
	const uint32_t fullV2Size = D2RL::LifecycleServiceV2RequiredSize;

	CHECK(!D2RL::HasLifecycleServiceV2Field(nullptr, fullV2Size));

	D2RL::LifecycleServiceV2 v1Header {};
	v1Header.serviceSize    = D2RL::LifecycleServiceSize;
	v1Header.serviceVersion = D2RL::LifecycleService::AbiVersion;
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v1Header, isInGameEnd));
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v1Header, fullV2Size));
	v1Header.serviceSize = fullV2Size;
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v1Header, fullV2Size));

	D2RL::LifecycleServiceV2 v2Full {};
	v2Full.serviceSize    = fullV2Size;
	v2Full.serviceVersion = D2RL::LifecycleServiceV2::AbiVersion;
	CHECK(D2RL::HasLifecycleServiceV2Field(&v2Full, isInGameEnd));
	CHECK(D2RL::HasLifecycleServiceV2Field(&v2Full, fullV2Size));

	D2RL::LifecycleServiceV2 v2Short {};
	v2Short.serviceSize    = isInGameEnd;
	v2Short.serviceVersion = D2RL::LifecycleServiceV2::AbiVersion;
	CHECK(D2RL::HasLifecycleServiceV2Field(&v2Short, isInGameEnd));
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v2Short, debugEnd));
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v2Short, fullV2Size));
	v2Short.serviceSize = fullV2Size - 1;
	CHECK(!D2RL::HasLifecycleServiceV2Field(&v2Short, fullV2Size));

	D2RL::LifecycleServiceV2 v3Future {};
	v3Future.serviceSize    = fullV2Size + 8;
	v3Future.serviceVersion = 3;
	CHECK(D2RL::HasLifecycleServiceV2Field(&v3Future, fullV2Size));
	v3Future.serviceSize = fullV2Size;
	CHECK(D2RL::HasLifecycleServiceV2Field(&v3Future, fullV2Size));

	Env   env;
	Owner owner(env, "life.v2.coexist");

	CHECK_EQ(env.rt->lifecycle.Version(), uint32_t {1});
	CHECK(!env.rt->lifecycle.SupportsVersion(0));
	CHECK(env.rt->lifecycle.SupportsVersion(1));
	CHECK(env.rt->lifecycle.SupportsVersion(2));
	CHECK(!env.rt->lifecycle.SupportsVersion(3));
	CHECK(env.rt->lifecycle.TableForVersion(0) == nullptr);
	CHECK(env.rt->lifecycle.TableForVersion(3) == nullptr);
	CHECK(env.rt->lifecycle.Table() == env.rt->lifecycle.TableForVersion(1));

	const auto* v1 = env.Table<D2RL::LifecycleService>(ServiceId::Lifecycle, 1, &owner.context);
	const auto* v2 = env.Table<D2RL::LifecycleServiceV2>(ServiceId::Lifecycle, 2, &owner.context);
	CHECK_EQ(v1->serviceSize, uint32_t {56});
	CHECK_EQ(v1->serviceVersion, uint32_t {1});
	CHECK_EQ(v2->serviceSize, uint32_t {88});
	CHECK_EQ(v2->serviceVersion, uint32_t {2});
	CHECK(D2RL::HasLifecycleServiceV2Field(v2, fullV2Size));

	CHECK(v2->registerDataTablesLoadedListener == v1->registerDataTablesLoadedListener);
	CHECK(v2->unregisterDataTablesLoadedListener == v1->unregisterDataTablesLoadedListener);
	CHECK(v2->registerGameplayEventListener == v1->registerGameplayEventListener);
	CHECK(v2->unregisterGameplayEventListener == v1->unregisterGameplayEventListener);
	CHECK(v2->registerMonsterDeathListener == v1->registerMonsterDeathListener);
	CHECK(v2->unregisterMonsterDeathListener == v1->unregisterMonsterDeathListener);
	CHECK(v2->isInGame != nullptr);
	CHECK(v2->isDebugModeEnabled != nullptr);
	CHECK(v2->executeConsoleCommand != nullptr);
	CHECK(v2->getSessionPolicy != nullptr);

	LifecycleLog                 log;
	L::DataTablesLoadedListener  listener {L::DataTablesLoadedListenerSize, 0, OnTables, &log};
	L::ListenerHandle            handle = 0;
	CHECK(v2->registerDataTablesLoadedListener(&owner.context, &listener, &handle) == L::Result::Success);
	CHECK(handle != L::InvalidHandle);
	CHECK(v1->unregisterDataTablesLoadedListener(&owner.context, handle) == L::Result::Success);
}

void LifecycleV2DefaultBehavior() {
	Env         env;
	Owner       owner(env, "life.v2.default");
	const auto* v2 = env.Table<D2RL::LifecycleServiceV2>(ServiceId::Lifecycle, 2, &owner.context);

	CHECK(!env.rt->lifecycle.InActiveGame());
	CHECK(!v2->isInGame());
	env.rt->lifecycle.OnGameCreate(1);
	CHECK(env.rt->lifecycle.InActiveGame());
	CHECK(v2->isInGame());
	env.rt->lifecycle.OnGameDestroy(1);
	CHECK(!env.rt->lifecycle.InActiveGame());
	CHECK(!v2->isInGame());

	// Consume the host create/destroy epoch before testing a standalone poll-driven game.
	env.rt->lifecycle.PollGameplay(GameplaySnapshot {});
	env.rt->lifecycle.PollGameplay(InGame(0xB0, 1, 0, 1));
	CHECK(env.rt->lifecycle.InActiveGame());
	CHECK(v2->isInGame());
	env.rt->lifecycle.PollGameplay(GameplaySnapshot {});
	CHECK(!env.rt->lifecycle.InActiveGame());
	CHECK(!v2->isInGame());

	CHECK(!v2->isDebugModeEnabled());
	CHECK(!v2->executeConsoleCommand("help"));
	CHECK(!v2->executeConsoleCommand(nullptr));

	CHECK(!v2->getSessionPolicy(nullptr));

	L::SessionPolicy shortPolicy {};
	shortPolicy.structSize = 0;
	CHECK(!v2->getSessionPolicy(&shortPolicy));
	shortPolicy.structSize = L::SessionPolicyRequiredSize - 1;
	CHECK(!v2->getSessionPolicy(&shortPolicy));

	L::SessionPolicy policy {};
	std::memset(&policy, 0xCC, sizeof(policy));
	policy.structSize = L::SessionPolicySize;
	CHECK(!v2->getSessionPolicy(&policy));
	CHECK_EQ(policy.structSize, L::SessionPolicySize);

	struct ExtendedSessionPolicy {
		L::SessionPolicy base;
		uint8_t          trailing[16];
	};
	ExtendedSessionPolicy extended {};
	std::memset(&extended, 0xA5, sizeof(extended));
	extended.base.structSize = static_cast<uint32_t>(sizeof(extended));
	CHECK(!v2->getSessionPolicy(&extended.base));
	CHECK_EQ(extended.base.structSize, static_cast<uint32_t>(sizeof(extended)));
	for (uint8_t byte : extended.trailing) {
		CHECK_EQ(byte, uint8_t {0xA5});
	}
}

void LifecycleV2HookedBehavior() {
	struct FakeDevHooks {
		bool             inGame         = false;
		bool             debugEnabled   = false;
		bool             consoleAllowed = false;
		L::SessionPolicy policy {
		    L::SessionPolicySize, L::SessionMode::SinglePlayer, 1, 0, {0, 0}, OL_POLICY_ALLOW_ALL_DEV,
		};
		int  inGameCalls   = 0;
		int  debugCalls    = 0;
		int  consoleCalls  = 0;
		int  policyCalls   = 0;
		char lastCmd[64]   = {};

		static bool HookIsInGame(void* userData) noexcept {
			auto* self = static_cast<FakeDevHooks*>(userData);
			++self->inGameCalls;
			return self->inGame;
		}
		static bool HookIsDebugModeEnabled(void* userData) noexcept {
			auto* self = static_cast<FakeDevHooks*>(userData);
			++self->debugCalls;
			return self->debugEnabled;
		}
		static bool HookExecuteConsoleCommand(void* userData, const char* command) noexcept {
			auto* self = static_cast<FakeDevHooks*>(userData);
			++self->consoleCalls;
			std::snprintf(self->lastCmd, sizeof(self->lastCmd), "%s", command != nullptr ? command : "<null>");
			return self->consoleAllowed;
		}
		static bool HookGetSessionPolicy(void* userData, L::SessionPolicy* out) noexcept {
			auto* self = static_cast<FakeDevHooks*>(userData);
			++self->policyCalls;
			const uint32_t callerSize = out->structSize;
			if (callerSize > L::SessionPolicySize) {
				std::memset(reinterpret_cast<uint8_t*>(out) + L::SessionPolicySize, 0, callerSize - L::SessionPolicySize);
			}
			*out            = self->policy;
			out->structSize = L::SessionPolicySize;
			return true;
		}
	};

	Env          env;
	Owner        owner(env, "life.v2.hooked");
	const auto*  v2 = env.Table<D2RL::LifecycleServiceV2>(ServiceId::Lifecycle, 2, &owner.context);
	FakeDevHooks state;
	state.inGame         = true;
	state.debugEnabled   = true;
	state.consoleAllowed = true;
	state.policy         = {
	    L::SessionPolicySize,
	    L::SessionMode::LanHost,
	    1,
	    0,
	    {0, 0},
	    OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE,
	};

	DevSessionHooks hooks {};
	hooks.userData              = &state;
	hooks.isInGame              = &FakeDevHooks::HookIsInGame;
	hooks.isDebugModeEnabled    = &FakeDevHooks::HookIsDebugModeEnabled;
	hooks.executeConsoleCommand = &FakeDevHooks::HookExecuteConsoleCommand;
	hooks.getSessionPolicy      = &FakeDevHooks::HookGetSessionPolicy;
	env.rt->lifecycle.SetDevSessionHooks(hooks);

	CHECK(!env.rt->lifecycle.InActiveGame());
	CHECK(v2->isInGame());
	CHECK_EQ(state.inGameCalls, 1);

	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(state.debugCalls, 1);

	CHECK(v2->executeConsoleCommand("fps"));
	CHECK_EQ(state.consoleCalls, 1);
	CHECK(std::strcmp(state.lastCmd, "fps") == 0);
	CHECK(!v2->executeConsoleCommand(nullptr));
	CHECK_EQ(state.consoleCalls, 1);

	L::SessionPolicy policy {};
	policy.structSize = L::SessionPolicySize;
	CHECK(v2->getSessionPolicy(&policy));
	CHECK_EQ(state.policyCalls, 1);
	CHECK_EQ(policy.structSize, uint32_t {16});
	CHECK(policy.sessionMode == L::SessionMode::LanHost);
	CHECK_EQ(policy.allowDevTools, uint8_t {1});
	CHECK_EQ(policy.serverManaged, uint8_t {0});
	CHECK_EQ(policy.reserved[0], uint8_t {0});
	CHECK_EQ(policy.reserved[1], uint8_t {0});
	CHECK_EQ(policy.policyFlags, uint32_t {OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE});

	struct ExtendedSessionPolicy {
		L::SessionPolicy base;
		uint8_t          trailing[16];
	};
	ExtendedSessionPolicy extended {};
	std::memset(&extended, 0xA5, sizeof(extended));
	extended.base.structSize = static_cast<uint32_t>(sizeof(extended));
	CHECK(v2->getSessionPolicy(&extended.base));
	CHECK_EQ(state.policyCalls, 2);
	CHECK_EQ(extended.base.structSize, uint32_t {16});
	CHECK(extended.base.sessionMode == L::SessionMode::LanHost);
	CHECK_EQ(extended.base.allowDevTools, uint8_t {1});
	CHECK_EQ(extended.base.serverManaged, uint8_t {0});
	CHECK_EQ(extended.base.reserved[0], uint8_t {0});
	CHECK_EQ(extended.base.reserved[1], uint8_t {0});
	CHECK_EQ(extended.base.policyFlags, uint32_t {OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE});
	for (uint8_t byte : extended.trailing) {
		CHECK_EQ(byte, uint8_t {0});
	}

	// ServerManaged session denies dev tools and console execution.
	state.inGame         = true;
	state.debugEnabled   = false;
	state.consoleAllowed = false;
	state.policy         = {L::SessionPolicySize, L::SessionMode::ServerManaged, 0, 1, {0, 0}, 0};

	CHECK(v2->isInGame());
	CHECK(!v2->isDebugModeEnabled());
	CHECK(!v2->executeConsoleCommand("help"));
	CHECK(std::strcmp(state.lastCmd, "help") == 0);
	CHECK_EQ(state.consoleCalls, 2);

	policy            = {};
	policy.structSize = L::SessionPolicySize;
	CHECK(v2->getSessionPolicy(&policy));
	CHECK_EQ(state.policyCalls, 3);
	CHECK_EQ(policy.structSize, uint32_t {16});
	CHECK(policy.sessionMode == L::SessionMode::ServerManaged);
	CHECK_EQ(policy.serverManaged, uint8_t {1});
	CHECK_EQ(policy.allowDevTools, uint8_t {0});
	CHECK_EQ(policy.reserved[0], uint8_t {0});
	CHECK_EQ(policy.reserved[1], uint8_t {0});
	CHECK_EQ(policy.policyFlags, uint32_t {0});

	CHECK(!v2->getSessionPolicy(nullptr));
	policy.structSize = L::SessionPolicyRequiredSize - 1;
	CHECK(!v2->getSessionPolicy(&policy));
	CHECK_EQ(state.policyCalls, 3);

	env.rt->lifecycle.SetDevSessionHooks({});
	CHECK(!v2->isInGame());
	CHECK(!v2->isDebugModeEnabled());
	CHECK(!v2->executeConsoleCommand("help"));
	policy            = {};
	policy.structSize = L::SessionPolicySize;
	CHECK(!v2->getSessionPolicy(&policy));
	CHECK_EQ(state.policyCalls, 3);
}

// --- thread -----------------------------------------------------------------

namespace T = D2RL::Threads;

std::vector<std::string> g_tasks;

void __cdecl Task(const D2RL::PluginContext* context, void* userData) noexcept {
	g_tasks.push_back(std::string(context->pluginId) + ":" + (userData ? static_cast<const char*>(userData) : "null"));
}

void __cdecl CrashTask(const D2RL::PluginContext*, void*) noexcept {
	*static_cast<volatile int*>(nullptr) = 1;
}

void Threads() {
	Env         env;
	Owner       alpha(env, "thread.alpha");
	Owner       beta(env, "thread.beta");
	const auto* table = env.Table<D2RL::ThreadService>(ServiceId::Thread, 1, &alpha.context);
	char        a[] = "a", b[] = "b", c[] = "c", d[] = "d";

	CHECK(table->runOnUiThread(nullptr, Task, a) == T::Result::InvalidArgument);
	CHECK(table->runOnUiThread(&alpha.context, nullptr, a) == T::Result::InvalidArgument);
	// Only published owners can queue work.
	CHECK(table->runOnUiThread(&alpha.context, Task, a) == T::Result::OwnerInactive);
	alpha.Publish();
	beta.Publish();
	CHECK(table->runOnUiThread(&alpha.context, Task, a) == T::Result::Success);
	CHECK(table->runOnUiThread(&beta.context, Task, b) == T::Result::Success);
	CHECK(table->runOnUiThread(&alpha.context, Task, nullptr) == T::Result::Success);
	env.queues.drain(openloader::internal::ThreadRole::Ui);
	CHECK((g_tasks == std::vector<std::string> {"thread.alpha:a", "thread.beta:b", "thread.alpha:null"}));
	g_tasks.clear();

	CHECK(table->runOnUiThread(&alpha.context, Task, a) == T::Result::Success);
	CHECK(table->runOnUiThread(&beta.context, Task, b) == T::Result::Success);
	env.queues.drain(openloader::internal::ThreadRole::Ui);
	CHECK((g_tasks == std::vector<std::string> {"thread.alpha:a", "thread.beta:b"}));

	// Without queues (before link, after unlink) both calls are Unavailable.
	env.rt->thread.Attach(nullptr);
	CHECK(table->runOnGameThread(&alpha.context, Task, c) == T::Result::Unavailable);
	env.rt->thread.Attach(&env.queues);
	env.rt->thread.BeginSession(1);
	CHECK(table->runOnGameThread(&alpha.context, Task, c) == T::Result::Success);
	env.rt->thread.BeginSession(2);
	CHECK(table->runOnGameThread(&alpha.context, Task, d) == T::Result::Success);
	g_tasks.clear();
	// The session changed: work for session 1 is dropped.
	env.queues.drain(openloader::internal::ThreadRole::Game);
	CHECK((g_tasks == std::vector<std::string> {"thread.alpha:d"}));

	for (size_t i = 0; i < ThreadServiceProvider::QueueLimit; ++i) {
		CHECK(table->runOnUiThread(&alpha.context, Task, a) == T::Result::Success);
	}
	CHECK(table->runOnUiThread(&beta.context, Task, b) == T::Result::Busy);
	CHECK(table->runOnGameThread(&beta.context, Task, b) == T::Result::Success);
	// Cancelling the owner (the plugin host does it at quiesce) discards its queued work.
	CHECK(env.core->Owners().QuiescePublished(alpha.key));
	env.queues.cancelOwner(alpha.key.generation);
	CHECK_EQ(env.rt->thread.PendingUi(), size_t {0});
	CHECK_EQ(env.rt->thread.PendingGame(), size_t {1});
	CHECK(table->runOnUiThread(&alpha.context, Task, a) == T::Result::OwnerInactive);

	// A faulting task is reported; the fault quiesces beta, which discards its later task.
	CHECK(table->runOnUiThread(&beta.context, CrashTask, nullptr) == T::Result::Success);
	CHECK(table->runOnUiThread(&beta.context, Task, b) == T::Result::Success);
	g_tasks.clear();
	env.queues.drain(openloader::internal::ThreadRole::Ui);
	CHECK(g_tasks.empty());
	CHECK(beta.State() == OwnerState::Quiesced);
	CHECK(env.log.Has("Plugin 'thread.beta' UI-thread task raised a structured exception."));
	beta.Unload();
	env.queues.cancelOwner(beta.key.generation);
	CHECK_EQ(env.rt->thread.PendingGame(), size_t {0});
	// After shutdown nothing is posted.
	env.rt->thread.Shutdown();
	CHECK(table->runOnUiThread(&beta.context, Task, b) == T::Result::OwnerInactive);
}

// --- localization -----------------------------------------------------------

namespace Loc = D2RL::Localization;

void Localization() {
	Env   env;
	Owner alpha(env, "loc.alpha");
	env.game.byId[5]                     = "Five";
	env.game.byKey["loc.alpha:Hello"]    = "Hello there";
	env.game.byKey["d2r:Gold"]           = "Gold";
	env.game.byKey["loc.alpha:Pad"]      = "Pad";
	env.game.byKey["loc.alpha:Pad_ps5"]  = "Pad on PS5";
	const auto* table = env.Table<D2RL::LocalizationService>(ServiceId::Localization, 2, &alpha.context);
	char        out[64] {};
	uint32_t    required = 0;

	CHECK(table->getStringById(nullptr, 5, out, sizeof(out), &required) == Loc::Result::InvalidArgument);
	CHECK(table->getStringById(&alpha.context, 0x10000, out, sizeof(out), &required) == Loc::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(table->getStringById(&stranger, 5, out, sizeof(out), &required) == Loc::Result::OwnerInactive);
	CHECK(table->getStringById(&alpha.context, 6, out, sizeof(out), &required) == Loc::Result::NotFound);
	CHECK(table->getStringById(&alpha.context, 5, nullptr, 0, &required) == Loc::Result::BufferTooSmall);
	CHECK_EQ(required, 5u);
	CHECK(table->getStringById(&alpha.context, 5, out, 4, &required) == Loc::Result::BufferTooSmall);
	required = 0;
	CHECK(table->getStringById(&alpha.context, 5, out, 5, &required) == Loc::Result::Success);
	CHECK_EQ(std::string(out), std::string("Five"));
	CHECK_EQ(required, 5u);
	CHECK(table->getStringById(&alpha.context, 5, out, 5, nullptr) == Loc::Result::Success);

	CHECK(table->getStringByKey(&alpha.context, nullptr, out, sizeof(out), &required) == Loc::Result::InvalidArgument);
	CHECK(table->getStringByKey(&alpha.context, "", out, sizeof(out), &required) == Loc::Result::InvalidArgument);
	const std::string longKey(0x400, 'k');
	CHECK(table->getStringByKey(&alpha.context, longKey.c_str(), out, sizeof(out), &required) == Loc::Result::InvalidArgument);
	CHECK(table->getStringByKey(&alpha.context, "Hello", out, sizeof(out), &required) == Loc::Result::Success);
	CHECK_EQ(std::string(out), std::string("Hello there"));
	CHECK(table->getStringByKey(&alpha.context, "d2r:Gold", out, sizeof(out), &required) == Loc::Result::Success);
	CHECK(table->getStringByKey(&alpha.context, "d2r:", out, sizeof(out), &required) == Loc::Result::NotFound);
	CHECK(table->getStringByKey(&alpha.context, "a:b:c", out, sizeof(out), &required) == Loc::Result::NotFound);
	CHECK(table->getStringByKey(&alpha.context, "Missing", out, sizeof(out), &required) == Loc::Result::NotFound);
	CHECK(table->getStringByKey(&alpha.context, "Pad", out, sizeof(out), &required) == Loc::Result::Success);
	CHECK_EQ(std::string(out), std::string("Pad"));
	env.game.controller = true;
	env.game.platform   = 3;
	CHECK(table->getStringByKey(&alpha.context, "Pad", out, sizeof(out), &required) == Loc::Result::Success);
	CHECK_EQ(std::string(out), std::string("Pad on PS5"));
	env.game.platform = 4; // no _switch string: the plain key answers
	CHECK(table->getStringByKey(&alpha.context, "Pad", out, sizeof(out), &required) == Loc::Result::Success);
	CHECK_EQ(std::string(out), std::string("Pad"));

	CHECK_EQ(localization::PluginNamespace("d2r"), std::string());
	CHECK_EQ(localization::PluginNamespace("d2rloader"), std::string());
	CHECK_EQ(localization::PluginNamespace("My.Mod-1_x"), std::string("My.Mod-1_x"));
	CHECK_EQ(localization::PluginNamespace("bad id"), std::string());
	CHECK_EQ(localization::QualifyKey("Key", ""), std::string());
	CHECK_EQ(localization::QualifyKey("%41b:Key", "x"), std::string("%41b:Key"));
	CHECK_EQ(localization::QualifyKey("%4:Key", "x"), std::string());
	CHECK_EQ(localization::ControllerSuffix(8), std::string_view("_xbox"));
	CHECK_EQ(localization::ControllerSuffix(1), std::string_view());
	CHECK(localization::IsStringsResource("data/local/lng/strings/mine.JSON"));
	CHECK(localization::IsStringsResource("DATA/Local/lng/strings/sub/mine.json"));
	CHECK(!localization::IsStringsResource("data/local/lng/strings/metadata/mine.json"));
	CHECK(!localization::IsStringsResource("data/local/lng/strings/mine.txt"));

	// Teardown states still read strings until finalize (Active policy: 0, 2).
	alpha.Publish();
	CHECK(env.core->Owners().QuiescePublished(alpha.key));
	CHECK(table->getStringById(&alpha.context, 5, out, sizeof(out), &required) == Loc::Result::OwnerInactive);
}

// --- resources --------------------------------------------------------------

namespace Res = D2RL::Resources;

Res::ResourceRegistration Resource(const char* path, const std::string& bytes) {
	return Res::ResourceRegistration {Res::ResourceRegistrationSize, 0, path, bytes.data(), bytes.size()};
}

void Resources() {
	using resources::NormalizePath;
	using resources::PathPluginId;
	CHECK_EQ(NormalizePath("\\Data\\D2RLoader\\My.Plugin\\A.TXT"), std::string("data/d2rloader/my.plugin/a.txt"));
	CHECK_EQ(NormalizePath("//data/x/y"), std::string("data/x/y"));
	CHECK_EQ(NormalizePath("data/x//y"), std::string());
	CHECK_EQ(NormalizePath("data/x/../y"), std::string());
	CHECK_EQ(NormalizePath("data/x/./y"), std::string());
	CHECK_EQ(NormalizePath("data/x/"), std::string());
	CHECK_EQ(NormalizePath("data/x?y"), std::string());
	CHECK_EQ(NormalizePath("dat/x"), std::string());
	CHECK_EQ(NormalizePath("data/\x7f"), std::string());
	CHECK_EQ(NormalizePath(std::string(513, 'a')), std::string());
	CHECK_EQ(PathPluginId("data/global/d2rloader/res.alpha/x.json"), std::string("res.alpha"));
	CHECK_EQ(PathPluginId("data/d2rloader/res.alpha"), std::string());
	CHECK_EQ(PathPluginId("data/global/ui/layouts/res.alpha/panel.json"), std::string("res.alpha"));
	CHECK_EQ(PathPluginId("data/global/ui/layouts/controller/pc/handheld/res.alpha/p.json"), std::string("res.alpha"));
	CHECK_EQ(PathPluginId("data/global/ui/layouts/controller/res.alpha/p.json"), std::string("res.alpha"));
	CHECK_EQ(PathPluginId("data/global/excel/armor.txt"), std::string());

	Env         env;
	Owner       alpha(env, "res.alpha");
	Owner       beta(env, "res.beta");
	const auto* table = env.Table<D2RL::ResourceService>(ServiceId::Resource, 1, &alpha.context);
	const std::string text = "hello";
	Res::RegistrationHandle handle = 77;

	auto reg = Resource("data/global/d2rloader/res.alpha/a.txt", text);
	CHECK(table->registerResource(nullptr, &reg, &handle) == Res::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(table->registerResource(&stranger, &reg, &handle) == Res::Result::OwnerInactive);
	CHECK(table->registerResource(&alpha.context, &reg, nullptr) == Res::Result::InvalidArgument);
	CHECK(table->registerResource(&alpha.context, nullptr, &handle) == Res::Result::InvalidArgument);
	CHECK_EQ(handle, 0ull);
	auto bad = reg;
	bad.structSize = 0x1f;
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::InvalidArgument);
	bad       = reg;
	bad.flags = 1;
	bad.path  = nullptr;
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::Unsupported);
	bad      = reg;
	bad.path = nullptr;
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::InvalidArgument);
	bad           = reg;
	bad.byteCount = ResourceServiceProvider::MaxResourceBytes + 1;
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::TooLarge);
	bad      = reg;
	bad.path = "data/global/d2rloader/res.beta/a.txt"; // another plugin's namespace
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::InvalidArgument);
	bad       = reg;
	bad.bytes = nullptr;
	CHECK(table->registerResource(&alpha.context, &bad, &handle) == Res::Result::CallbackFault);

	Res::RegistrationHandle first = 0;
	CHECK(table->registerResource(&alpha.context, &reg, &first) == Res::Result::Success);
	CHECK_EQ(first, 1ull);
	auto upper = Resource("DATA/GLOBAL/D2RLOADER/res.alpha/A.TXT", text);
	CHECK(table->registerResource(&alpha.context, &upper, &handle) == Res::Result::Conflict);
	auto layout = Resource("data/global/ui/layouts/res.alpha/panel.json", text);
	Res::RegistrationHandle layoutHandle = 0;
	CHECK(table->registerResource(&alpha.context, &layout, &layoutHandle) == Res::Result::Success);

	Res::RegistrationInfo info {};
	info.structSize = Res::RegistrationInfoRequiredSize - 1;
	CHECK(table->getRegistrationInfo(&alpha.context, first, &info) == Res::Result::InvalidArgument);
	info.structSize = Res::RegistrationInfoRequiredSize;
	CHECK(table->getRegistrationInfo(&alpha.context, first, &info) == Res::Result::Success);
	CHECK_EQ(info.structSize, Res::RegistrationInfoSize);
	CHECK(info.state == Res::RegistrationState::Staged);
	CHECK_EQ(info.byteCount, 5ull);
	CHECK_EQ(info.ownerGeneration, alpha.key.generation);
	CHECK(table->getRegistrationInfo(&beta.context, first, &info) == Res::Result::OwnerMismatch);
	CHECK(table->getRegistrationInfo(&alpha.context, 999, &info) == Res::Result::NotFound);
	CHECK(table->getRegistrationInfo(&alpha.context, 0, &info) == Res::Result::InvalidArgument);

	// Staged resources are not served.
	CHECK(env.rt->resource.Resolve("data/global/d2rloader/res.alpha/a.txt") == nullptr);
	alpha.Publish();
	info.structSize = Res::RegistrationInfoSize;
	CHECK(table->getRegistrationInfo(&alpha.context, first, &info) == Res::Result::Success);
	CHECK(info.state == Res::RegistrationState::Active);
	const auto served = env.rt->resource.Resolve("Data\\Global\\D2RLoader\\RES.ALPHA\\a.txt");
	CHECK(served != nullptr && std::string(served->begin(), served->end()) == text);

	// After publication new entries are active at once; strings refresh.
	const int refreshes = env.game.refreshes;
	auto strings = Resource("data/local/lng/strings/d2rloader/res.alpha/strings.json", text);
	Res::RegistrationHandle stringsHandle = 0;
	CHECK(table->registerResource(&alpha.context, &strings, &stringsHandle) == Res::Result::Success);
	CHECK_EQ(env.game.refreshes, refreshes + 1);
	CHECK_EQ(env.rt->resource.CollectStrings().size(), size_t {1});
	env.game.refreshOk = false;
	auto strings2 = Resource("data/local/lng/strings/d2rloader/res.alpha/more.json", text);
	CHECK(table->registerResource(&alpha.context, &strings2, &handle) == Res::Result::Conflict);
	CHECK_EQ(handle, 0ull);
	env.game.refreshOk = true;
	const int removals = env.game.removals;
	CHECK(table->unregisterResource(&alpha.context, stringsHandle) == Res::Result::Success);
	CHECK_EQ(env.game.removals, removals + 1);
	CHECK(table->unregisterResource(&alpha.context, stringsHandle) == Res::Result::NotFound);
	CHECK(table->unregisterResource(&beta.context, first) == Res::Result::OwnerMismatch);
	CHECK(table->unregisterResource(&alpha.context, 0) == Res::Result::InvalidArgument);

	// An owner whose first registration comes after publication gets a new
	// staged record that is never served (reference behaviour).
	beta.Publish();
	auto late = Resource("data/global/d2rloader/res.beta/late.txt", text);
	Res::RegistrationHandle lateHandle = 0;
	CHECK(table->registerResource(&beta.context, &late, &lateHandle) == Res::Result::Success);
	CHECK(table->getRegistrationInfo(&beta.context, lateHandle, &info) == Res::Result::Success);
	CHECK(info.state == Res::RegistrationState::Staged);
	CHECK(env.rt->resource.Resolve("data/global/d2rloader/res.beta/late.txt") == nullptr);

	// The same plugin id in the same scope: a second owner conflicts.
	Owner alphaAgain(env, "res.alpha");
	auto other = Resource("data/global/d2rloader/res.alpha/b.txt", text);
	CHECK(table->registerResource(&alphaAgain.context, &other, &handle) == Res::Result::Conflict);
	alphaAgain.Unload();

	// Global copy of the same id is shadowed by the mod copy.
	Owner globalAlpha(env, "res.alpha", D2RL::LoadScope::Global);
	const std::string globalText = "global";
	auto globalReg = Resource("data/global/d2rloader/res.alpha/g.txt", globalText);
	CHECK(table->registerResource(&globalAlpha.context, &globalReg, &handle) == Res::Result::Success);
	auto globalSame = Resource("data/global/d2rloader/res.alpha/a.txt", globalText);
	CHECK(table->registerResource(&globalAlpha.context, &globalSame, &handle) == Res::Result::Success);
	globalAlpha.Publish();
	CHECK(std::string(env.rt->resource.Resolve("data/global/d2rloader/res.alpha/a.txt")->size(), 'x').size() == 5);
	CHECK(env.rt->resource.Resolve("data/global/d2rloader/res.alpha/g.txt") != nullptr);

	// Quiesce closes, finalize erases.
	CHECK(env.core->Owners().QuiescePublished(alpha.key));
	CHECK(table->getRegistrationInfo(&alpha.context, first, &info) == Res::Result::Success);
	CHECK(info.state == Res::RegistrationState::Closing);
	CHECK(env.rt->resource.Resolve("data/global/d2rloader/res.alpha/a.txt")->size() == globalText.size());
	CHECK(table->registerResource(&alpha.context, &other, &handle) == Res::Result::OwnerInactive);
	const size_t before = env.rt->resource.EntryCount();
	alpha.Unload();
	CHECK_EQ(env.rt->resource.EntryCount(), before - 2);
}

// --- shared events ----------------------------------------------------------

namespace S = D2RL::SharedEvents;

static_assert(shared_events::Fnv1a64("CharacterCreate") == 0xc3e152aa628d4a14ULL);
static_assert(shared_events::Fnv1a64("Create") == 0x382a2aa3984474ddULL);

struct TooltipText {
	const char*                     text;
	std::vector<std::string>*       calls;
	int                             mode = 0; // 0 write, 1 crash, 2 bad length, 3 swap buffer
	const D2RL::SharedEventService* table  = nullptr;
	S::ListenerHandle               handle = 0;
};

void __cdecl OnTooltip(const D2RL::PluginContext* context, S::ItemTooltipEvent* event, void* userData) noexcept {
	auto* self = static_cast<TooltipText*>(userData);
	self->calls->push_back(std::string("tip:") + self->text + ":" + std::to_string(event->item) + ":" + std::to_string(event->capacity));
	if (self->table != nullptr) {
		self->table->unregisterItemTooltipListener(context, self->handle);
	}
	switch (self->mode) {
	case 1: *static_cast<volatile int*>(nullptr) = 1; break;
	case 2:
		std::memset(event->text, 'x', 8);
		event->length = 3; // text[3] is not the terminator
		break;
	case 3: {
		static char other[8] = "x";
		event->text   = other;
		event->length = 1;
		break;
	}
	default:
		std::memcpy(event->text, self->text, std::strlen(self->text) + 1);
		event->length = static_cast<uint32_t>(std::strlen(self->text));
		break;
	}
}

struct UiReply {
	S::UiMessageAction        action;
	std::vector<std::string>* calls;
	const char*               name;
};

S::UiMessageAction __cdecl OnUi(const D2RL::PluginContext*, const S::UiMessageEvent* event, void* userData) noexcept {
	auto* self = static_cast<UiReply*>(userData);
	self->calls->push_back(std::string(self->name) + ":" + event->target + ":" + event->command + ":"
	                       + std::to_string(static_cast<uint32_t>(event->characterHardcoreMode)));
	return self->action;
}

void SharedEvents() {
	Env         env;
	Owner       alpha(env, "se.alpha");
	Owner       beta(env, "se.beta");
	const auto* table = env.Table<D2RL::SharedEventService>(ServiceId::SharedEvent, 1, &alpha.context);
	std::vector<std::string> calls;
	TooltipText one {"one", &calls}, two {"two", &calls}, three {"three", &calls};

	S::ItemTooltipListener tip {S::ItemTooltipListenerSize, 0, 0, 0, S::ItemTooltipRegion::Description,
	                            S::ItemTooltipPosition::Top, S::ItemTooltipAnchor::None, S::ItemTooltipFallback::Omit,
	                            OnTooltip, &one};
	S::ListenerHandle handle = 5;
	CHECK(table->registerItemTooltipListener(&alpha.context, nullptr, &handle) == S::Result::InvalidArgument);
	CHECK_EQ(handle, 5ull); // listener checks come before the handle is cleared
	auto bad = tip;
	bad.structSize = 0x2f;
	CHECK(table->registerItemTooltipListener(&alpha.context, &bad, &handle) == S::Result::InvalidArgument);
	const auto unsupported = [&](auto mutate) {
		auto listener = tip;
		mutate(listener);
		return table->registerItemTooltipListener(&alpha.context, &listener, &handle) == S::Result::Unsupported;
	};
	CHECK(unsupported([](auto& l) { l.flags = 1; }));
	CHECK(unsupported([](auto& l) { l.region = static_cast<S::ItemTooltipRegion>(3); }));
	CHECK(unsupported([](auto& l) { l.position = static_cast<S::ItemTooltipPosition>(4); }));
	CHECK(unsupported([](auto& l) { l.anchor = static_cast<S::ItemTooltipAnchor>(11); }));
	CHECK(unsupported([](auto& l) { l.fallback = static_cast<S::ItemTooltipFallback>(3); }));
	CHECK(unsupported([](auto& l) { l.anchor = S::ItemTooltipAnchor::Defense; }));
	CHECK(unsupported([](auto& l) { l.fallback = S::ItemTooltipFallback::RegionTop; }));
	CHECK(unsupported([](auto& l) { l.position = S::ItemTooltipPosition::AboveAnchor; }));
	CHECK(unsupported([](auto& l) {
		l.position = S::ItemTooltipPosition::BelowAnchor;
		l.anchor   = S::ItemTooltipAnchor::Damage;
		l.region   = S::ItemTooltipRegion::ActionFooter;
	}));
	bad          = tip;
	bad.callback = nullptr;
	CHECK(table->registerItemTooltipListener(&alpha.context, &bad, &handle) == S::Result::InvalidArgument);
	CHECK(table->registerItemTooltipListener(nullptr, &tip, &handle) == S::Result::InvalidArgument);
	CHECK(table->registerItemTooltipListener(&alpha.context, &tip, nullptr) == S::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(table->registerItemTooltipListener(&stranger, &tip, &handle) == S::Result::OwnerInactive);

	S::ListenerHandle oneHandle = 0, twoHandle = 0, threeHandle = 0;
	CHECK(table->registerItemTooltipListener(&alpha.context, &tip, &oneHandle) == S::Result::Success);
	auto second     = tip;
	second.priority = 5;
	second.userData = &two;
	CHECK(table->registerItemTooltipListener(&alpha.context, &second, &twoHandle) == S::Result::Success);
	auto third     = tip;
	third.slot     = -1;
	third.position = S::ItemTooltipPosition::AboveAnchor;
	third.anchor   = S::ItemTooltipAnchor::Defense;
	third.fallback = S::ItemTooltipFallback::RegionBottom;
	third.userData = &three;
	CHECK(table->registerItemTooltipListener(&beta.context, &third, &threeHandle) == S::Result::Success);

	const void* item = reinterpret_cast<const void*>(uintptr_t {0x500});
	CHECK(env.rt->sharedEvent.DispatchItemTooltip(item).empty()); // nothing published yet
	CHECK(calls.empty());
	alpha.Publish();
	beta.Publish();
	auto contributions = env.rt->sharedEvent.DispatchItemTooltip(item);
	// Calls run by priority, then registration order; generation feeds the fake item handle.
	CHECK_EQ(calls.size(), size_t {3});
	CHECK_EQ(calls[0], "tip:two:" + std::to_string(0x500 + alpha.key.generation) + ":65536");
	CHECK(calls[1].rfind("tip:one:", 0) == 0 && calls[2].rfind("tip:three:", 0) == 0);
	// Layout order: slot ascending, priority descending, registration order.
	CHECK_EQ(contributions.size(), size_t {3});
	CHECK_EQ(contributions[0].text, std::string("\xC3\xBF" "c0three"));
	CHECK_EQ(contributions[1].text, std::string("\xC3\xBF" "c0two"));
	CHECK_EQ(contributions[2].text, std::string("\xC3\xBF" "c0one"));
	S::ItemTooltipPosition resolved {};
	CHECK(shared_events::ResolvePlacement(contributions[0], false, resolved) && resolved == S::ItemTooltipPosition::Bottom);
	CHECK(shared_events::ResolvePlacement(contributions[0], true, resolved) && resolved == S::ItemTooltipPosition::AboveAnchor);
	auto omitted     = contributions[0];
	omitted.fallback = S::ItemTooltipFallback::Omit;
	CHECK(!shared_events::ResolvePlacement(omitted, false, resolved));

	// Item text is reset to neutral white; footer text reaches the game without a color code.
	{
		Owner             regionOwner(env, "se.region");
		TooltipText       attribute {"attribute", &calls}, footer {"footer", &calls};
		S::ListenerHandle regionHandle = 0;
		auto              listener     = tip;
		listener.slot                  = 1;
		listener.region                = S::ItemTooltipRegion::Attributes;
		listener.userData              = &attribute;
		CHECK(table->registerItemTooltipListener(&regionOwner.context, &listener, &regionHandle) == S::Result::Success);
		listener.slot     = 2;
		listener.region   = S::ItemTooltipRegion::ActionFooter;
		listener.position = S::ItemTooltipPosition::Bottom;
		listener.userData = &footer;
		CHECK(table->registerItemTooltipListener(&regionOwner.context, &listener, &regionHandle) == S::Result::Success);
		regionOwner.Publish();
		const auto regions = env.rt->sharedEvent.DispatchItemTooltip(item);
		CHECK_EQ(regions.size(), size_t {5});
		CHECK_EQ(regions[3].text, std::string("\xC3\xBF" "c0attribute"));
		CHECK_EQ(regions[4].text, std::string("footer"));
		regionOwner.Unload();
	}

	// Faults: crash, unterminated length, replaced buffer. Each is reported and
	// quiesces its owner, as the reference ReportPluginRuntimeFault does. The
	// faulting owner's later listener is skipped; other owners still run.
	{
		Owner       crashOwner(env, "se.crash"), lengthOwner(env, "se.length"), swapOwner(env, "se.swap");
		TooltipText crash {"crash", &calls, 1}, length {"length", &calls, 2}, swap {"swap", &calls, 3};
		TooltipText skipped {"skipped", &calls};
		S::ListenerHandle faultHandle = 0;
		const auto add = [&](Owner& owner, TooltipText& text) {
			auto listener     = tip;
			listener.userData = &text;
			CHECK(table->registerItemTooltipListener(&owner.context, &listener, &faultHandle) == S::Result::Success);
		};
		add(crashOwner, crash);
		add(crashOwner, skipped);
		add(lengthOwner, length);
		add(swapOwner, swap);
		crashOwner.Publish();
		lengthOwner.Publish();
		swapOwner.Publish();
		calls.clear();
		contributions = env.rt->sharedEvent.DispatchItemTooltip(item);
		CHECK_EQ(contributions.size(), size_t {3});
		CHECK_EQ(calls.size(), size_t {6});
		for (const auto& call : calls) {
			CHECK(call.rfind("tip:skipped:", 0) != 0);
		}
		CHECK(crashOwner.State() == OwnerState::Quiesced);
		CHECK(lengthOwner.State() == OwnerState::Quiesced);
		CHECK(swapOwner.State() == OwnerState::Quiesced);
		CHECK(env.log.Has("Plugin se.crash failed in its item-tooltip listener."));
		CHECK(env.log.Has("Plugin se.length failed in its item-tooltip listener."));
		CHECK(env.log.Has("Plugin se.swap failed in its item-tooltip listener."));
		crashOwner.Unload();
		lengthOwner.Unload();
		swapOwner.Unload();
	}

	// Self-unregister from the callback.
	two.mode   = 0;
	one.mode   = 0;
	three.mode = 0;
	two.table  = table;
	two.handle = twoHandle;
	calls.clear();
	CHECK_EQ(env.rt->sharedEvent.DispatchItemTooltip(item).size(), size_t {3});
	CHECK(table->unregisterItemTooltipListener(&alpha.context, twoHandle) == S::Result::NotFound);
	CHECK(table->unregisterUiMessageListener(&alpha.context, oneHandle) == S::Result::NotFound);
	CHECK(table->unregisterItemTooltipListener(&beta.context, oneHandle) == S::Result::OwnerMismatch);
	CHECK(table->unregisterItemTooltipListener(&alpha.context, 0) == S::Result::InvalidArgument);

	// UI messages.
	std::vector<std::string> ui;
	UiReply first {S::UiMessageAction::Continue, &ui, "first"};
	UiReply consume {S::UiMessageAction::Consume, &ui, "consume"};
	UiReply never {S::UiMessageAction::Continue, &ui, "never"};
	S::UiMessageListener listener {S::UiMessageListenerSize, 0, 10, 0, OnUi, &first};
	auto badUi     = listener;
	badUi.reserved = 1;
	CHECK(table->registerUiMessageListener(&alpha.context, &badUi, &handle) == S::Result::Unsupported);
	badUi            = listener;
	badUi.structSize = 0x1f;
	CHECK(table->registerUiMessageListener(&alpha.context, &badUi, &handle) == S::Result::InvalidArgument);
	S::ListenerHandle uiFirst = 0;
	CHECK(table->registerUiMessageListener(&alpha.context, &listener, &uiFirst) == S::Result::Success);
	auto low     = listener;
	low.priority = -1;
	low.userData = &never;
	CHECK(table->registerUiMessageListener(&beta.context, &low, &handle) == S::Result::Success);
	auto mid     = listener;
	mid.priority = 0;
	mid.userData = &consume;
	CHECK(table->registerUiMessageListener(&beta.context, &mid, &handle) == S::Result::Success);
	const bool consumed = env.rt->sharedEvent.DispatchUiMessage(
		"CharacterCreate", "Create", nullptr, shared_events::Fnv1a64("CharacterCreate"), shared_events::Fnv1a64("Create"),
		S::CharacterHardcoreMode::Hardcore);
	CHECK(consumed);
	CHECK((ui == std::vector<std::string> {"first:CharacterCreate:Create:2", "consume:CharacterCreate:Create:2"}));
	// An invalid action is a fault: it is reported and quiesces that owner,
	// and the walk goes on with the other owners.
	Owner   gamma(env, "se.gamma");
	UiReply invalid {static_cast<S::UiMessageAction>(7), &ui, "invalid"};
	auto    bogus = listener;
	bogus.priority = 5;
	bogus.userData = &invalid;
	CHECK(table->registerUiMessageListener(&gamma.context, &bogus, &handle) == S::Result::Success);
	gamma.Publish();
	consume.action = S::UiMessageAction::Continue;
	ui.clear();
	CHECK(!env.rt->sharedEvent.DispatchUiMessage("Panel", "Open", "text", 1, 2, S::CharacterHardcoreMode::Unknown));
	CHECK_EQ(ui.size(), size_t {4});
	CHECK(gamma.State() == OwnerState::Quiesced);
	CHECK(env.log.Has("Plugin se.gamma failed in its UI-message listener."));
	gamma.Unload();
	const std::string longName(128, 'x');
	ui.clear();
	CHECK(!env.rt->sharedEvent.DispatchUiMessage(longName.c_str(), "Open", nullptr, 0, 0, S::CharacterHardcoreMode::Unknown));
	CHECK(ui.empty());

	// Quiesce stops the owner's listeners; finalize erases them.
	CHECK(env.core->Owners().QuiescePublished(alpha.key));
	ui.clear();
	consume.action = S::UiMessageAction::Continue;
	env.rt->sharedEvent.DispatchUiMessage("Panel", "Open", nullptr, 0, 0, S::CharacterHardcoreMode::Unknown);
	CHECK((ui == std::vector<std::string> {"consume:Panel:Open:0", "never:Panel:Open:0"}));
	CHECK(table->unregisterUiMessageListener(&alpha.context, uiFirst) == S::Result::Success);
	const size_t before = env.rt->sharedEvent.RegistrationCount();
	alpha.Unload();
	CHECK_EQ(env.rt->sharedEvent.RegistrationCount(), before - 1);
	beta.Unload();
	CHECK_EQ(env.rt->sharedEvent.RegistrationCount(), size_t {0});
}

// --- plugin communication ---------------------------------------------------

namespace PC = D2RL::PluginCommunication;

struct EventSink {
	std::vector<std::string>               calls;
	const D2RL::PluginCommunicationService* table   = nullptr;
	const D2RL::PluginContext*             context = nullptr;
	int                                    mode    = 0; // 0 record, 1 crash, 2 republish, 3 unsubscribe self
	PC::SubscriptionHandle                 handle  = 0;
	PC::Result                             inner   = PC::Result::Success;
};

void __cdecl OnEvent(const D2RL::PluginContext* context, const PC::EventView* view, void* userData) noexcept {
	auto* sink = static_cast<EventSink*>(userData);
	sink->calls.push_back(std::string(context->pluginId) + ":" + view->publisherPluginId + ":" + view->name + ":"
	                      + std::to_string(view->eventVersion) + ":" + std::to_string(view->dataSize) + ":"
	                      + (view->data != nullptr ? std::string(static_cast<const char*>(view->data), view->dataSize) : "-"));
	if (sink->mode == 1) {
		*static_cast<volatile int*>(nullptr) = 1;
	} else if (sink->mode == 2) {
		PC::PublishEventRequest request {PC::PublishEventRequestSize, 0, "loop", 1, 0, nullptr};
		const auto result = sink->table->publishEvent(sink->context, &request);
		if (result != PC::Result::Success) {
			sink->inner = result; // keep the innermost refusal
		}
	} else if (sink->mode == 3 && context == sink->context) {
		sink->inner = sink->table->unsubscribeEvent(context, sink->handle);
	}
}

void Communication() {
	using communication::IsValidName;
	CHECK(IsValidName("a"));
	CHECK(IsValidName("my.plugin-2_x"));
	CHECK(!IsValidName(""));
	CHECK(!IsValidName("Upper"));
	CHECK(!IsValidName(".lead"));
	CHECK(!IsValidName("trail-"));
	CHECK(!IsValidName("a..b"));
	CHECK(!IsValidName("a-_b"));
	CHECK(IsValidName(std::string(127, 'a').c_str()));
	CHECK(!IsValidName(std::string(128, 'a').c_str()));

	Env         env;
	Owner       provider(env, "pc.provider");
	Owner       consumer(env, "pc.consumer");
	Owner       third(env, "pc.third");
	const auto* table = env.Table<D2RL::PluginCommunicationService>(ServiceId::PluginCommunication, 1, &provider.context);
	const int   serviceTable[4] {1, 2, 3, 4};

	PC::PublishServiceRequest publish {PC::PublishServiceRequestSize, 0, "math", 2, sizeof(serviceTable), serviceTable};
	auto bad = publish;
	bad.flags = 1;
	CHECK(table->publishService(&provider.context, &bad) == PC::Result::InvalidArgument);
	bad      = publish;
	bad.name = "Bad Name";
	CHECK(table->publishService(&provider.context, &bad) == PC::Result::InvalidArgument);
	bad                = publish;
	bad.serviceVersion = 0;
	CHECK(table->publishService(&provider.context, &bad) == PC::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(table->publishService(&stranger, &publish) == PC::Result::OwnerInactive);
	CHECK(table->publishService(&provider.context, &publish) == PC::Result::Success);
	CHECK(table->publishService(&provider.context, &publish) == PC::Result::AlreadyPublished);

	PC::AcquireServiceRequest acquire {PC::AcquireServiceRequestSize, 0, "pc.provider", "math", 1, 8};
	PC::AcquiredService       acquired {PC::AcquiredServiceSize};
	PC::AcquiredService       small {0x1f};
	CHECK(table->acquireService(&consumer.context, &acquire, &small) == PC::Result::InvalidArgument);
	// A provider still loading has not published its services yet.
	CHECK(table->acquireService(&consumer.context, &acquire, &acquired) == PC::Result::NotFound);
	CHECK_EQ(acquired.structSize, PC::AcquiredServiceSize);
	provider.Publish();
	auto tooNew           = acquire;
	tooNew.minimumVersion = 3;
	CHECK(table->acquireService(&consumer.context, &tooNew, &acquired) == PC::Result::UnsupportedVersion);
	auto tooBig             = acquire;
	tooBig.minimumTableSize = 32;
	CHECK(table->acquireService(&consumer.context, &tooBig, &acquired) == PC::Result::TableTooSmall);
	auto zero           = acquire;
	zero.minimumVersion = 0;
	CHECK(table->acquireService(&consumer.context, &zero, &acquired) == PC::Result::InvalidArgument);
	CHECK(table->acquireService(&provider.context, &acquire, &acquired) == PC::Result::DependencyCycle);
	CHECK(table->acquireService(&consumer.context, &acquire, &acquired) == PC::Result::Success);
	CHECK(acquired.table == serviceTable && acquired.serviceVersion == 2 && acquired.tableSize == sizeof(serviceTable));
	const PC::ServiceHandle consumerHandle = acquired.handle;
	CHECK_EQ(consumerHandle, 1ull);

	// consumer publishes; provider acquiring it would close a cycle.
	consumer.Publish();
	PC::PublishServiceRequest back {PC::PublishServiceRequestSize, 0, "back", 1, sizeof(serviceTable), serviceTable};
	CHECK(table->publishService(&consumer.context, &back) == PC::Result::Success);
	PC::AcquireServiceRequest backAcquire {PC::AcquireServiceRequestSize, 0, "pc.consumer", "back", 1, 4};
	CHECK(table->acquireService(&provider.context, &backAcquire, &acquired) == PC::Result::DependencyCycle);
	CHECK(table->acquireService(&third.context, &backAcquire, &acquired) == PC::Result::Success);
	const PC::ServiceHandle thirdHandle = acquired.handle;
	const auto edges = env.rt->communication.ServiceHandleEdges();
	CHECK_EQ(edges.size(), size_t {2});
	CHECK(edges[0].first == consumer.key && edges[0].second == provider.key);

	CHECK(table->releaseService(&consumer.context, 0) == PC::Result::InvalidArgument);
	CHECK(table->releaseService(&consumer.context, 999) == PC::Result::NotFound);
	CHECK(table->releaseService(&consumer.context, thirdHandle) == PC::Result::OwnerMismatch);
	CHECK(table->releaseService(&third.context, thirdHandle) == PC::Result::Success);

	// Events. Subscriptions may come before the publisher exists.
	EventSink sink;
	sink.table   = table;
	sink.context = &third.context;
	PC::EventSubscription subscription {PC::EventSubscriptionSize, 0, "pc.provider", "tick", 2, 3, OnEvent, &sink};
	PC::SubscriptionHandle subHandle = 9;
	auto badSub              = subscription;
	badSub.publisherPluginId = nullptr;
	CHECK(table->subscribeEvent(&third.context, &badSub, &subHandle) == PC::Result::InvalidArgument);
	CHECK_EQ(subHandle, 0ull);
	badSub                = subscription;
	badSub.minimumVersion = 0;
	CHECK(table->subscribeEvent(&third.context, &badSub, &subHandle) == PC::Result::InvalidArgument);
	CHECK(table->subscribeEvent(&third.context, &subscription, &subHandle) == PC::Result::Success);
	PC::SubscriptionHandle consumerSub = 0;
	CHECK(table->subscribeEvent(&consumer.context, &subscription, &consumerSub) == PC::Result::Success);

	PC::PublishEventRequest event {PC::PublishEventRequestSize, 0, "tick", 2, 4, "data"};
	CHECK(table->publishEvent(&third.context, &event) == PC::Result::OwnerInactive); // still loading
	auto badEvent     = event;
	badEvent.dataSize = PC::MaxEventDataBytes + 1;
	CHECK(table->publishEvent(&provider.context, &badEvent) == PC::Result::InvalidArgument);
	badEvent      = event;
	badEvent.data = nullptr;
	CHECK(table->publishEvent(&provider.context, &badEvent) == PC::Result::InvalidArgument);
	CHECK(table->publishEvent(&provider.context, &event) == PC::Result::Success);
	// third is staged until published; consumer is active.
	CHECK((sink.calls == std::vector<std::string> {"pc.consumer:pc.provider:tick:2:4:data"}));
	third.Publish();
	sink.calls.clear();
	auto oldVersion         = event;
	oldVersion.eventVersion = 1;
	CHECK(table->publishEvent(&provider.context, &oldVersion) == PC::Result::Success);
	auto tiny     = event;
	tiny.dataSize = 2;
	CHECK(table->publishEvent(&provider.context, &tiny) == PC::Result::Success);
	CHECK(sink.calls.empty());
	CHECK(table->publishEvent(&provider.context, &event) == PC::Result::Success);
	CHECK_EQ(sink.calls.size(), size_t {2});

	// Unsubscribe from inside the callback.
	sink.mode   = 3;
	sink.handle = subHandle;
	sink.calls.clear();
	CHECK(table->publishEvent(&provider.context, &event) == PC::Result::Success);
	CHECK(sink.inner == PC::Result::Success);
	CHECK(table->unsubscribeEvent(&third.context, subHandle) == PC::Result::NotFound);
	CHECK(table->unsubscribeEvent(&provider.context, consumerSub) == PC::Result::OwnerMismatch);

	// Nesting: an event handler that republishes to itself stops at 64.
	sink.mode = 2;
	PC::EventSubscription loop {PC::EventSubscriptionSize, 0, "pc.third", "loop", 1, 0, OnEvent, &sink};
	PC::SubscriptionHandle loopHandle = 0;
	CHECK(table->subscribeEvent(&third.context, &loop, &loopHandle) == PC::Result::Success);
	sink.calls.clear();
	PC::PublishEventRequest loopEvent {PC::PublishEventRequestSize, 0, "loop", 1, 0, nullptr};
	sink.inner = PC::Result::Success;
	CHECK(table->publishEvent(&third.context, &loopEvent) == PC::Result::Success);
	CHECK(sink.inner == PC::Result::LimitExceeded);
	CHECK_EQ(sink.calls.size(), size_t {PluginCommunicationServiceProvider::MaxEventNesting});
	CHECK(sink.calls[0] == "pc.third:pc.third:loop:1:0:-");

	// A faulting subscriber is quiesced; the publisher gets CallbackFault.
	sink.mode = 1;
	CHECK(table->publishEvent(&third.context, &loopEvent) == PC::Result::CallbackFault);
	CHECK(env.log.Has("An inter-plugin event callback failed. OpenLoader stopped callbacks for that plugin."));
	CHECK(third.State() == OwnerState::Quiesced);
	sink.mode = 0;
	sink.calls.clear();
	CHECK(table->publishEvent(&provider.context, &event) == PC::Result::Success);
	CHECK((sink.calls == std::vector<std::string> {"pc.consumer:pc.provider:tick:2:4:data"}));

	// Quiesce of the provider hides its services; finalize drops the handles.
	CHECK(env.core->Owners().QuiescePublished(provider.key));
	CHECK(table->acquireService(&consumer.context, &acquire, &acquired) == PC::Result::NotFound);
	CHECK_EQ(env.rt->communication.AcquisitionCount(), size_t {1});
	provider.Unload();
	CHECK_EQ(env.rt->communication.AcquisitionCount(), size_t {0});
	CHECK(table->releaseService(&consumer.context, consumerHandle) == PC::Result::NotFound);
	consumer.Unload();
	third.Unload();
	CHECK_EQ(env.rt->communication.PublicationCount(), size_t {0});
	CHECK_EQ(env.rt->communication.SubscriptionCount(), size_t {0});
}

void ConcurrentUnsubscribe() {
	// Unsubscribe from another thread waits for an in-flight callback.
	Env         env;
	Owner       owner(env, "pc.wait");
	owner.Publish();
	const auto* table = env.Table<D2RL::PluginCommunicationService>(ServiceId::PluginCommunication, 1, &owner.context);
	struct Slow {
		std::atomic<int> state {0};
	};
	static Slow slow;
	PC::EventSubscription subscription {PC::EventSubscriptionSize, 0, "pc.wait", "slow", 1, 0,
	                                    [](const D2RL::PluginContext*, const PC::EventView*, void*) noexcept {
		                                    slow.state = 1;
		                                    while (slow.state == 1) {
			                                    std::this_thread::yield();
		                                    }
	                                    },
	                                    nullptr};
	PC::SubscriptionHandle handle = 0;
	CHECK(table->subscribeEvent(&owner.context, &subscription, &handle) == PC::Result::Success);
	std::thread publisher([&] {
		PC::PublishEventRequest event {PC::PublishEventRequestSize, 0, "slow", 1, 0, nullptr};
		table->publishEvent(&owner.context, &event);
	});
	while (slow.state != 1) {
		std::this_thread::yield();
	}
	std::atomic<bool> done {false};
	std::thread       remover([&] {
        CHECK(table->unsubscribeEvent(&owner.context, handle) == PC::Result::Success);
        done = true;
    });
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	CHECK(!done);
	slow.state = 2;
	publisher.join();
	remover.join();
	CHECK(done);
}

}

int main() {
	openloader::test::DisableErrorDialogs();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const std::vector<std::pair<const char*, void (*)()>> tests {
		{"tables", Tables},
		{"lifecycle", Lifecycle},
		{"monster_death_fault", MonsterDeathFault},
		{"fatal_dump_own_fault", FatalDumpCarriesOwnFault},
		{"gameplay_fault_window", GameplayFaultWindow},
		{"gameplay_join", GameplayJoin},
		{"gameplay_host_session", GameplayHostSession},
		{"gameplay_end_before_client_clears", GameplayEndBeforeClientClears},
		{"gameplay_client_clears_before_end", GameplayClientClearsBeforeEnd},
		{"gameplay_fast_reenter", GameplayFastReenter},
		{"gameplay_deferred_quest_baseline", GameplayDeferredQuestBaseline},
		{"gameplay_per_difficulty_quests", GameplayPerDifficultyQuests},
		{"gameplay_poll_then_host_create_and_end", GameplayPollThenHostCreateAndEnd},
		{"gameplay_unobserved_host_create_and_end", GameplayUnobservedHostCreateAndEnd},
		{"gameplay_late_host_create", GameplayLateHostCreate},
		{"gameplay_poll_then_host_reenter", GameplayPollThenHostReenter},
		{"lifecycle_shutdown_drains_in_flight", LifecycleShutdownDrainsInFlight},
		{"lifecycle_shutdown_waits_for_fault", LifecycleShutdownWaitsForFaultClassification},
		{"gameplay_invalid_and_transient", GameplayInvalidAndTransient},
		{"gameplay_reentrant_poll", GameplayReentrantPoll},
		{"gameplay_hooks_independent", GameplayHooksIndependent},
		{"lifecycle_v2_abi_coexistence", LifecycleV2AbiAndCoexistence},
		{"lifecycle_v2_default_behavior", LifecycleV2DefaultBehavior},
		{"lifecycle_v2_hooked_behavior", LifecycleV2HookedBehavior},
		{"threads", Threads},
		{"localization", Localization},
		{"resources", Resources},
		{"shared_events", SharedEvents},
		{"communication", Communication},
		{"concurrent_unsubscribe", ConcurrentUnsubscribe},
	};
	for (const auto& [name, test] : tests) {
		test();
		std::printf("%s passed\n", name);
	}
	std::printf("%zu runtime unit tests passed\n", tests.size());
	return g_failures;
}
