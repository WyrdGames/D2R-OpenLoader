#include "game_rule_game.h"

#include <openloader/gamedata/items.h>

#include <algorithm>

namespace openloader::core {

using game_access::Call;
using game_access::Read;
using game_access::Resolver;
using game_access::TryCall;
using game_access::TryRead;
using gamedata::CubeRecipeFacts;
using gamedata::CubeSocketInput;
using gamedata::CubeSocketOutput;
using gamedata::GameRead;
using gamedata::ItemRowFacts;
using gamedata::ItemTypeSocketFacts;
using gamedata::SkillRuleFacts;
using gamedata::SocketItemFacts;

SocketRuleAdapter::SocketRuleAdapter(Resolver& r)
	: dataTables_(r.Fn<game_access::DataTablesFn>("game.fn.get_data_tables")),
	  unitKind_(r.Field("game.field.unit.kind")),
	  unitDataSet_(r.Field("game.field.unit.data_set")),
	  kindItem_(r.Const("game.const.unit_kind_item")),
	  itemIsType_(r.Fn<game_access::ItemIndexFn>("game.fn.item_is_type")),
	  hasFlag_(r.Fn<game_access::ItemIndexFn>("game.fn.item_has_flag")),
	  itemLevel_(r.Fn<game_access::ItemIntFn>("game.fn.ItemLevel")),
	  qualityRecord_(r.Fn<game_access::ItemIntFn>("game.fn.item_get_quality_record")),
	  readWideStat_(r.Fn<game_access::ReadWideUnitStatFn>("compat.fn.read_wide_unit_stat")),
	  unitData_(r.Field("game.field.unit.data")),
	  unitClassId_(r.Field("game.field.unit.class_id")),
	  itemDataQuality_(r.Field("game.field.item_data.quality")),
	  itemDataFlags_(r.Field("game.field.item_data.flags")),
	  itemRows_(r.Field("game.field.tables.items.rows")),
	  itemCount_(r.Field("game.field.tables.items.count")),
	  itemRecordCode_(r.Field("game.field.item_record.code")),
	  itemTypeRows_(r.Field("game.field.tables.item_types.rows")),
	  itemTypeCount_(r.Field("game.field.tables.item_types.count")),
	  propertiesRows_(r.Field("game.field.data_tables.properties_rows")),
	  propertiesCount_(r.Field("game.field.data_tables.properties_count")),
	  cubeMainRows_(r.Field("game.field.data_tables.cubemain_rows")),
	  cubeMainCount_(r.Field("game.field.data_tables.cubemain_count")),
	  itemNormCode_(r.Field("game.field.item_record.norm_code")),
	  itemUberCode_(r.Field("game.field.item_record.uber_code")),
	  itemUltraCode_(r.Field("game.field.item_record.ultra_code")),
	  itemInvHeight_(r.Field("game.field.item_record.inv_height")),
	  itemInvWidth_(r.Field("game.field.item_record.inv_width")),
	  itemTypeIndex_(r.Field("game.field.item_record.type_index")),
	  itemGemSockets_(r.Field("game.field.item_record.gem_sockets")),
	  itemTypeMaxSockets_(r.Field("game.field.item_type.max_sockets")),
	  itemTypeThresholds_(r.Field("game.field.item_type.socket_thresholds")),
	  cubeMainEnabled_(r.Field("game.field.cubemain_row.enabled")),
	  cubeMainInputs_(r.Field("game.field.cubemain_row.inputs")),
	  cubeInputFlags_(r.Field("game.field.cubemain_input.flags")),
	  cubeInputId_(r.Field("game.field.cubemain_input.id")),
	  cubeInputQuality_(r.Field("game.field.cubemain_input.quality")),
	  cubeInputLevel_(r.Field("game.field.cubemain_input.level")),
	  cubeMainOutputs_(r.Field("game.field.cubemain_row.outputs")),
	  cubeOutputFlags_(r.Field("game.field.cubemain_output.flags")),
	  cubeOutputQuality_(r.Field("game.field.cubemain_output.quality")),
	  cubeOutputSockets_(r.Field("game.field.cubemain_output.sockets")),
	  cubeOutputType_(r.Field("game.field.cubemain_output.type")),
	  cubeOutputMods_(r.Field("game.field.cubemain_output.mods")),
	  cubeModProperty_(r.Field("game.field.cubemain_mod.property")),
	  cubeModParam_(r.Field("game.field.cubemain_mod.param")),
	  cubeModMin_(r.Field("game.field.cubemain_mod.min")),
	  cubeModMax_(r.Field("game.field.cubemain_mod.max")),
	  propertyFuncs_(r.Field("game.field.property_row.funcs")),
	  propertyStats_(r.Field("game.field.property_row.stats")),
	  itemRecordStride_(r.Const("game.const.item_record_stride")),
	  itemTypeStride_(r.Const("game.const.item_type_row_stride")),
	  propertiesRowStride_(r.Const("game.const.properties_row_stride")),
	  cubeMainRowStride_(r.Const("game.const.cubemain_row_stride")),
	  cubeMainInputStride_(r.Const("game.const.cubemain_input_stride")),
	  cubeMainOutputStride_(r.Const("game.const.cubemain_output_stride")),
	  cubeMainModStride_(r.Const("game.const.cubemain_mod_stride")),
	  statSockets_(static_cast<int32_t>(r.Const("game.const.stat_num_sockets"))) {}

GameRead SocketRuleAdapter::ReadSocketItem(void* item, SocketItemFacts& out) noexcept {
	uint32_t    kind = 0;
	const void* data = nullptr;
	if (item == nullptr || !TryRead(item, unitKind_, kind) || kind != kindItem_ || !TryRead(item, unitData_, data) || data == nullptr) {
		return GameRead::Missing;
	}
	int32_t itemLevel  = 0;
	int32_t inputLevel = 0;
	int32_t socketed   = 0;
	int32_t sockets    = 0;
	if (!TryCall(itemLevel_, itemLevel, item) || !TryCall(qualityRecord_, inputLevel, item) ||
	    !TryCall(hasFlag_, socketed, item, static_cast<int32_t>(gamedata::ItemFlagSocketed)) ||
	    (socketed == 0 && !TryCall(readWideStat_, sockets, item, static_cast<uint32_t>(statSockets_), 0u))) {
		return GameRead::Unsupported;
	}
	out.bank       = Read<uint8_t>(item, unitDataSet_);
	out.classId    = Read<uint32_t>(item, unitClassId_);
	out.itemLevel  = static_cast<uint32_t>(itemLevel);
	out.quality    = Read<uint32_t>(data, itemDataQuality_);
	out.inputLevel = static_cast<uint32_t>(inputLevel);
	out.itemFlags  = Read<uint32_t>(data, itemDataFlags_);
	out.hasSockets = socketed != 0 || sockets > 0;
	return GameRead::Ok;
}

GameRead SocketRuleAdapter::ReadItemRow(uint8_t bank, uint32_t row, ItemRowFacts& out) noexcept {
	const uint8_t* rec  = nullptr;
	const GameRead read = Row(bank, itemRows_, itemCount_, itemRecordStride_, row, rec);
	if (read != GameRead::Ok) {
		return read;
	}
	out.code       = Read<uint32_t>(rec, itemRecordCode_);
	out.normCode   = Read<uint32_t>(rec, itemNormCode_);
	out.uberCode   = Read<uint32_t>(rec, itemUberCode_);
	out.ultraCode  = Read<uint32_t>(rec, itemUltraCode_);
	out.invHeight  = Read<uint8_t>(rec, itemInvHeight_);
	out.invWidth   = Read<uint8_t>(rec, itemInvWidth_);
	out.typeIndex  = Read<uint16_t>(rec, itemTypeIndex_);
	out.gemSockets = Read<uint8_t>(rec, itemGemSockets_);
	return GameRead::Ok;
}

GameRead SocketRuleAdapter::ReadItemTypeSockets(uint8_t bank, uint32_t row, ItemTypeSocketFacts& out) noexcept {
	const uint8_t* rec  = nullptr;
	const GameRead read = Row(bank, itemTypeRows_, itemTypeCount_, itemTypeStride_, row, rec);
	if (read != GameRead::Ok) {
		return read;
	}
	for (size_t i = 0; i < 3; ++i) {
		out.maxSockets[i] = Read<uint8_t>(rec, itemTypeMaxSockets_ + i);
	}
	out.levelThreshold[0] = Read<uint8_t>(rec, itemTypeThresholds_);
	out.levelThreshold[1] = Read<uint8_t>(rec, itemTypeThresholds_ + 1);
	return GameRead::Ok;
}

uint32_t SocketRuleAdapter::CubeRecipeCount(uint8_t bank) noexcept {
	const uint8_t* tables = Call(dataTables_, nullptr, static_cast<uint32_t>(bank));
	if (tables == nullptr || Read<const void*>(tables, cubeMainRows_) == nullptr) {
		return 0;
	}
	const uint64_t count = Read<uint64_t>(tables, cubeMainCount_);
	return static_cast<uint32_t>(std::min<uint64_t>(count, UINT32_MAX));
}

GameRead SocketRuleAdapter::ReadCubeRecipe(uint8_t bank, uint32_t row, CubeRecipeFacts& out) noexcept {
	const uint8_t* rec  = nullptr;
	const GameRead read = Row(bank, cubeMainRows_, cubeMainCount_, cubeMainRowStride_, row, rec);
	if (read != GameRead::Ok) {
		return read;
	}
	out.enabled = Read<uint8_t>(rec, cubeMainEnabled_) != 0;
	for (size_t k = 0; k < 3; ++k) {
		CubeSocketInput& input = out.inputs[k];
		const uint8_t*   in    = rec + cubeMainInputs_ + k * cubeMainInputStride_;
		input.flags            = Read<uint16_t>(in, cubeInputFlags_);
		input.id               = Read<uint32_t>(in, cubeInputId_);
		input.quality          = Read<uint8_t>(in, cubeInputQuality_);
		input.level            = Read<uint16_t>(in, cubeInputLevel_);

		CubeSocketOutput& output = out.outputs[k];
		const uint8_t*    o      = rec + cubeMainOutputs_ + k * cubeMainOutputStride_;
		output.flags             = Read<uint8_t>(o, cubeOutputFlags_);
		output.quality           = Read<uint8_t>(o, cubeOutputQuality_);
		output.sockets           = Read<uint8_t>(o, cubeOutputSockets_);
		output.type              = Read<uint8_t>(o, cubeOutputType_);
		for (size_t m = 0; m < 5; ++m) {
			const uint8_t* mod      = o + cubeOutputMods_ + m * cubeMainModStride_;
			output.mods[m].property = Read<uint32_t>(mod, cubeModProperty_);
			output.mods[m].param    = Read<int16_t>(mod, cubeModParam_);
			output.mods[m].min      = Read<int16_t>(mod, cubeModMin_);
			output.mods[m].max      = Read<int16_t>(mod, cubeModMax_);
		}
	}
	return GameRead::Ok;
}

GameRead SocketRuleAdapter::PropertyAddsSockets(uint8_t bank, uint32_t property, bool& adds) noexcept {
	adds                = false;
	const uint8_t* rec  = nullptr;
	const GameRead read = Row(bank, propertiesRows_, propertiesCount_, propertiesRowStride_, property, rec);
	if (read != GameRead::Ok) {
		return read;
	}
	for (size_t i = 0; i < 7; ++i) {
		if (Read<uint8_t>(rec, propertyFuncs_ + i) != 0 &&
		    Read<uint16_t>(rec, propertyStats_ + 2 * i) == static_cast<uint16_t>(statSockets_)) {
			adds = true;
			break;
		}
	}
	return GameRead::Ok;
}

GameRead SocketRuleAdapter::ItemIsType(void* item, uint32_t type, bool& is) noexcept {
	is             = false;
	int32_t result = 0;
	if (item != nullptr && !TryCall(itemIsType_, result, item, static_cast<int32_t>(type))) {
		return GameRead::Unsupported;
	}
	is = result != 0;
	return GameRead::Ok;
}

GameRead SocketRuleAdapter::Row(uint8_t bank, size_t rowsOffset, size_t countOffset, uint32_t stride, uint32_t row,
                                const uint8_t*& record) noexcept {
	record = nullptr;
	if (stride == 0) {
		return GameRead::Missing;
	}
	uint8_t* tables = nullptr;
	if (!TryCall(dataTables_, tables, static_cast<uint32_t>(bank))) {
		return GameRead::Unsupported;
	}
	if (tables == nullptr) {
		return GameRead::Missing;
	}
	const uint8_t* rows  = Read<const uint8_t*>(tables, rowsOffset);
	const uint64_t count = Read<uint64_t>(tables, countOffset);
	if (rows == nullptr || row >= count) {
		return GameRead::Missing;
	}
	record = rows + static_cast<size_t>(row) * stride;
	return GameRead::Ok;
}

namespace {

using MaxStackFn           = int32_t (*)(void* item);
using SkillGateFn          = int32_t (*)(void* player, uint32_t skillId);
using FindUnitSkillFn      = void* (*)(void* player, int32_t skillId, int32_t ownerItemId);
using ReadWideSkillLevelFn = int32_t (*)(void* unit, void* skill, int32_t withBonus, bool storedBonusOnly);
using EvalSkillCalcFn      = int32_t (*)(uint8_t bank, void* player, int32_t calc, uint32_t skillId, int32_t level);
using ReadWideBaseStatFn   = int32_t (*)(void* unit, uint32_t statId, uint32_t layer);

class SymbolGameRuleGame final : public SocketRuleAdapter {
public:
	explicit SymbolGameRuleGame(Resolver& r)
		: SocketRuleAdapter(r),
		  maxStack_(r.Fn<MaxStackFn>("game.fn.item_get_max_stack")),
		  gameDataSet_(r.Field("game.field.game.data_set")),
		  skillsSlot_(r.Const("game.const.data_table.skills.slot")),
		  skillsRowSize_(r.Const("game.const.data_table.skills.row_size")),
		  skillsMaxLevel_(r.Field("game.field.skills_row.max_level")),
		  skillsPointCostCalc_(r.Field("game.field.skills_row.point_cost_calc")),
		  skillGates_ {r.Fn<SkillGateFn>("game.fn.skill_gate_0"), r.Fn<SkillGateFn>("game.fn.skill_gate_1"),
		               r.Fn<SkillGateFn>("game.fn.skill_gate_2")},
		  findUnitSkill_(r.Fn<FindUnitSkillFn>("game.fn.FindUnitSkill")),
		  readWideSkillLevel_(r.Fn<ReadWideSkillLevelFn>("compat.fn.read_wide_skill_level")),
		  evalSkillCalc_(r.Fn<EvalSkillCalcFn>("game.fn.EvalSkillCalc")),
		  readWideBaseStat_(r.Fn<ReadWideBaseStatFn>("compat.fn.read_wide_unit_base_stat")) {}

