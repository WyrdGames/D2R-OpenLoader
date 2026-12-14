// Data family contract tests: the real host against fake seam interfaces. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <compose.h>

#include <D2RLPlugin/data_tables.h>

#include <openloader/core/core.h>
#include <openloader/core/host_session.h>
#include <openloader/gamedata/gamedata.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

#include "seam_fakes.h"
#include "test_support.h"

namespace fs = std::filesystem;
using namespace openloader;
using openloader::test::FindRecord;
using openloader::test::HasRecord;

namespace {

constexpr const char* RotwPath = "data/global/excel/d2rloader/fx.tables/items.txt";
constexpr const char* BasePath = "data/global/excel/base/d2rloader/fx.tables/items.txt";

namespace DT = D2RL::DataTables;

// The binding names of the tables, in TableId order from 1.
constexpr const char* TableNames[] = {
	"player_class", "body_locs", "store_page", "elem_types", "hit_class", "mon_mode", "plr_mode", "act_code", "act_info",
	"skill_calc", "miss_calc", "skills", "events", "comp_code", "mon_ai", "properties", "property_groups", "states",
	"hireling", "npc", "colors", "mon_stats", "mon_sounds", "mon_stats2", "mon_place", "mon_preset", "wandering_mon",
	"super_uniques", "missiles", "mon_lvl", "mon_seq", "skill_desc", "overlay", "char_stats", "item_stat_cost", "mon_equip",
	"mon_pet", "pet_type", "item_ui_categories", "runeword_ui_categories", "item_types", "sets", "set_items", "unique_items",
	"mon_prop", "mon_type", "mon_umod", "levels", "level_groups", "level_defs", "lvl_prest", "experience",
	"difficulty_levels", "objects", "obj_group", "belts", "cube_main", "inventory", "items", "magic_affixes",
	"quality_items", "gems", "books", "low_quality_items", "item_ratio", "runes", "lvl_types", "lvl_warp", "lvl_maze",
	"unique_prefix", "unique_suffix", "unique_appellation", "shrines", "composit", "arm_type", "treasure_classes"};
static_assert(std::size(TableNames) == static_cast<size_t>(DT::TableId::TreasureClasses));

struct FakeRow {
	uint8_t bytes[8];
};

// One fake table set: a (rows, count) qword pair per table, in TableId order.
uint64_t g_tableSet[std::size(TableNames) * 2];

constexpr size_t FakeSlot(DT::TableId id) {
	return (static_cast<size_t>(id) - 1) * 2;
}

void FillTable(DT::TableId id, const FakeRow* rows, size_t count) {
	g_tableSet[FakeSlot(id)]     = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rows));
	g_tableSet[FakeSlot(id) + 1] = count;
}

const void* FakeGetTableSet(uint8_t bank) {
	return bank == static_cast<uint8_t>(DT::Bank::Rotw) ? g_tableSet : nullptr;
}

std::map<std::string, uint64_t> DataTableSymbols() {
	std::map<std::string, uint64_t> symbols;
	symbols["game.fn.get_data_tables"] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeGetTableSet));
	for (size_t index = 0; index < std::size(TableNames); ++index) {
		const std::string prefix     = std::string("game.const.data_table.") + TableNames[index] + '.';
		symbols[prefix + "slot"]     = index * 2;
		symbols[prefix + "row_size"] = sizeof(FakeRow);
	}
	symbols["game.const.data_table.skills.id_offset"]       = 2;
	symbols["game.const.data_table.levels.id_offset"]       = 4;
	symbols["game.const.data_table.items.code_offset"]      = 4;
	symbols["game.const.data_table.item_types.code_offset"] = 0;
	return symbols;
}

// The shared fake host plus a symbol resolver; with no symbols the host supplies no symbol table.
class SymbolHost final : public internal::HostServices {
public:
	explicit SymbolHost(fake::HostServices& inner) noexcept : inner_(inner) {}

	std::map<std::string, uint64_t> symbols;

