#include <openloader/gamedata/data_tables.h>

#include "gamedata_test_support.h"

#include <cstring>
#include <map>
#include <thread>
#include <vector>

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using D2RL::DataTables::Bank;
using D2RL::DataTables::Result;
using D2RL::DataTables::RowView;
using D2RL::DataTables::TableId;
using D2RL::DataTables::TableView;

namespace {

// Rows of 8 bytes: +0 u8 key, +2 u16 key, +4 u32 key/code.
struct Row {
	uint8_t  key8;
	uint8_t  pad;
	uint16_t key16;
	uint32_t key32;
};
static_assert(sizeof(Row) == 8);

class FakeTables final : public DataTableGame {
public:
	std::vector<Row>                     rows {{1, 0, 100, 0x41414141}, {2, 0, 200, 0x42424242}, {3, 0, 300, 0x43434343}};
	std::map<uint32_t, TableDescriptor> tables;
	bool                                 bankLoaded[4] = {false, true, true, true};
	int                                  tableSet      = 0; // any address stands for a table set

	FakeTables() {
		const TableDescriptor base {rows.data(), 3, sizeof(Row), 0, 0xffffffff, 0xffffffff};
		auto                  with = [&](uint8_t kind, uint32_t idOffset, uint32_t codeOffset) {
            TableDescriptor d = base;
            d.idKind          = kind;
            d.idOffset        = idOffset;
            d.codeOffset      = codeOffset;
            return d;
		};
		tables[static_cast<uint32_t>(TableId::PlayerClass)] = base;                       // no lookups
		tables[static_cast<uint32_t>(TableId::Items)]       = with(1, 0xffffffff, 4);     // index, code +4
		tables[static_cast<uint32_t>(TableId::Levels)]      = with(2, 0, 0xffffffff);     // u8 id
		tables[static_cast<uint32_t>(TableId::Skills)]      = with(3, 2, 0xffffffff);     // u16 id
		tables[static_cast<uint32_t>(TableId::ItemTypes)]   = with(4, 4, 0);              // u32 id, code +0
		TableDescriptor empty                               = base;
		empty.rows                                          = nullptr;
		tables[static_cast<uint32_t>(TableId::States)]      = empty;
		TableDescriptor narrow                              = with(4, 6, 6);              // fields past the row
		tables[static_cast<uint32_t>(TableId::Runes)]       = narrow;
	}

	const void* BankTables(Bank bank) noexcept override {
		const auto index = static_cast<uint32_t>(bank);
		return index < 4 && bankLoaded[index] ? &tableSet : nullptr;
	}
	bool Describe(const void* set, TableId tableId, TableDescriptor& out) noexcept override {
		if (set != &tableSet) {
			return false;
		}
		const auto it = tables.find(static_cast<uint32_t>(tableId));
		if (it == tables.end()) {
			return false;
		}
		out = it->second;
		return true;
	}
	uint32_t ReadField(const void* address, uint32_t width) noexcept override {
		uint32_t value = 0;
		std::memcpy(&value, address, width);
		return value;
	}
};

struct Fixture {
	TestHost                      host;
	FakeTables                    game;
	TestOwner*                    owner   = nullptr;
	const D2RL::DataTableService* service = nullptr;

	explicit Fixture(bool load = true) {
		GameData data;
		data.dataTables = &game;
		host.Bind(data);
		owner   = &host.AddOwner("tables.owner");
		service = host.Get<D2RL::DataTableService>(*owner);
		CHECK(service != nullptr);
		if (load) {
			host.Services().DataTables().LoadState().BeginLoad();
			host.Services().DataTables().LoadState().EndLoad();
		}
	}
	const D2RL::PluginContext* ctx() const { return &owner->context; }
};

TableView MakeTableView() {
	TableView view {};
	view.structSize = D2RL::DataTables::TableViewSize;
	return view;
}

RowView MakeRowView() {
	RowView view {};
	view.structSize = D2RL::DataTables::RowViewSize;
	return view;
}

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::DataTable, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	FakeTables game;
	GameData   data;
	data.dataTables = &game;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::DataTable, 1, &table) == D2RL::ServiceQueryResult::Success);
	host.Services().Unbind();
	CHECK(host.Query(owner, D2RL::ServiceId::DataTable, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(QueryReturnsTable) {
	Fixture f;
	CHECK_EQ(f.service->serviceSize, 0x28u);
	CHECK_EQ(f.service->serviceVersion, 1u);
	CHECK(D2RL::HasDataTableServiceField(f.service, D2RL::DataTableServiceRequiredSize));
	CHECK(f.service->getTable != nullptr && f.service->getRow != nullptr);
	CHECK(f.service->findRowById != nullptr && f.service->findRowByCode != nullptr);
	const void* table = nullptr;
	CHECK(f.host.Query(*f.owner, D2RL::ServiceId::DataTable, 2, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
}

GAMEDATA_TEST(InvalidArguments) {
	Fixture   f;
	TableView view = MakeTableView();
	RowView   row  = MakeRowView();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Unknown, &view) == Result::InvalidArgument);
	CHECK(f.service->getTable(nullptr, Bank::Lod, TableId::Items, &view) == Result::InvalidArgument);
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, nullptr) == Result::InvalidArgument);
	view.structSize = D2RL::DataTables::TableViewRequiredSize - 1;
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::InvalidArgument);
	view = MakeTableView();
	CHECK(f.service->getTable(f.ctx(), static_cast<Bank>(0), TableId::Items, &view) == Result::InvalidArgument);
	CHECK(f.service->getTable(f.ctx(), static_cast<Bank>(4), TableId::Items, &view) == Result::InvalidArgument);
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, TableId::Unknown, 0, &row) == Result::InvalidArgument);
	CHECK(f.service->getRow(nullptr, Bank::Lod, TableId::Items, 0, &row) == Result::InvalidArgument);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Items, 0, nullptr) == Result::InvalidArgument);
	row.structSize = 4;
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::Items, 0, &row) == Result::InvalidArgument);
	// Argument errors come before the owner check.
	f.host.Quiesce(*f.owner);
	view.structSize = 0;
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::InvalidArgument);
}