	GameRead TotalMaxStack(void* item, int32_t& maximum) noexcept override {
		maximum       = -1;
		uint32_t kind = 0;
		// The game asserts on a non-item unit here.
		if (item == nullptr || !TryRead(item, unitKind_, kind) || kind != kindItem_) {
			return GameRead::Missing;
		}
		int32_t value = 0;
		if (!TryCall(maxStack_, value, item)) {
			return GameRead::Unsupported;
		}
		maximum = value;
		return GameRead::Ok;
	}

	uint8_t GameBank(void* game) noexcept override {
		uint8_t bank = 0;
		return TryRead(game, gameDataSet_, bank) ? bank : 0;
	}

	uint8_t UnitBank(void* unit) noexcept override {
		uint8_t bank = 0;
		return TryRead(unit, unitDataSet_, bank) ? bank : 0;
	}

	GameRead ReadSkillRules(uint8_t bank, uint32_t skillId, SkillRuleFacts& out) noexcept override {
		out             = {};
		uint8_t* tables = nullptr;
		if (!TryCall(dataTables_, tables, static_cast<uint32_t>(bank))) {
			return GameRead::Unsupported;
		}
		if (tables == nullptr || skillsRowSize_ == 0) {
			return GameRead::Missing;
		}
		const size_t entry = static_cast<size_t>(skillsSlot_) * sizeof(uint64_t);
		uint64_t     rows  = 0;
		uint64_t     count = 0;
		if (!TryRead(tables, entry, rows) || !TryRead(tables, entry + sizeof(uint64_t), count) || (count >> 32) != 0 ||
		    rows == 0 || skillId >= count) {
			return GameRead::Missing;
		}
		const uint8_t* rec =
		    reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(rows)) + static_cast<size_t>(skillId) * skillsRowSize_;
		if (!TryRead(rec, skillsMaxLevel_, out.maxLevel) || !TryRead(rec, skillsPointCostCalc_, out.pointCostCalc)) {
			return GameRead::Missing;
		}
		return GameRead::Ok;
	}

