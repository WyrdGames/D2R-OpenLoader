// Loads the game-data fixture plugin through the core loader against a fake
// game, then checks the service queries, registrations, owner gating and the
// per-owner teardown on quiesce and unload. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/core.h>
#include <openloader/gamedata/gamedata.h>

#include <D2RLPlugin/custom_tables.h>
#include <D2RLPlugin/inventory.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>

#include "fixtures/null_games.h"
#include "gamedata_test_support.h"
#include GAMEDATA_FIXTURE_PATHS_HEADER

using namespace openloader;
using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using openloader::test::HasRecord;
using openloader::test::Records;
using D2RL::LoadScope;
namespace fs = std::filesystem;

namespace {

// Three ItemTypes rows in the Rotw bank; every other table is missing.
class ScenarioTables final : public NullDataTableGame {
public:
	uint32_t rows[3 * 4] {};

	const void* BankTables(D2RL::DataTables::Bank bank) noexcept override {
		return bank == D2RL::DataTables::Bank::Rotw ? this : nullptr;
	}
	bool Describe(const void* tables, D2RL::DataTables::TableId tableId, TableDescriptor& out) noexcept override {
		if (tables != this || tableId != D2RL::DataTables::TableId::ItemTypes) {
			return false;
		}
		out.rows     = rows;
		out.rowCount = 3;
		out.rowSize  = sizeof(uint32_t) * 4;
		return true;
	}
};

// A local player with unit id 1 and nothing else.
class ScenarioUnits final : public NullGameUnits {
public:
	int player = 0;

	void*    LocalPlayer() noexcept override { return &player; }
	uint32_t PlayerUnitId(void* unit) noexcept override { return unit == &player ? 1 : 0; }
};

struct Scenario {
	ScenarioUnits           units;
	ScenarioTables          tables;
	NullCustomTableGame     customTables;
	NullGameRuleGame        rules;
	NullEncounterGame       encounters;
	NullItemGame            items;
	NullItemInteractionGame interactions;
	NullInventoryGame       inventory;
	FakeRuntime             runtime;
	RecordingLog            log;
	std::unique_ptr<core::Core> core;
	GameDataServices*       services = nullptr;
	core::LoaderSettings    settings;
	fs::path                root;

	explicit Scenario(const std::string& name) {
		root = fs::path(GAMEDATA_FIXTURE_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root);
		settings.gameDirectory = root;
		settings.activeMod     = "testmod";
		settings.exeBase       = 0x140000000;
		settings.buildVersion  = "3.3";
		settings.buildName     = "test";

		core::CoreOptions options;
		options.log = &log;
		core        = std::make_unique<core::Core>(options);
		services    = GameDataServices::For(*core);
		CHECK(services != nullptr);
		GameData game;
		game.runtime          = &runtime;
		game.units            = &units;
		game.dataTables       = &tables;
		game.customTables     = &customTables;
		game.gameRules        = &rules;
		game.encounters       = &encounters;
		game.items            = &items;
		game.itemInteractions = &interactions;
		game.inventory        = &inventory;
		// On the UI thread outside a scheduled game-thread callback.
		runtime.gameThread = false;
		services->Bind(game);
		// The game finished a table load on this thread.
		services->DataTables().LoadState().BeginLoad();
		services->DataTables().LoadState().EndLoad();
	}
	~Scenario() {
		core->UnloadLoadedPlugins();
		services->Unbind();
	}

	void Put(const wchar_t* fixture, const wchar_t* fileName) {
		const fs::path directory = core::ResolveScope(settings, LoadScope::Mod).pluginDirectory;
		fs::create_directories(directory);
		const fs::path target = directory / fileName;
		// Wine 9 lacks CopyFile2 (used by MSVC std::filesystem::copy_file); use CopyFileW directly.
		if (!CopyFileW(fixture, target.c_str(), FALSE)) {
			openloader::test::Fail(__FILE__, __LINE__, "CopyFileW failed: " + target.string());
		}
	}

	const core::LoadedPlugin& Loaded(const char* id) {
		static core::LoadedPlugin found;
		for (const auto& plugin : core->LoadedPlugins()) {
			if (plugin.id == id) {
				found = plugin;
				return found;
			}
		}
		CHECK(!"plugin not loaded");
		return found;
	}

