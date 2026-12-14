#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../src/families/data_family.h"
#include "../src/families/units_inventory_game.h"

#include <openloader/core/core.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/gamedata/inventory.h>
#include <openloader/runtime/lifecycle_service.h>
#include <openloader/runtime/runtime_services.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include <D2RLPlugin/shared_events.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "test_support.h"

using namespace openloader::core;
using namespace openloader::gamedata;
using D2RL::Inventory::ItemPlacementReason;
using D2RL::Inventory::ItemPolicyDecision;
using D2RL::Inventory::ItemPolicyRequest;
using D2RL::Inventory::LocalPlayerPageMoveKind;
using D2RL::Inventory::PageRegistrationHandle;
using D2RL::Inventory::PlayerPageConfiguration;
using D2RL::Inventory::PlayerPageConfigurationSize;
using D2RL::Inventory::PlayerPageItemPolicy;
using D2RL::Inventory::PlayerPageItemPolicySize;
using D2RL::Inventory::PlayerPageRegistration;
using D2RL::Inventory::PlayerPageRegistrationSize;
using D2RL::Inventory::Result;

namespace {

constexpr uint32_t kInventoryTag         = 0x1020304u;
constexpr uint32_t kGridPageBias         = 2u;
constexpr uint32_t kItemTypesDataSet     = 3u;
constexpr uint32_t kKindPlayer           = 0u;
constexpr uint32_t kKindItem             = 4u;
constexpr uint32_t kModeStored           = 0u;
constexpr uint32_t kModeEquipped         = 1u;
constexpr uint32_t kModeBelt             = 2u;
constexpr uint32_t kModeGround           = 3u;
constexpr uint32_t kModeCursor           = 4u;
constexpr uint8_t  kPageInventory        = 0u;
constexpr uint8_t  kPageEquipment        = 1u;
constexpr uint8_t  kPageTrade            = 2u;
constexpr uint8_t  kPageCube             = 3u;
constexpr uint8_t  kPageStash            = 4u;
constexpr uint8_t  kPageBelt             = 5u;
constexpr uint8_t  kPageCustom           = 6u;
constexpr int32_t  kSessionRoleOffline   = 1;
constexpr int32_t  kSessionRoleListenBit = 2;
constexpr uint32_t kStateSharedStash     = 0xbau;
constexpr uint32_t kStateRelocBlocked    = 0xd1u;
constexpr uint32_t kFlagDead             = 0x10u;
constexpr uint32_t kFlagSocketed         = 0x800u;
constexpr uint32_t kFlagPendingRemoval   = 0x20u;
constexpr int32_t  kStockGridIndex       = 2;
constexpr size_t   kCustomGridIndex      = static_cast<size_t>(kPageCustom) + kGridPageBias;
constexpr size_t   kStockGridSlot        = static_cast<size_t>(kPageInventory) + kGridPageBias;

constexpr uint32_t PackXY(uint32_t x, uint32_t y) noexcept {
	return (x & 0xffffu) | (y << 16);
}

struct GuardPage {
	void* ptr = nullptr;

	GuardPage() {
		ptr = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
		CHECK(ptr != nullptr);
	}

	~GuardPage() {
		if (ptr != nullptr) {
			VirtualFree(ptr, 0, MEM_RELEASE);
		}
	}

	GuardPage(const GuardPage&)            = delete;
	GuardPage& operator=(const GuardPage&) = delete;
};

struct FakeSession {
	int32_t role = kSessionRoleOffline;
};

struct FakeClientSession {
	uint64_t activeGame   = 1;
	int32_t  playerIds[8] = {100, -1, -1, -1, -1, -1, -1, -1};
};

struct FakeClient {
	void* game       = nullptr;
	void* playerUnit = nullptr;
};

struct FakeInventoryGrid {
	uint8_t width  = 0;
	uint8_t height = 0;
	void**  cells  = nullptr;
};

struct FakeGridInfo {
	uint8_t columns = 0;
	uint8_t rows    = 0;
};

struct FakeItemLocation {
	uint8_t  page         = 0xff;
	uint16_t x            = 0;
	uint16_t y            = 0;
	uint8_t  bodyLocation = 0;
};

struct FakeStashTab {
	uint32_t unitId   = 0;
	uint8_t  hidden   = 0;
	uint8_t  disabled = 0;
	void*    next     = nullptr;
};

struct FakeItemTypeRow {
	char code[4] = {'c', 'h', 'a', 'r'};
};

struct FakeItemTypeTables {
	const FakeItemTypeRow* rows  = nullptr;
	uint64_t               count = 0;
};

struct FakeItemRecord {
	uint32_t code = 0x72616863u;
};

struct FakeItemData {
	void*    ownerInventory = nullptr;
	void*    nextItem       = nullptr;
	uint32_t seed0          = 0xaaa1u;
	uint32_t seed1          = 0xbbb2u;
	uint32_t itemSeed       = 0x1111u;
	uint8_t  pageByte       = 0xff;
};

struct FakeInventory {
	uint32_t           tag        = kInventoryTag;
	void*              firstItem  = nullptr;
	void*              owner      = nullptr;
	uint32_t           itemCount  = 0;
	FakeInventoryGrid* grids      = nullptr;
	uint64_t           gridCount  = 0;
	void*              cursorItem = nullptr;
};

struct FakeUnit {
	uint32_t kind           = kKindPlayer;
	uint32_t id             = 0;
	uint32_t mode           = kModeStored;
	void*    data           = nullptr;
	uint8_t  dataSet        = 1;
	uint32_t classId        = 1;
	uint32_t generationSeed = 0x2222u;
	uint32_t flags2         = 0;

	void*    inventory     = nullptr;
	void*    game          = nullptr;
	void*    client        = nullptr;
	uint8_t  itemWidth     = 1;
	uint8_t  itemHeight    = 1;
	uint8_t  inventoryPage = 0xff;
	uint16_t locX          = 0;
	uint16_t locY          = 0;
	uint8_t  bodyLocation  = 0;
	bool     hasSharedStashState = false;
};

struct MarkChangedCall {
	void*    unit    = nullptr;
	uint32_t changed = 0;
};

struct SyncPlayerCall {
	void*    game   = nullptr;
	void*    player = nullptr;
	uint32_t flags  = 0;
};

struct ItemActionCall {
	void*    game           = nullptr;
	void*    unit           = nullptr;
	void*    item           = nullptr;
	uint32_t action         = 0;
	uint32_t a5             = 0;
	uint32_t a6             = 0;
	uint8_t  page           = 0;
	uint8_t  extra          = 0;
	uint32_t xy             = 0;
	uint8_t  pageByteAtCall = 0xff;
};

struct CursorClearedCall {
	void* client = nullptr;
	void* player = nullptr;
};

struct FakeWorld {
	FakeSession        session {};
	FakeClientSession  clientSession {};
	FakeClient         client {};
	FakeUnit           clientPlayer {};
	FakeInventory      clientInv {};
	FakeUnit           serverPlayer {};
	FakeInventory      serverInv {};
	FakeInventoryGrid  gridEntries[10] {};
	std::vector<void*> stockCells;
	std::vector<void*> customCells;
	FakeItemTypeRow    itemTypeRow {};
	FakeItemTypeTables itemTypeTables {};
	FakeItemRecord     itemRecord {};
	std::unordered_map<uint64_t, void*>    clientUnits;
	std::unordered_map<uint64_t, void*>    serverUnits;
	std::unordered_map<const void*, void*> firstStashTabs;

	int                gameToken                = 1;
	void*              serverGame               = nullptr;
	uint32_t           localPlayerIndex         = 0;
	uint8_t            stockWidth               = 4;
	uint8_t            stockHeight              = 3;
	uint8_t            customWidth              = 6;
	uint8_t            customHeight             = 4;
	int                failNextPlaceInGridCalls = 0;
	uint32_t           placeInGridCalls         = 0;
	uint32_t           removeItemCalls          = 0;
	bool               faultCurrentServerGame   = false;
	const void*        faultAddress             = nullptr;

	std::vector<MarkChangedCall>   markChangedCalls;
	std::vector<SyncPlayerCall>    syncPlayerCalls;
	std::vector<ItemActionCall>    itemActionCalls;
	std::vector<CursorClearedCall> cursorClearedCalls;

	FakeWorld() {
		serverGame                 = &gameToken;
		itemTypeTables.rows        = &itemTypeRow;
		itemTypeTables.count       = 1;
		clientPlayer.kind          = kKindPlayer;
		clientPlayer.id            = 100;
		clientPlayer.dataSet       = 1;
		clientPlayer.inventory     = &clientInv;
		clientInv.tag              = kInventoryTag;
		clientInv.owner            = &clientPlayer;
		serverPlayer.kind          = kKindPlayer;
		serverPlayer.id            = 100;
		serverPlayer.dataSet       = 1;
		serverPlayer.inventory     = &serverInv;
		serverPlayer.game          = serverGame;
		serverPlayer.client        = &client;
		client.game                = serverGame;
		client.playerUnit          = &serverPlayer;
		serverInv.tag              = kInventoryTag;
		serverInv.owner            = &serverPlayer;
		serverInv.grids            = gridEntries;
		serverInv.gridCount        = 10;
		InitStockGrid(stockWidth, stockHeight);
		InitCustomGrid(customWidth, customHeight);
	}

	void InitStockGrid(uint8_t w, uint8_t h) {
		stockWidth  = w;
		stockHeight = h;
		stockCells.assign(static_cast<size_t>(w) * h, nullptr);
		gridEntries[kStockGridSlot].width  = w;
		gridEntries[kStockGridSlot].height = h;
		gridEntries[kStockGridSlot].cells  = stockCells.data();
	}

	void InitCustomGrid(uint8_t w, uint8_t h) {
		customWidth  = w;
		customHeight = h;
		customCells.assign(static_cast<size_t>(w) * h, nullptr);
		gridEntries[kCustomGridIndex].width  = w;
		gridEntries[kCustomGridIndex].height = h;
		gridEntries[kCustomGridIndex].cells  = customCells.data();
	}

	void ClearCustomGridUnallocated() {
		customCells.clear();
		gridEntries[kCustomGridIndex].width  = 0;
		gridEntries[kCustomGridIndex].height = 0;
		gridEntries[kCustomGridIndex].cells  = nullptr;
	}

	void ClearCalls() {
		placeInGridCalls = 0;
		removeItemCalls  = 0;
		markChangedCalls.clear();
		syncPlayerCalls.clear();
		itemActionCalls.clear();
		cursorClearedCalls.clear();
	}

	void RegisterClientUnit(uint32_t kind, uint32_t id, void* unit) {
		const uint64_t key = (static_cast<uint64_t>(kind) << 32) | id;
		clientUnits[key]   = unit;
	}

	void UnregisterClientUnit(uint32_t kind, uint32_t id) {
		const uint64_t key = (static_cast<uint64_t>(kind) << 32) | id;
		clientUnits.erase(key);
	}

	void RegisterServerUnit(uint32_t kind, uint32_t id, void* unit) {
		const uint64_t key = (static_cast<uint64_t>(kind) << 32) | id;
		serverUnits[key]   = unit;
	}

	void UnregisterServerUnit(uint32_t kind, uint32_t id) {
		const uint64_t key = (static_cast<uint64_t>(kind) << 32) | id;
		serverUnits.erase(key);
	}

	void MakeItem(FakeUnit& item, FakeItemData& data, uint32_t id, uint8_t w, uint8_t h, uint32_t mode, uint8_t page,
	              uint8_t pageByte) {
		data                = {};
		data.ownerInventory = &serverInv;
		data.pageByte       = pageByte;
		item                = {};
		item.kind           = kKindItem;
		item.id             = id;
		item.mode           = mode;
		item.data           = &data;
		item.dataSet        = 1;
		item.itemWidth      = w;
		item.itemHeight     = h;
		item.inventoryPage  = page;
	}

	void PlaceOnCursor(FakeUnit& item, FakeItemData& data, uint32_t id, uint8_t w, uint8_t h, uint8_t pageByte = 0xfe) {
		MakeItem(item, data, id, w, h, kModeCursor, 0xff, pageByte);
		serverInv.cursorItem = &item;
	}

	void PlaceInGridDirect(FakeUnit& item, FakeItemData& data, uint32_t id, uint8_t w, uint8_t h, uint8_t page,
	                       uint32_t x, uint32_t y, uint8_t bodyLoc = 0) {
		MakeItem(item, data, id, w, h, kModeStored, page, page);
		item.locX         = static_cast<uint16_t>(x);
		item.locY         = static_cast<uint16_t>(y);
		item.bodyLocation = bodyLoc;
		const size_t idx  = static_cast<size_t>(page) + kGridPageBias;
		auto&        grid = gridEntries[idx];
		CHECK(grid.cells != nullptr);
		for (uint32_t yy = y; yy < y + h; ++yy) {
			for (uint32_t xx = x; xx < x + w; ++xx) {
				grid.cells[static_cast<size_t>(yy) * grid.width + xx] = &item;
			}
		}
	}

