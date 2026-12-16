// Loads the fixture plugin DLLs through openloader::core. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/api/ol_dispatch.h>
#include <openloader/compat/lifecycle_v2.hpp>
#include <openloader/core/core.h>
#include <openloader/core/host_session.h>
#include <openloader/core/settings.h>
#include <openloader/core/startup_settings.h>
#include <openloader/dev_session.h>
#include <openloader/host/backend/ui_ext.h>
#include <openloader/client/ui_ext.h>
#include <openloader/host/backend/ui.h>
#include <openloader/net.h>
#include <openloader/presentation.h>
#include <openloader/runtime/runtime_services.h>
#include "d2rgs_loopback_helper.h"
#include "olw_net.h"

#include <D2RLPlugin/diagnostics.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "test_support.h"
#include FIXTURE_PATHS_HEADER

using namespace openloader::core;
using openloader::test::FindLoaded;
using openloader::test::FindRecord;
using openloader::test::HasRecord;
using openloader::test::Records;
using D2RL::LoadScope;
using D2RL::ServiceId;
using D2RL::ServiceQueryResult;
namespace fs = std::filesystem;

extern "C" void __cdecl D2RLTestRecord(const char* line);

namespace {

const int MutationTable = 0x19;

// Stands in for the Mutation lane so queries can succeed.
struct MutationStub final : ServiceProvider {
	ServiceId   Id() const noexcept override { return ServiceId::Mutation; }
	uint32_t    Version() const noexcept override { return 1; }
	const void* Table() const noexcept override { return &MutationTable; }
};

std::string IdOf(const OwnerKey& key) {
	Core* core = Core::Active();
	auto  runtime = core != nullptr ? core->ResolveRuntime(key.context) : nullptr;
	return runtime ? runtime->id : "?";
}

void Record(const std::string& line) {
	D2RLTestRecord(line.c_str());
}

// Records owner phases, and can fail publication for one plugin id.
struct PhaseRecorder final : OwnerLifecycleHook {
	std::string failPublishFor;
	bool PublishOwner(const OwnerKey& key) noexcept override {
		const std::string id = IdOf(key);
		Record("publish:" + id);
		return id != failPublishFor;
	}
	void QuiesceOwner(const OwnerKey& key) noexcept override { Record("quiesce:" + IdOf(key)); }
	void FinalizeOwner(const OwnerKey& key) noexcept override { Record("finalize:" + IdOf(key)); }
};

struct PatchRecorder final : PatchApiBackend {
	bool PatchBytes(const OwnerKey&, uint64_t, const void*, uint32_t, const void*, uint32_t) noexcept override { return true; }
	bool PatchFill(const OwnerKey&, uint64_t, const void*, uint32_t, uint8_t, uint32_t) noexcept override { return true; }
	bool PatchWrite(const OwnerKey&, uint64_t, const void*, uint32_t, uint64_t, uint32_t) noexcept override { return true; }
	bool PatchRel32(const OwnerKey&, uint64_t, const void*, uint32_t, uint64_t, uint32_t, D2RL::Rel32PatchKind) noexcept override {
		return true;
	}
	bool CheckExpectedBytes(const OwnerKey&, uint64_t, const void*, uint32_t) noexcept override { return true; }
	bool InstallInlineHook(const OwnerKey&, const D2RL::InlineHookRegistration&) noexcept override { return true; }
};

// Stands in for the seam's cleanup of an owner's hooks.
struct HookRecorder final : PluginObserver {
	void OnPluginRolledBack(const PluginRuntime& runtime) noexcept override { Record("removehooks:" + runtime.id); }
	void OnPluginUnloading(const PluginRuntime& runtime) noexcept override { Record("removehooks:" + runtime.id); }
	void OnPluginDisabled(const PluginRuntime& runtime) noexcept override { Record("disabled:" + runtime.id); }
};

struct EdgeSource final : DependencySource {
	std::vector<std::pair<OwnerKey, OwnerKey>> edges;
	std::vector<std::pair<OwnerKey, OwnerKey>> ServiceHandleEdges() override { return edges; }
};

// Keeps every core log line and still writes it to the default sink.
struct RecordingLog final : LogSink {
	std::vector<std::string> lines;
	std::mutex               mutex;
	void Write(LogLevel level, std::string_view message) noexcept override {
		try {
			std::lock_guard lock(mutex);
			lines.emplace_back(message);
		} catch (...) {
		}
		DefaultLogSink().Write(level, message);
	}
};

struct Host {
	RecordingLog           log;
	InMemoryConsoleBackend console;
	PhaseRecorder          phases;
	PatchRecorder          patching;
	HookRecorder           hooks;
	EdgeSource             dependencies;
	MutationStub           mutation;
	bool                   inGameplay = false;
	bool                   fatal      = false;
	// Runs between a plugin's final fault check and its publication.
	std::function<void(const PluginRuntime&)> beforePublish;
	// Runs after a plugin's post-publish fault check, before its record is added and its commands are published.
	std::function<void(const PluginRuntime&)> afterFaultCheck;
	FaultPolicy            policy     = FaultPolicy::Disable;
	std::unique_ptr<Core>  core;

	explicit Host(uintptr_t gameImage = 0, fs::path hostConfigPath = {}) {
		CoreOptions options;
		options.gameImageBase  = gameImage;
		options.hostConfigPath = std::move(hostConfigPath);
		options.log            = &log;
		options.console        = &console;
		options.patching       = &patching;
		options.observer       = &hooks;
		options.dependencies   = &dependencies;
		options.isInGameplay   = [this] { return inGameplay; };
		options.fatalFault     = [this] { fatal = true; };
		options.beforePublish  = [this](const PluginRuntime& runtime) {
			if (beforePublish) beforePublish(runtime);
		};
		options.afterFaultCheck = [this](const PluginRuntime& runtime) {
			if (afterFaultCheck) afterFaultCheck(runtime);
		};
		options.faultPolicy    = [this](std::string_view) { return policy; };
		core                   = std::make_unique<Core>(options);
		CHECK(core->Services().Register(mutation));
		core->Owners().AddHook(&phases);
	}
	~Host() {
		if (core) {
			core->UnloadLoadedPlugins();
			core->Owners().RemoveHook(&phases);
		}
	}
};

struct Game {
	fs::path       root;
	LoaderSettings settings;

	explicit Game(const std::string& name) {
		// One folder per run: the same scenario started twice at once (ctest -j, two builds) must not share it.
		root = fs::path(FIXTURE_WORK_DIR) / (name + "-" + std::to_string(GetCurrentProcessId()));
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root);
		settings.gameDirectory = root;
		settings.activeMod     = "testmod";
		settings.exeBase       = 0x140000000;
		settings.buildVersion  = "3.3";
		settings.buildName     = "test";
	}

	Game(const Game&)            = delete;
	Game& operator=(const Game&) = delete;
	~Game() {
		std::error_code error;
		fs::remove_all(root, error);
	}

	fs::path Put(const wchar_t* fixture, LoadScope scope, const std::wstring& fileName) const {
		const fs::path directory = ResolveScope(settings, scope).pluginDirectory;
		fs::create_directories(directory);
		const fs::path target = directory / fileName;
		openloader::test::CopyFile(fixture, target);
		return target;
	}
};

bool IsMapped(const fs::path& path) {
	return GetModuleHandleW(path.c_str()) != nullptr;
}

const LoadEvent& Expect(const LoadReport& report, LoadEventKind kind, const wchar_t* file, const char* title,
                        const char* detail = nullptr) {
	const LoadEvent* event = report.FindByFile(kind, file);
	if (event == nullptr) {
		std::fprintf(stderr, "no event of kind %d for %ls\n", static_cast<int>(kind), file);
		for (const auto& e : report.events) {
			std::fprintf(stderr, "  kind=%d %ls: %s / %s\n", static_cast<int>(e.kind), e.path.c_str(), e.title.c_str(), e.detail.c_str());
		}
	}
	CHECK(event != nullptr);
	if (event->title != title || (detail != nullptr && event->detail != detail)) {
		std::fprintf(stderr, "event for %ls: '%s' / '%s'\n", file, event->title.c_str(), event->detail.c_str());
	}
	CHECK_EQ(event->title, std::string(title));
	if (detail != nullptr) {
		CHECK_EQ(event->detail, std::string(detail));
	}
	return *event;
}

std::vector<std::string> LoadSequence() {
	std::vector<std::string> ids;
	for (const auto& record : Records()) {
		if (record.rfind("load:", 0) == 0) {
			const auto end = record.find(':', 5);
			ids.push_back(record.substr(5, end - 5));
		}
	}
	return ids;
}

std::vector<std::string> RecordsMatching(std::initializer_list<const char*> prefixes) {
	std::vector<std::string> lines;
	for (const auto& record : Records()) {
		for (const char* prefix : prefixes) {
			if (record.rfind(prefix, 0) == 0) {
				lines.push_back(record);
				break;
			}
		}
	}
	return lines;
}

std::string ReadFile(const fs::path& path) {
	std::ifstream in(path, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

// --- scenarios ---------------------------------------------------------------

void Discovery() {
	Game game("discovery");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	game.Put(FIXTURE_DLL_shared, LoadScope::Global, L"shared.dll");
	const auto plugins = ResolveScope(game.settings, LoadScope::Mod).pluginDirectory;
	fs::create_directories(plugins / L"folder.dll");
	std::ofstream(plugins / L"readme.txt") << "not a plugin";

	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), size_t {0});
	CHECK(HasRecord("load:good.plugin:200:4:1"));
	CHECK(HasRecord("load:shared.plugin:200:4:2"));
	CHECK((LoadSequence() == std::vector<std::string> {"good.plugin", "shared.plugin"}));

	const auto loaded = host.core->LoadedPlugins();
	const auto  good  = FindLoaded(loaded, "good.plugin");
	CHECK(good.has_value() && good->scope == LoadScope::Mod);
	const D2RL::PluginContext* context = good->context;
	CHECK_EQ(context->contextSize, 200u);
	CHECK(context->api == &Core::Api());
	CHECK_EQ(context->exeBase, uintptr_t {0x140000000});
	CHECK_EQ(std::string(context->activeMod), std::string("testmod"));
	CHECK_EQ(std::string(context->pluginId), std::string("good.plugin"));
	CHECK(fs::path(context->pluginPath) == plugins / L"good.dll");
	CHECK(fs::path(context->pluginDirectory) == plugins);
	CHECK(fs::path(context->scopeRootDirectory) == game.root / L"mods" / L"testmod");
	CHECK(fs::path(context->modDirectory) == game.root / L"mods" / L"testmod");
	CHECK(fs::path(context->pluginConfigPath) == game.root / L"mods/testmod/d2rloader/config/good.plugin.toml");
	CHECK(fs::path(context->pluginLogPath) == game.root / L"mods/testmod/d2rloader/logs/good.plugin.log");
	CHECK_EQ(std::string(context->buildVersion), std::string("3.3"));

	const auto  shared = FindLoaded(loaded, "shared.plugin");
	CHECK(fs::path(shared->context->scopeRootDirectory) == game.root);
	CHECK(fs::path(shared->context->modDirectory) == game.root / L"mods" / L"testmod");
}

void GoodAbi() {
	Game game("good_abi");
	game.Put(FIXTURE_DLL_abi2, LoadScope::Global, L"abi2.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	// ABI 2 plugins get the accepted ABI in their context and the Shared role.
	CHECK(HasRecord("load:abi.two:200:2:2"));
	const auto runtime = host.core->ResolveRuntime(FindLoaded(host.core->LoadedPlugins(), "abi.two")->context);
	CHECK(runtime->flags == D2RL::PluginFlags::Shared);
}

void BadAbi() {
	Game game("bad_abi");
	const auto old    = game.Put(FIXTURE_DLL_abi_old, LoadScope::Mod, L"abi_old.dll");
	const auto newer  = game.Put(FIXTURE_DLL_abi_new, LoadScope::Mod, L"abi_new.dll");
	const auto none   = game.Put(FIXTURE_DLL_no_manifest, LoadScope::Mod, L"no_manifest.dll");
	const auto infoLo = game.Put(FIXTURE_DLL_info_abi_old, LoadScope::Mod, L"info_old.dll");
	const auto infoHi = game.Put(FIXTURE_DLL_info_abi_new, LoadScope::Mod, L"info_new.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	// The newer fixtures declare ABI 5 or above; ABI 5 loads and anything above is refused.
	const auto newerAbi = ReadManifestAbi(FIXTURE_DLL_abi_new);
	CHECK(newerAbi.has_value());
	const bool newerLoads = *newerAbi <= MaxPluginAbi;
	CHECK_EQ(report.Count(LoadEventKind::Loaded), newerLoads ? size_t {2} : size_t {0});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), newerLoads ? size_t {3} : size_t {5});
	CHECK_EQ(report.Count(LoadEventKind::Failed), size_t {0});
	// A manifest ABI below 2 keeps the missing-manifest title; only
	// the PluginInfo check says "Plugin is too old".
	Expect(report, LoadEventKind::Rejected, L"abi_old.dll", "Plugin is not compatible with this OpenLoader version",
	       "Plugin ABI 1 is too old; OpenLoader requires ABI 2 or newer");
	if (!newerLoads) {
		Expect(report, LoadEventKind::Rejected, L"abi_new.dll", "Plugin needs a newer OpenLoader version",
		       ("Plugin ABI " + std::to_string(*newerAbi) + "; this OpenLoader supports up to ABI 5").c_str());
	}
	Expect(report, LoadEventKind::Rejected, L"no_manifest.dll", "Plugin is not compatible with this OpenLoader version",
	       "This looks like an old alpha plugin. Update the plugin before using it");
	Expect(report, LoadEventKind::Rejected, L"info_old.dll", "Plugin is too old");
	if (!newerLoads) {
		Expect(report, LoadEventKind::Rejected, L"info_new.dll", "Plugin needs a newer OpenLoader version");
	}
	for (const auto& path : {old, none, infoLo}) {
		CHECK(!IsMapped(path));
	}
	if (!newerLoads) {
		CHECK(!IsMapped(newer) && !IsMapped(infoHi));
	}
	CHECK_EQ(LoadSequence().empty(), !newerLoads);
	CHECK_EQ(host.core->Owners().Count(), newerLoads ? size_t {2} : size_t {0});
}

void MissingExport() {
	Game game("missing_export");
	const auto path = game.Put(FIXTURE_DLL_missing_load, LoadScope::Mod, L"missing_load.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Rejected, L"missing_load.dll", "Plugin is missing required entry points",
	       "The plugin must provide D2RLoaderGetPluginInfo and D2RLoaderLoadPlugin");
	CHECK(!IsMapped(path));
}

void InvalidInfo() {
	Game game("invalid_info");
	game.Put(FIXTURE_DLL_bad_id, LoadScope::Mod, L"bad_id.dll");
	game.Put(FIXTURE_DLL_reserved_id, LoadScope::Mod, L"reserved_id.dll");
	game.Put(FIXTURE_DLL_no_author, LoadScope::Mod, L"no_author.dll");
	game.Put(FIXTURE_DLL_small_info, LoadScope::Mod, L"small_info.dll");
	game.Put(FIXTURE_DLL_no_role, LoadScope::Mod, L"no_role.dll");
	game.Put(FIXTURE_DLL_unknown_flags, LoadScope::Mod, L"unknown_flags.dll");
	game.Put(FIXTURE_DLL_mod_only, LoadScope::Mod, L"mod_only.dll");
	game.Put(FIXTURE_DLL_mod_only, LoadScope::Global, L"mod_only_global.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Rejected, L"bad_id.dll", "Plugin id is invalid");
	Expect(report, LoadEventKind::Rejected, L"reserved_id.dll", "Plugin id is reserved by OpenLoader",
	       "The id 'd2rloader.extra' cannot be used by third-party plugins");
	Expect(report, LoadEventKind::Rejected, L"no_author.dll", "Plugin information is missing or invalid",
	       "The plugin is missing one of: id, name, or author");
	Expect(report, LoadEventKind::Rejected, L"small_info.dll", "Plugin information is missing or invalid",
	       "The plugin information is incomplete (48 bytes; expected at least 52)");
	Expect(report, LoadEventKind::Rejected, L"no_role.dll", "Plugin execution role is invalid");
	Expect(report, LoadEventKind::Rejected, L"unknown_flags.dll", "Plugin flags are invalid");
	Expect(report, LoadEventKind::Rejected, L"mod_only_global.dll", "Plugin is mod-only");
	Expect(report, LoadEventKind::Loaded, L"mod_only.dll", "Loaded mod plugin 'mod.only'");
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
}

void DuplicateSameScope() {
	Game game("duplicate_same_scope");
	game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"a.dll");
	const auto second = game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"b.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Loaded, L"a.dll", "Loaded mod plugin 'shared.plugin'");
	Expect(report, LoadEventKind::Discarded, L"b.dll", "Another plugin with this id was discovered",
	       "Plugin id 'shared.plugin' is already in use by a mod plugin");
	CHECK(!IsMapped(second));
	CHECK_EQ(host.core->LoadedPlugins().size(), size_t {1});

	const LoadReport again = host.core->LoadStartupPlugins(game.settings);
	Expect(again, LoadEventKind::Rejected, L"b.dll", "Another plugin with this id is already loaded",
	       "Plugin id 'shared.plugin' is already in use by a mod plugin");
	CHECK(!IsMapped(second));
	CHECK_EQ(host.core->LoadedPlugins().size(), size_t {1});
}

void ModBeatsGlobal() {
	Game game("mod_beats_global");
	game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"shared.dll");
	const auto global = game.Put(FIXTURE_DLL_shared, LoadScope::Global, L"shared.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	const auto& discarded = Expect(report, LoadEventKind::Discarded, L"shared.dll", "mod version selected by active mod",
	                               "The active mod provides plugin 'shared.plugin'");
	CHECK(discarded.scope == LoadScope::Global);
	CHECK(!IsMapped(global));
	const auto loaded = host.core->LoadedPlugins();
	CHECK(loaded.size() == 1 && loaded[0].scope == LoadScope::Mod);
}

void ModBeatsGlobalOrdered() {
	Game game("mod_beats_global_ordered");
	game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"shared.dll");
	const auto global = game.Put(FIXTURE_DLL_shared, LoadScope::Global, L"shared.dll");
	game.settings.loadOrder = {"shared.plugin"};
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	const auto& dropped = Expect(report, LoadEventKind::Discarded, L"shared.dll", "mod version selected by active mod",
	                             "The active mod provides plugin 'shared.plugin'");
	CHECK(dropped.scope == LoadScope::Global);
	CHECK(!IsMapped(global));
	const auto loaded = host.core->LoadedPlugins();
	CHECK(loaded.size() == 1 && loaded[0].scope == LoadScope::Mod);
}

void LoadOrderStar() {
	Game game("load_order_star");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	const auto copy = game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a_copy.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"order_b.dll");
	game.Put(FIXTURE_DLL_order_c, LoadScope::Mod, L"order_c.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Global, L"good.dll");
	game.settings.loadOrder = {"order.c", "*", "order.a"};
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK((LoadSequence() == std::vector<std::string> {"order.c", "order.b", "good.plugin", "order.a"}));
	Expect(report, LoadEventKind::Discarded, L"order_a_copy.dll", "Another plugin with this id was discovered",
	       "Plugin id 'order.a' is already in use by a mod plugin");
	CHECK(!IsMapped(copy));
}

void LoadOrderNoStar() {
	Game game("load_order_no_star");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"order_b.dll");
	game.Put(FIXTURE_DLL_order_c, LoadScope::Global, L"order_c.dll");
	game.settings.loadOrder = {"order.c", "order.b"};
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK((LoadSequence() == std::vector<std::string> {"order.c", "order.b", "order.a"}));
}

void LoadOrderUnmatched() {
	Game game("load_order_unmatched");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"order_b.dll");
	game.settings.loadOrder = {"missing.id", "order.b"};
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	const LoadEvent* unmatched = report.FindById(LoadEventKind::OrderEntryUnmatched, "missing.id");
	CHECK(unmatched != nullptr);
	CHECK_EQ(unmatched->detail, std::string("Plugin load order entry 'missing.id' does not match an enabled plugin"));
	CHECK((LoadSequence() == std::vector<std::string> {"order.b", "order.a"}));

	// An order with only "*" keeps discovery order.
	openloader::test::ClearRecords();
	host.core->UnloadLoadedPlugins();
	game.settings.loadOrder = {"*"};
	host.core->LoadStartupPlugins(game.settings);
	CHECK((LoadSequence() == std::vector<std::string> {"order.a", "order.b"}));
}

void ScopeDisabled() {
	Game game("scope_disabled");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Global, L"order_b.dll");
	{
		game.settings.allowModExtensions = false;
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		const LoadEvent* disabled = nullptr;
		for (const auto& event : report.events) {
			if (event.kind == LoadEventKind::ScopeDisabled) disabled = &event;
		}
		CHECK(disabled != nullptr && disabled->scope == LoadScope::Mod);
		CHECK_EQ(disabled->detail, std::string(DescribeScopeGate(ScopeGate::DisabledBySettings, LoadScope::Mod)));
		CHECK(disabled->detail.find("d2rloader/config/d2rloader.toml") != std::string::npos);
		CHECK((LoadSequence() == std::vector<std::string> {"order.b"}));
	}
	openloader::test::ClearRecords();
	{
		game.settings.allowModExtensions = true;
		game.settings.modDisablesGlobal  = true;
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::ScopeDisabled), size_t {1});
		CHECK_EQ(report.events[0].detail, std::string("the active mod disables global plugins and patches"));
		CHECK((LoadSequence() == std::vector<std::string> {"order.a"}));
	}
	openloader::test::ClearRecords();
	{
		game.settings.modDisablesGlobal     = false;
		game.settings.allowGlobalExtensions = false;
		game.settings.activeMod.clear();
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::ScopeDisabled), size_t {1});
		CHECK_EQ(report.events[0].detail, std::string("global plugins and patches are disabled in OpenLoader settings"));
		CHECK(LoadSequence().empty());
	}
}

