// Contract test: Item (service 15) over a fake game-symbol resolver.
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/items.h>

#include <D2RLPlugin/item.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "gamedata_test_support.h"
#include "seam_fakes.h"

using namespace openloader;
using namespace openloader::gamedata::test;
using D2RL::Items::ItemContainer;
using D2RL::Items::ItemServiceCapability;
using D2RL::Items::ItemServiceCapabilityBit;

namespace {

uint64_t DefaultFn() noexcept { return 0; }
alignas(8) uint8_t g_defaultVar[64] {};

class FakeHost final : public internal::HostServices {
public:
	std::string                     omit;
	std::vector<std::string>        requested;
	std::map<std::string, uint64_t> overrides;
	internal::AttachSnapshot        snapshot;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return false; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		if (omit == name) {
			return OL_SYM_NOT_FOUND;
		}
		if (std::find(requested.begin(), requested.end(), name) == requested.end()) {
			requested.emplace_back(name);
		}
		if (const auto it = overrides.find(name); it != overrides.end()) {
			*outValue = it->second;
			return OL_SYM_OK;
		}
		switch (kind) {
		case OL_SYM_FN: *outValue = reinterpret_cast<uintptr_t>(&DefaultFn); break;
		case OL_SYM_VAR: *outValue = reinterpret_cast<uintptr_t>(g_defaultVar); break;
		default: *outValue = 1; break;
		}
		return OL_SYM_OK;
	}
};

struct Rig {
	TestHost                             host;
	core::ServiceTables                  tables;
	core::CoreEventHub                   hub;
	FakeHost                             game;
	core::GameSymbols                    symbols {game};
	fake::ThreadQueues                   queues;
	fake::LifecycleHub                   lifecycle;
	gamedata::GameData                   data;
	TestOwner*                           owner = nullptr;
	std::unique_ptr<core::ServiceFamily> family;

	Rig() {
		tables.Bind(&host.Core());
		data.runtime = &host.runtime;
		owner        = &host.AddOwner("test.item15");
	}

	void Start() {
		core::ServiceFamilyContext context {host.Core(), tables, data, &symbols, &hub, host.log, game, queues, lifecycle};
		family = core::CreateItemFamily(context);
		host.Services().Bind(data);
	}

	~Rig() {
		host.Services().Unbind();
		family.reset();
	}

	D2RL::ServiceQueryResult Query(D2RL::ServiceId id) {
		const void* table = nullptr;
		return host.Query(*owner, id, 1, &table);
	}
};

std::vector<std::string> RequestedNames() {
	Rig rig;
	rig.Start();
	return rig.game.requested;
}

