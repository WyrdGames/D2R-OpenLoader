#include <openloader/gamedata/data_tables.h>

#include <openloader/core/core.h>
#include <openloader/gamedata/gamedata.h>

#include <algorithm>
#include <cstring>

namespace openloader::gamedata {

using D2RL::DataTables::Bank;
using D2RL::DataTables::Result;
using D2RL::DataTables::RowView;
using D2RL::DataTables::TableId;
using D2RL::DataTables::TableView;

// ---------------------------------------------------------------------------
// Table-load state.

void TableLoadState::BeginLoad() noexcept {
	std::lock_guard lock(mutex_);
	thread_ = std::this_thread::get_id();
	loaded_ = false;
}

uint64_t TableLoadState::EndLoad() noexcept {
	std::lock_guard lock(mutex_);
	thread_ = std::this_thread::get_id();
	++revision_;
	loaded_ = true;
	return revision_;
}

uint64_t TableLoadState::LoadedRevision() const noexcept {
	std::lock_guard lock(mutex_);
	return loaded_ && revision_ != 0 ? revision_ : 0;
}

bool TableLoadState::OnLoadThread() const noexcept {
	std::lock_guard lock(mutex_);
	return loaded_ && thread_ == std::this_thread::get_id();
}

// ---------------------------------------------------------------------------
// Row searches.

bool FindRowByIdIn(DataTableGame& game, const TableDescriptor& table, uint32_t id, uint32_t& rowIndex,
                   const void*& row) noexcept {
	rowIndex = 0;
	row      = nullptr;
	const auto* rows = static_cast<const uint8_t*>(table.rows);
	if (table.idKind == 0) {
		return false;
	}
	if (table.idKind == 1) {
		// The id is the row index.
		if (id < table.rowCount && rows != nullptr && table.rowSize != 0) {
			row      = rows + static_cast<size_t>(table.rowSize) * id;
			rowIndex = id;
			return true;
		}
		return false;
	}
	if (table.rowCount == 0 || table.idKind > 4 || rows == nullptr || table.rowSize == 0 ||
	    table.idOffset == 0xffffffff || table.rowSize <= table.idOffset) {
		return false;
	}
	// Kinds 2, 3 and 4 are u8, u16 and u32 keys; the key must lie inside the row.
	const uint32_t width = table.idKind == 2 ? 1u : table.idKind == 3 ? 2u : 4u;
	if (static_cast<uint64_t>(table.idOffset) + width > table.rowSize) {
		return false;
	}
	for (uint32_t index = 0; index < table.rowCount; ++index) {
		const uint8_t* candidate = rows + static_cast<size_t>(table.rowSize) * index;
		if (game.ReadField(candidate + table.idOffset, width) == id) {
			row      = candidate;
			rowIndex = index;
			return true;
		}
	}
	return false;
}

bool FindRowByCodeIn(DataTableGame& game, const TableDescriptor& table, uint32_t code, uint32_t& rowIndex,
                     const void*& row) noexcept {
	rowIndex = 0;
	row      = nullptr;
	const auto* rows = static_cast<const uint8_t*>(table.rows);
	if (table.codeOffset == 0xffffffff || table.rowSize < 4 || table.codeOffset > table.rowSize - 4 ||
	    table.rowCount == 0 || rows == nullptr) {
		return false;
	}
	for (uint32_t index = 0; index < table.rowCount; ++index) {
		const uint8_t* candidate = rows + static_cast<size_t>(table.rowSize) * index;
		if (game.ReadField(candidate + table.codeOffset, 4) == code) {
			row      = candidate;
			rowIndex = index;
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// Service callbacks.

DataTableProvider::DataTableProvider(GameDataServices& services) noexcept : services_(services) {}

Result DataTableProvider::Run(Lookup lookup, const D2RL::PluginContext* context, Bank bank, TableId tableId,
                              uint32_t key, void* view) noexcept {
	// Every lookup: a zero table id, null context or view, or a view smaller
	// than the required size (0x28) is InvalidArgument.
	if (tableId == TableId::Unknown || context == nullptr || view == nullptr) {
		return Result::InvalidArgument;
	}
	const uint32_t structSize = *static_cast<const uint32_t*>(view);
	if (structSize < D2RL::DataTables::TableViewRequiredSize) {
		return Result::InvalidArgument;
	}

	core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	// (int)bank - 4 > as unsigned: banks 1..3 only.
	const auto bankValue = static_cast<uint32_t>(bank);
	if (bankValue < 1 || bankValue > 3) {
		return Result::InvalidArgument;
	}
	const uint64_t revision = loadState_.LoadedRevision();
	if (revision == 0) {
		return Result::Unavailable;
	}
	if (!loadState_.OnLoadThread()) {
		return Result::Busy;
	}
	DataTableGame* game = services_.Game().dataTables;
	if (game == nullptr) {
		return Result::Unavailable;
	}
	const void* tables = game->BankTables(bank);
	if (tables == nullptr) {
		return Result::Unavailable;
	}
	TableDescriptor table;
	if (!game->Describe(tables, tableId, table)) {
		return Result::Unsupported;
	}

	const size_t copySize = std::min<size_t>(structSize, sizeof(TableView));
	if (lookup == Lookup::Table) {
		TableView out {};
		out.structSize = static_cast<uint32_t>(copySize);
		out.flags      = 0;
		out.tableId    = tableId;
		out.bank       = bank;
		out.revision   = revision;
		out.rows       = table.rows;
		out.rowCount   = table.rowCount;
		out.rowSize    = table.rowSize;
		out.reserved   = 0;
		std::memcpy(view, &out, copySize);
		return Result::Success;
	}

	uint32_t    rowIndex = 0;
	const void* row      = nullptr;
	switch (lookup) {
	case Lookup::Row:
		if (key >= table.rowCount || table.rows == nullptr || table.rowSize == 0) {
			return Result::NotFound;
		}
		rowIndex = key;
		row      = static_cast<const uint8_t*>(table.rows) + static_cast<size_t>(key) * table.rowSize;
		break;
	case Lookup::Id:
		if (table.idKind == 0) {
			return Result::Unsupported;
		}
		if (!FindRowByIdIn(*game, table, key, rowIndex, row)) {
			return Result::NotFound;
		}
		break;
	case Lookup::Code:
		if (table.codeOffset == 0xffffffff) {
			return Result::Unsupported;
		}
		if (!FindRowByCodeIn(*game, table, key, rowIndex, row)) {
			return Result::NotFound;
		}
		break;
	case Lookup::Table:
		break;
	}

	RowView out {};
	out.structSize = static_cast<uint32_t>(copySize);
	out.flags      = 0;
	out.tableId    = tableId;
	out.bank       = bank;
	out.revision   = revision;
	out.row        = row;
	out.rowIndex   = rowIndex;
	out.rowSize    = table.rowSize;
	out.reserved   = 0;
	std::memcpy(view, &out, copySize);
	return Result::Success;
}

Result DataTableProvider::GetTable(const D2RL::PluginContext* context, Bank bank, TableId tableId,
                                   TableView* view) noexcept {
	return Run(Lookup::Table, context, bank, tableId, 0, view);
}

Result DataTableProvider::GetRow(const D2RL::PluginContext* context, Bank bank, TableId tableId, uint32_t rowIndex,
                                 RowView* view) noexcept {
	return Run(Lookup::Row, context, bank, tableId, rowIndex, view);
}

Result DataTableProvider::FindRowById(const D2RL::PluginContext* context, Bank bank, TableId tableId, uint32_t id,
                                      RowView* view) noexcept {
	return Run(Lookup::Id, context, bank, tableId, id, view);
}

Result DataTableProvider::FindRowByCode(const D2RL::PluginContext* context, Bank bank, TableId tableId,
                                        uint32_t code, RowView* view) noexcept {
	return Run(Lookup::Code, context, bank, tableId, code, view);
}

namespace {

DataTableProvider* ActiveProvider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->DataTables() : nullptr;
}

// Slot trampolines.
Result __cdecl GetTableThunk(const D2RL::PluginContext* context, Bank bank, TableId tableId, TableView* view) noexcept {
	DataTableProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->GetTable(context, bank, tableId, view) : Result::Unavailable;
}

Result __cdecl GetRowThunk(const D2RL::PluginContext* context, Bank bank, TableId tableId, uint32_t rowIndex,
                           RowView* view) noexcept {
	DataTableProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->GetRow(context, bank, tableId, rowIndex, view) : Result::Unavailable;
}

Result __cdecl FindRowByIdThunk(const D2RL::PluginContext* context, Bank bank, TableId tableId, uint32_t id,
                                RowView* view) noexcept {
	DataTableProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->FindRowById(context, bank, tableId, id, view) : Result::Unavailable;
}

Result __cdecl FindRowByCodeThunk(const D2RL::PluginContext* context, Bank bank, TableId tableId, uint32_t code,
                                  RowView* view) noexcept {
	DataTableProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->FindRowByCode(context, bank, tableId, code, view) : Result::Unavailable;
}

// Static service table: size 0x28, version 1, slots at
// 0x08 getTable, 0x10 getRow, 0x18 findRowById, 0x20 findRowByCode.
constexpr D2RL::DataTableService kTable {
	D2RL::DataTableServiceSize, D2RL::DataTableService::AbiVersion, &GetTableThunk, &GetRowThunk, &FindRowByIdThunk,
	&FindRowByCodeThunk,
};
static_assert(D2RL::DataTableServiceSize == 0x28);

}

const void* DataTableProvider::Table() const noexcept {
	const GameData game = services_.Game();
	return game.runtime != nullptr && game.dataTables != nullptr ? &kTable : nullptr;
}

}
