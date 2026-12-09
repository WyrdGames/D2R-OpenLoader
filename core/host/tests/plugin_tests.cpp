// Loads the fixture plugin DLLs through openloader::core. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/core.h>

#include <D2RLPlugin/diagnostics.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>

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

// Patch targets for the patcher fixtures. The scenarios pass this executable
// as exeBase, so the fixtures address these by RVA through the plugin API.
#pragma section(".olhk", read, execute)
#pragma section(".olpd", read)
extern "C" {
__declspec(dllexport) extern const unsigned char D2RLTestHookTarget[16];
__declspec(dllexport) extern const unsigned char D2RLTestPatchTarget[32];
}
// mov eax, 1; ret
__declspec(allocate(".olhk")) const unsigned char D2RLTestHookTarget[16] = {
	0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
};
// 0..3 direct patchBytes 10 20 30 40 -> A1 A2 A3 A4
// 8..11 committed Mutation 50 60 70 80 -> B1 B2 B3 B4
// 16..23 failed Mutation commit 90 91 92 93 94 95 96 97 (unchanged)
// 24..27 startup JSON patch D0 D1 D2 D3 -> E0 E1 E2 E3
__declspec(allocate(".olpd")) const unsigned char D2RLTestPatchTarget[32] = {
	0x10, 0x20, 0x30, 0x40, 0x00, 0x00, 0x00, 0x00, 0x50, 0x60, 0x70, 0x80, 0x00, 0x00, 0x00, 0x00, /* second half */
	0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0xD0, 0xD1, 0xD2, 0xD3, 0x00, 0x00, 0x00, 0x00,
};

namespace {

using ByteList = std::vector<unsigned>;

// Reads target bytes through a volatile view; the compiler sees them as const.
ByteList Live(const unsigned char* target, size_t offset, size_t size) {
	const volatile unsigned char* bytes = target + offset;
	ByteList                      out;
	for (size_t i = 0; i < size; ++i) {
		out.push_back(bytes[i]);
	}
	return out;
}

int CallHookTarget() {
	using Fn = int(__cdecl*)();
	return reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(D2RLTestHookTarget))();
}

uint64_t TargetRva(const unsigned char* target) {
	return reinterpret_cast<uintptr_t>(target) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

std::string Hex(uint64_t value) {
	char text[32] {};
	std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
	return text;
}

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
	void RemoveOwnerInlineHooks(const OwnerKey& key) noexcept override { Record("removehooks:" + IdOf(key)); }
};

struct EdgeSource final : DependencySource {
	std::vector<std::pair<OwnerKey, OwnerKey>> edges;
	std::vector<std::pair<OwnerKey, OwnerKey>> ServiceHandleEdges() override { return edges; }
};

// Recorder: patch slots go to PatchRecorder and Mutation to MutationStub.
// Engine: the core's built-in ol_patching engine serves both.
enum class Backend { Recorder, Engine };

struct Host {
	InMemoryConsoleBackend console;
	PhaseRecorder          phases;
	PatchRecorder          patching;
	EdgeSource             dependencies;
	MutationStub           mutation;
	bool                   inGameplay = false;
	bool                   fatal      = false;
	std::unique_ptr<Core>  core;

	explicit Host(Backend backend = Backend::Recorder, openloader::patching::EngineOptions engine = {}, uintptr_t gameImage = 0) {
		CoreOptions options;
		options.gameImageBase  = gameImage;
		options.console        = &console;
		options.patching       = backend == Backend::Recorder ? &patching : nullptr;
		options.patchingEngine = engine;
		options.dependencies   = &dependencies;
		options.isInGameplay   = [this] { return inGameplay; };
		options.fatalFault     = [this] { fatal = true; };
		core                   = std::make_unique<Core>(options);
		if (backend == Backend::Recorder) {
			CHECK(core->Services().Register(mutation));
		}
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
		root = fs::path(FIXTURE_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root);
		settings.gameDirectory = root;
		settings.activeMod     = "testmod";
		settings.exeBase       = 0x140000000;
		settings.buildVersion  = "3.3";
		settings.buildName     = "test";
	}