	[[nodiscard]] void* CellAt(uint8_t page, uint32_t x, uint32_t y) const {
		const size_t idx  = static_cast<size_t>(page) + kGridPageBias;
		const auto&  grid = gridEntries[idx];
		CHECK(grid.cells != nullptr);
		CHECK(x < grid.width && y < grid.height);
		return grid.cells[static_cast<size_t>(y) * grid.width + x];
	}

	[[nodiscard]] uint32_t CountGridCellsFor(uint8_t page, const void* item) const {
		const size_t idx  = static_cast<size_t>(page) + kGridPageBias;
		const auto&  grid = gridEntries[idx];
		if (grid.cells == nullptr) {
			return 0;
		}
		uint32_t count = 0;
		const size_t total = static_cast<size_t>(grid.width) * grid.height;
		for (size_t i = 0; i < total; ++i) {
			if (grid.cells[i] == item) {
				++count;
			}
		}
		return count;
	}
};

FakeWorld* gWorld = nullptr;

void* FakeUnitInventory(void* unit, const char*, int) {
	return static_cast<FakeUnit*>(unit)->inventory;
}

void* FakeCursorItem(void* inventory) {
	return static_cast<FakeInventory*>(inventory)->cursorItem;
}

void* FakeEquippedItem(void*, int32_t) {
	return nullptr;
}

void FnFakeItemLocation(int32_t* raw, void* item) {
	const auto*      u = static_cast<const FakeUnit*>(item);
	FakeItemLocation loc {};
	loc.page         = u->inventoryPage;
	loc.x            = u->locX;
	loc.y            = u->locY;
	loc.bodyLocation = u->bodyLocation;
	std::memcpy(raw, &loc, sizeof(loc));
}

uint8_t* FakeDataTables(uint32_t set) {
	return set == kItemTypesDataSet && gWorld != nullptr ? reinterpret_cast<uint8_t*>(&gWorld->itemTypeTables) : nullptr;
}

uint8_t* FnFakeItemRecord(uint8_t, uint32_t) {
	return gWorld != nullptr ? reinterpret_cast<uint8_t*>(&gWorld->itemRecord) : nullptr;
}

int32_t FakeHasState(void* unit, int32_t state) {
	if (unit != nullptr && state == static_cast<int32_t>(kStateSharedStash)) {
		return static_cast<const FakeUnit*>(unit)->hasSharedStashState ? 1 : 0;
	}
	return 0;
}

int32_t FakeItemIsType(void*, int32_t row) {
	return row == 0 ? 1 : 0;
}

uint8_t FakeSharedStashQty(void*) {
	return 0;
}

int32_t FakeWideUnitStat(void*, uint32_t, uint32_t) {
	return 0;
}

int32_t FakeItemIntZero(void*) {
	return 0;
}

int32_t FakeItemIndexZero(void*, int32_t) {
	return 0;
}

uint32_t FakeStashTabCount() {
	return 0;
}

void* FakeFirstStashTab(void* inventory) {
	if (gWorld == nullptr) {
		return nullptr;
	}
	const auto it = gWorld->firstStashTabs.find(inventory);
	return it != gWorld->firstStashTabs.end() ? it->second : nullptr;
}

void* FakeFindClientUnit(uint32_t id, int32_t type) {
	if (gWorld == nullptr) {
		return nullptr;
	}
	const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(type)) << 32) | id;
	const auto     it  = gWorld->clientUnits.find(key);
	return it != gWorld->clientUnits.end() ? it->second : nullptr;
}

const char* gFakeMissingText = "<missing>";

const char* FakeStringById(uint32_t) {
	return gFakeMissingText;
}

const char* FakeStringByKey(const void*) {
	return gFakeMissingText;
}

uint32_t FakeLocalPlayerIndex() {
	return gWorld != nullptr ? gWorld->localPlayerIndex : 0u;
}

void* FakePlayerByIndex(uint32_t index) {
	return gWorld != nullptr && index == gWorld->localPlayerIndex ? &gWorld->clientPlayer : nullptr;
}

void FakeItemSize(void* item, uint8_t* width, uint8_t* height, const char*, int32_t) {
	const auto* u = static_cast<const FakeUnit*>(item);
	*width        = u->itemWidth;
	*height       = u->itemHeight;
}

int32_t FakeSetUnitMode(void* unit, int32_t mode) {
	static_cast<FakeUnit*>(unit)->mode = static_cast<uint32_t>(mode);
	return 1;
}

void FakeSetBodyLocation(void* item, uint8_t value) {
	static_cast<FakeUnit*>(item)->bodyLocation = value;
}

void FakeSetInventoryPage(void* item, uint8_t value) {
	static_cast<FakeUnit*>(item)->inventoryPage = value;
}

void FakeSetPageByte(void* item, uint8_t value) {
	auto* u = static_cast<FakeUnit*>(item);
	if (u->data != nullptr) {
		static_cast<FakeItemData*>(u->data)->pageByte = value;
	}
}

int32_t FakePlaceInGrid(void* inventory, void* item, uint32_t x, uint32_t y, int32_t, uint32_t, uint8_t page) {
	if (gWorld == nullptr) {
		return 0;
	}
	++gWorld->placeInGridCalls;
	if (gWorld->failNextPlaceInGridCalls > 0) {
		--gWorld->failNextPlaceInGridCalls;
		return 0;
	}
	auto*        inv  = static_cast<FakeInventory*>(inventory);
	auto*        u    = static_cast<FakeUnit*>(item);
	const size_t idx  = static_cast<size_t>(page) + kGridPageBias;
	if (idx >= inv->gridCount || inv->grids == nullptr) {
		return 0;
	}
	auto& grid = inv->grids[idx];
	if (grid.cells == nullptr) {
		if (page == kPageCustom) {
			gWorld->InitCustomGrid(gWorld->customWidth, gWorld->customHeight);
		} else if (page == kPageInventory) {
			gWorld->InitStockGrid(gWorld->stockWidth, gWorld->stockHeight);
		} else {
			return 0;
		}
	}
	if (x + u->itemWidth > grid.width || y + u->itemHeight > grid.height) {
		return 0;
	}
	for (uint32_t yy = y; yy < y + u->itemHeight; ++yy) {
		for (uint32_t xx = x; xx < x + u->itemWidth; ++xx) {
			if (grid.cells[static_cast<size_t>(yy) * grid.width + xx] != nullptr) {
				return 0;
			}
		}
	}
	for (uint32_t yy = y; yy < y + u->itemHeight; ++yy) {
		for (uint32_t xx = x; xx < x + u->itemWidth; ++xx) {
			grid.cells[static_cast<size_t>(yy) * grid.width + xx] = u;
		}
	}
	u->locX          = static_cast<uint16_t>(x);
	u->locY          = static_cast<uint16_t>(y);
	u->inventoryPage = page;
	if (u->data != nullptr) {
		auto* data           = static_cast<FakeItemData*>(u->data);
		data->ownerInventory = inv;
		data->pageByte       = page;
	}
	return 1;
}

void* FakeCurrentServerGame() {
	if (gWorld == nullptr) {
		return nullptr;
	}
	if (gWorld->faultCurrentServerGame) {
		const volatile uint8_t probe = *static_cast<const volatile uint8_t*>(gWorld->faultAddress);
		(void)probe;
	}
	return gWorld->serverGame;
}

void* FakeFindServerUnit(void* game, int32_t type, uint32_t id) {
	if (gWorld == nullptr || game != gWorld->serverGame) {
		return nullptr;
	}
	const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(type)) << 32) | id;
	if (const auto it = gWorld->serverUnits.find(key); it != gWorld->serverUnits.end()) {
		return it->second;
	}
	if (type == static_cast<int32_t>(kKindPlayer) && gWorld->serverPlayer.id == id) {
		return &gWorld->serverPlayer;
	}
	return nullptr;
}

void* FakeUnitGame(void* unit) {
	return static_cast<FakeUnit*>(unit)->game;
}

void* FakeUnitClient(void* unit) {
	return static_cast<FakeUnit*>(unit)->client;
}

void FakeSetCursorItem(void* inventory, void* item) {
	static_cast<FakeInventory*>(inventory)->cursorItem = item;
}

int32_t FakeRemoveItem(void* item) {
	if (gWorld == nullptr) {
		return 0;
	}
	++gWorld->removeItemCalls;
	auto clearGrid = [&](size_t idx) {
		auto& grid = gWorld->gridEntries[idx];
		if (grid.cells == nullptr) {
			return;
		}
		const size_t total = static_cast<size_t>(grid.width) * grid.height;
		for (size_t i = 0; i < total; ++i) {
			if (grid.cells[i] == item) {
				grid.cells[i] = nullptr;
			}
		}
	};
	clearGrid(kStockGridSlot);
	clearGrid(kCustomGridIndex);
	return 1;
}

int32_t FakeGridIndex(void*, uint32_t page, uint8_t) {
	return page == kPageInventory ? kStockGridIndex : -1;
}

void FakeGridSize(uint8_t, int32_t grid, uint32_t, uint8_t* record) {
	if (gWorld != nullptr && grid == kStockGridIndex) {
		FakeGridInfo info {gWorld->stockWidth, gWorld->stockHeight};
		std::memcpy(record, &info, sizeof(info));
	}
}

void FakeMarkChanged(void* unit, uint32_t changed) {
	if (gWorld != nullptr) {
		gWorld->markChangedCalls.push_back({unit, changed});
	}
}

void FakeSyncPlayer(void* game, void* player, uint32_t flags) {
	if (gWorld != nullptr) {
		gWorld->syncPlayerCalls.push_back({game, player, flags});
	}
}

void FakeSendItemAction(void* game, void* unit, void* item, uint32_t action, uint32_t a5, uint32_t a6, uint8_t page,
                        uint8_t extra, uint32_t xy) {
	if (gWorld != nullptr) {
		uint8_t pageByte = 0xff;
		if (item != nullptr) {
			const auto* u = static_cast<const FakeUnit*>(item);
			if (u->data != nullptr) {
				pageByte = static_cast<const FakeItemData*>(u->data)->pageByte;
			}
		}
		gWorld->itemActionCalls.push_back({game, unit, item, action, a5, a6, page, extra, xy, pageByte});
	}
}

void FakeSendCursorCleared(void* client, void* player) {
	if (gWorld != nullptr) {
		gWorld->cursorClearedCalls.push_back({client, player});
	}
}

class FakeHostServices final : public openloader::internal::HostServices {
public:
	void SetFn(const char* name, uintptr_t addr) { fns_[name] = static_cast<uint64_t>(addr); }
	void SetVar(const char* name, const void* addr) { vars_[name] = reinterpret_cast<uintptr_t>(addr); }
	void SetField(const char* name, size_t offset) { fields_[name] = static_cast<uint64_t>(offset); }
	void SetConst(const char* name, uint64_t value) { consts_[name] = value; }
	void EraseFn(const char* name) { fns_.erase(name); }