// Settings read from the mod's d2rloader.toml drive the scopes and their order, as a launch would.
void StartupModSettings() {
	Game game("startup_mod_settings");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"order_b.dll");
	game.Put(FIXTURE_DLL_order_c, LoadScope::Global, L"order_c.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Global, L"good.dll");
	const fs::path toml = ResolveScope(game.settings, LoadScope::Mod).configDirectory / L"d2rloader.toml";
	fs::create_directories(toml.parent_path());
	LaunchScope launch;
	launch.gameDirectory = game.root;
	launch.activeMod     = game.settings.activeMod;
	const HostSettings host;

	// No mod file: mod plugins, then global plugins, each in file-name order.
	{
		Host loader;
		const StartupSettings startup = ReadStartupSettings(launch, host, game.settings.exeBase);
		CHECK(startup.warnings.empty());
		loader.core->LoadStartupPlugins(startup.loader);
		CHECK((LoadSequence() == std::vector<std::string> {"order.a", "order.b", "good.plugin", "order.c"}));
	}

	// "*" keeps unlisted plugins in mod-then-global order at its position; ids after it run last.
	openloader::test::ClearRecords();
	{
		std::ofstream(toml) << "[d2rloader.plugins]\nload_order = [\"order.c\", \"*\", \"order.a\"]\n";
		Host loader;
		const StartupSettings startup = ReadStartupSettings(launch, host, game.settings.exeBase);
		loader.core->LoadStartupPlugins(startup.loader);
		CHECK((LoadSequence() == std::vector<std::string> {"order.c", "order.b", "good.plugin", "order.a"}));
	}

	// Without "*" the unlisted plugins follow the listed ids.
	openloader::test::ClearRecords();
	{
		std::ofstream(toml) << "[d2rloader.plugins]\nload_order = [\"good.plugin\", \"order.b\"]\n";
		Host loader;
		const StartupSettings startup = ReadStartupSettings(launch, host, game.settings.exeBase);
		loader.core->LoadStartupPlugins(startup.loader);
		CHECK((LoadSequence() == std::vector<std::string> {"good.plugin", "order.b", "order.a", "order.c"}));
	}

	// suppress_global_extensions leaves only the mod scope and says why.
	openloader::test::ClearRecords();
	{
		std::ofstream(toml) << "[d2rloader.advanced]\nsuppress_global_extensions = true\n";
		Host loader;
		const StartupSettings startup = ReadStartupSettings(launch, host, game.settings.exeBase);
		const LoadReport      report  = loader.core->LoadStartupPlugins(startup.loader);
		CHECK((LoadSequence() == std::vector<std::string> {"order.a", "order.b"}));
		CHECK_EQ(report.Count(LoadEventKind::ScopeDisabled), size_t {1});
		CHECK_EQ(report.events[0].detail, std::string("the active mod disables global plugins and patches"));
	}

	// With no active mod only the game folder's scope loads.
	openloader::test::ClearRecords();
	{
		launch.activeMod.clear();
		Host loader;
		const StartupSettings startup = ReadStartupSettings(launch, host, game.settings.exeBase);
		loader.core->LoadStartupPlugins(startup.loader);
		CHECK((LoadSequence() == std::vector<std::string> {"good.plugin", "order.c"}));
	}
}

void FailedLoadDecline() {
	Game game("failed_load_decline");
	const auto declined = game.Put(FIXTURE_DLL_decline, LoadScope::Mod, L"a_decline.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Failed, L"a_decline.dll", "Plugin could not be loaded", "The plugin reported that it could not load");
	CHECK(!IsMapped(declined));
	CHECK_EQ(host.core->Owners().Count(), size_t {0});

	CHECK(fs::remove(declined));
	game.Put(FIXTURE_DLL_fallback, LoadScope::Mod, L"b_fallback.dll");
	const LoadReport second = host.core->LoadStartupPlugins(game.settings);
	Expect(second, LoadEventKind::Loaded, L"b_fallback.dll", "Loaded mod plugin 'dup.fallback'");
	CHECK_EQ(host.core->Owners().Count(), size_t {1});
	// Rollback (quiesce, finalize), hook removal, and no unload export freed dup.fallback for the subsequent load.
	const auto lines = RecordsMatching({"load:", "quiesce:", "finalize:", "removehooks:", "unload:", "publish:"});
	const std::vector<std::string> expected {
		"load:dup.fallback:200:4:1", "quiesce:dup.fallback", "finalize:dup.fallback", "removehooks:dup.fallback",
		"load:dup.fallback:200:4:1", "publish:dup.fallback",
	};
	CHECK(lines == expected);
}

void FailedLoadFault() {
	Game game("failed_load_fault");
	const auto path = game.Put(FIXTURE_DLL_fault, LoadScope::Mod, L"fault.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	const auto& failed = Expect(report, LoadEventKind::Failed, L"fault.dll", "Plugin crashed while loading");
	CHECK(failed.detail.find("0xc0000005") != std::string::npos);
	CHECK(!IsMapped(path));
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
	CHECK(host.core->LoadedPlugins().empty());
	CHECK(FindRecord("unload:") < 0);
	CHECK(FindRecord("quiesce:fault.plugin") >= 0);
	CHECK(FindRecord("removehooks:fault.plugin") > FindRecord("finalize:fault.plugin"));
}

// A fault that lands after the load export returned and its fault check passed, but before the plugin is published,
// must still stop the load: the fault finds nothing to quiesce yet, so the load itself has to see it.
void FaultBeforePublish() {
	Game game("fault_before_publish");
	const auto path = game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	int  faults = 0;
	host.beforePublish = [&](const PluginRuntime& runtime) {
		++faults;
		host.core->HandleRuntimeFault(&runtime.context, "a late callback");
	};
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(faults, 1);
	Expect(report, LoadEventKind::Failed, L"good.dll", "Plugin crashed while loading");
	CHECK(host.core->LoadedPlugins().empty());
	CHECK(!IsMapped(path));
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
	CHECK(!host.fatal);
	// The plugin was rolled back, not kept: its unload ran and nothing stays registered.
	CHECK(FindRecord("unload:good.plugin") >= 0);
	CHECK(FindRecord("finalize:good.plugin") >= 0);
}

// A fault that lands after the post-publish check, before the plugin's commands are published, leaves none of them
// published: the plugin is disabled already.
void FaultAfterFaultCheckAbi() {
	Game game("fault_after_fault_check_abi");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	int  faults = 0;
	host.afterFaultCheck = [&](const PluginRuntime& runtime) {
		++faults;
		host.core->HandleRuntimeFault(&runtime.context, "a late callback");
	};
	host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(faults, 1);
	CHECK(HasRecord("disabled:good.plugin"));
	CHECK(!host.console.Has("good.plugin.ping"));
}

// The same fault for an Open API plugin: the record that is added after it is listed as faulted, not as loaded.
void FaultAfterFaultCheckOpen() {
	Game game("fault_after_fault_check_open");
	game.Put(FIXTURE_DLL_open_event_fault_multi, LoadScope::Mod, L"event_fault_multi.dll");
	Host host;
	int  faults = 0;
	host.afterFaultCheck = [&](const PluginRuntime&) {
		++faults;
		// The plugin's own ALL_LOADED subscription faults; the handler runs before the record exists.
		host.core->OpenApi().Events().FireAllLoaded(1, 0);
	};
	host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(faults, 1);
	CHECK(HasRecord("disabled:open.emulti"));
	const auto record = host.core->OpenApi().FindPlugin("open.emulti");
	CHECK(record.has_value());
	if (record) CHECK_EQ(record->state, static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
}

void PublishFailure() {
	Game game("publish_failure");
	const auto path = game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"shared.dll");
	Host host;
	host.phases.failPublishFor = "shared.plugin";
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Failed, L"shared.dll", "Could not finish registering plugin services",
	       "OpenLoader could not finish loading the plugin");
	const auto lines = RecordsMatching({"load:", "publish:", "quiesce:", "removehooks:", "unload:", "finalize:"});
	// The unload export still sees a draining owner, which QueryService admits.
	const std::vector<std::string> expected {
		"load:shared.plugin:200:4:1", "publish:shared.plugin", "quiesce:shared.plugin",
		"removehooks:shared.plugin",  "unload:shared.plugin:0", "finalize:shared.plugin",
	};
	CHECK(lines == expected);
	CHECK(!IsMapped(path));
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
}

void UnloadOrder() {
	Game game("unload_order");
	const auto a = game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"order_b.dll");
	game.Put(FIXTURE_DLL_no_unload, LoadScope::Global, L"no_unload.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	const auto  loaded = FindLoaded(host.core->LoadedPlugins(), "order.a");
	const D2RL::PluginContext* context = loaded->context;
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Published);
	openloader::test::ClearRecords();

	host.core->UnloadLoadedPlugins();
	const auto lines = RecordsMatching({"quiesce:", "removehooks:", "unload:", "finalize:"});
	const std::vector<std::string> expected {
		"quiesce:no.unload", "removehooks:no.unload", "finalize:no.unload",
		"quiesce:order.b",   "removehooks:order.b",   "unload:order.b:0",   "finalize:order.b",
		"quiesce:order.a",   "removehooks:order.a",   "unload:order.a:0",   "finalize:order.a",
	};
	CHECK(lines == expected);
	CHECK(host.core->LoadedPlugins().empty());
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
	// Bulk unload leaves modules mapped.
	CHECK(IsMapped(a));
	const void* table = nullptr;
	CHECK(Core::Api().queryService(context, ServiceId::Mutation, 1, &table) == ServiceQueryResult::OwnerInactive);
}

void UnloadDependencies() {
	Game game("unload_dependencies");
	game.Put(FIXTURE_DLL_consumer, LoadScope::Mod, L"consumer.dll");
	game.Put(FIXTURE_DLL_provider, LoadScope::Mod, L"provider.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	CHECK((LoadSequence() == std::vector<std::string> {"dep.consumer", "dep.provider"}));
	const auto loaded = host.core->LoadedPlugins();
	// Without edges the provider (loaded last) would unload first. The consumer
	// holds a handle to the provider, so the consumer goes first.
	host.dependencies.edges = {{FindLoaded(loaded, "dep.provider")->owner, FindLoaded(loaded, "dep.consumer")->owner}};
	host.dependencies.edges = {{FindLoaded(loaded, "dep.consumer")->owner, FindLoaded(loaded, "dep.provider")->owner}};
	openloader::test::ClearRecords();
	host.core->UnloadLoadedPlugins();
	CHECK((RecordsMatching({"unload:"}) == std::vector<std::string> {"unload:dep.consumer:0", "unload:dep.provider:0"}));
}

// Services a core answers without a game image: Mutation (stub) and the six runtime services.
std::vector<ServiceId> CoreProvidedServices() {
	return {
		ServiceId::Mutation,    ServiceId::Lifecycle, ServiceId::Resource,     ServiceId::SharedEvent,
		ServiceId::Thread,      ServiceId::Localization, ServiceId::PluginCommunication,
	};
}

// Queries every catalog service at its version: the listed ones succeed, the
// rest answer Unavailable.
void CheckProvidedServices(const D2RL::PluginContext* context, const std::vector<ServiceId>& provided) {
	const auto  query = Core::Api().queryService;
	const void* table = nullptr;
	for (const auto& service : ServiceCatalog()) {
		const auto result    = query(context, service.id, service.version, &table);
		const bool available = std::find(provided.begin(), provided.end(), service.id) != provided.end();
		if (result != (available ? ServiceQueryResult::Success : ServiceQueryResult::Unavailable)) {
			openloader::test::Fail(__FILE__, __LINE__,
			                 "service " + std::to_string(static_cast<uint32_t>(service.id)) + " answered "
			                     + std::to_string(static_cast<uint32_t>(result)));
		}
	}
}

void ServiceQueries() {
	Game game("service_queries");
	game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"shared.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);
	// Query from inside the load callback (owner state 0).
	CHECK(HasRecord("query:shared.plugin:0"));

	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "shared.plugin")->context;
	const auto                 query   = Core::Api().queryService;
	const void*                table   = &MutationTable;
	CHECK(query(nullptr, ServiceId::Mutation, 1, &table) == ServiceQueryResult::InvalidArgument);
	CHECK(table == &MutationTable);
	CHECK(query(context, ServiceId::Mutation, 1, nullptr) == ServiceQueryResult::InvalidArgument);
	CHECK(query(context, ServiceId::Mutation, 1, &table) == ServiceQueryResult::Success && table == &MutationTable);
	CHECK(query(context, static_cast<ServiceId>(0), 1, &table) == ServiceQueryResult::UnknownService && table == nullptr);
	CHECK(query(context, static_cast<ServiceId>(22), 1, &table) == ServiceQueryResult::UnknownService);
	CHECK(query(context, ServiceId::Mutation, 2, &table) == ServiceQueryResult::UnsupportedVersion);
	CHECK(query(context, ServiceId::Localization, 1, &table) == ServiceQueryResult::UnsupportedVersion);
	// Mutation answers through the stub and the six runtime services through their providers.
	// The six frontend services need the game image
	// (CoreOptions::gameImageBase), which this host does not have, so they
	// stay placeholders like every other lane.
	CheckProvidedServices(context, CoreProvidedServices());
	const D2RL::PluginContext copy = *context;
	CHECK(query(&copy, ServiceId::Mutation, 1, &table) == ServiceQueryResult::OwnerInactive);

	// The SDK wrapper reaches the same dispatcher.
	const void* viaSdk = nullptr;
	CHECK(context->QueryService(ServiceId::Mutation, 1, &viaSdk) == ServiceQueryResult::Success && viaSdk == &MutationTable);

	// Quiesced owners still answer queries.
	host.core->HandleRuntimeFault(context, "test");
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Quiesced);
	CHECK(query(context, ServiceId::Mutation, 1, &table) == ServiceQueryResult::Success);
	CHECK(!host.fatal);

	// Like the reference handler, a fault quiesces the context's owner even when
	// no loaded plugin carries that context.
	D2RL::PluginContext bare {};
	bare.contextSize = D2RL::PluginContextSize;
	bare.abiVersion  = 4;
	bare.pluginId    = "bare.owner";
	const auto bareKey = host.core->Owners().Register(&bare);
	CHECK(bareKey.has_value() && host.core->Owners().Publish(*bareKey));
	host.core->HandleRuntimeFault(&bare, "test");
	CHECK(host.core->Owners().Find(&bare)->state == OwnerState::Quiesced);
	host.core->Owners().Drain(*bareKey);
	host.core->Owners().Finalize(*bareKey);
	CHECK(!host.fatal);
}

void ConfigAndConsole() {
	Game game("config_and_console");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	host.core->LoadStartupPlugins(game.settings);

	const auto layout     = ResolveScope(game.settings, LoadScope::Mod);
	const auto configPath = layout.configDirectory / L"good.plugin.toml";
	const std::string config = ReadFile(configPath);
	CHECK(config.rfind("enabled = true", 0) == 0);
	CHECK(HasRecord("config:good.plugin:" + std::to_string(config.size() + 1) + ":" + config));
	CHECK(ReadFile(layout.logDirectory / L"good.plugin.log").find("fixture loading") != std::string::npos);

	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "good.plugin")->context;
	// Config callbacks.
	CHECK(context->EnsureConfig("ignored = 1\n"));
	CHECK_EQ(ReadFile(configPath), config);
	CHECK(context->WriteConfig("x = 1"));
	char     small[4] {};
	uint32_t required = 0;
	CHECK(!context->ReadConfig(small, sizeof(small), &required));
	CHECK_EQ(required, 6u);
	char big[32] {};
	CHECK(context->ReadConfig(big, sizeof(big), &required));
	CHECK_EQ(std::string(big), std::string("x = 1"));
	fs::remove(configPath);
	required = 99;
	CHECK(!context->ReadConfig(big, sizeof(big), &required));
	CHECK_EQ(required, 99u);
	CHECK(context->EnsureConfig("y = 2\n"));
	CHECK_EQ(ReadFile(configPath), std::string("y = 2\n"));

	// Commands registered during load are published after the record commits.
	CHECK(HasRecord("register:good.plugin:1"));
	CHECK(host.console.Has("good.plugin.ping"));
	D2RL::ConsoleCommandResult result {};
	CHECK(host.console.Execute("good.plugin.ping hello world", &result));
	CHECK(result == D2RL::ConsoleCommandResult::Handled);
	CHECK(HasRecord("cmd:good.plugin:64:good.plugin.ping:hello world:1"));
	const auto messages = host.console.Messages();
	CHECK(!messages.empty() && messages.back().text == "pong" && messages.back().plugin == context);

	// Registrations after load publish immediately.
	auto late = D2RL::MakeConsoleCommand("good.plugin.late", [](D2R::Game::Client*, const D2RL::ConsoleCommandContext*, void*) noexcept {
		return D2RL::ConsoleCommandResult::InvalidArguments;
	});
	CHECK(context->RegisterConsoleCommand(late));
	CHECK(host.console.Execute("good.plugin.late", &result) && result == D2RL::ConsoleCommandResult::InvalidArguments);

	// An alias runs under the command's own name with the input as typed.
	static std::string aliasSeen;
	auto aliased = D2RL::MakeConsoleCommand("good.plugin.named", [](D2R::Game::Client*, const D2RL::ConsoleCommandContext* command, void*) noexcept {
		aliasSeen = std::string(command->input) + "|" + command->name + "|" + command->args;
		return D2RL::ConsoleCommandResult::Handled;
	});
	aliased.aliases = "gpn";
	CHECK(context->RegisterConsoleCommand(aliased));
	CHECK(host.console.Execute("gpn a b", &result) && result == D2RL::ConsoleCommandResult::Handled);
	CHECK_EQ(aliasSeen, std::string("gpn a b|good.plugin.named|a b"));
	D2RL::ConsoleCommandRegistration shortRegistration = late;
	shortRegistration.registrationSize                 = 0x20;
	shortRegistration.name                             = "good.plugin.short";
	CHECK(!Core::Api().registerConsoleCommand(context, &shortRegistration));

	host.core->UnloadLoadedPlugins();
	CHECK(!host.console.Has("good.plugin.ping"));
	CHECK(!host.console.Execute("good.plugin.ping"));
}

void ConsoleFault() {
	Game game("console_fault");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	{
		Host host;
		host.core->LoadStartupPlugins(game.settings);
		const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "good.plugin")->context;
		D2RL::ConsoleCommandResult result {};
		CHECK(host.console.Execute("good.plugin.crash", &result));
		CHECK(result == D2RL::ConsoleCommandResult::Failed);
		CHECK(!host.fatal);
		// Outside gameplay the owner is quiesced and later dispatches are refused.
		CHECK(host.core->Owners().Find(context)->state == OwnerState::Quiesced);
		CHECK(HasRecord("quiesce:good.plugin"));
		openloader::test::ClearRecords();
		CHECK(host.console.Execute("good.plugin.ping", &result));
		CHECK(result == D2RL::ConsoleCommandResult::Failed);
		CHECK(FindRecord("cmd:") < 0);
		// Teardown from the quiesced state still runs every phase once.
		host.core->UnloadLoadedPlugins();
		CHECK((RecordsMatching({"quiesce:", "unload:", "finalize:"})
		       == std::vector<std::string> {"quiesce:good.plugin", "unload:good.plugin:0", "finalize:good.plugin"}));
	}
	openloader::test::ClearRecords();
	// A different path gives the second core a freshly mapped module.
	Game gameplay("console_fault_gameplay");
	gameplay.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	{
		Host host;
		host.inGameplay = true;
		host.core->LoadStartupPlugins(game.settings);
		D2RL::ConsoleCommandResult result {};
		CHECK(host.console.Execute("good.plugin.crash", &result));
		CHECK(host.fatal);
		const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "good.plugin")->context;
		CHECK(host.core->Owners().Find(context)->state == OwnerState::Published);
	}
}

// The report policy no longer keeps a faulting plugin running: stopped and marked failed outside gameplay, fatal inside it.
void ReportPolicyFault() {
	Game game("report_policy_fault");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	host.policy = FaultPolicy::Report;
	host.core->LoadStartupPlugins(game.settings);
	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "good.plugin")->context;
	D2RL::ConsoleCommandResult result {};
	CHECK(host.console.Execute("good.plugin.crash", &result));
	CHECK(!host.fatal);
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Quiesced);
	CHECK(HasRecord("quiesce:good.plugin"));
	CHECK(HasRecord("disabled:good.plugin"));
	openloader::test::ClearRecords();
	CHECK(host.console.Execute("good.plugin.ping", &result));
	CHECK(result == D2RL::ConsoleCommandResult::Failed);
	CHECK(FindRecord("cmd:") < 0);
}

void ReportPolicyFaultGameplay() {
	Game game("report_policy_fault_gameplay");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	host.policy     = FaultPolicy::Report;
	host.inGameplay = true;
	host.core->LoadStartupPlugins(game.settings);
	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "good.plugin")->context;
	D2RL::ConsoleCommandResult result {};
	CHECK(host.console.Execute("good.plugin.crash", &result));
	CHECK(host.fatal);
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Published);
}

// --- Open API v1 plugins -----------------------------------------------------

bool Logged(const Host& host, const std::string& line) {
	return std::any_of(host.log.lines.begin(), host.log.lines.end(), [&](const std::string& logged) { return logged == line; });
}

bool LoggedContaining(const Host& host, const std::string& text) {
	return std::any_of(host.log.lines.begin(), host.log.lines.end(),
	                   [&](const std::string& logged) { return logged.find(text) != std::string::npos; });
}

