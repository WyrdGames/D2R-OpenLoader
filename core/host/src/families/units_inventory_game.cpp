#include "units_inventory_game.h"

#include <openloader/core/core.h>
#include <openloader/core/game_symbols.h>
#include <openloader_internal/thread_queue.h>

#include <excpt.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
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
using UnitInventoryFn  = void* (*)(void* unit, const char* file, int line);
using InventoryItemFn  = void* (*)(void* inventory);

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
		  unitInventory_(r.Fn<UnitInventoryFn>("game.fn.unit_get_inventory")),
		  cursorItem_(r.Fn<InventoryItemFn>("game.fn.inventory_get_cursor_item")),
		  firstStashTab_(r.Fn<InventoryItemFn>("game.fn.shared_stash_first_tab")),
		  kind_(r.Field("game.field.unit.kind")),
		  id_(r.Field("game.field.unit.id")),
		  data_(r.Field("game.field.unit.data")),
		  seed0_(r.Field("game.field.item_data.seed")),
		  seed1_(r.Field("game.field.item_data.seed_secondary")),
		  ownerInventory_(r.Field("game.field.item_data.owner_inventory")),
		  itemDataNext_(r.Field("game.field.item_data.next_item")),
		  inventoryTag_(r.Field("game.field.Inventory.tag")),
		  inventoryFirstItem_(r.Field("game.field.inventory.first_item")),
		  inventoryOwner_(r.Field("game.field.inventory.owner")),
		  tabUnitId_(r.Field("game.field.stash_tab.unit_id")),
		  tabNext_(r.Field("game.field.stash_tab.next")),
		  inventoryTagValue_(r.Const("game.const.InventoryTag")),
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
		void*    unit = Find(kindPlayer_, unitId);
		uint32_t id   = 0;
		return IsKind(unit, kindPlayer_) && TryRead(unit, id_, id) && id == unitId ? unit : nullptr;
	}

	void* FindItem(const ItemIdentity& identity) noexcept override {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr) {
			LogFindItemMiss(identity, false);
			return nullptr;
		}
		void* scheduled = runtime->ScheduledGame();
		void* unit      = scheduled != nullptr
		                      ? (findServer_ != nullptr ? Call(findServer_, nullptr, scheduled, kindItem_, identity.unitId) : nullptr)
		                      : (runtime->OnUiThread() && findClient_ != nullptr ? Call(findClient_, nullptr, identity.unitId, kindItem_)
		                                                                         : nullptr);
		if (MatchesItem(unit, identity)) {
			return unit;
		}
		bool fallbackChecked = false;
		if (scheduled != nullptr && unit != nullptr) {
			// Single-player UI handles carry client seeds while server_find_unit returns the server item; bridge via a live client match.
			ItemIdentity serverId {};
			if (ReadIdentity(unit, serverId, true) && serverId.unitId == identity.unitId &&
			    OwnersCompatible(serverId.ownerUnitId, identity.ownerUnitId) && runtime->OnUiThread()) {
				fallbackChecked = true;
				if (FindClientItem(identity) != nullptr) {
					return unit;
				}
			}
		} else if (runtime->OnUiThread()) {
			fallbackChecked = true;
			if (void* clientUnit = scheduled != nullptr ? FindClientItem(identity) : FindInLocalInventories(identity);
			    clientUnit != nullptr) {
				return clientUnit;
			}
		}
		LogFindItemMiss(identity, fallbackChecked);
		return nullptr;
	}

	uint32_t PlayerUnitId(void* player) noexcept override {
		uint32_t id = 0;
		return player != nullptr && TryRead(player, id_, id) ? id : 0;
	}

	bool ReadItemIdentity(void* item, ItemIdentity& identity) noexcept override { return ReadIdentity(item, identity, true); }