	[[nodiscard]] const openloader::internal::AttachSnapshot& attach() const noexcept override { return attach_; }
	[[nodiscard]] bool hasLogSink() const noexcept override { return false; }
	[[nodiscard]] bool hasPostToGameThread() const noexcept override { return false; }
	[[nodiscard]] bool hasVfsRead() const noexcept override { return false; }
	[[nodiscard]] bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		if (name == nullptr || outValue == nullptr) {
			return OL_SYM_NOT_FOUND;
		}
		const std::unordered_map<std::string, uint64_t>* table = nullptr;
		switch (kind) {
		case OL_SYM_FN:
			table = &fns_;
			break;
		case OL_SYM_VAR:
			table = &vars_;
			break;
		case OL_SYM_FIELD:
			table = &fields_;
			break;
		case OL_SYM_CONST:
			table = &consts_;
			break;
		default:
			return OL_SYM_NOT_FOUND;
		}
		const auto it = table->find(name);
		if (it == table->end()) {
			return OL_SYM_NOT_FOUND;
		}
		*outValue = it->second;
		return OL_SYM_OK;
	}

	void PopulateAll(FakeWorld& world) {
		SetFn("game.fn.unit_get_inventory", reinterpret_cast<uintptr_t>(&FakeUnitInventory));
		SetFn("game.fn.inventory_get_cursor_item", reinterpret_cast<uintptr_t>(&FakeCursorItem));
		SetFn("game.fn.inventory_get_equipped_item", reinterpret_cast<uintptr_t>(&FakeEquippedItem));
		SetFn("game.fn.item_get_location", reinterpret_cast<uintptr_t>(&FnFakeItemLocation));
		SetFn("game.fn.get_data_tables", reinterpret_cast<uintptr_t>(&FakeDataTables));
		SetFn("game.fn.get_item_record", reinterpret_cast<uintptr_t>(&FnFakeItemRecord));
		SetFn("game.fn.unit_has_state", reinterpret_cast<uintptr_t>(&FakeHasState));
		SetFn("game.fn.item_is_type", reinterpret_cast<uintptr_t>(&FakeItemIsType));
		SetFn("game.fn.shared_stash_item_quantity", reinterpret_cast<uintptr_t>(&FakeSharedStashQty));
		SetFn("compat.fn.read_wide_unit_stat", reinterpret_cast<uintptr_t>(&FakeWideUnitStat));
		SetFn("game.fn.item_get_max_stack", reinterpret_cast<uintptr_t>(&FakeItemIntZero));
		SetFn("game.fn.item_has_flag", reinterpret_cast<uintptr_t>(&FakeItemIndexZero));
		SetFn("game.fn.item_get_quality", reinterpret_cast<uintptr_t>(&FakeItemIntZero));
		SetFn("game.fn.ItemLevel", reinterpret_cast<uintptr_t>(&FakeItemIntZero));
		SetFn("compat.fn.read_wide_max_durability", reinterpret_cast<uintptr_t>(&FakeItemIntZero));
		SetFn("game.fn.item_get_quality_record", reinterpret_cast<uintptr_t>(&FakeItemIntZero));
		SetFn("game.fn.item_get_prefix", reinterpret_cast<uintptr_t>(&FakeItemIndexZero));
		SetFn("game.fn.item_get_suffix", reinterpret_cast<uintptr_t>(&FakeItemIndexZero));
		SetFn("game.fn.shared_stash_tab_count", reinterpret_cast<uintptr_t>(&FakeStashTabCount));
		SetFn("game.fn.shared_stash_first_tab", reinterpret_cast<uintptr_t>(&FakeFirstStashTab));
		SetFn("game.fn.client_local_player_index", reinterpret_cast<uintptr_t>(&FakeLocalPlayerIndex));
		SetFn("game.fn.client_player_by_index", reinterpret_cast<uintptr_t>(&FakePlayerByIndex));
		SetFn("game.fn.item_get_size", reinterpret_cast<uintptr_t>(&FakeItemSize));
		SetFn("game.fn.item_set_mode", reinterpret_cast<uintptr_t>(&FakeSetUnitMode));
		SetFn("game.fn.item_set_body_location", reinterpret_cast<uintptr_t>(&FakeSetBodyLocation));
		SetFn("game.fn.item_set_inventory_page", reinterpret_cast<uintptr_t>(&FakeSetInventoryPage));
		SetFn("game.fn.item_set_page_byte", reinterpret_cast<uintptr_t>(&FakeSetPageByte));
		SetFn("game.fn.inventory_place_in_grid", reinterpret_cast<uintptr_t>(&FakePlaceInGrid));
		SetFn("host.fn.current_server_game", reinterpret_cast<uintptr_t>(&FakeCurrentServerGame));
		SetFn("game.fn.server_find_unit", reinterpret_cast<uintptr_t>(&FakeFindServerUnit));
		SetFn("game.fn.client_find_unit", reinterpret_cast<uintptr_t>(&FakeFindClientUnit));
		SetFn("game.fn.unit_game", reinterpret_cast<uintptr_t>(&FakeUnitGame));
		SetFn("game.fn.UnitClient", reinterpret_cast<uintptr_t>(&FakeUnitClient));
		SetFn("game.fn.inventory_set_cursor_item", reinterpret_cast<uintptr_t>(&FakeSetCursorItem));
		SetFn("game.fn.inventory_remove_item", reinterpret_cast<uintptr_t>(&FakeRemoveItem));
		SetFn("game.fn.original_ResolveCustomPlayerPageInventoryRecordId", reinterpret_cast<uintptr_t>(&FakeGridIndex));
		SetFn("game.fn.original_ResolveInventoryGridInfo", reinterpret_cast<uintptr_t>(&FakeGridSize));
		SetFn("game.fn.unit_mark_inventory_changed", reinterpret_cast<uintptr_t>(&FakeMarkChanged));
		SetFn("game.fn.server_sync_player", reinterpret_cast<uintptr_t>(&FakeSyncPlayer));
		SetFn("game.fn.server_send_item_action", reinterpret_cast<uintptr_t>(&FakeSendItemAction));
		SetFn("game.fn.server_send_cursor_cleared", reinterpret_cast<uintptr_t>(&FakeSendCursorCleared));

		SetVar("game.var.client_session", &world.clientSession);
		SetVar("game.var.session", &world.session);

		SetField("game.field.session.role", offsetof(FakeSession, role));
		SetField("game.field.client.game", offsetof(FakeClient, game));
		SetField("game.field.client.player_unit", offsetof(FakeClient, playerUnit));
		SetField("game.field.unit.kind", offsetof(FakeUnit, kind));
		SetField("game.field.unit.id", offsetof(FakeUnit, id));
		SetField("game.field.unit.mode", offsetof(FakeUnit, mode));
		SetField("game.field.unit.data", offsetof(FakeUnit, data));
		SetField("game.field.unit.data_set", offsetof(FakeUnit, dataSet));
		SetField("game.field.unit.class_id", offsetof(FakeUnit, classId));
		SetField("game.field.unit.generation_seed", offsetof(FakeUnit, generationSeed));
		SetField("game.field.unit.flags2", offsetof(FakeUnit, flags2));
		SetField("game.field.item_data.owner_inventory", offsetof(FakeItemData, ownerInventory));
		SetField("game.field.item_data.next_item", offsetof(FakeItemData, nextItem));
		SetField("game.field.item_data.seed", offsetof(FakeItemData, seed0));
		SetField("game.field.item_data.seed_secondary", offsetof(FakeItemData, seed1));
		SetField("game.field.item_data.item_seed", offsetof(FakeItemData, itemSeed));
		SetField("game.field.item_data.page_byte", offsetof(FakeItemData, pageByte));
		SetField("game.field.Inventory.tag", offsetof(FakeInventory, tag));
		SetField("game.field.inventory.first_item", offsetof(FakeInventory, firstItem));
		SetField("game.field.inventory.owner", offsetof(FakeInventory, owner));
		SetField("game.field.inventory.item_count", offsetof(FakeInventory, itemCount));
		SetField("game.field.inventory.first_node", offsetof(FakeInventory, grids));
		SetField("game.field.inventory.node_list", offsetof(FakeInventory, gridCount));
		SetField("game.field.inventory_grid.width", offsetof(FakeInventoryGrid, width));
		SetField("game.field.inventory_grid.height", offsetof(FakeInventoryGrid, height));
		SetField("game.field.inventory_grid.cells", offsetof(FakeInventoryGrid, cells));
		SetField("game.field.grid_info.columns", offsetof(FakeGridInfo, columns));
		SetField("game.field.grid_info.rows", offsetof(FakeGridInfo, rows));
		SetField("game.field.item_location.page", offsetof(FakeItemLocation, page));
		SetField("game.field.item_location.x", offsetof(FakeItemLocation, x));
		SetField("game.field.item_location.y", offsetof(FakeItemLocation, y));
		SetField("game.field.item_location.body_location", offsetof(FakeItemLocation, bodyLocation));
		SetField("game.field.stash_tab.unit_id", offsetof(FakeStashTab, unitId));
		SetField("game.field.stash_tab.hidden", offsetof(FakeStashTab, hidden));
		SetField("game.field.stash_tab.disabled", offsetof(FakeStashTab, disabled));
		SetField("game.field.stash_tab.next", offsetof(FakeStashTab, next));
		SetField("game.field.client_session_active_game", offsetof(FakeClientSession, activeGame));
		SetField("game.field.client_session.player_ids", offsetof(FakeClientSession, playerIds));
		SetField("game.field.tables.item_types.rows", offsetof(FakeItemTypeTables, rows));
		SetField("game.field.tables.item_types.count", offsetof(FakeItemTypeTables, count));
		SetField("game.field.itemtype_record_code", offsetof(FakeItemTypeRow, code));
		SetField("game.field.item_record.code", offsetof(FakeItemRecord, code));

		SetConst("game.const.session_role_offline", static_cast<uint64_t>(kSessionRoleOffline));
		SetConst("game.const.session_role_listen_bit", static_cast<uint64_t>(kSessionRoleListenBit));
		SetConst("game.const.grid_info_size", sizeof(FakeGridInfo));
		SetConst("game.const.item_type_row_stride", sizeof(FakeItemTypeRow));
		SetConst("game.const.item_location_size", sizeof(FakeItemLocation));
		SetConst("game.const.InventoryTag", kInventoryTag);
		SetConst("game.const.inventory_grid_stride", sizeof(FakeInventoryGrid));
		SetConst("game.const.inventory_grid_page_bias", kGridPageBias);
		SetConst("game.const.item_types_data_set", kItemTypesDataSet);
		SetConst("game.const.unit_kind_player", kKindPlayer);
		SetConst("game.const.unit_kind_item", kKindItem);
		SetConst("game.const.item_mode_stored", kModeStored);
		SetConst("game.const.item_mode_equipped", kModeEquipped);
		SetConst("game.const.item_mode_belt", kModeBelt);
		SetConst("game.const.item_mode_on_ground", kModeGround);
		SetConst("game.const.item_mode_cursor", kModeCursor);
		SetConst("game.const.item_page_inventory", kPageInventory);
		SetConst("game.const.item_page_equipment", kPageEquipment);
		SetConst("game.const.item_page_trade", kPageTrade);
		SetConst("game.const.item_page_cube", kPageCube);
		SetConst("game.const.inventory_page_stash", kPageStash);
		SetConst("game.const.item_page_belt", kPageBelt);
		SetConst("game.const.item_page_custom", kPageCustom);
		SetConst("game.const.state_shared_stash", kStateSharedStash);
		SetConst("game.const.state_relocation_blocked", kStateRelocBlocked);
		SetConst("game.const.unit_flag_dead", kFlagDead);
		SetConst("game.const.unit_flag_socketed", kFlagSocketed);
		SetConst("game.const.unit_flag_pending_removal", kFlagPendingRemoval);
		SetConst("game.const.item_flag_identified", 0x10u);
		SetConst("game.const.item_flag_ethereal", 0x400000u);
		SetConst("game.const.item_type_gold", 0x27u);
		SetConst("game.const.stat_gold", 14u);
		SetConst("game.const.stat_quantity", 70u);
		SetConst("game.const.stat_durability", 72u);
		SetConst("game.const.stat_num_sockets", 194u);
	}

	void PopulateLocalizationSymbols() {
		SetFn("compat.fn.get_namespaced_string_by_id", reinterpret_cast<uintptr_t>(&FakeStringById));
		SetFn("compat.fn.resolve_namespaced_string_key", reinterpret_cast<uintptr_t>(&FakeStringByKey));
		SetField("game.field.str_view.data", 0);
		SetField("game.field.str_view.length", sizeof(const char*));
		SetVar("game.var.missing_text", &gFakeMissingText);
	}

private:
	openloader::internal::AttachSnapshot      attach_ {};
	std::unordered_map<std::string, uint64_t> fns_;
	std::unordered_map<std::string, uint64_t> vars_;
	std::unordered_map<std::string, uint64_t> fields_;
	std::unordered_map<std::string, uint64_t> consts_;
};

class FakeThreadQueues final : public openloader::internal::ThreadQueues {
public:
	std::atomic<bool> onGameThread {true};
	std::atomic<bool> onUiThread {false};

	[[nodiscard]] bool isGameThread() const noexcept override { return onGameThread.load(std::memory_order_acquire); }
	[[nodiscard]] bool isUiThread() const noexcept override { return onUiThread.load(std::memory_order_acquire); }

	openloader::internal::QueueStatus postToGame(const openloader::internal::Task& task) noexcept override {
		{
			std::lock_guard lock(mutex_);
			gameQueue_.push_back(task);
		}
		cv_.notify_one();
		return openloader::internal::QueueStatus::Accepted;
	}

	openloader::internal::QueueStatus postToUi(const openloader::internal::Task&) noexcept override {
		return openloader::internal::QueueStatus::Accepted;
	}

	openloader::internal::ThreadRoleLatch::Result enterCallback(openloader::internal::ThreadRole) noexcept override {
		return openloader::internal::ThreadRoleLatch::Result::Matched;
	}

	size_t drain(openloader::internal::ThreadRole) noexcept override { return DrainAll(openloader::internal::TaskDisposition::Run); }
	void cancelOwner(openloader::internal::OwnerToken) noexcept override {}
	void shutdown() noexcept override {}

	bool WaitAndDrainOne(openloader::internal::TaskDisposition disposition) {
		openloader::internal::Task task {};
		{
			std::unique_lock lock(mutex_);
			if (!cv_.wait_for(lock, std::chrono::seconds(2), [&] { return !gameQueue_.empty(); })) {
				return false;
			}
			task = gameQueue_.front();
			gameQueue_.pop_front();
		}
		task.fn(task.context, disposition);
		return true;
	}

	size_t DrainAll(openloader::internal::TaskDisposition disposition) {
		std::deque<openloader::internal::Task> batch;
		{
			std::lock_guard lock(mutex_);
			batch.swap(gameQueue_);
		}
		for (const auto& task : batch) {
			task.fn(task.context, disposition);
		}
		return batch.size();
	}

	[[nodiscard]] size_t PendingCount() const {
		std::lock_guard lock(mutex_);
		return gameQueue_.size();
	}

private:
	mutable std::mutex                     mutex_;
	std::condition_variable                cv_;
	std::deque<openloader::internal::Task> gameQueue_;
};