std::string Utf8(const fs::path& path) {
	return Narrow(path.wstring());
}

void OpenApiLoad() {
	Game game("open_api_load");
	const auto open = game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"open_good.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	Expect(report, LoadEventKind::Loaded, L"open_good.dll", "Loaded mod plugin 'open.good'");
	// The ABI 4 plugin next to it still loads through D2RLoaderLoadPlugin.
	CHECK(HasRecord("load:good.plugin:200:4:1"));

	CHECK(HasRecord("openload:open.good:" + std::to_string(OL_API_VERSION) + ":" + std::to_string(OL_PHASE_ATTACH) + ":ok"));
	// No UI backend is bound: the UI tables, an unserved id and a version mismatch on a UI id are UNSUPPORTED;
	// an id the API never assigned is NOT_FOUND.
	CHECK(HasRecord("openservices:open.good:0:0:same:" + std::to_string(OL_ERR_UNSUPPORTED) + ":"
	                + std::to_string(OL_ERR_UNSUPPORTED) + ":" + std::to_string(OL_ERR_UNSUPPORTED) + ":"
	                + std::to_string(OL_ERR_UNSUPPORTED) + ":" + std::to_string(OL_ERR_NOT_FOUND)));
	CHECK(HasRecord("opennet:open.good:" + std::to_string(OL_NET_API_V1_1_SIZE) + ":0:" + std::to_string(OL_JOIN_IDLE) + ":0:"
	                + std::to_string(OL_LUA_POLICY_NONE) + ":0:" + std::to_string(OL_ERR_UNSUPPORTED) + ":"
	                + std::to_string(OL_ERR_UNAVAILABLE)));
	const fs::path data = ResolveScope(game.settings, LoadScope::Mod).pluginDirectory / L"open.good";
	CHECK(HasRecord("opendata:open.good:" + Utf8(data) + ":same"));
	CHECK(fs::is_directory(data));
	CHECK(HasRecord("openall:open.good:2:0"));
	CHECK(HasRecord("publish:open.good"));
	CHECK(IsMapped(open));

	const auto loaded = FindLoaded(host.core->LoadedPlugins(), "open.good");
	CHECK(loaded.has_value());
	const auto runtime = host.core->ResolveRuntime(loaded->context);
	CHECK(runtime->kind == PluginKind::OpenApi);
	CHECK(!OL_HANDLE_IS_NULL(runtime->openHandle));
	CHECK(LoggedContaining(host, "[open.good] hello from open.good"));
	const std::string log = ReadFile(game.root / L"mods/testmod/d2rloader/logs/open.good.log");
	CHECK(log.find("hello from open.good") != std::string::npos);
	// findPlugin and enumPlugins list the loaded Open API plugin.
	const auto record = host.core->OpenApi().FindPlugin("open.good");
	CHECK(record.has_value());
	CHECK_EQ(record->state, static_cast<uint32_t>(OL_PLUGIN_STATE_LOADED));
	CHECK_EQ(record->kind, static_cast<uint32_t>(OL_PLUGIN_KIND_OPEN));
	CHECK_EQ(record->handle.value, runtime->openHandle.value);
	CHECK_EQ(record->name, std::string("Open Fixture"));
	CHECK_EQ(record->version, std::string("1.0.0"));
	CHECK_EQ(host.core->OpenApi().Plugins().size(), size_t {1});
	// ALL_LOADED fires once per session, not once per load round.
	openloader::test::ClearRecords();
	(void)host.core->LoadStartupPlugins(game.settings);
	CHECK(FindRecord("openall:") < 0);

	host.core->UnloadLoadedPlugins();
	CHECK_EQ(host.core->OpenApi().FindPlugin("open.good")->state, static_cast<uint32_t>(OL_PLUGIN_STATE_UNLOADED));
	CHECK(HasRecord("openunload:open.good:self"));
	CHECK(HasRecord("unload:good.plugin:0"));
	CHECK(HasRecord("finalize:open.good"));
}

void OpenApiBadQuery() {
	Game game("open_api_bad_query");
	struct Case {
		const wchar_t* fixture;
		const wchar_t* file;
		const char*    title;
		std::string    detail;
	};
	const std::vector<Case> cases {
	    {FIXTURE_DLL_open_null_query, L"null_query.dll", "Open API plugin manifest is invalid", "ol_plugin_query returned no manifest"},
	    {FIXTURE_DLL_open_short_manifest, L"short_manifest.dll", "Open API plugin manifest is invalid",
	     "The manifest is incomplete (16 bytes; expected at least 64)"},
	    {FIXTURE_DLL_open_query_fault, L"query_fault.dll", "Open API plugin manifest is invalid",
	     "ol_plugin_query raised exception 0xc0000005"},
	    {FIXTURE_DLL_open_newer_minor, L"newer_minor.dll", "Plugin needs a newer OpenLoader version",
	     "Plugin uses Open API 1.1; this OpenLoader supports up to 1.0"},
	    {FIXTURE_DLL_open_other_major, L"other_major.dll", "Plugin needs a newer OpenLoader version",
	     "Plugin uses Open API 2.0; this OpenLoader supports up to 1.0"},
	    {FIXTURE_DLL_open_bad_id, L"bad_open_id.dll", "Plugin id is invalid", "Use 1 to 63 of: letters, numbers, '.', '_' or '-'"},
	    {FIXTURE_DLL_open_reserved_id, L"reserved_open_id.dll", "Plugin id is reserved by OpenLoader",
	     "The id 'd2rloader.open' cannot be used by third-party plugins"},
	    {FIXTURE_DLL_open_no_load, L"no_load.dll", "Plugin is missing required entry points",
	     "The plugin must provide ol_plugin_query and ol_plugin_load"},
	    {FIXTURE_DLL_no_manifest, L"no_manifest.dll", "Plugin is not compatible with this OpenLoader version",
	     "This looks like an old alpha plugin. Update the plugin before using it"},
	    {FIXTURE_DLL_open_api_major_zero, L"major_zero.dll", "Plugin is too old",
	     "Plugin uses Open API 0.5; OpenLoader requires Open API 1"},
	    {FIXTURE_DLL_open_null_id, L"null_id.dll", "Open API plugin manifest is invalid", "The manifest is missing its id"},
	    {FIXTURE_DLL_open_long_id, L"long_id.dll", "Plugin id is invalid", "Use 1 to 63 of: letters, numbers, '.', '_' or '-'"},
	    {FIXTURE_DLL_open_null_deps, L"null_deps.dll", "Open API plugin manifest is invalid",
	     "The manifest's dependency list is missing or too small"},
	    {FIXTURE_DLL_open_wide_deps, L"wide_deps.dll", "Open API plugin manifest is invalid",
	     "The manifest's dependency entries are 4096 bytes; at most 256 are allowed"},
	};
	std::vector<fs::path> paths;
	for (const Case& item : cases) {
		paths.push_back(game.Put(item.fixture, LoadScope::Mod, item.file));
	}
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {0});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), cases.size());
	for (size_t i = 0; i < cases.size(); ++i) {
		Expect(report, LoadEventKind::Rejected, cases[i].file, cases[i].title, cases[i].detail.c_str());
		// The refusal is one warning line naming the reason and the file.
		CHECK(Logged(host, std::string(cases[i].title) + ": " + cases[i].detail + " (" + Utf8(paths[i]) + ")"));
		CHECK(!IsMapped(paths[i]));
	}
	CHECK(FindRecord("openload:") < 0);
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
}

void OpenApiLoadFailures() {
	Game game("open_api_load_failures");
	const auto refuse = game.Put(FIXTURE_DLL_open_refuse, LoadScope::Mod, L"refuse.dll");
	const auto fault  = game.Put(FIXTURE_DLL_open_load_fault, LoadScope::Mod, L"load_fault.dll");
	const auto caps   = game.Put(FIXTURE_DLL_open_needs_caps, LoadScope::Mod, L"needs_caps.dll");
	game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"open_good.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	const LoadEvent& refused = Expect(report, LoadEventKind::Failed, L"refuse.dll", "Plugin could not be loaded");
	CHECK(refused.detail.rfind("ol_plugin_load returned " + std::to_string(OL_ERR_DENIED), 0) == 0);
	Expect(report, LoadEventKind::Failed, L"load_fault.dll", "Plugin crashed while loading", "ol_plugin_load raised exception 0xc0000005");
	Expect(report, LoadEventKind::Skipped, L"needs_caps.dll", "Plugin needs features this session does not have",
	       "Missing capability bits 0x2");
	CHECK(HasRecord("openload:open.refuse:" + std::to_string(OL_API_VERSION) + ":" + std::to_string(OL_PHASE_ATTACH) + ":ok"));
	CHECK(FindRecord("openload:open.caps") < 0);
	// What a refused load registered is gone: only the loaded plugin hears ALL_LOADED.
	CHECK(HasRecord("openall:open.good:1:3"));
	CHECK(FindRecord("openall:open.refuse") < 0);
	CHECK(FindRecord("openall:open.lfault") < 0);
	for (const auto& path : {refuse, fault, caps}) {
		CHECK(!IsMapped(path));
	}
	CHECK_EQ(host.core->Owners().Count(), size_t {1});
	host.core->UnloadLoadedPlugins();
	CHECK(FindRecord("openunload:open.refuse") < 0);
	CHECK(FindRecord("openunload:open.lfault") < 0);
	CHECK(HasRecord("openunload:open.good:self"));
}

void OpenApiEventFault() {
	Game game("open_api_event_fault");
	game.Put(FIXTURE_DLL_open_event_fault, LoadScope::Mod, L"event_fault.dll");
	game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"open_good.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	// The faulting callback ran, crashed, and did not stop delivery to the next subscriber.
	CHECK(HasRecord("openall:open.efault:2:0"));
	CHECK(HasRecord("openall:open.good:2:0"));
	CHECK(Logged(host, "Plugin 'open.efault' crashed in a callback for event " + std::to_string(OL_EVENT_ALL_LOADED)
	                       + " (exception 0xc0000005); the subscription was removed."));
	// Its subscription is gone; the other plugin's stays.
	openloader::test::ClearRecords();
	host.core->OpenApi().Events().FireAllLoaded(9, 9);
	CHECK(FindRecord("openall:open.efault") < 0);
	CHECK(HasRecord("openall:open.good:9:9"));
	host.core->UnloadLoadedPlugins();
	CHECK(HasRecord("openunload:open.efault:self"));
}


// A UI backend that accepts every panel, for plugins that only need the UI table to answer.
int32_t OL_CALL FakeCreatePanel(const char*, uint32_t, ol_ui_panel_id* outId, void*) OL_NOEXCEPT {
	static std::atomic<uint64_t> next {1};
	*outId = next++;
	return OL_OK;
}

std::atomic<int> g_panelsDestroyed {0};
std::atomic<int> g_destroysOffUiThread {0};
std::thread::id  g_uiThreadId;

int32_t OL_CALL FakeDestroyPanel(ol_ui_panel_id, void*) OL_NOEXCEPT {
	++g_panelsDestroyed;
	if (std::this_thread::get_id() != g_uiThreadId) {
		++g_destroysOffUiThread;
	}
	return OL_OK;
}

// The calling thread as the UI thread; tasks posted to it run when Run() is called.
struct UiQueue {
	std::mutex                         mutex;
	std::vector<std::function<void()>> tasks;

	UiThread Binding() {
		g_uiThreadId = std::this_thread::get_id();
		return {g_uiThreadId, [this](std::function<void()> task) {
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
		for (auto& task : queued) {
			task();
		}
	}
};

ol_ui_backend MakeFakeUiBackend() {
	ol_ui_backend backend {};
	backend.structSize   = OL_UI_BACKEND_V1_SIZE;
	backend.createPanel  = FakeCreatePanel;
	backend.destroyPanel = FakeDestroyPanel;
	return backend;
}

void OpenApiUiUnsupported() {
	Game game("open_api_ui_unsupported");
	game.Put(FIXTURE_DLL_open_race, LoadScope::Mod, L"open_race.dll");
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	// Without a backend the UI table is UNSUPPORTED: the plugin gets no table to call.
	CHECK(HasRecord("openrace:open.race:noui:" + std::to_string(OL_ERR_UNSUPPORTED)));
	host.core->UnloadLoadedPlugins();

	// Once the host binds a backend a plugin loaded later gets the table, and a call from another thread is WRONG_THREAD.
	openloader::test::ClearRecords();
	const ol_ui_backend backend = MakeFakeUiBackend();
	UiQueue ui;
	host.core->BindOpenUi(&backend, nullptr, ui.Binding());
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openrace:open.race:load:0:" + std::to_string(OL_ERR_NOT_FOUND) + ":" + std::to_string(OL_ERR_WRONG_THREAD) + ":0"));
	host.core->UnloadLoadedPlugins();
}

std::atomic<int> g_layoutBuilds {0};
std::atomic<int> g_layoutBuildsOffUiThread {0};

int32_t OL_CALL FakeSetLayoutOps(const char*, const ol_uix_patch_op*, uint32_t, uint32_t* outFailed, void*) noexcept {
	++g_layoutBuilds;
	if (std::this_thread::get_id() != g_uiThreadId) {
		++g_layoutBuildsOffUiThread;
	}
	*outFailed = 0;
	return OL_OK;
}

// While the session attaches, a layout patch may come from any thread; the host still hears of it on the UI
// thread. Once attach ends, the UI thread only.
void OpenApiAttachPhase() {
	UiQueue ui;
	Host host;
	ol_ui_ext_backend backend {};
	backend.structSize   = OL_UI_EXT_BACKEND_V1_SIZE;
	backend.setLayoutOps = FakeSetLayoutOps;
	CHECK(host.core->BindOpenUiExt(&backend, nullptr, ui.Binding()) == OL_OK);
	const void* table = nullptr;
	CHECK(host.core->OpenApi().Table().queryService(ol_plugin {1}, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &table) == OL_OK);
	const auto* uiExt = static_cast<const ol_ui_ext_api*>(table);
	const auto patchOffThread = [&] {
		ol_uix_patch_op op {};
		op.structSize = sizeof(op);
		op.kind       = OL_PATCH_OP_HIDE;
		op.path       = "Root/Gold";
		ol_uix_layout_patch_desc desc {};
		desc.structSize = sizeof(desc);
		desc.layout     = "Inventory";
		desc.opCount    = 1;
		desc.ops        = &op;
		ol_layout_patch patch {};
		ol_result result = OL_OK;
		std::thread([&] { result = uiExt->registerLayoutPatch(ol_plugin {1}, &desc, &patch); }).join();
		return result;
	};
	CHECK(patchOffThread() == OL_OK);
	CHECK_EQ(g_layoutBuilds.load(), 0);
	ui.Run();
	CHECK(g_layoutBuilds.load() > 0);
	CHECK_EQ(g_layoutBuildsOffUiThread.load(), 0);
	host.core->OpenApi().SetPhase(OL_PHASE_RUNNING);
	CHECK(patchOffThread() == OL_ERR_WRONG_THREAD);
}

// The host's options menu, which outlives the core.
struct FakeMenu {
	const ol_ui_ext_core_hooks* hooks   = nullptr;
	void*                       context = nullptr;
	uint64_t                    page    = 0;
	bool                        shown   = false;
} g_openMenu;

void OpenApiHooksWithdrawn() {
	Game game("open_api_hooks_withdrawn");
	game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"good.dll");
	UiQueue ui;
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	ol_ui_ext_backend backend {};
	backend.structSize = sizeof(backend);
	backend.bindCore   = [](const ol_ui_ext_core_hooks* hooks, void* context, void*) OL_NOEXCEPT -> int32_t {
		g_openMenu.hooks   = hooks;
		g_openMenu.context = context;
		return OL_OK;
	};
	backend.addSettingsPage = [](uint64_t page, const ol_uix_settings_page_desc*, void*) OL_NOEXCEPT -> int32_t {
		g_openMenu.page  = page;
		g_openMenu.shown = true;
		return OL_OK;
	};
	backend.removeSettingsPage = [](uint64_t, void*) OL_NOEXCEPT -> int32_t {
		g_openMenu.shown = false;
		return OL_OK;
	};
	CHECK(host.core->BindOpenUiExt(&backend, nullptr, ui.Binding()) == OL_OK);
	const void* table = nullptr;
	CHECK(host.core->OpenApi().Table().queryService(ol_plugin {1}, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &table) == OL_OK);
	// structSize, kind, key, label, help, min, max, step, choices, choiceLabels, choiceCount, flags, default.
	const ol_uix_setting_desc toggle {static_cast<uint32_t>(sizeof(ol_uix_setting_desc)), OL_SETTING_BOOL, "x", "X",
	                                  nullptr, 0, 0, 0, nullptr, nullptr, 0, 0, "true"};
	ol_uix_settings_page_desc desc {};
	desc.structSize   = sizeof(desc);
	desc.settingCount = 1;
	desc.settings     = &toggle;
	ol_settings_page page {};
	CHECK(static_cast<const ol_ui_ext_api*>(table)->registerSettingsPage(ol_plugin {1}, &desc, &page) == OL_OK);
	CHECK(g_openMenu.shown);

	ol_uix_text_sink sink {};
	sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
	sink.append     = [](void*, const char*, size_t) OL_NOEXCEPT -> ol_result { return OL_OK; };
	CHECK(g_openMenu.hooks != nullptr);
	if (g_openMenu.hooks == nullptr) return;
	const auto  settingValue = g_openMenu.hooks->settingValue;
	void* const context      = g_openMenu.context;
	CHECK(settingValue(g_openMenu.page, "x", &sink, context) == OL_OK);

	host.core.reset();
	CHECK(g_openMenu.hooks == nullptr);
	CHECK(!g_openMenu.shown);
	// A call the menu had already started reaches nothing.
	CHECK(settingValue(g_openMenu.page, "x", &sink, context) == OL_ERR_UNAVAILABLE);
}

// A plugin stopped for a fault gets no further UI callbacks.
void OpenApiEventFaultStopsUiCallbacks() {
	Game game("open_api_event_fault_stops_ui_callbacks");
	game.Put(FIXTURE_DLL_open_ui_fault, LoadScope::Mod, L"ui_fault.dll");
	UiQueue ui;
	Host host;
	g_openMenu = {};
	ol_ui_ext_backend backend {};
	backend.structSize = sizeof(backend);
	backend.bindCore   = [](const ol_ui_ext_core_hooks* hooks, void* context, void*) OL_NOEXCEPT -> int32_t {
		g_openMenu.hooks   = hooks;
		g_openMenu.context = context;
		return OL_OK;
	};
	backend.setWidgetEventMask = [](uint32_t, int32_t, void*) OL_NOEXCEPT -> int32_t { return OL_OK; };
	CHECK(host.core->BindOpenUiExt(&backend, nullptr, ui.Binding()) == OL_OK);
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openlisten:open.uifault:0"));
	CHECK(Logged(host, "OL-PLUGIN-FAULT open.uifault policy=disable where=an event callback"));
	CHECK(!host.fatal);
	CHECK(g_openMenu.hooks != nullptr);
	if (g_openMenu.hooks == nullptr) return;
	ol_ui_ext_be_widget_event event {};
	event.structSize = sizeof(event);
	event.kind       = OL_WIDGET_EV_CLICK;
	g_openMenu.hooks->widgetEvent(&event, g_openMenu.context);
	CHECK(FindRecord("openwidget:open.uifault") < 0);
	const auto faulted = host.core->OpenApi().FindPlugin("open.uifault");
	CHECK(faulted.has_value() && faulted->state == static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
}

// A callback in flight when an unload starts finishes before the plugin's unload export runs, and the panel it
// creates is swept with the rest, so the plugin loads again in the same session without a name conflict.
void OpenApiUnloadRace() {
	Game game("open_api_unload_race");
	game.Put(FIXTURE_DLL_open_race, LoadScope::Mod, L"open_race.dll");
	UiQueue ui;
	Host host;
	const ol_ui_backend backend = MakeFakeUiBackend();
	host.core->BindOpenUi(&backend, nullptr, ui.Binding());
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openrace:open.race:load:0:" + std::to_string(OL_ERR_NOT_FOUND) + ":" + std::to_string(OL_ERR_WRONG_THREAD) + ":0"));

	// The READY callback sleeps; the unload begins while it runs (this thread is the UI thread the panel call needs).
	std::thread unloader([&] {
		while (FindRecord("openready:open.race:start") < 0) {
			std::this_thread::yield();
		}
		host.core->UnloadLoadedPlugins();
	});
	host.core->OpenApi().Events().FireReady();
	unloader.join();

	const int start  = FindRecord("openready:open.race:start");
	const int end    = FindRecord("openready:open.race:end");
	const int unload = FindRecord("openunload:open.race");
	CHECK(start >= 0 && end > start);
	CHECK(unload > end);
	CHECK(HasRecord("openready:open.race:late:0"));
	CHECK(HasRecord("openunload:open.race:self"));
	// The unload ran off the UI thread: the backend destroys its two panels only once the UI thread gets to them.
	CHECK_EQ(g_panelsDestroyed.load(), 0);
	ui.Run();
	CHECK_EQ(g_panelsDestroyed.load(), 2);
	CHECK_EQ(g_destroysOffUiThread.load(), 0);

	// Same session, same panel names: nothing of the first load is left behind.
	openloader::test::ClearRecords();
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openrace:open.race:load:0:" + std::to_string(OL_ERR_NOT_FOUND) + ":" + std::to_string(OL_ERR_WRONG_THREAD) + ":0"));
	host.core->UnloadLoadedPlugins();
}

bool IsLeaseBusy(Host& host, const char* id) {
	return Logged(host, "OL-LEASE-BUSY plugin=" + std::string(id) + " module stays loaded");
}

// The holder loaded first, so reverse load order alone would take the provider first. The lease puts the
// holder first, and the provider then unloads like any plugin.
void OpenApiLeaseOrder() {
	Game game("open_api_lease_order");
	const fs::path holder   = game.Put(FIXTURE_DLL_open_holder, LoadScope::Mod, L"a_holder.dll");
	const fs::path provider = game.Put(FIXTURE_DLL_open_provider, LoadScope::Mod, L"b_provider.dll");
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {2});
	CHECK(HasRecord("openlease:open.holder:acquired:0"));
	host.core->UnloadLoadedPlugins(true);
	CHECK(HasRecord("openlease:open.holder:answer:42"));
	const int first  = FindRecord("openunload:open.holder:self");
	const int second = FindRecord("openunload:open.provider:self");
	CHECK(first >= 0 && second > first);
	CHECK(!IsMapped(holder));
	CHECK(!IsMapped(provider));
	CHECK(!IsLeaseBusy(host, "open.provider"));
}

// Two plugins that lease from each other have no safe order: both keep their code and neither unload export runs.
void OpenApiLeaseCycle() {
	Game game("open_api_lease_cycle");
	const fs::path first  = game.Put(FIXTURE_DLL_open_cycle_a, LoadScope::Mod, L"a_cycle.dll");
	const fs::path second = game.Put(FIXTURE_DLL_open_cycle_b, LoadScope::Mod, L"b_cycle.dll");
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {2});
	CHECK(HasRecord("openlease:open.cycle.a:acquired:0"));
	CHECK(HasRecord("openlease:open.cycle.b:acquired:0"));
	host.core->UnloadLoadedPlugins(true);
	CHECK(FindRecord("openunload:open.cycle") < 0);
	CHECK(IsMapped(first));
	CHECK(IsMapped(second));
	CHECK(IsLeaseBusy(host, "open.cycle.a"));
	CHECK(IsLeaseBusy(host, "open.cycle.b"));
}