	// Calls GamedataFixtureProbe in a loaded fixture. Bulk unload leaves the
	// module mapped, so this also works after unload.
	static void Probe(const std::wstring& path, const char* phase) {
		const HMODULE module = GetModuleHandleW(path.c_str());
		CHECK(module != nullptr);
		using ProbeFn = void(__cdecl*)(const char*);
		const auto probe = reinterpret_cast<ProbeFn>(reinterpret_cast<void*>(GetProcAddress(module, "GamedataFixtureProbe")));
		CHECK(probe != nullptr);
		probe(phase);
	}

	// A DLL-less owner on the same core, still loading, that reuses a fixture's
	// plugin id. Custom table names are per plugin id; the encounter provider and
	// the player page are single slots. Its registrations succeed only once the
	// fixture's are gone.
	D2RL::PluginContext probeContext {};
	std::string         probeId;
	core::OwnerKey      ProbeOwner(const char* pluginId) {
		probeId                  = pluginId;
		probeContext.contextSize = sizeof(D2RL::PluginContext);
		probeContext.abiVersion  = 4;
		probeContext.api         = &core::Core::Api();
		probeContext.pluginId    = probeId.c_str();
		probeContext.loadScope   = LoadScope::Mod;
		const auto key           = core->Owners().Register(&probeContext);
		CHECK(key.has_value());
		return *key;
	}
	void EndProbe(const core::OwnerKey& key) {
		CHECK(core->Owners().Drain(key));
		CHECK(core->Owners().Finalize(key));
	}

	static D2RL::Encounters::Result __cdecl Herald(const D2RL::PluginContext*, const D2RL::Encounters::HeraldRequest*,
	                                               D2RL::Encounters::HeraldDecision*, void*) noexcept {
		return D2RL::Encounters::Result::Success;
	}
	static D2RL::Encounters::Result __cdecl Boss(const D2RL::PluginContext*, const D2RL::Encounters::BossRequest*,
	                                             D2RL::Encounters::BossDecision*, void*) noexcept {
		return D2RL::Encounters::Result::Success;
	}
	D2RL::Encounters::Result RegisterEncounter(const D2RL::PluginContext& context) {
		D2RL::Encounters::ProviderRegistration registration {};
		registration.structSize   = D2RL::Encounters::ProviderRegistrationSize;
		registration.decideHerald = Herald;
		registration.decideBoss   = Boss;
		D2RL::Encounters::ProviderHandle handle = 0;
		return Get<D2RL::EncounterService>(context)->registerProvider(&context, &registration, &handle);
	}

	template <typename Service>
	const Service* Get(const D2RL::PluginContext& context) {
		const void* table = nullptr;
		CHECK(core::Core::Api().queryService(&context, Service::Id, Service::AbiVersion, &table) ==
		      D2RL::ServiceQueryResult::Success);
		return static_cast<const Service*>(table);
	}

	D2RL::CustomTables::Result RegisterTable(const D2RL::PluginContext& context, const char* name) {
		const D2RL::CustomTables::ColumnDefinition column {
			.structSize = D2RL::CustomTables::ColumnDefinitionSize,
			.flags      = 0,
			.name       = "value",
			.type       = D2RL::CustomTables::ColumnType::Dword,
			.offset     = 0,
			.length     = 0,
			.reserved   = 0,
		};
		const D2RL::CustomTables::TableRegistration registration {
			.structSize   = D2RL::CustomTables::TableRegistrationSize,
			.flags        = 0,
			.name         = name,
			.banks        = D2RL::CustomTables::TableBank::All,
			.rowSize      = 4,
			.columns      = &column,
			.columnCount  = 1,
			.columnStride = D2RL::CustomTables::ColumnDefinitionSize,
		};
		D2RL::CustomTables::TableHandle handle = 0;
		return Get<D2RL::CustomTableService>(context)->registerTable(&context, &registration, &handle);
	}