struct TestFixture {
	FakeWorld                      world;
	FakeHostServices               host;
	GameSymbols                    symbols;
	FakeThreadQueues               threads;
	Core                           core;
	GameDataServices*              services = nullptr;
	D2RL::PluginContext            pluginCtx {};
	OwnerKey                       ownerKey {};
	bool                           ownerFinalized = false;
	PageRegistrationHandle         pageHandle     = 0;
	std::unique_ptr<InventoryGame> invGame;

	explicit TestFixture(uint32_t pageW = 6, uint32_t pageH = 4) : symbols(host), core(CoreOptions {}) {
		gWorld = &world;
		world.InitCustomGrid(static_cast<uint8_t>(pageW), static_cast<uint8_t>(pageH));
		host.PopulateAll(world);
		services = GameDataServices::For(core);
		CHECK(services != nullptr);

		pluginCtx.contextSize = sizeof(D2RL::PluginContext);
		pluginCtx.abiVersion  = 4;
		pluginCtx.loadScope   = D2RL::LoadScope::Global;
		pluginCtx.api         = &Core::Api();
		pluginCtx.pluginId    = "test.inventory.game";
		const auto key        = core.Owners().Register(&pluginCtx);
		CHECK(key.has_value());
		ownerKey = *key;

		PlayerPageRegistration reg {};
		reg.structSize = PlayerPageRegistrationSize;
		reg.flags      = 0;
		reg.logicalId  = "test.page";
		CHECK_EQ(services->Inventory().RegisterPlayerPage(&pluginCtx, &reg, &pageHandle), Result::Success);

		PlayerPageConfiguration cfg {};
		cfg.structSize = PlayerPageConfigurationSize;
		cfg.flags      = 0;
		cfg.width      = pageW;
		cfg.height     = pageH;
		CHECK_EQ(services->Inventory().ConfigurePlayerPage(&pluginCtx, pageHandle, &cfg), Result::Success);
		CHECK(core.Owners().Publish(ownerKey));

		std::string missing;
		invGame = CreateInventoryGame(symbols, services->Inventory(), threads, missing);
		CHECK(invGame != nullptr);
		CHECK(missing.empty());

		GameData data {};
		data.inventory = invGame.get();
		services->Bind(data);
	}

	~TestFixture() {
		services->Unbind();
		DrainAndFinalizeOwner();
		invGame.reset();
		gWorld = nullptr;
	}

	void DrainAndFinalizeOwner() {
		if (!ownerFinalized) {
			core.Owners().Drain(ownerKey);
			core.Owners().Finalize(ownerKey);
			ownerFinalized = true;
		}
	}

	void SetItemPolicy(D2RL::Inventory::ItemPolicyCallback callback, void* userData = nullptr) {
		PlayerPageItemPolicy policy {};
		policy.structSize = PlayerPageItemPolicySize;
		policy.flags      = 0;
		policy.page       = pageHandle;
		policy.callback   = callback;
		policy.userData   = userData;
		CHECK_EQ(services->Inventory().ConfigurePlayerPageItemPolicy(&pluginCtx, &policy), Result::Success);
	}
};

ItemPolicyDecision __cdecl PolicyReject(const D2RL::PluginContext*, const ItemPolicyRequest*, void*) noexcept {
	return ItemPolicyDecision::Reject;
}

ItemPolicyDecision __cdecl PolicyRemoveOnly(const D2RL::PluginContext*, const ItemPolicyRequest*, void*) noexcept {
	return ItemPolicyDecision::RemoveOnly;
}

ItemPolicyDecision __cdecl PolicyFault(const D2RL::PluginContext*, const ItemPolicyRequest*, void* userData) noexcept {
	const volatile uint8_t probe = *static_cast<const volatile uint8_t*>(userData);
	(void)probe;
	return ItemPolicyDecision::Allow;
}

struct PolicyMutateStockClearCtx {
	FakeWorld* world = nullptr;
	uint32_t   x     = 0;
	uint32_t   y     = 0;
};

ItemPolicyDecision __cdecl PolicyMutateClearStockCell(const D2RL::PluginContext*, const ItemPolicyRequest*, void* userData) noexcept {
	auto* ctx = static_cast<PolicyMutateStockClearCtx*>(userData);
	auto& g   = ctx->world->gridEntries[kStockGridSlot];
	g.cells[static_cast<size_t>(ctx->y) * g.width + ctx->x] = nullptr;
	return ItemPolicyDecision::Allow;
}

struct PolicyMutateCursorCtx {
	FakeWorld* world      = nullptr;
	FakeUnit*  cursorItem = nullptr;
};

ItemPolicyDecision __cdecl PolicyMutatePopulateCursor(const D2RL::PluginContext*, const ItemPolicyRequest*, void* userData) noexcept {
	auto* ctx                     = static_cast<PolicyMutateCursorCtx*>(userData);
	ctx->world->serverInv.cursorItem = ctx->cursorItem;
	return ItemPolicyDecision::Allow;
}

ItemPolicyDecision __cdecl PolicyMutateCursorMode(const D2RL::PluginContext*, const ItemPolicyRequest*, void* userData) noexcept {
	auto* item = static_cast<FakeUnit*>(userData);
	item->mode = kModeStored;
	return ItemPolicyDecision::Allow;
}

void TestCursorToPage1x1And2x3() {
	TestFixture fx;
	FakeUnit    item1 {};
	FakeItemData data1 {};
	fx.world.PlaceOnCursor(item1, data1, 10, 1, 1);

	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 1, 2), Result::Success);
	CHECK(fx.world.serverInv.cursorItem == nullptr);
	CHECK_EQ(item1.mode, kModeStored);
	CHECK_EQ(item1.bodyLocation, uint8_t {0});
	CHECK_EQ(item1.inventoryPage, kPageCustom);
	CHECK_EQ(data1.pageByte, kPageCustom);
	CHECK_EQ(item1.locX, uint16_t {1});
	CHECK_EQ(item1.locY, uint16_t {2});
	CHECK(fx.world.CellAt(kPageCustom, 1, 2) == &item1);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item1), 1u);
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK(fx.world.markChangedCalls[0].unit == &fx.world.serverPlayer && fx.world.markChangedCalls[0].changed == 1u);
	CHECK_EQ(fx.world.cursorClearedCalls.size(), size_t {1});
	CHECK(fx.world.cursorClearedCalls[0].client == &fx.world.client && fx.world.cursorClearedCalls[0].player == &fx.world.serverPlayer);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {1});
	CHECK(fx.world.itemActionCalls[0].item == &item1 && fx.world.itemActionCalls[0].action == 1u &&
	      fx.world.itemActionCalls[0].page == kPageCustom && fx.world.itemActionCalls[0].xy == PackXY(1, 2));
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
	CHECK(fx.world.syncPlayerCalls[0].game == fx.world.serverGame && fx.world.syncPlayerCalls[0].player == &fx.world.serverPlayer);

	fx.world.ClearCalls();
	FakeUnit     item2 {};
	FakeItemData data2 {};
	fx.world.PlaceOnCursor(item2, data2, 11, 2, 3);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 3, 1), Result::Success);
	CHECK(fx.world.serverInv.cursorItem == nullptr);
	CHECK_EQ(item2.mode, kModeStored);
	CHECK_EQ(item2.inventoryPage, kPageCustom);
	CHECK_EQ(data2.pageByte, kPageCustom);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item2), 6u);
	for (uint32_t yy = 1; yy <= 3; ++yy) {
		for (uint32_t xx = 3; xx <= 4; ++xx) {
			CHECK(fx.world.CellAt(kPageCustom, xx, yy) == &item2);
		}
	}
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.cursorClearedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {1});
	CHECK_EQ(fx.world.itemActionCalls[0].xy, PackXY(3, 1));
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
}

void TestCursorToPageSingleOccupantSwap() {
	TestFixture  fx;
	FakeUnit     occ {};
	FakeItemData occData {};
	fx.world.PlaceInGridDirect(occ, occData, 20, 2, 2, kPageCustom, 1, 1);

	FakeUnit     incoming {};
	FakeItemData inData {};
	fx.world.PlaceOnCursor(incoming, inData, 21, 2, 3);

	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 2, 1), Result::Success);
	CHECK(fx.world.serverInv.cursorItem == &occ);
	CHECK_EQ(occ.mode, kModeCursor);
	CHECK_EQ(occ.bodyLocation, uint8_t {0});
	CHECK_EQ(occ.inventoryPage, uint8_t {0xff});
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &occ), 0u);

	CHECK_EQ(incoming.mode, kModeStored);
	CHECK_EQ(incoming.inventoryPage, kPageCustom);
	CHECK_EQ(inData.pageByte, kPageCustom);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &incoming), 6u);
	CHECK(fx.world.CellAt(kPageCustom, 1, 1) == nullptr);
	CHECK(fx.world.CellAt(kPageCustom, 2, 1) == &incoming);
	CHECK(fx.world.CellAt(kPageCustom, 3, 3) == &incoming);

	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.cursorClearedCalls.size(), size_t {0});
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {3});
	CHECK(fx.world.itemActionCalls[0].item == &occ && fx.world.itemActionCalls[0].action == 0x20u &&
	      fx.world.itemActionCalls[0].page == kPageCustom && fx.world.itemActionCalls[0].xy == PackXY(1, 1) &&
	      fx.world.itemActionCalls[0].pageByteAtCall == kPageCustom);
	CHECK(fx.world.itemActionCalls[1].item == &incoming && fx.world.itemActionCalls[1].action == 1u &&
	      fx.world.itemActionCalls[1].page == kPageCustom && fx.world.itemActionCalls[1].xy == PackXY(2, 1));
	CHECK(fx.world.itemActionCalls[2].item == &occ && fx.world.itemActionCalls[2].action == 0u &&
	      fx.world.itemActionCalls[2].a5 == 0x100000u && fx.world.itemActionCalls[2].page == 0xffu);
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
}

void TestPageToCursorTopLeftAndInterior() {
	TestFixture  fx;
	FakeUnit     itemA {};
	FakeItemData dataA {};
	FakeUnit     itemB {};
	FakeItemData dataB {};
	fx.world.PlaceInGridDirect(itemA, dataA, 30, 2, 3, kPageCustom, 0, 0);
	fx.world.PlaceInGridDirect(itemB, dataB, 31, 2, 3, kPageCustom, 3, 1);

	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 0, 0), Result::Success);
	CHECK(fx.world.serverInv.cursorItem == &itemA);
	CHECK_EQ(itemA.mode, kModeCursor);
	CHECK_EQ(itemA.inventoryPage, uint8_t {0xff});
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &itemA), 0u);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {2});
	CHECK(fx.world.itemActionCalls[0].action == 0x20u && fx.world.itemActionCalls[0].xy == PackXY(0, 0));
	CHECK(fx.world.itemActionCalls[1].action == 0u && fx.world.itemActionCalls[1].a5 == 0x100000u);
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});

	fx.world.serverInv.cursorItem = nullptr;
	fx.world.ClearCalls();

	// Pick up itemB by clicking its bottom-right interior cell (4, 3); top-left must resolve to (3, 1).
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 4, 3), Result::Success);
	CHECK(fx.world.serverInv.cursorItem == &itemB);
	CHECK_EQ(itemB.mode, kModeCursor);
	CHECK_EQ(itemB.inventoryPage, uint8_t {0xff});
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &itemB), 0u);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {2});
	CHECK(fx.world.itemActionCalls[0].item == &itemB && fx.world.itemActionCalls[0].action == 0x20u &&
	      fx.world.itemActionCalls[0].xy == PackXY(3, 1));
	CHECK(fx.world.itemActionCalls[1].item == &itemB && fx.world.itemActionCalls[1].action == 0u &&
	      fx.world.itemActionCalls[1].a5 == 0x100000u);
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
}

void TestMovePageToStockRowMajorFirstFit() {
	TestFixture  fx;
	FakeUnit     blocker1 {};
	FakeItemData bData1 {};
	FakeUnit     blocker2 {};
	FakeItemData bData2 {};
	fx.world.PlaceInGridDirect(blocker1, bData1, 40, 1, 1, kPageInventory, 0, 0);
	fx.world.PlaceInGridDirect(blocker2, bData2, 41, 1, 1, kPageInventory, 1, 0);

	FakeUnit     item {};
	FakeItemData itemData {};
	fx.world.PlaceInGridDirect(item, itemData, 42, 2, 2, kPageCustom, 1, 1);

	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 2, 2), Result::Success);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item), 0u);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &item), 4u);
	CHECK(fx.world.CellAt(kPageInventory, 2, 0) == &item);
	CHECK(fx.world.CellAt(kPageInventory, 3, 1) == &item);
	CHECK_EQ(item.inventoryPage, kPageInventory);
	CHECK_EQ(itemData.pageByte, kPageInventory);
	CHECK_EQ(item.locX, uint16_t {2});
	CHECK_EQ(item.locY, uint16_t {0});
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {2});
	CHECK(fx.world.itemActionCalls[0].action == 0x20u && fx.world.itemActionCalls[0].page == kPageCustom &&
	      fx.world.itemActionCalls[0].xy == PackXY(1, 1) && fx.world.itemActionCalls[0].pageByteAtCall == kPageCustom);
	CHECK(fx.world.itemActionCalls[1].action == 1u && fx.world.itemActionCalls[1].page == kPageInventory &&
	      fx.world.itemActionCalls[1].xy == PackXY(2, 0));
}

