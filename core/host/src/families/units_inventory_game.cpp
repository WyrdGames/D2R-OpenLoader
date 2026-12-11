#include "units_inventory_game.h"

#include <openloader/core/game_symbols.h>

#include <excpt.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

namespace openloader::core {

namespace {

using D2RL::Inventory::Result;
using D2RL::Items::ItemInfo;
using gamedata::ItemIdentity;

// Native reads and calls run under a structured-exception guard: a unit freed under us reads as absent.
bool ReadBytes(const void* base, size_t offset, void* out, size_t size) noexcept {
	__try {
		std::memcpy(out, static_cast<const uint8_t*>(base) + offset, size);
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
	if (base != nullptr) {
		(void)ReadBytes(base, offset, &value, sizeof(T));
	}
	return value;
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
void CallVoid(void (*fn)(A...), std::type_identity_t<A>... args) noexcept {
	__try {
		fn(args...);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

template <class... A>
bool CallVoidOk(void (*fn)(A...), std::type_identity_t<A>... args) noexcept {
	__try {
		fn(args...);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

// Resolves each symbol and remembers the first one that is not bound.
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

using FindServerUnitFn = void* (*)(void* game, int32_t type, uint32_t id);
using FindClientUnitFn = void* (*)(uint32_t id, int32_t type);
using LocalIndexFn     = uint32_t (*)();
using PlayerByIndexFn  = void* (*)(uint32_t index);
using HasStateFn       = int32_t (*)(void* unit, int32_t state);

// Port of GameUnits: finds units and reads the identity fields handles are built from.
class SymbolUnits final : public gamedata::GameUnits {
public:
	SymbolUnits(Resolver& r, const gamedata::GameData& game)
		: game_(game),
		  findServer_(r.Fn<FindServerUnitFn>("game.fn.server_find_unit")),
		  findClient_(r.Fn<FindClientUnitFn>("game.fn.client_find_unit")),
		  localIndex_(r.Fn<LocalIndexFn>("game.fn.client_local_player_index")),
		  playerByIndex_(r.Fn<PlayerByIndexFn>("game.fn.client_player_by_index")),
		  hasState_(r.Fn<HasStateFn>("game.fn.unit_has_state")),
		  kind_(r.Field("game.field.unit.kind")),
		  id_(r.Field("game.field.unit.id")),
		  data_(r.Field("game.field.unit.data")),
		  seed0_(r.Field("game.field.item_data.seed")),
		  seed1_(r.Field("game.field.item_data.seed_secondary")),
		  ownerInventory_(r.Field("game.field.item_data.owner_inventory")),
		  inventoryOwner_(r.Field("game.field.inventory.owner")),
		  kindPlayer_(static_cast<int32_t>(r.Const("game.const.unit_kind_player"))),
		  kindItem_(static_cast<int32_t>(r.Const("game.const.unit_kind_item"))),
		  stateSharedStash_(static_cast<int32_t>(r.Const("game.const.state_shared_stash"))) {}

	void* LocalPlayer() noexcept override {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr || !runtime->OnUiThread()) {
			return nullptr;
		}
		void* unit = Call(playerByIndex_, nullptr, Call(localIndex_, 0u));
		return IsKind(unit, kindPlayer_) ? unit : nullptr;
	}

	void* FindPlayer(uint32_t unitId) noexcept override {
		void* unit = Find(kindPlayer_, unitId);
		return IsKind(unit, kindPlayer_) && Read<uint32_t>(unit, id_) == unitId ? unit : nullptr;
	}

	void* FindItem(const ItemIdentity& identity) noexcept override {
		void*        unit = Find(kindItem_, identity.unitId);
		ItemIdentity found;
		if (!ReadIdentity(unit, found, false)) {
			return nullptr;
		}
		return found.unitId == identity.unitId && found.seed0 == identity.seed0 && found.seed1 == identity.seed1 ? unit : nullptr;
	}

	uint32_t PlayerUnitId(void* player) noexcept override { return player != nullptr ? Read<uint32_t>(player, id_) : 0; }

	bool ReadItemIdentity(void* item, ItemIdentity& identity) noexcept override { return ReadIdentity(item, identity, true); }

private:
	void* Find(int32_t type, uint32_t id) noexcept {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr) {
			return nullptr;
		}
		if (void* scheduled = runtime->ScheduledGame(); scheduled != nullptr) {
			return Call(findServer_, nullptr, scheduled, type, id);
		}
		return runtime->OnUiThread() ? Call(findClient_, nullptr, id, type) : nullptr;
	}

	bool IsKind(const void* unit, int32_t kind) const noexcept {
		return unit != nullptr && Read<int32_t>(unit, kind_) == kind;
	}

	// The owner is the player holding the item, except a shared-stash tab body, which does not count as one.
	bool ReadIdentity(void* item, ItemIdentity& identity, bool withOwner) noexcept {
		if (!IsKind(item, kindItem_)) {
			return false;
		}
		const void* data = Read<void*>(item, data_);
		if (data == nullptr) {
			return false;
		}
		identity        = {};
		identity.unitId = Read<uint32_t>(item, id_);
		identity.seed0  = Read<uint32_t>(data, seed0_);
		identity.seed1  = Read<uint32_t>(data, seed1_);
		if (!withOwner) {
			return true;
		}
		const void* inventory = Read<void*>(data, ownerInventory_);
		void*       owner     = inventory != nullptr ? Read<void*>(inventory, inventoryOwner_) : nullptr;
		if (IsKind(owner, kindPlayer_) && Call(hasState_, 1, owner, stateSharedStash_) == 0) {
			identity.ownerUnitId = PlayerUnitId(owner);
		}
		return true;
	}

	const gamedata::GameData& game_;
	FindServerUnitFn          findServer_;
	FindClientUnitFn          findClient_;
	LocalIndexFn              localIndex_;
	PlayerByIndexFn           playerByIndex_;
	HasStateFn                hasState_;
	size_t                    kind_, id_, data_, seed0_, seed1_, ownerInventory_, inventoryOwner_;
	int32_t                   kindPlayer_, kindItem_, stateSharedStash_;
};

using UnitInventoryFn = void* (*)(void* unit, const char* file, int line);
using InventoryItemFn = void* (*)(void* inventory);
using EquippedItemFn  = void* (*)(void* inventory, int32_t bodyLocation);
using ItemLocationFn  = void (*)(int32_t* location, void* item);
using DataTablesFn    = uint8_t* (*)(uint32_t set);
using ItemRecordFn    = uint8_t* (*)(uint8_t dataSet, uint32_t classId);
using ItemIntFn       = int32_t (*)(void* item);
using ItemByteFn      = uint8_t (*)(void* item);
using ItemIndexFn     = int32_t (*)(void* item, int32_t value);
using WideUnitStatFn  = int32_t (*)(void* unit, uint32_t statId, uint32_t layer);
using CountFn         = uint32_t (*)();
using ItemSizeFn      = void (*)(void* item, uint8_t* width, uint8_t* height, const char* file, int32_t line);
using SetUnitModeFn   = int32_t (*)(void* unit, int32_t mode);
using ItemSetByteFn   = void (*)(void* item, uint8_t value);
using PlaceInGridFn   = int32_t (*)(void* inventory, void* item, uint32_t x, uint32_t y, int32_t grid, uint32_t zero, uint8_t page);

// One item's stored position as the game's location record reports it.
struct Location {
	uint8_t  page         = 0xff;
	uint16_t x            = 0;
	uint16_t y            = 0;
	uint8_t  bodyLocation = 0;
};

// Port of InventoryGame: walks inventories and reads item facts through the game's own accessors.
class SymbolInventory final : public gamedata::InventoryGame {
public:
	explicit SymbolInventory(Resolver& r)
		: unitInventory_(r.Fn<UnitInventoryFn>("game.fn.unit_get_inventory")),
		  cursorItem_(r.Fn<InventoryItemFn>("game.fn.inventory_get_cursor_item")),
		  equippedItem_(r.Fn<EquippedItemFn>("game.fn.inventory_get_equipped_item")),
		  itemLocation_(r.Fn<ItemLocationFn>("game.fn.item_get_location")),
		  dataTables_(r.Fn<DataTablesFn>("game.fn.get_data_tables")),
		  itemRecord_(r.Fn<ItemRecordFn>("game.fn.get_item_record")),
		  hasState_(r.Fn<HasStateFn>("game.fn.unit_has_state")),
		  itemIsType_(r.Fn<ItemIndexFn>("game.fn.item_is_type")),
		  sharedStashQuantity_(r.Fn<ItemByteFn>("game.fn.shared_stash_item_quantity")),
		  unitStat_(r.Fn<WideUnitStatFn>("compat.fn.read_wide_unit_stat")),
		  maxStack_(r.Fn<ItemIntFn>("game.fn.item_get_max_stack")),
		  hasFlag_(r.Fn<ItemIndexFn>("game.fn.item_has_flag")),
		  quality_(r.Fn<ItemIntFn>("game.fn.item_get_quality")),
		  itemLevel_(r.Fn<ItemIntFn>("game.fn.ItemLevel")),
		  maxDurability_(r.Fn<ItemIntFn>("compat.fn.read_wide_max_durability")),
		  qualityRecord_(r.Fn<ItemIntFn>("game.fn.item_get_quality_record")),
		  prefixId_(r.Fn<ItemIndexFn>("game.fn.item_get_prefix")),
		  suffixId_(r.Fn<ItemIndexFn>("game.fn.item_get_suffix")),
		  stashTabCount_(r.Fn<CountFn>("game.fn.shared_stash_tab_count")),
		  firstStashTab_(r.Fn<InventoryItemFn>("game.fn.shared_stash_first_tab")),
		  localPlayerIndex_(r.Fn<CountFn>("game.fn.client_local_player_index")),
		  playerByIndex_(r.Fn<PlayerByIndexFn>("game.fn.client_player_by_index")),
		  itemSize_(r.Fn<ItemSizeFn>("game.fn.item_get_size")),
		  setUnitMode_(r.Fn<SetUnitModeFn>("game.fn.item_set_mode")),
		  setBodyLocation_(r.Fn<ItemSetByteFn>("game.fn.item_set_body_location")),
		  setInventoryPage_(r.Fn<ItemSetByteFn>("game.fn.item_set_inventory_page")),
		  placeInGrid_(r.Fn<PlaceInGridFn>("game.fn.inventory_place_in_grid")),
		  clientSession_(r.Var("game.var.client_session")),
		  unitKind_(r.Field("game.field.unit.kind")),
		  unitId_(r.Field("game.field.unit.id")),
		  unitMode_(r.Field("game.field.unit.mode")),
		  unitData_(r.Field("game.field.unit.data")),
		  unitDataSet_(r.Field("game.field.unit.data_set")),
		  unitClassId_(r.Field("game.field.unit.class_id")),
		  unitGenerationSeed_(r.Field("game.field.unit.generation_seed")),
		  unitFlags2_(r.Field("game.field.unit.flags2")),
		  itemDataOwnerInventory_(r.Field("game.field.item_data.owner_inventory")),
		  itemDataNext_(r.Field("game.field.item_data.next_item")),
		  itemDataItemSeed_(r.Field("game.field.item_data.item_seed")),
		  inventoryTag_(r.Field("game.field.Inventory.tag")),
		  inventoryFirstItem_(r.Field("game.field.inventory.first_item")),
		  inventoryOwner_(r.Field("game.field.inventory.owner")),
		  inventoryItemCount_(r.Field("game.field.inventory.item_count")),
		  inventoryGrids_(r.Field("game.field.inventory.first_node")),
		  inventoryGridCount_(r.Field("game.field.inventory.node_list")),
		  gridWidth_(r.Field("game.field.inventory_grid.width")),
		  gridHeight_(r.Field("game.field.inventory_grid.height")),
		  gridCells_(r.Field("game.field.inventory_grid.cells")),
		  locationPage_(r.Field("game.field.item_location.page")),
		  locationX_(r.Field("game.field.item_location.x")),
		  locationY_(r.Field("game.field.item_location.y")),
		  locationBody_(r.Field("game.field.item_location.body_location")),
		  tabUnitId_(r.Field("game.field.stash_tab.unit_id")),
		  tabHidden_(r.Field("game.field.stash_tab.hidden")),
		  tabDisabled_(r.Field("game.field.stash_tab.disabled")),
		  tabNext_(r.Field("game.field.stash_tab.next")),
		  sessionActiveGame_(r.Field("game.field.client_session_active_game")),
		  sessionPlayerIds_(r.Field("game.field.client_session.player_ids")),
		  itemTypeRows_(r.Field("game.field.tables.item_types.rows")),
		  itemTypeCount_(r.Field("game.field.tables.item_types.count")),
		  itemTypeCode_(r.Field("game.field.itemtype_record_code")),
		  itemRecordCode_(r.Field("game.field.item_record.code")),
		  itemTypeStride_(r.Const("game.const.item_type_row_stride")),
		  locationSize_(r.Const("game.const.item_location_size")),
		  inventoryTagValue_(r.Const("game.const.InventoryTag")),
		  gridStride_(r.Const("game.const.inventory_grid_stride")),
		  gridPageBias_(r.Const("game.const.inventory_grid_page_bias")),
		  itemTypesDataSet_(r.Const("game.const.item_types_data_set")),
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
		  pageStash_(r.Const("game.const.inventory_page_stash")),
		  pageBelt_(r.Const("game.const.item_page_belt")),
		  pageCustom_(r.Const("game.const.item_page_custom")),
		  stateSharedStash_(static_cast<int32_t>(r.Const("game.const.state_shared_stash"))),
		  stateRelocationBlocked_(static_cast<int32_t>(r.Const("game.const.state_relocation_blocked"))),
		  flagDead_(r.Const("game.const.unit_flag_dead")),
		  flagSocketed_(r.Const("game.const.unit_flag_socketed")),
		  itemFlagIdentified_(static_cast<int32_t>(r.Const("game.const.item_flag_identified"))),
		  itemFlagEthereal_(static_cast<int32_t>(r.Const("game.const.item_flag_ethereal"))),
		  itemTypeGold_(static_cast<int32_t>(r.Const("game.const.item_type_gold"))),
		  statGold_(r.Const("game.const.stat_gold")),
		  statQuantity_(r.Const("game.const.stat_quantity")),
		  statDurability_(r.Const("game.const.stat_durability")),
		  statSockets_(r.Const("game.const.stat_num_sockets")) {}

	void* UnitInventory(void* unit) noexcept override {
		if (unit == nullptr) {
			return nullptr;
		}
		void* inventory = Call(unitInventory_, nullptr, unit, __FILE__, __LINE__);
		return inventory != nullptr && Read<uint32_t>(inventory, inventoryTag_) == inventoryTagValue_ ? inventory : nullptr;
	}

	void* FirstItem(void* inventory) noexcept override { return Read<void*>(inventory, inventoryFirstItem_); }

	void* NextItem(void* item) noexcept override {
		const void* data = Read<void*>(item, unitData_);
		return data != nullptr ? Read<void*>(data, itemDataNext_) : nullptr;
	}

	bool IsItemUnit(void* unit) noexcept override {
		return unit != nullptr && Read<uint32_t>(unit, unitKind_) == kindItem_ && Read<void*>(unit, unitData_) != nullptr;
	}

	void* CursorItem(void* inventory) noexcept override {
		return inventory != nullptr ? Call(cursorItem_, nullptr, inventory) : nullptr;
	}

	void* EquippedItem(void* inventory, int32_t bodyLocation) noexcept override {
		return inventory != nullptr ? Call(equippedItem_, nullptr, inventory, bodyLocation) : nullptr;
	}

	D2RL::Items::ItemContainer ItemContainer(void* item) noexcept override {
		if (!IsItemUnit(item)) {
			return D2RL::Items::ItemContainer::Unknown;
		}
		bool shared = false;
		return Classify(item, ReadLocation(item), shared);
	}

	bool ReadItemInfo(void* item, uint32_t sharedStashPage, ItemInfo& info) noexcept override {
		if (!IsItemUnit(item)) {
			return false;
		}
		const Location location = ReadLocation(item);
		bool           shared   = false;
		info.container          = Classify(item, location, shared);
		const uint32_t classId  = Read<uint32_t>(item, unitClassId_);
		const uint8_t* record   = Call(itemRecord_, nullptr, Read<uint8_t>(item, unitDataSet_), classId);
		info.code               = record != nullptr ? Read<uint32_t>(record, itemRecordCode_) : 0;
		info.classId            = classId;
		info.runtimeId          = Read<uint32_t>(item, unitId_);
		info.inventoryPage      = location.page == 0xff ? -1 : location.page;
		info.sharedStashPage    = shared ? sharedStashPage : UINT32_MAX;
		info.bodyLocation       = location.bodyLocation;
		info.x                  = location.x;
		info.y                  = location.y;
		info.quality            = static_cast<D2RL::Items::Quality>(Call(quality_, 0, item));
		info.itemLevel          = static_cast<uint32_t>(Call(itemLevel_, 0, item));
		// Gold reads its own stat; a shared-stash item uses the stash quantity; a non-stackable item with no stack size counts as one.
		const bool    stackable = Call(itemIsType_, 0, item, itemTypeGold_) != 0;
		const int32_t quantity  = shared ? Call(sharedStashQuantity_, uint8_t {0}, item) : Call(unitStat_, 0, item, stackable ? statGold_ : statQuantity_, 0u);
		info.quantity           = !stackable && Call(maxStack_, 0, item) < 1 ? 1 : quantity;
		info.durability         = Call(unitStat_, 0, item, statDurability_, 0u);
		info.maximumDurability  = Call(maxDurability_, 0, item);
		info.qualityRecordId    = Call(qualityRecord_, 0, item);
		info.generationSeed     = Read<uint32_t>(item, unitGenerationSeed_);
		info.itemSeed           = Read<uint32_t>(Read<void*>(item, unitData_), itemDataItemSeed_);
		const bool identified   = Call(hasFlag_, 0, item, itemFlagIdentified_) != 0;
		const bool ethereal     = Call(hasFlag_, 0, item, itemFlagEthereal_) != 0;
		info.stateFlags         = (ethereal ? 2u : 0u) | (identified ? 1u : 0u);
		info.socketCount        = static_cast<uint32_t>(std::max(Call(unitStat_, 0, item, statSockets_, 0u), 0));
		info.socketedItemCount  = 0;
		if ((Read<uint32_t>(item, unitFlags2_) & flagSocketed_) != 0) {
			const void* inventory = UnitInventory(item);
			if (inventory != nullptr && Read<void*>(inventory, inventoryOwner_) == item) {
				info.socketedItemCount = Read<uint32_t>(inventory, inventoryItemCount_);
			}
		}
		for (int32_t i = 0; i < 3; ++i) {
			info.prefixIds[i] = static_cast<uint32_t>(Call(prefixId_, 0, item, i));
			info.suffixIds[i] = static_cast<uint32_t>(Call(suffixId_, 0, item, i));
		}
		return true;
	}

	Result SharedStashTabs(void* player, std::vector<StashTab>& tabs) noexcept override {
		tabs.clear();
		if (player == nullptr || Read<uint32_t>(player, unitKind_) != kindPlayer_) {
			return Result::InvalidArgument;
		}
		void* inventory = UnitInventory(player);
		if (inventory == nullptr) {
			return Result::Success;
		}
		try {
			const uint32_t           visible = Call(stashTabCount_, 0u);
			std::vector<const void*> seen;
			uint32_t                 index = 0;
			for (void* node = Call(firstStashTab_, nullptr, inventory); node != nullptr; node = Read<void*>(node, tabNext_)) {
				if (seen.size() >= MaxStashTabs || std::find(seen.begin(), seen.end(), node) != seen.end()) {
					return Result::Unavailable;
				}
				seen.push_back(node);
				const bool hidden = index >= visible || Read<uint8_t>(node, tabDisabled_) == 1 || Read<uint8_t>(node, tabHidden_) != 0;
				tabs.push_back({Read<uint32_t>(node, tabUnitId_), hidden ? UINT32_MAX : index});
				if (!hidden) {
					++index;
				}
			}
			return Result::Success;
		} catch (...) {
			return Result::Unavailable;
		}
	}

	bool HasSharedStashState(void* unit) noexcept override { return unit != nullptr && Call(hasState_, 0, unit, stateSharedStash_) != 0; }

	std::optional<uint32_t> ItemTypeCount() noexcept override {
		const uint8_t* tables = Call(dataTables_, nullptr, itemTypesDataSet_);
		if (tables == nullptr || Read<const void*>(tables, itemTypeRows_) == nullptr) {
			return std::nullopt;
		}
		return static_cast<uint32_t>(std::min<uint64_t>(Read<uint64_t>(tables, itemTypeCount_), UINT32_MAX));
	}

	D2RL::Inventory::ItemTypeFourCC ItemTypeCode(uint32_t row) noexcept override {
		D2RL::Inventory::ItemTypeFourCC code {};
		const uint8_t*                  tables = Call(dataTables_, nullptr, itemTypesDataSet_);
		if (tables == nullptr || row >= Read<uint64_t>(tables, itemTypeCount_)) {
			return code;
		}
		if (const uint8_t* rows = Read<const uint8_t*>(tables, itemTypeRows_); rows != nullptr) {
			(void)ReadBytes(rows, static_cast<size_t>(row) * itemTypeStride_ + itemTypeCode_, code.value, sizeof(code.value));
		}
		return code;
	}

	bool ItemIsType(void* item, uint32_t row) noexcept override {
		return item != nullptr && Call(itemIsType_, 0, item, static_cast<int32_t>(row)) != 0;
	}

	bool IsPolicyItem(void* item) noexcept override {
		if (item == nullptr || Read<uint32_t>(item, unitKind_) != kindItem_) {
			return false;
		}
		const uint8_t dataSet = Read<uint8_t>(item, unitDataSet_);
		return dataSet >= 1 && dataSet <= 3;
	}

	Result ExecuteLocalMove(uint64_t, D2RL::Inventory::LocalPlayerPageMoveKind, uint32_t, uint32_t) noexcept override {
		// The reference page-move engine is the core's own, not a game function, so the host has none to bind.
		return Result::Unsupported;
	}

	Result ExecuteMovePageToStock(uint64_t, int32_t, int32_t) noexcept override { return Result::Unsupported; }

	Result ExecuteMoveStockToPage(uint64_t, int32_t, int32_t) noexcept override { return Result::Unsupported; }

	void* PageLocalPlayer() noexcept override {
		if (Read<uint64_t>(clientSession_, sessionActiveGame_) == 0) {
			return nullptr;
		}
		const uint32_t index = Call(localPlayerIndex_, 0u);
		if (index > 7) {
			return nullptr;
		}
		const int32_t id = Read<int32_t>(clientSession_, sessionPlayerIds_ + static_cast<size_t>(index) * sizeof(int32_t));
		if (id < 0) {
			return nullptr;
		}
		void* unit = Call(playerByIndex_, nullptr, index);
		return unit != nullptr && Read<uint32_t>(unit, unitKind_) == kindPlayer_ && Read<int32_t>(unit, unitId_) == id ? unit : nullptr;
	}

	Result CheckCustomGrid(void* player, uint32_t width, uint32_t height) noexcept override {
		if (player == nullptr || Read<uint32_t>(player, unitKind_) != kindPlayer_) {
			return Result::Unavailable;
		}
		if (static_cast<uint8_t>(Read<uint8_t>(player, unitDataSet_) - 1) > 2) {
			return Result::Unavailable;
		}
		if ((Read<uint32_t>(player, unitFlags2_) & flagDead_) != 0 || Call(hasState_, 0, player, stateRelocationBlocked_) != 0) {
			return Result::Unsupported;
		}
		void* inventory = Call(unitInventory_, nullptr, player, __FILE__, __LINE__);
		if (inventory == nullptr || Read<uint32_t>(inventory, inventoryTag_) != inventoryTagValue_ ||
		    Read<void*>(inventory, inventoryOwner_) != player) {
			return Result::Unavailable;
		}
		const uint64_t count = Read<uint64_t>(inventory, inventoryGridCount_);
		if (count == 0) {
			return Result::Success;
		}
		const uint8_t* grids = Read<uint8_t*>(inventory, inventoryGrids_);
		if (grids == nullptr) {
			return Result::Unavailable;
		}
		const uint64_t gridIndex = static_cast<uint64_t>(pageCustom_) + gridPageBias_;
		if (count <= gridIndex) {
			return Result::Success;
		}
		const uint8_t* grid  = grids + gridIndex * gridStride_;
		const uint32_t gridW = Read<uint8_t>(grid, gridWidth_);
		const uint32_t gridH = Read<uint8_t>(grid, gridHeight_);
		if (gridW == 0 && Read<void*>(grid, gridCells_) == nullptr && gridH == 0) {
			return Result::Success;
		}
		return width != gridW || height != gridH ? Result::Unsupported : Result::Success;
	}

	bool ReadSavedItemPlacement(void* item, uint8_t& page, uint32_t& x, uint32_t& y, uint8_t& width, uint8_t& height) noexcept override {
		page   = 0xff;
		x      = 0;
		y      = 0;
		width  = 0;
		height = 0;
		if (!IsItemUnit(item)) {
			return false;
		}
		const Location loc = ReadLocation(item);
		if (loc.page == 0xff) {
			return false;
		}
		uint8_t        w   = 0;
		uint8_t        h   = 0;
		if (!CallVoidOk(itemSize_, item, &w, &h, __FILE__, __LINE__)) {
			return false;
		}
		page   = loc.page;
		x      = loc.x;
		y      = loc.y;
		width  = w;
		height = h;
		return true;
	}

	bool PlaceSavedCustomPageItem(void* inventory, void* item, uint32_t pageWidth, uint32_t pageHeight, uint32_t x, uint32_t y,
	                              uint8_t itemWidth, uint8_t itemHeight) noexcept override {
		if (inventory == nullptr || item == nullptr || itemWidth == 0 || itemHeight == 0) {
			return false;
		}
		if (x >= pageWidth || y >= pageHeight || itemWidth > pageWidth - x || itemHeight > pageHeight - y) {
			return false;
		}
		if (!CustomPageCellsFree(inventory, pageWidth, pageHeight, x, y, itemWidth, itemHeight)) {
			return false;
		}
		const uint8_t page = static_cast<uint8_t>(pageCustom_);
		(void)Call(setUnitMode_, 0, item, static_cast<int32_t>(modeStored_));
		uint32_t mode = UINT32_MAX;
		if (!TryRead(item, unitMode_, mode) || mode != modeStored_) {
			return false;
		}
		if (!CallVoidOk(setBodyLocation_, item, uint8_t {0}) || !CallVoidOk(setInventoryPage_, item, page)) {
			return false;
		}
		return Call(placeInGrid_, 0, inventory, item, x, y, INT32_MIN, 0u, page) == 1;
	}

	bool PageCellOf(void* item, uint32_t pageWidth, uint32_t pageHeight, int32_t& outX, int32_t& outY) noexcept override {
		outX = 0;
		outY = 0;
		if (!IsItemUnit(item) || pageWidth == 0 || pageHeight == 0 || pageWidth > 16 || pageHeight > 16) {
			return false;
		}
		const void* data = Read<void*>(item, unitData_);
		void*       inv  = data != nullptr ? Read<void*>(data, itemDataOwnerInventory_) : nullptr;
		uint32_t    tag  = 0;
		if (inv == nullptr || !TryRead(inv, inventoryTag_, tag) || tag != inventoryTagValue_) {
			return false;
		}
		void* const* cells = nullptr;
		uint8_t      gridW = 0;
		uint8_t      gridH = 0;
		if (!ReadCustomGrid(inv, gridW, gridH, cells) || cells == nullptr || gridW != pageWidth || gridH != pageHeight) {
			return false;
		}
		return FindItemCell(cells, pageWidth, pageHeight, item, outX, outY);
	}

	bool PageSnapshot(void* inventory, uint32_t pageWidth, uint32_t pageHeight, void** outItems, uint32_t capacity,
	                  uint32_t& outCount) noexcept override {
		outCount = 0;
		if (inventory == nullptr || pageWidth == 0 || pageHeight == 0 || pageWidth > 16 || pageHeight > 16) {
			return false;
		}
		if (capacity > 0 && outItems == nullptr) {
			return false;
		}
		uint32_t tag = 0;
		if (!TryRead(inventory, inventoryTag_, tag) || tag != inventoryTagValue_) {
			return false;
		}
		void* const* cells = nullptr;
		uint8_t      gridW = 0;
		uint8_t      gridH = 0;
		if (!ReadCustomGrid(inventory, gridW, gridH, cells)) {
			return false;
		}
		if (cells == nullptr) {
			return gridW == 0 && gridH == 0;
		}
		if (gridW != pageWidth || gridH != pageHeight) {
			return false;
		}
		void*    unique[256] {};
		uint32_t uniqueCount = 0;
		if (!CollectGridItems(cells, pageWidth * pageHeight, unique, uniqueCount)) {
			return false;
		}
		const uint32_t toCopy = std::min(uniqueCount, capacity);
		if (toCopy > 0 && outItems != nullptr) {
			std::memcpy(outItems, unique, static_cast<size_t>(toCopy) * sizeof(void*));
		}
		outCount = uniqueCount;
		return uniqueCount <= capacity;
	}

	bool PageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept override {
		if (inventory == nullptr || count > 256 || (count > 0 && items == nullptr)) {
			return false;
		}
		uint32_t tag = 0;
		if (!TryRead(inventory, inventoryTag_, tag) || tag != inventoryTagValue_) {
			return false;
		}
		void* expected[256] {};
		if (count > 0 && !ReadBytes(items, 0, expected, static_cast<size_t>(count) * sizeof(void*))) {
			return false;
		}
		for (uint32_t i = 0; i < count; ++i) {
			if (expected[i] == nullptr) {
				return false;
			}
			for (uint32_t j = 0; j < i; ++j) {
				if (expected[j] == expected[i]) {
					return false;
				}
			}
		}
		bool     matched[256] {};
		uint32_t visited = 0;
		for (void* item = FirstItem(inventory); item != nullptr; item = NextItem(item)) {
			if (++visited > 0xffff || !IsItemUnit(item)) {
				return false;
			}
			if (Read<uint32_t>(item, unitMode_) != modeStored_ || ReadLocation(item).page != pageCustom_) {
				continue;
			}
			bool found = false;
			for (uint32_t i = 0; i < count; ++i) {
				if (expected[i] == item) {
					if (matched[i]) {
						return false;
					}
					matched[i] = true;
					found      = true;
					break;
				}
			}
			if (!found) {
				return false;
			}
		}
		for (uint32_t i = 0; i < count; ++i) {
			if (!matched[i]) {
				return false;
			}
		}
		return true;
	}

private:
	// The reference gives up past 0xfff tabs of 16 bytes.
	static constexpr size_t MaxStashTabs    = 0xfff;
	static constexpr size_t MaxLocationSize = 64;

	Location ReadLocation(void* item) noexcept {
		alignas(8) uint8_t raw[MaxLocationSize] {};
		Location           location;
		if (locationSize_ > sizeof(raw)) {
			return location;
		}
		if (!CallVoidOk(itemLocation_, reinterpret_cast<int32_t*>(raw), item)) {
			return location;
		}
		location.page         = Read<uint8_t>(raw, locationPage_);
		location.x            = Read<uint16_t>(raw, locationX_);
		location.y            = Read<uint16_t>(raw, locationY_);
		location.bodyLocation = Read<uint8_t>(raw, locationBody_);
		return location;
	}

	// A stored item whose owner carries the shared-stash state is in the shared stash.
	D2RL::Items::ItemContainer Classify(void* item, const Location& location, bool& shared) noexcept {
		shared             = false;
		const uint32_t mode = Read<uint32_t>(item, unitMode_);
		if (mode == modeStored_) {
			const void* data      = Read<void*>(item, unitData_);
			const void* link      = data != nullptr ? Read<void*>(data, itemDataOwnerInventory_) : nullptr;
			void*       owner     = link != nullptr ? Read<void*>(link, inventoryOwner_) : nullptr;
			if (owner != nullptr && Call(hasState_, 0, owner, stateSharedStash_) != 0) {
				shared = true;
				return D2RL::Items::ItemContainer::SharedStash;
			}
			const uint32_t page = location.page;
			if (page == pageInventory_) return D2RL::Items::ItemContainer::Inventory;
			if (page == pageEquipment_) return D2RL::Items::ItemContainer::Equipment;
			if (page == pageTrade_) return D2RL::Items::ItemContainer::Trade;
			if (page == pageCube_) return D2RL::Items::ItemContainer::Cube;
			if (page == pageStash_) return D2RL::Items::ItemContainer::PersonalStash;
			if (page == pageBelt_) return D2RL::Items::ItemContainer::Belt;
			if (page == pageCustom_) return D2RL::Items::ItemContainer::CustomPage;
			return D2RL::Items::ItemContainer::Unknown;
		}
		if (mode == modeEquipped_) return D2RL::Items::ItemContainer::Equipment;
		if (mode == modeBelt_) return D2RL::Items::ItemContainer::Belt;
		if (mode == modeGround_) return D2RL::Items::ItemContainer::Ground;
		if (mode == modeCursor_) return D2RL::Items::ItemContainer::Cursor;
		return D2RL::Items::ItemContainer::Unknown;
	}

	static bool FindItemCell(void* const* cells, uint32_t gw, uint32_t gh, void* item, int32_t& outX, int32_t& outY) noexcept {
		__try {
			for (uint32_t y = 0; y < gh; ++y) {
				for (uint32_t x = 0; x < gw; ++x) {
					if (cells[static_cast<size_t>(y) * gw + x] == item) {
						outX = static_cast<int32_t>(x);
						outY = static_cast<int32_t>(y);
						return true;
					}
				}
			}
			return false;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	static bool CollectGridItems(void* const* cells, uint32_t cellCount, void* (&unique)[256], uint32_t& uniqueCount) noexcept {
		uniqueCount = 0;
		__try {
			for (uint32_t i = 0; i < cellCount; ++i) {
				void* item = cells[i];
				if (item == nullptr) {
					continue;
				}
				bool seen = false;
				for (uint32_t j = 0; j < uniqueCount; ++j) {
					if (unique[j] == item) {
						seen = true;
						break;
					}
				}
				if (!seen) {
					if (uniqueCount >= 256) {
						return false;
					}
					unique[uniqueCount++] = item;
				}
			}
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	bool ReadCustomGrid(void* inventory, uint8_t& gridW, uint8_t& gridH, void* const*& cells) const noexcept {
		gridW          = 0;
		gridH          = 0;
		cells          = nullptr;
		uint64_t count = 0;
		if (!TryRead(inventory, inventoryGridCount_, count)) {
			return false;
		}
		const uint64_t index = static_cast<uint64_t>(pageCustom_) + gridPageBias_;
		if (count <= index) {
			return true;
		}
		const uint8_t* grids = nullptr;
		if (!TryRead(inventory, inventoryGrids_, grids) || grids == nullptr) {
			return false;
		}
		const uint8_t* entry = grids + static_cast<size_t>(index) * gridStride_;
		return TryRead(entry, gridWidth_, gridW) && TryRead(entry, gridHeight_, gridH) && TryRead(entry, gridCells_, cells);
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

	bool CustomPageCellsFree(void* inventory, uint32_t gw, uint32_t gh, uint32_t x, uint32_t y, uint32_t w, uint32_t h) const noexcept {
		uint64_t count = 0;
		if (!TryRead(inventory, inventoryGridCount_, count)) {
			return false;
		}
		const uint64_t index = static_cast<uint64_t>(pageCustom_) + gridPageBias_;
		if (count <= index) {
			return true;
		}
		const uint8_t* grids = nullptr;
		if (!TryRead(inventory, inventoryGrids_, grids) || grids == nullptr) {
			return false;
		}
		const uint8_t* entry = grids + static_cast<size_t>(index) * gridStride_;
		uint8_t        gridW = 0;
		uint8_t        gridH = 0;
		void* const*   cells = nullptr;
		if (!TryRead(entry, gridWidth_, gridW) || !TryRead(entry, gridHeight_, gridH) || !TryRead(entry, gridCells_, cells)) {
			return false;
		}
		if (cells == nullptr) {
			if (gridWidth_ >= 2 * sizeof(uint64_t)) {
				uint64_t first  = 0;
				uint64_t second = 0;
				if (!TryRead(entry, 0, first) || !TryRead(entry, sizeof(uint64_t), second)) {
					return false;
				}
				return first == 0 && second == 0;
			}
			return gridW == 0 && gridH == 0;
		}
		return gridW == gw && gridH == gh && CellsRectangleFree(cells, gw, x, y, w, h);
	}

	UnitInventoryFn unitInventory_;
	InventoryItemFn cursorItem_;
	EquippedItemFn  equippedItem_;
	ItemLocationFn  itemLocation_;
	DataTablesFn    dataTables_;
	ItemRecordFn    itemRecord_;
	HasStateFn      hasState_;
	ItemIndexFn     itemIsType_;
	ItemByteFn      sharedStashQuantity_;
	WideUnitStatFn  unitStat_;
	ItemIntFn       maxStack_;
	ItemIndexFn     hasFlag_;
	ItemIntFn       quality_;
	ItemIntFn       itemLevel_;
	ItemIntFn       maxDurability_;
	ItemIntFn       qualityRecord_;
	ItemIndexFn     prefixId_;
	ItemIndexFn     suffixId_;
	CountFn         stashTabCount_;
	InventoryItemFn firstStashTab_;
	CountFn         localPlayerIndex_;
	PlayerByIndexFn playerByIndex_;
	ItemSizeFn      itemSize_;
	SetUnitModeFn   setUnitMode_;
	ItemSetByteFn   setBodyLocation_;
	ItemSetByteFn   setInventoryPage_;
	PlaceInGridFn   placeInGrid_;
	void*           clientSession_;
	size_t          unitKind_, unitId_, unitMode_, unitData_, unitDataSet_, unitClassId_, unitGenerationSeed_, unitFlags2_;
	size_t          itemDataOwnerInventory_, itemDataNext_, itemDataItemSeed_;
	size_t          inventoryTag_, inventoryFirstItem_, inventoryOwner_, inventoryItemCount_, inventoryGrids_, inventoryGridCount_;
	size_t          gridWidth_, gridHeight_, gridCells_;
	size_t          locationPage_, locationX_, locationY_, locationBody_;
	size_t          tabUnitId_, tabHidden_, tabDisabled_, tabNext_;
	size_t          sessionActiveGame_, sessionPlayerIds_;
	size_t          itemTypeRows_, itemTypeCount_, itemTypeCode_, itemRecordCode_;
	uint32_t        itemTypeStride_, locationSize_, inventoryTagValue_, gridStride_, gridPageBias_, itemTypesDataSet_;
	uint32_t        kindPlayer_, kindItem_;
	uint32_t        modeStored_, modeEquipped_, modeBelt_, modeGround_, modeCursor_;
	uint32_t        pageInventory_, pageEquipment_, pageTrade_, pageCube_, pageStash_, pageBelt_, pageCustom_;
	int32_t         stateSharedStash_, stateRelocationBlocked_;
	uint32_t        flagDead_, flagSocketed_;
	int32_t         itemFlagIdentified_, itemFlagEthereal_, itemTypeGold_;
	uint32_t        statGold_, statQuantity_, statDurability_, statSockets_;
};

thread_local const ol_item_grid_event* tGridEvent = nullptr;

}

std::unique_ptr<gamedata::GameUnits> CreateGameUnits(const GameSymbols& symbols, const gamedata::GameData& game, std::string& missing) {
	Resolver r(symbols, missing);
	auto     units = std::make_unique<SymbolUnits>(r, game);
	return r.Ok() ? std::move(units) : nullptr;
}

std::unique_ptr<gamedata::InventoryGame> CreateInventoryGame(const GameSymbols& symbols, std::string& missing) {
	Resolver r(symbols, missing);
	auto     inventory = std::make_unique<SymbolInventory>(r);
	return r.Ok() ? std::move(inventory) : nullptr;
}

GridEventInteractionGame::Scope::Scope(const ol_item_grid_event& event) noexcept : previous_(tGridEvent) {
	tGridEvent = &event;
}

GridEventInteractionGame::Scope::~Scope() {
	tGridEvent = previous_;
}

D2RL::ItemInteractions::InputSource GridEventInteractionGame::CurrentInputSource() noexcept {
	return tGridEvent != nullptr ? static_cast<D2RL::ItemInteractions::InputSource>(tGridEvent->inputSource)
	                             : D2RL::ItemInteractions::InputSource::Unknown;
}

uint32_t GridEventInteractionGame::CurrentModifiers() noexcept {
	return tGridEvent != nullptr ? tGridEvent->modifiers : 0;
}

}