// Fake world with compact, synthetic layouts for end-to-end dispatch tests.
struct FakeWorld {
	struct Session {
		int32_t role = 1;
	};
	struct GameObj {
		uint32_t seedLo = 17;
		uint32_t seedHi = 23;
		uint8_t  uniqueBitmap[0x200] {};
	};
	struct ClientObj {
		void* game   = nullptr;
		void* player = nullptr;
	};
	struct GridEntry {
		uint64_t pad0  = 0;
		uint64_t pad1  = 0;
		uint8_t  w     = 0;
		uint8_t  h     = 0;
		void**   cells = nullptr;
	};
	struct InventoryObj {
		uint32_t   tag       = 0x54414731u;
		void*      owner     = nullptr;
		void*      firstItem = nullptr;
		uint32_t   itemCount = 0;
		GridEntry* grids     = nullptr;
		uint64_t   gridCount = 0;
		void*      cursor    = nullptr;
	};
	struct ItemDataObj {
		uint32_t quality       = 2;
		uint32_t seed0         = 11;
		uint32_t seed1         = 22;
		uint32_t itemSeed      = 33;
		uint32_t flags         = 0x10;
		uint32_t itemLevel     = 50;
		uint16_t version       = 100;
		uint8_t  pageByte      = 0;
		void*    ownerInv      = nullptr;
		void*    nextItem      = nullptr;
	};
	struct UnitObj {
		uint32_t kind           = 0;
		uint32_t id             = 0;
		int32_t  mode           = 0;
		void*    data           = nullptr;
		uint8_t  dataSet        = 1;
		uint32_t classId        = 0;
		uint32_t generationSeed = 44;
		uint32_t flags2         = 0;
	};
	struct ItemRecordRow {
		uint32_t code       = 0;
		uint32_t normCode   = 0;
		uint32_t uberCode   = 0;
		uint32_t ultraCode  = 0;
		uint8_t  invHeight  = 2;
		uint8_t  invWidth   = 2;
		uint16_t typeIndex  = 0;
		uint8_t  gemSockets = 4;
	};
	struct ItemTypeRow {
		uint8_t maxSockets[3] {2, 3, 4};
		uint8_t thresholds[2] {25, 40};
	};
	struct DataTablesObj {
		ItemRecordRow* itemsRows        = nullptr;
		uint64_t       itemsCount       = 0;
		ItemTypeRow*   itemTypeRows     = nullptr;
		uint64_t       itemTypeCount    = 0;
		void*          propertiesRows   = nullptr;
		uint64_t       propertiesCount  = 4;
		void*          cubeMainRows     = nullptr;
		uint64_t       cubeMainCount    = 0;
		uint64_t       setItemsCount    = 2;
		uint64_t       uniqueItemsCount = 2;
		uint8_t*       affixRows        = nullptr;
		uint64_t       affixCount       = 0;
		uint8_t*       affixPrefix      = nullptr;
		uint8_t*       affixSuffix      = nullptr;
		uint8_t*       affixAutomagic   = nullptr;
	};
	struct LocRecord {
		int32_t  kind  = 0;
		uint8_t  page  = 0;
		uint16_t x     = 0;
		uint16_t y     = 0;
		uint8_t  body  = 0;
	};
	struct CreateBlock {
		void*    source      = nullptr;
		void*    game        = nullptr;
		uint32_t itemLevel   = 0;
		uint32_t classId     = 0;
		uint32_t spawnType   = 0;
		uint32_t x           = 0;
		uint32_t y           = 0;
		void*    room        = nullptr;
		uint32_t force       = 0;
		uint32_t quality     = 0;
		uint32_t recordId    = 0;
		uint32_t itemFlags   = 0;
		uint32_t seed        = 0;
		uint32_t itemSeed    = 0;
		uint32_t quantity    = 0;
		uint32_t prefixes[3] {};
		uint32_t suffixes[3] {};
		uint32_t flags2      = 0;
	};

	Session       session;
	GameObj       gameObj;
	ClientObj     clientObj;
	UnitObj       player;
	InventoryObj  playerInv;
	GridEntry     grids[8] {};
	void*         invCells[40] {};
	UnitObj       item;
	ItemDataObj   itemData;
	LocRecord     itemLoc {0, 4, 1, 2, 0};
	UnitObj       spawned;
	ItemDataObj   spawnedData;
	LocRecord     spawnedLoc {3, 0xff, 10, 20, 0};
	ItemRecordRow itemRecords[1] {};
	ItemTypeRow   itemTypes[1] {};
	DataTablesObj tables;
	int           roomToken = 1;

	int      readWideStatCalls        = 0;
	int      readWideMaxDurCalls      = 0;
	int      setWideStatCalls         = 0;
	int      sendWideItemStatCalls    = 0;
	int      setSocketsCalls          = 0;
	int      syncPlayerCalls          = 0;
	int      removeItemCalls          = 0;
	int      freeItemCalls            = 0;
	int      sendCursorClearedCalls   = 0;
	int      spawnItemCalls           = 0;
	int      applyPropertyCalls       = 0;
	int32_t  durabilityStat           = 12;
	int32_t  quantityStat             = 1;
	int32_t  socketsStat              = 0;
	int32_t  maxDurabilityVal         = 30;
	uint32_t lastAppliedPropertyId    = 0;
	uint32_t lastSocketsSet           = 0;

	FakeWorld() {
		clientObj.game   = &gameObj;
		clientObj.player = &player;

		player.kind    = 0;
		player.id      = 7;
		player.dataSet = 1;

		playerInv.owner     = &player;
		playerInv.grids     = grids;
		playerInv.gridCount = 8;
		grids[2].w          = 10;
		grids[2].h          = 4;
		grids[2].cells      = invCells;

		item.kind            = 4;
		item.id              = 1001;
		item.mode            = 0;
		item.data            = &itemData;
		item.dataSet         = 1;
		item.classId         = 0;
		itemData.ownerInv    = &playerInv;

		itemRecords[0].code       = D2RL::Items::MakeItemCode("swd ");
		itemRecords[0].normCode   = itemRecords[0].code;
		itemRecords[0].invWidth   = 2;
		itemRecords[0].invHeight  = 2;
		itemRecords[0].typeIndex  = 0;
		itemRecords[0].gemSockets = 4;

		tables.itemsRows     = itemRecords;
		tables.itemsCount    = 1;
		tables.itemTypeRows  = itemTypes;
		tables.itemTypeCount = 1;
	}