// A provider retained after the lease timeout keeps its record and panel: a call through the lease still
// reaches the host. The session's end sweeps them.
void OpenApiRetainedState() {
	Game game("open_api_retained_state");
	const fs::path provider = game.Put(FIXTURE_DLL_open_provider_ui, LoadScope::Mod, L"provider.dll");
	UiQueue ui;
	Host host;
	const ol_ui_backend backend = MakeFakeUiBackend();
	host.core->BindOpenUi(&backend, nullptr, ui.Binding());
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});

	// The test holds the lease and never releases it.
	ol_lease    lease {};
	const void* table = nullptr;
	CHECK(host.core->OpenApi().Leases().Acquire(ol_plugin {9999}, "open.answer", 1, &lease, &table) == OL_OK);
	host.core->UnloadLoadedPlugins(true);
	CHECK(IsLeaseBusy(host, "open.provider"));
	CHECK(!HasRecord("openunload:open.provider:self"));
	CHECK_EQ(g_panelsDestroyed.load(), 0);

	struct AnswerTable {
		int (*answer)();
	};
	CHECK_EQ(static_cast<const AnswerTable*>(table)->answer(), 42);
	CHECK(HasRecord("openlease:open.provider:path:0:" + Utf8(provider)));

	host.core.reset();
	CHECK_EQ(g_panelsDestroyed.load(), 1);
	CHECK(IsMapped(provider));
}

// A retained provider's id and module stay taken: neither its own file nor a copy loads again this session.
void OpenApiRetainedReload() {
	Game game("open_api_retained_reload");
	const fs::path provider = game.Put(FIXTURE_DLL_open_provider, LoadScope::Mod, L"provider.dll");
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	ol_lease    lease {};
	const void* table = nullptr;
	CHECK(host.core->OpenApi().Leases().Acquire(ol_plugin {9999}, "open.answer", 1, &lease, &table) == OL_OK);
	host.core->UnloadLoadedPlugins(true);
	CHECK(IsLeaseBusy(host, "open.provider"));

	openloader::test::ClearRecords();
	game.Put(FIXTURE_DLL_open_provider, LoadScope::Global, L"copy.dll");
	const LoadReport again = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(again.Count(LoadEventKind::Loaded), size_t {0});
	CHECK_EQ(again.Count(LoadEventKind::Rejected), size_t {2});
	for (const auto& event : again.events) {
		if (event.kind == LoadEventKind::Rejected) {
			CHECK(event.title == "Plugin is still held from an earlier load");
			CHECK(event.detail.find("'open.provider'") != std::string::npos);
		}
	}
	CHECK(!HasRecord("openlease:open.provider:"));
	CHECK(IsMapped(provider));
	CHECK(host.core->LoadedPlugins().empty());
}

// A provider that refused its load while another plugin leases from it keeps its code: no unload export, no unmap.
void OpenApiRefusedProvider() {
	Game game("open_api_refused_provider");
	const fs::path holder   = game.Put(FIXTURE_DLL_open_holder, LoadScope::Mod, L"a_holder.dll");
	const fs::path provider = game.Put(FIXTURE_DLL_open_provider_refuse, LoadScope::Mod, L"b_provider.dll");
	Host host;
	CHECK_EQ(host.core->LoadStartupPlugins(game.settings).Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openlease:open.holder:acquired:0"));
	CHECK(IsMapped(provider));
	host.core->UnloadLoadedPlugins(true);
	CHECK(HasRecord("openlease:open.holder:answer:42"));
	CHECK(HasRecord("openunload:open.holder:self"));
	CHECK(!HasRecord("openunload:open.provider:self"));
	CHECK(IsMapped(provider));
	CHECK(!IsMapped(holder));
	CHECK(IsLeaseBusy(host, "open.provider"));
}

// Outside gameplay a faulted event callback stops the whole plugin and marks it faulted: its other
// subscriptions never run again, other plugins' subscriptions still do.
void OpenApiEventFaultStopsPlugin() {
	Game game("open_api_event_fault_stops_plugin");
	game.Put(FIXTURE_DLL_open_event_fault_multi, LoadScope::Mod, L"event_fault_multi.dll");
	game.Put(FIXTURE_DLL_open_second, LoadScope::Mod, L"second.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	CHECK(!host.fatal);
	// The first callback ran and faulted; the same event's later subscription of that plugin was skipped.
	CHECK(HasRecord("openall:open.emulti:2:0"));
	CHECK(FindRecord("openall2:open.emulti") < 0);
	CHECK(HasRecord("openall2:open.second:2:0"));
	// The plugin is stopped and marked faulted; the other one is untouched.
	const auto faulted = host.core->OpenApi().FindPlugin("open.emulti");
	CHECK(faulted.has_value());
	if (faulted) CHECK_EQ(faulted->state, static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
	const auto other = host.core->OpenApi().FindPlugin("open.second");
	CHECK(other.has_value());
	if (other) CHECK_EQ(other->state, static_cast<uint32_t>(OL_PLUGIN_STATE_LOADED));
	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "open.emulti")->context;
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Quiesced);
	CHECK(HasRecord("quiesce:open.emulti"));
	CHECK(HasRecord("disabled:open.emulti"));
	CHECK(FindRecord("disabled:open.second") < 0);
	CHECK(Logged(host, "OL-PLUGIN-FAULT open.emulti policy=disable where=an event callback"));
	// Later events: none of the faulted plugin's subscriptions run, the other plugin's do.
	openloader::test::ClearRecords();
	host.core->OpenApi().Events().FireAllLoaded(7, 7);
	host.core->OpenApi().Events().FireReady();
	CHECK(FindRecord("openall:open.emulti") < 0);
	CHECK(FindRecord("openall2:open.emulti") < 0);
	CHECK(FindRecord("openready:open.emulti") < 0);
	CHECK(HasRecord("openall:open.second:7:7"));
	CHECK(HasRecord("openall2:open.second:7:7"));
	CHECK(HasRecord("openready:open.second"));
	host.core->UnloadLoadedPlugins();
	CHECK(HasRecord("openunload:open.emulti:self"));
}

// A callback that faults inside a nested event closes the plugin at once: when the outer callback carries on,
// everything it tries to register is refused, and the other plugin is unaffected.
void OpenApiEventFaultNested() {
	Game game("open_api_event_fault_nested");
	game.Put(FIXTURE_DLL_open_nested_fault, LoadScope::Mod, L"nested_fault.dll");
	game.Put(FIXTURE_DLL_open_second, LoadScope::Mod, L"second.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	openloader::test::ClearRecords();
	host.core->OpenApi().Events().FireReady();
	CHECK(HasRecord("openready:open.nested"));
	CHECK(HasRecord("openready:open.second"));
	const std::string stale = std::to_string(OL_ERR_STALE_HANDLE);
	CHECK(HasRecord("opennested:open.nested:" + stale + ":" + stale));
	const auto faulted = host.core->OpenApi().FindPlugin("open.nested");
	CHECK(faulted.has_value());
	if (faulted) CHECK_EQ(faulted->state, static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
	// The refused subscription never runs; the other plugin keeps running.
	openloader::test::ClearRecords();
	host.core->OpenApi().Events().FireAllLoaded(5, 5);
	host.core->OpenApi().Events().FireReady();
	CHECK(FindRecord("openlate:open.nested") < 0);
	CHECK(FindRecord("openready:open.nested") < 0);
	CHECK(HasRecord("openready:open.second"));
	CHECK(HasRecord("openall:open.second:5:5"));
}

// A fault during ol_plugin_load comes before any registry record exists; it still stops the load from completing.
void OpenApiEventFaultDuringLoad() {
	Game game("open_api_event_fault_during_load");
	const auto path = game.Put(FIXTURE_DLL_open_load_nested_fault, LoadScope::Mod, L"load_nested.dll");
	game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"open_good.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	Expect(report, LoadEventKind::Failed, L"load_nested.dll", "Plugin crashed while loading");
	const std::string stale = std::to_string(OL_ERR_STALE_HANDLE);
	CHECK(HasRecord("openloadnested:open.lnested:" + stale + ":" + stale));
	// Never loaded: no record, no later events, no unload, nothing left registered, module released.
	CHECK(!host.core->OpenApi().FindPlugin("open.lnested").has_value());
	CHECK(host.core->LoadedPlugins().size() == 1);
	CHECK(FindRecord("openall:open.lnested") < 0);
	CHECK(FindRecord("openlate:open.lnested") < 0);
	CHECK(HasRecord("openall:open.good:1:1"));
	CHECK_EQ(host.core->Owners().Count(), size_t {1});
	CHECK(!IsMapped(path));
	host.core->UnloadLoadedPlugins();
	CHECK(FindRecord("openunload:open.lnested") < 0);
}

void OpenApiEventFaultGameplay() {
	Game game("open_api_event_fault_gameplay");
	game.Put(FIXTURE_DLL_open_event_fault, LoadScope::Mod, L"event_fault.dll");
	Host host;
	host.inGameplay = true;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openall:open.efault:1:0"));
	CHECK(host.fatal);
	CHECK(Logged(host, "A plugin faulted during gameplay; writing a local crash dump and ending the process."));
}

void OpenApiDirectory() {
	Game game("open_api_directory");
	const fs::path plugins = game.root / L"plugins";
	fs::create_directories(plugins);
	// "a_" sorts the dependent first in discovery order; REQUIRES still loads open.good before it.
	openloader::test::CopyFile(FIXTURE_DLL_open_needs_good, plugins / L"a_needs_good.dll");
	openloader::test::CopyFile(FIXTURE_DLL_open_good, plugins / L"b_open_good.dll");
	openloader::test::CopyFile(FIXTURE_DLL_open_needs_missing, plugins / L"c_orphan.dll");
	openloader::test::CopyFile(FIXTURE_DLL_good, plugins / L"d_good.dll");
	Host host;
	DirectoryLoadRequest request;
	request.pluginDirectory = plugins;
	request.configDirectory = game.root / L"config";
	request.logDirectory    = game.root / L"logs";
	request.rootDirectory   = game.root;
	const LoadReport report = host.core->LoadPluginDirectory(request);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {3});
	const int good  = FindRecord("openload:open.good:");
	const int needs = FindRecord("openload:open.needs:");
	CHECK(good >= 0 && needs > good);
	CHECK(FindRecord("openload:open.orphan") < 0);
	CHECK(report.FindById(LoadEventKind::DependencyIssue, "open.orphan") != nullptr);
	CHECK(FindRecord("load:good.plugin:") >= 0);
	// open.orphan was excluded for its missing dependency and counts as not loaded.
	CHECK(HasRecord("openall:open.good:3:1"));
	CHECK(HasRecord("openall:open.needs:3:1"));
	host.core->UnloadLoadedPlugins();
	// Reverse load order: the dependent unloads first.
	CHECK(FindRecord("openunload:open.needs") < FindRecord("openunload:open.good"));
}

void OpenApiRealPlugins() {
#if defined(REAL_PLUGIN_openloader_lua) && defined(REAL_PLUGIN_openloader_menu)
	Game game("open_api_real_plugins");
	game.Put(REAL_PLUGIN_openloader_lua, LoadScope::Global, L"openloader-lua.dll");
	game.Put(REAL_PLUGIN_openloader_menu, LoadScope::Global, L"openloader-menu.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Global, L"good.dll");
	const ScopeLayout globalLayout = ResolveScope(game.settings, LoadScope::Global);
	const fs::path luaConfig = globalLayout.configDirectory / L"openloader-lua.toml";
	fs::create_directories(luaConfig.parent_path());
	{
		std::ofstream out(luaConfig, std::ios::binary | std::ios::trunc);
		out << "scripts = \"probe\"\nhot_reload = true\n";
	}
	const fs::path luaScript = globalLayout.pluginDirectory / L"openloader-lua" / L"scripts" / L"probe.lua";
	fs::create_directories(luaScript.parent_path());
	{
		std::ofstream out(luaScript, std::ios::binary | std::ios::trunc);
		out << "ol.core.log(2, \"lua-config-probe:\" .. tostring(ol.core.config_get(\"hot_reload\")))\n";
	}
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	for (const auto& event : report.events) {
		std::printf("  event kind=%d %ls: %s / %s\n", static_cast<int>(event.kind), event.path.c_str(), event.title.c_str(),
		            event.detail.c_str());
	}
	CHECK_EQ(report.Count(LoadEventKind::Rejected), size_t {0});
	Expect(report, LoadEventKind::Loaded, L"openloader-menu.dll", "Loaded global plugin 'openloader-menu'");
	Expect(report, LoadEventKind::Loaded, L"good.dll", "Loaded global plugin 'good.plugin'");
	// The offline net table lets the Lua runtime load; without a UI backend the menu loads with its title menu off.
	Expect(report, LoadEventKind::Loaded, L"openloader-lua.dll", "Loaded global plugin 'openloader-lua'");
	CHECK_EQ(report.Count(LoadEventKind::Failed), size_t {0});
	CHECK(LoggedContaining(host, "lua-config-probe:true"));
	CHECK(LoggedContaining(host, "the title menu is off: the UI service is unavailable (" + std::to_string(OL_ERR_UNSUPPORTED)));
	host.core->UnloadLoadedPlugins();
#else
	CHECK(!"the openloader-lua and openloader-menu targets are not part of this build");
#endif
}

void UnreadableDllFails() {
	Game game("unreadable_dll_fails");
	const fs::path modPlugins = ResolveScope(game.settings, LoadScope::Mod).pluginDirectory;
	fs::create_directories(modPlugins);
	const fs::path corrupt = modPlugins / L"corrupt.dll";
	{
		std::ofstream out(corrupt, std::ios::binary | std::ios::trunc);
		out << "not a valid pe dll";
	}
	const ProbeResult probe = ProbePluginCandidate(corrupt.wstring(), LoadScope::Mod, 0, {});
	CHECK(probe.outcome == ProbeOutcome::Failed);
	CHECK_EQ(probe.title, std::string("Windows could not load the plugin"));
	CHECK(probe.detail.find("old alpha") == std::string::npos);

	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Failed), size_t {1});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), size_t {0});
	Expect(report, LoadEventKind::Failed, L"corrupt.dll", "Windows could not load the plugin");
}

