#include "item_game.h"

#include <openloader/core/game_symbols.h>
#include <openloader/gamedata/game_rules.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/gamedata/inventory.h>

#include <excpt.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

namespace openloader::core {

namespace {

using D2RL::Items::AffixAugmentFailure;
using D2RL::Items::AffixKind;
using D2RL::Items::AffixSelection;
using D2RL::Items::ItemContainer;
using D2RL::Items::ItemInfo;
using D2RL::Items::ItemServiceCapability;
using D2RL::Items::ItemServiceCapabilityBit;
using D2RL::Items::PropertySpec;
using gamedata::AffixLimits;
using gamedata::AppliedAffix;
using gamedata::CubeRecipeFacts;
using gamedata::CubeSocketInput;
using gamedata::CubeSocketOutput;
using gamedata::CustomPageView;
using gamedata::GameDataServices;
using gamedata::GameRead;
using gamedata::GameRuleGame;
using gamedata::InventoryProvider;
using gamedata::ItemCloneKey;
using gamedata::ItemLocation;
using gamedata::ItemRowFacts;
using gamedata::ItemSession;
using gamedata::ItemTableInfo;
using gamedata::ItemTypeSocketFacts;
using gamedata::NativeItemCreate;
using gamedata::SkillRuleFacts;
using gamedata::SocketItemFacts;
using gamedata::StatSnapshot;

bool ReadBytes(const void* base, size_t offset, void* out, size_t size) noexcept {
	__try {
		std::memcpy(out, static_cast<const uint8_t*>(base) + offset, size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool WriteBytes(void* base, size_t offset, const void* in, size_t size) noexcept {
	__try {
		std::memcpy(static_cast<uint8_t*>(base) + offset, in, size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

template <class T>
bool TryRead(const void* base, size_t offset, T& out) noexcept {
	if (base == nullptr) {
		return false;
	}
	return ReadBytes(base, offset, &out, sizeof(T));
}

template <class T>
T Read(const void* base, size_t offset) noexcept {
	T value {};
	(void)TryRead(base, offset, value);
	return value;
}

template <class T>
bool Write(void* base, size_t offset, const T& value) noexcept {
	if (base == nullptr) {
		return false;
	}
	return WriteBytes(base, offset, &value, sizeof(T));
}

template <class R, class... A>
R Call(R (*fn)(A...), std::type_identity_t<R> fallback, std::type_identity_t<A>... args) noexcept {
	__try {
		return fn(args...);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return fallback;
	}
}

template <class... A>
bool CallVoid(void (*fn)(A...), std::type_identity_t<A>... args) noexcept {
	__try {
		fn(args...);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool CopyPointers(void* const* src, void** dst, size_t count) noexcept {
	__try {
		for (size_t i = 0; i < count; ++i) {
			dst[i] = src[i];
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

class Resolver {
public:
	Resolver(const GameSymbols& symbols, std::string& missing) noexcept : symbols_(symbols), missing_(missing) {}

	template <class F>
	F Fn(const char* name) {
		F fn = symbols_.Fn<F>(name);
		if (fn == nullptr) {
			Miss(name);
		}
		return fn;
	}

	void* Var(const char* name) {
		void* address = symbols_.Var(name);
		if (address == nullptr) {
			Miss(name);
		}
		return address;
	}

	size_t Field(const char* name) {
		const std::optional<uintptr_t> offset = symbols_.Field(name);
		if (!offset) {
			Miss(name);
		}
		return offset.value_or(0);
	}

	uint32_t Const(const char* name) {
		const std::optional<uint64_t> value = symbols_.Const(name);
		if (!value) {
			Miss(name);
		}
		return static_cast<uint32_t>(value.value_or(0));
	}

	uint64_t Const64(const char* name) {
		const std::optional<uint64_t> value = symbols_.Const(name);
		if (!value) {
			Miss(name);
		}
		return value.value_or(0);
	}

	[[nodiscard]] bool Ok() const noexcept { return missing_.empty(); }

private:
	void Miss(const char* name) {
		if (missing_.empty()) {
			missing_ = name;
		}
	}

	const GameSymbols& symbols_;
	std::string&       missing_;
};

using UnitPtrFn           = void* (*)(void* unit);
using UnitInventoryFn     = void* (*)(void* unit, const char* file, int line);
using HasStateFn          = int32_t (*)(void* unit, int32_t state);
using ItemLocationFn      = void (*)(int32_t* location, void* item);
using DataTablesFn        = uint8_t* (*)(uint32_t set);
using ItemRecordFn        = uint8_t* (*)(uint8_t dataSet, uint32_t classId);
using ItemIntFn           = int32_t (*)(void* item);
using ItemByteFn          = uint8_t (*)(void* item);
using ItemIndexFn         = int32_t (*)(void* item, int32_t value);
using CountFn             = uint32_t (*)();
using ItemSizeFn          = void (*)(void* item, uint8_t* width, uint8_t* height, const char* file, int32_t line);
using SetCursorItemFn     = void (*)(void* inventory, void* item);
using SetUnitModeFn       = int32_t (*)(void* unit, int32_t mode);
using ItemSetByteFn       = void (*)(void* item, uint8_t value);
using PlaceInGridFn       = int32_t (*)(void* inventory, void* item, uint32_t x, uint32_t y, int32_t grid, uint32_t zero, uint8_t page);
using GridIndexFn         = int32_t (*)(void* owner, uint32_t page, uint8_t alternate);
using GridSizeFn          = void (*)(uint8_t bank, int32_t grid, uint32_t zero, uint8_t* record);
using SetFlagFn           = void (*)(void* item, uint32_t flag, uint32_t on);
using ItemVoidFn          = void (*)(void* item);
using ItemSetSocketsFn    = int32_t (*)(void* item, uint32_t count);
using GameItemFn          = void (*)(void* game, void* item);
using MarkChangedFn       = void (*)(void* unit, uint32_t changed);
using SyncPlayerFn        = void (*)(void* game, void* player, uint32_t flags);
using SendItemActionFn    = void (*)(void* game, void* unit, void* item, uint32_t action, uint32_t a5, uint32_t a6, uint8_t page,
                                     uint8_t extra, uint32_t xy);
using SendCursorClearedFn = void (*)(void* client, void* player);
using UnitPositionXyFn    = void (*)(void* unit, int32_t* xy);
using ServerSpawnItemFn   = void* (*)(void* game, const void* createBlock, uint32_t deterministic);
using ItemApplyPropertyFn = void (*)(void* item, const int32_t* property);
using ItemGetGuidFn       = int32_t (*)(void* item, uint8_t* outGuid);
using ServerCloneItemFn   = void* (*)(void* game, void* item);

// Compat wide-stat exports matching compat/d2rcore/src/widestats/.
using ReadWideUnitStatFn       = int32_t (*)(void* unit, uint32_t statId, uint32_t layer);
using ReadWideMaxDurabilityFn  = int32_t (*)(void* item);
using SetWideUnitStatFn        = bool (*)(void* unit, uint32_t statId, int32_t value, uint32_t layer);
using AssignSendWideItemStatFn = int32_t (*)(void* item, void* client, int32_t flag, uint32_t statId, int32_t value, uint32_t layer);

// Minimal GameRuleGame subset required by gamedata::ComputeMaxSockets.
class SocketRuleAdapter final : public GameRuleGame {
public:
	SocketRuleAdapter(Resolver& r, DataTablesFn dataTables, ItemIndexFn itemIsType, ItemIndexFn hasFlag, ItemIntFn itemLevel,
	                  ItemIntFn qualityRecord, ReadWideUnitStatFn readWideStat, size_t unitKind, size_t unitData, size_t unitDataSet,
	                  size_t unitClassId, size_t itemDataQuality, size_t itemDataFlags, size_t itemRows, size_t itemCount,
	                  size_t itemRecordCode, size_t itemTypeRows, size_t itemTypeCount, size_t propertiesRows, size_t propertiesCount,
	                  uint32_t kindItem, uint32_t itemRecordStride, uint32_t itemTypeStride, int32_t statSockets)
		: dataTables_(dataTables),
		  itemIsType_(itemIsType),
		  hasFlag_(hasFlag),
		  itemLevel_(itemLevel),
		  qualityRecord_(qualityRecord),
		  readWideStat_(readWideStat),
		  unitKind_(unitKind),
		  unitData_(unitData),
		  unitDataSet_(unitDataSet),
		  unitClassId_(unitClassId),
		  itemDataQuality_(itemDataQuality),
		  itemDataFlags_(itemDataFlags),
		  itemRows_(itemRows),
		  itemCount_(itemCount),
		  itemRecordCode_(itemRecordCode),
		  itemTypeRows_(itemTypeRows),
		  itemTypeCount_(itemTypeCount),
		  propertiesRows_(propertiesRows),
		  propertiesCount_(propertiesCount),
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
		  kindItem_(kindItem),
		  itemRecordStride_(itemRecordStride),
		  itemTypeStride_(itemTypeStride),
		  propertiesRowStride_(r.Const("game.const.properties_row_stride")),
		  cubeMainRowStride_(r.Const("game.const.cubemain_row_stride")),
		  cubeMainInputStride_(r.Const("game.const.cubemain_input_stride")),
		  cubeMainOutputStride_(r.Const("game.const.cubemain_output_stride")),
		  cubeMainModStride_(r.Const("game.const.cubemain_mod_stride")),
		  statSockets_(statSockets) {}

	GameRead ReadSocketItem(void* item, SocketItemFacts& out) noexcept override {
		uint32_t    kind = 0;
		const void* data = nullptr;
		if (item == nullptr || !TryRead(item, unitKind_, kind) || kind != kindItem_ || !TryRead(item, unitData_, data) || data == nullptr) {
			return GameRead::Missing;
		}
		out.bank       = Read<uint8_t>(item, unitDataSet_);
		out.classId    = Read<uint32_t>(item, unitClassId_);
		out.itemLevel  = static_cast<uint32_t>(Call(itemLevel_, 0, item));
		out.quality    = Read<uint32_t>(data, itemDataQuality_);
		out.inputLevel = static_cast<uint32_t>(Call(qualityRecord_, 0, item));
		out.itemFlags  = Read<uint32_t>(data, itemDataFlags_);
		out.hasSockets = Call(hasFlag_, 0, item, static_cast<int32_t>(gamedata::ItemFlagSocketed)) != 0 ||
		                 Call(readWideStat_, 0, item, static_cast<uint32_t>(statSockets_), 0u) > 0;
		return GameRead::Ok;
	}

	GameRead ReadItemRow(uint8_t bank, uint32_t row, ItemRowFacts& out) noexcept override {
		const uint8_t* rec = Row(bank, itemRows_, itemCount_, itemRecordStride_, row);
		if (rec == nullptr) {
			return GameRead::Missing;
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

	GameRead ReadItemTypeSockets(uint8_t bank, uint32_t row, ItemTypeSocketFacts& out) noexcept override {
		const uint8_t* rec = Row(bank, itemTypeRows_, itemTypeCount_, itemTypeStride_, row);
		if (rec == nullptr) {
			return GameRead::Missing;
		}
		for (size_t i = 0; i < 3; ++i) {
			out.maxSockets[i] = Read<uint8_t>(rec, itemTypeMaxSockets_ + i);
		}
		out.levelThreshold[0] = Read<uint8_t>(rec, itemTypeThresholds_);
		out.levelThreshold[1] = Read<uint8_t>(rec, itemTypeThresholds_ + 1);
		return GameRead::Ok;
	}

	uint32_t CubeRecipeCount(uint8_t bank) noexcept override {
		const uint8_t* tables = Call(dataTables_, nullptr, static_cast<uint32_t>(bank));
		if (tables == nullptr || Read<const void*>(tables, cubeMainRows_) == nullptr) {
			return 0;
		}
		const uint64_t count = Read<uint64_t>(tables, cubeMainCount_);
		return static_cast<uint32_t>(std::min<uint64_t>(count, UINT32_MAX));
	}

	GameRead ReadCubeRecipe(uint8_t bank, uint32_t row, CubeRecipeFacts& out) noexcept override {
		const uint8_t* rec = Row(bank, cubeMainRows_, cubeMainCount_, cubeMainRowStride_, row);
		if (rec == nullptr) {
			return GameRead::Missing;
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
				const uint8_t* mod       = o + cubeOutputMods_ + m * cubeMainModStride_;
				output.mods[m].property  = Read<uint32_t>(mod, cubeModProperty_);
				output.mods[m].param     = Read<int16_t>(mod, cubeModParam_);
				output.mods[m].min       = Read<int16_t>(mod, cubeModMin_);
				output.mods[m].max       = Read<int16_t>(mod, cubeModMax_);
			}
		}
		return GameRead::Ok;
	}

	GameRead PropertyAddsSockets(uint8_t bank, uint32_t property, bool& adds) noexcept override {
		adds               = false;
		const uint8_t* rec = Row(bank, propertiesRows_, propertiesCount_, propertiesRowStride_, property);
		if (rec == nullptr) {
			return GameRead::Missing;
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

	GameRead ItemIsType(void* item, uint32_t type, bool& is) noexcept override {
		is = item != nullptr && Call(itemIsType_, 0, item, static_cast<int32_t>(type)) != 0;
		return GameRead::Ok;
	}

	GameRead TotalMaxStack(void*, int32_t&) noexcept override { return GameRead::Unsupported; }
	uint8_t  GameBank(void*) noexcept override { return 0; }
	uint8_t  UnitBank(void*) noexcept override { return 0; }
	GameRead ReadSkillRules(uint8_t, uint32_t, SkillRuleFacts&) noexcept override { return GameRead::Unsupported; }
	GameRead SkillGate(uint32_t, void*, uint32_t, bool&) noexcept override { return GameRead::Unsupported; }
	GameRead PlayerSkill(void*, uint32_t, void*&) noexcept override { return GameRead::Unsupported; }
	GameRead SkillLevel(void*, void*, bool, int32_t&) noexcept override { return GameRead::Unsupported; }
	GameRead EvaluateSkillCalc(uint8_t, void*, int32_t, uint32_t, int32_t, int32_t&) noexcept override { return GameRead::Unsupported; }
	GameRead UnitStat(void*, uint32_t, uint32_t, int64_t&) noexcept override { return GameRead::Unsupported; }

private:
	const uint8_t* Row(uint8_t bank, size_t rowsOffset, size_t countOffset, uint32_t stride, uint32_t row) noexcept {
		if (stride == 0) {
			return nullptr;
		}
		const uint8_t* tables = Call(dataTables_, nullptr, static_cast<uint32_t>(bank));
		if (tables == nullptr) {
			return nullptr;
		}
		const uint8_t* rows  = Read<const uint8_t*>(tables, rowsOffset);
		const uint64_t count = Read<uint64_t>(tables, countOffset);
		if (rows == nullptr || row >= count) {
			return nullptr;
		}
		return rows + static_cast<size_t>(row) * stride;
	}

	DataTablesFn       dataTables_;
	ItemIndexFn        itemIsType_;
	ItemIndexFn        hasFlag_;
	ItemIntFn          itemLevel_;
	ItemIntFn          qualityRecord_;
	ReadWideUnitStatFn readWideStat_;
	size_t             unitKind_, unitData_, unitDataSet_, unitClassId_;
	size_t             itemDataQuality_, itemDataFlags_;
	size_t             itemRows_, itemCount_, itemRecordCode_;
	size_t             itemTypeRows_, itemTypeCount_;
	size_t             propertiesRows_, propertiesCount_;
	size_t             cubeMainRows_, cubeMainCount_;
	size_t             itemNormCode_, itemUberCode_, itemUltraCode_, itemInvHeight_, itemInvWidth_, itemTypeIndex_, itemGemSockets_;
	size_t             itemTypeMaxSockets_, itemTypeThresholds_;
	size_t             cubeMainEnabled_, cubeMainInputs_, cubeInputFlags_, cubeInputId_, cubeInputQuality_, cubeInputLevel_;
	size_t             cubeMainOutputs_, cubeOutputFlags_, cubeOutputQuality_, cubeOutputSockets_, cubeOutputType_, cubeOutputMods_;
	size_t             cubeModProperty_, cubeModParam_, cubeModMin_, cubeModMax_;
	size_t             propertyFuncs_, propertyStats_;
	uint32_t           kindItem_, itemRecordStride_, itemTypeStride_;
	uint32_t           propertiesRowStride_, cubeMainRowStride_, cubeMainInputStride_, cubeMainOutputStride_, cubeMainModStride_;
	int32_t            statSockets_;
};

class SymbolItemGame final : public gamedata::ItemGame {
public:
	SymbolItemGame(Resolver& r, gamedata::GameUnits& units)
		: units_(units),
		  readWideStat_(r.Fn<ReadWideUnitStatFn>("compat.fn.read_wide_unit_stat")),
		  readWideMaxDurability_(r.Fn<ReadWideMaxDurabilityFn>("compat.fn.read_wide_max_durability")),
		  setWideStat_(r.Fn<SetWideUnitStatFn>("compat.fn.set_wide_unit_stat")),
		  sendWideItemStat_(r.Fn<AssignSendWideItemStatFn>("compat.fn.assign_and_send_wide_item_stat_update")),
		  unitGame_(r.Fn<UnitPtrFn>("game.fn.unit_game")),
		  unitClient_(r.Fn<UnitPtrFn>("game.fn.UnitClient")),
		  unitInventory_(r.Fn<UnitInventoryFn>("game.fn.unit_get_inventory")),
		  hasState_(r.Fn<HasStateFn>("game.fn.unit_has_state")),
		  itemLocation_(r.Fn<ItemLocationFn>("game.fn.item_get_location")),
		  dataTables_(r.Fn<DataTablesFn>("game.fn.get_data_tables")),
		  itemRecord_(r.Fn<ItemRecordFn>("game.fn.get_item_record")),
		  itemIsType_(r.Fn<ItemIndexFn>("game.fn.item_is_type")),
		  sharedStashQuantity_(r.Fn<ItemByteFn>("game.fn.shared_stash_item_quantity")),
		  maxStack_(r.Fn<ItemIntFn>("game.fn.item_get_max_stack")),
		  hasFlag_(r.Fn<ItemIndexFn>("game.fn.item_has_flag")),
		  quality_(r.Fn<ItemIntFn>("game.fn.item_get_quality")),
		  itemLevel_(r.Fn<ItemIntFn>("game.fn.ItemLevel")),
		  qualityRecord_(r.Fn<ItemIntFn>("game.fn.item_get_quality_record")),
		  prefixId_(r.Fn<ItemIndexFn>("game.fn.item_get_prefix")),
		  suffixId_(r.Fn<ItemIndexFn>("game.fn.item_get_suffix")),
		  stashTabCount_(r.Fn<CountFn>("game.fn.shared_stash_tab_count")),
		  firstStashTab_(r.Fn<UnitPtrFn>("game.fn.shared_stash_first_tab")),
		  itemSize_(r.Fn<ItemSizeFn>("game.fn.item_get_size")),
		  itemType_(r.Fn<ItemIntFn>("game.fn.item_get_type_id")),
		  cursorItem_(r.Fn<UnitPtrFn>("game.fn.inventory_get_cursor_item")),
		  setCursorItem_(r.Fn<SetCursorItemFn>("game.fn.inventory_set_cursor_item")),
		  removeItem_(r.Fn<ItemIntFn>("game.fn.inventory_remove_item")),
		  setUnitMode_(r.Fn<SetUnitModeFn>("game.fn.item_set_mode")),
		  setBodyLocation_(r.Fn<ItemSetByteFn>("game.fn.item_set_body_location")),
		  setInventoryPage_(r.Fn<ItemSetByteFn>("game.fn.item_set_inventory_page")),
		  setPageByte_(r.Fn<ItemSetByteFn>("game.fn.item_set_page_byte")),
		  placeInGrid_(r.Fn<PlaceInGridFn>("game.fn.inventory_place_in_grid")),
		  gridIndex_(r.Fn<GridIndexFn>("game.fn.original_ResolveCustomPlayerPageInventoryRecordId")),
		  gridSize_(r.Fn<GridSizeFn>("game.fn.original_ResolveInventoryGridInfo")),
		  setFlag_(r.Fn<SetFlagFn>("game.fn.ItemNotify")),
		  makeEthereal_(r.Fn<ItemVoidFn>("game.fn.item_make_ethereal")),
		  setSockets_(r.Fn<ItemSetSocketsFn>("game.fn.item_set_sockets")),
		  freeItem_(r.Fn<GameItemFn>("game.fn.server_free_item")),
		  removeGroundItem_(r.Fn<GameItemFn>("game.fn.end_death_unit_cleanup")),
		  markChanged_(r.Fn<MarkChangedFn>("game.fn.unit_mark_inventory_changed")),
		  syncPlayer_(r.Fn<SyncPlayerFn>("game.fn.server_sync_player")),
		  sendItemAction_(r.Fn<SendItemActionFn>("game.fn.server_send_item_action")),
		  sendCursorCleared_(r.Fn<SendCursorClearedFn>("game.fn.server_send_cursor_cleared")),
		  unitPositionXy_(r.Fn<UnitPositionXyFn>("game.fn.unit_position_xy")),
		  unitRoom_(r.Fn<UnitPtrFn>("game.fn.unit_room")),
		  spawnItem_(r.Fn<ServerSpawnItemFn>("game.fn.server_spawn_item")),
		  applyProperty_(r.Fn<ItemApplyPropertyFn>("game.fn.item_apply_property")),
		  itemGetGuid_(r.Fn<ItemGetGuidFn>("game.fn.item_get_guid")),
		  cloneItem_(r.Fn<ServerCloneItemFn>("game.fn.server_clone_item")),
		  session_(r.Var("game.var.session")),
		  sessionRole_(r.Field("game.field.session.role")),
		  clientGame_(r.Field("game.field.client.game")),
		  clientPlayerUnit_(r.Field("game.field.client.player_unit")),
		  gameSeed_(r.Field("game.field.game.seed")),
		  gameUniqueBitmap_(r.Field("game.field.game.unique_bitmap")),
		  seedLo_(r.Field("game.field.seed_pair.lo")),
		  seedHi_(r.Field("game.field.seed_pair.hi")),
		  unitKind_(r.Field("game.field.unit.kind")),
		  unitId_(r.Field("game.field.unit.id")),
		  unitMode_(r.Field("game.field.unit.mode")),
		  unitData_(r.Field("game.field.unit.data")),
		  unitDataSet_(r.Field("game.field.unit.data_set")),
		  unitClassId_(r.Field("game.field.unit.class_id")),
		  unitGenerationSeed_(r.Field("game.field.unit.generation_seed")),
		  unitFlags2_(r.Field("game.field.unit.flags2")),
		  itemDataQuality_(r.Field("game.field.item_data.quality")),
		  itemDataSeed_(r.Field("game.field.item_data.seed")),
		  itemDataSeedSecondary_(r.Field("game.field.item_data.seed_secondary")),
		  itemDataItemSeed_(r.Field("game.field.item_data.item_seed")),
		  itemDataFlags_(r.Field("game.field.item_data.flags")),
		  itemDataItemLevel_(r.Field("game.field.item_data.item_level")),
		  itemDataVersion_(r.Field("game.field.item_data.version")),
		  itemDataPageByte_(r.Field("game.field.item_data.page_byte")),
		  itemDataOwnerInventory_(r.Field("game.field.item_data.owner_inventory")),
		  itemDataNext_(r.Field("game.field.item_data.next_item")),
		  inventoryTag_(r.Field("game.field.Inventory.tag")),
		  inventoryFirstItem_(r.Field("game.field.inventory.first_item")),
		  inventoryOwner_(r.Field("game.field.inventory.owner")),
		  inventoryItemCount_(r.Field("game.field.inventory.item_count")),
		  inventoryGrids_(r.Field("game.field.inventory.first_node")),
		  inventoryGridCount_(r.Field("game.field.inventory.node_list")),
		  gridWidth_(r.Field("game.field.inventory_grid.width")),
		  gridHeight_(r.Field("game.field.inventory_grid.height")),
		  gridCells_(r.Field("game.field.inventory_grid.cells")),
		  gridInfoColumns_(r.Field("game.field.grid_info.columns")),
		  gridInfoRows_(r.Field("game.field.grid_info.rows")),
		  locationKind_(r.Field("game.field.item_location.kind")),
		  locationPage_(r.Field("game.field.item_location.page")),
		  locationX_(r.Field("game.field.item_location.x")),
		  locationY_(r.Field("game.field.item_location.y")),
		  locationBody_(r.Field("game.field.item_location.body_location")),
		  tabUnitId_(r.Field("game.field.stash_tab.unit_id")),
		  tabHidden_(r.Field("game.field.stash_tab.hidden")),
		  tabDisabled_(r.Field("game.field.stash_tab.disabled")),
		  tabNext_(r.Field("game.field.stash_tab.next")),
		  itemRecordCode_(r.Field("game.field.item_record.code")),
		  itemRows_(r.Field("game.field.tables.items.rows")),
		  itemCount_(r.Field("game.field.tables.items.count")),
		  itemTypeRows_(r.Field("game.field.tables.item_types.rows")),
		  itemTypeCount_(r.Field("game.field.tables.item_types.count")),
		  propertiesRows_(r.Field("game.field.data_tables.properties_rows")),
		  propertiesCount_(r.Field("game.field.data_tables.properties_count")),
		  setItemsCount_(r.Field("game.field.data_tables.setitems_count")),
		  uniqueItemsCount_(r.Field("game.field.data_tables.uniqueitems_count")),
		  magicAffixRows_(r.Field("game.field.tables.magic_affixes.rows")),
		  magicAffixCount_(r.Field("game.field.tables.magic_affixes.count")),
		  magicAffixPrefixBegin_(r.Field("game.field.tables.magic_affixes.prefix_begin")),
		  magicAffixSuffixBegin_(r.Field("game.field.tables.magic_affixes.suffix_begin")),
		  magicAffixAutomagicBegin_(r.Field("game.field.tables.magic_affixes.automagic_begin")),
		  createSource_(r.Field("game.field.item_create.source")),
		  createGame_(r.Field("game.field.item_create.game")),
		  createItemLevel_(r.Field("game.field.item_create.item_level")),
		  createClassId_(r.Field("game.field.item_create.class_id")),
		  createSpawnType_(r.Field("game.field.item_create.spawn_type")),
		  createX_(r.Field("game.field.item_create.x")),
		  createY_(r.Field("game.field.item_create.y")),
		  createRoom_(r.Field("game.field.item_create.room")),
		  createForce_(r.Field("game.field.item_create.force")),
		  createQuality_(r.Field("game.field.item_create.quality")),
		  createRecordId_(r.Field("game.field.item_create.record_id")),
		  createItemFlags_(r.Field("game.field.item_create.item_flags")),
		  createSeed_(r.Field("game.field.item_create.seed")),
		  createItemSeed_(r.Field("game.field.item_create.item_seed")),
		  createQuantity_(r.Field("game.field.item_create.quantity")),
		  createPrefixes_(r.Field("game.field.item_create.prefixes")),
		  createSuffixes_(r.Field("game.field.item_create.suffixes")),
		  createFlags2_(r.Field("game.field.item_create.flags2")),
		  sessionRoleOffline_(static_cast<int32_t>(r.Const("game.const.session_role_offline"))),
		  sessionRoleListenBit_(static_cast<int32_t>(r.Const("game.const.session_role_listen_bit"))),
		  seedMultiplier_(r.Const64("game.const.seed_multiplier")),
		  locationSize_(r.Const("game.const.item_location_size")),
		  gridInfoSize_(r.Const("game.const.grid_info_size")),
		  itemCreateBlockSize_(r.Const("game.const.item_create_block_size")),
		  inventoryTagValue_(r.Const("game.const.InventoryTag")),
		  gridStride_(r.Const("game.const.inventory_grid_stride")),
		  gridPageBias_(r.Const("game.const.inventory_grid_page_bias")),
		  itemRecordStride_(r.Const("game.const.item_record_stride")),
		  itemTypeStride_(r.Const("game.const.item_type_row_stride")),
		  affixRowStride_(r.Const("game.const.affix_row_stride")),
		  kindPlayer_(r.Const("game.const.unit_kind_player")),
		  kindItem_(r.Const("game.const.unit_kind_item")),
		  modeStored_(r.Const("game.const.item_mode_stored")),
		  modeEquipped_(r.Const("game.const.item_mode_equipped")),
		  modeBelt_(r.Const("game.const.item_mode_belt")),
		  modeGround_(r.Const("game.const.item_mode_on_ground")),
		  modeCursor_(r.Const("game.const.item_mode_cursor")),
		  pageInventory_(r.Const("game.const.item_page_inventory")),
		  pageEquipment_(r.Const("game.const.item_page_equipment")),
		  pageTrade_(r.Const("game.const.item_page_trade")),
		  pageCube_(r.Const("game.const.item_page_cube")),
		  pageStash_(r.Const("game.const.item_page_stash")),
		  pageBelt_(r.Const("game.const.item_page_belt")),
		  pageCustom_(r.Const("game.const.item_page_custom")),
		  stateSharedStash_(static_cast<int32_t>(r.Const("game.const.state_shared_stash"))),
		  flagSocketed_(r.Const("game.const.unit_flag_socketed")),
		  itemFlagIdentified_(static_cast<int32_t>(r.Const("game.const.item_flag_identified"))),
		  itemFlagEthereal_(static_cast<int32_t>(r.Const("game.const.item_flag_ethereal"))),
		  itemTypeGold_(static_cast<int32_t>(r.Const("game.const.item_type_gold"))),
		  statGold_(static_cast<int32_t>(r.Const("game.const.stat_gold"))),
		  statQuantity_(static_cast<int32_t>(r.Const("game.const.stat_quantity"))),
		  statDurability_(static_cast<int32_t>(r.Const("game.const.stat_durability"))),
		  statSockets_(static_cast<int32_t>(r.Const("game.const.stat_num_sockets"))),
		  socketRules_(r, dataTables_, itemIsType_, hasFlag_, itemLevel_, qualityRecord_, readWideStat_, unitKind_, unitData_, unitDataSet_,
		               unitClassId_, itemDataQuality_, itemDataFlags_, itemRows_, itemCount_, itemRecordCode_, itemTypeRows_, itemTypeCount_,
		               propertiesRows_, propertiesCount_, kindItem_, itemRecordStride_, itemTypeStride_, statSockets_) {}

	uint64_t Capabilities() const noexcept override { return ItemServiceCapabilityBit(ItemServiceCapability::SharedStashWrite); }

	bool Authoritative() noexcept override {
		int32_t role = 0;
		if (!TryRead(session_, sessionRole_, role)) {
			return false;
		}
		return role == sessionRoleOffline_ || role == (sessionRoleOffline_ | sessionRoleListenBit_);
	}

	bool BindSession(void* game, void* player, ItemSession& session) noexcept override {
		if (game == nullptr || player == nullptr || Call(unitGame_, nullptr, player) != game) {
			return false;
		}
		void* inventory = OwnInventory(player);
		if (inventory == nullptr) {
			return false;
		}
		void* client = Call(unitClient_, nullptr, player);
		if (client == nullptr) {
			return false;
		}
		void* clientGame   = nullptr;
		void* clientPlayer = nullptr;
		if (!TryRead(client, clientGame_, clientGame) || clientGame != game || !TryRead(client, clientPlayerUnit_, clientPlayer) ||
		    clientPlayer != player) {
			return false;
		}
		session.game      = game;
		session.client    = client;
		session.player    = player;
		session.inventory = inventory;
		return true;
	}

	bool ReadItemInfo(void* item, uint32_t sharedStashPage, ItemInfo& info) noexcept override {
		if (!HasItemData(item)) {
			return false;
		}
		const ItemLocation location = Location(item);
		bool               shared   = false;
		info.container              = Classify(item, location, shared);
		const uint32_t classId      = Read<uint32_t>(item, unitClassId_);
		const uint8_t* record       = Call(itemRecord_, nullptr, Read<uint8_t>(item, unitDataSet_), classId);
		info.code                   = record != nullptr ? Read<uint32_t>(record, itemRecordCode_) : 0;
		info.classId                = classId;
		info.runtimeId              = Read<uint32_t>(item, unitId_);
		info.inventoryPage          = location.page == 0xff ? -1 : location.page;
		info.sharedStashPage        = shared ? sharedStashPage : UINT32_MAX;
		info.bodyLocation           = location.extra;
		info.x                      = location.x;
		info.y                      = location.y;
		info.quality                = static_cast<D2RL::Items::Quality>(Call(quality_, 0, item));
		info.itemLevel              = static_cast<uint32_t>(Call(itemLevel_, 0, item));
		const bool    isGold        = Call(itemIsType_, 0, item, itemTypeGold_) != 0;
		const int32_t quantity      = shared ? Call(sharedStashQuantity_, uint8_t {0}, item)
		                                     : Call(readWideStat_, 0, item, static_cast<uint32_t>(isGold ? statGold_ : statQuantity_), 0u);
		info.quantity               = !isGold && Call(maxStack_, 0, item) < 1 ? 1 : quantity;
		info.durability             = Call(readWideStat_, 0, item, static_cast<uint32_t>(statDurability_), 0u);
		info.maximumDurability      = Call(readWideMaxDurability_, 0, item);
		info.qualityRecordId        = Call(qualityRecord_, 0, item);
		info.generationSeed         = Read<uint32_t>(item, unitGenerationSeed_);
		info.itemSeed               = Read<uint32_t>(ItemData(item), itemDataItemSeed_);
		const bool identified       = Call(hasFlag_, 0, item, itemFlagIdentified_) != 0;
		const bool ethereal         = Call(hasFlag_, 0, item, itemFlagEthereal_) != 0;
		info.stateFlags             = (ethereal ? 2u : 0u) | (identified ? 1u : 0u);
		info.socketCount            = static_cast<uint32_t>(std::max(Call(readWideStat_, 0, item, static_cast<uint32_t>(statSockets_), 0u), 0));
		info.socketedItemCount      = SocketedCount(item);
		for (int32_t i = 0; i < 3; ++i) {
			info.prefixIds[i] = static_cast<uint32_t>(Call(prefixId_, 0, item, i));
			info.suffixIds[i] = static_cast<uint32_t>(Call(suffixId_, 0, item, i));
		}
		return true;
	}

	void* SharedStashOwner(void* item) noexcept override {
		const void* data = ItemData(item);
		void*       inv  = nullptr;
		void*       owner = nullptr;
		if (data == nullptr || !TryRead(data, itemDataOwnerInventory_, inv) || inv == nullptr || !TryRead(inv, inventoryOwner_, owner) ||
		    owner == nullptr) {
			return nullptr;
		}
		uint32_t kind = 0;
		if (!TryRead(owner, unitKind_, kind) || kind != kindPlayer_) {
			return nullptr;
		}
		return Call(hasState_, 0, owner, stateSharedStash_) != 0 ? owner : nullptr;
	}

	uint32_t SharedStashPageOf(void* player, void* stashOwner, uint32_t& page) noexcept override {
		page = UINT32_MAX;
		if (player == nullptr || stashOwner == nullptr || Read<uint32_t>(player, unitKind_) != kindPlayer_) {
			return 3;
		}
		void* inventory = OwnInventory(player);
		if (inventory == nullptr) {
			return 3;
		}
		try {
			const uint32_t           visible  = Call(stashTabCount_, 0u);
			const uint32_t           targetId = UnitId(stashOwner);
			std::vector<const void*> seen;
			uint32_t                 index = 0;
			for (void* node = Call(firstStashTab_, nullptr, inventory); node != nullptr; node = Read<void*>(node, tabNext_)) {
				if (seen.size() >= MaxStashTabs || std::find(seen.begin(), seen.end(), node) != seen.end()) {
					return 3;
				}
				seen.push_back(node);
				const bool hidden = index >= visible || Read<uint8_t>(node, tabDisabled_) == 1 || Read<uint8_t>(node, tabHidden_) != 0;
				if (!hidden) {
					if (Read<uint32_t>(node, tabUnitId_) == targetId) {
						page = index;
						return 0;
					}
					++index;
				}
			}
			return 5;
		} catch (...) {
			return 3;
		}
	}

	uint32_t ResolveSharedStashPage(void* player, uint32_t page, void*& unit, void*& inventory) noexcept override {
		unit      = nullptr;
		inventory = nullptr;
		if (player == nullptr || Read<uint32_t>(player, unitKind_) != kindPlayer_) {
			return 3;
		}
		void* playerInv = OwnInventory(player);
		if (playerInv == nullptr) {
			return 3;
		}
		try {
			const uint32_t           visible = Call(stashTabCount_, 0u);
			std::vector<const void*> seen;
			uint32_t                 index = 0;
			for (void* node = Call(firstStashTab_, nullptr, playerInv); node != nullptr; node = Read<void*>(node, tabNext_)) {
				if (seen.size() >= MaxStashTabs || std::find(seen.begin(), seen.end(), node) != seen.end()) {
					return 3;
				}
				seen.push_back(node);
				const bool hidden = index >= visible || Read<uint8_t>(node, tabDisabled_) == 1 || Read<uint8_t>(node, tabHidden_) != 0;
				if (!hidden) {
					if (index == page) {
						const uint32_t tabUnitId = Read<uint32_t>(node, tabUnitId_);
						void*          stashUnit = units_.FindPlayer(tabUnitId);
						if (stashUnit == nullptr || Call(hasState_, 0, stashUnit, stateSharedStash_) == 0) {
							return 3;
						}
						void* stashInv = OwnInventory(stashUnit);
						if (stashInv == nullptr) {
							return 3;
						}
						unit      = stashUnit;
						inventory = stashInv;
						return 0;
					}
					++index;
				}
			}
			return 5;
		} catch (...) {
			return 3;
		}
	}

	ItemContainer Container(void* item) noexcept override {
		if (!HasItemData(item)) {
			return ItemContainer::Unknown;
		}
		bool shared = false;
		return Classify(item, Location(item), shared);
	}

	ItemLocation Location(void* item) noexcept override {
		alignas(8) uint8_t raw[MaxLocationSize] {};
		if (item == nullptr || locationSize_ > sizeof(raw) || !CallVoid(itemLocation_, reinterpret_cast<int32_t*>(raw), item)) {
			return ItemLocation {-1, 0xff, 0, 0, 0};
		}
		ItemLocation location;
		location.kind  = Read<int32_t>(raw, locationKind_);
		location.page  = Read<uint8_t>(raw, locationPage_);
		location.x     = Read<uint16_t>(raw, locationX_);
		location.y     = Read<uint16_t>(raw, locationY_);
		location.extra = Read<uint8_t>(raw, locationBody_);
		return location;
	}

	void* OwnerInventory(void* item) noexcept override { return Read<void*>(ItemData(item), itemDataOwnerInventory_); }

	void* InventoryOwner(void* inventory) noexcept override { return Read<void*>(inventory, inventoryOwner_); }

	int32_t Mode(void* item) noexcept override {
		int32_t mode = -1;
		(void)TryRead(item, unitMode_, mode);
		return mode;
	}

	bool HasItemData(void* item) noexcept override { return ItemData(item) != nullptr; }

	uint32_t UnitId(void* unit) noexcept override { return Read<uint32_t>(unit, unitId_); }

	bool IsGold(void* item) noexcept override { return item != nullptr && Call(itemIsType_, 0, item, itemTypeGold_) != 0; }

	int64_t Stat(void* unit, uint32_t stat) noexcept override {
		return unit != nullptr ? static_cast<int64_t>(Call(readWideStat_, 0, unit, stat, 0u)) : 0;
	}

	int32_t MaxStack(void* item) noexcept override { return item != nullptr ? Call(maxStack_, 0, item) : 0; }

	int32_t MaxDurability(void* item) noexcept override { return item != nullptr ? Call(readWideMaxDurability_, 0, item) : 0; }

	uint32_t MaxSockets(void* item) noexcept override {
		uint32_t sockets = 0;
		return gamedata::ComputeMaxSockets(socketRules_, item, sockets) == GameRead::Ok ? sockets : 0;
	}

	bool HasFlag(void* item, uint32_t flag) noexcept override {
		return item != nullptr && Call(hasFlag_, 0, item, static_cast<int32_t>(flag)) != 0;
	}

	uint32_t FlagWord(void* item) noexcept override { return Read<uint32_t>(ItemData(item), itemDataFlags_); }

	uint8_t PageByte(void* item) noexcept override { return Read<uint8_t>(ItemData(item), itemDataPageByte_); }

	uint32_t Quality(void* item) noexcept override { return item != nullptr ? static_cast<uint32_t>(Call(quality_, 0, item)) : 0; }

	uint32_t DataQuality(void* item) noexcept override { return Read<uint32_t>(ItemData(item), itemDataQuality_); }

	uint32_t ItemLevel(void* item) noexcept override { return Read<uint32_t>(ItemData(item), itemDataItemLevel_); }

	uint32_t QualityRecord(void* item) noexcept override {
		return item != nullptr ? static_cast<uint32_t>(Call(qualityRecord_, 0, item)) : 0;
	}

	uint32_t Prefix(void* item, uint32_t index) noexcept override {
		return item != nullptr ? static_cast<uint32_t>(Call(prefixId_, 0, item, static_cast<int32_t>(index))) : 0;
	}

	uint32_t Suffix(void* item, uint32_t index) noexcept override {
		return item != nullptr ? static_cast<uint32_t>(Call(suffixId_, 0, item, static_cast<int32_t>(index))) : 0;
	}

	uint32_t GenerationSeed(void* item) noexcept override { return Read<uint32_t>(item, unitGenerationSeed_); }

	uint32_t ItemSeed(void* item) noexcept override { return Read<uint32_t>(ItemData(item), itemDataItemSeed_); }

	uint32_t SocketedCount(void* item) noexcept override {
		if (item == nullptr || (Read<uint32_t>(item, unitFlags2_) & flagSocketed_) == 0) {
			return 0;
		}
		void* inventory = OwnInventory(item);
		return inventory != nullptr ? Read<uint32_t>(inventory, inventoryItemCount_) : 0;
	}

	bool ItemSize(void* item, uint8_t& width, uint8_t& height) noexcept override {
		width  = 0;
		height = 0;
		return item != nullptr && CallVoid(itemSize_, item, &width, &height, __FILE__, __LINE__);
	}

	uint32_t ItemType(void* item) noexcept override { return item != nullptr ? static_cast<uint32_t>(Call(itemType_, 0, item)) : 0; }

	void* CursorItem(void* inventory) noexcept override {
		return inventory != nullptr ? Call(cursorItem_, nullptr, inventory) : nullptr;
	}

	void SetCursorItem(void* inventory, void* item) noexcept override {
		if (inventory != nullptr) {
			(void)CallVoid(setCursorItem_, inventory, item);
		}
	}

	bool RemoveFromInventory(void* item) noexcept override { return item != nullptr && Call(removeItem_, 0, item) == 1; }

	void SetMode(void* item, int32_t mode) noexcept override {
		if (item != nullptr) {
			(void)Call(setUnitMode_, 0, item, mode);
		}
	}

	void SetBodyLocation(void* item, uint8_t value) noexcept override {
		if (item != nullptr) {
			(void)CallVoid(setBodyLocation_, item, value);
		}
	}

	void SetInventoryPage(void* item, uint8_t page) noexcept override {
		if (item != nullptr) {
			(void)CallVoid(setInventoryPage_, item, page);
		}
	}

	void SetPageByte(void* item, uint8_t value) noexcept override {
		if (item != nullptr) {
			(void)CallVoid(setPageByte_, item, value);
		}
	}

	bool PlaceInGrid(void* inventory, void* item, uint32_t x, uint32_t y, int32_t grid, uint8_t page) noexcept override {
		return inventory != nullptr && item != nullptr && Call(placeInGrid_, 0, inventory, item, x, y, grid, 0u, page) == 1;
	}

	int32_t GridIndex(void* owner, uint8_t page) noexcept override {
		uint8_t bank = 0;
		if (owner == nullptr || !TryRead(owner, unitDataSet_, bank)) {
			return -1;
		}
		return Call(gridIndex_, -1, owner, static_cast<uint32_t>(page), static_cast<uint8_t>(bank != 1));
	}

	void GridSize(void* owner, int32_t grid, uint32_t& width, uint32_t& height) noexcept override {
		width  = 0;
		height = 0;
		uint8_t bank = 0;
		if (owner == nullptr || gridInfoSize_ > MaxGridInfoSize || !TryRead(owner, unitDataSet_, bank)) {
			return;
		}
		alignas(8) uint8_t record[MaxGridInfoSize] {};
		if (!CallVoid(gridSize_, bank, grid, 0u, record)) {
			return;
		}
		width  = Read<uint8_t>(record, gridInfoColumns_);
		height = Read<uint8_t>(record, gridInfoRows_);
	}

	bool CellsFree(void* inventory, uint8_t page, uint32_t gw, uint32_t gh, uint32_t x, uint32_t y, uint32_t w,
	               uint32_t h) noexcept override {
		if (inventory == nullptr || w == 0 || h == 0 || !(y < gh && x < gw && h <= gh - y && w <= gw - x)) {
			return false;
		}
		if (IsSharedStashInventory(inventory)) {
			return SharedCellsFree(inventory, page, gw, gh, x, y, w, h);
		}
		uint32_t     gridW = 0;
		uint32_t     gridH = 0;
		void* const* cells = nullptr;
		switch (PageGrid(inventory, page, gridW, gridH, cells)) {
		case PageGridRead::Missing:
		case PageGridRead::Empty:
			return true;
		case PageGridRead::Unusable:
		case PageGridRead::Fault:
			return false;
		case PageGridRead::Cells:
			break;
		}
		if (gridW != gw || gridH != gh) {
			return false;
		}
		return CellsRectangleFree(cells, gw, x, y, w, h);
	}

	uint32_t GridModel(void* inventory, uint8_t page, uint32_t width, uint32_t height, std::vector<void*>& cells) noexcept override {
		if (inventory == nullptr || width == 0 || height == 0) {
			return 1;
		}
		const size_t count = static_cast<size_t>(width) * height;
		try {
			cells.assign(count, nullptr);
		} catch (...) {
			return 3;
		}
		if (IsSharedStashInventory(inventory)) {
			return SharedGridModel(inventory, page, width, height, cells);
		}
		uint32_t     gridW = 0;
		uint32_t     gridH = 0;
		void* const* src   = nullptr;
		switch (PageGrid(inventory, page, gridW, gridH, src)) {
		case PageGridRead::Missing:
		case PageGridRead::Empty:
			return 0;
		case PageGridRead::Fault:
			return 3;
		case PageGridRead::Unusable:
			return 2;
		case PageGridRead::Cells:
			break;
		}
		if (gridW != width || gridH != height) {
			return 2;
		}
		return CopyPointers(src, cells.data(), count) ? 0 : 3;
	}

	CustomPageView CurrentCustomPage() noexcept override {
		GameDataServices* services = GameDataServices::Current();
		if (services == nullptr) {
			return {};
		}
		InventoryProvider&             pages = services->Inventory();
		const InventoryProvider::PageUse use = pages.AcquirePageUse();
		CustomPageView                 view {use.handle, use.handle != 0 && pages.PageUseValid(use), use.width, use.height};
		pages.ReleasePageUse(use);
		return view;
	}

	uint32_t CustomPagePolicy(uint64_t handle, void* item, uint32_t& verdict) noexcept override {
		verdict                    = 0;
		GameDataServices* services = GameDataServices::Current();
		if (services == nullptr) {
			return static_cast<uint32_t>(D2RL::Inventory::Result::Unavailable);
		}
		D2RL::Inventory::ItemPolicyDecision decision = D2RL::Inventory::ItemPolicyDecision::Unknown;
		const D2RL::Inventory::Result       rc =
			services->Inventory().EvaluateItemPolicy(handle, item, D2RL::Inventory::ItemPlacementReason::LocalMove, &decision);
		verdict = static_cast<uint32_t>(decision);
		return static_cast<uint32_t>(rc);
	}

	void SetStat(void* unit, uint32_t stat, int64_t value) noexcept override {
		if (unit != nullptr) {
			(void)Call(setWideStat_, false, unit, stat, static_cast<int32_t>(value), 0u);
		}
	}

	void SetFlag(void* item, uint32_t flag, bool on) noexcept override {
		if (item != nullptr) {
			(void)CallVoid(setFlag_, item, flag, on ? 1u : 0u);
		}
	}

	void SetFlagWord(void* item, uint32_t flags) noexcept override { (void)Write(ItemData(item), itemDataFlags_, flags); }

	void MakeEthereal(void* item) noexcept override {
		if (item != nullptr) {
			(void)CallVoid(makeEthereal_, item);
		}
	}

	void SetSockets(void* item, uint32_t count) noexcept override {
		if (item != nullptr) {
			(void)Call(setSockets_, 0, item, count);
		}
	}

	void SetItemLevel(void* item, uint32_t level) noexcept override { (void)Write(ItemData(item), itemDataItemLevel_, level); }

	void FreeItem(void* game, void* item) noexcept override {
		if (game != nullptr && item != nullptr) {
			(void)CallVoid(freeItem_, game, item);
		}
	}

	void RemoveGroundItem(void* game, void* item) noexcept override {
		if (game != nullptr && item != nullptr) {
			(void)CallVoid(removeGroundItem_, game, item);
		}
	}

	void MarkInventoryChanged(void* unit) noexcept override {
		if (unit != nullptr) {
			(void)CallVoid(markChanged_, unit, 1u);
		}
	}

	void SyncPlayer(void* game, void* player) noexcept override {
		if (game != nullptr && player != nullptr) {
			(void)CallVoid(syncPlayer_, game, player, 0u);
		}
	}

	void SendItemAction(void* game, void* unit, void* item, uint32_t action, uint32_t a5, uint32_t a6, uint8_t page, uint8_t extra,
	                    uint32_t xy) noexcept override {
		if (game != nullptr && item != nullptr) {
			(void)CallVoid(sendItemAction_, game, unit, item, action, a5, a6, page, extra, xy);
		}
	}

	void SendItemStat(void* item, void* client, uint32_t stat, int64_t value) noexcept override {
		if (item != nullptr) {
			(void)Call(sendWideItemStat_, 0, item, client, 1, stat, static_cast<int32_t>(value), 0u);
		}
	}

	void SendCursorCleared(void* client, void* player) noexcept override {
		if (client != nullptr && player != nullptr) {
			(void)CallVoid(sendCursorCleared_, client, player);
		}
	}

	bool Tables(void* player, ItemTableInfo& info) noexcept override {
		info = {};
		uint8_t bank = 0;
		if (player == nullptr || !TryRead(player, unitDataSet_, bank)) {
			return false;
		}
		const uint8_t* tables = Call(dataTables_, nullptr, static_cast<uint32_t>(bank));
		if (tables == nullptr) {
			return false;
		}
		info.propertyRows       = Read<uint64_t>(tables, propertiesCount_);
		info.setRows            = Read<uint64_t>(tables, setItemsCount_);
		info.uniqueRows         = Read<uint64_t>(tables, uniqueItemsCount_);
		const uint8_t* base     = Read<const uint8_t*>(tables, magicAffixRows_);
		const uint64_t count    = Read<uint64_t>(tables, magicAffixCount_);
		info.affixRows          = count;
		const uint8_t* sufBegin = Read<const uint8_t*>(tables, magicAffixSuffixBegin_);
		const uint8_t* preBegin = Read<const uint8_t*>(tables, magicAffixPrefixBegin_);
		const uint8_t* autBegin = Read<const uint8_t*>(tables, magicAffixAutomagicBegin_);
		if (count != 0 && base != nullptr && affixRowStride_ != 0 && sufBegin == base && preBegin >= sufBegin && autBegin >= preBegin) {
			const uintptr_t suffixBytes = static_cast<uintptr_t>(preBegin - sufBegin);
			const uintptr_t prefixBytes = static_cast<uintptr_t>(autBegin - preBegin);
			if (suffixBytes % affixRowStride_ == 0 && prefixBytes % affixRowStride_ == 0) {
				const uint64_t sRows = suffixBytes / affixRowStride_;
				const uint64_t pRows = prefixBytes / affixRowStride_;
				if (sRows <= count && pRows <= count - sRows && sRows <= UINT32_MAX && pRows <= UINT32_MAX) {
					info.affixLayout = true;
					info.suffixRows  = static_cast<uint32_t>(sRows);
					info.prefixRows  = static_cast<uint32_t>(pRows);
				}
			}
		}
		return true;
	}

	bool FindItemClass(void* player, uint32_t code, uint32_t& classId) noexcept override {
		classId = 0;
		uint8_t bank = 0;
		if (player == nullptr || itemRecordStride_ == 0 || !TryRead(player, unitDataSet_, bank)) {
			return false;
		}
		const uint8_t* tables = Call(dataTables_, nullptr, static_cast<uint32_t>(bank));
		if (tables == nullptr) {
			return false;
		}
		const uint8_t* rows  = Read<const uint8_t*>(tables, itemRows_);
		const uint64_t count = Read<uint64_t>(tables, itemCount_);
		if (rows == nullptr) {
			return false;
		}
		const uint64_t limit = std::min<uint64_t>(count, UINT32_MAX);
		for (uint64_t i = 0; i < limit; ++i) {
			if (Read<uint32_t>(rows + static_cast<size_t>(i) * itemRecordStride_, itemRecordCode_) == code) {
				classId = static_cast<uint32_t>(i);
				return true;
			}
		}
		return false;
	}

	uint8_t* UniqueBitmap(void* game) noexcept override {
		return game != nullptr ? static_cast<uint8_t*>(game) + gameUniqueBitmap_ : nullptr;
	}

	uint32_t DrawSeed(void* game) noexcept override {
		if (game == nullptr) {
			return 0;
		}
		uint8_t* seedPair = static_cast<uint8_t*>(game) + gameSeed_;
		uint32_t lo       = 0;
		uint32_t hi       = 0;
		if (!TryRead(seedPair, seedLo_, lo) || !TryRead(seedPair, seedHi_, hi)) {
			return 0;
		}
		const uint64_t next = static_cast<uint64_t>(lo) * seedMultiplier_ + hi;
		const uint32_t newLo = static_cast<uint32_t>(next);
		const uint32_t newHi = static_cast<uint32_t>(next >> 32);
		(void)Write(seedPair, seedLo_, newLo);
		(void)Write(seedPair, seedHi_, newHi);
		return newLo;
	}

	bool DropPosition(void* player, uint32_t& x, uint32_t& y) noexcept override {
		x = 0;
		y = 0;
		if (player == nullptr) {
			return false;
		}
		int32_t xy[2] {};
		if (!CallVoid(unitPositionXy_, player, xy) || xy[0] < 0 || xy[1] < 0) {
			return false;
		}
		x = static_cast<uint32_t>(xy[0]);
		y = static_cast<uint32_t>(xy[1]);
		return true;
	}

	void* Room(void* player) noexcept override { return player != nullptr ? Call(unitRoom_, nullptr, player) : nullptr; }

	void* SpawnItem(void* game, const NativeItemCreate& block, bool deterministic) noexcept override {
		if (game == nullptr || itemCreateBlockSize_ == 0 || itemCreateBlockSize_ > MaxCreateBlockSize) {
			return nullptr;
		}
		alignas(8) uint8_t raw[MaxCreateBlockSize] {};
		const auto put = [&](size_t offset, const void* src, size_t size) {
			if (offset <= itemCreateBlockSize_ && size <= itemCreateBlockSize_ - offset) {
				std::memcpy(raw + offset, src, size);
			}
		};
		put(createSource_, &block.source, sizeof(block.source));
		put(createGame_, &block.game, sizeof(block.game));
		put(createItemLevel_, &block.itemLevel, sizeof(block.itemLevel));
		put(createClassId_, &block.classId, sizeof(block.classId));
		put(createSpawnType_, &block.spawnType, sizeof(block.spawnType));
		put(createX_, &block.x, sizeof(block.x));
		put(createY_, &block.y, sizeof(block.y));
		put(createRoom_, &block.room, sizeof(block.room));
		put(createForce_, &block.force, sizeof(block.force));
		put(createQuality_, &block.quality, sizeof(block.quality));
		put(createRecordId_, &block.recordId, sizeof(block.recordId));
		put(createItemFlags_, &block.itemFlags, sizeof(block.itemFlags));
		put(createSeed_, &block.seed, sizeof(block.seed));
		put(createItemSeed_, &block.itemSeed, sizeof(block.itemSeed));
		put(createQuantity_, &block.quantity, sizeof(block.quantity));
		put(createPrefixes_, block.prefixes, sizeof(block.prefixes));
		put(createSuffixes_, block.suffixes, sizeof(block.suffixes));
		put(createFlags2_, &block.flags2, sizeof(block.flags2));
		return Call(spawnItem_, nullptr, game, static_cast<const void*>(raw), deterministic ? 1u : 0u);
	}

	void ApplyProperty(void* item, const PropertySpec& property) noexcept override {
		if (item != nullptr) {
			const int32_t prop[4] = {
				static_cast<int32_t>(property.propertyId),
				property.parameter,
				property.minimum,
				property.maximum,
			};
			(void)CallVoid(applyProperty_, item, prop);
		}
	}

	bool Guid(void* item, std::array<uint8_t, 16>& guid) noexcept override {
		guid.fill(0);
		return item != nullptr && Call(itemGetGuid_, 0, item, guid.data()) != 0;
	}

	void* CloneItem(void* game, void* item) noexcept override {
		return game != nullptr && item != nullptr ? Call(cloneItem_, nullptr, game, item) : nullptr;
	}

	bool ReadCloneKey(void* item, ItemCloneKey& key) noexcept override {
		void* data = ItemData(item);
		if (data == nullptr) {
			return false;
		}
		void* inventory = nullptr;
		const bool ok = TryRead(data, itemDataOwnerInventory_, inventory) && TryRead(item, unitClassId_, key.classId) &&
		                TryRead(item, unitDataSet_, key.selector) && TryRead(data, itemDataItemLevel_, key.itemLevel) &&
		                TryRead(data, itemDataVersion_, key.version) && TryRead(data, itemDataQuality_, key.quality) &&
		                TryRead(data, itemDataSeed_, key.seedLow) && TryRead(data, itemDataSeedSecondary_, key.seedHigh);
		key.detached = inventory == nullptr;
		return ok;
	}

	void SetSeeds(void* item, uint32_t low, uint32_t high) noexcept override {
		void* data = ItemData(item);
		(void)Write(data, itemDataSeed_, low);
		(void)Write(data, itemDataSeedSecondary_, high);
	}

	bool SnapshotIdentity(void*, std::vector<uint8_t>&) noexcept override { return false; }

	bool SnapshotStats(void*, StatSnapshot&) noexcept override { return false; }

	AffixAugmentFailure ApplyAffix(void*, AffixSelection, AffixKind, uint32_t, const AffixLimits&, AppliedAffix&,
	                               bool& touched) noexcept override {
		touched = false;
		return AffixAugmentFailure::NativeApplyFailed;
	}

private:
	enum class PageGridRead { Missing, Empty, Cells, Unusable, Fault };

	static constexpr size_t   MaxStashTabs       = 0xfff;
	static constexpr uint32_t MaxInventoryItems  = 0xffff;
	static constexpr size_t   MaxLocationSize    = 64;
	static constexpr size_t   MaxGridInfoSize    = 64;
	static constexpr size_t   MaxCreateBlockSize = 512;

	void* ItemData(void* item) const noexcept {
		uint32_t kind = 0;
		void*    data = nullptr;
		if (item == nullptr || !TryRead(item, unitKind_, kind) || kind != kindItem_ || !TryRead(item, unitData_, data)) {
			return nullptr;
		}
		return data;
	}

	void* OwnInventory(void* unit) noexcept {
		if (unit == nullptr) {
			return nullptr;
		}
		void* inventory = Call(unitInventory_, nullptr, unit, __FILE__, __LINE__);
		if (inventory == nullptr) {
			return nullptr;
		}
		uint32_t tag   = 0;
		void*    owner = nullptr;
		return TryRead(inventory, inventoryTag_, tag) && tag == inventoryTagValue_ && TryRead(inventory, inventoryOwner_, owner) &&
		               owner == unit
		           ? inventory
		           : nullptr;
	}

	bool IsSharedStashInventory(void* inventory) noexcept {
		void* owner = nullptr;
		return TryRead(inventory, inventoryOwner_, owner) && owner != nullptr && Call(hasState_, 0, owner, stateSharedStash_) != 0;
	}

	ItemContainer Classify(void* item, const ItemLocation& location, bool& shared) noexcept {
		shared              = false;
		const uint32_t mode = Read<uint32_t>(item, unitMode_);
		if (mode == modeStored_) {
			if (SharedStashOwner(item) != nullptr) {
				shared = true;
				return ItemContainer::SharedStash;
			}
			const uint32_t page = location.page;
			if (page == pageInventory_) return ItemContainer::Inventory;
			if (page == pageEquipment_) return ItemContainer::Equipment;
			if (page == pageTrade_) return ItemContainer::Trade;
			if (page == pageCube_) return ItemContainer::Cube;
			if (page == pageStash_) return ItemContainer::PersonalStash;
			if (page == pageBelt_) return ItemContainer::Belt;
			if (page == pageCustom_) return ItemContainer::CustomPage;
			return ItemContainer::Unknown;
		}
		if (mode == modeEquipped_) return ItemContainer::Equipment;
		if (mode == modeBelt_) return ItemContainer::Belt;
		if (mode == modeGround_) return ItemContainer::Ground;
		if (mode == modeCursor_) return ItemContainer::Cursor;
		return ItemContainer::Unknown;
	}

	PageGridRead PageGrid(void* inventory, uint8_t page, uint32_t& w, uint32_t& h, void* const*& cells) const noexcept {
		uint64_t count = 0;
		if (!TryRead(inventory, inventoryGridCount_, count)) {
			return PageGridRead::Fault;
		}
		const uint64_t index = static_cast<uint64_t>(page) + gridPageBias_;
		if (count <= index) {
			return PageGridRead::Missing;
		}
		const uint8_t* grids = nullptr;
		if (!TryRead(inventory, inventoryGrids_, grids) || grids == nullptr) {
			return PageGridRead::Fault;
		}
		const uint8_t* entry = grids + static_cast<size_t>(index) * gridStride_;
		uint8_t        gw    = 0;
		uint8_t        gh    = 0;
		void**         array = nullptr;
		if (!TryRead(entry, gridWidth_, gw) || !TryRead(entry, gridHeight_, gh) || !TryRead(entry, gridCells_, array)) {
			return PageGridRead::Fault;
		}
		if (array == nullptr) {
			// When the cell pointer is null, check any leading header qwords before declaring the page empty.
			if (gridWidth_ >= 2 * sizeof(uint64_t)) {
				uint64_t first  = 0;
				uint64_t second = 0;
				if (!TryRead(entry, 0, first) || !TryRead(entry, sizeof(uint64_t), second)) {
					return PageGridRead::Fault;
				}
				return first == 0 && second == 0 ? PageGridRead::Empty : PageGridRead::Unusable;
			}
			return gw == 0 && gh == 0 ? PageGridRead::Empty : PageGridRead::Unusable;
		}
		w     = gw;
		h     = gh;
		cells = array;
		return PageGridRead::Cells;
	}

	static bool CellsRectangleFree(void* const* cells, uint32_t gw, uint32_t x, uint32_t y, uint32_t w, uint32_t h) noexcept {
		__try {
			for (uint32_t yy = y; yy < y + h; ++yy) {
				for (uint32_t xx = x; xx < x + w; ++xx) {
					if (cells[static_cast<size_t>(yy) * gw + xx] != nullptr) {
						return false;
					}
				}
			}
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	bool SharedCellsFree(void* inventory, uint8_t page, uint32_t gw, uint32_t gh, uint32_t x, uint32_t y, uint32_t w,
	                     uint32_t h) noexcept {
		void* item = nullptr;
		(void)TryRead(inventory, inventoryFirstItem_, item);
		for (uint32_t steps = 0; item != nullptr; ++steps) {
			if (steps > MaxInventoryItems) {
				return false;
			}
			void* data  = ItemData(item);
			void* owner = nullptr;
			void* next  = nullptr;
			if (data == nullptr || !TryRead(data, itemDataOwnerInventory_, owner) || owner != inventory ||
			    !TryRead(data, itemDataNext_, next)) {
				return false;
			}
			const ItemLocation loc = Location(item);
			if (loc.kind == gamedata::LocationStored && loc.page == page) {
				uint8_t iw = 0;
				uint8_t ih = 0;
				if (!ItemSize(item, iw, ih) || iw == 0 || ih == 0 || gw <= loc.x || gh <= loc.y || gw - loc.x < iw ||
				    gh - loc.y < ih) {
					return false;
				}
				if (loc.y < h + y && loc.x < w + x && x < iw + static_cast<uint32_t>(loc.x) &&
				    y < ih + static_cast<uint32_t>(loc.y)) {
					return false;
				}
			}
			item = next;
		}
		return true;
	}

	uint32_t SharedGridModel(void* inventory, uint8_t page, uint32_t width, uint32_t height, std::vector<void*>& cells) noexcept {
		void* item = nullptr;
		(void)TryRead(inventory, inventoryFirstItem_, item);
		for (uint32_t steps = 0; item != nullptr; ++steps) {
			if (steps > MaxInventoryItems) {
				return 3;
			}
			void* data  = ItemData(item);
			void* owner = nullptr;
			void* next  = nullptr;
			if (data == nullptr || !TryRead(data, itemDataOwnerInventory_, owner) || owner != inventory ||
			    !TryRead(data, itemDataNext_, next)) {
				return 3;
			}
			const ItemLocation loc = Location(item);
			if (loc.kind == gamedata::LocationStored && loc.page == page) {
				uint8_t iw = 0;
				uint8_t ih = 0;
				if (!ItemSize(item, iw, ih) || iw == 0 || ih == 0 || loc.x >= width || loc.y >= height || width - loc.x < iw ||
				    height - loc.y < ih) {
					return 3;
				}
				for (uint32_t yy = loc.y; yy < static_cast<uint32_t>(loc.y) + ih; ++yy) {
					for (uint32_t xx = loc.x; xx < static_cast<uint32_t>(loc.x) + iw; ++xx) {
						void*& slot = cells[static_cast<size_t>(yy) * width + xx];
						if (slot != nullptr) {
							return 3;
						}
						slot = item;
					}
				}
			}
			item = next;
		}
		return 0;
	}

	gamedata::GameUnits&     units_;
	ReadWideUnitStatFn       readWideStat_;
	ReadWideMaxDurabilityFn  readWideMaxDurability_;
	SetWideUnitStatFn        setWideStat_;
	AssignSendWideItemStatFn sendWideItemStat_;
	UnitPtrFn                unitGame_;
	UnitPtrFn                unitClient_;
	UnitInventoryFn          unitInventory_;
	HasStateFn               hasState_;
	ItemLocationFn           itemLocation_;
	DataTablesFn             dataTables_;
	ItemRecordFn             itemRecord_;
	ItemIndexFn              itemIsType_;
	ItemByteFn               sharedStashQuantity_;
	ItemIntFn                maxStack_;
	ItemIndexFn              hasFlag_;
	ItemIntFn                quality_;
	ItemIntFn                itemLevel_;
	ItemIntFn                qualityRecord_;
	ItemIndexFn              prefixId_;
	ItemIndexFn              suffixId_;
	CountFn                  stashTabCount_;
	UnitPtrFn                firstStashTab_;
	ItemSizeFn               itemSize_;
	ItemIntFn                itemType_;
	UnitPtrFn                cursorItem_;
	SetCursorItemFn          setCursorItem_;
	ItemIntFn                removeItem_;
	SetUnitModeFn            setUnitMode_;
	ItemSetByteFn            setBodyLocation_;
	ItemSetByteFn            setInventoryPage_;
	ItemSetByteFn            setPageByte_;
	PlaceInGridFn            placeInGrid_;
	GridIndexFn              gridIndex_;
	GridSizeFn               gridSize_;
	SetFlagFn                setFlag_;
	ItemVoidFn               makeEthereal_;
	ItemSetSocketsFn         setSockets_;
	GameItemFn               freeItem_;
	GameItemFn               removeGroundItem_;
	MarkChangedFn            markChanged_;
	SyncPlayerFn             syncPlayer_;
	SendItemActionFn         sendItemAction_;
	SendCursorClearedFn      sendCursorCleared_;
	UnitPositionXyFn         unitPositionXy_;
	UnitPtrFn                unitRoom_;
	ServerSpawnItemFn        spawnItem_;
	ItemApplyPropertyFn      applyProperty_;
	ItemGetGuidFn            itemGetGuid_;
	ServerCloneItemFn        cloneItem_;
	void*                    session_;
	size_t                   sessionRole_, clientGame_, clientPlayerUnit_;
	size_t                   gameSeed_, gameUniqueBitmap_, seedLo_, seedHi_;
	size_t                   unitKind_, unitId_, unitMode_, unitData_, unitDataSet_, unitClassId_, unitGenerationSeed_, unitFlags2_;
	size_t                   itemDataQuality_, itemDataSeed_, itemDataSeedSecondary_, itemDataItemSeed_, itemDataFlags_;
	size_t                   itemDataItemLevel_, itemDataVersion_, itemDataPageByte_, itemDataOwnerInventory_, itemDataNext_;
	size_t                   inventoryTag_, inventoryFirstItem_, inventoryOwner_, inventoryItemCount_, inventoryGrids_, inventoryGridCount_;
	size_t                   gridWidth_, gridHeight_, gridCells_, gridInfoColumns_, gridInfoRows_;
	size_t                   locationKind_, locationPage_, locationX_, locationY_, locationBody_;
	size_t                   tabUnitId_, tabHidden_, tabDisabled_, tabNext_;
	size_t                   itemRecordCode_, itemRows_, itemCount_, itemTypeRows_, itemTypeCount_;
	size_t                   propertiesRows_, propertiesCount_, setItemsCount_, uniqueItemsCount_;
	size_t                   magicAffixRows_, magicAffixCount_, magicAffixPrefixBegin_, magicAffixSuffixBegin_, magicAffixAutomagicBegin_;
	size_t                   createSource_, createGame_, createItemLevel_, createClassId_, createSpawnType_, createX_, createY_;
	size_t                   createRoom_, createForce_, createQuality_, createRecordId_, createItemFlags_, createSeed_, createItemSeed_;
	size_t                   createQuantity_, createPrefixes_, createSuffixes_, createFlags2_;
	int32_t                  sessionRoleOffline_, sessionRoleListenBit_;
	uint64_t                 seedMultiplier_;
	uint32_t                 locationSize_, gridInfoSize_, itemCreateBlockSize_, inventoryTagValue_, gridStride_, gridPageBias_;
	uint32_t                 itemRecordStride_, itemTypeStride_, affixRowStride_;
	uint32_t                 kindPlayer_, kindItem_;
	uint32_t                 modeStored_, modeEquipped_, modeBelt_, modeGround_, modeCursor_;
	uint32_t                 pageInventory_, pageEquipment_, pageTrade_, pageCube_, pageStash_, pageBelt_, pageCustom_;
	int32_t                  stateSharedStash_;
	uint32_t                 flagSocketed_;
	int32_t                  itemFlagIdentified_, itemFlagEthereal_, itemTypeGold_;
	int32_t                  statGold_, statQuantity_, statDurability_, statSockets_;
	SocketRuleAdapter        socketRules_;
};

}

std::unique_ptr<gamedata::ItemGame> CreateItemGame(const GameSymbols& symbols, gamedata::GameUnits& units, std::string& missing) {
	Resolver r(symbols, missing);
	auto     game = std::make_unique<SymbolItemGame>(r, units);
	return r.Ok() ? std::move(game) : nullptr;
}

}