private:
	static constexpr size_t MaxFallbackItems = 512;
	static constexpr size_t MaxFallbackTabs  = 64;
	static constexpr auto   MissLogCooldown  = std::chrono::seconds(5);

	static bool OwnersCompatible(uint32_t serverOwnerUnitId, uint32_t identityOwnerUnitId) noexcept {
		return serverOwnerUnitId == 0 || identityOwnerUnitId == 0 || serverOwnerUnitId == identityOwnerUnitId;
	}

	void* Find(int32_t type, uint32_t id) noexcept {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr) {
			return nullptr;
		}
		if (void* scheduled = runtime->ScheduledGame(); scheduled != nullptr) {
			return findServer_ != nullptr ? Call(findServer_, nullptr, scheduled, type, id) : nullptr;
		}
		return runtime->OnUiThread() && findClient_ != nullptr ? Call(findClient_, nullptr, id, type) : nullptr;
	}

	void* FindClientPlayer(uint32_t unitId) noexcept {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr || !runtime->OnUiThread() || findClient_ == nullptr) {
			return nullptr;
		}
		void*    unit = Call(findClient_, nullptr, unitId, kindPlayer_);
		uint32_t id   = 0;
		return IsKind(unit, kindPlayer_) && TryRead(unit, id_, id) && id == unitId ? unit : nullptr;
	}

	void* FindClientItem(const ItemIdentity& identity) noexcept {
		const gamedata::GameRuntime* runtime = game_.runtime;
		if (runtime == nullptr || !runtime->OnUiThread()) {
			return nullptr;
		}
		if (findClient_ != nullptr) {
			if (void* candidate = Call(findClient_, nullptr, identity.unitId, kindItem_); MatchesItem(candidate, identity)) {
				return candidate;
			}
		}
		return FindInLocalInventories(identity);
	}

	bool IsKind(const void* unit, int32_t kind) const noexcept {
		int32_t actual = -1;
		return unit != nullptr && TryRead(unit, kind_, actual) && actual == kind;
	}

	bool MatchesItem(void* candidate, const ItemIdentity& identity) noexcept {
		ItemIdentity found;
		return ReadIdentity(candidate, found, false) && found.unitId == identity.unitId && found.seed0 == identity.seed0 &&
		       found.seed1 == identity.seed1;
	}

	void* ValidInventory(void* unit) const noexcept {
		if (unit == nullptr) {
			return nullptr;
		}
		void*    inventory = Call(unitInventory_, nullptr, unit, "core/host/src/families/units_inventory_game.cpp", __LINE__);
		uint32_t tag       = 0;
		return inventory != nullptr && TryRead(inventory, inventoryTag_, tag) && tag == inventoryTagValue_ ? inventory : nullptr;
	}

	void* NextItem(const void* item) const noexcept {
		const void* data = nullptr;
		if (!TryRead(item, data_, data) || data == nullptr) {
			return nullptr;
		}
		void* next = nullptr;
		return TryRead(data, itemDataNext_, next) ? next : nullptr;
	}

	void* FindInInventory(void* inventory, const ItemIdentity& identity) noexcept {
		if (inventory == nullptr) {
			return nullptr;
		}
		if (void* cursor = Call(cursorItem_, nullptr, inventory); MatchesItem(cursor, identity)) {
			return cursor;
		}
		void* first = nullptr;
		if (!TryRead(inventory, inventoryFirstItem_, first) || first == nullptr) {
			return nullptr;
		}
		void* slow = first;
		void* item = first;
		for (size_t steps = 0; item != nullptr && steps < MaxFallbackItems; ++steps) {
			if (!IsKind(item, kindItem_)) {
				break;
			}
			if (MatchesItem(item, identity)) {
				return item;
			}
			void* next = NextItem(item);
			if (next == nullptr || next == item) {
				break;
			}
			item = next;
			if ((steps & 1u) != 0) {
				slow = NextItem(slow);
			}
			if (item == slow) {
				break;
			}
		}
		return nullptr;
	}

	void* FindInLocalInventories(const ItemIdentity& identity) noexcept {
		void* player = LocalPlayer();
		if (player == nullptr) {
			return nullptr;
		}
		void* playerInv = ValidInventory(player);
		if (playerInv == nullptr) {
			return nullptr;
		}
		if (void* found = FindInInventory(playerInv, identity); found != nullptr) {
			return found;
		}
		const void* seenTabs[MaxFallbackTabs] {};
		size_t      tabCount = 0;
		for (void* node = Call(firstStashTab_, nullptr, playerInv); node != nullptr && tabCount < MaxFallbackTabs;) {
			bool seen = false;
			for (size_t i = 0; i < tabCount; ++i) {
				if (seenTabs[i] == node) {
					seen = true;
					break;
				}
			}
			if (seen) {
				break;
			}
			seenTabs[tabCount++] = node;
			uint32_t tabUnitId   = 0;
			if (!TryRead(node, tabUnitId_, tabUnitId)) {
				break;
			}
			if (void* tabUnit = FindClientPlayer(tabUnitId); tabUnit != nullptr && Call(hasState_, 0, tabUnit, stateSharedStash_) != 0) {
				if (void* found = FindInInventory(ValidInventory(tabUnit), identity); found != nullptr) {
					return found;
				}
			}
			void* nextNode = nullptr;
			if (!TryRead(node, tabNext_, nextNode)) {
				break;
			}
			node = nextNode;
		}
		return nullptr;
	}

	void LogFindItemMiss(const ItemIdentity& identity, bool fallbackChecked) const noexcept {
		Core* core = Core::Active();
		if (core == nullptr) {
			return;
		}
		uint32_t suppressed = 0;
		try {
			std::lock_guard lock(missLogMutex_);
			const auto      now  = std::chrono::steady_clock::now();
			const bool      same = hasLastMiss_ && lastMissFallback_ == fallbackChecked &&
			                       lastMissIdentity_.unitId == identity.unitId &&
			                       lastMissIdentity_.seed0 == identity.seed0 &&
			                       lastMissIdentity_.seed1 == identity.seed1 &&
			                       lastMissIdentity_.ownerUnitId == identity.ownerUnitId;
			if (same && (now - lastMissTime_) < MissLogCooldown) {
				++suppressedMisses_;
				return;
			}
			suppressed        = same ? suppressedMisses_ : 0;
			hasLastMiss_      = true;
			lastMissIdentity_ = identity;
			lastMissFallback_ = fallbackChecked;
			lastMissTime_     = now;
			suppressedMisses_ = 0;
		} catch (...) {
			return;
		}
		char message[224];
		if (suppressed > 0) {
			std::snprintf(message, sizeof(message),
			              "SymbolUnits::FindItem miss (unitId=%u, seed0=0x%08x, seed1=0x%08x, ownerUnitId=%u, fallback=%s, suppressed=%u).",
			              identity.unitId, identity.seed0, identity.seed1, identity.ownerUnitId,
			              fallbackChecked ? "checked" : "skipped", suppressed);
		} else {
			std::snprintf(message, sizeof(message),
			              "SymbolUnits::FindItem miss (unitId=%u, seed0=0x%08x, seed1=0x%08x, ownerUnitId=%u, fallback=%s).",
			              identity.unitId, identity.seed0, identity.seed1, identity.ownerUnitId,
			              fallbackChecked ? "checked" : "skipped");
		}
		core->Log().Write(LogLevel::Warn, message);
	}

	// The owner is the player holding the item, except a shared-stash tab body, which does not count as one.
	bool ReadIdentity(void* item, ItemIdentity& identity, bool withOwner) noexcept {
		if (!IsKind(item, kindItem_)) {
			return false;
		}
		const void* data = nullptr;
		if (!TryRead(item, data_, data) || data == nullptr) {
			return false;
		}
		uint32_t unitId = 0;
		uint32_t seed0  = 0;
		uint32_t seed1  = 0;
		if (!TryRead(item, id_, unitId) || !TryRead(data, seed0_, seed0) || !TryRead(data, seed1_, seed1)) {
			return false;
		}
		identity        = {};
		identity.unitId = unitId;
		identity.seed0  = seed0;
		identity.seed1  = seed1;
		if (!withOwner) {
			return true;
		}
		const void* inventory = nullptr;
		if (TryRead(data, ownerInventory_, inventory) && inventory != nullptr) {
			void* owner = nullptr;
			if (TryRead(inventory, inventoryOwner_, owner) && IsKind(owner, kindPlayer_) &&
			    Call(hasState_, 1, owner, stateSharedStash_) == 0) {
				identity.ownerUnitId = PlayerUnitId(owner);
			}
		}
		return true;
	}

	const gamedata::GameData& game_;
	FindServerUnitFn          findServer_;
	FindClientUnitFn          findClient_;
	LocalIndexFn              localIndex_;
	PlayerByIndexFn           playerByIndex_;
	HasStateFn                hasState_;
	UnitInventoryFn           unitInventory_;
	InventoryItemFn           cursorItem_;
	InventoryItemFn           firstStashTab_;
	size_t                    kind_, id_, data_, seed0_, seed1_, ownerInventory_, itemDataNext_;
	size_t                    inventoryTag_, inventoryFirstItem_, inventoryOwner_, tabUnitId_, tabNext_;
	uint32_t                  inventoryTagValue_;
	int32_t                                       kindPlayer_, kindItem_, stateSharedStash_;
	mutable std::mutex                            missLogMutex_;
	mutable ItemIdentity                          lastMissIdentity_ {};
	mutable bool                                  lastMissFallback_ = false;
	mutable bool                                  hasLastMiss_      = false;
	mutable std::chrono::steady_clock::time_point lastMissTime_ {};
	mutable uint32_t                              suppressedMisses_ = 0;
};

using EquippedItemFn      = void* (*)(void* inventory, int32_t bodyLocation);
using ItemLocationFn      = void (*)(int32_t* location, void* item);
using DataTablesFn        = uint8_t* (*)(uint32_t set);
using ItemRecordFn        = uint8_t* (*)(uint8_t dataSet, uint32_t classId);
using ItemIntFn           = int32_t (*)(void* item);
using ItemByteFn          = uint8_t (*)(void* item);
using ItemIndexFn         = int32_t (*)(void* item, int32_t value);
using WideUnitStatFn      = int32_t (*)(void* unit, uint32_t statId, uint32_t layer);
using CountFn             = uint32_t (*)();
using ItemSizeFn          = void (*)(void* item, uint8_t* width, uint8_t* height, const char* file, int32_t line);
using SetUnitModeFn       = int32_t (*)(void* unit, int32_t mode);
using ItemSetByteFn       = void (*)(void* item, uint8_t value);
using PlaceInGridFn       = int32_t (*)(void* inventory, void* item, uint32_t x, uint32_t y, int32_t grid, uint32_t zero, uint8_t page);
using CurrentServerGameFn = void* (*)();
using UnitPtrFn           = void* (*)(void* unit);
using SetCursorItemFn     = void (*)(void* inventory, void* item);
using GridIndexFn         = int32_t (*)(void* owner, uint32_t page, uint8_t alternate);
using GridSizeFn          = void (*)(uint8_t bank, int32_t grid, uint32_t zero, uint8_t* record);
using MarkChangedFn       = void (*)(void* unit, uint32_t changed);
using SyncPlayerFn        = void (*)(void* game, void* player, uint32_t flags);
using SendItemActionFn    = void (*)(void* game, void* unit, void* item, uint32_t action, uint32_t a5, uint32_t a6, uint8_t page,
                                     uint8_t extra, uint32_t xy);