	fs::path Put(const wchar_t* fixture, LoadScope scope, const std::wstring& fileName) const {
		const fs::path directory = ResolveScope(settings, scope).pluginDirectory;
		fs::create_directories(directory);
		const fs::path target = directory / fileName;
		fs::copy_file(fixture, target, fs::copy_options::overwrite_existing);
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
	CHECK_EQ(report.Count(LoadEventKind::Loaded), size_t {0});
	CHECK_EQ(report.Count(LoadEventKind::Rejected), size_t {5});
	// A manifest ABI below 2 keeps the missing-manifest title; only
	// the PluginInfo check says "Plugin is too old".
	Expect(report, LoadEventKind::Rejected, L"abi_old.dll", "Plugin is not compatible with this OpenLoader version",
	       "Plugin ABI 1 is too old; OpenLoader requires ABI 2 or newer");
	Expect(report, LoadEventKind::Rejected, L"abi_new.dll", "Plugin needs a newer OpenLoader version",
	       "Plugin ABI 5; this OpenLoader supports up to ABI 4");
	Expect(report, LoadEventKind::Rejected, L"no_manifest.dll", "Plugin is not compatible with this OpenLoader version",
	       "This looks like an old alpha plugin. Update the plugin before using it");
	Expect(report, LoadEventKind::Rejected, L"info_old.dll", "Plugin is too old");
	Expect(report, LoadEventKind::Rejected, L"info_new.dll", "Plugin needs a newer OpenLoader version");
	for (const auto& path : {old, newer, none, infoLo, infoHi}) {
		CHECK(!IsMapped(path));
	}
	CHECK(LoadSequence().empty());
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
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
	Expect(report, LoadEventKind::Rejected, L"b.dll", "Another plugin with this id is already loaded",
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
	const auto& skipped = Expect(report, LoadEventKind::Skipped, L"shared.dll", "mod version already active",
	                             "The active mod already loaded plugin 'shared.plugin'");
	CHECK(skipped.scope == LoadScope::Global);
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

	// An order with only "*" keeps the direct path.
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
		CHECK_EQ(disabled->detail, std::string("mod plugins and patches are disabled in OpenLoader settings"));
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

void FailedLoadDecline() {
	Game game("failed_load_decline");
	const auto declined = game.Put(FIXTURE_DLL_decline, LoadScope::Mod, L"a_decline.dll");
	game.Put(FIXTURE_DLL_fallback, LoadScope::Mod, L"b_fallback.dll");
	Host host;
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Failed, L"a_decline.dll", "Plugin could not be loaded", "The plugin reported that it could not load");
	Expect(report, LoadEventKind::Loaded, L"b_fallback.dll", "Loaded mod plugin 'dup.fallback'");
	CHECK(!IsMapped(declined));
	CHECK_EQ(host.core->Owners().Count(), size_t {1});
	// Rollback (quiesce, finalize), hook removal, no unload export, then the
	// same id loads from the next file.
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

// Services a core answers without a game image: Mutation (stub), Diagnostics
// (patching engine) and the six runtime services.
std::vector<ServiceId> CoreProvidedServices() {
	return {
		ServiceId::Mutation,    ServiceId::Diagnostics, ServiceId::Lifecycle,    ServiceId::Resource,
		ServiceId::SharedEvent, ServiceId::Thread,      ServiceId::Localization, ServiceId::PluginCommunication,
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
	// Mutation answers through the stub, Diagnostics through the built-in
	// patching engine, and the six runtime services through their providers.
	// The six frontend services need the game image
	// (CoreOptions::gameImageBase), which this host does not have, so they
	// stay placeholders like every other lane.
	CheckProvidedServices(context, CoreProvidedServices());
	CHECK(query(context, ServiceId::Diagnostics, 1, &table) == ServiceQueryResult::Success
	      && table == &openloader::patching::DiagnosticsServiceTable());
	CHECK(query(context, ServiceId::Diagnostics, 2, &table) == ServiceQueryResult::UnsupportedVersion && table == nullptr);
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

const ByteList HookOriginal {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};
const ByteList DirectOriginal {0x10, 0x20, 0x30, 0x40};
const ByteList DirectPatched {0xA1, 0xA2, 0xA3, 0xA4};
const ByteList CommitOriginal {0x50, 0x60, 0x70, 0x80};
const ByteList CommitPatched {0xB1, 0xB2, 0xB3, 0xB4};
const ByteList FailedOriginal {0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97};

Game PatchingGame(const char* name) {
	Game game(name);
	game.settings.exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
	return game;
}

// Load-time results the patcher fixture records through the real plugin API.
void ExpectPatcherLoad(const char* id) {
	const std::string plugin(id);
	CHECK(HasRecord("hook:" + plugin + ":1"));
	CHECK(HasRecord("hook2:" + plugin + ":0"));
	CHECK(HasRecord("patch:" + plugin + ":1"));
	CHECK(HasRecord("mutation:query:" + plugin + ":0:1"));
	CHECK(HasRecord("mutation:commit:" + plugin + ":0:0:0"));
	// ExpectedBytesMismatch (7), reason ExpectedBytesMismatch (4),
	// OriginalStateRestored, reported on the second operation.
	CHECK(HasRecord("mutation:fail:" + plugin + ":7:4:1:1"));
	CHECK(HasRecord("diagnostics:query:" + plugin + ":0"));
	// Success, Tracked, InlineHook, single owner.
	CHECK(HasRecord("hookstatus:" + plugin + ":0:1:2:" + plugin));
}

// A hook and a byte patch through the PluginApi, a committed and a failed
// Mutation transaction through QueryService, then unload. The hook and the
// committed transaction are undone; the direct patch stays (reference default).
void PatchingUnload() {
	Game game = PatchingGame("patching_unload");
	game.Put(FIXTURE_DLL_patcher, LoadScope::Mod, L"patcher.dll");
	Host host(Backend::Engine);
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Loaded, L"patcher.dll", "Loaded mod plugin 'patch.plugin'");
	ExpectPatcherLoad("patch.plugin");

	CHECK_EQ(Live(D2RLTestHookTarget, 0, 1)[0], 0xE9u);
	CHECK_EQ(CallHookTarget(), 42);
	CHECK(Live(D2RLTestPatchTarget, 0, 4) == DirectPatched);
	CHECK(Live(D2RLTestPatchTarget, 8, 4) == CommitPatched);
	CHECK(Live(D2RLTestPatchTarget, 16, 8) == FailedOriginal);

	// The failed hook install went to the plugin's log with the reference line.
	const auto layout = ResolveScope(game.settings, LoadScope::Mod);
	const std::string log = ReadFile(layout.logDirectory / L"patch.plugin.log");
	CHECK(log.find("Plugin inline-hook patch failed at RVA " + Hex(TargetRva(D2RLTestHookTarget))
	               + ": game bytes did not match what the plugin expected") != std::string::npos);

	// Diagnostics reports the direct patch as a tracked byte patch.
	const D2RL::PluginContext* context = FindLoaded(host.core->LoadedPlugins(), "patch.plugin")->context;
	const D2RL::DiagnosticsService* diagnostics = nullptr;
	CHECK(context->QueryService(ServiceId::Diagnostics, 1, reinterpret_cast<const void**>(&diagnostics)) == ServiceQueryResult::Success);
	const unsigned char original[4] {0x10, 0x20, 0x30, 0x40};
	D2RL::Diagnostics::HookQuery  query {D2RL::Diagnostics::HookQuerySize, 0, TargetRva(D2RLTestPatchTarget), original, 4, 0};
	D2RL::Diagnostics::HookStatus status {};
	status.structSize = D2RL::Diagnostics::HookStatusSize;
	CHECK(diagnostics->queryHookStatus(context, &query, &status) == D2RL::Diagnostics::Result::Success);
	CHECK(status.state == D2RL::Diagnostics::ModificationState::Tracked);
	CHECK(status.kind == D2RL::Diagnostics::ModificationKind::BytePatch);

	openloader::test::ClearRecords();
	host.core->UnloadLoadedPlugins();
	CHECK((RecordsMatching({"quiesce:", "unload:", "finalize:"})
	       == std::vector<std::string> {"quiesce:patch.plugin", "unload:patch.plugin:0", "finalize:patch.plugin"}));
	CHECK(Live(D2RLTestHookTarget, 0, 6) == HookOriginal);
	CHECK_EQ(CallHookTarget(), 1);
	CHECK(Live(D2RLTestPatchTarget, 8, 4) == CommitOriginal);
	CHECK(Live(D2RLTestPatchTarget, 16, 8) == FailedOriginal);
	CHECK(Live(D2RLTestPatchTarget, 0, 4) == DirectPatched);
}

// EngineOptions::restoreDirectPatchesOnQuiesce puts direct patches back too.
void PatchingRestoreOnQuiesce() {
	Game game = PatchingGame("patching_restore_on_quiesce");
	game.Put(FIXTURE_DLL_patcher, LoadScope::Mod, L"patcher.dll");
	openloader::patching::EngineOptions engine;
	engine.restoreDirectPatchesOnQuiesce = true;
	Host host(Backend::Engine, engine);
	host.core->LoadStartupPlugins(game.settings);
	ExpectPatcherLoad("patch.plugin");
	CHECK(Live(D2RLTestPatchTarget, 0, 4) == DirectPatched);
	CHECK_EQ(CallHookTarget(), 42);

	host.core->UnloadLoadedPlugins();
	CHECK(Live(D2RLTestPatchTarget, 0, 4) == DirectOriginal);
	CHECK(Live(D2RLTestHookTarget, 0, 6) == HookOriginal);
	CHECK(Live(D2RLTestPatchTarget, 8, 4) == CommitOriginal);
	CHECK_EQ(CallHookTarget(), 1);
}

// A plugin that hooks, patches and commits, then declines to load. Its DLL is
// released, so its hook must be gone before that.
void PatchingFailedLoad() {
	Game game = PatchingGame("patching_failed_load");
	const auto path = game.Put(FIXTURE_DLL_patcher_decline, LoadScope::Mod, L"patcher_decline.dll");
	Host host(Backend::Engine);
	const LoadReport report = host.core->LoadStartupPlugins(game.settings);
	Expect(report, LoadEventKind::Failed, L"patcher_decline.dll", "Plugin could not be loaded");
	ExpectPatcherLoad("patch.decline");
	CHECK(!IsMapped(path));
	CHECK_EQ(host.core->Owners().Count(), size_t {0});
	CHECK(Live(D2RLTestHookTarget, 0, 6) == HookOriginal);
	CHECK_EQ(CallHookTarget(), 1);
	CHECK(Live(D2RLTestPatchTarget, 8, 4) == CommitOriginal);
	CHECK(Live(D2RLTestPatchTarget, 0, 4) == DirectPatched);
}

void WritePatchFile(const fs::path& directory, const wchar_t* name, const std::string& text) {
	fs::create_directories(directory);
	std::ofstream(directory / name, std::ios::binary) << text;
}

// Startup JSON patches: mod scope, then global, both before that scope's
// plugins; a disabled scope is recorded with the reference reason.
void MemoryPatches() {
	Game game = PatchingGame("memory_patches");
	const std::string rva = Hex(TargetRva(D2RLTestPatchTarget) + 24);
	const fs::path    modPatches = ResolveScope(game.settings, LoadScope::Mod).loaderDirectory / L"patches";
	const fs::path    globalPatches = ResolveScope(game.settings, LoadScope::Global).loaderDirectory / L"patches";
	WritePatchFile(modPatches, L"10-mod.json",
	               R"({"version": 1, "name": "mod bytes", "patches": [{"rva": ")" + rva
	                   + R"(", "op": "bytes", "expected": "D0 D1 D2 D3", "bytes": "E0 E1 E2 E3"}]})");
	// Runs after the mod file, so its expected bytes no longer match.
	WritePatchFile(globalPatches, L"20-global.json",
	               R"({"version": 1, "patches": [{"rva": ")" + rva + R"(", "op": "bytes", "expected": "D0 D1", "bytes": "FF FF"}]})");
	game.Put(FIXTURE_DLL_patcher, LoadScope::Global, L"patcher.dll");
	{
		Host host(Backend::Engine);
		host.core->LoadStartupPlugins(game.settings);
		const auto results = host.core->MemoryPatchResults();
		CHECK_EQ(results.size(), size_t {2});
		if (results.size() == 2) {
			CHECK(results[0].path.filename() == L"10-mod.json");
			CHECK(results[0].status == openloader::patching::MemoryPatchFileStatus::Applied);
			CHECK_EQ(results[0].name, std::string("mod bytes"));
			CHECK(results[0].fingerprintValid);
			CHECK(results[1].path.filename() == L"20-global.json");
			CHECK(results[1].status == openloader::patching::MemoryPatchFileStatus::Failed);
		}
		CHECK((Live(D2RLTestPatchTarget, 24, 4) == ByteList {0xE0, 0xE1, 0xE2, 0xE3}));
		// The global plugin saw the mod patch already applied.
		CHECK(HasRecord("startupbyte:patch.plugin:E0"));
		// Startup patches have no owner: unload leaves them.
		host.core->UnloadLoadedPlugins();
		CHECK((Live(D2RLTestPatchTarget, 24, 4) == ByteList {0xE0, 0xE1, 0xE2, 0xE3}));
	}
	{
		game.settings.allowGlobalExtensions = false;
		Host host(Backend::Engine);
		host.core->LoadStartupPlugins(game.settings);
		const auto results = host.core->MemoryPatchResults();
		CHECK_EQ(results.size(), size_t {2});
		if (results.size() == 2) {
			CHECK(results[1].status == openloader::patching::MemoryPatchFileStatus::Disabled);
			CHECK_EQ(results[1].error, std::string("global plugins and patches are disabled in OpenLoader settings"));
		}
	}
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
		{"load_order_no_star", LoadOrderNoStar},
		{"load_order_unmatched", LoadOrderUnmatched},
		{"scope_disabled", ScopeDisabled},
		{"failed_load_decline", FailedLoadDecline},
		{"failed_load_fault", FailedLoadFault},
		{"publish_failure", PublishFailure},
		{"unload_order", UnloadOrder},
		{"unload_dependencies", UnloadDependencies},
		{"service_queries", ServiceQueries},
		{"config_and_console", ConfigAndConsole},
		{"console_fault", ConsoleFault},
		{"patching_unload", PatchingUnload},
		{"patching_restore_on_quiesce", PatchingRestoreOnQuiesce},
		{"patching_failed_load", PatchingFailedLoad},
		{"memory_patches", MemoryPatches},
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
