#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/custom_tables.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::gamedata {

class GameDataServices;

// Game access for the CustomTable service: the game's file system.
class CustomTableGame {
public:
	virtual ~CustomTableGame() = default;
	// Reads a whole resource such as "data/global/excel/base/d2rloader/<id>/<name>.txt"
	// through the game's file system (mod folders first, then the archives).
	// False when the resource does not exist or cannot be read.
	[[nodiscard]] virtual bool ReadFile(const std::string& path, std::string& contents) noexcept = 0;
};

// One registered column as copied by registerTable.
struct CustomTableColumn {
	std::string                     name;
	D2RL::CustomTables::ColumnType type   = D2RL::CustomTables::ColumnType::Ascii;
	uint32_t                        offset = 0;
	uint32_t                        length = 0; // Ascii: full capacity including the NUL
};

struct CustomTableParseResult {
	bool                 ok       = false;
	const char*          reason   = nullptr; // reference validator wording when ok is false
	uint32_t             rowCount = 0;
	std::vector<uint8_t> rows;               // rowCount * rowSize bytes
};

// The strict TXT validator followed by the row build. Reason
// strings are the reference ones.
[[nodiscard]] CustomTableParseResult ParseCustomTableTxt(std::string_view text,
                                                         const std::vector<CustomTableColumn>& columns,
                                                         uint32_t rowSize);

// "data/global/excel/base/<relative>.txt" for Base, "data/global/excel/<relative>.txt" for Rotw.
[[nodiscard]] std::string CustomTableResourcePath(D2RL::CustomTables::TableBank bank, std::string_view relativePath);

class CustomTableProvider final : public core::ServiceProvider {
public:
	explicit CustomTableProvider(GameDataServices& services) noexcept;
	~CustomTableProvider() override;
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::CustomTable; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerCustomTables: Staged banks become Active.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	// QuiesceOwnerCustomTables: registered banks become Closing.
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	// FinalizeOwnerCustomTables: the owner's tables are erased.
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Service entry points.
	D2RL::CustomTables::Result RegisterTable(const D2RL::PluginContext* context,
	                                         const D2RL::CustomTables::TableRegistration* registration,
	                                         D2RL::CustomTables::TableHandle* handle) noexcept;
	D2RL::CustomTables::Result UnregisterTable(const D2RL::PluginContext* context,
	                                           D2RL::CustomTables::TableHandle handle) noexcept;
	D2RL::CustomTables::Result GetTableInfo(const D2RL::PluginContext* context, D2RL::CustomTables::TableHandle handle,
	                                        D2RL::CustomTables::TableBank bank,
	                                        D2RL::CustomTables::TableInfo* info) noexcept;
	D2RL::CustomTables::Result CopyRows(const D2RL::PluginContext* context, D2RL::CustomTables::TableHandle handle,
	                                    D2RL::CustomTables::TableBank bank, uint64_t expectedRevision, void* output,
	                                    uint64_t outputByteCount) noexcept;

	// Loads every registered bank that is not Staged or Closing
	// through the bound CustomTableGame and publishes a new revision per bank.
	// The game-data load path calls it after the game's own Excel tables load.
	void LoadTables() noexcept;

	[[nodiscard]] size_t TableCount() const;

private:
	struct Bank {
		D2RL::CustomTables::TableState           state    = D2RL::CustomTables::TableState::Unknown;
		uint64_t                                 revision = 0;
		uint32_t                                 rowCount = 0;
		std::shared_ptr<const std::vector<uint8_t>> rows;
	};
	struct Entry {
		core::OwnerKey                 owner;
		uint64_t                       handle  = 0;
		uint32_t                       flags   = 0;
		uint32_t                       banks   = 0;
		uint32_t                       rowSize = 0;
		D2RL::LoadScope                scope   = D2RL::LoadScope::Mod;
		std::string                    pluginId;
		std::string                    name;
		std::string                    path; // "d2rloader/<plugin-id>/<name>"
		std::vector<CustomTableColumn> columns;
		Bank                           base;
		Bank                           rotw;
		Bank*                          BankFor(D2RL::CustomTables::TableBank bank) noexcept;
	};

	D2RL::CustomTables::Result Insert(std::shared_ptr<Entry> entry, D2RL::CustomTables::TableHandle* handle);
	std::shared_ptr<Entry>     FindLocked(D2RL::CustomTables::TableHandle handle) const;

	GameDataServices&                   services_;
	std::mutex                          loadMutex_; //Held by loads and quiesce
	mutable std::mutex                  mutex_;     //The registry
	std::vector<std::shared_ptr<Entry>> tables_;
	uint64_t                            nextHandle_ = 1;
};

}