	static FakeWorld* current;

	static void* FakeFindServer(void*, int32_t kind, uint32_t id) noexcept {
		if (kind == 0 && id == current->player.id) return &current->player;
		if (kind == 4 && id == current->item.id) return &current->item;
		if (kind == 4 && id == current->spawned.id) return &current->spawned;
		return nullptr;
	}
	static void* FakeUnitGame(void*) noexcept { return &current->gameObj; }
	static void* FakeUnitClient(void*) noexcept { return &current->clientObj; }
	static void* FakeUnitInventory(void* u, const char*, int) noexcept {
		return u == &current->player ? &current->playerInv : nullptr;
	}
	static int32_t FakeHasState(void*, int32_t) noexcept { return 0; }
	static void FakeItemLocation(int32_t* out, void* u) noexcept {
		const LocRecord& src = u == &current->spawned ? current->spawnedLoc : current->itemLoc;
		std::memcpy(out, &src, sizeof(src));
	}
	static uint8_t* FakeDataTables(uint32_t) noexcept { return reinterpret_cast<uint8_t*>(&current->tables); }
	static uint8_t* FakeItemRecord(uint8_t, uint32_t classId) noexcept {
		return classId == 0 ? reinterpret_cast<uint8_t*>(&current->itemRecords[0]) : nullptr;
	}
	static int32_t FakeItemIsType(void*, int32_t) noexcept { return 0; }
	static int32_t FakeMaxStack(void*) noexcept { return 0; }
	static int32_t FakeHasFlag(void* u, int32_t flag) noexcept {
		auto* data = static_cast<ItemDataObj*>(static_cast<UnitObj*>(u)->data);
		return data != nullptr && (data->flags & static_cast<uint32_t>(flag)) != 0 ? 1 : 0;
	}
	static int32_t FakeQuality(void* u) noexcept {
		auto* data = static_cast<ItemDataObj*>(static_cast<UnitObj*>(u)->data);
		return data != nullptr ? static_cast<int32_t>(data->quality) : 0;
	}
	static int32_t FakeItemLevel(void* u) noexcept {
		auto* data = static_cast<ItemDataObj*>(static_cast<UnitObj*>(u)->data);
		return data != nullptr ? static_cast<int32_t>(data->itemLevel) : 0;
	}
	static int32_t FakeQualityRecord(void*) noexcept { return 0; }
	static void FakeItemSize(void*, uint8_t* w, uint8_t* h, const char*, int32_t) noexcept {
		*w = 2;
		*h = 2;
	}
	static void* FakeCursorItem(void* inv) noexcept { return static_cast<InventoryObj*>(inv)->cursor; }
	static void FakeSetCursorItem(void* inv, void* u) noexcept {
		auto* inventory = static_cast<InventoryObj*>(inv);
		if (inventory->cursor != nullptr && u == nullptr) {
			auto* data     = static_cast<ItemDataObj*>(static_cast<UnitObj*>(inventory->cursor)->data);
			data->ownerInv = nullptr;
		}
		inventory->cursor = u;
	}
	static int32_t FakeRemoveItem(void* u) noexcept {
		++current->removeItemCalls;
		auto* data     = static_cast<ItemDataObj*>(static_cast<UnitObj*>(u)->data);
		data->ownerInv = nullptr;
		return 1;
	}
	static int32_t FakeSetMode(void* u, int32_t mode) noexcept {
		static_cast<UnitObj*>(u)->mode = mode;
		return 0;
	}
	static int32_t FakeReadWideStat(void*, uint32_t stat, uint32_t) noexcept {
		++current->readWideStatCalls;
		if (stat == gamedata::StatDurability) return current->durabilityStat;
		if (stat == gamedata::StatQuantity) return current->quantityStat;
		if (stat == gamedata::StatSockets) return current->socketsStat;
		return 0;
	}
	static int32_t FakeReadWideMaxDur(void*) noexcept {
		++current->readWideMaxDurCalls;
		return current->maxDurabilityVal;
	}
	static bool FakeSetWideStat(void*, uint32_t stat, int32_t value, uint32_t) noexcept {
		++current->setWideStatCalls;
		if (stat == gamedata::StatDurability) current->durabilityStat = value;
		if (stat == gamedata::StatQuantity) current->quantityStat = value;
		if (stat == gamedata::StatSockets) current->socketsStat = value;
		return true;
	}
	static int32_t FakeSendWideItemStat(void*, void*, int32_t, uint32_t stat, int32_t value, uint32_t) noexcept {
		++current->sendWideItemStatCalls;
		if (stat == gamedata::StatDurability) current->durabilityStat = value;
		if (stat == gamedata::StatQuantity) current->quantityStat = value;
		if (stat == gamedata::StatSockets) current->socketsStat = value;
		return 1;
	}
	static int32_t FakeSetSockets(void* u, uint32_t count) noexcept {
		++current->setSocketsCalls;
		current->lastSocketsSet = count;
		current->socketsStat    = static_cast<int32_t>(count);
		auto* data              = static_cast<ItemDataObj*>(static_cast<UnitObj*>(u)->data);
		if (count > 0) data->flags |= gamedata::ItemFlagSocketed;
		return 1;
	}
	static void FakeFreeItem(void*, void*) noexcept { ++current->freeItemCalls; }
	static void FakeSyncPlayer(void*, void*, uint32_t) noexcept { ++current->syncPlayerCalls; }
	static void FakeSendCursorCleared(void*, void*) noexcept { ++current->sendCursorClearedCalls; }
	static void FakeUnitPositionXy(void*, int32_t* xy) noexcept {
		xy[0] = 10;
		xy[1] = 20;
	}
	static void* FakeUnitRoom(void*) noexcept { return &current->roomToken; }
	static void* FakeSpawnItem(void*, const void* raw, uint32_t) noexcept {
		++current->spawnItemCalls;
		const auto* blk           = static_cast<const CreateBlock*>(raw);
		current->spawned.kind     = 4;
		current->spawned.id       = 2002;
		current->spawned.mode     = 3;
		current->spawned.data     = &current->spawnedData;
		current->spawned.dataSet  = 1;
		current->spawned.classId  = blk->classId;
		current->spawnedData.quality   = blk->quality;
		current->spawnedData.itemLevel = blk->itemLevel;
		current->spawnedData.seed0     = 55;
		current->spawnedData.seed1     = 66;
		current->spawnedData.flags     = blk->itemFlags;
		current->spawnedData.ownerInv  = nullptr;
		current->spawnedLoc            = {3, 0xff, static_cast<uint16_t>(blk->x), static_cast<uint16_t>(blk->y), 0};
		return &current->spawned;
	}
	static void FakeApplyProperty(void*, const int32_t* prop) noexcept {
		++current->applyPropertyCalls;
		current->lastAppliedPropertyId = static_cast<uint32_t>(prop[0]);
	}

