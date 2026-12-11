#include "data_family.h"

#include <openloader/core/game_symbols.h>

#include <array>
#include <cstring>
#include <iterator>

namespace openloader::core {

namespace {

constexpr const char* TableSetSymbol = "game.fn.get_data_tables";

using TableSetFn = const void* (*)(uint8_t bank);

// The values are gamedata::TableDescriptor::idKind; the tables that have a lookup are the ones the SDK names.
enum class IdKey : uint8_t { None = 0, RowIndex = 1, Byte = 2, Word = 3 };

struct TableName {
	const char* name;
	IdKey       id   = IdKey::None;
	bool        code = false;
};

// Indexed by D2RL::DataTables::TableId.
constexpr TableName Names[] = {
	{nullptr},
	{"player_class"},
	{"body_locs"},
	{"store_page"},
	{"elem_types"},
	{"hit_class"},
	{"mon_mode"},
	{"plr_mode"},
	{"act_code"},
	{"act_info"},
	{"skill_calc"},
	{"miss_calc"},
	{"skills", IdKey::Word},
	{"events"},
	{"comp_code"},
	{"mon_ai"},
	{"properties"},
	{"property_groups"},
	{"states"},
	{"hireling"},
	{"npc"},
	{"colors"},
	{"mon_stats"},
	{"mon_sounds"},
	{"mon_stats2"},
	{"mon_place"},
	{"mon_preset"},
	{"wandering_mon"},
	{"super_uniques"},
	{"missiles"},
	{"mon_lvl"},
	{"mon_seq"},
	{"skill_desc"},
	{"overlay"},
	{"char_stats"},
	{"item_stat_cost"},
	{"mon_equip"},
	{"mon_pet"},
	{"pet_type"},
	{"item_ui_categories"},
	{"runeword_ui_categories"},
	{"item_types", IdKey::RowIndex, true},
	{"sets"},
	{"set_items"},
	{"unique_items"},
	{"mon_prop"},
	{"mon_type"},
	{"mon_umod"},
	{"levels", IdKey::Word},
	{"level_groups"},
	{"level_defs"},
	{"lvl_prest"},
	{"experience"},
	{"difficulty_levels"},
	{"objects"},
	{"obj_group"},
	{"belts"},
	{"cube_main"},
	{"inventory"},
	{"items", IdKey::RowIndex, true},
	{"magic_affixes"},
	{"quality_items"},
	{"gems"},
	{"books"},
	{"low_quality_items"},
	{"item_ratio"},
	{"runes"},
	{"lvl_types"},
	{"lvl_warp"},
	{"lvl_maze"},
	{"unique_prefix"},
	{"unique_suffix"},
	{"unique_appellation"},
	{"shrines"},
	{"composit"},
	{"arm_type"},
	{"treasure_classes", IdKey::RowIndex},
};
static_assert(std::size(Names) == static_cast<size_t>(D2RL::DataTables::TableId::TreasureClasses) + 1);

struct TableLayout {
	bool                      backed = false; // false: the table's slot or row size is not bound, so the table is not served
	uint32_t                  slot   = 0; // qword index of the row pointer in a table set; the row count is the next qword
	gamedata::TableDescriptor shape;
};

using Layouts = std::array<TableLayout, std::size(Names)>;

class HostDataTableGame final : public gamedata::DataTableGame {
public:
	HostDataTableGame(TableSetFn tableSet, const Layouts& layouts) noexcept : tableSet_(tableSet), layouts_(layouts) {}

	[[nodiscard]] const void* BankTables(D2RL::DataTables::Bank bank) noexcept override {
		return tableSet_(static_cast<uint8_t>(bank));
	}

	[[nodiscard]] bool Describe(const void* tables, D2RL::DataTables::TableId tableId,
	                            gamedata::TableDescriptor& out) noexcept override {
		out           = {};
		const auto id = static_cast<size_t>(tableId);
		if (tables == nullptr || id == 0 || id >= layouts_.size()) {
			return false;
		}
		const TableLayout& layout = layouts_[id];
		if (!layout.backed) {
			return false;
		}
		const auto*        entry  = static_cast<const uint64_t*>(tables) + layout.slot;
		if ((entry[1] >> 32) != 0) {
			return false;
		}
		out          = layout.shape;
		out.rows     = reinterpret_cast<const void*>(static_cast<uintptr_t>(entry[0]));
		out.rowCount = static_cast<uint32_t>(entry[1]);
		return true;
	}

	[[nodiscard]] uint32_t ReadField(const void* address, uint32_t width) noexcept override {
		uint32_t value = 0;
		std::memcpy(&value, address, width <= sizeof(value) ? width : sizeof(value));
		return value;
	}

private:
	TableSetFn tableSet_;
	Layouts    layouts_;
};

}

std::unique_ptr<gamedata::DataTableGame> CreateDataTableGame(const GameSymbols* symbols, std::string& missing,
                                                             std::string& unbacked) {
	const auto tableSet = symbols != nullptr ? symbols->Fn<TableSetFn>(TableSetSymbol) : nullptr;
	if (tableSet == nullptr) {
		missing = TableSetSymbol;
		return nullptr;
	}
	Layouts layouts {};
	for (size_t id = 1; id < layouts.size(); ++id) {
		const TableName& table = Names[id];
		const auto       bind  = [&](const char* member, uint32_t& value, std::string* absent) {
			std::string name  = std::string("game.const.data_table.") + table.name + '.' + member;
			const auto  bound = symbols->Const(name.c_str());
			if (!bound) {
				if (absent != nullptr) {
					*absent = std::move(name);
				}
				return false;
			}
			value = static_cast<uint32_t>(*bound);
			return true;
		};
		TableLayout& layout = layouts[id];
		layout.shape.idKind = static_cast<uint8_t>(table.id);
		// The lookup keys are required for every table; a missing slot or row size only unbacks the one table.
		if ((table.id > IdKey::RowIndex && !bind("id_offset", layout.shape.idOffset, &missing)) ||
		    (table.code && !bind("code_offset", layout.shape.codeOffset, &missing))) {
			return nullptr;
		}
		layout.backed = bind("slot", layout.slot, nullptr) && bind("row_size", layout.shape.rowSize, nullptr);
		if (!layout.backed) {
			unbacked += (unbacked.empty() ? "" : ", ") + std::string(table.name);
		}
	}
	return std::make_unique<HostDataTableGame>(tableSet, layouts);
}

}