	const internal::AttachSnapshot& attach() const noexcept override { return inner_.attach(); }
	bool hasLogSink() const noexcept override { return inner_.hasLogSink(); }
	bool hasPostToGameThread() const noexcept override { return inner_.hasPostToGameThread(); }
	bool hasVfsRead() const noexcept override { return inner_.hasVfsRead(); }
	bool hasGameSymbols() const noexcept override { return !symbols.empty(); }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t, uint64_t* out) noexcept override {
		const auto it = symbols.find(name);
		if (it == symbols.end()) {
			return OL_SYM_NOT_FOUND;
		}
		*out = it->second;
		return OL_SYM_OK;
	}
	void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
		inner_.log(level, subsystem, message);
	}
	int32_t postToGameThread(ol_task_fn task, void* data) noexcept override { return inner_.postToGameThread(task, data); }
	int32_t vfsRead(const char* path, void* buffer, size_t capacity, size_t* out) noexcept override {
		return inner_.vfsRead(path, buffer, capacity, out);
	}

private:
	fake::HostServices& inner_;
};

// One attach session with the table fixture; "archive" is a packed mod seen only through the host VFS.
struct Session {
	fs::path                           root;
	std::string                        pluginDirText, configText, keyText = "fakegame", manifestText = "manifest";
	std::map<std::string, std::string> archive;
	fake::Registry                     registry;
	fake::HostServices                 host;
	SymbolHost                         resolver {host};
	fake::ThreadQueues                 queues;
	fake::LifecycleHub                 hub;
	fake::HookService                  hooks;
	fake::CompatAdapter                adapter;
	internal::AttachSnapshot           snapshot;
	compose::ComposeContext            context {registry, snapshot};
	internal::PluginHost*              plugins = nullptr;
	bool                               started = false;

	Session(const std::string& name, bool withVfs) {
		root = fs::path(FAMILY_DATA_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root / L"plugins");
		std::ofstream(root / L"OpenLoader.toml");
		openloader::test::CopyFile(FAMILY_DATA_FIXTURE_DLL, root / L"plugins" / L"tables.dll");
		pluginDirText             = core::Narrow((root / L"plugins").wstring());
		configText                = core::Narrow((root / L"OpenLoader.toml").wstring());
		snapshot.interfaceVersion = 1;
		snapshot.imageKey         = keyText;
		snapshot.manifestPath     = manifestText;
		snapshot.configPath       = configText;
		snapshot.pluginDir        = pluginDirText;
		host.vfsSupplied          = withVfs;
		host.vfs = [this](const std::string& path, void* buffer, size_t capacity, size_t* out) -> int32_t {
			const auto file = archive.find(path);
			if (file == archive.end()) {
				return OL_ERR_NOT_FOUND;
			}
			*out = file->second.size();
			if (capacity < file->second.size()) {
				return OL_ERR_BUFFER_TOO_SMALL;
			}
			std::memcpy(buffer, file->second.data(), file->second.size());
			return OL_OK;
		};
	}
	~Session() { Stop(); }

	void WriteLoose(const char* path, const std::string& text) const {
		const fs::path target = root / path;
		fs::create_directories(target.parent_path());
		std::ofstream(target, std::ios::binary) << text;
	}

	void Attach() {
		CHECK(registry.publishAs<internal::HostServices>(resolver));
		CHECK(registry.publishAs<internal::ThreadQueues>(queues));
		CHECK(registry.publishAs<internal::LifecycleHub>(hub));
		CHECK(registry.publishAs<internal::HookService>(hooks));
		CHECK(registry.publishAs<internal::compat::CompatAdapter>(adapter));
		CHECK_EQ(compose::composeHost(context), static_cast<int32_t>(OL_OK));
		started        = true;
		adapter.source = registry.findAs<internal::compat::ServiceTableSource>();
		adapter.log    = &host;
		CHECK_EQ(compose::linkHost(context), static_cast<int32_t>(OL_OK));
		plugins = registry.findAs<internal::PluginHost>();
		CHECK_EQ(plugins->loadAll(), static_cast<int32_t>(OL_OK));
	}

	void Stop() {
		if (!started) {
			return;
		}
		started = false;
		hub.shutdown();
		plugins->unloadAll();
		compose::unlinkHost(context);
		compose::decomposeHost(context);
	}