	void Describe(FakeHost& host) {
		current = this;
		const auto fn = [](auto ptr) { return reinterpret_cast<uintptr_t>(ptr); };
		host.overrides = {
			{"compat.fn.read_wide_unit_stat", fn(&FakeReadWideStat)},
			{"compat.fn.read_wide_max_durability", fn(&FakeReadWideMaxDur)},
			{"compat.fn.set_wide_unit_stat", fn(&FakeSetWideStat)},
			{"compat.fn.assign_and_send_wide_item_stat_update", fn(&FakeSendWideItemStat)},
			{"game.fn.server_find_unit", fn(&FakeFindServer)},
			{"game.fn.unit_game", fn(&FakeUnitGame)},
			{"game.fn.UnitClient", fn(&FakeUnitClient)},
			{"game.fn.unit_get_inventory", fn(&FakeUnitInventory)},
			{"game.fn.unit_has_state", fn(&FakeHasState)},
			{"game.fn.item_get_location", fn(&FakeItemLocation)},
			{"game.fn.get_data_tables", fn(&FakeDataTables)},
			{"game.fn.get_item_record", fn(&FakeItemRecord)},
			{"game.fn.item_is_type", fn(&FakeItemIsType)},
			{"game.fn.item_get_max_stack", fn(&FakeMaxStack)},
			{"game.fn.item_has_flag", fn(&FakeHasFlag)},
			{"game.fn.item_get_quality", fn(&FakeQuality)},
			{"game.fn.ItemLevel", fn(&FakeItemLevel)},
			{"game.fn.item_get_quality_record", fn(&FakeQualityRecord)},
			{"game.fn.item_get_size", fn(&FakeItemSize)},
			{"game.fn.inventory_get_cursor_item", fn(&FakeCursorItem)},
			{"game.fn.inventory_set_cursor_item", fn(&FakeSetCursorItem)},
			{"game.fn.inventory_remove_item", fn(&FakeRemoveItem)},
			{"game.fn.item_set_mode", fn(&FakeSetMode)},
			{"game.fn.item_set_sockets", fn(&FakeSetSockets)},
			{"game.fn.server_free_item", fn(&FakeFreeItem)},
			{"game.fn.server_sync_player", fn(&FakeSyncPlayer)},
			{"game.fn.server_send_cursor_cleared", fn(&FakeSendCursorCleared)},
			{"game.fn.unit_position_xy", fn(&FakeUnitPositionXy)},
			{"game.fn.unit_room", fn(&FakeUnitRoom)},
			{"game.fn.server_spawn_item", fn(&FakeSpawnItem)},
			{"game.fn.item_apply_property", fn(&FakeApplyProperty)},
			{"game.var.session", reinterpret_cast<uintptr_t>(&session)},
			{"game.field.session.role", offsetof(Session, role)},
			{"game.field.client.game", offsetof(ClientObj, game)},
			{"game.field.client.player_unit", offsetof(ClientObj, player)},
			{"game.field.game.seed", offsetof(GameObj, seedLo)},
			{"game.field.game.unique_bitmap", offsetof(GameObj, uniqueBitmap)},
			{"game.field.seed_pair.lo", 0},
			{"game.field.seed_pair.hi", sizeof(uint32_t)},
			{"game.field.unit.kind", offsetof(UnitObj, kind)},
			{"game.field.unit.id", offsetof(UnitObj, id)},
			{"game.field.unit.mode", offsetof(UnitObj, mode)},
			{"game.field.unit.data", offsetof(UnitObj, data)},
			{"game.field.unit.data_set", offsetof(UnitObj, dataSet)},
			{"game.field.unit.class_id", offsetof(UnitObj, classId)},
			{"game.field.unit.generation_seed", offsetof(UnitObj, generationSeed)},
			{"game.field.unit.flags2", offsetof(UnitObj, flags2)},
			{"game.field.item_data.quality", offsetof(ItemDataObj, quality)},
			{"game.field.item_data.seed", offsetof(ItemDataObj, seed0)},
			{"game.field.item_data.seed_secondary", offsetof(ItemDataObj, seed1)},
			{"game.field.item_data.item_seed", offsetof(ItemDataObj, itemSeed)},
			{"game.field.item_data.flags", offsetof(ItemDataObj, flags)},
			{"game.field.item_data.item_level", offsetof(ItemDataObj, itemLevel)},
			{"game.field.item_data.version", offsetof(ItemDataObj, version)},
			{"game.field.item_data.page_byte", offsetof(ItemDataObj, pageByte)},
			{"game.field.item_data.owner_inventory", offsetof(ItemDataObj, ownerInv)},
			{"game.field.item_data.next_item", offsetof(ItemDataObj, nextItem)},
			{"game.field.Inventory.tag", offsetof(InventoryObj, tag)},
			{"game.field.inventory.first_item", offsetof(InventoryObj, firstItem)},
			{"game.field.inventory.owner", offsetof(InventoryObj, owner)},
			{"game.field.inventory.item_count", offsetof(InventoryObj, itemCount)},
			{"game.field.inventory.first_node", offsetof(InventoryObj, grids)},
			{"game.field.inventory.node_list", offsetof(InventoryObj, gridCount)},
			{"game.field.inventory_grid.width", offsetof(GridEntry, w)},
			{"game.field.inventory_grid.height", offsetof(GridEntry, h)},
			{"game.field.inventory_grid.cells", offsetof(GridEntry, cells)},
			{"game.field.item_location.kind", offsetof(LocRecord, kind)},
			{"game.field.item_location.page", offsetof(LocRecord, page)},
			{"game.field.item_location.x", offsetof(LocRecord, x)},
			{"game.field.item_location.y", offsetof(LocRecord, y)},
			{"game.field.item_location.body_location", offsetof(LocRecord, body)},
			{"game.field.item_record.code", offsetof(ItemRecordRow, code)},
			{"game.field.item_record.norm_code", offsetof(ItemRecordRow, normCode)},
			{"game.field.item_record.uber_code", offsetof(ItemRecordRow, uberCode)},
			{"game.field.item_record.ultra_code", offsetof(ItemRecordRow, ultraCode)},
			{"game.field.item_record.inv_height", offsetof(ItemRecordRow, invHeight)},
			{"game.field.item_record.inv_width", offsetof(ItemRecordRow, invWidth)},
			{"game.field.item_record.type_index", offsetof(ItemRecordRow, typeIndex)},
			{"game.field.item_record.gem_sockets", offsetof(ItemRecordRow, gemSockets)},
			{"game.field.item_type.max_sockets", offsetof(ItemTypeRow, maxSockets)},
			{"game.field.item_type.socket_thresholds", offsetof(ItemTypeRow, thresholds)},
			{"game.field.tables.items.rows", offsetof(DataTablesObj, itemsRows)},
			{"game.field.tables.items.count", offsetof(DataTablesObj, itemsCount)},
			{"game.field.tables.item_types.rows", offsetof(DataTablesObj, itemTypeRows)},
			{"game.field.tables.item_types.count", offsetof(DataTablesObj, itemTypeCount)},
			{"game.field.data_tables.properties_rows", offsetof(DataTablesObj, propertiesRows)},
			{"game.field.data_tables.properties_count", offsetof(DataTablesObj, propertiesCount)},
			{"game.field.data_tables.cubemain_rows", offsetof(DataTablesObj, cubeMainRows)},
			{"game.field.data_tables.cubemain_count", offsetof(DataTablesObj, cubeMainCount)},
			{"game.field.data_tables.setitems_count", offsetof(DataTablesObj, setItemsCount)},
			{"game.field.data_tables.uniqueitems_count", offsetof(DataTablesObj, uniqueItemsCount)},
			{"game.field.tables.magic_affixes.rows", offsetof(DataTablesObj, affixRows)},
			{"game.field.tables.magic_affixes.count", offsetof(DataTablesObj, affixCount)},
			{"game.field.tables.magic_affixes.prefix_begin", offsetof(DataTablesObj, affixPrefix)},
			{"game.field.tables.magic_affixes.suffix_begin", offsetof(DataTablesObj, affixSuffix)},
			{"game.field.tables.magic_affixes.automagic_begin", offsetof(DataTablesObj, affixAutomagic)},
			{"game.field.item_create.source", offsetof(CreateBlock, source)},
			{"game.field.item_create.game", offsetof(CreateBlock, game)},
			{"game.field.item_create.item_level", offsetof(CreateBlock, itemLevel)},
			{"game.field.item_create.class_id", offsetof(CreateBlock, classId)},
			{"game.field.item_create.spawn_type", offsetof(CreateBlock, spawnType)},
			{"game.field.item_create.x", offsetof(CreateBlock, x)},
			{"game.field.item_create.y", offsetof(CreateBlock, y)},
			{"game.field.item_create.room", offsetof(CreateBlock, room)},
			{"game.field.item_create.force", offsetof(CreateBlock, force)},
			{"game.field.item_create.quality", offsetof(CreateBlock, quality)},
			{"game.field.item_create.record_id", offsetof(CreateBlock, recordId)},
			{"game.field.item_create.item_flags", offsetof(CreateBlock, itemFlags)},
			{"game.field.item_create.seed", offsetof(CreateBlock, seed)},
			{"game.field.item_create.item_seed", offsetof(CreateBlock, itemSeed)},
			{"game.field.item_create.quantity", offsetof(CreateBlock, quantity)},
			{"game.field.item_create.prefixes", offsetof(CreateBlock, prefixes)},
			{"game.field.item_create.suffixes", offsetof(CreateBlock, suffixes)},
			{"game.field.item_create.flags2", offsetof(CreateBlock, flags2)},
			{"game.const.session_role_offline", 1},
			{"game.const.session_role_listen_bit", 2},
			{"game.const.seed_multiplier", 1664525},
			{"game.const.item_location_size", sizeof(LocRecord)},
			{"game.const.grid_info_size", 24},
			{"game.const.item_create_block_size", sizeof(CreateBlock)},
			{"game.const.InventoryTag", 0x54414731u},
			{"game.const.inventory_grid_stride", sizeof(GridEntry)},
			{"game.const.inventory_grid_page_bias", 2},
			{"game.const.item_record_stride", sizeof(ItemRecordRow)},
			{"game.const.item_type_row_stride", sizeof(ItemTypeRow)},
			{"game.const.affix_row_stride", 16},
			{"game.const.unit_kind_player", 0},
			{"game.const.unit_kind_item", 4},
			{"game.const.item_mode_stored", 0},
			{"game.const.item_mode_equipped", 1},
			{"game.const.item_mode_belt", 2},
			{"game.const.item_mode_on_ground", 3},
			{"game.const.item_mode_cursor", 4},
			{"game.const.item_page_inventory", 0},
			{"game.const.item_page_equipment", 1},
			{"game.const.item_page_trade", 2},
			{"game.const.item_page_cube", 3},
			{"game.const.item_page_stash", 4},
			{"game.const.item_page_belt", 5},
			{"game.const.item_page_custom", 6},
			{"game.const.state_shared_stash", 186},
			{"game.const.unit_flag_socketed", 1},
			{"game.const.item_flag_identified", 0x10},
			{"game.const.item_flag_ethereal", 0x400000},
			{"game.const.item_type_gold", 4},
			{"game.const.stat_gold", gamedata::StatGold},
			{"game.const.stat_quantity", gamedata::StatQuantity},
			{"game.const.stat_durability", gamedata::StatDurability},
			{"game.const.stat_num_sockets", gamedata::StatSockets},
		};
	}
};

