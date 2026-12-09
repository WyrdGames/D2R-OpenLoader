#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/data_tables.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace openloader::gamedata {

class GameDataServices;

// What builds for one table of a bank: the compiled rows and how
// rows are found by id and by code.
// idKind 0: no id lookup; 1: the id is the row index; 2/3/4: a u8/u16/u32
// key at idOffset. codeOffset is a u32 code field, 0xffffffff when the table
// has no code lookup.
struct TableDescriptor {
	const void* rows       = nullptr;
	uint32_t    rowCount   = 0;
	uint32_t    rowSize    = 0;
	uint8_t     idKind     = 0;
	uint32_t    idOffset   = 0xffffffff;
	uint32_t    codeOffset = 0xffffffff;
};

// Game access for the DataTable service.
class DataTableGame {
public:
	virtual ~DataTableGame() = default;
	// The table set of a bank (Classic 1, Lod 2, Rotw 3).
	// Null when the game has not loaded it.
	[[nodiscard]] virtual const void* BankTables(D2RL::DataTables::Bank bank) noexcept = 0;
	// The descriptor of tableId inside a table set. False for a
	// table id the layout does not know, or a row count that does not fit 32 bits.
	[[nodiscard]] virtual bool Describe(const void* tables, D2RL::DataTables::TableId tableId,
	                                    TableDescriptor& out) noexcept = 0;
	// Reads a 1, 2 or 4 byte unsigned field of a row.
	[[nodiscard]] virtual uint32_t ReadField(const void* address, uint32_t width) noexcept = 0;
};

// Table-load state kept beside the lifecycle events: load thread, loaded flag,
// revision. Whoever observes the game's table load reports it here.
class TableLoadState {
public:
	// A table load starts on this thread; views become unavailable.
	void BeginLoad() noexcept;
	// (state part): the load finished on this thread. Returns the
	// new revision, which DataTablesLoadedEvent carries.
	uint64_t EndLoad() noexcept;
	// Revision of the loaded tables, 0 while none are loaded (DataTable reads
	// under the mutex).
	[[nodiscard]] uint64_t LoadedRevision() const noexcept;
	// True on the thread that finished the last load while loaded.
	[[nodiscard]] bool OnLoadThread() const noexcept;

private:
	mutable std::mutex mutex_;
	std::thread::id    thread_;
	bool               loaded_   = false;
	uint64_t           revision_ = 0;
};

class DataTableProvider final : public core::ServiceProvider {
public:
	explicit DataTableProvider(GameDataServices& services) noexcept;
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::DataTable; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	[[nodiscard]] TableLoadState& LoadState() noexcept { return loadState_; }

	// The table callbacks.
	D2RL::DataTables::Result GetTable(const D2RL::PluginContext* context, D2RL::DataTables::Bank bank,
	                                  D2RL::DataTables::TableId tableId, D2RL::DataTables::TableView* view) noexcept;
	D2RL::DataTables::Result GetRow(const D2RL::PluginContext* context, D2RL::DataTables::Bank bank,
	                                D2RL::DataTables::TableId tableId, uint32_t rowIndex,
	                                D2RL::DataTables::RowView* view) noexcept;
	D2RL::DataTables::Result FindRowById(const D2RL::PluginContext* context, D2RL::DataTables::Bank bank,
	                                     D2RL::DataTables::TableId tableId, uint32_t id,
	                                     D2RL::DataTables::RowView* view) noexcept;
	D2RL::DataTables::Result FindRowByCode(const D2RL::PluginContext* context, D2RL::DataTables::Bank bank,
	                                       D2RL::DataTables::TableId tableId, uint32_t code,
	                                       D2RL::DataTables::RowView* view) noexcept;

private:
	enum class Lookup { Table, Row, Id, Code };
	D2RL::DataTables::Result Run(Lookup lookup, const D2RL::PluginContext* context, D2RL::DataTables::Bank bank,
	                             D2RL::DataTables::TableId tableId, uint32_t key, void* view) noexcept;

	GameDataServices& services_;
	TableLoadState    loadState_;
};

// The row whose id equals id, by the descriptor's id kind.
[[nodiscard]] bool FindRowByIdIn(DataTableGame& game, const TableDescriptor& table, uint32_t id, uint32_t& rowIndex,
                                 const void*& row) noexcept;
// The code search of (same as).
[[nodiscard]] bool FindRowByCodeIn(DataTableGame& game, const TableDescriptor& table, uint32_t code,
                                   uint32_t& rowIndex, const void*& row) noexcept;

}