GAMEDATA_TEST(BankIsCheckedAfterOwner) {
	Fixture   f;
	TableView view = MakeTableView();
	f.host.Quiesce(*f.owner);
	CHECK(f.service->getTable(f.ctx(), static_cast<Bank>(9), TableId::Items, &view) == Result::OwnerInactive);
}

GAMEDATA_TEST(UnavailableUntilTablesLoad) {
	Fixture   f(false);
	TableView view = MakeTableView();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Unavailable);
	auto& state = f.host.Services().DataTables().LoadState();
	CHECK_EQ(state.EndLoad(), 1u);
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Success);
	CHECK_EQ(view.revision, 1u);
	state.BeginLoad();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Unavailable);
	CHECK_EQ(state.EndLoad(), 2u);
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Success);
	CHECK_EQ(view.revision, 2u);
}

GAMEDATA_TEST(OffLoadThreadIsBusy) {
	Fixture f;
	Result  table = Result::Success;
	Result  row   = Result::Success;
	std::thread other([&] {
		TableView view = MakeTableView();
		RowView   r    = MakeRowView();
		table          = f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view);
		row            = f.service->getRow(f.ctx(), Bank::Lod, TableId::Items, 0, &r);
	});
	other.join();
	CHECK(table == Result::Busy);
	CHECK(row == Result::Busy);
	// A load finished on another thread moves the table thread there.
	std::thread loader([&] { f.host.Services().DataTables().LoadState().EndLoad(); });
	loader.join();
	TableView view = MakeTableView();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Busy);
}

GAMEDATA_TEST(MissingBankIsUnavailable) {
	Fixture f;
	f.game.bankLoaded[1] = false;
	TableView view       = MakeTableView();
	CHECK(f.service->getTable(f.ctx(), Bank::Classic, TableId::Items, &view) == Result::Unavailable);
	CHECK(f.service->getTable(f.ctx(), Bank::Rotw, TableId::Items, &view) == Result::Success);
}

GAMEDATA_TEST(UnknownTableIsUnsupported) {
	Fixture   f;
	TableView view = MakeTableView();
	RowView   row  = MakeRowView();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::MonStats, &view) == Result::Unsupported);
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, static_cast<TableId>(200), 0, &row) == Result::Unsupported);
}

GAMEDATA_TEST(GetTableFillsView) {
	Fixture   f;
	TableView view = MakeTableView();
	view.flags     = 0xdead;
	view.reserved  = 77;
	CHECK(f.service->getTable(f.ctx(), Bank::Rotw, TableId::Items, &view) == Result::Success);
	CHECK_EQ(view.structSize, D2RL::DataTables::TableViewSize);
	CHECK_EQ(view.flags, 0u);
	CHECK(view.tableId == TableId::Items);
	CHECK(view.bank == Bank::Rotw);
	CHECK_EQ(view.revision, 1u);
	CHECK(view.rows == f.game.rows.data());
	CHECK_EQ(view.rowCount, 3u);
	CHECK_EQ(view.rowSize, 8u);
	CHECK_EQ(view.reserved, 0u);
	CHECK(D2RL::DataTables::Rows<Row>(&view).size() == 3);

	// A required-size view gets only the required bytes; reserved is untouched.
	view            = MakeTableView();
	view.structSize = D2RL::DataTables::TableViewRequiredSize;
	view.reserved   = 77;
	CHECK(f.service->getTable(f.ctx(), Bank::Rotw, TableId::Items, &view) == Result::Success);
	CHECK_EQ(view.structSize, D2RL::DataTables::TableViewRequiredSize);
	CHECK_EQ(view.reserved, 77u);
	CHECK_EQ(view.rowCount, 3u);
	// A larger caller struct gets at most 0x30 bytes.
	struct Bigger {
		TableView view;
		uint64_t  tail;
	} bigger {};
	bigger.view.structSize = sizeof(Bigger);
	bigger.tail            = 5;
	CHECK(f.service->getTable(f.ctx(), Bank::Rotw, TableId::Items, &bigger.view) == Result::Success);
	CHECK_EQ(bigger.view.structSize, D2RL::DataTables::TableViewSize);
	CHECK_EQ(bigger.tail, 5u);
}