void TestMoveStockToPageRowMajorAndUnallocatedGrid() {
	TestFixture  fx;
	fx.world.ClearCustomGridUnallocated();

	FakeUnit     item1 {};
	FakeItemData data1 {};
	fx.world.PlaceInGridDirect(item1, data1, 50, 2, 2, kPageInventory, 1, 1);

	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 2, 2), Result::Success);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &item1), 0u);
	CHECK(fx.world.gridEntries[kCustomGridIndex].cells != nullptr);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item1), 4u);
	CHECK(fx.world.CellAt(kPageCustom, 0, 0) == &item1);
	CHECK(fx.world.CellAt(kPageCustom, 1, 1) == &item1);
	CHECK_EQ(item1.inventoryPage, kPageCustom);
	CHECK_EQ(data1.pageByte, kPageCustom);
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {2});
	CHECK(fx.world.itemActionCalls[0].action == 0x20u && fx.world.itemActionCalls[0].page == kPageInventory &&
	      fx.world.itemActionCalls[0].xy == PackXY(1, 1) && fx.world.itemActionCalls[0].pageByteAtCall == kPageInventory);
	CHECK(fx.world.itemActionCalls[1].action == 1u && fx.world.itemActionCalls[1].page == kPageCustom &&
	      fx.world.itemActionCalls[1].xy == PackXY(0, 0));

	fx.world.ClearCalls();
	FakeUnit     blocker {};
	FakeItemData bData {};
	fx.world.PlaceInGridDirect(blocker, bData, 51, 2, 1, kPageCustom, 2, 0);

	FakeUnit     item2 {};
	FakeItemData data2 {};
	fx.world.PlaceInGridDirect(item2, data2, 52, 2, 2, kPageInventory, 0, 0);

	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::Success);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &item2), 0u);
	CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item2), 4u);
	CHECK(fx.world.CellAt(kPageCustom, 4, 0) == &item2);
	CHECK(fx.world.CellAt(kPageCustom, 5, 1) == &item2);
	CHECK_EQ(fx.world.markChangedCalls.size(), size_t {1});
	CHECK_EQ(fx.world.syncPlayerCalls.size(), size_t {1});
}

void TestBoundsAndCollision() {
	TestFixture  fx;
	FakeUnit     cursorItem {};
	FakeItemData cursorData {};
	fx.world.PlaceOnCursor(cursorItem, cursorData, 60, 2, 3);

	// Out-of-bounds coordinates.
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 6, 0), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 4), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 6, 0), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, -1, 0), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 0, -1), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 6, 0), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, -1, 0), Result::InvalidArgument);

	// Edge-overflowing multi-cell item (2x3 on 6x4 page).
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 5, 0), Result::Conflict);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 2), Result::Conflict);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

	// 2-item overlap on CursorToPage.
	FakeUnit     occ1 {};
	FakeItemData occData1 {};
	FakeUnit     occ2 {};
	FakeItemData occData2 {};
	fx.world.PlaceInGridDirect(occ1, occData1, 61, 1, 1, kPageCustom, 1, 1);
	fx.world.PlaceInGridDirect(occ2, occData2, 62, 1, 1, kPageCustom, 2, 1);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 1, 1), Result::Conflict);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	CHECK(fx.world.CellAt(kPageCustom, 1, 1) == &occ1);
	CHECK(fx.world.CellAt(kPageCustom, 2, 1) == &occ2);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

	// Occupied cursor on PageToCursor, MovePageToStock, MoveStockToPage.
	FakeUnit     stockItem {};
	FakeItemData stockData {};
	fx.world.PlaceInGridDirect(stockItem, stockData, 63, 1, 1, kPageInventory, 0, 0);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 1, 1), Result::Conflict);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 1, 1), Result::Conflict);
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::Conflict);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	CHECK(fx.world.CellAt(kPageCustom, 1, 1) == &occ1);
	CHECK(fx.world.CellAt(kPageInventory, 0, 0) == &stockItem);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

	// Clear cursor: test stock out-of-bounds and empty cells.
	fx.world.serverInv.cursorItem = nullptr;
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 4, 0), Result::InvalidArgument);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 0, 0), Result::NotFound);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 0, 0), Result::NotFound);
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 1, 1), Result::NotFound);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
}

void TestFullInventoryAndFullPageRefusal() {
	{
		TestFixture  fx;
		FakeUnit     blockers[24] {};
		FakeItemData bData[24] {};
		uint32_t     idx = 0;

		// Fragment 4x3 stock page so no 2x2 rect fits: place 1x1 blockers at (1,1) and (3,1).
		fx.world.PlaceInGridDirect(blockers[idx], bData[idx], 70 + idx, 1, 1, kPageInventory, 1, 1);
		++idx;
		fx.world.PlaceInGridDirect(blockers[idx], bData[idx], 70 + idx, 1, 1, kPageInventory, 3, 1);
		++idx;

		FakeUnit     bigItem {};
		FakeItemData bigData {};
		fx.world.PlaceInGridDirect(bigItem, bigData, 100, 2, 2, kPageCustom, 0, 0);
		CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 0, 0), Result::Conflict);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &bigItem), 4u);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &bigItem), 0u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

		// Fill remaining stock cells completely and test 1x1 refusal.
		for (uint32_t y = 0; y < 3; ++y) {
			for (uint32_t x = 0; x < 4; ++x) {
				if (fx.world.CellAt(kPageInventory, x, y) == nullptr) {
					fx.world.PlaceInGridDirect(blockers[idx], bData[idx], 70 + idx, 1, 1, kPageInventory, x, y);
					++idx;
				}
			}
		}
		FakeUnit     smallItem {};
		FakeItemData smallData {};
		fx.world.PlaceInGridDirect(smallItem, smallData, 101, 1, 1, kPageCustom, 5, 3);
		CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 5, 3), Result::Conflict);
		CHECK(fx.world.CellAt(kPageCustom, 5, 3) == &smallItem);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// Test fragmented and full custom page 6 on MoveStockToPage.
	{
		TestFixture  fx2;
		FakeUnit     cBlockers[24] {};
		FakeItemData cData[24] {};
		uint32_t     cIdx = 0;
		for (uint32_t y = 1; y < 4; y += 2) {
			for (uint32_t x = 1; x < 6; x += 2) {
				fx2.world.PlaceInGridDirect(cBlockers[cIdx], cData[cIdx], 120 + cIdx, 1, 1, kPageCustom, x, y);
				++cIdx;
			}
		}
		FakeUnit     stockBig {};
		FakeItemData stockBigData {};
		fx2.world.PlaceInGridDirect(stockBig, stockBigData, 150, 2, 2, kPageInventory, 0, 0);
		CHECK_EQ(fx2.invGame->ExecuteMoveStockToPage(fx2.pageHandle, 0, 0), Result::Conflict);
		CHECK_EQ(fx2.world.CountGridCellsFor(kPageInventory, &stockBig), 4u);
		CHECK_EQ(fx2.world.CountGridCellsFor(kPageCustom, &stockBig), 0u);
		CHECK_EQ(fx2.world.itemActionCalls.size(), size_t {0});

		for (uint32_t y = 0; y < 4; ++y) {
			for (uint32_t x = 0; x < 6; ++x) {
				if (fx2.world.CellAt(kPageCustom, x, y) == nullptr) {
					fx2.world.PlaceInGridDirect(cBlockers[cIdx], cData[cIdx], 120 + cIdx, 1, 1, kPageCustom, x, y);
					++cIdx;
				}
			}
		}
		FakeUnit     stockSmall {};
		FakeItemData stockSmallData {};
		fx2.world.PlaceInGridDirect(stockSmall, stockSmallData, 151, 1, 1, kPageInventory, 3, 2);
		CHECK_EQ(fx2.invGame->ExecuteMoveStockToPage(fx2.pageHandle, 3, 2), Result::Conflict);
		CHECK(fx2.world.CellAt(kPageInventory, 3, 2) == &stockSmall);
		CHECK_EQ(fx2.world.itemActionCalls.size(), size_t {0});
	}
}

void TestPolicyRefusal() {
	GuardPage    guard;
	TestFixture  fx;
	FakeUnit     cursorItem {};
	FakeItemData cursorData {};
	FakeUnit     stockItem {};
	FakeItemData stockData {};
	fx.world.PlaceInGridDirect(stockItem, stockData, 201, 1, 1, kPageInventory, 0, 0);

	// Reject.
	fx.SetItemPolicy(&PolicyReject);
	fx.world.PlaceOnCursor(cursorItem, cursorData, 200, 1, 1);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::PolicyRejected);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	CHECK(fx.world.CellAt(kPageCustom, 0, 0) == nullptr);
	fx.world.serverInv.cursorItem = nullptr;
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::PolicyRejected);
	CHECK(fx.world.CellAt(kPageInventory, 0, 0) == &stockItem);
	CHECK(fx.world.CellAt(kPageCustom, 0, 0) == nullptr);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

	// RemoveOnly blocks insertion on CursorToPage and MoveStockToPage.
	fx.SetItemPolicy(&PolicyRemoveOnly);
	fx.world.PlaceOnCursor(cursorItem, cursorData, 200, 1, 1);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::PolicyRejected);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	fx.world.serverInv.cursorItem = nullptr;
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::PolicyRejected);
	CHECK(fx.world.CellAt(kPageInventory, 0, 0) == &stockItem);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});

	// CallbackFault (SEH inside callback).
	fx.SetItemPolicy(&PolicyFault, guard.ptr);
	fx.world.PlaceOnCursor(cursorItem, cursorData, 200, 1, 1);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::CallbackFault);
	CHECK(fx.world.serverInv.cursorItem == &cursorItem);
	fx.world.serverInv.cursorItem = nullptr;
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::CallbackFault);
	CHECK(fx.world.CellAt(kPageInventory, 0, 0) == &stockItem);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
}

void TestUiToGameThreadPostAndDrain() {
	TestFixture  fx;
	FakeUnit     item {};
	FakeItemData data {};
	fx.world.PlaceOnCursor(item, data, 300, 1, 1);
	fx.threads.onGameThread.store(false, std::memory_order_release);
	fx.threads.onUiThread.store(true, std::memory_order_release);

	std::thread gameDrainer([&] { CHECK(fx.threads.WaitAndDrainOne(openloader::internal::TaskDisposition::Run)); });
	const Result rc = fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 2, 1);
	gameDrainer.join();

	CHECK_EQ(rc, Result::Success);
	CHECK(fx.world.serverInv.cursorItem == nullptr);
	CHECK(fx.world.CellAt(kPageCustom, 2, 1) == &item);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {1});
}

void TestCancelledPostedMove() {
	TestFixture  fx;
	FakeUnit     item {};
	FakeItemData data {};
	fx.world.PlaceOnCursor(item, data, 301, 1, 1);
	fx.threads.onGameThread.store(false, std::memory_order_release);
	fx.threads.onUiThread.store(true, std::memory_order_release);

	std::thread gameDrainer([&] { CHECK(fx.threads.WaitAndDrainOne(openloader::internal::TaskDisposition::Cancelled)); });
	const Result rc = fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 2, 1);
	gameDrainer.join();

	CHECK_EQ(rc, Result::Unavailable);
	CHECK(fx.world.serverInv.cursorItem == &item);
	CHECK(fx.world.CellAt(kPageCustom, 2, 1) == nullptr);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
}

void TestTimeoutAndLateDrainZeroMutation() {
	TestFixture  fx;
	FakeUnit     item {};
	FakeItemData data {};
	fx.world.PlaceOnCursor(item, data, 302, 1, 1);
	fx.threads.onGameThread.store(false, std::memory_order_release);
	fx.threads.onUiThread.store(true, std::memory_order_release);

	const Result rc = fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 2, 1);
	CHECK_EQ(rc, Result::Busy);
	CHECK_EQ(fx.threads.PendingCount(), size_t {1});

	// Late drain after timeout must observe abandoned == true and perform zero mutation.
	CHECK_EQ(fx.threads.DrainAll(openloader::internal::TaskDisposition::Run), size_t {1});
	CHECK(fx.world.serverInv.cursorItem == &item);
	CHECK(fx.world.CellAt(kPageCustom, 2, 1) == nullptr);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
}

