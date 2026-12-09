#include <openloader/gamedata/custom_tables.h>
#include <openloader/gamedata/mpq_archive.h>

#include "gamedata_test_support.h"

#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;

namespace CT = D2RL::CustomTables;

namespace {

class FakeCustomTableGame final : public CustomTableGame {
public:
	std::map<std::string, std::string> files;
	std::vector<std::string>           reads;

	bool ReadFile(const std::string& path, std::string& contents) noexcept override {
		reads.push_back(path);
		const auto it = files.find(path);
		if (it == files.end()) {
			return false;
		}
		contents = it->second;
		return true;
	}
};

// name: Ascii[8] at 0, level: Byte at 8, cost: Word at 10, flags: Dword at 12.
struct Spec {
	std::vector<CT::ColumnDefinition> columns {
		{CT::ColumnDefinitionSize, 0, "name", CT::ColumnType::Ascii, 0, 8, 0},
		{CT::ColumnDefinitionSize, 0, "level", CT::ColumnType::Byte, 8, 0, 0},
		{CT::ColumnDefinitionSize, 0, "cost", CT::ColumnType::Word, 10, 0, 0},
		{CT::ColumnDefinitionSize, 0, "flags", CT::ColumnType::Dword, 12, 0, 0},
	};
	CT::TableRegistration registration {CT::TableRegistrationSize, 0, "charms", CT::TableBank::All, 16, nullptr, 4,
	                                    CT::ColumnDefinitionSize};

	CT::TableRegistration* Get() {
		registration.columns     = columns.data();
		registration.columnCount = static_cast<uint32_t>(columns.size());
		return &registration;
	}
};

std::vector<CustomTableColumn> ParserColumns() {
	return {
		{"name", CT::ColumnType::Ascii, 0, 8},
		{"level", CT::ColumnType::Byte, 8, 0},
		{"cost", CT::ColumnType::Word, 10, 0},
		{"flags", CT::ColumnType::Dword, 12, 0},
	};
}

constexpr const char* BasePath = "data/global/excel/base/d2rloader/test.owner/charms.txt";
constexpr const char* RotwPath = "data/global/excel/d2rloader/test.owner/charms.txt";
constexpr const char* GoodTxt  = "name\tlevel\textra\tcost\tflags\r\nsmall\t5\tx\t300\t65537\nbig\t\t\t\t1\n";

struct Fixture {
	TestHost            host;
	FakeCustomTableGame game;
	TestOwner*          owner = nullptr;

	explicit Fixture(bool publish = false, const std::string& id = "test.owner") {
		GameData data;
		data.customTables = &game;
		host.Bind(data);
		owner = &host.AddOwner(id, publish);
	}
	CustomTableProvider& Provider() { return host.Services().CustomTables(); }
	const D2RL::PluginContext* Ctx() const { return &owner->context; }
	CT::Result Register(Spec& spec, CT::TableHandle& handle) { return Provider().RegisterTable(Ctx(), spec.Get(), &handle); }
	CT::TableInfo Info(CT::TableHandle handle, CT::TableBank bank, CT::Result expected = CT::Result::Success) {
		CT::TableInfo info {};
		info.structSize = CT::TableInfoSize;
		CHECK(Provider().GetTableInfo(Ctx(), handle, bank, &info) == expected);
		return info;
	}
};

CT::Result RegisterWith(Fixture& f, Spec& spec) {
	CT::TableHandle handle = 77;
	const auto      result = f.Register(spec, handle);
	if (result != CT::Result::Success) {
		CHECK_EQ(handle, CT::InvalidHandle);
	}
	return result;
}

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::CustomTable, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(host.Services().CustomTables().Table() == nullptr);

	// The runtime alone is not enough; the game interface is required too.
	host.Bind(GameData {});
	CHECK(host.Services().CustomTables().Table() == nullptr);

	// Runtime and game interface together publish the table.
	FakeCustomTableGame game;
	GameData            data;
	data.customTables = &game;
	host.Bind(data);
	CHECK(host.Services().CustomTables().Table() != nullptr);
	host.Services().Unbind();
	CHECK(host.Services().CustomTables().Table() == nullptr);
}