void OpenApiGameFrameFault() {
	Game game("open_api_game_frame_fault");
	game.Put(FIXTURE_DLL_open_frame_fault, LoadScope::Mod, L"a_frame_fault.dll");
	game.Put(FIXTURE_DLL_open_frame_ok, LoadScope::Mod, L"b_frame_ok.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	openloader::test::ClearRecords();

	host.core->OpenApi().Events().FireGameFrame(10);
	CHECK(!host.fatal);
	CHECK(HasRecord("openframe:open.frame.fault:10"));
	CHECK(HasRecord("openframe:open.frame.ok:10"));
	CHECK(Logged(host, "OL-PLUGIN-FAULT open.frame.fault policy=disable where=an event callback"));
	const auto faulted = host.core->OpenApi().FindPlugin("open.frame.fault");
	CHECK(faulted.has_value() && faulted->state == static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
	const auto sibling = host.core->OpenApi().FindPlugin("open.frame.ok");
	CHECK(sibling.has_value() && sibling->state == static_cast<uint32_t>(OL_PLUGIN_STATE_LOADED));

	host.core->OpenApi().Events().FireGameFrame(11);
	CHECK(FindRecord("openframe:open.frame.fault:11") < 0);
	CHECK(HasRecord("openframe:open.frame.ok:11"));
	host.core->UnloadLoadedPlugins();
}

void OpenApiOverlayFault() {
	Game game("open_api_overlay_fault");
	game.Put(FIXTURE_DLL_open_overlay_fault, LoadScope::Mod, L"a_overlay_fault.dll");
	game.Put(FIXTURE_DLL_open_overlay_ok, LoadScope::Mod, L"b_overlay_ok.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	openloader::test::ClearRecords();

	host.core->RunOpenOverlayFrame(20, 1920, 1080);
	CHECK(!host.fatal);
	CHECK(HasRecord("openoverlay:open.overlay.fault:20"));
	CHECK(HasRecord("openoverlay:open.overlay.ok:20"));
	CHECK(Logged(host, "OL-PLUGIN-FAULT open.overlay.fault policy=disable where=an overlay callback"));
	const auto faulted = host.core->OpenApi().FindPlugin("open.overlay.fault");
	CHECK(faulted.has_value() && faulted->state == static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));
	const auto sibling = host.core->OpenApi().FindPlugin("open.overlay.ok");
	CHECK(sibling.has_value() && sibling->state == static_cast<uint32_t>(OL_PLUGIN_STATE_LOADED));

	host.core->RunOpenOverlayFrame(21, 1920, 1080);
	CHECK(FindRecord("openoverlay:open.overlay.fault:21") < 0);
	CHECK(HasRecord("openoverlay:open.overlay.ok:21"));
	host.core->UnloadLoadedPlugins();
}

void OpenApiConfig() {
	Game game("open_api_config");
	game.Put(FIXTURE_DLL_open_config, LoadScope::Mod, L"open_config.dll");
	const fs::path pluginToml = ResolveScope(game.settings, LoadScope::Mod).configDirectory / L"open.config.toml";
	fs::create_directories(pluginToml.parent_path());
	{
		std::ofstream out(pluginToml, std::ios::binary | std::ios::trunc);
		out << "hot_reload = true\nmax_items = 42\nscale = 1.5\nscripts = \"hud,loot\"\n";
	}
	const fs::path hostToml = game.root / L"OpenLoader.toml";
	{
		std::ofstream out(hostToml, std::ios::binary | std::ios::trunc);
		out << "[core]\nlog_level = \"debug\"\n\n[\"open.config\"]\nfrom_host = \"yes\"\n";
	}
	Host host(0, hostToml);
	openloader::test::ClearRecords();
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	CHECK(HasRecord("openconfig:open.config:bool=0:1"));
	CHECK(HasRecord("openconfig:open.config:int=0:42"));
	CHECK(HasRecord("openconfig:open.config:float=0:15"));
	CHECK(HasRecord("openconfig:open.config:str=" + std::to_string(OL_ERR_BUFFER_TOO_SMALL) + ":8:0:hud,loot"));
	CHECK(HasRecord("openconfig:open.config:missing=" + std::to_string(OL_ERR_NOT_FOUND)));
	CHECK(HasRecord("openconfig:open.config:wrong=" + std::to_string(OL_ERR_TYPE_MISMATCH)));
	CHECK(HasRecord("openconfig:open.config:loader=0:debug"));
	CHECK(HasRecord("openconfig:open.config:host=0:yes"));
	host.core->UnloadLoadedPlugins();
}

void OpenApiUnloadFault() {
	Game game("open_api_unload_fault");
	game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"a_good.dll");
	game.Put(FIXTURE_DLL_open_unload_fault, LoadScope::Mod, L"b_unload_fault.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	openloader::test::ClearRecords();

	host.core->UnloadLoadedPlugins(true);
	CHECK(LoggedContaining(host, "Plugin 'open.unload.fault' crashed during shutdown"));
	CHECK(HasRecord("openunload:open.unload.fault:self"));
	CHECK(HasRecord("openunload:open.good:self"));
}

void OpenApiCapabilities() {
	Game game("open_api_capabilities");
	Host host;
	CHECK_EQ(host.core->OpenApi().Capabilities(), uint64_t {OL_CAP_CONSOLE | OL_CAP_OVERLAY});
	CHECK((host.core->OpenApi().Capabilities() & (OL_CAP_HOOKS | OL_CAP_DIRECT_JOIN | OL_CAP_UI | OL_CAP_UI_EXT)) == 0);

	UiQueue ui;
	const ol_ui_backend uiBackend = MakeFakeUiBackend();
	host.core->BindOpenUi(&uiBackend, nullptr, ui.Binding());
	CHECK_EQ(host.core->OpenApi().Capabilities(), uint64_t {OL_CAP_CONSOLE | OL_CAP_OVERLAY | OL_CAP_UI | OL_CAP_UI_THREAD});

	ol_ui_ext_backend extBackend {};
	extBackend.structSize = OL_UI_EXT_BACKEND_V1_SIZE;
	CHECK(host.core->BindOpenUiExt(&extBackend, nullptr, ui.Binding()) == OL_OK);
	CHECK_EQ(host.core->OpenApi().Capabilities(),
	         uint64_t {OL_CAP_CONSOLE | OL_CAP_OVERLAY | OL_CAP_UI | OL_CAP_UI_EXT | OL_CAP_UI_THREAD});

	host.core->BindOpenUi(nullptr, nullptr, ui.Binding());
	CHECK_EQ(host.core->OpenApi().Capabilities(), uint64_t {OL_CAP_CONSOLE | OL_CAP_OVERLAY | OL_CAP_UI_EXT | OL_CAP_UI_THREAD});
	CHECK(host.core->BindOpenUiExt(nullptr, nullptr, ui.Binding()) == OL_OK);
	CHECK_EQ(host.core->OpenApi().Capabilities(), uint64_t {OL_CAP_CONSOLE | OL_CAP_OVERLAY});

#ifdef REAL_PLUGIN_sample_client_hud
	game.Put(REAL_PLUGIN_sample_client_hud, LoadScope::Global, L"sample_client_hud.dll");
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	CHECK_EQ(report.Count(LoadEventKind::Skipped), size_t {0});
	Expect(report, LoadEventKind::Loaded, L"sample_client_hud.dll", "Loaded global plugin 'sample.client_hud'");
	host.core->RunOpenOverlayFrame(1, 1920, 1080);
	host.core->UnloadLoadedPlugins();
#endif
}

// Seam fakes for driving a HostSession's lifecycle sink by hand.
struct MiniRegistry final : openloader::internal::Registry {
	std::map<openloader::internal::ComponentId, std::pair<uint32_t, void*>> entries;
	bool publish(openloader::internal::ComponentId id, uint32_t version, void* iface) noexcept override {
		if (iface == nullptr || entries.contains(id)) return false;
		entries[id] = {version, iface};
		return true;
	}
	void* find(openloader::internal::ComponentId id, uint32_t minVersion) const noexcept override {
		const auto it = entries.find(id);
		return it != entries.end() && it->second.first >= minVersion ? it->second.second : nullptr;
	}
	void withdraw(openloader::internal::ComponentId id) noexcept override { entries.erase(id); }
	void setCapability(openloader::internal::Capability, openloader::internal::Availability, const char*) noexcept override {}
	openloader::internal::Availability capability(openloader::internal::Capability) const noexcept override {
		return openloader::internal::Availability::Available;
	}
	const char* capabilityDetail(openloader::internal::Capability) const noexcept override { return ""; }
};
struct MiniHost final : openloader::internal::HostServices {
	openloader::internal::AttachSnapshot snap;
	const ol_render_audio_backend*       render = nullptr;
	void*                                userData = nullptr;
	const ol_render_audio_backend* renderAudio() const noexcept override { return render; }
	void* hostUserData() const noexcept override { return userData; }
	const openloader::internal::AttachSnapshot& attach() const noexcept override { return snap; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return false; }
	int32_t resolveGameSymbol(const char*, ol_symbol_kind_t, uint64_t*) noexcept override { return OL_SYM_NOT_FOUND; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
};
struct MiniHub final : openloader::internal::LifecycleHub {
	std::vector<openloader::internal::LifecycleSink*> sinks;
	bool down = false;
	bool addSink(openloader::internal::LifecycleSink& s) noexcept override {
		sinks.push_back(&s);
		return true;
	}
	void removeSink(openloader::internal::LifecycleSink& s) noexcept override { std::erase(sinks, &s); }
	bool shutdownRequested() const noexcept override { return down; }
};
struct MiniQueues final : openloader::internal::ThreadQueues {
	std::vector<openloader::internal::Task> game;
	std::vector<openloader::internal::Task> ui;

	~MiniQueues() override { shutdown(); }
	bool isGameThread() const noexcept override { return true; }
	DWORD uiThread = 0; // 0: every thread counts as the UI thread
	bool isUiThread() const noexcept override { return uiThread == 0 || GetCurrentThreadId() == uiThread; }
	openloader::internal::QueueStatus postToGame(const openloader::internal::Task& task) noexcept override {
		if (task.fn == nullptr) return openloader::internal::QueueStatus::InvalidArgument;
		game.push_back(task);
		return openloader::internal::QueueStatus::Accepted;
	}
	openloader::internal::QueueStatus postToUi(const openloader::internal::Task& task) noexcept override {
		if (task.fn == nullptr) return openloader::internal::QueueStatus::InvalidArgument;
		ui.push_back(task);
		return openloader::internal::QueueStatus::Accepted;
	}
	openloader::internal::ThreadRoleLatch::Result enterCallback(openloader::internal::ThreadRole) noexcept override {
		return openloader::internal::ThreadRoleLatch::Result::Matched;
	}
	size_t drain(openloader::internal::ThreadRole role) noexcept override {
		auto& queue = role == openloader::internal::ThreadRole::Game ? game : ui;
		std::vector<openloader::internal::Task> batch;
		batch.swap(queue);
		for (const auto& task : batch) {
			task.fn(task.context, openloader::internal::TaskDisposition::Run);
		}
		return batch.size();
	}
	void cancelOwner(openloader::internal::OwnerToken owner) noexcept override {
		for (auto* queue : {&game, &ui}) {
			std::vector<openloader::internal::Task> keep;
			for (const auto& task : *queue) {
				if (task.owner == owner) {
					task.fn(task.context, openloader::internal::TaskDisposition::Cancelled);
				} else {
					keep.push_back(task);
				}
			}
			*queue = std::move(keep);
		}
	}
	void shutdown() noexcept override {
		for (auto* queue : {&game, &ui}) {
			std::vector<openloader::internal::Task> batch;
			batch.swap(*queue);
			for (const auto& task : batch) {
				task.fn(task.context, openloader::internal::TaskDisposition::Cancelled);
			}
		}
	}
};

// Binds every ABI plugin; HostSession loads none without an adapter.
struct MiniAdapter final : openloader::internal::compat::CompatAdapter {
	bool supportsAbi(uint32_t) const noexcept override { return true; }
	bool bindPlugin(const openloader::internal::compat::PluginBinding&) noexcept override { return true; }
	void unbindPlugin(const void*) noexcept override {}
	bool findBinding(const void*, openloader::internal::compat::PluginBinding&) const noexcept override { return false; }
	openloader::internal::compat::QueryResult query(const void*, uint32_t, uint32_t, const void** service) noexcept override {
		if (service != nullptr) *service = nullptr;
		return openloader::internal::compat::QueryResult::Unavailable;
	}
	void resetSession() noexcept override {}
};

enum class PluginRoute { GameScopes, PluginDirectory };

// Loads the ABI 4 fixture through a HostSession and checks the build metadata in the context it received.
void CheckHostSessionContext(const std::string& name, PluginRoute route, bool hostReportsBuild) {
	const bool scopes = route == PluginRoute::GameScopes;
	Game       game(name);
	const fs::path plugins = game.root / L"plugins";
	fs::create_directories(plugins);
	if (scopes) {
		game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
	} else {
		openloader::test::CopyFile(FIXTURE_DLL_good, plugins / L"good.dll");
	}
	SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", scopes ? game.root.c_str() : nullptr);
	SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", scopes ? L"testmod" : nullptr);

	MiniRegistry registry;
	MiniHost     hostServices;
	MiniHub      hub;
	MiniQueues   queues;
	MiniAdapter  adapter;
	registry.publish(openloader::internal::ComponentId::LifecycleHub, 1, &hub);
	registry.publish(openloader::internal::ComponentId::ThreadQueues, 1, &queues);
	registry.publish(openloader::internal::ComponentId::CompatAdapter, 1,
	                 static_cast<openloader::internal::compat::CompatAdapter*>(&adapter));

	const std::string pluginDirUtf8 = Utf8(plugins);
	if (!scopes) {
		hostServices.snap.pluginDir = pluginDirUtf8;
	}
	if (hostReportsBuild) {
		hostServices.snap.gameVersion     = "9.9.10001";
		hostServices.snap.gameBuild       = "10001";
		hostServices.snap.dataBuildNumber = 10001u;
		hostServices.snap.launchPlatform  = 3u;
		hostServices.snap.runtimeFlags    = 0x12u;
	}

	HostSession session(registry, hostServices.snap, hostServices);
	CHECK(session.Link());
	CHECK_EQ(session.loadAll(), OL_OK);

	const auto loaded = session.CoreRef().LoadedPlugins();
	const auto good   = FindLoaded(loaded, "good.plugin");
	CHECK(good.has_value());
	const D2RL::PluginContext* context = good->context;
	CHECK_EQ(context->abiVersion, 4u);
	if (hostReportsBuild) {
		CHECK(context->buildVersion != nullptr && context->buildName != nullptr);
		CHECK_EQ(std::string(context->buildVersion), std::string("9.9.10001"));
		CHECK_EQ(std::string(context->buildName), std::string("10001"));
		CHECK_EQ(context->modDataVersionBuild, 10001u);
		CHECK_EQ(context->launchPlatform, 3u);
		CHECK_EQ(context->runtimeFlags, 0x12u);
	} else {
		CHECK(context->buildVersion == nullptr);
		CHECK(context->buildName == nullptr);
		CHECK_EQ(context->modDataVersionBuild, 0u);
		CHECK_EQ(context->launchPlatform, 0u);
		CHECK_EQ(context->runtimeFlags, 0u);
	}
	session.Unlink();
}

void HostSessionContextScopes() {
	CheckHostSessionContext("host_session_context_scopes", PluginRoute::GameScopes, true);
}

void HostSessionContextScopesV1() {
	CheckHostSessionContext("host_session_context_scopes_v1", PluginRoute::GameScopes, false);
}

void HostSessionContextDirectory() {
	CheckHostSessionContext("host_session_context_directory", PluginRoute::PluginDirectory, true);
}

void HostSessionContextDirectoryV1() {
	CheckHostSessionContext("host_session_context_directory_v1", PluginRoute::PluginDirectory, false);
}

struct SessionAspectHost {
	int  calls     = 0;
	bool hasAspect = false;
	ol_aspect_override last {};
	void* aspectUserData = nullptr;
	void* bindUserData   = nullptr;
};
SessionAspectHost g_sessionAspect;

int32_t OL_CALL SessionFakeSetAspect(const ol_aspect_override* aspect, void* userData) OL_NOEXCEPT {
	++g_sessionAspect.calls;
	g_sessionAspect.aspectUserData = userData;
	g_sessionAspect.hasAspect = aspect != nullptr;
	g_sessionAspect.last      = aspect != nullptr ? *aspect : ol_aspect_override {};
	return OL_OK;
}

int32_t OL_CALL SessionFakeBindCore(const ol_render_audio_core_hooks*, void*, void* userData) OL_NOEXCEPT {
	g_sessionAspect.bindUserData = userData;
	return OL_OK;
}

// [RC-03] A HostSession over a host that may lend a render backend, with OpenLoader.toml's [render] section.
struct RenderSessionRig {
	Game         game;
	fs::path     hostToml;
	std::string  hostTomlUtf8;
	MiniRegistry registry;
	MiniHost     hostServices;
	MiniHub      hub;
	MiniQueues   queues;
	ol_render_audio_backend backend {};
	int          hostContext = 0; // stands in for ol_host_services.userData

	RenderSessionRig(const std::string& name, const std::string& renderToml, bool lendBackend) : game(name) {
		SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", nullptr);
		SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", nullptr);
		hostToml = game.root / L"OpenLoader.toml";
		{
			std::ofstream out(hostToml, std::ios::binary | std::ios::trunc);
			out << renderToml;
		}
		hostTomlUtf8 = Utf8(hostToml);
		hostServices.snap.configPath = hostTomlUtf8;
		registry.publish(openloader::internal::ComponentId::LifecycleHub, 1, &hub);
		registry.publish(openloader::internal::ComponentId::ThreadQueues, 1, &queues);
		backend.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE;
		backend.bindCore   = SessionFakeBindCore;
		backend.setAspect  = SessionFakeSetAspect;
		hostServices.userData = &hostContext;
		if (lendBackend) hostServices.render = &backend;
		g_sessionAspect = SessionAspectHost {};
	}
};

ol_result QueryRender(HostSession& session, const ol_render_api** out = nullptr) {
	const void* table = nullptr;
	const ol_result result =
	    session.CoreRef().OpenApi().Table().queryService(ol_plugin {1}, OL_SERVICE_RENDER, OL_RENDER_VERSION, &table);
	if (out != nullptr) *out = static_cast<const ol_render_api*>(table);
	return result;
}

// Link hands the host the [render] aspect at once; the first UI frame fixes the render thread; Unlink restores stock.
void HostSessionRenderAspect() {
	RenderSessionRig rig("host_session_render_aspect", "[render]\naspect = \"ultrawide\"\naspect_pillarbox_ui = true\n", true);
	{
		HostSession session(rig.registry, rig.hostServices.snap, rig.hostServices);
		CHECK(session.Settings().render.aspectNumerator == 8u && session.Settings().render.aspectDenominator == 1u);
		CHECK(session.Link());
		CHECK(g_sessionAspect.hasAspect);
		CHECK_EQ(g_sessionAspect.last.numerator, 8u);
		CHECK_EQ(g_sessionAspect.last.denominator, 1u);
		CHECK_EQ(g_sessionAspect.last.flags, OL_ASPECT_PILLARBOX);
		// ol_host_services.userData reaches the backend unchanged.
		CHECK(g_sessionAspect.bindUserData == &rig.hostContext);
		CHECK(g_sessionAspect.aspectUserData == &rig.hostContext);
		CHECK((session.CoreRef().OpenApi().Capabilities() & OL_CAP_RENDER) != 0);
		const ol_render_api* render = nullptr;
		CHECK_EQ(QueryRender(session, &render), OL_OK);
		CHECK(render != nullptr);
		if (render == nullptr) return;

		ol_aspect_override pushed {};
		pushed.structSize  = OL_ASPECT_OVERRIDE_V1_SIZE;
		pushed.numerator   = 21;
		pushed.denominator = 9;
		ol_render_override record {};
		ol_result worker = OL_ERR_INTERNAL;
		std::thread([&] { worker = render->pushAspect(ol_plugin {2}, &pushed, &record); }).join();
		CHECK_EQ(worker, OL_OK);
		CHECK_EQ(g_sessionAspect.last.numerator, 21u);
		for (auto* sink : rig.hub.sinks) sink->onUiFrame(1);
		std::thread([&] { worker = render->removeOverride(ol_plugin {2}, record); }).join();
		CHECK_EQ(worker, OL_ERR_WRONG_THREAD);
		CHECK_EQ(render->removeOverride(ol_plugin {2}, record), OL_OK);
		CHECK_EQ(g_sessionAspect.last.numerator, 8u);

		session.Unlink();
		CHECK(!g_sessionAspect.hasAspect);
		CHECK_EQ(QueryRender(session), OL_ERR_UNSUPPORTED);
		CHECK((session.CoreRef().OpenApi().Capabilities() & OL_CAP_RENDER) == 0);
		const int calls = g_sessionAspect.calls;
		CHECK_EQ(render->pushAspect(ol_plugin {2}, &pushed, &record), OL_ERR_UNSUPPORTED);
		CHECK_EQ(g_sessionAspect.calls, calls);
	}
	CHECK(!g_sessionAspect.hasAspect);
}

// A stock [render] section hands the host no aspect of its own.
void HostSessionRenderStock() {
	RenderSessionRig rig("host_session_render_stock", "[render]\naspect = \"stock\"\naspect_pillarbox_ui = true\n", true);
	HostSession session(rig.registry, rig.hostServices.snap, rig.hostServices);
	CHECK(session.Link());
	CHECK(!g_sessionAspect.hasAspect);
	CHECK_EQ(QueryRender(session), OL_OK);
	session.Unlink();
	CHECK(!g_sessionAspect.hasAspect);
}

// Without a host render backend the session links, and the render table is not served.
void HostSessionRenderNoBackend() {
	RenderSessionRig rig("host_session_render_no_backend", "[render]\naspect = \"ultrawide\"\n", false);
	HostSession session(rig.registry, rig.hostServices.snap, rig.hostServices);
	CHECK(session.Link());
	CHECK_EQ(QueryRender(session), OL_ERR_UNSUPPORTED);
	CHECK((session.CoreRef().OpenApi().Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == 0);
	CHECK_EQ(g_sessionAspect.calls, 0);
	session.Unlink();
	CHECK_EQ(g_sessionAspect.calls, 0);
}

void HostSessionOpenLifecycle() {
	Game game("host_session_open_lifecycle");
	const fs::path plugins = game.root / L"plugins";
	fs::create_directories(plugins);
	openloader::test::CopyFile(FIXTURE_DLL_open_frame_fault, plugins / L"a_fault.dll");
	openloader::test::CopyFile(FIXTURE_DLL_open_frame_ok, plugins / L"b_ok.dll");

	MiniRegistry registry;
	MiniHost     hostServices;
	MiniHub      hub;
	MiniQueues   queues;
	registry.publish(openloader::internal::ComponentId::LifecycleHub, 1, &hub);
	registry.publish(openloader::internal::ComponentId::ThreadQueues, 1, &queues);

	const std::string pluginDirUtf8 = Utf8(plugins);
	hostServices.snap.pluginDir     = pluginDirUtf8;
	HostSession session(registry, hostServices.snap, hostServices);
	CHECK(session.Link());

	openloader::runtime::RuntimeServices* runtimeServices = openloader::runtime::ActiveRuntimeServices();
	CHECK(runtimeServices != nullptr);

	D2RL::PluginContext sdkContext {};
	sdkContext.contextSize = D2RL::PluginContextSize;
	sdkContext.abiVersion  = 4;
	sdkContext.pluginId    = "host.lifecycle.probe";
	const auto sdkKey = session.CoreRef().Owners().Register(&sdkContext);
	CHECK(sdkKey.has_value());

	struct LifecycleProbe {
		HostSession*                          session                      = nullptr;
		openloader::runtime::RuntimeServices* services                     = nullptr;
		const D2RL::PluginContext*            sdkContext                   = nullptr;
		std::vector<std::string>              order;
		int                                   readyCount                   = 0;
		int                                   shutdownCount                = 0;
		int                                   dataTablesCount              = 0;
		int                                   gameTasksRan                 = 0;
		uint32_t                              createdSession               = 0;
		uint32_t                              destroyedSession             = 0;
		bool                                  sdkJoinInGame                = false;
		bool                                  openCreateInGame             = false;
		bool                                  sdkLeaveInGame               = false;
		bool                                  openDestroyInGame            = false;
		uint64_t                              joinGeneration               = 0;
		uint64_t                              leaveGeneration              = 0;
		uint32_t                              shutdownPhase                = 0;
		bool                                  shutdownWorkersClosed        = true;
		bool                                  shutdownDataTablesDispatched = false;
		D2RL::Threads::Result                 sdkJoinQueue                 = D2RL::Threads::Result::Unavailable;
		D2RL::Threads::Result                 openCreateQueue              = D2RL::Threads::Result::Unavailable;
		D2RL::Threads::Result                 sdkLeaveQueue                = D2RL::Threads::Result::Unavailable;
		D2RL::Threads::Result                 openDestroyQueue             = D2RL::Threads::Result::Unavailable;
		D2RL::Threads::Result                 shutdownUiQueue              = D2RL::Threads::Result::Unavailable;

		static void __cdecl OnGameTask(const D2RL::PluginContext*, void* ud) noexcept {
			++static_cast<LifecycleProbe*>(ud)->gameTasksRan;
		}
		static void __cdecl OnUiTask(const D2RL::PluginContext*, void*) noexcept {}
		static void __cdecl OnDataTables(const D2RL::PluginContext*, const D2RL::Lifecycle::DataTablesLoadedEvent*,
		                                 void* ud) noexcept {
			++static_cast<LifecycleProbe*>(ud)->dataTablesCount;
		}
		static void __cdecl OnGameplay(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* ev,
		                               void* ud) noexcept {
			auto*      probe  = static_cast<LifecycleProbe*>(ud);
			const bool inGame = probe->services != nullptr && probe->services->lifecycle.InActiveGame();
			if (ev->kind == D2RL::Lifecycle::GameplayEventKind::GameJoined) {
				probe->order.push_back("sdk:join");
				probe->sdkJoinInGame  = inGame;
				probe->joinGeneration = ev->sessionGeneration;
				probe->sdkJoinQueue   = probe->services->thread.Queue(probe->sdkContext, &OnGameTask, probe, true);
			} else if (ev->kind == D2RL::Lifecycle::GameplayEventKind::GameLeft) {
				probe->order.push_back("sdk:leave");
				probe->sdkLeaveInGame  = inGame;
				probe->leaveGeneration = ev->sessionGeneration;
				probe->sdkLeaveQueue  = probe->services->thread.Queue(probe->sdkContext, &OnGameTask, probe, true);
			}
		}
	};
	LifecycleProbe probe;
	probe.session    = &session;
	probe.services   = runtimeServices;
	probe.sdkContext = &sdkContext;

	const auto* lifecycleTable = static_cast<const D2RL::LifecycleService*>(runtimeServices->lifecycle.Table());
	CHECK(lifecycleTable != nullptr);
	D2RL::Lifecycle::ListenerHandle listenerHandle = 0;
	const D2RL::Lifecycle::DataTablesLoadedListener dtListener {
	    D2RL::Lifecycle::DataTablesLoadedListenerSize, 0, &LifecycleProbe::OnDataTables, &probe};
	CHECK(lifecycleTable->registerDataTablesLoadedListener(&sdkContext, &dtListener, &listenerHandle)
	      == D2RL::Lifecycle::Result::Success);
	for (auto kind : {D2RL::Lifecycle::GameplayEventKind::GameJoined, D2RL::Lifecycle::GameplayEventKind::GameLeft}) {
		const D2RL::Lifecycle::GameplayEventListener gpListener {
		    D2RL::Lifecycle::GameplayEventListenerSize, 0, kind, 0, &LifecycleProbe::OnGameplay, &probe};
		CHECK(lifecycleTable->registerGameplayEventListener(&sdkContext, &gpListener, &listenerHandle)
		      == D2RL::Lifecycle::Result::Success);
	}
	CHECK(session.CoreRef().Owners().Publish(*sdkKey));

	const ol_plugin observer {90001};
	ol_subscription sub {};
	auto& events = session.CoreRef().OpenApi().Events();
	CHECK(events.Subscribe(observer, OL_EVENT_READY, OL_THREAD_ANY, 0,
	                       [](const ol_event*, void* ud) OL_NOEXCEPT { ++static_cast<LifecycleProbe*>(ud)->readyCount; },
	                       &probe, &sub)
	      == OL_OK);
	CHECK(events.Subscribe(observer, OL_EVENT_SHUTDOWN, OL_THREAD_ANY, 0,
	                       [](const ol_event*, void* ud) OL_NOEXCEPT {
		                       auto* p = static_cast<LifecycleProbe*>(ud);
		                       ++p->shutdownCount;
		                       p->shutdownPhase         = p->session->CoreRef().OpenApi().Phase();
		                       p->shutdownWorkersClosed = p->session->Workers().Closed();
		                       p->shutdownUiQueue       = p->services->thread.Queue(p->sdkContext,
		                                                                            &LifecycleProbe::OnUiTask, nullptr, false);
		                       const int before         = p->dataTablesCount;
		                       p->services->lifecycle.DispatchDataTablesLoaded();
		                       p->shutdownDataTablesDispatched = p->dataTablesCount > before;
	                       },
	                       &probe, &sub)
	      == OL_OK);
	CHECK(events.Subscribe(observer, OL_EVENT_SESSION_CREATE, OL_THREAD_ANY, 0,
	                       [](const ol_event* ev, void* ud) OL_NOEXCEPT {
		                       auto* p            = static_cast<LifecycleProbe*>(ud);
		                       p->order.push_back("open:create");
		                       p->createdSession   = reinterpret_cast<const ol_event_session*>(ev)->sessionId;
		                       p->openCreateInGame = p->services->lifecycle.InActiveGame();
		                       p->openCreateQueue  = p->services->thread.Queue(p->sdkContext, &LifecycleProbe::OnGameTask,
		                                                                       p, true);
	                       },
	                       &probe, &sub)
	      == OL_OK);
	CHECK(events.Subscribe(observer, OL_EVENT_SESSION_DESTROY, OL_THREAD_ANY, 0,
	                       [](const ol_event* ev, void* ud) OL_NOEXCEPT {
		                       auto* p              = static_cast<LifecycleProbe*>(ud);
		                       p->order.push_back("open:destroy");
		                       p->destroyedSession  = reinterpret_cast<const ol_event_session*>(ev)->sessionId;
		                       p->openDestroyInGame = p->services->lifecycle.InActiveGame();
		                       p->openDestroyQueue  = p->services->thread.Queue(p->sdkContext, &LifecycleProbe::OnGameTask,
		                                                                        p, true);
	                       },
	                       &probe, &sub)
	      == OL_OK);

	CHECK_EQ(session.loadAll(), OL_OK);
	CHECK_EQ(session.loadedCount(), size_t {2});
	session.attachEnded();
	CHECK_EQ(session.CoreRef().OpenApi().Phase(), static_cast<uint32_t>(OL_PHASE_RUNNING));
	CHECK_EQ(probe.readyCount, 1);

	openloader::test::ClearRecords();
	for (auto* s : hub.sinks) s->onFrame(42);
	CHECK(HasRecord("openframe:open.frame.fault:42"));
	CHECK(HasRecord("openframe:open.frame.ok:42"));
	const auto faulted = session.CoreRef().OpenApi().FindPlugin("open.frame.fault");
	CHECK(faulted.has_value() && faulted->state == static_cast<uint32_t>(OL_PLUGIN_STATE_FAULTED));

	for (auto* s : hub.sinks) s->onFrame(43);
	CHECK(FindRecord("openframe:open.frame.fault:43") < 0);
	CHECK(HasRecord("openframe:open.frame.ok:43"));

	CHECK(!runtimeServices->lifecycle.InActiveGame());
	for (auto* s : hub.sinks) s->onUiFrame(1);
	CHECK(probe.order.empty());

	// The game thread opens the session; GameJoined waits for the next UI frame.
	for (auto* s : hub.sinks) s->onGameCreate(7);
	CHECK_EQ(probe.createdSession, uint32_t {7});
	CHECK(probe.openCreateInGame);
	CHECK(runtimeServices->lifecycle.InActiveGame());
	CHECK(probe.openCreateQueue == D2RL::Threads::Result::Success);
	CHECK((probe.order == std::vector<std::string> {"open:create"}));

	const uint64_t generation = runtimeServices->lifecycle.SessionGeneration();
	for (auto* s : hub.sinks) s->onUiFrame(2);
	CHECK(probe.sdkJoinInGame);
	CHECK(probe.sdkJoinQueue == D2RL::Threads::Result::Success);
	CHECK_EQ(probe.joinGeneration, generation);
	CHECK((probe.order == std::vector<std::string> {"open:create", "sdk:join"}));
	for (auto* s : hub.sinks) s->onUiFrame(3);
	CHECK((probe.order == std::vector<std::string> {"open:create", "sdk:join"}));

	for (auto* s : hub.sinks) s->onGameDestroy(7);
	CHECK_EQ(probe.destroyedSession, uint32_t {7});
	CHECK(probe.openDestroyInGame);
	CHECK(probe.openDestroyQueue == D2RL::Threads::Result::Success);
	CHECK((probe.order == std::vector<std::string> {"open:create", "sdk:join", "open:destroy"}));
	// The poll's game stays open until its GameLeft has run.
	CHECK(runtimeServices->lifecycle.InActiveGame());
	// Game tasks queued from create, join and destroy carry session 7 and drop once EndSession(7) clears it.
	CHECK_EQ(queues.drain(openloader::internal::ThreadRole::Game), size_t {3});
	CHECK_EQ(probe.gameTasksRan, 0);

	for (auto* s : hub.sinks) s->onUiFrame(4);
	CHECK(probe.sdkLeaveInGame);
	CHECK_EQ(probe.leaveGeneration, generation);
	CHECK(!runtimeServices->lifecycle.InActiveGame());
	CHECK((probe.order == std::vector<std::string> {"open:create", "sdk:join", "open:destroy", "sdk:leave"}));
	// GameLeft runs after EndSession(7), so its game task carries no session and still runs.
	CHECK(probe.sdkLeaveQueue == D2RL::Threads::Result::Success);
	CHECK_EQ(queues.drain(openloader::internal::ThreadRole::Game), size_t {1});
	CHECK_EQ(probe.gameTasksRan, 1);
	for (auto* s : hub.sinks) s->onUiFrame(5);
	CHECK_EQ(probe.order.size(), size_t {4});

	hub.down = true;
	for (auto* s : hub.sinks) s->onShutdown();
	CHECK_EQ(session.CoreRef().OpenApi().Phase(), static_cast<uint32_t>(OL_PHASE_SHUTDOWN));
	CHECK_EQ(probe.shutdownCount, 1);
	CHECK_EQ(probe.shutdownPhase, static_cast<uint32_t>(OL_PHASE_SHUTDOWN));
	CHECK(!probe.shutdownWorkersClosed);
	CHECK(session.Workers().Closed());
	CHECK(probe.shutdownUiQueue == D2RL::Threads::Result::Success);
	CHECK(probe.shutdownDataTablesDispatched);
	CHECK(runtimeServices->thread.Queue(&sdkContext, &LifecycleProbe::OnUiTask, nullptr, false)
	      == D2RL::Threads::Result::Unavailable);
	const int dataTablesAfterShutdown = probe.dataTablesCount;
	runtimeServices->lifecycle.DispatchDataTablesLoaded();
	CHECK_EQ(probe.dataTablesCount, dataTablesAfterShutdown);

	queues.cancelOwner(sdkKey->generation);
	CHECK(session.CoreRef().Owners().Drain(*sdkKey));
	CHECK(session.CoreRef().Owners().Finalize(*sdkKey));
	session.Unlink();
}

// The UI frame polls GameplayHooks; every gameplay event reaches its listener on the UI thread, in order.
void HostSessionGameplayPoll() {
	using Kind = D2RL::Lifecycle::GameplayEventKind;
	using openloader::runtime::GameplaySnapshot;

	struct MockGameplay final : openloader::runtime::GameplayHooks {
		GameplaySnapshot next {};
		DWORD            readThread = 0;
		GameplaySnapshot ReadGameplay() noexcept override {
			readThread = GetCurrentThreadId();
			return next;
		}
	};
	struct Seen {
		Kind     kind;
		uint32_t player;
		int32_t  previous;
		int32_t  current;
		uint32_t difficulty;
		uint32_t quest;
		uint64_t generation;
		DWORD    thread;
	};
	struct Want {
		Kind     kind;
		uint32_t player   = D2RL::Lifecycle::InvalidUnitId;
		int32_t  previous = 0;
		int32_t  current  = 0;
		uint32_t difficulty = 0;
		uint32_t quest      = 0;
	};
	struct Listener {
		std::vector<Seen> seen;
		static void __cdecl OnGameplay(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* ev, void* ud) noexcept {
			static_cast<Listener*>(ud)->seen.push_back({ev->kind, ev->playerId, ev->previousValue, ev->currentValue,
			                                            ev->difficulty, ev->questRecordId, ev->sessionGeneration,
			                                            GetCurrentThreadId()});
		}
	};

	Game game("host_session_gameplay_poll");
	MiniRegistry registry;
	MiniHost     hostServices;
	MiniHub      hub;
	MiniQueues   queues;
	const DWORD  uiThread = GetCurrentThreadId();
	queues.uiThread       = uiThread;
	registry.publish(openloader::internal::ComponentId::LifecycleHub, 1, &hub);
	registry.publish(openloader::internal::ComponentId::ThreadQueues, 1, &queues);
	HostSession session(registry, hostServices.snap, hostServices);
	CHECK(session.Link());
	openloader::runtime::RuntimeServices* services = openloader::runtime::ActiveRuntimeServices();
	CHECK(services != nullptr);
	// Without game symbols no family reads the client, so the host session drives the poll.
	CHECK(!services->HasGameplayHooks());

	D2RL::PluginContext context {};
	context.contextSize = D2RL::PluginContextSize;
	context.abiVersion  = 4;
	context.pluginId    = "host.gameplay.probe";
	const auto key = session.CoreRef().Owners().Register(&context);
	CHECK(key.has_value());
	Listener listener;
	const auto* table = static_cast<const D2RL::LifecycleService*>(services->lifecycle.Table());
	for (uint32_t kind = 1; kind <= 8; ++kind) {
		const D2RL::Lifecycle::GameplayEventListener entry {D2RL::Lifecycle::GameplayEventListenerSize, 0,
		                                                    static_cast<Kind>(kind), 0, &Listener::OnGameplay, &listener};
		D2RL::Lifecycle::ListenerHandle handle = 0;
		CHECK(table->registerGameplayEventListener(&context, &entry, &handle) == D2RL::Lifecycle::Result::Success);
	}
	CHECK(session.CoreRef().Owners().Publish(*key));

	MockGameplay mock;
	services->SetGameplayHooks(&mock);
	CHECK(services->HasGameplayHooks());

	uint64_t frame = 0;
	const auto uiFrame = [&] {
		for (auto* s : hub.sinks) s->onUiFrame(++frame);
	};
	const auto onServer = [&](auto&& call) {
		DWORD       serverThread = 0;
		std::thread server([&] {
			serverThread = GetCurrentThreadId();
			for (auto* s : hub.sinks) call(*s);
		});
		server.join();
		CHECK(serverThread != uiThread);
	};
	const auto expect = [&](std::initializer_list<Want> wants, uint64_t generation) {
		CHECK_EQ(listener.seen.size(), wants.size());
		size_t i = 0;
		for (const Want& want : wants) {
			if (i >= listener.seen.size()) {
				break;
			}
			const Seen& got = listener.seen[i++];
			CHECK(got.kind == want.kind);
			CHECK_EQ(got.player, want.player);
			CHECK_EQ(got.previous, want.previous);
			CHECK_EQ(got.current, want.current);
			CHECK_EQ(got.difficulty, want.difficulty);
			CHECK_EQ(got.quest, want.quest);
			CHECK_EQ(got.generation, generation);
			CHECK_EQ(got.thread, uiThread);
		}
		listener.seen.clear();
	};
	const auto inTown = [](uintptr_t game) {
		GameplaySnapshot s {};
		s.game           = game;
		s.hasPlayer      = true;
		s.playerId       = 5;
		s.act            = 0;
		s.level          = 1;
		s.characterLevel = 10;
		s.mode           = 1;
		s.hasQuests      = {true, true, true};
		return s;
	};
	constexpr uintptr_t GameA = 0x1000;

	// Out of game: an empty client and a faulted read raise nothing.
	uiFrame();
	CHECK_EQ(mock.readThread, uiThread);
	mock.next = GameplaySnapshot {.valid = false};
	uiFrame();
	expect({}, 0);
	CHECK(!services->lifecycle.InActiveGame());

	// The server thread creates the game; the client game appears before its player.
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameCreate(11); });
	CHECK(services->lifecycle.InActiveGame());
	expect({}, 0);
	const uint64_t first = services->lifecycle.SessionGeneration();
	mock.next      = GameplaySnapshot {};
	mock.next.game = GameA;
	uiFrame();
	expect({{Kind::GameJoined}}, first);

	mock.next = inTown(GameA);
	uiFrame();
	expect({{Kind::LocalPlayerReady, 5}, {Kind::ActChanged, 5, -1, 0}, {Kind::LevelChanged, 5, -1, 1}}, first);
	uiFrame();
	expect({}, first);

	mock.next.level = 2;
	uiFrame();
	expect({{Kind::LevelChanged, 5, 1, 2}}, first);
	mock.next.act   = 1;
	mock.next.level = 40;
	uiFrame();
	expect({{Kind::ActChanged, 5, 0, 1}, {Kind::LevelChanged, 5, 2, 40}}, first);
	mock.next.characterLevel = 11;
	uiFrame();
	expect({{Kind::PlayerLevelChanged, 5, 10, 11}}, first);
	mock.next.quests[1][3] |= openloader::runtime::QuestPrimaryGoalDone;
	uiFrame();
	expect({{Kind::QuestCompleted, 5, 0, 0, 1, 3}}, first);
	mock.next.mode = 0;
	uiFrame();
	expect({}, first);
	mock.next.mode = 1;
	uiFrame();
	expect({{Kind::PlayerResurrected, 5}}, first);
	GameplaySnapshot held = mock.next;
	mock.next             = GameplaySnapshot {.valid = false};
	uiFrame();
	expect({}, first);
	mock.next = held;

	// Save & Exit: the server ends the game while the client still names it.
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameDestroy(11); });
	CHECK(services->lifecycle.InActiveGame());
	uiFrame();
	expect({{Kind::GameLeft, 5}}, first);
	CHECK(!services->lifecycle.InActiveGame());
	uiFrame();
	mock.next = GameplaySnapshot {};
	uiFrame();
	expect({}, 0);

	// Re-enter on the same game pointer: a new generation, and completions already held are the baseline.
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameCreate(12); });
	const uint64_t second = services->lifecycle.SessionGeneration();
	CHECK(second != first);
	mock.next = held;
	mock.next.act   = 0;
	mock.next.level = 1;
	uiFrame();
	expect({{Kind::GameJoined}, {Kind::LocalPlayerReady, 5}, {Kind::ActChanged, 5, -1, 0}, {Kind::LevelChanged, 5, -1, 1}},
	       second);
	// A late destroy for the older session neither ends nor leaves the newer one.
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameDestroy(11); });
	CHECK(services->lifecycle.InActiveGame());
	uiFrame();
	expect({}, second);
	CHECK_EQ(services->lifecycle.SessionGeneration(), second);
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameDestroy(12); });
	mock.next = GameplaySnapshot {};
	uiFrame();
	expect({{Kind::GameLeft, 5}}, second);

	// Nothing is raised once the host shuts down.
	hub.down = true;
	for (auto* s : hub.sinks) s->onShutdown();
	onServer([](openloader::internal::LifecycleSink& s) { s.onGameCreate(13); });
	mock.next = inTown(GameA);
	uiFrame();
	expect({}, 0);
	CHECK(!services->lifecycle.InActiveGame());

	services->SetGameplayHooks(nullptr);
	queues.cancelOwner(key->generation);
	CHECK(session.CoreRef().Owners().Drain(*key));
	CHECK(session.CoreRef().Owners().Finalize(*key));
	session.Unlink();
}