void TestTimeoutOwnerDrainDestroyAndLateDrain() {
	for (const auto disposition : {openloader::internal::TaskDisposition::Run, openloader::internal::TaskDisposition::Cancelled}) {
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceOnCursor(item, data, 305, 1, 1);
		fx.threads.onGameThread.store(false, std::memory_order_release);
		fx.threads.onUiThread.store(true, std::memory_order_release);

		const Result rc = fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 2, 1);
		CHECK_EQ(rc, Result::Busy);
		CHECK_EQ(fx.threads.PendingCount(), size_t {1});

		// Owner drain/finalize must not deadlock on a timed-out task's PageUse, and destroying SymbolInventory must be safe.
		fx.DrainAndFinalizeOwner();
		fx.services->Unbind();
		fx.invGame.reset();

		CHECK_EQ(fx.threads.DrainAll(disposition), size_t {1});
		CHECK(fx.world.serverInv.cursorItem == &item);
		CHECK(fx.world.CellAt(kPageCustom, 2, 1) == nullptr);
		CHECK_EQ(fx.world.removeItemCalls, 0u);
		CHECK_EQ(fx.world.placeInGridCalls, 0u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}
}

void TestPostPolicyCallbackMutation() {
	// 1. MoveStockToPage: policy callback clears the stock cell before returning Allow.
	{
		TestFixture  fx;
		FakeUnit     stockItem {};
		FakeItemData stockData {};
		fx.world.PlaceInGridDirect(stockItem, stockData, 210, 1, 1, kPageInventory, 1, 1);
		PolicyMutateStockClearCtx ctx {&fx.world, 1, 1};
		fx.SetItemPolicy(&PolicyMutateClearStockCell, &ctx);

		const Result rc = fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 1, 1);
		CHECK(rc != Result::Success);
		CHECK_EQ(fx.world.removeItemCalls, 0u);
		CHECK_EQ(fx.world.placeInGridCalls, 0u);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &stockItem), 0u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// 2. MoveStockToPage: policy callback populates the cursor before returning Allow.
	{
		TestFixture  fx;
		FakeUnit     stockItem {};
		FakeItemData stockData {};
		FakeUnit     otherCursor {};
		FakeItemData otherCursorData {};
		fx.world.PlaceInGridDirect(stockItem, stockData, 211, 1, 1, kPageInventory, 0, 0);
		fx.world.MakeItem(otherCursor, otherCursorData, 212, 1, 1, kModeCursor, 0xff, 0xfe);
		PolicyMutateCursorCtx ctx {&fx.world, &otherCursor};
		fx.SetItemPolicy(&PolicyMutatePopulateCursor, &ctx);

		const Result rc = fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0);
		CHECK(rc != Result::Success);
		CHECK_EQ(fx.world.removeItemCalls, 0u);
		CHECK_EQ(fx.world.placeInGridCalls, 0u);
		CHECK(fx.world.CellAt(kPageInventory, 0, 0) == &stockItem);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &stockItem), 0u);
		CHECK(fx.world.serverInv.cursorItem == &otherCursor);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// 3. CursorToPage: policy callback mutates cursor item mode away from modeCursor_ before returning Allow.
	{
		TestFixture  fx;
		FakeUnit     cursorItem {};
		FakeItemData cursorData {};
		fx.world.PlaceOnCursor(cursorItem, cursorData, 213, 1, 1);
		fx.SetItemPolicy(&PolicyMutateCursorMode, &cursorItem);

		const Result rc = fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0);
		CHECK(rc != Result::Success);
		CHECK_EQ(fx.world.removeItemCalls, 0u);
		CHECK_EQ(fx.world.placeInGridCalls, 0u);
		CHECK(fx.world.serverInv.cursorItem == &cursorItem);
		CHECK(fx.world.CellAt(kPageCustom, 0, 0) == nullptr);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}
}

void TestWorkerThreadAndRemoteSessionRefusal() {
	TestFixture  fx;
	FakeUnit     item {};
	FakeItemData data {};
	fx.world.PlaceOnCursor(item, data, 303, 1, 1);

	// Worker thread (neither UI nor game).
	fx.threads.onGameThread.store(false, std::memory_order_release);
	fx.threads.onUiThread.store(false, std::memory_order_release);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Busy);
	CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 0, 0), Result::Busy);
	CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::Busy);
	CHECK_EQ(fx.threads.PendingCount(), size_t {0});
	CHECK(fx.world.serverInv.cursorItem == &item);

	// Remote session role on game thread and UI thread.
	fx.world.session.role = 0;
	fx.threads.onGameThread.store(true, std::memory_order_release);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Unsupported);
	fx.threads.onGameThread.store(false, std::memory_order_release);
	fx.threads.onUiThread.store(true, std::memory_order_release);
	CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Unsupported);
	CHECK_EQ(fx.threads.PendingCount(), size_t {0});
	CHECK(fx.world.serverInv.cursorItem == &item);
	CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
}

void TestPlaceInGridFailureRollback() {
	// 1. CursorToPage (empty target) rollback to cursor.
	{
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceOnCursor(item, data, 400, 1, 1, 0x77);
		fx.world.failNextPlaceInGridCalls = 1;

		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 1, 1), Result::Conflict);
		CHECK(fx.world.serverInv.cursorItem == &item);
		CHECK_EQ(item.mode, kModeCursor);
		CHECK_EQ(item.inventoryPage, uint8_t {0xff});
		CHECK_EQ(data.pageByte, uint8_t {0x77});
		CHECK(fx.world.CellAt(kPageCustom, 1, 1) == nullptr);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// 2. CursorToPage (swap) rollback restores both occupant to grid and incoming item to cursor.
	{
		TestFixture  fx;
		FakeUnit     occ {};
		FakeItemData occData {};
		fx.world.PlaceInGridDirect(occ, occData, 401, 2, 2, kPageCustom, 1, 1);
		occData.pageByte = 0x55;
		FakeUnit     incoming {};
		FakeItemData inData {};
		fx.world.PlaceOnCursor(incoming, inData, 402, 1, 1, 0x66);
		fx.world.failNextPlaceInGridCalls = 1;

		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 1, 1), Result::Conflict);
		CHECK(fx.world.serverInv.cursorItem == &incoming);
		CHECK_EQ(incoming.mode, kModeCursor);
		CHECK_EQ(inData.pageByte, uint8_t {0x66});
		CHECK_EQ(occ.mode, kModeStored);
		CHECK_EQ(occ.inventoryPage, kPageCustom);
		CHECK_EQ(occData.pageByte, uint8_t {0x55});
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &occ), 4u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// 3. MovePageToStock rollback restores item to custom grid and original page_byte.
	{
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceInGridDirect(item, data, 403, 2, 2, kPageCustom, 2, 1);
		data.pageByte                     = 0x44;
		fx.world.failNextPlaceInGridCalls = 1;

		CHECK_EQ(fx.invGame->ExecuteMovePageToStock(fx.pageHandle, 2, 1), Result::Conflict);
		CHECK_EQ(item.mode, kModeStored);
		CHECK_EQ(item.inventoryPage, kPageCustom);
		CHECK_EQ(data.pageByte, uint8_t {0x44});
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item), 4u);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &item), 0u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}

	// 4. MoveStockToPage rollback restores item to stock grid and original page_byte.
	{
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceInGridDirect(item, data, 404, 2, 2, kPageInventory, 1, 0);
		data.pageByte                     = 0x33;
		fx.world.failNextPlaceInGridCalls = 1;

		CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 1, 0), Result::Conflict);
		CHECK_EQ(item.mode, kModeStored);
		CHECK_EQ(item.inventoryPage, kPageInventory);
		CHECK_EQ(data.pageByte, uint8_t {0x33});
		CHECK_EQ(fx.world.CountGridCellsFor(kPageInventory, &item), 4u);
		CHECK_EQ(fx.world.CountGridCellsFor(kPageCustom, &item), 0u);
		CHECK_EQ(fx.world.itemActionCalls.size(), size_t {0});
	}
}

void TestSehFaultContainment() {
	GuardPage guard;

	// 1. Unreadable cells pointer.
	{
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceOnCursor(item, data, 500, 1, 1);
		fx.world.gridEntries[kCustomGridIndex].cells = static_cast<void**>(guard.ptr);
		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Unavailable);

		fx.world.serverInv.cursorItem = nullptr;
		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 0, 0), Result::Unavailable);

		FakeUnit     stockItem {};
		FakeItemData stockData {};
		fx.world.PlaceInGridDirect(stockItem, stockData, 501, 1, 1, kPageInventory, 0, 0);
		CHECK_EQ(fx.invGame->ExecuteMoveStockToPage(fx.pageHandle, 0, 0), Result::Unavailable);
	}

	// 2. Unreadable inventory pointer.
	{
		TestFixture  fx;
		FakeUnit     item {};
		FakeItemData data {};
		fx.world.PlaceOnCursor(item, data, 502, 1, 1);
		fx.world.serverPlayer.inventory = guard.ptr;
		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Unavailable);
	}

	// 3. Unreadable item pointer (on cursor and in grid).
	{
		TestFixture fx;
		fx.world.serverInv.cursorItem = guard.ptr;
		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::NotFound);

		fx.world.serverInv.cursorItem               = nullptr;
		fx.world.gridEntries[kCustomGridIndex].cells[0] = guard.ptr;
		CHECK_EQ(fx.invGame->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::PageToCursor, 0, 0), Result::Unavailable);
	}

	// 4. Unreadable session pointer.
	{
		TestFixture fx;
		fx.host.SetVar("game.var.session", guard.ptr);
		std::string missing;
		auto        badSessionInv = CreateInventoryGame(fx.symbols, fx.services->Inventory(), fx.threads, missing);
		CHECK(badSessionInv != nullptr);
		CHECK_EQ(badSessionInv->ExecuteLocalMove(fx.pageHandle, LocalPlayerPageMoveKind::CursorToPage, 0, 0), Result::Unsupported);
	}
}

void TestHostGameRuntimeScheduledGame() {
	GuardPage                             guard;
	FakeWorld                             world;
	world.faultAddress = guard.ptr;
	gWorld             = &world;

	FakeHostServices                      host;
	host.PopulateAll(world);
	GameSymbols                           symbols(host);
	FakeThreadQueues                      threads;
	openloader::runtime::LifecycleServiceProvider lifecycle;

	// Bound current_server_game: returns game on game thread, nullptr off game thread.
	auto rt = CreateGameRuntime(threads, lifecycle, &symbols);
	CHECK(rt != nullptr);
	threads.onGameThread.store(true, std::memory_order_release);
	CHECK(rt->ScheduledGame() == world.serverGame);
	threads.onGameThread.store(false, std::memory_order_release);
	CHECK(rt->ScheduledGame() == nullptr);

	// SEH fault inside current_server_game returns nullptr cleanly.
	threads.onGameThread.store(true, std::memory_order_release);
	world.faultCurrentServerGame = true;
	CHECK(rt->ScheduledGame() == nullptr);
	world.faultCurrentServerGame = false;

	// Unbound: null symbols pointer.
	auto unboundNull = CreateGameRuntime(threads, lifecycle, nullptr);
	CHECK(unboundNull != nullptr);
	CHECK(unboundNull->ScheduledGame() == nullptr);

	// Unbound: symbols without host.fn.current_server_game.
	host.EraseFn("host.fn.current_server_game");
	auto unboundMissing = CreateGameRuntime(threads, lifecycle, &symbols);
	CHECK(unboundMissing != nullptr);
	CHECK(unboundMissing->ScheduledGame() == nullptr);

	gWorld = nullptr;
}

class FakeGameRuntime final : public GameRuntime {
public:
	bool     uiThread      = true;
	bool     gameThread    = false;
	void*    scheduledGame = nullptr;
	uint64_t sessionToken  = 1;

	[[nodiscard]] bool OnUiThread() const noexcept override { return uiThread; }
	[[nodiscard]] bool OnGameThread() const noexcept override { return gameThread; }
	[[nodiscard]] void* ScheduledGame() const noexcept override { return scheduledGame; }
	[[nodiscard]] uint64_t SessionToken() const noexcept override { return sessionToken; }
};

struct CaptureLogSink final : LogSink {
	std::mutex                                  mutex;
	std::vector<std::pair<LogLevel, std::string>> entries;

	void Write(LogLevel level, std::string_view message) noexcept override {
		try {
			std::lock_guard lock(mutex);
			entries.emplace_back(level, std::string(message));
		} catch (...) {
		}
	}

	bool HasAll(LogLevel level, const std::vector<std::string_view>& needles) {
		std::lock_guard lock(mutex);
		for (const auto& [entryLevel, text] : entries) {
			if (entryLevel != level) {
				continue;
			}
			bool all = true;
			for (const std::string_view needle : needles) {
				if (text.find(needle) == std::string::npos) {
					all = false;
					break;
				}
			}
			if (all) {
				return true;
			}
		}
		return false;
	}

	void Clear() {
		std::lock_guard lock(mutex);
		entries.clear();
	}

	size_t Count() {
		std::lock_guard lock(mutex);
		return entries.size();
	}
};

class FakeLifecycleHub final : public openloader::internal::LifecycleHub {
public:
	bool addSink(openloader::internal::LifecycleSink&) noexcept override { return true; }
	void removeSink(openloader::internal::LifecycleSink&) noexcept override {}
	[[nodiscard]] bool shutdownRequested() const noexcept override { return false; }
};