GAMEDATA_TEST(QueryServiceReturnsTable) {
	Fixture f(true);
	const auto* service = f.host.Get<D2RL::CustomTableService>(*f.owner);
	CHECK(service != nullptr);
	CHECK_EQ(service->serviceSize, 40u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->registerTable != nullptr && service->unregisterTable != nullptr);
	CHECK(service->getTableInfo != nullptr && service->copyRows != nullptr);
	CHECK(D2RL::HasCustomTableServiceField(service, D2RL::CustomTableServiceRequiredSize));

	// The entry points reach the provider: the owner is published, so Busy.
	Spec            spec;
	CT::TableHandle handle = 0;
	CHECK(service->registerTable(f.Ctx(), spec.Get(), &handle) == CT::Result::Busy);
	CHECK(service->unregisterTable(f.Ctx(), 0) == CT::Result::InvalidArgument);
	CHECK(service->getTableInfo(f.Ctx(), 5, CT::TableBank::Base, nullptr) == CT::Result::InvalidArgument);
	CHECK(service->copyRows(f.Ctx(), 5, CT::TableBank::Base, 0, nullptr, 0) == CT::Result::InvalidArgument);
}

GAMEDATA_TEST(RegisterRejectsBadArguments) {
	Fixture f;
	Spec    spec;
	CHECK(f.Provider().RegisterTable(f.Ctx(), spec.Get(), nullptr) == CT::Result::InvalidArgument);
	CT::TableHandle handle = 9;
	CHECK(f.Provider().RegisterTable(f.Ctx(), nullptr, &handle) == CT::Result::InvalidArgument);
	CHECK_EQ(handle, CT::InvalidHandle);

	{ Spec s; s.registration.structSize = 36; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.registration.name = nullptr; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.Get(); s.registration.columns = nullptr;
	  CT::TableHandle h = 1; CHECK(f.Provider().RegisterTable(f.Ctx(), &s.registration, &h) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns.clear(); CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.registration.columnStride = 31; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	// Unsupported
	{ Spec s; s.registration.flags = 1; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.registration.banks = CT::TableBank::None; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.registration.banks = static_cast<CT::TableBank>(4); CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	// TooLarge
	{ Spec s; s.registration.columnStride = 0x1001; CHECK(RegisterWith(f, s) == CT::Result::TooLarge); }
	{ Spec s; const auto column = s.columns[1]; s.columns.resize(350, column); CHECK(RegisterWith(f, s) == CT::Result::TooLarge); }
	{ Spec s; s.registration.rowSize = 0; CHECK(RegisterWith(f, s) == CT::Result::TooLarge); }
	{ Spec s; s.registration.rowSize = 0x100001; CHECK(RegisterWith(f, s) == CT::Result::TooLarge); }
	// Names
	for (const char* name : {"Charms", "-charms", "", "char ms", "charms/x"}) {
		Spec s;
		s.registration.name = name;
		CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument);
	}
	{
		const std::string longName(65, 'a');
		Spec s; s.registration.name = longName.c_str();
		CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument);
	}
	CHECK_EQ(f.Provider().TableCount(), size_t {0});
}

GAMEDATA_TEST(RegisterRejectsBadColumns) {
	Fixture f;
	{ Spec s; s.columns[1].structSize = 31; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[1].name = nullptr; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[1].flags = 1; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.columns[1].reserved = 1; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.columns[1].name = ""; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[1].name = "lev\tel"; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[1].name = "NAME"; CHECK(RegisterWith(f, s) == CT::Result::Conflict); }
	{ Spec s; s.columns[0].length = 1; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.columns[1].length = 1; CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.columns[1].type = static_cast<CT::ColumnType>(9); CHECK(RegisterWith(f, s) == CT::Result::Unsupported); }
	{ Spec s; s.columns[3].offset = 13; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[0].length = 17; CHECK(RegisterWith(f, s) == CT::Result::InvalidArgument); }
	{ Spec s; s.columns[2].offset = 7; CHECK(RegisterWith(f, s) == CT::Result::Conflict); }
	// A larger stride is read at the stride.
	{
		struct Wide {
			CT::ColumnDefinition column;
			uint32_t             extra[4];
		};
		Wide wide[2] = {{{CT::ColumnDefinitionSize, 0, "name", CT::ColumnType::Ascii, 0, 8, 0}, {1, 2, 3, 4}},
		                {{CT::ColumnDefinitionSize, 0, "level", CT::ColumnType::Byte, 8, 0, 0}, {5, 6, 7, 8}}};
		CT::TableRegistration reg {CT::TableRegistrationSize, 0, "wide", CT::TableBank::Base, 16,
		                           &wide[0].column, 2, static_cast<uint32_t>(sizeof(Wide))};
		CT::TableHandle handle = 0;
		CHECK(f.Provider().RegisterTable(f.Ctx(), &reg, &handle) == CT::Result::Success);
	}
}

GAMEDATA_TEST(RegisterChecksOwnerState) {
	Fixture f;
	Spec    spec;
	D2RL::PluginContext stranger {};
	CT::TableHandle     handle = 3;
	CHECK(f.Provider().RegisterTable(&stranger, spec.Get(), &handle) == CT::Result::OwnerInactive);
	CHECK_EQ(handle, CT::InvalidHandle);

	CHECK(f.host.Publish(*f.owner));
	CHECK(RegisterWith(f, spec) == CT::Result::Busy);
	f.host.Quiesce(*f.owner);
	CHECK(RegisterWith(f, spec) == CT::Result::OwnerInactive);
}

GAMEDATA_TEST(RegisterChecksPluginId) {
	// The plugin id becomes a path segment and follows the name rules.
	Fixture upper(false, "Test.Owner");
	Spec    s;
	CHECK(RegisterWith(upper, s) == CT::Result::InvalidArgument);
}

GAMEDATA_TEST(RegisterAllocatesHandlesAndEnforcesLimits) {
	Fixture         f;
	Spec            spec;
	CT::TableHandle first = 0;
	CHECK(f.Register(spec, first) == CT::Result::Success);
	CHECK_EQ(first, CT::TableHandle {1});
	CT::TableHandle again = 0;
	CHECK(f.Register(spec, again) == CT::Result::Conflict);
	CHECK_EQ(again, CT::InvalidHandle);

	// The caller's memory is copied: changing it afterwards changes nothing.
	spec.columns[0].name = "changed";
	CHECK_EQ(f.Info(first, CT::TableBank::Base).rowSize, 16u);

	std::vector<std::string> names;
	for (int i = 0; i < 63; ++i) {
		names.push_back("t" + std::to_string(i));
	}
	CT::TableHandle last = 0;
	for (const auto& name : names) {
		Spec s;
		s.registration.name = name.c_str();
		CHECK(f.Register(s, last) == CT::Result::Success);
	}
	CHECK_EQ(last, CT::TableHandle {64});
	Spec over;
	over.registration.name = "over";
	CHECK(RegisterWith(f, over) == CT::Result::TooLarge);
	CHECK_EQ(f.Provider().TableCount(), size_t {64});
}

GAMEDATA_TEST(TableInfoReportsStatesAndValidates) {
	Fixture         f;
	Spec            spec;
	spec.registration.banks = CT::TableBank::Base;
	CT::TableHandle handle  = 0;
	CHECK(f.Register(spec, handle) == CT::Result::Success);

	auto info = f.Info(handle, CT::TableBank::Base);
	CHECK_EQ(info.structSize, CT::TableInfoSize);
	CHECK_EQ(info.handle, handle);
	CHECK_EQ(info.ownerGeneration, f.owner->key.generation);
	CHECK(info.state == CT::TableState::Staged);
	CHECK(info.bank == CT::TableBank::Base);
	CHECK_EQ(info.revision, uint64_t {0});
	CHECK_EQ(info.rowSize, 16u);
	CHECK_EQ(info.byteCount, uint64_t {0});

	f.Info(handle, CT::TableBank::Rotw, CT::Result::NotFound);
	f.Info(handle, CT::TableBank::All, CT::Result::InvalidArgument);
	f.Info(CT::InvalidHandle, CT::TableBank::Base, CT::Result::InvalidArgument);
	f.Info(99, CT::TableBank::Base, CT::Result::NotFound);
	CHECK(f.Provider().GetTableInfo(f.Ctx(), handle, CT::TableBank::Base, nullptr) == CT::Result::InvalidArgument);
	CT::TableInfo small {};
	small.structSize = 55;
	CHECK(f.Provider().GetTableInfo(f.Ctx(), handle, CT::TableBank::Base, &small) == CT::Result::InvalidArgument);

	// A v1-minimum caller gets 56 bytes; the reserved field is not written.
	CT::TableInfo exact {};
	exact.structSize = CT::TableInfoRequiredSize;
	exact.reserved   = 0xabcdef;
	CHECK(f.Provider().GetTableInfo(f.Ctx(), handle, CT::TableBank::Base, &exact) == CT::Result::Success);
	CHECK_EQ(exact.structSize, CT::TableInfoRequiredSize);
	CHECK_EQ(exact.reserved, uint64_t {0xabcdef});

	CHECK(f.host.Publish(*f.owner));
	CHECK(f.Info(handle, CT::TableBank::Base).state == CT::TableState::Active);

	auto& other = f.host.AddOwner("other.owner");
	CT::TableInfo foreign {};
	foreign.structSize = CT::TableInfoSize;
	CHECK(f.Provider().GetTableInfo(&other.context, handle, CT::TableBank::Base, &foreign) == CT::Result::OwnerMismatch);
	D2RL::PluginContext stranger {};
	CHECK(f.Provider().GetTableInfo(&stranger, handle, CT::TableBank::Base, &foreign) == CT::Result::OwnerInactive);
}

GAMEDATA_TEST(LoadPublishesRevisionsAndRows) {
	Fixture f;
	f.game.files[BasePath] = GoodTxt;
	Spec            spec;
	CT::TableHandle handle = 0;
	CHECK(f.Register(spec, handle) == CT::Result::Success);

	// Staged banks are not loaded.
	f.Provider().LoadTables();
	CHECK(f.game.reads.empty());
	CHECK(f.host.Publish(*f.owner));

	f.Provider().LoadTables();
	CHECK_EQ(f.game.reads.size(), size_t {2});
	CHECK_EQ(f.game.reads[0], std::string(BasePath));
	CHECK_EQ(f.game.reads[1], std::string(RotwPath));

	auto base = f.Info(handle, CT::TableBank::Base);
	CHECK(base.state == CT::TableState::Ready);
	CHECK_EQ(base.revision, uint64_t {1});
	CHECK_EQ(base.rowCount, 2u);
	CHECK_EQ(base.byteCount, uint64_t {32});
	CHECK(f.host.log.Contains("Custom table ready: d2rloader/test.owner/charms (Base, 2 rows x 16 bytes, revision 1)."));

	auto rotw = f.Info(handle, CT::TableBank::Rotw);
	CHECK(rotw.state == CT::TableState::Failed);
	CHECK_EQ(rotw.revision, uint64_t {1});
	CHECK_EQ(rotw.rowCount, 0u);
	CHECK(f.host.log.Contains("Custom Excel table was not loaded: " + std::string(RotwPath)
	                          + " (reason=the matching source TXT is unavailable)."));
	CHECK(f.host.log.Contains("Custom table failed to load: d2rloader/test.owner/charms (RotW, revision 1)."));

	uint8_t rows[32] {};
	CHECK(f.Provider().CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, sizeof(rows)) == CT::Result::Success);
	CHECK(std::memcmp(rows, "small\0\0\0", 8) == 0);
	CHECK_EQ(rows[8], uint8_t {5});
	CHECK_EQ(rows[10] | (rows[11] << 8), 300);
	CHECK_EQ(rows[12] | (rows[13] << 8) | (rows[14] << 16) | (rows[15] << 24), 65537);
	CHECK(std::memcmp(rows + 16, "big\0\0\0\0\0", 8) == 0);
	CHECK_EQ(rows[24], uint8_t {0});
	CHECK_EQ(rows[28], uint8_t {1});

	// A reload publishes the next revision; the old one is stale.
	f.game.files[BasePath] = "name\tlevel\tcost\tflags\none\t1\t2\t3\n";
	f.Provider().LoadTables();
	base = f.Info(handle, CT::TableBank::Base);
	CHECK_EQ(base.revision, uint64_t {2});
	CHECK_EQ(base.rowCount, 1u);
	CHECK(f.Provider().CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, sizeof(rows)) == CT::Result::StaleRevision);
	CHECK(f.Provider().CopyRows(f.Ctx(), handle, CT::TableBank::Base, 2, rows, sizeof(rows)) == CT::Result::Success);
	CHECK(std::memcmp(rows, "one\0", 4) == 0);
}