	GameRead SkillGate(uint32_t gate, void* player, uint32_t skillId, bool& passes) noexcept override {
		passes = false;
		if (gate >= 3) {
			return GameRead::Unsupported;
		}
		if (player == nullptr) {
			return GameRead::Missing;
		}
		int32_t result = 0;
		if (!TryCall(skillGates_[gate], result, player, skillId)) {
			return GameRead::Unsupported;
		}
		passes = result != 0;
		return GameRead::Ok;
	}

	GameRead PlayerSkill(void* player, uint32_t skillId, void*& skill) noexcept override {
		skill = nullptr;
		if (player == nullptr) {
			return GameRead::Missing;
		}
		void* result = nullptr;
		if (!TryCall(findUnitSkill_, result, player, static_cast<int32_t>(skillId), -1)) {
			return GameRead::Unsupported;
		}
		skill = result; // null: not learned
		return GameRead::Ok;
	}

	GameRead SkillLevel(void* player, void* skill, bool withBonus, int32_t& level) noexcept override {
		level = 0;
		if (player == nullptr || skill == nullptr) {
			return GameRead::Missing;
		}
		int32_t result = 0;
		if (!TryCall(readWideSkillLevel_, result, player, skill, withBonus ? 1 : 0, false)) {
			return GameRead::Unsupported;
		}
		level = result;
		return GameRead::Ok;
	}