struct FakeClientSession {
	uintptr_t header     = 0xCAFEu;
	uintptr_t activeGame = 0u;
};

struct DevSessionMockState {
	FakeClientSession        clientSession {};
	uint8_t                  debugDisabled          = 0u;
	bool                     debugDisabledByMod     = false;
	int32_t                  cheatsEnabled          = 0;
	uint8_t                  compatPolicyAllowDebug = 0xFFu;
	uint8_t                  compatPolicyAllowExec  = 0xFFu;
	size_t                   compatPolicyCalls      = 0u;
	std::vector<std::string> compatCommands;
	std::vector<std::string> directCommands;
	std::vector<int32_t>     cheatsDuringDirect;
};

DevSessionMockState* g_devMock = nullptr;

bool __cdecl MockCompatExecConsole(const char* command) {
	if (g_devMock == nullptr || command == nullptr) return false;
	g_devMock->compatCommands.emplace_back(command);
	return true;
}

void __cdecl MockDirectExecConsole(const char* command) {
	if (g_devMock == nullptr || command == nullptr) return;
	g_devMock->directCommands.emplace_back(command);
	g_devMock->cheatsDuringDirect.push_back(g_devMock->cheatsEnabled);
}

int32_t __cdecl MockGetCheatsEnabled() {
	return g_devMock != nullptr ? g_devMock->cheatsEnabled : 0;
}

void __cdecl MockSetCheatsEnabled(int32_t value) {
	if (g_devMock != nullptr) g_devMock->cheatsEnabled = value;
}

void __cdecl MockSetCompatDevPolicy(uint8_t allowDebugMode, uint8_t allowConsoleExec) {
	if (g_devMock == nullptr) return;
	g_devMock->compatPolicyAllowDebug = allowDebugMode;
	g_devMock->compatPolicyAllowExec  = allowConsoleExec;
	++g_devMock->compatPolicyCalls;
}

struct DevSessionMiniHost final : openloader::internal::HostServices {
	openloader::internal::AttachSnapshot                     snap;
	DevSessionMockState*                                     mock             = nullptr;
	bool                                                     exposeCompatExec = true;
	mutable std::mutex                                       logMutex;
	std::vector<std::pair<ol_log_level_t, std::string>>      logs;

	const openloader::internal::AttachSnapshot& attach() const noexcept override { return snap; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		if (name == nullptr || outValue == nullptr) return OL_SYM_BAD_ARGS;
		if (mock == nullptr) return OL_SYM_NOT_FOUND;
		const std::string_view sym(name);
		if (kind == OL_SYM_VAR) {
			if (sym == "game.var.client_session") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&mock->clientSession));
				return OL_SYM_OK;
			}
			if (sym == "game.var.debug_disabled") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&mock->debugDisabled));
				return OL_SYM_OK;
			}
			if (sym == "core.var.debug_disabled_by_mod") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&mock->debugDisabledByMod));
				return OL_SYM_OK;
			}
			return OL_SYM_NOT_FOUND;
		}
		if (kind == OL_SYM_FIELD) {
			if (sym == "game.field.client_session_active_game") {
				*outValue = static_cast<uint64_t>(offsetof(FakeClientSession, activeGame));
				return OL_SYM_OK;
			}
			return OL_SYM_NOT_FOUND;
		}
		if (kind == OL_SYM_FN) {
			if (sym == "compat.fn.set_dev_session_policy") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&MockSetCompatDevPolicy));
				return OL_SYM_OK;
			}
			if (exposeCompatExec && sym == "compat.fn.execute_console_command") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&MockCompatExecConsole));
				return OL_SYM_OK;
			}
			if (!exposeCompatExec && sym == "game.fn.console_execute") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&MockDirectExecConsole));
				return OL_SYM_OK;
			}
			if (!exposeCompatExec && sym == "game.fn.get_cheats_enabled") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&MockGetCheatsEnabled));
				return OL_SYM_OK;
			}
			if (!exposeCompatExec && sym == "game.fn.set_cheats_enabled") {
				*outValue = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&MockSetCheatsEnabled));
				return OL_SYM_OK;
			}
			return OL_SYM_NOT_FOUND;
		}
		return OL_SYM_NOT_FOUND;
	}
	void log(ol_log_level_t level, const char*, const char* message) noexcept override {
		if (message == nullptr) return;
		try {
			std::lock_guard lock(logMutex);
			logs.emplace_back(level, message);
		} catch (...) {
		}
	}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

	bool HasLog(ol_log_level_t level, std::string_view needle) const {
		std::lock_guard lock(logMutex);
		for (const auto& [lvl, text] : logs) {
			if (lvl == level && text.find(needle) != std::string::npos) return true;
		}
		return false;
	}
};