void InitClientItem(FakeUnit& item, FakeItemData& data, FakeInventory* ownerInv, uint32_t id, uint32_t seed0, uint32_t seed1) {
	data                = {};
	data.ownerInventory = ownerInv;
	data.seed0          = seed0;
	data.seed1          = seed1;
	item                = {};
	item.kind           = kKindItem;
	item.id             = id;
	item.mode           = kModeStored;
	item.data           = &data;
	item.dataSet        = 1;
}

void TestSymbolUnitsFindItemFastPathAndFallbacks() {
	GuardPage        guard;
	CaptureLogSink   log;
	CoreOptions      opts {};
	opts.log = &log;
	Core             core(opts);
	FakeWorld        world;
	gWorld = &world;
	FakeHostServices host;
	host.PopulateAll(world);
	GameSymbols      symbols(host);
	FakeGameRuntime  runtime;
	GameData         game {};
	game.runtime = &runtime;

	std::string missing;
	auto        units = CreateGameUnits(symbols, game, missing);
	CHECK(units != nullptr);
	CHECK(missing.empty());

	// 1. Fast path hit through client_find_unit.
	FakeUnit     fastItem {};
	FakeItemData fastData {};
	InitClientItem(fastItem, fastData, &world.clientInv, 501, 0x1001u, 0x2001u);
	world.RegisterClientUnit(kKindItem, fastItem.id, &fastItem);
	CHECK(units->FindItem({501, 0x1001u, 0x2001u, 100}) == &fastItem);

	// 2. Fallback hit in local player's inventory when client_find_unit returns nullptr.
	FakeUnit     invItem1 {};
	FakeItemData invData1 {};
	FakeUnit     invItem2 {};
	FakeItemData invData2 {};
	InitClientItem(invItem1, invData1, &world.clientInv, 502, 0x1002u, 0x2002u);
	InitClientItem(invItem2, invData2, &world.clientInv, 503, 0x1003u, 0x2003u);
	invData1.nextItem         = &invItem2;
	world.clientInv.firstItem = &invItem1;
	CHECK(units->FindItem({503, 0x1003u, 0x2003u, 100}) == &invItem2);

	// 3. Fallback hit on local player's cursor item when not in client_find_unit or first_item chain.
	FakeUnit     cursorItem {};
	FakeItemData cursorData {};
	InitClientItem(cursorItem, cursorData, &world.clientInv, 504, 0x1004u, 0x2004u);
	cursorItem.mode            = kModeCursor;
	world.clientInv.cursorItem = &cursorItem;
	CHECK(units->FindItem({504, 0x1004u, 0x2004u, 100}) == &cursorItem);

	// 4. Fallback hit in local player's shared-stash tab when client_find_unit returns nullptr.
	FakeUnit      stashBody0 {};
	FakeInventory stashInv0 {};
	FakeUnit      stashBody1 {};
	FakeInventory stashInv1 {};
	stashBody0.kind                = kKindPlayer;
	stashBody0.id                  = 200;
	stashBody0.hasSharedStashState = true;
	stashBody0.inventory           = &stashInv0;
	stashInv0.tag                  = kInventoryTag;
	stashInv0.owner                = &stashBody0;
	stashBody1.kind                = kKindPlayer;
	stashBody1.id                  = 201;
	stashBody1.hasSharedStashState = true;
	stashBody1.inventory           = &stashInv1;
	stashInv1.tag                  = kInventoryTag;
	stashInv1.owner                = &stashBody1;
	world.RegisterClientUnit(kKindPlayer, stashBody0.id, &stashBody0);
	world.RegisterClientUnit(kKindPlayer, stashBody1.id, &stashBody1);

	FakeUnit     stashItem0 {};
	FakeItemData stashData0 {};
	FakeUnit     stashItem1 {};
	FakeItemData stashData1 {};
	InitClientItem(stashItem0, stashData0, &stashInv0, 601, 0x3001u, 0x4001u);
	InitClientItem(stashItem1, stashData1, &stashInv1, 602, 0x3002u, 0x4002u);
	stashInv0.firstItem = &stashItem0;
	stashInv1.firstItem = &stashItem1;

	FakeStashTab tab0 {200, 0, 0, nullptr};
	FakeStashTab tab1 {201, 0, 0, nullptr};
	tab0.next                               = &tab1;
	world.firstStashTabs[&world.clientInv]  = &tab0;
	CHECK(units->FindItem({602, 0x3002u, 0x4002u, 100}) == &stashItem1);

	// 5. Fallback hit in shared-stash tab when client_find_unit returns an item with wrong seeds.
	FakeUnit     decoyItem {};
	FakeItemData decoyData {};
	InitClientItem(decoyItem, decoyData, &world.clientInv, 602, 0xdeadbeefu, 0xbad00001u);
	world.RegisterClientUnit(kKindItem, decoyItem.id, &decoyItem);
	CHECK(units->FindItem({602, 0x3002u, 0x4002u, 100}) == &stashItem1);
	world.UnregisterClientUnit(kKindItem, decoyItem.id);

	// 6. Cycle guards on malformed next_item (2-node cycle, self-loop, guard page).
	invData2.nextItem = &invItem1;
	CHECK(units->FindItem({9901, 0x1u, 0x2u, 100}) == nullptr);
	invData1.nextItem = &invItem1;
	CHECK(units->FindItem({9902, 0x1u, 0x2u, 100}) == nullptr);
	invData1.nextItem = guard.ptr;
	CHECK(units->FindItem({9903, 0x1u, 0x2u, 100}) == nullptr);
	invData1.nextItem = &invItem2;
	invData2.nextItem = nullptr;

	// 7. Cycle guards on malformed stash_tab.next (2-node cycle, self-loop, guard page).
	tab1.next = &tab0;
	CHECK(units->FindItem({9904, 0x1u, 0x2u, 100}) == nullptr);
	tab0.next = &tab0;
	CHECK(units->FindItem({9905, 0x1u, 0x2u, 100}) == nullptr);
	tab0.next = guard.ptr;
	CHECK(units->FindItem({9906, 0x1u, 0x2u, 100}) == nullptr);
	tab0.next = &tab1;
	tab1.next = nullptr;

	// 8. Length cap guard on very long next_item chain (> 512 items).
	std::vector<FakeUnit>     longItems(520);
	std::vector<FakeItemData> longData(520);
	for (size_t i = 0; i < longItems.size(); ++i) {
		InitClientItem(longItems[i], longData[i], &world.clientInv, static_cast<uint32_t>(7000 + i),
		               static_cast<uint32_t>(0x50000 + i), static_cast<uint32_t>(0x60000 + i));
	}
	for (size_t i = 0; i + 1 < longItems.size(); ++i) {
		longData[i].nextItem = &longItems[i + 1];
	}
	world.clientInv.firstItem = &longItems[0];
	CHECK(units->FindItem({7511, 0x50000u + 511u, 0x60000u + 511u, 100}) == &longItems[511]);
	CHECK(units->FindItem({7515, 0x50000u + 515u, 0x60000u + 515u, 100}) == nullptr);
	world.clientInv.firstItem = &invItem1;

	// 9. Miss returns nullptr and logs a diagnostic with unitId, seed0, seed1, and ownerUnitId.
	log.Clear();
	CHECK(units->FindItem({9876, 0x12345678u, 0x9abcdef0u, 100}) == nullptr);
	CHECK(log.HasAll(LogLevel::Warn, {"9876", "12345678", "9abcdef0", "100"}));

	// 10. Server scheduled-game path does not run client inventory fallback.
	runtime.scheduledGame = world.serverGame;
	runtime.uiThread      = false;
	runtime.gameThread    = true;
	CHECK(units->FindItem({503, 0x1003u, 0x2003u, 100}) == nullptr);

	gWorld = nullptr;
}

void TestSymbolUnitsSinglePlayerClientToServerBridge() {
	CaptureLogSink   log;
	CoreOptions      opts {};
	opts.log = &log;
	Core             core(opts);
	FakeWorld        world;
	world.clientPlayer.id = 1;
	world.serverPlayer.id = 1;
	gWorld                = &world;
	FakeHostServices host;
	host.PopulateAll(world);
	GameSymbols      symbols(host);
	FakeGameRuntime  runtime;
	runtime.scheduledGame = world.serverGame;
	runtime.uiThread      = true;
	runtime.gameThread    = true;
	GameData game {};
	game.runtime = &runtime;

	std::string missing;
	auto        units = CreateGameUnits(symbols, game, missing);
	CHECK(units != nullptr);
	CHECK(missing.empty());

	// 1. Single-player client->server bridge via client_find_unit returns authoritative serverItem.
	FakeUnit     serverItem {};
	FakeItemData serverData {};
	InitClientItem(serverItem, serverData, &world.serverInv, 810, 0xAAAAu, 0xBBBBu);
	world.RegisterServerUnit(kKindItem, serverItem.id, &serverItem);

	FakeUnit     clientItem {};
	FakeItemData clientData {};
	InitClientItem(clientItem, clientData, &world.clientInv, 810, 0x1111u, 0x2222u);
	world.RegisterClientUnit(kKindItem, clientItem.id, &clientItem);

	CHECK(units->FindItem({810, 0x1111u, 0x2222u, 1}) == &serverItem);
	CHECK(units->FindItem({810, 0x1111u, 0x2222u, 0}) == &serverItem);
	CHECK(units->FindItem({810, 0xAAAAu, 0xBBBBu, 1}) == &serverItem);

	// 2. Single-player client->server bridge via FindInLocalInventories when client_find_unit misses.
	FakeUnit     serverInvItem {};
	FakeItemData serverInvData {};
	InitClientItem(serverInvItem, serverInvData, &world.serverInv, 811, 0xAAA1u, 0xBBB1u);
	world.RegisterServerUnit(kKindItem, serverInvItem.id, &serverInvItem);

	FakeUnit     clientInvItem {};
	FakeItemData clientInvData {};
	InitClientItem(clientInvItem, clientInvData, &world.clientInv, 811, 0x1112u, 0x2223u);
	world.clientInv.firstItem = &clientInvItem;
	CHECK(units->FindItem({811, 0x1112u, 0x2223u, 1}) == &serverInvItem);

	// 3. Shared-stash single-player bridge uses client-space FindClientPlayer rather than server FindPlayer.
	FakeUnit      serverStashBody {};
	FakeInventory serverStashInv {};
	serverStashBody.kind                = kKindPlayer;
	serverStashBody.id                  = 310;
	serverStashBody.hasSharedStashState = true;
	serverStashBody.inventory           = &serverStashInv;
	serverStashInv.tag                  = kInventoryTag;
	serverStashInv.owner                = &serverStashBody;
	world.RegisterServerUnit(kKindPlayer, serverStashBody.id, &serverStashBody);

	FakeUnit     serverStashItem {};
	FakeItemData serverStashData {};
	InitClientItem(serverStashItem, serverStashData, &serverStashInv, 812, 0xAAA2u, 0xBBB2u);
	serverStashInv.firstItem = &serverStashItem;
	world.RegisterServerUnit(kKindItem, serverStashItem.id, &serverStashItem);

	ItemIdentity serverStashId {};
	CHECK(units->ReadItemIdentity(&serverStashItem, serverStashId));
	CHECK_EQ(serverStashId.ownerUnitId, 0u);

	FakeUnit      clientStashBody {};
	FakeInventory clientStashInv {};
	clientStashBody.kind                = kKindPlayer;
	clientStashBody.id                  = 310;
	clientStashBody.hasSharedStashState = true;
	clientStashBody.inventory           = &clientStashInv;
	clientStashInv.tag                  = kInventoryTag;
	clientStashInv.owner                = &clientStashBody;
	world.RegisterClientUnit(kKindPlayer, clientStashBody.id, &clientStashBody);

	FakeUnit     clientStashItem {};
	FakeItemData clientStashData {};
	InitClientItem(clientStashItem, clientStashData, &clientStashInv, 812, 0x1113u, 0x2224u);
	clientStashInv.firstItem = &clientStashItem;

	FakeStashTab tab {310, 0, 0, nullptr};
	world.firstStashTabs[&world.clientInv] = &tab;
	CHECK(units->FindItem({812, 0x1113u, 0x2224u, 1}) == &serverStashItem);

	// 4. Stale/recycled handle rejection: missing client item, wrong client seed, wrong non-zero server owner, and off-UI thread.
	FakeUnit     serverOnlyItem {};
	FakeItemData serverOnlyData {};
	InitClientItem(serverOnlyItem, serverOnlyData, &world.serverInv, 813, 0xAAA3u, 0xBBB3u);
	world.RegisterServerUnit(kKindItem, serverOnlyItem.id, &serverOnlyItem);
	CHECK(units->FindItem({813, 0x1114u, 0x2225u, 1}) == nullptr);

	FakeUnit     serverRecycledItem {};
	FakeItemData serverRecycledData {};
	InitClientItem(serverRecycledItem, serverRecycledData, &world.serverInv, 814, 0xAAA4u, 0xBBB4u);
	world.RegisterServerUnit(kKindItem, serverRecycledItem.id, &serverRecycledItem);
	FakeUnit     clientDifferentSeed {};
	FakeItemData clientDifferentSeedData {};
	InitClientItem(clientDifferentSeed, clientDifferentSeedData, &world.clientInv, 814, 0x9991u, 0x9992u);
	world.RegisterClientUnit(kKindItem, clientDifferentSeed.id, &clientDifferentSeed);
	CHECK(units->FindItem({814, 0x1115u, 0x2226u, 1}) == nullptr);

	FakeUnit      otherServerPlayer {};
	FakeInventory otherServerInv {};
	otherServerPlayer.kind      = kKindPlayer;
	otherServerPlayer.id        = 202;
	otherServerPlayer.inventory = &otherServerInv;
	otherServerInv.tag          = kInventoryTag;
	otherServerInv.owner        = &otherServerPlayer;

	FakeUnit     otherOwnerServerItem {};
	FakeItemData otherOwnerServerData {};
	InitClientItem(otherOwnerServerItem, otherOwnerServerData, &otherServerInv, 815, 0xAAA5u, 0xBBB5u);
	world.RegisterServerUnit(kKindItem, otherOwnerServerItem.id, &otherOwnerServerItem);
	FakeUnit     otherOwnerClientItem {};
	FakeItemData otherOwnerClientData {};
	InitClientItem(otherOwnerClientItem, otherOwnerClientData, &world.clientInv, 815, 0x1116u, 0x2227u);
	world.RegisterClientUnit(kKindItem, otherOwnerClientItem.id, &otherOwnerClientItem);
	CHECK(units->FindItem({815, 0x1116u, 0x2227u, 1}) == nullptr);

	runtime.uiThread = false;
	CHECK(units->FindItem({810, 0x1111u, 0x2222u, 1}) == nullptr);
	CHECK(units->FindItem({810, 0xAAAAu, 0xBBBBu, 1}) == &serverItem);
	runtime.uiThread = true;

	// 5. Client-only item fallback when server_find_unit returns nullptr and pure client mode when ScheduledGame() is null.
	FakeUnit     clientOnlyItem {};
	FakeItemData clientOnlyData {};
	InitClientItem(clientOnlyItem, clientOnlyData, &world.clientInv, 816, 0x1117u, 0x2228u);
	world.RegisterClientUnit(kKindItem, clientOnlyItem.id, &clientOnlyItem);
	CHECK(units->FindItem({816, 0x1117u, 0x2228u, 1}) == &clientOnlyItem);

	runtime.scheduledGame = nullptr;
	runtime.gameThread    = false;
	CHECK(units->FindItem({810, 0x1111u, 0x2222u, 1}) == &clientItem);
	CHECK(units->FindItem({812, 0x1113u, 0x2224u, 1}) == &clientStashItem);

	// 6. Identical consecutive miss diagnostics are rate-limited while distinct misses still log immediately.
	log.Clear();
	for (int i = 0; i < 5; ++i) {
		CHECK(units->FindItem({9801, 0x1010u, 0x2020u, 1}) == nullptr);
	}
	CHECK_EQ(log.Count(), size_t {1});
	CHECK(units->FindItem({9802, 0x1010u, 0x2020u, 1}) == nullptr);
	CHECK_EQ(log.Count(), size_t {2});

	gWorld = nullptr;
}