	[[nodiscard]] core::HostSession& Host() const { return *static_cast<core::HostSession*>(plugins); }

	[[nodiscard]] const D2RL::PluginContext* PluginContext() const {
		const auto loaded = openloader::test::FindLoaded(Host().CoreRef().LoadedPlugins(), "fx.tables");
		CHECK(loaded.has_value());
		return loaded->context;
	}

	internal::compat::QueryResult Query(uint32_t id, const void** table) const {
		return adapter.source->query(PluginContext(), id, 1, table);
	}

	[[nodiscard]] gamedata::GameData Game() const {
		auto* services = gamedata::GameDataServices::For(Host().CoreRef());
		CHECK(services != nullptr);
		return services->Game();
	}
};

size_t RecordCount(const std::string& line) {
	const auto records = openloader::test::Records();
	return static_cast<size_t>(std::count(records.begin(), records.end(), line));
}

void Unbacked() {
	Session s("unbacked", false);
	s.WriteLoose(RotwPath, "code\tlevel\tcost\nabc\t1\t2\n");
	s.Attach();
	CHECK(HasRecord("query:3:4"));
	CHECK(s.host.Logged("Custom tables are unavailable: the host supplies no virtual file system."));
	CHECK(s.Game().runtime != nullptr);
	CHECK(s.Game().customTables == nullptr);
	const void* table = nullptr;
	CHECK(s.Query(8, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(s.host.Logged("Data tables are unavailable: the game symbol game.fn.get_data_tables is not bound."));
	CHECK(s.Game().dataTables == nullptr);
	s.hub.gameCreate(1);
	s.hub.uiFrame(1);
	CHECK(HasRecord("joined"));
	CHECK_EQ(FindRecord("tables-loaded:"), -1);
}

void PackedTables() {
	Session s("packed", true);
	s.archive[RotwPath] = "code\tlevel\tcost\r\nabc\t3\t70000\r\nxy\t\t5\r\n";
	s.archive[BasePath] = "cost\tcode\tnote\tlevel\n9\tbas\tignored\t8\n";
	s.Attach();
	CHECK(HasRecord("query:3:0"));
	CHECK(HasRecord("register:0"));
	CHECK_EQ(FindRecord("tables-loaded:"), -1);
	s.hub.gameCreate(1);
	CHECK(HasRecord("info:2:0:4:2"));
	CHECK(HasRecord("copy:2:0"));
	CHECK(HasRecord("row:2:abc:3:70000"));
	CHECK(HasRecord("row:2:xy:0:5"));
	CHECK(HasRecord("info:1:0:4:1"));
	CHECK(HasRecord("row:1:bas:8:9"));
	s.hub.uiFrame(1);
	// Plugins hear of the loaded tables before they hear of the game.
	CHECK(FindRecord("tables-loaded:1") >= 0);
	CHECK(FindRecord("tables-loaded:1") < FindRecord("joined"));
	s.hub.gameDestroy(1);
	s.hub.uiFrame(2);
	s.hub.gameCreate(2);
	s.hub.uiFrame(3);
	CHECK_EQ(RecordCount("joined"), size_t {2});
	CHECK_EQ(RecordCount("tables-loaded:1"), size_t {1});
	CHECK_EQ(FindRecord("tables-loaded:2"), -1);
	s.Stop();
	CHECK(s.hub.sinks.empty());
}

// The host's "not found" is final: a loose file in the data directory is not a substitute.
void MissingTxt() {
	Session s("missing", true);
	s.WriteLoose(RotwPath, "code\tlevel\tcost\nabc\t1\t2\n");
	s.Attach();
	s.hub.gameCreate(1);
	CHECK(HasRecord("info:2:0:5:0"));
	CHECK(HasRecord("copy:2:3"));
	CHECK(s.host.Logged("the matching source TXT is unavailable"));
}

// Two unbound lookup keys: one line names the first in table order and nothing is enabled.
void DataMissingSymbol() {
	Session s("data_missing_symbol", false);
	s.resolver.symbols = DataTableSymbols();
	CHECK_EQ(s.resolver.symbols.erase("game.const.data_table.mon_pet.slot"), size_t {1});
	CHECK_EQ(s.resolver.symbols.erase("game.const.data_table.levels.id_offset"), size_t {1});
	CHECK_EQ(s.resolver.symbols.erase("game.const.data_table.items.code_offset"), size_t {1});
	s.Attach();
	const void* table = &s;
	CHECK(s.Query(8, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(table == nullptr);
	CHECK(!s.Host().Tables().IsEnabled(8));
	CHECK(s.Game().dataTables == nullptr);
	CHECK(s.host.Logged("Data tables are unavailable: the game symbol game.const.data_table.levels.id_offset is not bound."));
	CHECK(!s.host.Logged("items.code_offset"));
	CHECK(!s.host.Logged("Data tables the game does not back"));
	s.hub.gameCreate(1);
	CHECK_EQ(FindRecord("tables-loaded:"), -1);
}

void DataTables() {
	const FakeRow skills[]    = {{{0, 0, 7, 0}}, {{0, 0, 0x2c, 0x01}}, {{0, 0, 9, 0}}};
	const FakeRow skillDesc[] = {{{1}}, {{2}}};
	const FakeRow levels[]    = {{{0, 0, 0, 0, 3, 1}}, {{0, 0, 0, 0, 5}}};
	const FakeRow items[]     = {{{0, 0, 0, 0, 'a', 'a', 'a', 'a'}}, {{0, 0, 0, 0, 'b', 'b', 'b', 'b'}}};
	FillTable(DT::TableId::Skills, skills, std::size(skills));
	FillTable(DT::TableId::SkillDesc, skillDesc, std::size(skillDesc));
	FillTable(DT::TableId::Levels, levels, std::size(levels));
	FillTable(DT::TableId::Items, items, std::size(items));

	// No virtual file system: data tables load and announce themselves without custom tables.
	Session s("data_tables", false);
	s.resolver.symbols = DataTableSymbols();
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(8, &table) == internal::compat::QueryResult::Success);
	const auto* service = static_cast<const D2RL::DataTableService*>(table);
	CHECK(service != nullptr);
	CHECK(!s.host.Logged("Data tables are unavailable"));
	CHECK(s.Game().dataTables != nullptr);

	const D2RL::PluginContext* context = s.PluginContext();
	DT::TableView              view {};
	view.structSize = DT::TableViewSize;
	CHECK(service->getTable(context, DT::Bank::Rotw, DT::TableId::Skills, &view) == DT::Result::Unavailable);

	s.hub.gameCreate(1);
	// The plugin reads from inside its DataTablesLoaded callback, at the revision the event carries.
	CHECK(HasRecord("tables-loaded:1"));
	CHECK(HasRecord("data-loaded:0:1:1"));

	CHECK(service->getTable(context, DT::Bank::Rotw, DT::TableId::Skills, &view) == DT::Result::Success);
	CHECK(view.rows == skills && view.rowCount == 3 && view.rowSize == sizeof(FakeRow));
	CHECK(service->getTable(context, DT::Bank::Rotw, DT::TableId::SkillDesc, &view) == DT::Result::Success);
	CHECK(view.rows == skillDesc && view.rowCount == 2);
	CHECK(service->getTable(context, DT::Bank::Lod, DT::TableId::Skills, &view) == DT::Result::Unavailable);

	DT::RowView row {};
	row.structSize  = DT::RowViewSize;
	const auto byId = [&](DT::TableId id, uint32_t key) { return service->findRowById(context, DT::Bank::Rotw, id, key, &row); };
	CHECK(byId(DT::TableId::Skills, 300) == DT::Result::Success);
	CHECK(row.row == &skills[1] && row.rowIndex == 1);
	CHECK(byId(DT::TableId::Skills, 0x2c) == DT::Result::NotFound);
	CHECK(byId(DT::TableId::Levels, 5) == DT::Result::Success);
	CHECK(row.row == &levels[1]);
	// The Levels id is 16 bits: the high byte takes part, and the low byte alone does not match.
	CHECK(byId(DT::TableId::Levels, 0x103) == DT::Result::Success);
	CHECK(row.row == &levels[0]);
	CHECK(byId(DT::TableId::Levels, 3) == DT::Result::NotFound);
	CHECK(byId(DT::TableId::Items, 1) == DT::Result::Success);
	CHECK(row.row == &items[1]);
	CHECK(byId(DT::TableId::SkillDesc, 0) == DT::Result::Unsupported);
	CHECK(service->findRowByCode(context, DT::Bank::Rotw, DT::TableId::Items, DT::MakeFourCC('b', 'b', 'b', 'b'), &row) ==
	      DT::Result::Success);
	CHECK(row.row == &items[1]);
}

// A table without a slot is unbacked: its lookups answer unsupported, the service stays up and the others serve rows.
void DataTableUnbacked() {
	const FakeRow skills[] = {{{0, 0, 7, 0}}};
	FillTable(DT::TableId::Skills, skills, std::size(skills));

	Session s("data_table_unbacked", false);
	s.resolver.symbols = DataTableSymbols();
	CHECK_EQ(s.resolver.symbols.erase("game.const.data_table.plr_mode.slot"), size_t {1});
	CHECK_EQ(s.resolver.symbols.erase("game.const.data_table.mon_pet.row_size"), size_t {1});
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(8, &table) == internal::compat::QueryResult::Success);
	const auto* service = static_cast<const D2RL::DataTableService*>(table);
	CHECK(service != nullptr && s.Game().dataTables != nullptr);
	CHECK(s.host.Logged("Data tables the game does not back (they answer unsupported): plr_mode, mon_pet."));
	s.hub.gameCreate(1);

	const D2RL::PluginContext* context = s.PluginContext();
	DT::TableView              view {};
	view.structSize = DT::TableViewSize;
	DT::RowView row {};
	row.structSize = DT::RowViewSize;
	CHECK(service->getTable(context, DT::Bank::Rotw, DT::TableId::PlrMode, &view) == DT::Result::Unsupported);
	CHECK(service->getRow(context, DT::Bank::Rotw, DT::TableId::MonPet, 0, &row) == DT::Result::Unsupported);
	CHECK(service->getTable(context, DT::Bank::Rotw, DT::TableId::Skills, &view) == DT::Result::Success);
	CHECK(view.rows == skills && view.rowCount == 1);
	CHECK(service->findRowById(context, DT::Bank::Rotw, DT::TableId::Skills, 7, &row) == DT::Result::Success);
	CHECK(row.row == &skills[0]);
}

void Runtime() {
	Session s("runtime", false);
	s.Attach();
	gamedata::GameRuntime* runtime = s.Game().runtime;
	CHECK(runtime != nullptr);
	CHECK(!runtime->OnGameThread() && !runtime->OnUiThread());
	s.queues.enterCallback(internal::ThreadRole::Game);
	CHECK(runtime->OnGameThread() && !runtime->OnUiThread());
	std::thread([&] {
		s.queues.enterCallback(internal::ThreadRole::Ui);
		CHECK(runtime->OnUiThread() && !runtime->OnGameThread());
	}).join();
	CHECK(!runtime->OnUiThread());
	CHECK(runtime->ScheduledGame() == nullptr);
	CHECK_EQ(runtime->SessionToken(), uint64_t {0});
	s.hub.gameCreate(7);
	const uint64_t first = runtime->SessionToken();
	CHECK(first != 0);
	s.hub.gameDestroy(7);
	CHECK_EQ(runtime->SessionToken(), uint64_t {0});
	s.hub.gameCreate(7); // the host may reuse its session id; the token must not repeat
	CHECK(runtime->SessionToken() != 0 && runtime->SessionToken() != first);
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios {
		{"unbacked", Unbacked}, {"packed_tables", PackedTables}, {"missing_txt", MissingTxt}, {"game_runtime", Runtime},
		{"data_missing_symbol", DataMissingSymbol}, {"data_tables", [] { DataTables(); DataTableUnbacked(); }}};
	const auto scenario = argc > 1 ? scenarios.find(argv[1]) : scenarios.end();
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "usage: ol_family_data_contract_tests <scenario>\n");
		return 2;
	}
	scenario->second();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