using SendCursorClearedFn = void (*)(void* client, void* player);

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
	SymbolInventory(Resolver& r, gamedata::InventoryProvider& pages, internal::ThreadQueues& threads)
		: pages_(pages),
		  threads_(threads),
		  unitInventory_(r.Fn<UnitInventoryFn>("game.fn.unit_get_inventory")),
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
		  setPageByte_(r.Fn<ItemSetByteFn>("game.fn.item_set_page_byte")),
		  placeInGrid_(r.Fn<PlaceInGridFn>("game.fn.inventory_place_in_grid")),
		  currentServerGame_(r.Fn<CurrentServerGameFn>("host.fn.current_server_game")),
		  findServer_(r.Fn<FindServerUnitFn>("game.fn.server_find_unit")),
		  unitGame_(r.Fn<UnitPtrFn>("game.fn.unit_game")),
		  unitClient_(r.Fn<UnitPtrFn>("game.fn.UnitClient")),
		  setCursorItem_(r.Fn<SetCursorItemFn>("game.fn.inventory_set_cursor_item")),
		  removeItem_(r.Fn<ItemIntFn>("game.fn.inventory_remove_item")),
		  gridIndex_(r.Fn<GridIndexFn>("game.fn.original_ResolveCustomPlayerPageInventoryRecordId")),
		  gridSize_(r.Fn<GridSizeFn>("game.fn.original_ResolveInventoryGridInfo")),
		  markChanged_(r.Fn<MarkChangedFn>("game.fn.unit_mark_inventory_changed")),
		  syncPlayer_(r.Fn<SyncPlayerFn>("game.fn.server_sync_player")),
		  sendItemAction_(r.Fn<SendItemActionFn>("game.fn.server_send_item_action")),
		  sendCursorCleared_(r.Fn<SendCursorClearedFn>("game.fn.server_send_cursor_cleared")),
		  clientSession_(r.Var("game.var.client_session")),
		  session_(r.Var("game.var.session")),
		  sessionRole_(r.Field("game.field.session.role")),
		  clientGame_(r.Field("game.field.client.game")),
		  clientPlayerUnit_(r.Field("game.field.client.player_unit")),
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
		  itemDataPageByte_(r.Field("game.field.item_data.page_byte")),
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
		  sessionRoleOffline_(static_cast<int32_t>(r.Const("game.const.session_role_offline"))),
		  sessionRoleListenBit_(static_cast<int32_t>(r.Const("game.const.session_role_listen_bit"))),
		  gridInfoSize_(r.Const("game.const.grid_info_size")),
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
		  flagPendingRemoval_(r.Const("game.const.unit_flag_pending_removal")),
		  itemFlagIdentified_(static_cast<int32_t>(r.Const("game.const.item_flag_identified"))),
		  itemFlagEthereal_(static_cast<int32_t>(r.Const("game.const.item_flag_ethereal"))),
		  itemTypeGold_(static_cast<int32_t>(r.Const("game.const.item_type_gold"))),
		  statGold_(r.Const("game.const.stat_gold")),
		  statQuantity_(r.Const("game.const.stat_quantity")),
		  statDurability_(r.Const("game.const.stat_durability")),
		  statSockets_(r.Const("game.const.stat_num_sockets")),
		  alive_(std::make_shared<Alive>()) {
		alive_->self = this;
	}

	~SymbolInventory() override {
		if (alive_) {
			std::lock_guard lock(alive_->mutex);
			alive_->self = nullptr;
		}
	}

	void* UnitInventory(void* unit) noexcept override {
		if (unit == nullptr) {
			return nullptr;
		}
		void* inventory = Call(unitInventory_, nullptr, unit, "core/host/src/families/units_inventory_game.cpp", __LINE__);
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

	Result ExecuteLocalMove(uint64_t page, D2RL::Inventory::LocalPlayerPageMoveKind kind, uint32_t x, uint32_t y) noexcept override {
		if (page == D2RL::Inventory::InvalidHandle) {
			return Result::InvalidArgument;
		}
		MoveOp op = MoveOp::CursorToPage;
		if (kind == D2RL::Inventory::LocalPlayerPageMoveKind::CursorToPage) {
			op = MoveOp::CursorToPage;
		} else if (kind == D2RL::Inventory::LocalPlayerPageMoveKind::PageToCursor) {
			op = MoveOp::PageToCursor;
		} else {
			return Result::InvalidArgument;
		}
		return DispatchMove({op, page, x, y});
	}

	Result ExecuteMovePageToStock(uint64_t page, int32_t x, int32_t y) noexcept override {
		if (page == D2RL::Inventory::InvalidHandle || x < 0 || y < 0) {
			return Result::InvalidArgument;
		}
		return DispatchMove({MoveOp::PageToStock, page, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
	}

	Result ExecuteMoveStockToPage(uint64_t page, int32_t x, int32_t y) noexcept override {
		if (page == D2RL::Inventory::InvalidHandle || x < 0 || y < 0) {
			return Result::InvalidArgument;
		}
		return DispatchMove({MoveOp::StockToPage, page, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
	}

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
		void* inventory = Call(unitInventory_, nullptr, player, "core/host/src/families/units_inventory_game.cpp", __LINE__);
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
		if (!CallVoidOk(itemSize_, item, &w, &h, "core/host/src/families/units_inventory_game.cpp", __LINE__)) {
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
	static constexpr size_t MaxGridInfoSize = 64;

	enum class MoveOp : uint8_t {
		CursorToPage,
		PageToCursor,
		PageToStock,
		StockToPage,
	};

	enum class RectSearch : uint8_t {
		Found,
		Full,
		Fault,
	};

	struct MoveRequest {
		MoveOp   op   = MoveOp::CursorToPage;
		uint64_t page = 0;
		uint32_t x    = 0;
		uint32_t y    = 0;
	};

	struct MoveContext {
		void* game      = nullptr;
		void* client    = nullptr;
		void* player    = nullptr;
		void* inventory = nullptr;
	};

	struct PageUseGuard {
		gamedata::InventoryProvider&         pages;
		gamedata::InventoryProvider::PageUse use;
		~PageUseGuard() {
			if (use.handle != 0) {
				pages.ReleasePageUse(use);
			}
		}
	};

	struct Alive {
		std::mutex       mutex;
		SymbolInventory* self = nullptr;
	};

	enum class MovePhase : uint8_t {
		Pending,
		Running,
		Done,
		Abandoned,
	};

	struct MoveSyncState {
		std::shared_ptr<Alive>  alive;
		MoveRequest             req {};
		uint64_t                expectedRevision = 0;
		std::mutex              mutex;
		std::condition_variable cv;
		MovePhase               phase  = MovePhase::Pending;
		Result                  result = Result::Unavailable;
	};

	static constexpr uint32_t PackXY(uint32_t x, uint32_t y) noexcept {
		return (x & 0xffffu) | (y << 16);
	}

	static void RunPostedMove(void* rawContext, internal::TaskDisposition disposition) noexcept {
		std::unique_ptr<std::shared_ptr<MoveSyncState>> holder(static_cast<std::shared_ptr<MoveSyncState>*>(rawContext));
		std::shared_ptr<MoveSyncState>                  state = std::move(*holder);
		holder.reset();
		if (!state) {
			return;
		}
		{
			std::lock_guard lock(state->mutex);
			if (state->phase != MovePhase::Pending) {
				return;
			}
			if (disposition != internal::TaskDisposition::Run) {
				state->result = Result::Unavailable;
				state->phase  = MovePhase::Done;
				state->cv.notify_one();
				return;
			}
			state->phase = MovePhase::Running;
		}
		Result r = Result::Unavailable;
		if (state->alive) {
			std::lock_guard aliveLock(state->alive->mutex);
			if (SymbolInventory* self = state->alive->self; self != nullptr) {
				PageUseGuard guard {self->pages_, self->pages_.AcquirePageUse()};
				if (guard.use.handle == state->req.page && guard.use.revision == state->expectedRevision) {
					r = self->ExecuteOnGameThread(state->req, guard.use);
				}
			}
		}
		{
			std::lock_guard lock(state->mutex);
			state->result = r;
			state->phase  = MovePhase::Done;
		}
		state->cv.notify_one();
	}

	[[nodiscard]] bool MoveSymbolsReady() const noexcept {
		return currentServerGame_ != nullptr && findServer_ != nullptr && unitGame_ != nullptr && unitClient_ != nullptr &&
		       setCursorItem_ != nullptr && removeItem_ != nullptr && setUnitMode_ != nullptr && setBodyLocation_ != nullptr &&
		       setInventoryPage_ != nullptr && setPageByte_ != nullptr && placeInGrid_ != nullptr && itemSize_ != nullptr &&
		       itemLocation_ != nullptr && gridIndex_ != nullptr && gridSize_ != nullptr && markChanged_ != nullptr &&
		       syncPlayer_ != nullptr && sendItemAction_ != nullptr && sendCursorCleared_ != nullptr && session_ != nullptr;
	}

	[[nodiscard]] bool AuthoritativeSession() const noexcept {
		int32_t role = 0;
		if (session_ == nullptr || !TryRead(session_, sessionRole_, role)) {
			return false;
		}
		return role == sessionRoleOffline_ || role == (sessionRoleOffline_ | sessionRoleListenBit_);
	}

	[[nodiscard]] bool ValidPageUse(const gamedata::InventoryProvider::PageUse& use, uint64_t page) noexcept {
		return use.handle != 0 && use.handle == page && pages_.PageUseValid(use) &&
		       use.width >= 1 && use.width <= 16 && use.height >= 1 && use.height <= 16;
	}

	Result DispatchMove(const MoveRequest& req) noexcept {
		if (threads_.isGameThread()) {
			PageUseGuard guard {pages_, pages_.AcquirePageUse()};
			return ExecuteOnGameThread(req, guard.use);
		}
		if (!threads_.isUiThread()) {
			return Result::Busy;
		}
		if (!AuthoritativeSession()) {
			return Result::Unsupported;
		}
		uint64_t expectedRevision = 0;
		{
			PageUseGuard guard {pages_, pages_.AcquirePageUse()};
			if (!ValidPageUse(guard.use, req.page)) {
				return Result::Unavailable;
			}
			expectedRevision = guard.use.revision;
		}
		try {
			auto state              = std::make_shared<MoveSyncState>();
			state->alive            = alive_;
			state->req              = req;
			state->expectedRevision = expectedRevision;
			auto* taskCtx           = new (std::nothrow) std::shared_ptr<MoveSyncState>(state);
			if (taskCtx == nullptr) {
				return Result::Unavailable;
			}
			const internal::Task task {&RunPostedMove, taskCtx, internal::kCoreOwner};
			if (threads_.postToGame(task) != internal::QueueStatus::Accepted) {
				delete taskCtx;
				return Result::Unavailable;
			}
			std::unique_lock lock(state->mutex);
			if (!state->cv.wait_for(lock, std::chrono::milliseconds(250), [&] { return state->phase == MovePhase::Done; })) {
				if (state->phase == MovePhase::Pending) {
					state->phase = MovePhase::Abandoned;
					return Result::Busy;
				}
				state->cv.wait(lock, [&] { return state->phase == MovePhase::Done; });
			}
			return state->result;
		} catch (...) {
			return Result::Unavailable;
		}
	}

	Result ExecuteOnGameThread(const MoveRequest& req, const gamedata::InventoryProvider::PageUse& use) noexcept {
		if (!ValidPageUse(use, req.page) || !MoveSymbolsReady()) {
			return Result::Unavailable;
		}
		if (!AuthoritativeSession()) {
			return Result::Unsupported;
		}
		void* game = Call(currentServerGame_, nullptr);
		if (game == nullptr) {
			return Result::Unavailable;
		}
		void*    clientPlayer = PageLocalPlayer();
		uint32_t playerId     = 0;
		if (clientPlayer == nullptr || !TryRead(clientPlayer, unitId_, playerId)) {
			return Result::Unavailable;
		}
		void*    serverPlayer = Call(findServer_, nullptr, game, static_cast<int32_t>(kindPlayer_), playerId);
		uint32_t kind         = UINT32_MAX;
		uint32_t id           = 0;
		if (serverPlayer == nullptr || !TryRead(serverPlayer, unitKind_, kind) || kind != kindPlayer_ ||
		    !TryRead(serverPlayer, unitId_, id) || id != playerId) {
			return Result::Unavailable;
		}
		if (Call(unitGame_, nullptr, serverPlayer) != game) {
			return Result::Unavailable;
		}
		if (const Result gridCheck = CheckCustomGrid(serverPlayer, use.width, use.height); gridCheck != Result::Success) {
			return gridCheck;
		}
		uint32_t flags2 = 0;
		if (!TryRead(serverPlayer, unitFlags2_, flags2) || (flags2 & flagPendingRemoval_) != 0) {
			return Result::Unavailable;
		}
		void* serverInv = UnitInventory(serverPlayer);
		void* invOwner  = nullptr;
		if (serverInv == nullptr || !TryRead(serverInv, inventoryOwner_, invOwner) || invOwner != serverPlayer) {
			return Result::Unavailable;
		}
		void* client       = Call(unitClient_, nullptr, serverPlayer);
		void* clientGame   = nullptr;
		void* clientUnit   = nullptr;
		if (client == nullptr || !TryRead(client, clientGame_, clientGame) || clientGame != game ||
		    !TryRead(client, clientPlayerUnit_, clientUnit) || clientUnit != serverPlayer) {
			return Result::Unavailable;
		}
		const MoveContext ctx {game, client, serverPlayer, serverInv};
		switch (req.op) {
		case MoveOp::CursorToPage:
			return DoCursorToPage(ctx, use, req.x, req.y);
		case MoveOp::PageToCursor:
			return DoPageToCursor(ctx, use, req.x, req.y);
		case MoveOp::PageToStock:
			return DoPageToStock(ctx, use, req.x, req.y);
		case MoveOp::StockToPage:
			return DoStockToPage(ctx, use, req.x, req.y);
		}
		return Result::InvalidArgument;
	}

	bool TrySetMode(void* item, uint32_t mode) const noexcept {
		(void)Call(setUnitMode_, 0, item, static_cast<int32_t>(mode));
		uint32_t actual = UINT32_MAX;
		return TryRead(item, unitMode_, actual) && actual == mode;
	}

	uint8_t ReadPageByte(void* item) const noexcept {
		const void* data = Read<void*>(item, unitData_);
		return data != nullptr ? Read<uint8_t>(data, itemDataPageByte_) : uint8_t {0};
	}

	void RollbackToCursor(void* inv, void* item, uint8_t origPageByte) noexcept {
		(void)TrySetMode(item, modeCursor_);
		(void)CallVoidOk(setBodyLocation_, item, uint8_t {0});
		(void)CallVoidOk(setInventoryPage_, item, uint8_t {0xff});
		(void)CallVoidOk(setPageByte_, item, origPageByte);
		(void)CallVoidOk(setCursorItem_, inv, item);
	}

	void RollbackToGrid(void* inv, void* item, const Location& loc, int32_t grid, uint8_t origPageByte) noexcept {
		(void)TrySetMode(item, modeStored_);
		(void)CallVoidOk(setBodyLocation_, item, loc.bodyLocation);
		(void)CallVoidOk(setInventoryPage_, item, loc.page);
		(void)Call(placeInGrid_, 0, inv, item, static_cast<uint32_t>(loc.x), static_cast<uint32_t>(loc.y), grid, 0u, loc.page);
		(void)CallVoidOk(setPageByte_, item, origPageByte);
	}

	void SendRemoveAction(const MoveContext& ctx, void* item, uint8_t srcPage, uint8_t bodyLoc, uint32_t x, uint32_t y) noexcept {
		const uint8_t postPageByte = ReadPageByte(item);
		(void)CallVoidOk(setPageByte_, item, srcPage);
		CallVoid(sendItemAction_, ctx.game, ctx.player, item, 0x20u, 4u, 0u, srcPage, bodyLoc, PackXY(x, y));
		(void)CallVoidOk(setPageByte_, item, postPageByte);
	}

	bool ResolveStockGrid(void* player, int32_t& grid, uint32_t& width, uint32_t& height) const noexcept {
		grid         = -1;
		width        = 0;
		height       = 0;
		uint8_t bank = 0;
		if (player == nullptr || gridInfoSize_ == 0 || gridInfoSize_ > MaxGridInfoSize || !TryRead(player, unitDataSet_, bank)) {
			return false;
		}
		const int32_t resolved = Call(gridIndex_, -1, player, pageInventory_, static_cast<uint8_t>(bank != 1));
		if (resolved < 0) {
			return false;
		}
		alignas(8) uint8_t record[MaxGridInfoSize] {};
		if (!CallVoidOk(gridSize_, bank, resolved, 0u, record)) {
			return false;
		}
		const uint8_t cols = Read<uint8_t>(record, gridInfoColumns_);
		const uint8_t rows = Read<uint8_t>(record, gridInfoRows_);
		if (cols == 0 || rows == 0) {
			return false;
		}
		grid   = resolved;
		width  = cols;
		height = rows;
		return true;
	}

	Result DoCursorToPage(const MoveContext& ctx, const gamedata::InventoryProvider::PageUse& use, uint32_t x, uint32_t y) noexcept {
		if (x >= use.width || y >= use.height) {
			return Result::InvalidArgument;
		}
		void*    item = CursorItem(ctx.inventory);
		uint32_t mode = UINT32_MAX;
		if (item == nullptr || !IsItemUnit(item) || !TryRead(item, unitMode_, mode) || mode != modeCursor_) {
			return Result::NotFound;
		}
		uint8_t w = 0;
		uint8_t h = 0;
		if (!CallVoidOk(itemSize_, item, &w, &h, "core/host/src/families/units_inventory_game.cpp", __LINE__) || w == 0 || h == 0) {
			return Result::Unavailable;
		}
		if (w > use.width - x || h > use.height - y) {
			return Result::Conflict;
		}
		D2RL::Inventory::ItemPolicyDecision dec = D2RL::Inventory::ItemPolicyDecision::Unknown;
		if (const Result rc = pages_.EvaluateItemPolicy(use.handle, item, D2RL::Inventory::ItemPlacementReason::LocalMove, &dec);
		    rc != Result::Success) {
			return rc;
		}
		if (dec != D2RL::Inventory::ItemPolicyDecision::Allow) {
			return Result::PolicyRejected;
		}
		if (!pages_.PageUseValid(use)) {
			return Result::Unavailable;
		}
		uint32_t postMode = UINT32_MAX;
		if (CursorItem(ctx.inventory) != item || !IsItemUnit(item) || !TryRead(item, unitMode_, postMode) || postMode != modeCursor_) {
			return Result::Conflict;
		}
		const uint8_t customPage = static_cast<uint8_t>(pageCustom_);
		uint8_t       gridW      = 0;
		uint8_t       gridH      = 0;
		void* const*  cells      = nullptr;
		if (!ReadPageGrid(ctx.inventory, customPage, gridW, gridH, cells)) {
			return Result::Unavailable;
		}
		void*    occ           = nullptr;
		uint32_t distinctCount = 0;
		if (cells == nullptr) {
			if (gridW != 0 || gridH != 0) {
				return Result::Unavailable;
			}
		} else {
			if (gridW != use.width || gridH != use.height) {
				return Result::Unavailable;
			}
			if (!ScanRectOccupants(cells, gridW, x, y, w, h, occ, distinctCount)) {
				return Result::Unavailable;
			}
		}
		if (distinctCount >= 2) {
			return Result::Conflict;
		}
		const uint8_t itemOrigPageByte = ReadPageByte(item);
		if (distinctCount == 0) {
			if (!CallVoidOk(setCursorItem_, ctx.inventory, nullptr) || CursorItem(ctx.inventory) != nullptr) {
				return Result::Conflict;
			}
			const bool placed = TrySetMode(item, modeStored_) && CallVoidOk(setBodyLocation_, item, uint8_t {0}) &&
			                    CallVoidOk(setInventoryPage_, item, customPage) &&
			                    Call(placeInGrid_, 0, ctx.inventory, item, x, y, INT32_MIN, 0u, customPage) == 1;
			if (!placed) {
				RollbackToCursor(ctx.inventory, item, itemOrigPageByte);
				return Result::Conflict;
			}
			CallVoid(markChanged_, ctx.player, 1u);
			CallVoid(sendCursorCleared_, ctx.client, ctx.player);
			CallVoid(sendItemAction_, ctx.game, ctx.player, item, 1u, 2u, 0u, customPage, uint8_t {0}, PackXY(x, y));
			CallVoid(syncPlayer_, ctx.game, ctx.player, 0u);
			return Result::Success;
		}
		uint32_t occMode = UINT32_MAX;
		if (occ == item || !IsItemUnit(occ) || !TryRead(occ, unitMode_, occMode) || occMode != modeStored_) {
			return Result::Conflict;
		}
		const Location occLoc = ReadLocation(occ);
		if (occLoc.page != customPage) {
			return Result::Conflict;
		}
		const uint8_t occOrigPageByte = ReadPageByte(occ);
		if (Call(removeItem_, 0, occ) != 1) {
			return Result::Conflict;
		}
		if (!CallVoidOk(setCursorItem_, ctx.inventory, nullptr) || CursorItem(ctx.inventory) != nullptr) {
			RollbackToGrid(ctx.inventory, occ, occLoc, INT32_MIN, occOrigPageByte);
			return Result::Conflict;
		}
		const bool placed = TrySetMode(item, modeStored_) && CallVoidOk(setBodyLocation_, item, uint8_t {0}) &&
		                    CallVoidOk(setInventoryPage_, item, customPage) &&
		                    Call(placeInGrid_, 0, ctx.inventory, item, x, y, INT32_MIN, 0u, customPage) == 1;
		if (!placed) {
			RollbackToGrid(ctx.inventory, occ, occLoc, INT32_MIN, occOrigPageByte);
			RollbackToCursor(ctx.inventory, item, itemOrigPageByte);
			return Result::Conflict;
		}
		const bool onCursor = TrySetMode(occ, modeCursor_) && CallVoidOk(setBodyLocation_, occ, uint8_t {0}) &&
		                      CallVoidOk(setInventoryPage_, occ, uint8_t {0xff}) && CallVoidOk(setCursorItem_, ctx.inventory, occ) &&
		                      CursorItem(ctx.inventory) == occ;
		if (!onCursor) {
			(void)CallVoidOk(setCursorItem_, ctx.inventory, nullptr);
			(void)Call(removeItem_, 0, item);
			RollbackToGrid(ctx.inventory, occ, occLoc, INT32_MIN, occOrigPageByte);
			RollbackToCursor(ctx.inventory, item, itemOrigPageByte);
			return Result::Conflict;
		}
		CallVoid(markChanged_, ctx.player, 1u);
		SendRemoveAction(ctx, occ, customPage, occLoc.bodyLocation, occLoc.x, occLoc.y);
		CallVoid(sendItemAction_, ctx.game, ctx.player, item, 1u, 2u, 0u, customPage, uint8_t {0}, PackXY(x, y));
		CallVoid(sendItemAction_, ctx.game, ctx.player, occ, 0u, 0x100000u, 4u, uint8_t {0xff}, uint8_t {0}, 0u);
		CallVoid(syncPlayer_, ctx.game, ctx.player, 0u);
		return Result::Success;
	}

	Result DoPageToCursor(const MoveContext& ctx, const gamedata::InventoryProvider::PageUse& use, uint32_t x, uint32_t y) noexcept {
		if (x >= use.width || y >= use.height) {
			return Result::InvalidArgument;
		}
		if (CursorItem(ctx.inventory) != nullptr) {
			return Result::Conflict;
		}
		const uint8_t customPage = static_cast<uint8_t>(pageCustom_);
		uint8_t       gridW      = 0;
		uint8_t       gridH      = 0;
		void* const*  cells      = nullptr;
		if (!ReadPageGrid(ctx.inventory, customPage, gridW, gridH, cells)) {
			return Result::Unavailable;
		}
		if (cells == nullptr) {
			return gridW == 0 && gridH == 0 ? Result::NotFound : Result::Unavailable;
		}
		if (gridW != use.width || gridH != use.height) {
			return Result::Unavailable;
		}
		void* item = nullptr;
		if (!ReadGridCell(cells, gridW, x, y, item)) {
			return Result::Unavailable;
		}
		if (item == nullptr) {
			return Result::NotFound;
		}
		uint32_t mode = UINT32_MAX;
		if (!IsItemUnit(item) || !TryRead(item, unitMode_, mode) || mode != modeStored_) {
			return Result::Unavailable;
		}
		const Location loc = ReadLocation(item);
		if (loc.page != customPage) {
			return Result::Unavailable;
		}
		const uint8_t origPageByte = ReadPageByte(item);
		if (Call(removeItem_, 0, item) != 1) {
			return Result::Unavailable;
		}
		const bool onCursor = TrySetMode(item, modeCursor_) && CallVoidOk(setBodyLocation_, item, uint8_t {0}) &&
		                      CallVoidOk(setInventoryPage_, item, uint8_t {0xff}) && CallVoidOk(setCursorItem_, ctx.inventory, item) &&
		                      CursorItem(ctx.inventory) == item;
		if (!onCursor) {
			(void)CallVoidOk(setCursorItem_, ctx.inventory, nullptr);
			RollbackToGrid(ctx.inventory, item, loc, INT32_MIN, origPageByte);
			return Result::Unavailable;
		}
		CallVoid(markChanged_, ctx.player, 1u);
		SendRemoveAction(ctx, item, customPage, loc.bodyLocation, loc.x, loc.y);
		CallVoid(sendItemAction_, ctx.game, ctx.player, item, 0u, 0x100000u, 4u, uint8_t {0xff}, uint8_t {0}, 0u);
		CallVoid(syncPlayer_, ctx.game, ctx.player, 0u);
		return Result::Success;
	}

	Result DoPageToStock(const MoveContext& ctx, const gamedata::InventoryProvider::PageUse& use, uint32_t x, uint32_t y) noexcept {
		if (x >= use.width || y >= use.height) {
			return Result::InvalidArgument;
		}
		if (CursorItem(ctx.inventory) != nullptr) {
			return Result::Conflict;
		}
		const uint8_t customPage = static_cast<uint8_t>(pageCustom_);
		const uint8_t stockPage  = static_cast<uint8_t>(pageInventory_);
		uint8_t       gridW      = 0;
		uint8_t       gridH      = 0;
		void* const*  cells      = nullptr;
		if (!ReadPageGrid(ctx.inventory, customPage, gridW, gridH, cells)) {
			return Result::Unavailable;
		}
		if (cells == nullptr) {
			return gridW == 0 && gridH == 0 ? Result::NotFound : Result::Unavailable;
		}
		if (gridW != use.width || gridH != use.height) {
			return Result::Unavailable;
		}
		void* item = nullptr;
		if (!ReadGridCell(cells, gridW, x, y, item)) {
			return Result::Unavailable;
		}
		if (item == nullptr) {
			return Result::NotFound;
		}
		uint32_t mode = UINT32_MAX;
		if (!IsItemUnit(item) || !TryRead(item, unitMode_, mode) || mode != modeStored_) {
			return Result::Unavailable;
		}
		const Location loc = ReadLocation(item);
		if (loc.page != customPage) {
			return Result::Unavailable;
		}
		uint8_t w = 0;
		uint8_t h = 0;
		if (!CallVoidOk(itemSize_, item, &w, &h, "core/host/src/families/units_inventory_game.cpp", __LINE__) || w == 0 || h == 0) {
			return Result::Unavailable;
		}
		int32_t  stockGrid = -1;
		uint32_t stockW    = 0;
		uint32_t stockH    = 0;
		if (!ResolveStockGrid(ctx.player, stockGrid, stockW, stockH)) {
			return Result::Unavailable;
		}
		uint8_t      sGridW     = 0;
		uint8_t      sGridH     = 0;
		void* const* stockCells = nullptr;
		if (!ReadPageGrid(ctx.inventory, stockPage, sGridW, sGridH, stockCells)) {
			return Result::Unavailable;
		}
		if (stockCells == nullptr) {
			if (sGridW != 0 || sGridH != 0) {
				return Result::Unavailable;
			}
		} else if (sGridW != stockW || sGridH != stockH) {
			return Result::Unavailable;
		}
		uint32_t         dstX   = 0;
		uint32_t         dstY   = 0;
		const RectSearch search = FindFreeRect(stockCells, stockW, stockH, w, h, dstX, dstY);
		if (search == RectSearch::Fault) {
			return Result::Unavailable;
		}
		if (search == RectSearch::Full) {
			return Result::Conflict;
		}
		const uint8_t origPageByte = ReadPageByte(item);
		if (Call(removeItem_, 0, item) != 1) {
			return Result::Conflict;
		}
		const bool placed = TrySetMode(item, modeStored_) && CallVoidOk(setBodyLocation_, item, uint8_t {0}) &&
		                    CallVoidOk(setInventoryPage_, item, stockPage) &&
		                    Call(placeInGrid_, 0, ctx.inventory, item, dstX, dstY, stockGrid, 0u, stockPage) == 1;
		if (!placed) {
			RollbackToGrid(ctx.inventory, item, loc, INT32_MIN, origPageByte);
			return Result::Conflict;
		}
		CallVoid(markChanged_, ctx.player, 1u);
		SendRemoveAction(ctx, item, customPage, loc.bodyLocation, loc.x, loc.y);
		CallVoid(sendItemAction_, ctx.game, ctx.player, item, 1u, 2u, 0u, stockPage, uint8_t {0}, PackXY(dstX, dstY));
		CallVoid(syncPlayer_, ctx.game, ctx.player, 0u);
		return Result::Success;
	}

	Result DoStockToPage(const MoveContext& ctx, const gamedata::InventoryProvider::PageUse& use, uint32_t x, uint32_t y) noexcept {
		if (CursorItem(ctx.inventory) != nullptr) {
			return Result::Conflict;
		}
		int32_t  stockGrid = -1;
		uint32_t stockW    = 0;
		uint32_t stockH    = 0;
		if (!ResolveStockGrid(ctx.player, stockGrid, stockW, stockH)) {
			return Result::Unavailable;
		}
		if (x >= stockW || y >= stockH) {
			return Result::InvalidArgument;
		}
		const uint8_t customPage = static_cast<uint8_t>(pageCustom_);
		const uint8_t stockPage  = static_cast<uint8_t>(pageInventory_);
		uint8_t       sGridW     = 0;
		uint8_t       sGridH     = 0;
		void* const*  stockCells = nullptr;
		if (!ReadPageGrid(ctx.inventory, stockPage, sGridW, sGridH, stockCells)) {
			return Result::Unavailable;
		}
		if (stockCells == nullptr) {
			return sGridW == 0 && sGridH == 0 ? Result::NotFound : Result::Unavailable;
		}
		if (sGridW != stockW || sGridH != stockH) {
			return Result::Unavailable;
		}
		void* item = nullptr;
		if (!ReadGridCell(stockCells, sGridW, x, y, item)) {
			return Result::Unavailable;
		}
		if (item == nullptr) {
			return Result::NotFound;
		}
		uint32_t mode = UINT32_MAX;
		if (!IsItemUnit(item) || !TryRead(item, unitMode_, mode) || mode != modeStored_) {
			return Result::Unavailable;
		}
		Location loc = ReadLocation(item);
		if (loc.page != stockPage) {
			return Result::Unavailable;
		}
		uint8_t w = 0;
		uint8_t h = 0;
		if (!CallVoidOk(itemSize_, item, &w, &h, "core/host/src/families/units_inventory_game.cpp", __LINE__) || w == 0 || h == 0) {
			return Result::Unavailable;
		}
		D2RL::Inventory::ItemPolicyDecision dec = D2RL::Inventory::ItemPolicyDecision::Unknown;
		if (const Result rc = pages_.EvaluateItemPolicy(use.handle, item, D2RL::Inventory::ItemPlacementReason::LocalMove, &dec);
		    rc != Result::Success) {
			return rc;
		}
		if (dec != D2RL::Inventory::ItemPolicyDecision::Allow) {
			return Result::PolicyRejected;
		}
		if (!pages_.PageUseValid(use)) {
			return Result::Unavailable;
		}
		if (CursorItem(ctx.inventory) != nullptr) {
			return Result::Conflict;
		}
		if (!ReadPageGrid(ctx.inventory, stockPage, sGridW, sGridH, stockCells)) {
			return Result::Unavailable;
		}
		if (stockCells == nullptr) {
			return sGridW == 0 && sGridH == 0 ? Result::NotFound : Result::Unavailable;
		}
		if (sGridW != stockW || sGridH != stockH) {
			return Result::Unavailable;
		}
		void* postItem = nullptr;
		if (!ReadGridCell(stockCells, sGridW, x, y, postItem)) {
			return Result::Unavailable;
		}
		if (postItem == nullptr) {
			return Result::NotFound;
		}
		if (postItem != item) {
			return Result::Conflict;
		}
		uint32_t postMode = UINT32_MAX;
		if (!IsItemUnit(item) || !TryRead(item, unitMode_, postMode) || postMode != modeStored_) {
			return Result::Conflict;
		}
		loc = ReadLocation(item);
		if (loc.page != stockPage) {
			return Result::Conflict;
		}
		if (!CallVoidOk(itemSize_, item, &w, &h, "core/host/src/families/units_inventory_game.cpp", __LINE__) || w == 0 || h == 0) {
			return Result::Unavailable;
		}
		uint8_t      cGridW      = 0;
		uint8_t      cGridH      = 0;
		void* const* customCells = nullptr;
		if (!ReadPageGrid(ctx.inventory, customPage, cGridW, cGridH, customCells)) {
			return Result::Unavailable;
		}
		if (customCells == nullptr) {
			if (cGridW != 0 || cGridH != 0) {
				return Result::Unavailable;
			}
		} else if (cGridW != use.width || cGridH != use.height) {
			return Result::Unavailable;
		}
		uint32_t         dstX   = 0;
		uint32_t         dstY   = 0;
		const RectSearch search = FindFreeRect(customCells, use.width, use.height, w, h, dstX, dstY);
		if (search == RectSearch::Fault) {
			return Result::Unavailable;
		}
		if (search == RectSearch::Full) {
			return Result::Conflict;
		}
		const uint8_t origPageByte = ReadPageByte(item);
		if (Call(removeItem_, 0, item) != 1) {
			return Result::Conflict;
		}
		const bool placed = TrySetMode(item, modeStored_) && CallVoidOk(setBodyLocation_, item, uint8_t {0}) &&
		                    CallVoidOk(setInventoryPage_, item, customPage) &&
		                    Call(placeInGrid_, 0, ctx.inventory, item, dstX, dstY, INT32_MIN, 0u, customPage) == 1;
		if (!placed) {
			RollbackToGrid(ctx.inventory, item, loc, stockGrid, origPageByte);
			return Result::Conflict;
		}
		CallVoid(markChanged_, ctx.player, 1u);
		SendRemoveAction(ctx, item, stockPage, loc.bodyLocation, loc.x, loc.y);
		CallVoid(sendItemAction_, ctx.game, ctx.player, item, 1u, 2u, 0u, customPage, uint8_t {0}, PackXY(dstX, dstY));
		CallVoid(syncPlayer_, ctx.game, ctx.player, 0u);
		return Result::Success;
	}

	static bool ReadGridCell(void* const* cells, uint32_t gw, uint32_t x, uint32_t y, void*& outItem) noexcept {
		outItem = nullptr;
		__try {
			outItem = cells[static_cast<size_t>(y) * gw + x];
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			outItem = nullptr;
			return false;
		}
	}

	static bool ScanRectOccupants(void* const* cells, uint32_t gw, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	                              void*& firstOccupant, uint32_t& distinctCount) noexcept {
		firstOccupant = nullptr;
		distinctCount = 0;
		__try {
			for (uint32_t yy = y; yy < y + h; ++yy) {
				for (uint32_t xx = x; xx < x + w; ++xx) {
					void* cell = cells[static_cast<size_t>(yy) * gw + xx];
					if (cell == nullptr) {
						continue;
					}
					if (distinctCount == 0) {
						firstOccupant = cell;
						distinctCount = 1;
					} else if (cell != firstOccupant) {
						distinctCount = 2;
						return true;
					}
				}
			}
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			firstOccupant = nullptr;
			distinctCount = 0;
			return false;
		}
	}

	static RectSearch FindFreeRect(void* const* cells, uint32_t gw, uint32_t gh, uint32_t w, uint32_t h, uint32_t& outX,
	                               uint32_t& outY) noexcept {
		outX = 0;
		outY = 0;
		if (w == 0 || h == 0 || w > gw || h > gh) {
			return RectSearch::Full;
		}
		if (cells == nullptr) {
			return RectSearch::Found;
		}
		__try {
			const uint32_t maxY = gh - h;
			const uint32_t maxX = gw - w;
			for (uint32_t y = 0; y <= maxY; ++y) {
				for (uint32_t x = 0; x <= maxX; ++x) {
					bool free = true;
					for (uint32_t yy = y; yy < y + h && free; ++yy) {
						for (uint32_t xx = x; xx < x + w; ++xx) {
							if (cells[static_cast<size_t>(yy) * gw + xx] != nullptr) {
								free = false;
								break;
							}
						}
					}
					if (free) {
						outX = x;
						outY = y;
						return RectSearch::Found;
					}
				}
			}
			return RectSearch::Full;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return RectSearch::Fault;
		}
	}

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

	bool ReadPageGrid(void* inventory, uint8_t page, uint8_t& gridW, uint8_t& gridH, void* const*& cells) const noexcept {
		gridW          = 0;
		gridH          = 0;
		cells          = nullptr;
		uint64_t count = 0;
		if (!TryRead(inventory, inventoryGridCount_, count)) {
			return false;
		}
		const uint64_t index = static_cast<uint64_t>(page) + gridPageBias_;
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

	bool ReadCustomGrid(void* inventory, uint8_t& gridW, uint8_t& gridH, void* const*& cells) const noexcept {
		return ReadPageGrid(inventory, static_cast<uint8_t>(pageCustom_), gridW, gridH, cells);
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

	gamedata::InventoryProvider& pages_;
	internal::ThreadQueues&      threads_;
	UnitInventoryFn              unitInventory_;
	InventoryItemFn              cursorItem_;
	EquippedItemFn               equippedItem_;
	ItemLocationFn               itemLocation_;
	DataTablesFn                 dataTables_;
	ItemRecordFn                 itemRecord_;
	HasStateFn                   hasState_;
	ItemIndexFn                  itemIsType_;
	ItemByteFn                   sharedStashQuantity_;
	WideUnitStatFn               unitStat_;
	ItemIntFn                    maxStack_;
	ItemIndexFn                  hasFlag_;
	ItemIntFn                    quality_;
	ItemIntFn                    itemLevel_;
	ItemIntFn                    maxDurability_;
	ItemIntFn                    qualityRecord_;
	ItemIndexFn                  prefixId_;
	ItemIndexFn                  suffixId_;
	CountFn                      stashTabCount_;
	InventoryItemFn              firstStashTab_;
	CountFn                      localPlayerIndex_;
	PlayerByIndexFn              playerByIndex_;
	ItemSizeFn                   itemSize_;
	SetUnitModeFn                setUnitMode_;
	ItemSetByteFn                setBodyLocation_;
	ItemSetByteFn                setInventoryPage_;
	ItemSetByteFn                setPageByte_;
	PlaceInGridFn                placeInGrid_;
	CurrentServerGameFn          currentServerGame_;
	FindServerUnitFn             findServer_;
	UnitPtrFn                    unitGame_;
	UnitPtrFn                    unitClient_;
	SetCursorItemFn              setCursorItem_;
	ItemIntFn                    removeItem_;
	GridIndexFn                  gridIndex_;
	GridSizeFn                   gridSize_;
	MarkChangedFn                markChanged_;
	SyncPlayerFn                 syncPlayer_;
	SendItemActionFn             sendItemAction_;
	SendCursorClearedFn          sendCursorCleared_;
	void*                        clientSession_;
	void*                        session_;
	size_t                       sessionRole_, clientGame_, clientPlayerUnit_;
	size_t                       unitKind_, unitId_, unitMode_, unitData_, unitDataSet_, unitClassId_, unitGenerationSeed_, unitFlags2_;
	size_t                       itemDataOwnerInventory_, itemDataNext_, itemDataItemSeed_, itemDataPageByte_;
	size_t                       inventoryTag_, inventoryFirstItem_, inventoryOwner_, inventoryItemCount_, inventoryGrids_, inventoryGridCount_;
	size_t                       gridWidth_, gridHeight_, gridCells_, gridInfoColumns_, gridInfoRows_;
	size_t                       locationPage_, locationX_, locationY_, locationBody_;
	size_t                       tabUnitId_, tabHidden_, tabDisabled_, tabNext_;
	size_t                       sessionActiveGame_, sessionPlayerIds_;
	size_t                       itemTypeRows_, itemTypeCount_, itemTypeCode_, itemRecordCode_;
	int32_t                      sessionRoleOffline_, sessionRoleListenBit_;
	uint32_t                     gridInfoSize_;
	uint32_t                     itemTypeStride_, locationSize_, inventoryTagValue_, gridStride_, gridPageBias_, itemTypesDataSet_;
	uint32_t                     kindPlayer_, kindItem_;
	uint32_t                     modeStored_, modeEquipped_, modeBelt_, modeGround_, modeCursor_;
	uint32_t                     pageInventory_, pageEquipment_, pageTrade_, pageCube_, pageStash_, pageBelt_, pageCustom_;
	int32_t                      stateSharedStash_, stateRelocationBlocked_;
	uint32_t                     flagDead_, flagSocketed_, flagPendingRemoval_;
	int32_t                      itemFlagIdentified_, itemFlagEthereal_, itemTypeGold_;
	uint32_t                     statGold_, statQuantity_, statDurability_, statSockets_;
	std::shared_ptr<Alive>       alive_;
};

thread_local const ol_item_grid_event* tGridEvent = nullptr;

}

std::unique_ptr<gamedata::GameUnits> CreateGameUnits(const GameSymbols& symbols, const gamedata::GameData& game, std::string& missing) {
	Resolver r(symbols, missing);
	auto     units = std::make_unique<SymbolUnits>(r, game);
	return r.Ok() ? std::move(units) : nullptr;
}

std::unique_ptr<gamedata::InventoryGame> CreateInventoryGame(const GameSymbols& symbols, gamedata::InventoryProvider& pages,
                                                             internal::ThreadQueues& threads, std::string& missing) {
	Resolver r(symbols, missing);
	auto     inventory = std::make_unique<SymbolInventory>(r, pages, threads);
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