	D2RL::Inventory::Result RegisterPage(const D2RL::PluginContext& context, const char* logicalId) {
		const D2RL::Inventory::PlayerPageRegistration registration {
			.structSize = D2RL::Inventory::PlayerPageRegistrationSize,
			.flags      = 0,
			.logicalId  = logicalId,
		};
		D2RL::Inventory::PageRegistrationHandle handle = 0;
		return Get<D2RL::InventoryService>(context)->registerPlayerPage(&context, &registration, &handle);
	}
};

void ExpectQueries(const char* id) {
	// The fixture records query:<service>:<result>:<size>:<version>.
	for (const char* name : {"customtable", "inventory", "datatable", "gamerule", "item", "iteminteraction", "encounter"}) {
		const std::string prefix = std::string("query:") + name + ":0:";
		bool              found  = false;
		for (const auto& record : Records()) {
			if (record.rfind(prefix, 0) == 0) {
				found = true;
				CHECK(record.size() > prefix.size() && record.substr(prefix.size()) != "0:0");
				CHECK(record.substr(record.size() - 2) == ":1");
			}
		}
		if (!found) {
			std::fprintf(stderr, "%s: no successful query for %s\n", id, name);
		}
		CHECK(found);
	}
}

// QueryService of all seven services from the load callback, the main
// registrations, and reads before and after publication.
void Queries() {
	Scenario s("queries");
	s.Put(GAMEDATA_FIXTURE_DLL_gamedata_a, L"gamedata_a.dll");
	s.core->LoadStartupPlugins(s.settings);
	ExpectQueries("gamedata.a");
	CHECK(HasRecord("customtable:register:0:1"));
	CHECK(HasRecord("encounter:register:0:1"));
	CHECK(HasRecord("interaction:register:0:1"));
	CHECK(HasRecord("inventory:register:0:1"));
	// The load callback runs before publication: table reads work, owner-gated
	// player reads answer OwnerInactive (7).
	CHECK(HasRecord("load:datatable:0:3"));
	CHECK(HasRecord("load:localplayer:7:0"));

	const auto& plugin = s.Loaded("gamedata.a");
	CHECK(s.core->Owners().Find(plugin.context)->state == core::OwnerState::Published);
	openloader::test::ClearRecords();
	Scenario::Probe(plugin.path, "published");
	CHECK(HasRecord("published:datatable:0:3"));
	// Publication moves the staged table and the page to Active.
	CHECK(HasRecord("published:customtable:0:" +
	                std::to_string(static_cast<uint32_t>(D2RL::CustomTables::TableState::Active))));
	CHECK(HasRecord("published:inventory:0:" +
	                std::to_string(static_cast<uint32_t>(D2RL::Inventory::PageRegistrationState::Active))));
	// The local player resolves to a handle owned by the fixture.
	CHECK(HasRecord("published:localplayer:0:1"));
	CHECK_EQ(s.services->Handles().Count(), size_t {1});
	// An unknown item handle is stale (9).
	CHECK(HasRecord("published:item:9"));
	// The null game rules report no skill data: Unavailable (3).
	CHECK(HasRecord("published:gamerule:3:0"));
}

int Count(const std::string& line) {
	int count = 0;
	for (const auto& record : Records()) {
		count += record == line;
	}
	return count;
}

// Two fixtures: the single-slot registrations (encounter provider, player
// page) go to the first; custom table names are per plugin, so both get
// theirs. The bulk unload releases every registration and handle.
void TeardownUnload() {
	Scenario s("teardown_unload");
	s.Put(GAMEDATA_FIXTURE_DLL_gamedata_a, L"gamedata_a.dll");
	s.Put(GAMEDATA_FIXTURE_DLL_gamedata_b, L"gamedata_b.dll");
	s.core->LoadStartupPlugins(s.settings);
	ExpectQueries("both");
	CHECK_EQ(Count("customtable:register:0:1"), 2);
	CHECK_EQ(Count("encounter:register:0:1"), 1);
	CHECK_EQ(Count("encounter:register:4:0"), 1); // Encounters::Result::Busy
	CHECK_EQ(Count("inventory:register:0:1"), 1);
	CHECK_EQ(Count("interaction:register:0:1"), 2);

	// While the fixtures hold them, a newcomer with the same plugin id is refused.
	auto key = s.ProbeOwner("gamedata.a");
	CHECK(s.RegisterTable(s.probeContext, "fixturetable") == D2RL::CustomTables::Result::Conflict);
	CHECK(s.RegisterEncounter(s.probeContext) == D2RL::Encounters::Result::Busy);
	CHECK(s.RegisterPage(s.probeContext, "fixturepage") == D2RL::Inventory::Result::Conflict);
	s.EndProbe(key);

	const auto pathA = s.Loaded("gamedata.a").path;
	Scenario::Probe(pathA, "published");
	Scenario::Probe(s.Loaded("gamedata.b").path, "published");
	CHECK_EQ(s.services->Handles().Count(), size_t {2});
	openloader::test::ClearRecords();
	s.core->UnloadLoadedPlugins();
	CHECK(s.core->LoadedPlugins().empty());
	// The unload export runs after quiesce: player reads answer OwnerInactive
	// (7) and the custom table is Closing.
	CHECK_EQ(Count("unload:localplayer:7:0"), 2);
	CHECK_EQ(Count("unload:customtable:0:" + std::to_string(static_cast<uint32_t>(D2RL::CustomTables::TableState::Closing))),
	         2);
	// After finalize the fixture's context is dead and its records are gone.
	openloader::test::ClearRecords();
	Scenario::Probe(pathA, "after");
	CHECK(HasRecord("after:localplayer:7:0"));
	CHECK(HasRecord("after:customtable:7:0"));
	CHECK(HasRecord("after:inventory:7:0"));
	CHECK_EQ(s.services->Handles().Count(), size_t {0});

	key = s.ProbeOwner("gamedata.a");
	CHECK(s.RegisterTable(s.probeContext, "fixturetable") == D2RL::CustomTables::Result::Success);
	CHECK(s.RegisterEncounter(s.probeContext) == D2RL::Encounters::Result::Success);
	CHECK(s.RegisterPage(s.probeContext, "fixturepage") == D2RL::Inventory::Result::Success);
	s.EndProbe(key);
}

// A runtime fault quiesces the owner: its reads are refused and its table and
// page close, but its registrations hold their slots until finalize.
void TeardownFault() {
	Scenario s("teardown_fault");
	s.Put(GAMEDATA_FIXTURE_DLL_gamedata_a, L"gamedata_a.dll");
	s.core->LoadStartupPlugins(s.settings);
	const auto plugin = s.Loaded("gamedata.a");
	Scenario::Probe(plugin.path, "published");
	CHECK_EQ(s.services->Handles().Count(), size_t {1});
	s.core->HandleRuntimeFault(plugin.context, "test");
	CHECK(s.core->Owners().Find(plugin.context)->state == core::OwnerState::Quiesced);
	openloader::test::ClearRecords();
	Scenario::Probe(plugin.path, "quiesced");
	CHECK(HasRecord("quiesced:localplayer:7:0"));
	CHECK(HasRecord("quiesced:datatable:7:0"));
	CHECK(HasRecord("quiesced:customtable:0:" +
	                std::to_string(static_cast<uint32_t>(D2RL::CustomTables::TableState::Closing))));
	CHECK(HasRecord("quiesced:inventory:0:" +
	                std::to_string(static_cast<uint32_t>(D2RL::Inventory::PageRegistrationState::Closing))));
	CHECK_EQ(s.services->Handles().Count(), size_t {0});

	auto key = s.ProbeOwner("gamedata.a");
	CHECK(s.RegisterTable(s.probeContext, "fixturetable") == D2RL::CustomTables::Result::Conflict);
	CHECK(s.RegisterEncounter(s.probeContext) == D2RL::Encounters::Result::Busy);
	CHECK(s.RegisterPage(s.probeContext, "fixturepage") == D2RL::Inventory::Result::Conflict);
	s.EndProbe(key);

	s.core->UnloadLoadedPlugins();
	key = s.ProbeOwner("gamedata.a");
	CHECK(s.RegisterTable(s.probeContext, "fixturetable") == D2RL::CustomTables::Result::Success);
	CHECK(s.RegisterEncounter(s.probeContext) == D2RL::Encounters::Result::Success);
	CHECK(s.RegisterPage(s.probeContext, "fixturepage") == D2RL::Inventory::Result::Success);
	s.EndProbe(key);
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios {
		{"queries", Queries},
		{"teardown_unload", TeardownUnload},
		{"teardown_fault", TeardownFault},
	};
	if (argc < 2 || scenarios.find(argv[1]) == scenarios.end()) {
		std::fprintf(stderr, "usage: %s <scenario>\n", argc > 0 ? argv[0] : "scenarios");
		return 2;
	}
	scenarios.at(argv[1])();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