struct DevSessionRig {
	Game                  game;
	fs::path              pluginsDir;
	fs::path              hostToml;
	std::string           pluginsDirUtf8;
	std::string           hostTomlUtf8;
	DevSessionMockState   mock;
	MiniRegistry          registry;
	DevSessionMiniHost    hostServices;
	MiniHub               hub;
	MiniQueues            queues;
	MiniAdapter           adapter;
	std::unique_ptr<HostSession> session;
	D2RL::PluginContext   sdkContext {};
	std::optional<OwnerKey> sdkKey;

	DevSessionRig(const std::string& name, const std::string& tomlText, const ol_session_policy* attachPolicy,
	              bool exposeCompatExec = true)
		: game(name) {
		SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", nullptr);
		SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", nullptr);
		pluginsDir = game.root / L"plugins";
		fs::create_directories(pluginsDir);
		pluginsDirUtf8              = Utf8(pluginsDir);
		hostServices.snap.pluginDir = pluginsDirUtf8;
		if (!tomlText.empty()) {
			hostToml = game.root / L"OpenLoader.toml";
			std::ofstream out(hostToml, std::ios::binary | std::ios::trunc);
			out << tomlText;
			hostTomlUtf8                 = Utf8(hostToml);
			hostServices.snap.configPath = hostTomlUtf8;
		}
		if (attachPolicy != nullptr) {
			hostServices.snap.hasSessionPolicy = true;
			hostServices.snap.sessionPolicy    = *attachPolicy;
		}
		hostServices.mock             = &mock;
		hostServices.exposeCompatExec = exposeCompatExec;
		g_devMock                     = &mock;
		queues.uiThread               = GetCurrentThreadId();
		registry.publish(openloader::internal::ComponentId::LifecycleHub, 1, &hub);
		registry.publish(openloader::internal::ComponentId::ThreadQueues, 1, &queues);
		registry.publish(openloader::internal::ComponentId::CompatAdapter, 1,
		                 static_cast<openloader::internal::compat::CompatAdapter*>(&adapter));
	}

	~DevSessionRig() {
		Shutdown();
		if (g_devMock == &mock) g_devMock = nullptr;
	}

	fs::path CopyPlugin(const wchar_t* fixture, const std::wstring& fileName) const {
		const fs::path target = pluginsDir / fileName;
		openloader::test::CopyFile(fixture, target);
		return target;
	}

	void Start() {
		session = std::make_unique<HostSession>(registry, hostServices.snap, hostServices);
		CHECK(session->Link());
		sdkContext.contextSize = D2RL::PluginContextSize;
		sdkContext.abiVersion  = 4;
		sdkContext.pluginId    = "host.dev.session.probe";
		sdkKey                 = session->CoreRef().Owners().Register(&sdkContext);
		CHECK(sdkKey.has_value());
		CHECK(session->CoreRef().Owners().Publish(*sdkKey));
	}

	void Shutdown() {
		if (session != nullptr) {
			if (sdkKey.has_value()) {
				queues.cancelOwner(sdkKey->generation);
				(void)session->CoreRef().Owners().Drain(*sdkKey);
				(void)session->CoreRef().Owners().Finalize(*sdkKey);
				sdkKey.reset();
			}
			session->Unlink();
			session.reset();
		}
	}

	const ol_dev_session_api* QueryNativeDevSession() const {
		const void*     table = nullptr;
		const ol_result res   = session->CoreRef().OpenApi().Table().queryService(
		    ol_plugin {1}, OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &table);
		CHECK_EQ(res, OL_OK);
		CHECK(table != nullptr);
		return static_cast<const ol_dev_session_api*>(table);
	}

	const D2RL::LifecycleService* QueryLifecycleV1() const {
		const void* table = nullptr;
		CHECK(session->CoreRef().Services().Query(&sdkContext, ServiceId::Lifecycle, 1, &table)
		      == ServiceQueryResult::Success);
		CHECK(table != nullptr);
		return static_cast<const D2RL::LifecycleService*>(table);
	}

	const D2RL::LifecycleServiceV2* QueryLifecycleV2() const {
		const void* table = nullptr;
		CHECK(session->CoreRef().Services().Query(&sdkContext, ServiceId::Lifecycle, 2, &table)
		      == ServiceQueryResult::Success);
		CHECK(table != nullptr);
		return static_cast<const D2RL::LifecycleServiceV2*>(table);
	}
};

void CheckPolicyBoth(const ol_dev_session_api* native, const D2RL::LifecycleServiceV2* v2, uint32_t expectedMode,
                     uint8_t expectedAllow, uint8_t expectedManaged, uint32_t expectedFlags) {
	ol_session_policy np {};
	np.structSize = sizeof(np);
	CHECK_EQ(native->getSessionPolicy(ol_plugin {1}, &np), OL_OK);
	CHECK_EQ(np.structSize, OL_SESSION_POLICY_V1_SIZE);
	CHECK_EQ(np.sessionMode, expectedMode);
	CHECK_EQ(np.allowDevTools, expectedAllow);
	CHECK_EQ(np.serverManaged, expectedManaged);
	CHECK_EQ(np.reserved[0], uint8_t {0});
	CHECK_EQ(np.reserved[1], uint8_t {0});
	CHECK_EQ(np.policyFlags, expectedFlags);

	D2RL::Lifecycle::SessionPolicy cp {};
	cp.structSize = D2RL::Lifecycle::SessionPolicySize;
	CHECK(v2->getSessionPolicy(&cp));
	CHECK_EQ(cp.structSize, D2RL::Lifecycle::SessionPolicySize);
	CHECK_EQ(static_cast<uint32_t>(cp.sessionMode), expectedMode);
	CHECK_EQ(cp.allowDevTools, expectedAllow);
	CHECK_EQ(cp.serverManaged, expectedManaged);
	CHECK_EQ(cp.reserved[0], uint8_t {0});
	CHECK_EQ(cp.reserved[1], uint8_t {0});
	CHECK_EQ(cp.policyFlags, expectedFlags);
}

void CheckCompatDevPolicy(const DevSessionMockState& mock, uint8_t expectedDebug, uint8_t expectedExec) {
	CHECK(mock.compatPolicyCalls > 0u);
	CHECK_EQ(mock.compatPolicyAllowDebug, expectedDebug);
	CHECK_EQ(mock.compatPolicyAllowExec, expectedExec);
}

void HostSessionDevDefaultOn() {
	openloader::test::ClearRecords();
	{
		DevSessionRig rig("host_session_dev_default_on_compat", "", nullptr, true);
		rig.CopyPlugin(FIXTURE_DLL_open_dev_tool, L"open_dev_tool.dll");
		rig.Start();
		CHECK_EQ(rig.session->loadAll(), OL_OK);
		CHECK_EQ(rig.session->loadedCount(), size_t {1});
		CHECK_EQ(rig.session->Report().Count(LoadEventKind::Loaded), size_t {1});
		CHECK_EQ(rig.session->Report().Count(LoadEventKind::Skipped), size_t {0});
		CHECK(FindRecord("openload:open.dev.tool:") >= 0);
		CHECK(HasRecord("opendev:open.dev.tool:query=0:policy=0:0:1:0:" + std::to_string(OL_POLICY_ALLOW_ALL_DEV)
		                + ":ingame=0:0:debug=0:1:exec=0"));
		CHECK_EQ(rig.mock.compatCommands.size(), size_t {1});
		CHECK_EQ(rig.mock.compatCommands[0], std::string("fixture.probe"));
		rig.mock.compatCommands.clear();

		const ol_dev_session_api*       native = rig.QueryNativeDevSession();
		const D2RL::LifecycleService*   v1     = rig.QueryLifecycleV1();
		const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
		CHECK_EQ(v1->serviceSize, uint32_t {56});
		CHECK_EQ(v1->serviceVersion, uint32_t {1});
		CHECK_EQ(v2->serviceSize, uint32_t {88});
		CHECK_EQ(v2->serviceVersion, uint32_t {2});
		const void* v3Table = nullptr;
		CHECK(rig.session->CoreRef().Services().Query(&rig.sdkContext, ServiceId::Lifecycle, 3, &v3Table)
		      == ServiceQueryResult::UnsupportedVersion);
		CHECK(v3Table == nullptr);

		CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
		CheckCompatDevPolicy(rig.mock, 1u, 1u);

		uint8_t inGame = 9u;
		CHECK_EQ(native->isInGame(ol_plugin {1}, &inGame), OL_OK);
		CHECK_EQ(inGame, uint8_t {0});
		CHECK(!v2->isInGame());
		rig.mock.clientSession.activeGame = 0x12345678u;
		CHECK_EQ(native->isInGame(ol_plugin {1}, &inGame), OL_OK);
		CHECK_EQ(inGame, uint8_t {1});
		CHECK(v2->isInGame());

		uint8_t dbg = 9u;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {1});
		CHECK(v2->isDebugModeEnabled());
		rig.mock.debugDisabled = 1u;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {0});
		CHECK(!v2->isDebugModeEnabled());
		rig.mock.debugDisabled      = 0u;
		rig.mock.debugDisabledByMod = true;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {0});
		CHECK(!v2->isDebugModeEnabled());
		rig.mock.debugDisabledByMod = false;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {1});
		CHECK(v2->isDebugModeEnabled());

		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "fps"), OL_OK);
		CHECK(v2->executeConsoleCommand("players 8"));
		CHECK_EQ(rig.mock.compatCommands, (std::vector<std::string> {"fps", "players 8"}));

		ol_result workerNative = OL_OK;
		bool      workerV2     = true;
		std::thread([&] {
			workerNative = native->executeConsoleCommand(ol_plugin {1}, "from.worker");
			workerV2     = v2->executeConsoleCommand("from.worker.v2");
		}).join();
		CHECK_EQ(workerNative, OL_ERR_WRONG_THREAD);
		CHECK(!workerV2);
		CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});

		const std::string tooLong(OL_DEV_CONSOLE_COMMAND_MAX + 1, 'a');
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, nullptr), OL_ERR_INVALID_ARG);
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, ""), OL_ERR_INVALID_ARG);
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "   \t\r\n"), OL_ERR_INVALID_ARG);
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, tooLong.c_str()), OL_ERR_INVALID_ARG);
		CHECK(!v2->executeConsoleCommand(""));
		CHECK(!v2->executeConsoleCommand("   "));
		CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});
	}

	openloader::test::ClearRecords();
	{
		DevSessionRig rig("host_session_dev_default_on_direct", "", nullptr, false);
		rig.mock.cheatsEnabled = 0;
		rig.Start();
		CheckCompatDevPolicy(rig.mock, 1u, 1u);
		const ol_dev_session_api*       native = rig.QueryNativeDevSession();
		const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "direct.one"), OL_OK);
		CHECK(v2->executeConsoleCommand("direct.two"));
		CHECK_EQ(rig.mock.directCommands, (std::vector<std::string> {"direct.one", "direct.two"}));
		CHECK_EQ(rig.mock.cheatsDuringDirect, (std::vector<int32_t> {1, 1}));
		CHECK_EQ(rig.mock.cheatsEnabled, 0);
	}
}

void HostSessionDevServerOff() {
	openloader::test::ClearRecords();
	ol_session_policy serverOff {};
	serverOff.structSize    = OL_SESSION_POLICY_V1_SIZE;
	serverOff.sessionMode   = OL_SESSION_MODE_SERVER_MANAGED;
	serverOff.allowDevTools = 0u;
	serverOff.serverManaged = 1u;
	serverOff.policyFlags   = 0u;

	DevSessionRig  rig("host_session_dev_server_off", "[core]\nallow_dev_tools = true\ntest_harness = true\n", &serverOff);
	const fs::path devToolPath = rig.CopyPlugin(FIXTURE_DLL_open_dev_tool, L"a_open_dev_tool.dll");
	rig.CopyPlugin(FIXTURE_DLL_open_dev_probe, L"b_open_dev_probe.dll");
	rig.mock.debugDisabled      = 0u;
	rig.mock.debugDisabledByMod = false;
	rig.Start();

	CHECK_EQ(rig.session->loadAll(), OL_OK);
	CHECK_EQ(rig.session->loadedCount(), size_t {1});
	CHECK_EQ(rig.session->Report().Count(LoadEventKind::Loaded), size_t {1});
	CHECK_EQ(rig.session->Report().Count(LoadEventKind::Skipped), size_t {1});
	CHECK(FindRecord("openload:open.dev.tool:") < 0);
	CHECK(FindRecord("opendev:open.dev.tool:") < 0);
	CHECK(!IsMapped(devToolPath));
	const LoadEvent& skipped = Expect(rig.session->Report(), LoadEventKind::Skipped, L"a_open_dev_tool.dll",
	                                  "Dev-tool plugin skipped before load by session policy");
	CHECK(skipped.detail.find("OL_PLUGIN_FLAG_DEV_TOOL") != std::string::npos);
	CHECK(rig.hostServices.HasLog(OL_LOG_INFO, "Dev-tool plugin skipped before load by session policy"));
	CHECK(rig.hostServices.HasLog(OL_LOG_INFO, "OL_PLUGIN_FLAG_DEV_TOOL"));

	CHECK(HasRecord("opendev:open.dev.probe:query=0:policy=0:2:0:1:0:ingame=0:0:debug=0:0:exec="
	                + std::to_string(OL_ERR_DENIED)));
	CHECK(rig.mock.compatCommands.empty());

	const ol_dev_session_api*       native = rig.QueryNativeDevSession();
	const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 0u, 1u, 0u);
	CheckCompatDevPolicy(rig.mock, 0u, 0u);

	uint8_t dbg = 9u;
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {0});
	CHECK(!v2->isDebugModeEnabled());

	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "fps"), OL_ERR_DENIED);
	CHECK(!v2->executeConsoleCommand("fps"));
	CHECK(rig.mock.compatCommands.empty());

	rig.mock.clientSession.activeGame = 0x5555u;
	uint8_t inGame = 0u;
	CHECK_EQ(native->isInGame(ol_plugin {1}, &inGame), OL_OK);
	CHECK_EQ(inGame, uint8_t {1});
	CHECK(v2->isInGame());
}

void HostSessionDevServerOn() {
	ol_session_policy serverOn {};
	serverOn.structSize    = OL_SESSION_POLICY_V1_SIZE;
	serverOn.sessionMode   = OL_SESSION_MODE_SERVER_MANAGED;
	serverOn.allowDevTools = 1u;
	serverOn.serverManaged = 1u;
	serverOn.policyFlags   = OL_POLICY_ALLOW_ALL_DEV;

	openloader::test::ClearRecords();
	{
		DevSessionRig rig("host_session_dev_server_on_allowed", "[core]\nallow_dev_tools = true\ntest_harness = true\n",
		                  &serverOn);
		rig.CopyPlugin(FIXTURE_DLL_open_dev_tool, L"open_dev_tool.dll");
		rig.Start();
		CHECK_EQ(rig.session->loadAll(), OL_OK);
		CHECK_EQ(rig.session->loadedCount(), size_t {1});
		CHECK_EQ(rig.session->Report().Count(LoadEventKind::Skipped), size_t {0});
		CHECK(FindRecord("openload:open.dev.tool:") >= 0);

		const ol_dev_session_api*       native = rig.QueryNativeDevSession();
		const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
		CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 1u, 1u, OL_POLICY_ALLOW_ALL_DEV);
		CheckCompatDevPolicy(rig.mock, 1u, 1u);

		uint8_t dbg = 0u;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {1});
		CHECK(v2->isDebugModeEnabled());
		rig.mock.compatCommands.clear();
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "server.ok"), OL_OK);
		CHECK(v2->executeConsoleCommand("server.ok.v2"));
		CHECK_EQ(rig.mock.compatCommands, (std::vector<std::string> {"server.ok", "server.ok.v2"}));
	}

	openloader::test::ClearRecords();
	{
		DevSessionRig  rig("host_session_dev_server_on_local_off", "[core]\ntest_harness = false\n", &serverOn);
		const fs::path devToolPath = rig.CopyPlugin(FIXTURE_DLL_open_dev_tool, L"open_dev_tool.dll");
		rig.Start();
		CHECK_EQ(rig.session->loadAll(), OL_OK);
		CHECK_EQ(rig.session->loadedCount(), size_t {0});
		CHECK_EQ(rig.session->Report().Count(LoadEventKind::Skipped), size_t {1});
		CHECK(FindRecord("openload:open.dev.tool:") < 0);
		CHECK(!IsMapped(devToolPath));
		CHECK(rig.hostServices.HasLog(OL_LOG_INFO, "Dev-tool plugin skipped before load by session policy"));

		const ol_dev_session_api*       native = rig.QueryNativeDevSession();
		const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
		CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 0u, 1u, 0u);
		CheckCompatDevPolicy(rig.mock, 0u, 0u);

		uint8_t dbg = 9u;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {0});
		CHECK(!v2->isDebugModeEnabled());
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "blocked"), OL_ERR_DENIED);
		CHECK(!v2->executeConsoleCommand("blocked"));
		CHECK(rig.mock.compatCommands.empty());
	}
}

void HostSessionDevLocalTighten() {
	for (const auto& [suffix, toml] :
	     {std::pair {"harness", "[core]\ntest_harness = false\n"},
	      std::pair {"allow_dev", "[core]\nallow_dev_tools = false\n"}}) {
		openloader::test::ClearRecords();
		DevSessionRig  rig(std::string("host_session_dev_local_tighten_") + suffix, toml, nullptr);
		const fs::path devToolPath = rig.CopyPlugin(FIXTURE_DLL_open_dev_tool, L"open_dev_tool.dll");
		rig.Start();
		CHECK_EQ(rig.session->loadAll(), OL_OK);
		CHECK_EQ(rig.session->loadedCount(), size_t {0});
		CHECK_EQ(rig.session->Report().Count(LoadEventKind::Skipped), size_t {1});
		CHECK(FindRecord("openload:open.dev.tool:") < 0);
		CHECK(!IsMapped(devToolPath));
		Expect(rig.session->Report(), LoadEventKind::Skipped, L"open_dev_tool.dll",
		       "Dev-tool plugin skipped before load by session policy");
		CHECK(rig.hostServices.HasLog(OL_LOG_INFO, "Dev-tool plugin skipped before load by session policy"));

		const ol_dev_session_api*       native = rig.QueryNativeDevSession();
		const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();
		CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 0u, 0u, 0u);
		CheckCompatDevPolicy(rig.mock, 0u, 0u);

		uint8_t dbg = 9u;
		CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
		CHECK_EQ(dbg, uint8_t {0});
		CHECK(!v2->isDebugModeEnabled());
		CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "fps"), OL_ERR_DENIED);
		CHECK(!v2->executeConsoleCommand("fps"));
		CHECK(rig.mock.compatCommands.empty());
	}
}

void HostSessionDevRuntimeOverride() {
	openloader::test::ClearRecords();
	DevSessionRig rig("host_session_dev_runtime_override", "", nullptr);
	rig.Start();

	const ol_dev_session_api*       native = rig.QueryNativeDevSession();
	const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();

	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	uint8_t dbg = 0u;
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "sp.before"), OL_OK);
	CHECK(v2->executeConsoleCommand("sp.before.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});

	rig.session->CoreRef().SetServerPolicyOverride(ServerPolicyOverride {.joined = true, .serverAllowsDevTools = false});
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 0u, 1u, 0u);
	CheckCompatDevPolicy(rig.mock, 0u, 0u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {0});
	CHECK(!v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "blocked.native"), OL_ERR_DENIED);
	CHECK(!v2->executeConsoleCommand("blocked.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});

	rig.session->CoreRef().SetServerPolicyOverride(ServerPolicyOverride {.joined = true, .serverAllowsDevTools = true});
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 1u, 1u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "server.allow"), OL_OK);
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {3});

	rig.session->CoreRef().SetServerPolicyOverride(ServerPolicyOverride {.joined = false, .serverAllowsDevTools = false});
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "sp.after"), OL_OK);
	CHECK(v2->executeConsoleCommand("sp.after.v2"));
	CHECK_EQ(rig.mock.compatCommands,
	         (std::vector<std::string> {"sp.before", "sp.before.v2", "server.allow", "sp.after", "sp.after.v2"}));
}

void HostSessionDevJoinSessionE2e() {
	openloader::test::ClearRecords();

	DevSessionRig rig("host_session_dev_join_session_e2e", "", nullptr, true);
	rig.Start();

	const ol_dev_session_api*       native = rig.QueryNativeDevSession();
	const D2RL::LifecycleServiceV2* v2     = rig.QueryLifecycleV2();

	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	uint8_t dbg = 0u;
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "sp.initial"), OL_OK);
	CHECK(v2->executeConsoleCommand("sp.initial.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});

	openloader::olnet::JoinSession      joinSession;
	openloader::test::D2rgsJoinLoopback loopback(joinSession);

	rig.session->CoreRef().BindJoinSession(joinSession);
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);

	loopback.Join(false);
	CHECK(loopback.ServerIsJoined());
	CHECK_EQ(joinSession.state(), OL_JOIN_IN_GAME);
	CHECK(!joinSession.serverAllowsDevTools());
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 0u, 1u, 0u);
	CheckCompatDevPolicy(rig.mock, 0u, 0u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {0});
	CHECK(!v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "prod.denied"), OL_ERR_DENIED);
	CHECK(!v2->executeConsoleCommand("prod.denied.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {2});

	joinSession.leave();
	CHECK_EQ(joinSession.state(), OL_JOIN_CLOSED);
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "sp.reverted"), OL_OK);
	CHECK(v2->executeConsoleCommand("sp.reverted.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {4});

	loopback.Join(true);
	CHECK(loopback.ServerIsJoined());
	CHECK_EQ(joinSession.state(), OL_JOIN_IN_GAME);
	CHECK(joinSession.serverAllowsDevTools());
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SERVER_MANAGED, 1u, 1u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	CHECK_EQ(native->isDebugModeEnabled(ol_plugin {1}, &dbg), OL_OK);
	CHECK_EQ(dbg, uint8_t {1});
	CHECK(v2->isDebugModeEnabled());
	CHECK_EQ(native->executeConsoleCommand(ol_plugin {1}, "dev.allowed"), OL_OK);
	CHECK(v2->executeConsoleCommand("dev.allowed.v2"));
	CHECK_EQ(rig.mock.compatCommands.size(), size_t {6});

	rig.session->CoreRef().UnbindJoinSession(joinSession);
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);

	joinSession.leave();
	loopback.Join(false);
	CHECK_EQ(joinSession.state(), OL_JOIN_IN_GAME);
	CheckPolicyBoth(native, v2, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, OL_POLICY_ALLOW_ALL_DEV);
	CheckCompatDevPolicy(rig.mock, 1u, 1u);
	joinSession.leave();
}