	GameRead EvaluateSkillCalc(uint8_t bank, void* player, int32_t calc, uint32_t skillId, int32_t level,
	                           int32_t& value) noexcept override {
		value = 0;
		if (player == nullptr) {
			return GameRead::Missing;
		}
		int32_t result = 0;
		if (!TryCall(evalSkillCalc_, result, bank, player, calc, skillId, level)) {
			return GameRead::Unsupported;
		}
		value = result;
		return GameRead::Ok;
	}

	GameRead UnitStat(void* unit, uint32_t stat, uint32_t layer, int64_t& value) noexcept override {
		value = 0;
		if (unit == nullptr) {
			return GameRead::Missing;
		}
		int32_t result = 0;
		if (!TryCall(readWideBaseStat_, result, unit, stat, layer)) {
			return GameRead::Unsupported;
		}
		value = static_cast<int64_t>(result);
		return GameRead::Ok;
	}

private:
	MaxStackFn           maxStack_;
	size_t               gameDataSet_;
	uint32_t             skillsSlot_, skillsRowSize_;
	size_t               skillsMaxLevel_, skillsPointCostCalc_;
	SkillGateFn          skillGates_[3];
	FindUnitSkillFn      findUnitSkill_;
	ReadWideSkillLevelFn readWideSkillLevel_;
	EvalSkillCalcFn      evalSkillCalc_;
	ReadWideBaseStatFn   readWideBaseStat_;
};

}

std::unique_ptr<gamedata::GameRuleGame> CreateGameRuleGame(const GameSymbols& symbols, std::string& missing) {
	Resolver r(symbols, missing);
	auto     game = std::make_unique<SymbolGameRuleGame>(r);
	return r.Ok() ? std::move(game) : nullptr;
}

}