GAMEDATA_TEST(CopyRowsResultCodes) {
	Fixture f;
	f.game.files[BasePath] = GoodTxt;
	f.game.files[RotwPath] = "name\tlevel\tcost\tflags\n"; // header only: a valid empty table
	Spec            spec;
	CT::TableHandle handle = 0;
	CHECK(f.Register(spec, handle) == CT::Result::Success);
	uint8_t rows[32] {};
	auto&   p = f.Provider();

	CHECK(p.CopyRows(f.Ctx(), CT::InvalidHandle, CT::TableBank::Base, 1, rows, 32) == CT::Result::InvalidArgument);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 0, rows, 32) == CT::Result::InvalidArgument);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::All, 1, rows, 32) == CT::Result::InvalidArgument);
	CHECK(p.CopyRows(f.Ctx(), 42, CT::TableBank::Base, 1, rows, 32) == CT::Result::NotFound);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::Busy); // Staged
	CHECK(f.host.Publish(*f.owner));
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::Busy); // Active
	p.LoadTables();

	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, 31) == CT::Result::BufferTooSmall);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, nullptr, 32) == CT::Result::InvalidArgument);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 7, rows, 32) == CT::Result::StaleRevision);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::Success);

	const auto rotw = f.Info(handle, CT::TableBank::Rotw);
	CHECK(rotw.state == CT::TableState::Ready);
	CHECK_EQ(rotw.rowCount, 0u);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Rotw, 1, nullptr, 0) == CT::Result::Success);

	auto& other = f.host.AddOwner("other.owner");
	CHECK(p.CopyRows(&other.context, handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::OwnerMismatch);
	D2RL::PluginContext stranger {};
	CHECK(p.CopyRows(&stranger, handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::OwnerInactive);

	// A failed bank answers Unavailable.
	f.game.files.erase(BasePath);
	p.LoadTables();
	CHECK(f.Info(handle, CT::TableBank::Base).state == CT::TableState::Failed);
	CHECK(p.CopyRows(f.Ctx(), handle, CT::TableBank::Base, 2, rows, 32) == CT::Result::Unavailable);
}

GAMEDATA_TEST(CopyRowsOutsideMaskIsNotFound) {
	uint8_t         rows[32] {};
	Fixture         g;
	Spec            baseOnly;
	baseOnly.registration.banks = CT::TableBank::Base;
	CT::TableHandle h           = 0;
	CHECK(g.Register(baseOnly, h) == CT::Result::Success);
	CHECK(g.Provider().CopyRows(g.Ctx(), h, CT::TableBank::Rotw, 1, rows, 32) == CT::Result::NotFound);
}

GAMEDATA_TEST(UnregisterResultCodes) {
	Fixture         f;
	Spec            spec;
	CT::TableHandle handle = 0;
	CHECK(f.Register(spec, handle) == CT::Result::Success);
	auto& p = f.Provider();
	CHECK(p.UnregisterTable(f.Ctx(), CT::InvalidHandle) == CT::Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(p.UnregisterTable(&stranger, handle) == CT::Result::OwnerInactive);
	CHECK(p.UnregisterTable(f.Ctx(), 55) == CT::Result::NotFound);
	auto& other = f.host.AddOwner("other.owner");
	CHECK(p.UnregisterTable(&other.context, handle) == CT::Result::OwnerMismatch);
	CHECK(p.UnregisterTable(f.Ctx(), handle) == CT::Result::Success);
	CHECK(p.UnregisterTable(f.Ctx(), handle) == CT::Result::NotFound);
	f.Info(handle, CT::TableBank::Base, CT::Result::NotFound);

	// The name is free again and the next handle is fresh.
	CT::TableHandle next = 0;
	CHECK(f.Register(spec, next) == CT::Result::Success);
	CHECK_EQ(next, CT::TableHandle {2});
}

GAMEDATA_TEST(QuiesceClosesAndFinalizeErases) {
	Fixture f;
	f.game.files[BasePath] = GoodTxt;
	Spec            spec;
	spec.registration.banks = CT::TableBank::Base;
	CT::TableHandle handle  = 0;
	CHECK(f.Register(spec, handle) == CT::Result::Success);
	CHECK(f.host.Publish(*f.owner));
	f.Provider().LoadTables();
	CHECK(f.Info(handle, CT::TableBank::Base).state == CT::TableState::Ready);

	f.host.Quiesce(*f.owner);
	const auto closed = f.Info(handle, CT::TableBank::Base);
	CHECK(closed.state == CT::TableState::Closing);
	CHECK_EQ(f.Provider().TableCount(), size_t {1});
	uint8_t rows[32] {};
	CHECK(f.Provider().CopyRows(f.Ctx(), handle, CT::TableBank::Base, 1, rows, 32) == CT::Result::Busy);

	// Closing banks are not reloaded.
	f.game.reads.clear();
	f.Provider().LoadTables();
	CHECK(f.game.reads.empty());

	f.host.Unload(*f.owner);
	CHECK_EQ(f.Provider().TableCount(), size_t {0});
	f.Info(handle, CT::TableBank::Base, CT::Result::OwnerInactive);
}

GAMEDATA_TEST(ResourcePaths) {
	CHECK_EQ(CustomTableResourcePath(CT::TableBank::Base, "d2rloader/a/b"), std::string("data/global/excel/base/d2rloader/a/b.txt"));
	CHECK_EQ(CustomTableResourcePath(CT::TableBank::Rotw, "d2rloader/a/b"), std::string("data/global/excel/d2rloader/a/b.txt"));
}

GAMEDATA_TEST(ParserRejectsWithReferenceReasons) {
	const auto columns = ParserColumns();
	const struct {
		const char* text;
		const char* reason;
	} cases[] = {
		{"", "the matching source TXT is unavailable"},
		{"name\tlevel\tcost\tflags", "the source TXT does not end with a line feed"},
		{"\n", "the source TXT header is missing"},
		{"\r\n", "the source TXT header is missing"},
		{"name\t\tlevel\tcost\tflags\n", "the source TXT header contains an invalid column name"},
		{"name\tlev\x01\tcost\tflags\n", "the source TXT header contains an invalid column name"},
		{"name\tlevel\tcost\tflags\tNAME\n", "the source TXT header contains a duplicate column"},
		{"name\tlevel\tcost\n", "the source TXT header is missing a registered column"},
		{"name\tlevel\tcost\tflags\n\n", "the source TXT contains a blank or malformed row"},
		{"name\tlevel\tcost\tflags\na\t1\t2\t3\t4\n", "a source TXT row has too many cells"},
		{"name\tlevel\tcost\tflags\na\t1\t2\n", "a source TXT row has too few cells"},
		{"name\tlevel\tcost\tflags\n\t\t\t\n", "the source TXT contains an empty data row"},
		{"name\tlevel\tcost\tflags\nabcdefgh\t1\t2\t3\n", "a source TXT cell is invalid or does not fit its registered column"},
		{"name\tlevel\tcost\tflags\na\t256\t2\t3\n", "a source TXT cell is invalid or does not fit its registered column"},
		{"name\tlevel\tcost\tflags\na\t1\t65536\t3\n", "a source TXT cell is invalid or does not fit its registered column"},
		{"name\tlevel\tcost\tflags\na\t1\t2\t4294967296\n", "a source TXT cell is invalid or does not fit its registered column"},
		{"name\tlevel\tcost\tflags\na\t-1\t2\t3\n", "a source TXT cell is invalid or does not fit its registered column"},
		{"name\tlevel\tcost\tflags\na\t1\t2\t3\textra\x7f\n", "a source TXT row has too many cells"},
		{"name\tlevel\tcost\tflags\tx\na\t1\t2\t3\t\x7f\n", "a source TXT cell is invalid or does not fit its registered column"},
	};
	for (const auto& c : cases) {
		const auto result = ParseCustomTableTxt(c.text, columns, 16);
		CHECK(!result.ok);
		CHECK(result.reason != nullptr);
		CHECK_EQ(std::string(result.reason), std::string(c.reason));
	}
	static const char nulText[] = "name\tlevel\tcost\tflags\na\0\t1\t2\t3\n";
	const std::string withNul(nulText, sizeof(nulText) - 1);
	CHECK_EQ(std::string(ParseCustomTableTxt(withNul, columns, 16).reason), std::string("the source TXT contains an embedded NUL byte"));

	std::vector<CustomTableColumn> tooMany(350, CustomTableColumn {"c", CT::ColumnType::Byte, 0, 0});
	CHECK_EQ(std::string(ParseCustomTableTxt("a\n", tooMany, 16).reason), std::string("the registered table has too many columns"));

	std::string wide;
	for (int i = 0; i < 349; ++i) {
		wide += "c" + std::to_string(i) + "\t";
	}
	wide += "last\n";
	CHECK_EQ(std::string(ParseCustomTableTxt(wide, {}, 16).reason), std::string("the source TXT header has too many columns"));

	CHECK_EQ(std::string(ParseCustomTableTxt("name\tlevel\tcost\tflags\na\t1\t2\t3\n", columns, 0).reason),
	         std::string("the compiled row snapshot would be too large"));
}

GAMEDATA_TEST(ParserAcceptsStrictTxt) {
	const auto columns = ParserColumns();
	const auto empty   = ParseCustomTableTxt("flags\tcost\tlevel\tname\n", columns, 16);
	CHECK(empty.ok);
	CHECK_EQ(empty.rowCount, 0u);
	CHECK(empty.rows.empty());

	const auto parsed = ParseCustomTableTxt("FLAGS\tName\tunused\tcost\tlevel\r\n7\tabcdefg\tzz\t\t255\r\n", columns, 16);
	CHECK(parsed.ok);
	CHECK_EQ(parsed.rowCount, 1u);
	CHECK_EQ(parsed.rows.size(), size_t {16});
	CHECK(std::memcmp(parsed.rows.data(), "abcdefg\0", 8) == 0);
	CHECK_EQ(parsed.rows[8], uint8_t {255});
	CHECK_EQ(parsed.rows[10], uint8_t {0});
	CHECK_EQ(parsed.rows[12], uint8_t {7});

	// 348 header columns plus one more is the reference maximum of 349.
	std::string wide;
	for (int i = 0; i < 348; ++i) {
		wide += "c" + std::to_string(i) + "\t";
	}
	wide += "last\n";
	CHECK(ParseCustomTableTxt(wide, {}, 16).ok);
}

namespace mpq_vectors {
const uint8_t FixedStream[] = {
	0x78, 0xda, 0xcb, 0x4b, 0xcc, 0x4d, 0xe5, 0x2c, 0x4b, 0xcc, 0x29, 0x4d, 0xe5, 0x4a, 0xcc, 0x29, 0xc8, 0x48, 0xe4, 0x34, 0xe7, 0x02, 0x00, 0x43,
	0xa2, 0x06, 0x22,
};
const uint8_t StoredStream[] = {
	0x78, 0x01, 0x01, 0x0c, 0x00, 0xf3, 0xff, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x1f, 0x80, 0x04, 0xbd,
};
}

GAMEDATA_TEST(MpqInflate) {
	std::string out;
	CHECK(InflateZlib(mpq_vectors::FixedStream, sizeof(mpq_vectors::FixedStream), 19, out));
	CHECK(out == "name\tvalue\nalpha\t7\n");
	CHECK(InflateZlib(mpq_vectors::StoredStream, sizeof(mpq_vectors::StoredStream), 12, out));
	CHECK(out == "stored block");
	// A different expected length, a bad header and a truncated stream fail.
	CHECK(!InflateZlib(mpq_vectors::FixedStream, sizeof(mpq_vectors::FixedStream), 18, out));
	CHECK(!InflateZlib(mpq_vectors::FixedStream + 1, sizeof(mpq_vectors::FixedStream) - 1, 19, out));
	CHECK(!InflateZlib(mpq_vectors::FixedStream, 8, 19, out));
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