FakeWorld* FakeWorld::current = nullptr;

}

GAMEDATA_TEST(FullResolverEnablesItem15) {
	Rig rig;
	rig.Start();
	CHECK(rig.family != nullptr);
	CHECK(rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Success);
	const auto* service = rig.host.Get<D2RL::ItemService>(*rig.owner);
	CHECK(service != nullptr);
	CHECK_EQ(service->serviceSize, static_cast<uint32_t>(sizeof(gamedata::ItemServiceV050)));
	CHECK_EQ(service->serviceSize, 0x70u);
	CHECK_EQ(service->serviceVersion, D2RL::ItemService::AbiVersion);
	CHECK_EQ(service->capabilities, ItemServiceCapabilityBit(ItemServiceCapability::SharedStashWrite));
	CHECK(D2RL::HasItemServiceCapability(service, ItemServiceCapability::SharedStashWrite));
	CHECK(!D2RL::HasItemServiceCapability(service, ItemServiceCapability::AffixAugment));
	CHECK(D2RL::HasItemServiceField(service, D2RL::ItemServiceAffixAugmentFieldEnd));
	CHECK(service->augmentItemAffix != nullptr);

	D2RL::Items::AffixAugmentRequest request {};
	request.structSize = D2RL::Items::AffixAugmentRequestSize;
	D2RL::Items::AffixAugmentResult result {};
	result.structSize = D2RL::Items::AffixAugmentResultSize;
	CHECK(service->augmentItemAffix(&rig.owner->context, &request, &result) == D2RL::Items::Result::Unsupported);

	const auto* table = reinterpret_cast<const gamedata::ItemServiceV050*>(service);
	CHECK(table->getItemDetails != nullptr && table->getItemTooltip != nullptr && table->getItemPreviewTooltip != nullptr);
	CHECK(table->getItemDetails(&rig.owner->context, 1, nullptr, nullptr, 0) == D2RL::Items::Result::Unsupported);
	CHECK(table->getItemTooltip(&rig.owner->context, 1, nullptr, 0, nullptr) == D2RL::Items::Result::Unsupported);
	CHECK(table->getItemPreviewTooltip(&rig.owner->context, nullptr, nullptr, 0, nullptr) == D2RL::Items::Result::Unsupported);
}