void ScopedRequiresDefaultOrder() {
	Game game("scoped_requires_default_order");
	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"a_first.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"b_second.dll");
	game.Put(FIXTURE_DLL_order_c, LoadScope::Global, L"c_third.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Global, L"d_fourth.dll");
	game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"e_shared.dll");
	const auto globalShared = game.Put(FIXTURE_DLL_shared, LoadScope::Global, L"e_shared.dll");
	game.settings.dependencies = {
	    {"order.a", {"good.plugin"}},
	    {"order.c", {"order.b"}},
	    {"order.b", {"shared.plugin"}},
	};
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {5});
	CHECK_EQ(report.Count(LoadEventKind::Discarded), size_t {1});
	CHECK((LoadSequence() == std::vector<std::string> {"shared.plugin", "order.b", "order.c", "good.plugin", "order.a"}));
	const auto& discarded = Expect(report, LoadEventKind::Discarded, L"e_shared.dll", "mod version selected by active mod",
	                               "The active mod provides plugin 'shared.plugin'");
	CHECK(discarded.scope == LoadScope::Global);
	CHECK(!IsMapped(globalShared));
	const auto shared = FindLoaded(host.core->LoadedPlugins(), "shared.plugin");
	CHECK(shared.has_value() && shared->scope == LoadScope::Mod);
}

void ScopedOpenApiRequires() {
	{
		Game game("scoped_open_api_requires_a");
		game.Put(FIXTURE_DLL_open_needs_good, LoadScope::Mod, L"a_needs.dll");
		game.Put(FIXTURE_DLL_open_good, LoadScope::Global, L"z_good.dll");
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
		const int good  = FindRecord("openload:open.good:");
		const int needs = FindRecord("openload:open.needs:");
		CHECK(good >= 0 && needs > good);
		CHECK(HasRecord("openall:open.good:2:0"));
		CHECK(HasRecord("openall:open.needs:2:0"));
		host.core->UnloadLoadedPlugins();
		const int needsUnload = FindRecord("openunload:open.needs");
		const int goodUnload  = FindRecord("openunload:open.good");
		CHECK(needsUnload >= 0 && goodUnload > needsUnload);
	}
	openloader::test::ClearRecords();
	{
		Game game("scoped_open_api_requires_b");
		game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"a_good.dll");
		const auto shadowed = game.Put(FIXTURE_DLL_open_good, LoadScope::Global, L"b_good_shadowed.dll");
		game.Put(FIXTURE_DLL_open_needs_good, LoadScope::Global, L"a_needs.dll");
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
		const auto& discarded = Expect(report, LoadEventKind::Discarded, L"b_good_shadowed.dll", "mod version selected by active mod",
		                               "The active mod provides plugin 'open.good'");
		CHECK(discarded.scope == LoadScope::Global);
		CHECK(!IsMapped(shadowed));
		const int good  = FindRecord("openload:open.good:");
		const int needs = FindRecord("openload:open.needs:");
		CHECK(good >= 0 && needs > good);
		CHECK(HasRecord("openall:open.good:2:1"));
		CHECK(HasRecord("openall:open.needs:2:1"));
		const auto loaded      = host.core->LoadedPlugins();
		const auto loadedGood  = FindLoaded(loaded, "open.good");
		const auto loadedNeeds = FindLoaded(loaded, "open.needs");
		CHECK(loadedGood.has_value() && loadedGood->scope == LoadScope::Mod);
		CHECK(loadedNeeds.has_value() && loadedNeeds->scope == LoadScope::Global);
	}
}

void ScopedRequiresExplicitLoadOrder() {
	{
		Game game("scoped_requires_explicit_load_order_a");
		game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
		game.Put(FIXTURE_DLL_order_b, LoadScope::Global, L"order_b.dll");
		game.Put(FIXTURE_DLL_order_c, LoadScope::Global, L"order_c.dll");
		game.settings.loadOrder    = {"order.a", "order.b", "order.c", "missing.entry"};
		game.settings.dependencies = {{"order.a", {"order.c"}}};
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {3});
		CHECK((LoadSequence() == std::vector<std::string> {"order.b", "order.c", "order.a"}));
		const LoadEvent* unmatched = report.FindById(LoadEventKind::OrderEntryUnmatched, "missing.entry");
		CHECK(unmatched != nullptr);
		CHECK_EQ(unmatched->detail, std::string("Plugin load order entry 'missing.entry' does not match an enabled plugin"));
	}
	openloader::test::ClearRecords();
	{
		Game game("scoped_requires_explicit_load_order_b");
		game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
		game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good.dll");
		game.Put(FIXTURE_DLL_order_c, LoadScope::Global, L"order_c.dll");
		game.settings.loadOrder    = {"order.a", "*", "order.c"};
		game.settings.dependencies = {{"order.a", {"order.c"}}};
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {3});
		CHECK((LoadSequence() == std::vector<std::string> {"good.plugin", "order.c", "order.a"}));
	}
}

void ScopedRequiresFailuresAndCounts() {
	{
		Game game("scoped_requires_failures_and_counts_a");
		game.Put(FIXTURE_DLL_open_good, LoadScope::Global, L"open_good.dll");
		game.Put(FIXTURE_DLL_shared, LoadScope::Mod, L"shared.dll");
		const auto globalShared = game.Put(FIXTURE_DLL_shared, LoadScope::Global, L"shared.dll");
		const auto orphan       = game.Put(FIXTURE_DLL_open_needs_missing, LoadScope::Mod, L"orphan.dll");
		const auto orderA       = game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
		const auto orderB       = game.Put(FIXTURE_DLL_order_b, LoadScope::Global, L"order_b.dll");
		const auto orderC       = game.Put(FIXTURE_DLL_order_c, LoadScope::Mod, L"order_c.dll");
		const auto refuse       = game.Put(FIXTURE_DLL_open_refuse, LoadScope::Global, L"refuse.dll");
		const auto goodBlocked  = game.Put(FIXTURE_DLL_good, LoadScope::Mod, L"good_blocked.dll");
		game.settings.dependencies = {
		    {"order.a", {"order.b"}},
		    {"order.b", {"order.a"}},
		    {"order.c", {"order.a"}},
		    {"good.plugin", {"open.refuse"}},
		};
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
		CHECK(HasRecord("openall:open.good:2:7"));
		for (const auto& path : {globalShared, orphan, orderA, orderB, orderC, refuse, goodBlocked}) {
			CHECK(!IsMapped(path));
		}

		const LoadEvent* orphanIssue = report.FindById(LoadEventKind::DependencyIssue, "open.orphan");
		CHECK(orphanIssue != nullptr);
		CHECK(orphanIssue->title.rfind("OL-ORDER-MISSING", 0) == 0);
		CHECK(orphanIssue->path.empty());

		const LoadEvent* cycleIssue = report.FindById(LoadEventKind::DependencyIssue, "order.a");
		CHECK(cycleIssue != nullptr);
		CHECK(cycleIssue->title.rfind("OL-ORDER-CYCLE", 0) == 0);
		CHECK(cycleIssue->path.empty());

		const LoadEvent* cascadedIssue = report.FindById(LoadEventKind::DependencyIssue, "order.c");
		CHECK(cascadedIssue != nullptr);
		CHECK(cascadedIssue->title.rfind("OL-ORDER-BLOCKED", 0) == 0);
		CHECK(cascadedIssue->path.empty());

		const LoadEvent* runtimeIssue = report.FindById(LoadEventKind::DependencyIssue, "good.plugin");
		CHECK(runtimeIssue != nullptr);
		CHECK_EQ(runtimeIssue->title, std::string("OL-ORDER-BLOCKED good.plugin requires open.refuse"));
		CHECK(!runtimeIssue->path.empty());
		CHECK(runtimeIssue->scope == LoadScope::Mod);

		const auto& discarded = Expect(report, LoadEventKind::Discarded, L"shared.dll", "mod version selected by active mod",
		                               "The active mod provides plugin 'shared.plugin'");
		CHECK(discarded.scope == LoadScope::Global);

		const auto& refused = Expect(report, LoadEventKind::Failed, L"refuse.dll", "Plugin could not be loaded");
		CHECK_EQ(refused.id, std::string("open.refuse"));
	}
	openloader::test::ClearRecords();
	{
		Game game("scoped_requires_failures_and_counts_b");
		game.Put(FIXTURE_DLL_open_good, LoadScope::Mod, L"open_good.dll");
		const auto orderA     = game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"order_a.dll");
		const auto globalGood = game.Put(FIXTURE_DLL_good, LoadScope::Global, L"good.dll");
		game.settings.allowGlobalExtensions = false;
		game.settings.dependencies          = {{"order.a", {"good.plugin"}}};
		Host host;
		const LoadReport report = host.core->LoadStartupPlugins(game.settings);
		CHECK_EQ(report.Count(LoadEventKind::ScopeDisabled), size_t {1});
		const LoadEvent* disabled = nullptr;
		for (const auto& event : report.events) {
			if (event.kind == LoadEventKind::ScopeDisabled) disabled = &event;
		}
		CHECK(disabled != nullptr && disabled->scope == LoadScope::Global);
		CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
		CHECK(FindLoaded(host.core->LoadedPlugins(), "open.good").has_value());
		const LoadEvent* missing = report.FindById(LoadEventKind::DependencyIssue, "order.a");
		CHECK(missing != nullptr);
		CHECK(missing->title.rfind("OL-ORDER-MISSING", 0) == 0);
		CHECK(!IsMapped(orderA));
		CHECK(!IsMapped(globalGood));
		CHECK(HasRecord("openall:open.good:1:1"));
	}
}

void ScopedRequiresConfigEndToEnd() {
	Game game("scoped_requires_config_end_to_end");
	const fs::path hostToml = game.root / L"OpenLoader.toml";
	{
		std::ofstream out(hostToml, std::ios::binary | std::ios::trunc);
		out << "[plugins.requires]\n\"order.a\" = [\"good.plugin\"]\n\"good.plugin\" = [\"order.b\"]\n";
	}
	const fs::path modToml = ResolveScope(game.settings, LoadScope::Mod).configDirectory / L"d2rloader.toml";
	fs::create_directories(modToml.parent_path());
	{
		std::ofstream out(modToml, std::ios::binary | std::ios::trunc);
		out << "[d2rloader.plugins]\nload_order = [\"order.a\", \"*\"]\n";
	}
	const HostSettings hostSettings = LoadHostSettings(hostToml, game.root);
	CHECK(hostSettings.fromFile);
	CHECK(hostSettings.warnings.empty());
	CHECK_EQ(hostSettings.dependencies.size(), size_t {2});

	LaunchScope launch;
	launch.gameDirectory = game.root;
	launch.activeMod     = game.settings.activeMod;
	const StartupSettings startup = ReadStartupSettings(launch, hostSettings, game.settings.exeBase);
	CHECK(startup.warnings.empty());
	CHECK(startup.loader.dependencies == hostSettings.dependencies);
	CHECK((startup.loader.loadOrder == std::vector<std::string> {"order.a", "*"}));

	game.Put(FIXTURE_DLL_order_a, LoadScope::Mod, L"a.dll");
	game.Put(FIXTURE_DLL_order_b, LoadScope::Mod, L"b.dll");
	game.Put(FIXTURE_DLL_good, LoadScope::Global, L"c.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(startup.loader);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {3});
	CHECK((LoadSequence() == std::vector<std::string> {"order.b", "good.plugin", "order.a"}));
}

// Terminates immediately on timeout because std::exit acquires LdrpLoaderLock and would hang on a loader deadlock.
class ScenarioWatchdog final {
public:
	explicit ScenarioWatchdog(DWORD timeoutMs, const char* name) : name_(name), done_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
		CHECK(done_ != nullptr);
		worker_ = std::thread([this, timeoutMs] {
			if (WaitForSingleObject(done_, timeoutMs) == WAIT_TIMEOUT) {
				std::fprintf(stderr, "scenario %s timed out after %lu ms\n", name_, timeoutMs);
				std::fflush(stderr);
				TerminateProcess(GetCurrentProcess(), 1);
			}
		});
	}
	~ScenarioWatchdog() {
		SetEvent(done_);
		if (worker_.joinable()) {
			worker_.join();
		}
		CloseHandle(done_);
	}
	ScenarioWatchdog(const ScenarioWatchdog&)            = delete;
	ScenarioWatchdog& operator=(const ScenarioWatchdog&) = delete;

private:
	const char* name_;
	HANDLE      done_;
	std::thread worker_;
};

bool IsRunningUnderWine() {
	const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	return ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

void Win32UiWarmup() {
	ScenarioWatchdog watchdog(15000, "win32_ui_warmup");
	const bool       isWine = IsRunningUnderWine();
	if (isWine) {
		CHECK(GetModuleHandleW(L"uxtheme.dll") == nullptr);
	}

	Game game("win32_ui_warmup");
	game.Put(FIXTURE_DLL_win32_ui_warmup_worker, LoadScope::Mod, L"a_worker.dll");
	game.Put(FIXTURE_DLL_win32_ui_warmup_loader, LoadScope::Mod, L"b_loader.dll");
	const fs::path helperDir = ResolveScope(game.settings, LoadScope::Mod).pluginDirectory / L"helper";
	fs::create_directories(helperDir);
	openloader::test::CopyFile(FIXTURE_DLL_win32_ui_warmup_helper, helperDir / L"win32_ui_warmup_helper.dll");
	game.settings.loadOrder = {"test.win32.warmup.worker", "test.win32.warmup.loader"};

	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {2});
	CHECK_EQ(report.Count(LoadEventKind::Failed), size_t {0});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), size_t {0});
	if (isWine) {
		CHECK(HasRecord("ui_warmup:uxtheme:1:1"));
	} else {
		CHECK(FindRecord("ui_warmup:uxtheme:0:") >= 0);
	}
	CHECK(HasRecord("ui_warmup:loader:done:8:8"));

	host.core->UnloadLoadedPlugins();
	CHECK(HasRecord("ui_warmup:loader:unload"));
	const int joinIdx = FindRecord("ui_warmup:worker:join:");
	CHECK(joinIdx >= 0);
	const std::string          joinLine    = Records()[static_cast<size_t>(joinIdx)];
	constexpr std::string_view kJoinPrefix = "ui_warmup:worker:join:1:cycles:";
	constexpr std::string_view kJoinSuffix = ":failed:0";
	CHECK(joinLine.rfind(kJoinPrefix, 0) == 0);
	CHECK(joinLine.size() > kJoinPrefix.size() + kJoinSuffix.size());
	CHECK(joinLine.compare(joinLine.size() - kJoinSuffix.size(), kJoinSuffix.size(), kJoinSuffix) == 0);
	const int cycles = std::stoi(joinLine.substr(kJoinPrefix.size(), joinLine.size() - kJoinPrefix.size() - kJoinSuffix.size()));
	CHECK(cycles >= 1);
}

void Win32UiWarmupOpen() {
	ScenarioWatchdog watchdog(15000, "win32_ui_warmup_open");
	const bool       isWine = IsRunningUnderWine();
	if (isWine) {
		CHECK(GetModuleHandleW(L"uxtheme.dll") == nullptr);
	}

	Game           game("win32_ui_warmup_open");
	const fs::path plugins = game.root / L"plugins";
	fs::create_directories(plugins);
	openloader::test::CopyFile(FIXTURE_DLL_win32_ui_warmup_open, plugins / L"a_open.dll");

	Host                 host;
	DirectoryLoadRequest request;
	request.pluginDirectory = plugins;
	request.configDirectory = game.root / L"config";
	request.logDirectory    = game.root / L"logs";
	request.rootDirectory   = game.root;
	const LoadReport report = host.core->LoadPluginDirectory(request);
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {1});
	CHECK_EQ(report.Count(LoadEventKind::Failed), size_t {0});
	if (isWine) {
		CHECK(HasRecord("ui_warmup:open:uxtheme:1:1"));
	} else {
		CHECK(FindRecord("ui_warmup:open:uxtheme:0:") >= 0);
	}

	host.core->UnloadLoadedPlugins();
	CHECK(HasRecord("ui_warmup:open:unload"));
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 2) {
		std::fprintf(stderr, "usage: ol_core_plugin_tests <scenario>\n");
		return 2;
	}
	const std::map<std::string, std::function<void()>> scenarios {
		{"discovery", Discovery},
		{"good_abi", GoodAbi},
		{"bad_abi", BadAbi},
		{"missing_export", MissingExport},
		{"invalid_info", InvalidInfo},
		{"duplicate_same_scope", DuplicateSameScope},
		{"mod_beats_global", ModBeatsGlobal},
		{"mod_beats_global_ordered", ModBeatsGlobalOrdered},
		{"load_order_star", LoadOrderStar},
		{"startup_mod_settings", StartupModSettings},
		{"load_order_no_star", LoadOrderNoStar},
		{"load_order_unmatched", LoadOrderUnmatched},
		{"scope_disabled", ScopeDisabled},
		{"failed_load_decline", FailedLoadDecline},
		{"failed_load_fault", FailedLoadFault},
		{"publish_failure", PublishFailure},
		{"fault_before_publish", FaultBeforePublish},
		{"fault_after_fault_check_abi", FaultAfterFaultCheckAbi},
		{"fault_after_fault_check_open", FaultAfterFaultCheckOpen},
		{"unload_order", UnloadOrder},
		{"unload_dependencies", UnloadDependencies},
		{"service_queries", ServiceQueries},
		{"config_and_console", ConfigAndConsole},
		{"console_fault", ConsoleFault},
		{"report_policy_fault", ReportPolicyFault},
		{"report_policy_fault_gameplay", ReportPolicyFaultGameplay},
		{"open_api_load", OpenApiLoad},
		{"open_api_bad_query", OpenApiBadQuery},
		{"open_api_load_failures", OpenApiLoadFailures},
		{"open_api_directory", OpenApiDirectory},
		{"open_api_event_fault", OpenApiEventFault},
		{"open_api_unload_race", OpenApiUnloadRace},
		{"open_api_attach_phase", OpenApiAttachPhase},
		{"open_api_hooks_withdrawn", OpenApiHooksWithdrawn},
		{"open_api_lease_order", OpenApiLeaseOrder},
		{"open_api_lease_cycle", OpenApiLeaseCycle},
		{"open_api_retained_state", OpenApiRetainedState},
		{"open_api_retained_reload", OpenApiRetainedReload},
		{"open_api_refused_provider", OpenApiRefusedProvider},
		{"open_api_ui_unsupported", OpenApiUiUnsupported},
		{"open_api_event_fault_stops_plugin", OpenApiEventFaultStopsPlugin},
		{"open_api_event_fault_nested", OpenApiEventFaultNested},
		{"open_api_event_fault_during_load", OpenApiEventFaultDuringLoad},
		{"open_api_event_fault_gameplay", OpenApiEventFaultGameplay},
		{"open_api_event_fault_stops_ui_callbacks", OpenApiEventFaultStopsUiCallbacks},
		{"open_api_real_plugins", OpenApiRealPlugins},
		{"unreadable_dll_fails", UnreadableDllFails},
		{"open_api_game_frame_fault", OpenApiGameFrameFault},
		{"open_api_overlay_fault", OpenApiOverlayFault},
		{"open_api_config", OpenApiConfig},
		{"open_api_unload_fault", OpenApiUnloadFault},
		{"open_api_capabilities", OpenApiCapabilities},
		{"host_session_open_lifecycle", HostSessionOpenLifecycle},
		{"host_session_render_aspect", HostSessionRenderAspect},
		{"host_session_render_stock", HostSessionRenderStock},
		{"host_session_render_no_backend", HostSessionRenderNoBackend},
		{"host_session_context_scopes", HostSessionContextScopes},
		{"host_session_context_scopes_v1", HostSessionContextScopesV1},
		{"host_session_context_directory", HostSessionContextDirectory},
		{"host_session_context_directory_v1", HostSessionContextDirectoryV1},
		{"host_session_gameplay_poll", HostSessionGameplayPoll},
		{"host_session_dev_default_on", HostSessionDevDefaultOn},
		{"host_session_dev_server_off", HostSessionDevServerOff},
		{"host_session_dev_server_on", HostSessionDevServerOn},
		{"host_session_dev_local_tighten", HostSessionDevLocalTighten},
		{"host_session_dev_runtime_override", HostSessionDevRuntimeOverride},
		{"host_session_dev_join_session_e2e", HostSessionDevJoinSessionE2e},
		{"scoped_requires_default_order", ScopedRequiresDefaultOrder},
		{"scoped_open_api_requires", ScopedOpenApiRequires},
		{"scoped_requires_explicit_load_order", ScopedRequiresExplicitLoadOrder},
		{"scoped_requires_failures_and_counts", ScopedRequiresFailuresAndCounts},
		{"scoped_requires_config_end_to_end", ScopedRequiresConfigEndToEnd},
		{"win32_ui_warmup", Win32UiWarmup},
		{"win32_ui_warmup_open", Win32UiWarmupOpen},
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