GAMEDATA_TEST(GetRow) {
	Fixture f;
	RowView row = MakeRowView();
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, TableId::PlayerClass, 2, &row) == Result::Success);
	CHECK(row.row == &f.game.rows[2]);
	CHECK_EQ(row.rowIndex, 2u);
	CHECK_EQ(row.rowSize, 8u);
	CHECK_EQ(row.revision, 1u);
	CHECK(row.tableId == TableId::PlayerClass);
	CHECK(row.bank == Bank::Lod);
	CHECK(D2RL::DataTables::AsRow<Row>(&row)->key16 == 300);
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, TableId::PlayerClass, 3, &row) == Result::NotFound);
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, TableId::States, 0, &row) == Result::NotFound);
}

GAMEDATA_TEST(FindRowById) {
	Fixture f;
	RowView row = MakeRowView();
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::PlayerClass, 1, &row) == Result::Unsupported);
	// Index ids.
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Items, 1, &row) == Result::Success);
	CHECK(row.row == &f.game.rows[1]);
	CHECK_EQ(row.rowIndex, 1u);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Items, 3, &row) == Result::NotFound);
	// u8, u16 and u32 keys.
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Levels, 3, &row) == Result::Success);
	CHECK_EQ(row.rowIndex, 2u);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Levels, 0x103, &row) == Result::NotFound);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Skills, 200, &row) == Result::Success);
	CHECK_EQ(row.rowIndex, 1u);
	CHECK(row.row == &f.game.rows[1]);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::ItemTypes, 0x43434343, &row) == Result::Success);
	CHECK_EQ(row.rowIndex, 2u);
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::ItemTypes, 7, &row) == Result::NotFound);
	// A u32 key that does not fit the row never matches.
	CHECK(f.service->findRowById(f.ctx(), Bank::Lod, TableId::Runes, 0, &row) == Result::NotFound);
}

GAMEDATA_TEST(FindRowByCode) {
	Fixture f;
	RowView row = MakeRowView();
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::Levels, 1, &row) == Result::Unsupported);
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::Items, D2RL::DataTables::MakeFourCC('B', 'B', 'B', 'B'),
	                               &row) == Result::Success);
	CHECK_EQ(row.rowIndex, 1u);
	CHECK(row.row == &f.game.rows[1]);
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::ItemTypes, 0x00c80002, &row) == Result::Success);
	CHECK_EQ(row.rowIndex, 1u);
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::Items, 0x12345678, &row) == Result::NotFound);
	CHECK(f.service->findRowByCode(f.ctx(), Bank::Lod, TableId::Runes, 0, &row) == Result::NotFound);
}

GAMEDATA_TEST(OwnerTeardown) {
	Fixture   f;
	auto&     other = f.host.AddOwner("tables.other");
	TableView view  = MakeTableView();
	f.host.Quiesce(*f.owner);
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::OwnerInactive);
	CHECK(f.service->getTable(&other.context, Bank::Lod, TableId::Items, &view) == Result::Success);
	f.host.Unload(*f.owner);
	RowView row = MakeRowView();
	CHECK(f.service->getRow(f.ctx(), Bank::Lod, TableId::Items, 0, &row) == Result::OwnerInactive);
	CHECK(f.service->getRow(&other.context, Bank::Lod, TableId::Items, 0, &row) == Result::Success);
	f.host.Unload(other);
	CHECK(f.service->findRowById(&other.context, Bank::Lod, TableId::Items, 0, &row) == Result::OwnerInactive);
}

GAMEDATA_TEST(UnboundAfterQueryIsUnavailable) {
	Fixture   f;
	TableView view = MakeTableView();
	f.host.Services().Unbind();
	CHECK(f.service->getTable(f.ctx(), Bank::Lod, TableId::Items, &view) == Result::Unavailable);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