GAMEDATA_TEST(AnyMissingSymbolLeavesItem15Unavailable) {
	const std::vector<std::string> names = RequestedNames();
	CHECK(!names.empty());
	int itemOnlyCount = 0;
	int ruleOnlyCount = 0;
	{
		Rig baseline;
		baseline.Start();
		CHECK(baseline.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Success);
	}
	for (const std::string& name : names) {
		Rig rig;
		rig.game.omit = name;
		rig.Start();
		const bool itemOff      = rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Unavailable;
		const bool inventoryOff = rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Unavailable;
		const bool ruleOff      = rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Unavailable;
		CHECK(itemOff || inventoryOff || ruleOff);
		if (ruleOff && !itemOff && !inventoryOff) {
			++ruleOnlyCount;
		}
		CHECK(rig.host.log.Contains(name));
		if (itemOff && rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Success) {
			++itemOnlyCount;
		}
	}
	CHECK(itemOnlyCount > 0);
	CHECK(ruleOnlyCount > 0);
}

GAMEDATA_TEST(NoRuntimeEnablesNothing) {
	Rig rig;
	rig.data.runtime = nullptr;
	rig.Start();
	CHECK(rig.family == nullptr);
	CHECK(rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(DispatchesItemCallsToFakeGame) {
	FakeWorld world;
	Rig       rig;
	world.Describe(rig.game);
	rig.Start();
	const auto* service = rig.host.Get<D2RL::ItemService>(*rig.owner);
	CHECK(service != nullptr);

	rig.host.runtime.gameThread    = true;
	rig.host.runtime.scheduledGame = &world.gameObj;

	const D2RL::PlayerHandle playerHandle = rig.host.Services().Handles().AcquirePlayer(rig.owner->key, world.player.id);
	const D2RL::ItemHandle   itemHandle =
		rig.host.Services().Handles().AcquireItem(rig.owner->key, world.item.id, world.itemData.seed0, world.itemData.seed1, world.player.id);
	CHECK(playerHandle != 0);
	CHECK(itemHandle != 0);

	D2RL::Items::ItemInfo info {};
	info.structSize = D2RL::Items::ItemInfoSize;
	CHECK(service->getItemInfo(&rig.owner->context, itemHandle, &info) == D2RL::Items::Result::Success);
	CHECK(info.container == ItemContainer::PersonalStash);
	CHECK_EQ(info.code, D2RL::Items::MakeItemCode("swd "));
	CHECK_EQ(info.durability, 12);
	CHECK_EQ(info.maximumDurability, 30);
	CHECK(world.readWideStatCalls > 0);
	CHECK(world.readWideMaxDurCalls > 0);

	// EditItem: durability routes through compat wide-stat exports and sockets uses SocketRuleAdapter -> ComputeMaxSockets.
	D2RL::Items::ItemEdit durEdit {};
	durEdit.structSize = D2RL::Items::ItemEditSize;
	durEdit.fields     = D2RL::Items::EditFieldBit(D2RL::Items::EditField::Durability);
	durEdit.durability = 20;
	CHECK(service->editItem(&rig.owner->context, playerHandle, itemHandle, &durEdit) == D2RL::Items::Result::Success);
	CHECK(world.sendWideItemStatCalls > 0 || world.setWideStatCalls > 0);
	CHECK_EQ(world.durabilityStat, 20);

	D2RL::Items::ItemEdit sockEdit {};
	sockEdit.structSize  = D2RL::Items::ItemEditSize;
	sockEdit.fields      = D2RL::Items::EditFieldBit(D2RL::Items::EditField::Sockets);
	sockEdit.socketCount = 3;
	CHECK(service->editItem(&rig.owner->context, playerHandle, itemHandle, &sockEdit) == D2RL::Items::Result::Success);
	CHECK_EQ(world.setSocketsCalls, 1);
	CHECK_EQ(world.lastSocketsSet, 3u);

	// Exceeding ComputeMaxSockets (4 for this 2x2 item) fails with Unsupported.
	sockEdit.socketCount = 5;
	CHECK(service->editItem(&rig.owner->context, playerHandle, itemHandle, &sockEdit) == D2RL::Items::Result::Unsupported);

	// CreateItem on ground dispatches SpawnItem + ApplyProperty.
	D2RL::Items::PropertySpec prop {2, 0, 5, 10};
	D2RL::Items::ItemCreateSpec spec {};
	spec.structSize             = D2RL::Items::ItemCreateSpecSize;
	spec.code                   = D2RL::Items::MakeItemCode("swd ");
	spec.quality                = D2RL::Items::Quality::Normal;
	spec.itemLevel              = 50;
	spec.qualityRecordId        = D2RL::Items::RandomQualityRecord;
	spec.quantity               = D2RL::Items::DefaultValue;
	spec.durability             = D2RL::Items::DefaultValue;
	spec.properties             = &prop;
	spec.propertyCount          = 1;
	spec.destination.structSize = D2RL::Items::ItemDestinationSize;
	spec.destination.container  = ItemContainer::Ground;
	D2RL::ItemHandle created    = 0;
	CHECK(service->createItem(&rig.owner->context, playerHandle, &spec, &created) == D2RL::Items::Result::Success);
	CHECK(created != 0);
	CHECK_EQ(world.spawnItemCalls, 1);
	CHECK_EQ(world.applyPropertyCalls, 1);
	CHECK_EQ(world.lastAppliedPropertyId, 2u);

	// DestroyItem on cursor item dispatches SendCursorCleared + FreeItem.
	world.item.mode        = 4;
	world.itemLoc.kind     = 4;
	world.playerInv.cursor = &world.item;
	CHECK(service->destroyItem(&rig.owner->context, playerHandle, itemHandle, D2RL::Items::SocketedItemPolicy::RejectIfNotEmpty) ==
	      D2RL::Items::Result::Success);
	CHECK_EQ(world.sendCursorClearedCalls, 1);
	CHECK_EQ(world.freeItemCalls, 1);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