struct TooltipCapture {
	int              calls = 0;
	D2RL::ItemHandle item  = D2RL::InvalidItemHandle;
};

void __cdecl CaptureTooltipCallback(const D2RL::PluginContext*, D2RL::SharedEvents::ItemTooltipEvent* event, void* userData) noexcept {
	auto* cap = static_cast<TooltipCapture*>(userData);
	++cap->calls;
	cap->item = event->item;
	if (event->item != D2RL::InvalidItemHandle) {
		const char* text = "Action Footer";
		const uint32_t len = static_cast<uint32_t>(std::strlen(text));
		if (len + 1 <= event->capacity) {
			std::memcpy(event->text, text, len + 1);
			event->length = len;
		}
	}
}

void TestLocalizationItemHandleForRegularAndSharedStash() {
	CaptureLogSink   log;
	CoreOptions      opts {};
	opts.log = &log;
	Core             core(opts);
	ServiceTables    tables;
	tables.Bind(&core);

	FakeWorld        world;
	gWorld = &world;
	FakeHostServices host;
	host.PopulateAll(world);
	host.PopulateLocalizationSymbols();
	GameSymbols      symbols(host);
	FakeThreadQueues threads;
	FakeLifecycleHub lifecycleHub;
	FakeGameRuntime  runtime;

	GameDataServices* services = GameDataServices::For(core);
	CHECK(services != nullptr);

	D2RL::PluginContext pluginCtx {};
	pluginCtx.contextSize = sizeof(pluginCtx);
	pluginCtx.abiVersion  = 4;
	pluginCtx.loadScope   = D2RL::LoadScope::Mod;
	pluginCtx.api         = &Core::Api();
	pluginCtx.pluginId    = "test.localization.tooltip";
	const auto keyOpt     = core.Owners().Register(&pluginCtx);
	CHECK(keyOpt.has_value());
	const OwnerKey ownerKey = *keyOpt;
	CHECK(core.Owners().Publish(ownerKey));

	GameData game {};
	game.runtime = &runtime;
	std::string missing;
	auto        units = CreateGameUnits(symbols, game, missing);
	CHECK(units != nullptr);
	CHECK(missing.empty());
	game.units = units.get();
	services->Bind(game);

	ServiceFamilyContext ctx {core, tables, game, &symbols, nullptr, log, host, threads, lifecycleHub};
	auto                 locFamily = CreateLocalizationFamily(ctx);
	CHECK(locFamily != nullptr);

	openloader::runtime::RuntimeServices* rtServices = openloader::runtime::ActiveRuntimeServices();
	CHECK(rtServices != nullptr);

	// Null and non-item pointers yield InvalidItemHandle.
	CHECK_EQ(rtServices->Hooks().ItemHandleFor(ownerKey, nullptr), D2RL::InvalidItemHandle);
	CHECK_EQ(rtServices->Hooks().ItemHandleFor(ownerKey, &world.clientPlayer), D2RL::InvalidItemHandle);

	// Regular local-player item: ownerUnitId comes from item_data.owner_inventory -> inventory.owner.
	FakeUnit     playerItem {};
	FakeItemData playerItemData {};
	InitClientItem(playerItem, playerItemData, &world.clientInv, 801, 0x11110001u, 0x22220001u);
	world.clientInv.firstItem = &playerItem;

	ItemIdentity rawPlayerId {};
	CHECK(units->ReadItemIdentity(&playerItem, rawPlayerId));
	CHECK_EQ(rawPlayerId.ownerUnitId, 100u);

	const D2RL::ItemHandle regularHandle = rtServices->Hooks().ItemHandleFor(ownerKey, &playerItem);
	CHECK(regularHandle != D2RL::InvalidItemHandle);
	HandleRegistry::Item resolvedRegular {};
	CHECK(services->Handles().ResolveItem(ownerKey, regularHandle, resolvedRegular) == HandleRegistry::Status::Ok);
	CHECK_EQ(resolvedRegular.unitId, 801u);
	CHECK_EQ(resolvedRegular.seed0, 0x11110001u);
	CHECK_EQ(resolvedRegular.seed1, 0x22220001u);
	CHECK_EQ(resolvedRegular.ownerUnitId, 100u);
	CHECK(units->FindItem({resolvedRegular.unitId, resolvedRegular.seed0, resolvedRegular.seed1, resolvedRegular.ownerUnitId}) ==
	      &playerItem);

	// Shared-stash item: ReadItemIdentity leaves ownerUnitId == 0, ItemHandleFor fills from LocalPlayer().
	FakeUnit      stashBody {};
	FakeInventory stashInv {};
	stashBody.kind                = kKindPlayer;
	stashBody.id                  = 300;
	stashBody.hasSharedStashState = true;
	stashBody.inventory           = &stashInv;
	stashInv.tag                  = kInventoryTag;
	stashInv.owner                = &stashBody;
	world.RegisterClientUnit(kKindPlayer, stashBody.id, &stashBody);

	FakeUnit     stashItem {};
	FakeItemData stashItemData {};
	InitClientItem(stashItem, stashItemData, &stashInv, 802, 0x33330002u, 0x44440002u);
	stashInv.firstItem = &stashItem;

	FakeStashTab tab {300, 0, 0, nullptr};
	world.firstStashTabs[&world.clientInv] = &tab;

	ItemIdentity rawStashId {};
	CHECK(units->ReadItemIdentity(&stashItem, rawStashId));
	CHECK_EQ(rawStashId.ownerUnitId, 0u);

	const D2RL::ItemHandle stashHandle = rtServices->Hooks().ItemHandleFor(ownerKey, &stashItem);
	CHECK(stashHandle != D2RL::InvalidItemHandle);
	HandleRegistry::Item resolvedStash {};
	CHECK(services->Handles().ResolveItem(ownerKey, stashHandle, resolvedStash) == HandleRegistry::Status::Ok);
	CHECK_EQ(resolvedStash.unitId, 802u);
	CHECK_EQ(resolvedStash.seed0, 0x33330002u);
	CHECK_EQ(resolvedStash.seed1, 0x44440002u);
	CHECK_EQ(resolvedStash.ownerUnitId, 100u);
	CHECK(units->FindItem({resolvedStash.unitId, resolvedStash.seed0, resolvedStash.seed1, resolvedStash.ownerUnitId}) == &stashItem);

	// End-to-end tooltip listener receives the minted non-zero handle for the hovered shared-stash item.
	const void* rawSvc = nullptr;
	CHECK(core.Services().Query(&pluginCtx, D2RL::ServiceId::SharedEvent, 1, &rawSvc) == D2RL::ServiceQueryResult::Success);
	const auto* sharedEventSvc = static_cast<const D2RL::SharedEventService*>(rawSvc);
	TooltipCapture capture {};
	D2RL::SharedEvents::ItemTooltipListener listener {};
	listener.structSize = D2RL::SharedEvents::ItemTooltipListenerSize;
	listener.region     = D2RL::SharedEvents::ItemTooltipRegion::ActionFooter;
	listener.position   = D2RL::SharedEvents::ItemTooltipPosition::Bottom;
	listener.anchor     = D2RL::SharedEvents::ItemTooltipAnchor::None;
	listener.fallback   = D2RL::SharedEvents::ItemTooltipFallback::Omit;
	listener.callback   = &CaptureTooltipCallback;
	listener.userData   = &capture;
	D2RL::SharedEvents::ListenerHandle listenerHandle = D2RL::SharedEvents::InvalidHandle;
	CHECK(sharedEventSvc->registerItemTooltipListener(&pluginCtx, &listener, &listenerHandle) == D2RL::SharedEvents::Result::Success);

	const auto contributions = rtServices->sharedEvent.DispatchItemTooltip(&stashItem);
	CHECK_EQ(capture.calls, 1);
	CHECK_EQ(capture.item, stashHandle);
	CHECK_EQ(contributions.size(), size_t {1});
	CHECK(contributions[0].text.find("Action Footer") != std::string::npos);

	CHECK(sharedEventSvc->unregisterItemTooltipListener(&pluginCtx, listenerHandle) == D2RL::SharedEvents::Result::Success);

	// Unbound GameDataServices and torn-down LocalizationFamily both fall back safely to InvalidItemHandle.
	services->Unbind();
	CHECK_EQ(rtServices->Hooks().ItemHandleFor(ownerKey, &playerItem), D2RL::InvalidItemHandle);
	locFamily.reset();
	services->Bind(game);
	CHECK_EQ(rtServices->Hooks().ItemHandleFor(ownerKey, &playerItem), D2RL::InvalidItemHandle);

	services->Unbind();
	core.Owners().Drain(ownerKey);
	core.Owners().Finalize(ownerKey);
	tables.Bind(nullptr);
	gWorld = nullptr;
}

}

int main() {
	openloader::test::DisableErrorDialogs();
	TestCursorToPage1x1And2x3();
	TestCursorToPageSingleOccupantSwap();
	TestPageToCursorTopLeftAndInterior();
	TestMovePageToStockRowMajorFirstFit();
	TestMoveStockToPageRowMajorAndUnallocatedGrid();
	TestBoundsAndCollision();
	TestFullInventoryAndFullPageRefusal();
	TestPolicyRefusal();
	TestUiToGameThreadPostAndDrain();
	TestCancelledPostedMove();
	TestTimeoutAndLateDrainZeroMutation();
	TestTimeoutOwnerDrainDestroyAndLateDrain();
	TestPostPolicyCallbackMutation();
	TestWorkerThreadAndRemoteSessionRefusal();
	TestPlaceInGridFailureRollback();
	TestSehFaultContainment();
	TestHostGameRuntimeScheduledGame();
	TestSymbolUnitsFindItemFastPathAndFallbacks();
	TestSymbolUnitsSinglePlayerClientToServerBridge();
	TestLocalizationItemHandleForRegularAndSharedStash();
	std::puts("ol_core inventory_game tests passed");
	return 0;
}
