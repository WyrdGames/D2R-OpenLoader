#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/gamedata/inventory.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "gamedata_test_support.h"

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using namespace D2RL::Inventory;
using D2RL::Items::ItemContainer;
using D2RL::Items::ItemInfo;

namespace {

// Native objects are opaque to the provider; the fakes hand out pointers to these.
struct FakeItem {
	ItemIdentity          identity;
	ItemContainer         container = ItemContainer::Inventory;
	bool                  isItem    = true;
	bool                  policy    = true;
	FakeItem*             next      = nullptr;
	std::vector<uint32_t> typeRows;
	uint32_t              classId = 0;
	uint8_t               page    = 6;
	uint32_t              x       = 0;
	uint32_t              y       = 0;
	uint8_t               width   = 1;
	uint8_t               height  = 1;
};

struct FakeInventory {
	FakeItem*                    first  = nullptr;
	FakeItem*                    cursor = nullptr;
	std::map<int32_t, FakeItem*> equipped;
};

struct FakePlayer {
	uint32_t       unitId    = 0;
	FakeInventory* inventory   = nullptr;
	bool           sharedStash = false;
};

class FakeUnits final : public GameUnits {
public:
	FakePlayer*              local = nullptr;
	std::vector<FakePlayer*> players;

	void* LocalPlayer() noexcept override { return local; }
	void* FindPlayer(uint32_t unitId) noexcept override {
		for (auto* player : players) {
			if (player->unitId == unitId) {
				return player;
			}
		}
		return nullptr;
	}
	void*    FindItem(const ItemIdentity&) noexcept override { return nullptr; }
	uint32_t PlayerUnitId(void* player) noexcept override { return static_cast<FakePlayer*>(player)->unitId; }
	bool     ReadItemIdentity(void* item, ItemIdentity& identity) noexcept override {
		identity = static_cast<FakeItem*>(item)->identity;
		return identity.unitId != 0;
	}
};

class FakeInventoryGame final : public InventoryGame {
public:
	std::vector<ItemTypeFourCC> types {MakeItemTypeFourCC("weap"), MakeItemTypeFourCC("swor"), MakeItemTypeFourCC("char")};
	bool                        tablesMissing = false;
	std::vector<StashTab>       stash;
	Result                      stashResult = Result::Success;
	Result                      moveResult          = Result::Success;
	int                         moves               = 0;
	LocalPlayerPageMoveKind     lastKind            = LocalPlayerPageMoveKind::Unknown;
	uint32_t                    lastX = 0, lastY = 0;
	uint64_t                    lastPage            = 0;
	Result                      pageToStockResult   = Result::Unsupported;
	int                         pageToStockMoves    = 0;
	uint64_t                    lastPageToStockPage = 0;
	int32_t                     lastPageToStockX    = 0;
	int32_t                     lastPageToStockY    = 0;
	Result                      stockToPageResult   = Result::Unsupported;
	int                         stockToPageMoves    = 0;
	uint64_t                    lastStockToPagePage = 0;
	int32_t                     lastStockToPageX    = 0;
	int32_t                     lastStockToPageY    = 0;

	void* UnitInventory(void* unit) noexcept override { return unit != nullptr ? static_cast<FakePlayer*>(unit)->inventory : nullptr; }
	void* FirstItem(void* inventory) noexcept override { return static_cast<FakeInventory*>(inventory)->first; }
	void* NextItem(void* item) noexcept override { return static_cast<FakeItem*>(item)->next; }
	bool  IsItemUnit(void* unit) noexcept override { return unit != nullptr && static_cast<FakeItem*>(unit)->isItem; }
	void* CursorItem(void* inventory) noexcept override { return static_cast<FakeInventory*>(inventory)->cursor; }
	void* EquippedItem(void* inventory, int32_t bodyLocation) noexcept override {
		auto& equipped = static_cast<FakeInventory*>(inventory)->equipped;
		const auto it  = equipped.find(bodyLocation);
		return it != equipped.end() ? it->second : nullptr;
	}
	D2RL::Items::ItemContainer ItemContainer(void* item) noexcept override { return static_cast<FakeItem*>(item)->container; }
	bool          ReadItemInfo(void* item, uint32_t sharedStashPage, ItemInfo& info) noexcept override {
		const auto* fake     = static_cast<FakeItem*>(item);
		info.classId         = fake->classId;
		info.runtimeId       = fake->identity.unitId;
		info.container       = fake->container;
		info.sharedStashPage = sharedStashPage;
		return fake->isItem;
	}
	Result SharedStashTabs(void*, std::vector<StashTab>& tabs) noexcept override {
		tabs = stash;
		return stashResult;
	}
	bool HasSharedStashState(void* unit) noexcept override { return static_cast<FakePlayer*>(unit)->sharedStash; }
	std::optional<uint32_t> ItemTypeCount() noexcept override {
		if (tablesMissing) {
			return std::nullopt;
		}
		return static_cast<uint32_t>(types.size());
	}
	ItemTypeFourCC ItemTypeCode(uint32_t row) noexcept override { return types[row]; }
	bool           ItemIsType(void* item, uint32_t row) noexcept override {
		for (uint32_t r : static_cast<FakeItem*>(item)->typeRows) {
			if (r == row) {
				return true;
			}
		}
		return false;
	}
	bool   IsPolicyItem(void* item) noexcept override { return static_cast<FakeItem*>(item)->policy; }
	Result ExecuteLocalMove(uint64_t page, LocalPlayerPageMoveKind kind, uint32_t x, uint32_t y) noexcept override {
		++moves;
		lastPage = page;
		lastKind = kind;
		lastX    = x;
		lastY    = y;
		return moveResult;
	}
	Result ExecuteMovePageToStock(uint64_t page, int32_t x, int32_t y) noexcept override {
		++pageToStockMoves;
		lastPageToStockPage = page;
		lastPageToStockX    = x;
		lastPageToStockY    = y;
		return pageToStockResult;
	}
	Result ExecuteMoveStockToPage(uint64_t page, int32_t x, int32_t y) noexcept override {
		++stockToPageMoves;
		lastStockToPagePage = page;
		lastStockToPageX    = x;
		lastStockToPageY    = y;
		return stockToPageResult;
	}
	void*    localPlayer = nullptr;
	Result   gridResult  = Result::Success;
	uint32_t gridWidth = 0, gridHeight = 0;
	void*    gridPlayer = nullptr;
	void*    PageLocalPlayer() noexcept override { return localPlayer; }
	Result   CheckCustomGrid(void* player, uint32_t width, uint32_t height) noexcept override {
		gridPlayer = player;
		gridWidth  = width;
		gridHeight = height;
		return player == nullptr ? Result::Unavailable : gridResult;
	}
	std::map<std::pair<uint32_t, uint32_t>, void*> placedCells;
	int                                            placedCount = 0;
	bool ReadSavedItemPlacement(void* item, uint8_t& page, uint32_t& x, uint32_t& y, uint8_t& width, uint8_t& height) noexcept override {
		if (item == nullptr || !IsItemUnit(item)) {
			return false;
		}
		const auto* fake = static_cast<FakeItem*>(item);
		page             = fake->page;
		x                = fake->x;
		y                = fake->y;
		width            = fake->width;
		height           = fake->height;
		return true;
	}
	bool PlaceSavedCustomPageItem(void* inventory, void* item, uint32_t pageWidth, uint32_t pageHeight, uint32_t x, uint32_t y,
	                              uint8_t itemWidth, uint8_t itemHeight) noexcept override {
		if (inventory == nullptr || item == nullptr || itemWidth == 0 || itemHeight == 0 || x >= pageWidth || y >= pageHeight ||
		    itemWidth > pageWidth - x || itemHeight > pageHeight - y) {
			return false;
		}
		for (uint32_t yy = y; yy < y + itemHeight; ++yy) {
			for (uint32_t xx = x; xx < x + itemWidth; ++xx) {
				if (placedCells.count({xx, yy}) != 0) {
					return false;
				}
			}
		}
		for (uint32_t yy = y; yy < y + itemHeight; ++yy) {
			for (uint32_t xx = x; xx < x + itemWidth; ++xx) {
				placedCells[{xx, yy}] = item;
			}
		}
		++placedCount;
		return true;
	}
	bool PageCellOf(void* item, uint32_t pageWidth, uint32_t pageHeight, int32_t& outX, int32_t& outY) noexcept override {
		outX = 0;
		outY = 0;
		if (item == nullptr) {
			return false;
		}
		for (uint32_t y = 0; y < pageHeight; ++y) {
			for (uint32_t x = 0; x < pageWidth; ++x) {
				const auto it = placedCells.find({x, y});
				if (it != placedCells.end() && it->second == item) {
					outX = static_cast<int32_t>(x);
					outY = static_cast<int32_t>(y);
					return true;
				}
			}
		}
		return false;
	}
	bool PageSnapshot(void* inventory, uint32_t pageWidth, uint32_t pageHeight, void** outItems, uint32_t capacity,
	                  uint32_t& outCount) noexcept override {
		outCount = 0;
		if (inventory == nullptr || (capacity > 0 && outItems == nullptr)) {
			return false;
		}
		std::vector<void*> unique;
		for (uint32_t y = 0; y < pageHeight; ++y) {
			for (uint32_t x = 0; x < pageWidth; ++x) {
				const auto it = placedCells.find({x, y});
				if (it == placedCells.end() || it->second == nullptr) {
					continue;
				}
				if (std::find(unique.begin(), unique.end(), it->second) == unique.end()) {
					unique.push_back(it->second);
				}
			}
		}
		outCount = static_cast<uint32_t>(unique.size());
		const uint32_t toCopy = outCount < capacity ? outCount : capacity;
		for (uint32_t i = 0; i < toCopy; ++i) {
			outItems[i] = unique[i];
		}
		return outCount <= capacity;
	}
	bool PageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept override {
		if (inventory == nullptr || (count > 0 && items == nullptr)) {
			return false;
		}
		std::vector<void*> unique;
		for (const auto& kv : placedCells) {
			if (kv.second != nullptr && std::find(unique.begin(), unique.end(), kv.second) == unique.end()) {
				unique.push_back(kv.second);
			}
		}
		if (unique.size() != count) {
			return false;
		}
		for (uint32_t i = 0; i < count; ++i) {
			if (items[i] == nullptr) {
				return false;
			}
			for (uint32_t j = 0; j < i; ++j) {
				if (items[j] == items[i]) {
					return false;
				}
			}
			if (std::find(unique.begin(), unique.end(), items[i]) == unique.end()) {
				return false;
			}
		}
		return true;
	}
};

struct Fixture {
	FakeUnits         units;
	FakeInventoryGame game;
	FakeInventory     inventory;
	FakePlayer        player {7, &inventory};
	TestHost          host;

	Fixture() {
		units.local = &player;
		units.players.push_back(&player);
		GameData data;
		data.units     = &units;
		data.inventory = &game;
		host.Bind(data);
	}

	TestOwner& Owner(const std::string& id, bool publish = true) {
		auto& owner             = host.AddOwner(id, false);
		owner.context.loadScope = D2RL::LoadScope::Mod;
		if (publish) {
			CHECK(host.Publish(owner));
		}
		return owner;
	}

	const D2RL::InventoryService* Service(const TestOwner& owner) {
		auto* service = host.Get<D2RL::InventoryService>(owner);
		CHECK(service != nullptr);
		return service;
	}

	InventoryProvider& Provider() { return host.Services().Inventory(); }

	uint64_t Register(const TestOwner& owner, const char* logicalId = "page.main") {
		PlayerPageRegistration registration {PlayerPageRegistrationSize, 0, logicalId};
		uint64_t               handle = 0;
		CHECK(Service(owner)->registerPlayerPage(&owner.context, &registration, &handle) == Result::Success);
		CHECK(handle != 0);
		return handle;
	}

	uint64_t LocalPlayer(const TestOwner& owner) {
		D2RL::PlayerHandle handle = 0;
		CHECK(Service(owner)->getLocalPlayer(&owner.context, &handle) == Result::Success);
		return handle;
	}
};

PageRegistrationState StateOf(const D2RL::InventoryService* service, const TestOwner& owner, uint64_t handle) {
	PageRegistrationInfo info {PageRegistrationInfoSize};
	CHECK(service->getRegistrationInfo(&owner.context, handle, &info) == Result::Success);
	return info.state;
}

// Item callback bookkeeping.
struct Visits {
	std::vector<ItemInfo> items;
	uint32_t              stopAfter = 0; // 0 = never
	uint32_t              answer    = 0; // returned after stopAfter is reached
};

IterationAction __cdecl Collect(const D2RL::PluginContext*, const ItemInfo* info, void* userData) noexcept {
	auto* visits = static_cast<Visits*>(userData);
	visits->items.push_back(*info);
	if (visits->stopAfter != 0 && visits->items.size() >= visits->stopAfter) {
		return static_cast<IterationAction>(visits->answer);
	}
	return IterationAction::Continue;
}

IterationAction __cdecl RaiseInCallback(const D2RL::PluginContext*, const ItemInfo*, void*) noexcept {
	RaiseException(0xE0001234, 0, 0, nullptr);
	return IterationAction::Continue;
}

struct PolicyLog {
	int                         calls = 0;
	std::vector<ItemTypeFourCC> types;
	ItemPolicyRequest           last {};
	uint32_t                    answer = static_cast<uint32_t>(ItemPolicyDecision::Reject);
};

ItemPolicyDecision __cdecl RecordPolicy(const D2RL::PluginContext*, const ItemPolicyRequest* request, void* userData) noexcept {
	auto* log = static_cast<PolicyLog*>(userData);
	++log->calls;
	log->last = *request;
	log->types.assign(request->matchingItemTypes, request->matchingItemTypes + request->matchingItemTypeCount);
	return static_cast<ItemPolicyDecision>(log->answer);
}

ItemPolicyDecision __cdecl RaisePolicy(const D2RL::PluginContext*, const ItemPolicyRequest*, void*) noexcept {
	RaiseException(0xE0001235, 0, 0, nullptr);
	return ItemPolicyDecision::Allow;
}

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::Inventory, 1, &table) == D2RL::ServiceQueryResult::Unavailable);

	// Runtime and units alone do not make the service available.
	FakeUnits units;
	GameData  data;
	data.units = &units;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::Inventory, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	FakeInventoryGame game;
	data.units = nullptr;
	data.inventory = &game;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::Inventory, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(QueryReturnsTable) {
	Fixture     f;
	auto&       owner = f.Owner("test.owner");
	const void* table = nullptr;
	CHECK(f.host.Query(owner, D2RL::ServiceId::Inventory, 1, &table) == D2RL::ServiceQueryResult::Success);
	CHECK(f.host.Query(owner, D2RL::ServiceId::Inventory, 2, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
	const auto* service = f.Service(owner);
	CHECK_EQ(service->serviceSize, 112u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->registerPlayerPage && service->unregisterPlayerPage && service->getRegistrationInfo &&
	      service->configurePlayerPage && service->getPlayerPageConfigurationInfo && service->executeLocalPlayerMove &&
	      service->isItemTypeCodeKnown && service->configurePlayerPageItemPolicy && service->configurePlayerPageCharmPolicy &&
	      service->getLocalPlayer && service->getCursorItem && service->getEquippedItem && service->forEachInventoryItem);
}

GAMEDATA_TEST(RegisterValidation) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;

	PlayerPageRegistration registration {PlayerPageRegistrationSize, 0, "page"};
	uint64_t               handle = 99;
	CHECK(service->registerPlayerPage(ctx, &registration, nullptr) == Result::InvalidArgument);
	CHECK(service->registerPlayerPage(ctx, nullptr, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 0u);

	registration.structSize = PlayerPageRegistrationSize - 1;
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	registration.structSize = PlayerPageRegistrationSize;
	registration.logicalId  = nullptr;
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	registration.logicalId = "page";
	registration.flags     = 1;
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::Unsupported);
	registration.flags = 0;

	const std::string tooLong(64, 'a');
	for (const char* bad : {"", "Page", "-page", ".page", "pa ge", "page/x", tooLong.c_str()}) {
		registration.logicalId = bad;
		CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	}

	// Plugin identity: id 1..63 characters, scope Mod or Global.
	owner.context.loadScope = static_cast<D2RL::LoadScope>(0);
	registration.logicalId  = "page";
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	owner.context.loadScope = D2RL::LoadScope::Global;
	owner.context.pluginId  = "";
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	const std::string longId(64, 'p');
	owner.context.pluginId = longId.c_str();
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::InvalidArgument);
	owner.context.pluginId = owner.id.c_str();

	const std::string longest(63, 'z');
	registration.logicalId = longest.c_str();
	CHECK(service->registerPlayerPage(ctx, &registration, &handle) == Result::Success);
	CHECK(handle != 0);

	// Unknown context.
	D2RL::PluginContext stranger = owner.context;
	CHECK(service->registerPlayerPage(&stranger, &registration, &handle) == Result::OwnerInactive);
}

GAMEDATA_TEST(RegisterConflictAndInfo) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner, "my-page_1.x");

	PlayerPageRegistration registration {PlayerPageRegistrationSize, 0, "second"};
	uint64_t               second = 0;
	CHECK(service->registerPlayerPage(&other.context, &registration, &second) == Result::Conflict);
	CHECK(service->registerPlayerPage(&owner.context, &registration, &second) == Result::Conflict);

	PageRegistrationInfo info {};
	CHECK(service->getRegistrationInfo(&owner.context, 0, &info) == Result::InvalidArgument);
	CHECK(service->getRegistrationInfo(&owner.context, handle, nullptr) == Result::InvalidArgument);
	info.structSize = PageRegistrationInfoRequiredSize - 1;
	CHECK(service->getRegistrationInfo(&owner.context, handle, &info) == Result::InvalidArgument);
	info.structSize = PageRegistrationInfoSize;
	CHECK(service->getRegistrationInfo(&owner.context, handle + 1, &info) == Result::NotFound);
	CHECK(service->getRegistrationInfo(&other.context, handle, &info) == Result::OwnerMismatch);

	// A 28-byte struct leaves reserved untouched.
	std::memset(&info, 0xcd, sizeof(info));
	info.structSize = PageRegistrationInfoRequiredSize;
	CHECK(service->getRegistrationInfo(&owner.context, handle, &info) == Result::Success);
	CHECK_EQ(info.structSize, PageRegistrationInfoRequiredSize);
	CHECK_EQ(info.flags, 0u);
	CHECK_EQ(info.handle, handle);
	CHECK_EQ(info.ownerGeneration, owner.key.generation);
	CHECK(info.state == PageRegistrationState::Active);
	CHECK_EQ(info.reserved, 0xcdcdcdcdu);
}

GAMEDATA_TEST(StagedRegistrationActivatesOnPublish) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner", false);
	const auto* service = f.host.Get<D2RL::InventoryService>(owner);
	CHECK(service != nullptr);
	const uint64_t handle = f.Register(owner);
	CHECK(StateOf(service, owner, handle) == PageRegistrationState::Staged);

	// Charm policy is configured while staged only.
	PlayerPageCharmPolicyConfiguration charm {PlayerPageCharmPolicyConfigurationSize, 3, handle,
	                                          PlayerPageCharmPolicy::PlayerPageOnly};
	CHECK(service->configurePlayerPageCharmPolicy(&owner.context, &charm) == Result::Success);
	CHECK(!f.Provider().CharmContainerActive(6)); // not active yet: stock rule
	CHECK(f.Provider().CharmContainerActive(0));

	// A staged page cannot move items: the owner is not published.
	LocalPlayerPageMoveRequest move {LocalPlayerPageMoveRequestSize, 0, LocalPlayerPageMoveKind::CursorToPage, 1, 2};
	CHECK(service->executeLocalPlayerMove(&owner.context, handle, &move) == Result::OwnerInactive);

	CHECK(f.host.Publish(owner));
	CHECK(StateOf(service, owner, handle) == PageRegistrationState::Active);
	CHECK(service->configurePlayerPageCharmPolicy(&owner.context, &charm) == Result::Busy);
	CHECK(f.Provider().CharmContainerActive(6));
	CHECK(!f.Provider().CharmContainerActive(0));
	CHECK_EQ(f.Provider().InactiveCharmTint(), 3u);
}

GAMEDATA_TEST(StagedPageFaultAndUnregister) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner", false);
	const auto* service = f.host.Get<D2RL::InventoryService>(owner);
	const uint64_t handle = f.Register(owner);
	// Faulting needs an active page; a staged one reports Busy.
	CHECK(f.Provider().FaultPage(handle) == Result::Busy);
	CHECK(f.Provider().FaultPage(0) == Result::InvalidArgument);
	CHECK(f.Provider().FaultPage(handle + 5) == Result::NotFound);
	CHECK(service->unregisterPlayerPage(&owner.context, handle) == Result::Success);
	CHECK(f.host.Publish(owner));
}

GAMEDATA_TEST(CharmPolicyValidation) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner", false);
	auto&       other   = f.Owner("test.other", false);
	const auto* service = f.host.Get<D2RL::InventoryService>(owner);
	const uint64_t handle = f.Register(owner);
	const auto*    ctx    = &owner.context;

	PlayerPageCharmPolicyConfiguration charm {PlayerPageCharmPolicyConfigurationSize, 0, handle,
	                                          PlayerPageCharmPolicy::StockInventoryAndPlayerPage};
	CHECK(service->configurePlayerPageCharmPolicy(nullptr, &charm) == Result::InvalidArgument);
	CHECK(service->configurePlayerPageCharmPolicy(ctx, nullptr) == Result::InvalidArgument);
	charm.structSize = PlayerPageCharmPolicyConfigurationRequiredSize - 1;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::InvalidArgument);
	charm.structSize = PlayerPageCharmPolicyConfigurationRequiredSize;
	charm.policy     = PlayerPageCharmPolicy::Unknown;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::InvalidArgument);
	charm.policy = static_cast<PlayerPageCharmPolicy>(4);
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::InvalidArgument);
	charm.policy = PlayerPageCharmPolicy::StockInventoryAndPlayerPage;
	charm.page   = 0;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::InvalidArgument);
	charm.page  = handle;
	charm.flags = 6;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::Unsupported);
	charm.flags = 8;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::Unsupported);
	charm.flags = 5;
	charm.page  = handle + 1;
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::NotFound);
	charm.page = handle;
	CHECK(service->configurePlayerPageCharmPolicy(&other.context, &charm) == Result::OwnerMismatch);
	CHECK(service->configurePlayerPageCharmPolicy(ctx, &charm) == Result::Success);
	CHECK(f.host.Publish(owner));
	CHECK(f.Provider().CharmContainerActive(0));
	CHECK(f.Provider().CharmContainerActive(6));
	CHECK(!f.Provider().CharmContainerActive(3));
	CHECK_EQ(f.Provider().InactiveCharmTint(), 5u);
}

GAMEDATA_TEST(UnregisterPaths) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);

	CHECK(service->unregisterPlayerPage(&owner.context, 0) == Result::InvalidArgument);
	D2RL::PluginContext stranger = owner.context;
	CHECK(service->unregisterPlayerPage(&stranger, handle) == Result::OwnerInactive);
	CHECK(service->unregisterPlayerPage(&owner.context, handle + 1) == Result::NotFound);
	CHECK(service->unregisterPlayerPage(&other.context, handle) == Result::OwnerMismatch);

	// An in-flight page use keeps the page registered.
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 4, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);
	const auto use = f.Provider().AcquirePageUse();
	CHECK_EQ(use.handle, handle);
	CHECK(service->unregisterPlayerPage(&owner.context, handle) == Result::Busy);
	f.Provider().ReleasePageUse(use);

	CHECK(service->unregisterPlayerPage(&owner.context, handle) == Result::Success);
	PageRegistrationInfo info {PageRegistrationInfoSize};
	CHECK(service->getRegistrationInfo(&owner.context, handle, &info) == Result::NotFound);

	// The next registration gets a new handle.
	const uint64_t again = f.Register(other);
	CHECK(again != handle);
}

GAMEDATA_TEST(ConfigureStateMachine) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;
	const uint64_t handle = f.Register(owner);

	PlayerPageConfigurationInfo info {PlayerPageConfigurationInfoSize};
	CHECK(service->getPlayerPageConfigurationInfo(ctx, handle, &info) == Result::Success);
	CHECK(info.state == PageConfigurationState::Reserved);
	CHECK_EQ(info.flags, 0u);
	CHECK_EQ(info.configurationRevision, 0u);

	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 10, 8};
	CHECK(service->configurePlayerPage(ctx, 0, &config) == Result::InvalidArgument);
	CHECK(service->configurePlayerPage(ctx, handle, nullptr) == Result::InvalidArgument);
	config.structSize = PlayerPageConfigurationRequiredSize - 1;
	CHECK(service->configurePlayerPage(ctx, handle, &config) == Result::InvalidArgument);
	config.structSize = PlayerPageConfigurationSize;
	config.flags      = 2;
	CHECK(service->configurePlayerPage(ctx, handle, &config) == Result::Unsupported);
	config.flags = 0;
	CHECK(service->configurePlayerPage(ctx, handle + 1, &config) == Result::NotFound);
	CHECK(service->configurePlayerPage(&other.context, handle, &config) == Result::OwnerMismatch);
	for (auto [w, h] : {std::pair {0u, 4u}, {4u, 0u}, {17u, 4u}, {4u, 17u}}) {
		PlayerPageConfiguration bad {PlayerPageConfigurationSize, 0, w, h};
		CHECK(service->configurePlayerPage(ctx, handle, &bad) == Result::Unsupported);
	}

	// No page use before configuration.
	CHECK_EQ(f.Provider().AcquirePageUse().handle, 0u);
	uint32_t w = 0, h = 0;
	CHECK(!f.Provider().NativeGridDimensions(w, h));

	CHECK(service->configurePlayerPage(ctx, handle, &config) == Result::Success);
	CHECK(service->getPlayerPageConfigurationInfo(ctx, handle, &info) == Result::Success);
	CHECK(info.state == PageConfigurationState::Configured);
	CHECK_EQ(info.flags, PlayerPageConfigurationInfoFlagSaveLoadProtected);
	CHECK_EQ(info.configurationRevision, 1u);
	CHECK_EQ(info.width, 10u);
	CHECK_EQ(info.height, 8u);

	// Same dimensions: no new revision. In-flight use blocks a change.
	CHECK(service->configurePlayerPage(ctx, handle, &config) == Result::Success);
	const auto use = f.Provider().AcquirePageUse();
	CHECK_EQ(use.revision, 1u);
	CHECK_EQ(use.width, 10u);
	PlayerPageConfiguration resized {PlayerPageConfigurationSize, 0, 16, 16};
	CHECK(service->configurePlayerPage(ctx, handle, &resized) == Result::Busy);
	f.Provider().ReleasePageUse(use);
	CHECK(service->configurePlayerPage(ctx, handle, &resized) == Result::Success);
	CHECK(service->getPlayerPageConfigurationInfo(ctx, handle, &info) == Result::Success);
	CHECK_EQ(info.configurationRevision, 2u);

	// Once the native grid used the dimensions, a different size is Busy.
	CHECK(f.Provider().NativeGridDimensions(w, h));
	CHECK_EQ(w, 16u);
	CHECK_EQ(h, 16u);
	CHECK(service->configurePlayerPage(ctx, handle, &config) == Result::Busy);
	CHECK(service->configurePlayerPage(ctx, handle, &resized) == Result::Success);

	// Faulted pages refuse configuration.
	CHECK(f.Provider().FaultPage(handle) == Result::Success);
	CHECK(service->configurePlayerPage(ctx, handle, &resized) == Result::Busy);
	CHECK(service->getPlayerPageConfigurationInfo(ctx, handle, &info) == Result::Success);
	CHECK(info.state == PageConfigurationState::Faulted);
	CHECK_EQ(info.flags, 0u);
}

GAMEDATA_TEST(ConfigurationInfoValidation) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);

	PlayerPageConfigurationInfo info {};
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, 0, &info) == Result::InvalidArgument);
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, handle, nullptr) == Result::InvalidArgument);
	info.structSize = PlayerPageConfigurationInfoRequiredSize - 1;
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, handle, &info) == Result::InvalidArgument);
	info.structSize = PlayerPageConfigurationInfoRequiredSize;
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, handle + 1, &info) == Result::NotFound);
	CHECK(service->getPlayerPageConfigurationInfo(&other.context, handle, &info) == Result::OwnerMismatch);
	D2RL::PluginContext stranger = owner.context;
	CHECK(service->getPlayerPageConfigurationInfo(&stranger, handle, &info) == Result::OwnerInactive);
	info.reserved = 0x55;
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, handle, &info) == Result::Success);
	CHECK_EQ(info.reserved, 0x55u);
	CHECK_EQ(info.handle, handle);
}

GAMEDATA_TEST(LocalMove) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;
	const uint64_t handle = f.Register(owner);

	LocalPlayerPageMoveRequest move {LocalPlayerPageMoveRequestSize, 0, LocalPlayerPageMoveKind::CursorToPage, 3, 4};
	CHECK(service->executeLocalPlayerMove(ctx, 0, &move) == Result::InvalidArgument);
	CHECK(service->executeLocalPlayerMove(ctx, handle, nullptr) == Result::InvalidArgument);
	move.structSize = LocalPlayerPageMoveRequestRequiredSize - 1;
	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::InvalidArgument);
	move.structSize = LocalPlayerPageMoveRequestSize;
	move.flags      = 1;
	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::Unsupported);
	move.flags = 0;
	move.kind  = LocalPlayerPageMoveKind::Unknown;
	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::InvalidArgument);
	move.kind = static_cast<LocalPlayerPageMoveKind>(3);
	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::InvalidArgument);
	move.kind = LocalPlayerPageMoveKind::PageToCursor;
	CHECK(service->executeLocalPlayerMove(ctx, handle + 1, &move) == Result::NotFound);
	CHECK(service->executeLocalPlayerMove(&other.context, handle, &move) == Result::OwnerMismatch);
	CHECK_EQ(f.game.moves, 0);

	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::Success);
	CHECK_EQ(f.game.moves, 1);
	CHECK_EQ(f.game.lastPage, handle);
	CHECK(f.game.lastKind == LocalPlayerPageMoveKind::PageToCursor);
	CHECK_EQ(f.game.lastX, 3u);
	CHECK_EQ(f.game.lastY, 4u);
	f.game.moveResult = Result::PolicyRejected;
	CHECK(service->executeLocalPlayerMove(ctx, handle, &move) == Result::PolicyRejected);
}

GAMEDATA_TEST(ItemTypeCodes) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       staged  = f.Owner("test.staged", false);
	const auto* service = f.Service(owner);
	bool        known   = true;
	CHECK(service->isItemTypeCodeKnown(nullptr, MakeItemTypeFourCC("weap"), &known) == Result::InvalidArgument);
	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("weap"), nullptr) == Result::InvalidArgument);
	CHECK(service->isItemTypeCodeKnown(&staged.context, MakeItemTypeFourCC("weap"), &known) == Result::OwnerInactive);
	CHECK(!known);

	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("swor"), &known) == Result::Success);
	CHECK(known);
	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("swo"), &known) == Result::Success);
	CHECK(!known);

	// No thread requirement.
	f.host.runtime.uiThread   = false;
	f.host.runtime.gameThread = false;
	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("char"), &known) == Result::Success);
	CHECK(known);

	f.game.types.clear();
	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("char"), &known) == Result::Unavailable);
	f.game.tablesMissing = true;
	CHECK(service->isItemTypeCodeKnown(&owner.context, MakeItemTypeFourCC("char"), &known) == Result::Unavailable);
}

GAMEDATA_TEST(ItemPolicyConfiguration) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;
	const uint64_t handle = f.Register(owner);
	PolicyLog      log;

	PlayerPageItemPolicy policy {PlayerPageItemPolicySize, 0, handle, &RecordPolicy, &log};
	CHECK(service->configurePlayerPageItemPolicy(nullptr, &policy) == Result::InvalidArgument);
	CHECK(service->configurePlayerPageItemPolicy(ctx, nullptr) == Result::InvalidArgument);
	policy.structSize = PlayerPageItemPolicyRequiredSize - 1;
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::InvalidArgument);
	policy.structSize = PlayerPageItemPolicySize;
	policy.page       = 0;
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::InvalidArgument);
	policy.page  = handle;
	policy.flags = 1;
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::Unsupported);
	policy.flags = 0;
	policy.page  = handle + 1;
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::NotFound);
	policy.page = handle;
	CHECK(service->configurePlayerPageItemPolicy(&other.context, &policy) == Result::OwnerMismatch);
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::Success);

	FakeItem item;
	item.typeRows = {0, 1};
	auto decision = ItemPolicyDecision::Unknown;
	CHECK(f.Provider().EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::Success);
	CHECK(decision == ItemPolicyDecision::Reject);
	CHECK_EQ(log.calls, 1);

	// A null callback restores allow-all.
	policy.callback = nullptr;
	CHECK(service->configurePlayerPageItemPolicy(ctx, &policy) == Result::Success);
	CHECK(f.Provider().EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::Success);
	CHECK(decision == ItemPolicyDecision::Allow);
	CHECK_EQ(log.calls, 1);
}

GAMEDATA_TEST(ItemPolicyEvaluation) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);
	PolicyLog      log;
	PlayerPageItemPolicy policy {PlayerPageItemPolicySize, 0, handle, &RecordPolicy, &log};
	CHECK(service->configurePlayerPageItemPolicy(&owner.context, &policy) == Result::Success);
	auto& provider = f.Provider();

	FakeItem item;
	item.typeRows = {2, 0};
	auto decision = ItemPolicyDecision::Allow;
	CHECK(provider.EvaluateItemPolicy(0, &item, ItemPlacementReason::LocalMove, &decision) == Result::InvalidArgument);
	CHECK(provider.EvaluateItemPolicy(handle, nullptr, ItemPlacementReason::LocalMove, &decision) == Result::InvalidArgument);
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, nullptr) == Result::InvalidArgument);
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::Unknown, &decision) == Result::InvalidArgument);
	CHECK(decision == ItemPolicyDecision::Unknown);
	CHECK(provider.EvaluateItemPolicy(handle + 1, &item, ItemPlacementReason::LocalMove, &decision) == Result::NotFound);

	log.answer = static_cast<uint32_t>(ItemPolicyDecision::RemoveOnly);
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::SavedItemRestore, &decision) == Result::Success);
	CHECK(decision == ItemPolicyDecision::RemoveOnly);
	CHECK_EQ(log.last.structSize, ItemPolicyRequestSize);
	CHECK_EQ(log.last.page, handle);
	CHECK(log.last.reason == ItemPlacementReason::SavedItemRestore);
	CHECK_EQ(log.types.size(), 2u);
	CHECK(ItemTypeFourCCEquals(log.types[0], MakeItemTypeFourCC("weap")));
	CHECK(ItemTypeFourCCEquals(log.types[1], MakeItemTypeFourCC("char")));

	// No matching types: a null array.
	FakeItem plain;
	CHECK(provider.EvaluateItemPolicy(handle, &plain, ItemPlacementReason::LocalMove, &decision) == Result::Success);
	CHECK_EQ(log.last.matchingItemTypeCount, 0u);
	CHECK(log.last.matchingItemTypes == nullptr);

	// Not an item the policy applies to; missing tables.
	plain.policy = false;
	CHECK(provider.EvaluateItemPolicy(handle, &plain, ItemPlacementReason::LocalMove, &decision) == Result::InvalidArgument);
	f.game.tablesMissing = true;
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::Unavailable);
	f.game.tablesMissing = false;

	// Invalid decisions and structured exceptions fail closed.
	for (uint32_t bad : {0u, 4u, 0xffffffffu}) {
		log.answer = bad;
		CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::CallbackFault);
		CHECK(decision == ItemPolicyDecision::Unknown);
	}
	policy.callback = &RaisePolicy;
	CHECK(service->configurePlayerPageItemPolicy(&owner.context, &policy) == Result::Success);
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::CallbackFault);

	// A quiesced owner closes the page.
	f.host.Quiesce(owner);
	CHECK(provider.EvaluateItemPolicy(handle, &item, ItemPlacementReason::LocalMove, &decision) == Result::Busy);
	CHECK(service->configurePlayerPageItemPolicy(&owner.context, &policy) == Result::OwnerInactive);
}

GAMEDATA_TEST(LocalPlayer) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       staged  = f.Owner("test.staged", false);
	const auto* service = f.Service(owner);
	D2RL::PlayerHandle player = 5;
	CHECK(service->getLocalPlayer(&owner.context, nullptr) == Result::InvalidArgument);
	CHECK(service->getLocalPlayer(nullptr, &player) == Result::InvalidArgument);
	CHECK_EQ(player, 0u);
	CHECK(service->getLocalPlayer(&staged.context, &player) == Result::OwnerInactive);

	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Success);
	CHECK(player != 0);
	D2RL::PlayerHandle again = 0;
	CHECK(service->getLocalPlayer(&owner.context, &again) == Result::Success);
	CHECK_EQ(again, player);

	// No session or no local unit: Unavailable on the UI thread, Busy when the
	// caller is also inside a scheduled game-thread callback.
	f.host.runtime.sessionToken = 0;
	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Busy);
	f.host.runtime.gameThread = false;
	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Unavailable);
	f.host.runtime.sessionToken = 1;
	f.units.local               = nullptr;
	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Unavailable);
	f.units.local             = &f.player;
	f.host.runtime.gameThread = true;

	// Off the UI thread: a scheduled game callback is Busy, any other thread too.
	f.host.runtime.uiThread = false;
	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Busy);
	f.host.runtime.gameThread = false;
	CHECK(service->getLocalPlayer(&owner.context, &player) == Result::Busy);
}

GAMEDATA_TEST(CursorAndEquippedItems) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;
	const D2RL::PlayerHandle player = f.LocalPlayer(owner);
	const D2RL::PlayerHandle theirs = f.LocalPlayer(other);

	FakeItem cursor;
	cursor.identity = {100, 1, 2, 0};
	FakeItem helm;
	helm.identity = {101, 3, 4, 0};

	D2RL::ItemHandle item = 9;
	CHECK(service->getCursorItem(ctx, player, nullptr) == Result::InvalidArgument);
	CHECK(service->getCursorItem(nullptr, player, &item) == Result::InvalidArgument);
	CHECK_EQ(item, 0u);
	CHECK(service->getCursorItem(ctx, 0, &item) == Result::InvalidArgument);
	CHECK(service->getCursorItem(ctx, 12345, &item) == Result::StaleHandle);
	CHECK(service->getCursorItem(ctx, theirs, &item) == Result::OwnerMismatch);
	CHECK(service->getCursorItem(ctx, player, &item) == Result::NotFound);

	f.inventory.cursor = &cursor;
	CHECK(service->getCursorItem(ctx, player, &item) == Result::Success);
	CHECK(item != 0);
	cursor.identity.unitId = 0; // identity unreadable
	CHECK(service->getCursorItem(ctx, player, &item) == Result::Unavailable);

	CHECK(service->getEquippedItem(ctx, player, 1, nullptr) == Result::InvalidArgument);
	CHECK(service->getEquippedItem(ctx, player, 0x100, &item) == Result::InvalidArgument);
	CHECK(service->getEquippedItem(ctx, player, -1, &item) == Result::InvalidArgument);
	CHECK(service->getEquippedItem(nullptr, player, 1, &item) == Result::InvalidArgument);
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::NotFound);
	f.inventory.equipped[1] = &helm;
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::Success);
	CHECK(item != 0);

	// Player unit gone; inventory gone; wrong thread; new session.
	f.player.inventory = nullptr;
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::Unavailable);
	f.player.inventory = &f.inventory;
	f.units.players.clear();
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::StaleHandle);
	f.units.players.push_back(&f.player);
	f.host.runtime.uiThread      = false;
	f.host.runtime.scheduledGame = nullptr;
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::Busy);
	CHECK(service->getCursorItem(ctx, player, &item) == Result::Busy);
	f.host.runtime.scheduledGame = &f;
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::Success);
	f.host.runtime.sessionToken = 2;
	CHECK(service->getEquippedItem(ctx, player, 1, &item) == Result::StaleHandle);
}

GAMEDATA_TEST(ForEachInventoryItem) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const auto* ctx     = &owner.context;
	const D2RL::PlayerHandle player = f.LocalPlayer(owner);

	FakeItem a, b, c, cursor;
	a.identity      = {1, 10, 11, 0};
	b.identity      = {2, 20, 21, 0};
	c.identity      = {3, 30, 31, 0};
	cursor.identity = {4, 40, 41, 0};
	b.container      = ItemContainer::Cube;
	c.container      = ItemContainer::Belt;
	cursor.container = ItemContainer::Cursor;
	a.next = &b;
	b.next = &c;
	f.inventory.first  = &a;
	f.inventory.cursor = &cursor;

	Visits visits;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, nullptr, &visits) == Result::InvalidArgument);
	ItemFilter filter {ItemFilterSize - 1, 0, 0xffffffff, 0};
	CHECK(service->forEachInventoryItem(ctx, player, &filter, &Collect, &visits) == Result::InvalidArgument);
	filter = {ItemFilterSize, 1, 0xffffffff, 0};
	CHECK(service->forEachInventoryItem(ctx, player, &filter, &Collect, &visits) == Result::Unsupported);
	filter = {ItemFilterSize, 0, 0xffffffff, 1};
	CHECK(service->forEachInventoryItem(ctx, player, &filter, &Collect, &visits) == Result::Unsupported);
	CHECK(service->forEachInventoryItem(nullptr, player, nullptr, &Collect, &visits) == Result::InvalidArgument);
	CHECK(service->forEachInventoryItem(ctx, 0, nullptr, &Collect, &visits) == Result::InvalidArgument);
	CHECK(visits.items.empty());

	// Stored items in order, the cursor item last.
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 4u);
	CHECK_EQ(visits.items[0].runtimeId, 1u);
	CHECK_EQ(visits.items[1].runtimeId, 2u);
	CHECK_EQ(visits.items[2].runtimeId, 3u);
	CHECK_EQ(visits.items[3].runtimeId, 4u);
	CHECK_EQ(visits.items[0].structSize, D2RL::Items::ItemInfoSize);
	CHECK_EQ(visits.items[0].sharedStashPage, 0xffffffffu);
	CHECK(visits.items[0].handle != 0 && visits.items[0].handle != visits.items[1].handle);
	CHECK(visits.items[3].container == ItemContainer::Cursor);

	// The container mask filters.
	visits = {};
	filter = {ItemFilterSize, 0, D2RL::Items::ContainerBit(ItemContainer::Cube) | D2RL::Items::ContainerBit(ItemContainer::Cursor), 0};
	CHECK(service->forEachInventoryItem(ctx, player, &filter, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 2u);
	CHECK_EQ(visits.items[0].runtimeId, 2u);
	CHECK_EQ(visits.items[1].runtimeId, 4u);

	// Stop ends the walk; the cursor item is not visited.
	visits           = {};
	visits.stopAfter = 2;
	visits.answer    = static_cast<uint32_t>(IterationAction::Stop);
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 2u);

	// A cursor item already in the list is not visited twice.
	visits             = {};
	f.inventory.cursor = &b;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 3u);
	f.inventory.cursor = &cursor;

	// Broken lists: a cycle and a non-item unit.
	c.next = &a;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Unavailable);
	c.next   = nullptr;
	b.isItem = false;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Unavailable);
	b.isItem = true;

	// An item without a readable identity gets no handle.
	visits     = {};
	a.identity.unitId = 0;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Unavailable);
	CHECK(visits.items.empty());
	a.identity.unitId = 1;

	// Thread and owner gates.
	f.host.runtime.uiThread   = false;
	f.host.runtime.gameThread = false;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Busy);
	f.host.runtime.gameThread = true;
	CHECK(service->forEachInventoryItem(ctx, player, nullptr, &Collect, &visits) == Result::Success);
}

GAMEDATA_TEST(ForEachSharedStash) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const D2RL::PlayerHandle player = f.LocalPlayer(owner);

	FakeItem stored, tab0, tab1;
	stored.identity = {1, 1, 1, 0};
	tab0.identity   = {2, 2, 2, 0};
	tab1.identity   = {3, 3, 3, 0};
	tab0.container  = ItemContainer::SharedStash;
	tab1.container  = ItemContainer::SharedStash;
	f.inventory.first = &stored;
	FakeInventory stash0, stash1;
	stash0.first = &tab0;
	stash1.first = &tab1;
	FakePlayer body0 {200, &stash0, true};
	FakePlayer body1 {201, &stash1, true};
	FakePlayer plain {202, &stash1, false};
	f.units.players.push_back(&body0);
	f.units.players.push_back(&body1);
	f.units.players.push_back(&plain);
	// Tab 202 lacks the sharedstash state and tab 203 has no body; both are skipped.
	f.game.stash = {{200, 0}, {202, 5}, {203, 6}, {201, 1}};

	Visits visits;
	CHECK(service->forEachInventoryItem(&owner.context, player, nullptr, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 3u);
	CHECK_EQ(visits.items[1].sharedStashPage, 0u);
	CHECK_EQ(visits.items[2].sharedStashPage, 1u);

	// Without the SharedStash bit the tabs are not walked.
	visits = {};
	ItemFilter filter {ItemFilterSize, 0, D2RL::Items::ContainerBit(ItemContainer::Inventory), 0};
	CHECK(service->forEachInventoryItem(&owner.context, player, &filter, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 1u);

	// Stopping inside the first tab skips the second.
	visits           = {};
	visits.stopAfter = 2;
	visits.answer    = static_cast<uint32_t>(IterationAction::Stop);
	CHECK(service->forEachInventoryItem(&owner.context, player, nullptr, &Collect, &visits) == Result::Success);
	CHECK_EQ(visits.items.size(), 2u);

	// A failing tab listing is reported.
	visits             = {};
	f.game.stashResult = Result::Unavailable;
	CHECK(service->forEachInventoryItem(&owner.context, player, nullptr, &Collect, &visits) == Result::Unavailable);
	CHECK_EQ(visits.items.size(), 1u);
}

GAMEDATA_TEST(ForEachCallbackFaults) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const D2RL::PlayerHandle player = f.LocalPlayer(owner);
	FakeItem a, b;
	a.identity = {1, 1, 1, 0};
	b.identity = {2, 2, 2, 0};
	a.next     = &b;
	f.inventory.first = &a;

	Visits visits;
	visits.stopAfter = 1;
	visits.answer    = 7;
	CHECK(service->forEachInventoryItem(&owner.context, player, nullptr, &Collect, &visits) == Result::CallbackFault);
	CHECK_EQ(visits.items.size(), 1u);
	CHECK(f.host.log.Contains("An inventory item callback returned an invalid result."));

	// The fault quiesced test.owner and released its handles, so the next
	// fault runs on another owner.
	auto&                    second       = f.Owner("test.second");
	const auto*              secondTable  = f.Service(second);
	const D2RL::PlayerHandle secondPlayer = f.LocalPlayer(second);
	CHECK(secondTable->forEachInventoryItem(&second.context, secondPlayer, nullptr, &RaiseInCallback, nullptr) ==
	      Result::CallbackFault);
	CHECK(f.host.log.Contains("An inventory item callback raised a structured exception."));
	CHECK(f.host.log.Contains("Plugin callback failed"));
}

GAMEDATA_TEST(OwnerQuiesceClosesPage) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 4, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);
	const D2RL::PlayerHandle player = f.LocalPlayer(owner);
	CHECK(f.host.Services().Handles().Count() == 1);

	f.host.Quiesce(owner);
	CHECK(f.host.Services().Handles().Count() == 0);
	CHECK(StateOf(service, owner, handle) == PageRegistrationState::Closing);
	PlayerPageConfigurationInfo info {PlayerPageConfigurationInfoSize};
	CHECK(service->getPlayerPageConfigurationInfo(&owner.context, handle, &info) == Result::Success);
	CHECK(info.state == PageConfigurationState::Closing);
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::OwnerInactive);
	CHECK_EQ(f.Provider().AcquirePageUse().handle, 0u);
	(void)player;
}

GAMEDATA_TEST(OwnerFinalizeReleasesPage) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	auto&       next    = f.Owner("test.next");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 4, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);
	uint32_t w = 0, h = 0;
	CHECK(f.Provider().NativeGridDimensions(w, h));
	(void)f.LocalPlayer(owner);
	(void)f.LocalPlayer(next);
	CHECK(f.host.Services().Handles().Count() == 2);

	f.host.Unload(owner);
	CHECK(f.host.Services().Handles().Count() == 1);
	const uint64_t second = f.Register(next, "other");
	CHECK(second != handle);
	// The backend was reset: a different size is accepted again.
	PlayerPageConfiguration bigger {PlayerPageConfigurationSize, 0, 9, 9};
	CHECK(service->configurePlayerPage(&next.context, second, &bigger) == Result::Success);
}

// The Panel service's page lookups.
GAMEDATA_TEST(PanelPageLookups) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner", false);
	auto&       other   = f.Owner("test.other");
	const auto* service = f.Service(owner);
	auto&       pages   = f.Provider();
	InventoryProvider::ResolvedPage page;

	CHECK(pages.CheckPageOwner(owner.key, 0) == Result::InvalidArgument);
	CHECK(pages.CheckPageOwner(owner.key, 1) == Result::NotFound);
	CHECK(pages.ResolvePage(owner.key, 1, page) == Result::NotFound);
	const uint64_t handle = f.Register(owner);
	CHECK(pages.CheckPageOwner(owner.key, handle + 1) == Result::NotFound);
	CHECK(pages.CheckPageOwner(other.key, handle) == Result::OwnerMismatch);
	CHECK(pages.CheckPageOwner(owner.key, handle) == Result::Success);
	// Staged: the resolve wants an active page.
	CHECK(pages.ResolvePage(owner.key, handle, page) == Result::Busy);
	CHECK(pages.ResolvePage(other.key, handle, page) == Result::OwnerMismatch);

	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 4, 3};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);
	CHECK(f.host.Publish(owner));
	CHECK(pages.CheckPageOwner(owner.key, handle) == Result::Busy);

	// No local player: the grid check answers Unavailable.
	CHECK(pages.ResolvePage(owner.key, handle, page) == Result::Unavailable);
	CHECK(page.player == nullptr);
	f.game.localPlayer = &f.player;
	f.game.gridResult  = Result::Unsupported;
	CHECK(pages.ResolvePage(owner.key, handle, page) == Result::Unsupported);
	f.game.gridResult = Result::Success;
	CHECK(pages.ResolvePage(owner.key, handle, page) == Result::Success);
	CHECK(page.player == &f.player);
	CHECK_EQ(page.width, 4u);
	CHECK_EQ(page.height, 3u);
	CHECK(f.game.gridPlayer == &f.player);
	CHECK_EQ(f.game.gridWidth, 4u);
	CHECK_EQ(f.game.gridHeight, 3u);
	// Every use was released: a resize is accepted.
	PlayerPageConfiguration resized {PlayerPageConfigurationSize, 0, 5, 5};
	CHECK(service->configurePlayerPage(&owner.context, handle, &resized) == Result::Success);

	// A faulted page has no valid use.
	CHECK(pages.FaultPage(handle) == Result::Success);
	CHECK(pages.ResolvePage(owner.key, handle, page) == Result::Unavailable);
}

// on page uses.
GAMEDATA_TEST(PageUseValidity) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner");
	const auto* service = f.Service(owner);
	const uint64_t handle = f.Register(owner);
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 4, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);
	auto& pages = f.Provider();
	const auto use = pages.AcquirePageUse();
	CHECK(pages.PageUseValid(use));
	auto stale     = use;
	stale.revision = use.revision + 1;
	CHECK(!pages.PageUseValid(stale));
	CHECK(!pages.PageUseValid({}));
	// A zero use or another handle's use does not end this one.
	pages.ReleasePageUse({});
	auto foreign   = use;
	foreign.handle = handle + 1;
	pages.ReleasePageUse(foreign);
	PlayerPageConfiguration resized {PlayerPageConfigurationSize, 0, 6, 6};
	CHECK(service->configurePlayerPage(&owner.context, handle, &resized) == Result::Busy);
	pages.ReleasePageUse(use);
	CHECK(service->configurePlayerPage(&owner.context, handle, &resized) == Result::Success);
	CHECK(!pages.PageUseValid(use));
}

GAMEDATA_TEST(SavedPageLoadWithoutProvider) {
	Fixture f;
	auto&   pages = f.Provider();
	CHECK(pages.SavedPageLoadBegin(nullptr, &f.player) == nullptr);
	uint32_t w = 99, h = 99;
	CHECK(!pages.NativeGridDimensions(w, h));
	CHECK(!pages.SavedPageLoadEnd(nullptr, true));
}

GAMEDATA_TEST(SavedPageLoadAndPlacement) {
	Fixture        f;
	auto&          owner   = f.Owner("test.owner");
	const auto*    service = f.Service(owner);
	const uint64_t handle  = f.Register(owner);
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 10, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);

	// Charselect safety: LocalPlayer() is null and caller is not on UI thread.
	f.units.local         = nullptr;
	f.game.localPlayer    = nullptr;
	f.host.runtime.uiThread = false;

	auto&    pages = f.Provider();
	uint32_t w = 0, h = 0;
	CHECK(pages.NativeGridDimensions(w, h));
	CHECK_EQ(w, 10u);
	CHECK_EQ(h, 4u);

	PolicyLog            policyLog;
	PlayerPageItemPolicy policy {PlayerPageItemPolicySize, 0, handle, &RecordPolicy, &policyLog};
	CHECK(service->configurePlayerPageItemPolicy(&owner.context, &policy) == Result::Success);

	// Allow and RemoveOnly both succeed and place items.
	void* token = pages.SavedPageLoadBegin(nullptr, &f.player);
	CHECK(token != nullptr);
	FakeItem itemAllow;
	itemAllow.page   = 6;
	itemAllow.x      = 0;
	itemAllow.y      = 0;
	itemAllow.width  = 2;
	itemAllow.height = 2;
	itemAllow.typeRows = {2};
	void* ptrAllow   = &itemAllow;
	policyLog.answer = static_cast<uint32_t>(ItemPolicyDecision::Allow);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrAllow, nullptr), 1);
	CHECK(policyLog.last.reason == ItemPlacementReason::SavedItemRestore);

	FakeItem itemRemoveOnly;
	itemRemoveOnly.page   = 6;
	itemRemoveOnly.x      = 2;
	itemRemoveOnly.y      = 0;
	itemRemoveOnly.width  = 1;
	itemRemoveOnly.height = 2;
	void* ptrRemove       = &itemRemoveOnly;
	policyLog.answer      = static_cast<uint32_t>(ItemPolicyDecision::RemoveOnly);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrRemove, nullptr), 1);
	CHECK_EQ(f.game.placedCount, 2);
	CHECK(pages.SavedPageLoadEnd(token, true));

	// Reject policy fails placement and faults the load scope.
	token = pages.SavedPageLoadBegin(nullptr, &f.player);
	CHECK(token != nullptr);
	FakeItem itemReject;
	itemReject.page   = 6;
	itemReject.x      = 5;
	itemReject.y      = 0;
	void* ptrReject   = &itemReject;
	policyLog.answer  = static_cast<uint32_t>(ItemPolicyDecision::Reject);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrReject, nullptr), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	// Out-of-bounds and overlapping cells fail closed.
	policyLog.answer = static_cast<uint32_t>(ItemPolicyDecision::Allow);
	token            = pages.SavedPageLoadBegin(nullptr, &f.player);
	FakeItem oob;
	oob.page   = 6;
	oob.x      = 9;
	oob.y      = 0;
	oob.width  = 2;
	oob.height = 1;
	void* ptrOob = &oob;
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrOob, nullptr), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	token = pages.SavedPageLoadBegin(nullptr, &f.player);
	FakeItem overlap;
	overlap.page   = 6;
	overlap.x      = 1;
	overlap.y      = 1;
	overlap.width  = 1;
	overlap.height = 1;
	void* ptrOverlap = &overlap;
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrOverlap, nullptr), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	// Null player, null inventory, null item, and non-null parentSlot fail closed without crashing.
	token = pages.SavedPageLoadBegin(nullptr, nullptr);
	CHECK(token != nullptr);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, nullptr, &ptrAllow, nullptr), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	FakePlayer noInv {8, nullptr};
	token = pages.SavedPageLoadBegin(nullptr, &noInv);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &noInv, &ptrAllow, nullptr), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	token = pages.SavedPageLoadBegin(nullptr, &f.player);
	void* nullItem = nullptr;
	void* parent   = &itemAllow;
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, nullptr, nullptr), 0);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &nullItem, nullptr), 0);
	CHECK_EQ(pages.SavedPagePlace(token, nullptr, &f.player, &ptrAllow, &parent), 0);
	CHECK(!pages.SavedPageLoadEnd(token, true));

	// Provider quiesce mid-load fails SavedPageLoadEnd and releases page use cleanly.
	token = pages.SavedPageLoadBegin(nullptr, &f.player);
	CHECK(token != nullptr);
	f.Provider().QuiesceOwner(owner.key);
	CHECK(!pages.SavedPageLoadEnd(token, true));
}

GAMEDATA_TEST(ResolvePageByOwnerTokenAndCheckInventoryPage) {
	Fixture     f;
	auto&       owner   = f.Owner("test.owner", false);
	const auto* service = f.Service(owner);
	auto&       pages   = f.Provider();

	const uint64_t handle = f.Register(owner);
	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 10, 6};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);

	f.game.localPlayer = &f.player;
	InventoryProvider::ResolvedPage resolved {};
	// Staged page is Busy; CheckInventoryPage returns false until published.
	CHECK(pages.ResolvePageByOwnerToken(owner.key.generation, handle, resolved) == Result::Busy);
	CHECK(!pages.CheckInventoryPage(&f.player));

	CHECK(f.host.Publish(owner));
	CHECK(pages.ResolvePageByOwnerToken(owner.key.generation, InvalidHandle, resolved) == Result::InvalidArgument);
	CHECK(pages.ResolvePageByOwnerToken(owner.key.generation, handle + 1, resolved) == Result::NotFound);
	CHECK(pages.ResolvePageByOwnerToken(owner.key.generation + 1, handle, resolved) == Result::OwnerMismatch);
	CHECK(pages.ResolvePageByOwnerToken(owner.key.generation, handle, resolved) == Result::Success);
	CHECK(resolved.player == &f.player);
	CHECK_EQ(resolved.width, 10u);
	CHECK_EQ(resolved.height, 6u);

	// CheckInventoryPage matches only the local player when an active configured page exists.
	FakePlayer otherPlayer {99, nullptr};
	CHECK(!pages.CheckInventoryPage(nullptr));
	CHECK(!pages.CheckInventoryPage(&otherPlayer));
	CHECK(pages.CheckInventoryPage(&f.player));
}

GAMEDATA_TEST(CompatEnumMappingsForTintAndPolicy) {
	// SDK PlayerPageInactiveCharmTint -> items.cpp highlight index (Default -> Yellow = 3).
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::Default)), 3u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::Red)), 0u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::Green)), 1u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::Blue)), 2u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::Yellow)), 3u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(static_cast<uint32_t>(PlayerPageInactiveCharmTint::PaleRed)), 4u);
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(99u), 3u);

	// Compat MoveKind -> SDK LocalPlayerPageMoveKind.
	CHECK(InventoryProvider::FromCompatMoveKind(0u) == LocalPlayerPageMoveKind::PageToCursor);
	CHECK(InventoryProvider::FromCompatMoveKind(1u) == LocalPlayerPageMoveKind::CursorToPage);
	CHECK(InventoryProvider::FromCompatMoveKind(2u) == LocalPlayerPageMoveKind::Unknown);

	// Compat policy reason & decision mappings.
	CHECK(InventoryProvider::FromCompatPolicyReason(0u) == ItemPlacementReason::LocalMove);
	CHECK(InventoryProvider::FromCompatPolicyReason(1u) == ItemPlacementReason::SavedItemRestore);
	CHECK(InventoryProvider::FromCompatPolicyReason(2u) == ItemPlacementReason::Unknown);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(ItemPolicyDecision::Allow), 0u);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(ItemPolicyDecision::Reject), 1u);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(ItemPolicyDecision::RemoveOnly), 1u);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(ItemPolicyDecision::Unknown), 1u);

	// End-to-end EvaluateItemPolicy + compat mapping on a configured active page.
	Fixture        f;
	auto&          owner   = f.Owner("test.owner", false);
	const auto*    service = f.Service(owner);
	const uint64_t handle  = f.Register(owner);
	PlayerPageCharmPolicyConfiguration charmCfg {
		PlayerPageCharmPolicyConfigurationSize,
		static_cast<uint32_t>(PlayerPageInactiveCharmTint::PaleRed),
		handle,
		PlayerPageCharmPolicy::PlayerPageOnly,
	};
	CHECK(service->configurePlayerPageCharmPolicy(&owner.context, &charmCfg) == Result::Success);
	CHECK(f.host.Publish(owner));
	CHECK_EQ(InventoryProvider::CompatInactiveCharmTint(f.Provider().InactiveCharmTint()), 4u);
	CHECK(f.Provider().CharmContainerActive(6));
	CHECK(!f.Provider().CharmContainerActive(0));

	PolicyLog            policyLog;
	PlayerPageItemPolicy policy {PlayerPageItemPolicySize, 0, handle, &RecordPolicy, &policyLog};
	CHECK(service->configurePlayerPageItemPolicy(&owner.context, &policy) == Result::Success);
	FakeItem item;
	item.typeRows = {2};
	ItemPolicyDecision decision = ItemPolicyDecision::Unknown;
	policyLog.answer = static_cast<uint32_t>(ItemPolicyDecision::Allow);
	CHECK(f.Provider().EvaluateItemPolicy(handle, &item, InventoryProvider::FromCompatPolicyReason(0u), &decision) == Result::Success);
	CHECK(policyLog.last.reason == ItemPlacementReason::LocalMove);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(decision), 0u);

	policyLog.answer = static_cast<uint32_t>(ItemPolicyDecision::RemoveOnly);
	CHECK(f.Provider().EvaluateItemPolicy(handle, &item, InventoryProvider::FromCompatPolicyReason(0u), &decision) == Result::Success);
	CHECK_EQ(InventoryProvider::ToCompatPolicyDecision(decision), 1u);
}

GAMEDATA_TEST(PageUseCellAndSnapshotBridges) {
	Fixture        f;
	auto&          owner   = f.Owner("test.owner");
	const auto*    service = f.Service(owner);
	auto&          pages   = f.Provider();
	const uint64_t handle  = f.Register(owner);

	// Unconfigured page yields empty PageUse.
	InventoryProvider::PageUse empty = pages.AcquirePageUse();
	CHECK_EQ(empty.handle, 0u);
	CHECK(!pages.PageUseValid(empty));

	PlayerPageConfiguration config {PlayerPageConfigurationSize, 0, 8, 4};
	CHECK(service->configurePlayerPage(&owner.context, handle, &config) == Result::Success);

	InventoryProvider::PageUse use = pages.AcquirePageUse();
	CHECK_EQ(use.handle, handle);
	CHECK_EQ(use.width, 8u);
	CHECK_EQ(use.height, 4u);
	CHECK(pages.PageUseValid(use));

	FakeItem itemA;
	FakeItem itemB;
	// Place itemA at (2, 1) size 2x2 and itemB at (5, 0) size 1x2.
	CHECK(f.game.PlaceSavedCustomPageItem(&f.inventory, &itemA, 8, 4, 2, 1, 2, 2));
	CHECK(f.game.PlaceSavedCustomPageItem(&f.inventory, &itemB, 8, 4, 5, 0, 1, 2));

	int32_t cx = -1, cy = -1;
	CHECK(pages.PageCellOf(&itemA, use, cx, cy));
	CHECK_EQ(cx, 2);
	CHECK_EQ(cy, 1);
	CHECK(pages.PageCellOf(&itemB, use, cx, cy));
	CHECK_EQ(cx, 5);
	CHECK_EQ(cy, 0);
	FakeItem missing;
	CHECK(!pages.PageCellOf(&missing, use, cx, cy));

	// Buffer too small writes total count and returns false while filling up to capacity.
	void*    smallBuf[1] {};
	uint32_t count = 0;
	CHECK(!pages.PageSnapshot(&f.inventory, use, smallBuf, 1, count));
	CHECK_EQ(count, 2u);
	CHECK(smallBuf[0] == &itemB);

	// Full snapshot succeeds and passes consistency check.
	void* fullBuf[4] {};
	CHECK(pages.PageSnapshot(&f.inventory, use, fullBuf, 4, count));
	CHECK_EQ(count, 2u);
	CHECK(pages.PageSnapshotConsistent(&f.inventory, fullBuf, count));

	// Inconsistent snapshots fail closed.
	void* dupBuf[2] {&itemA, &itemA};
	CHECK(!pages.PageSnapshotConsistent(&f.inventory, dupBuf, 2));
	CHECK(!pages.PageSnapshotConsistent(&f.inventory, fullBuf, 1));
	CHECK(!pages.PageSnapshotConsistent(nullptr, fullBuf, count));

	pages.ReleasePageUse(use);
	pages.QuiesceOwner(owner.key);
	CHECK(!pages.PageUseValid(use));
	CHECK(!pages.PageCellOf(&itemA, use, cx, cy));
	CHECK(!pages.PageSnapshot(&f.inventory, use, fullBuf, 4, count));
}

GAMEDATA_TEST(FailClosedLocalAndStockPageMoves) {
	Fixture        f;
	auto&          owner   = f.Owner("test.owner", false);
	auto&          pages   = f.Provider();
	const uint64_t handle  = f.Register(owner);

	// Staged (not active) fails with Busy.
	CHECK(pages.LocalPageMove(owner.key.generation, handle, LocalPlayerPageMoveKind::PageToCursor, 0, 0) == Result::Busy);
	CHECK(pages.MovePageToStock(owner.key.generation, handle, 0, 0) == Result::Busy);
	CHECK(pages.MoveStockToPage(owner.key.generation, handle, 0, 0) == Result::Busy);

	CHECK(f.host.Publish(owner));
	// Invalid arguments and owner mismatches fail closed.
	CHECK(pages.LocalPageMove(owner.key.generation, InvalidHandle, LocalPlayerPageMoveKind::PageToCursor, 0, 0) == Result::InvalidArgument);
	CHECK(pages.LocalPageMove(owner.key.generation, handle, LocalPlayerPageMoveKind::Unknown, 0, 0) == Result::InvalidArgument);
	CHECK(pages.MovePageToStock(owner.key.generation, handle, -1, 0) == Result::InvalidArgument);
	CHECK(pages.MoveStockToPage(owner.key.generation, handle, 0, -1) == Result::InvalidArgument);
	CHECK(pages.LocalPageMove(owner.key.generation + 1, handle, LocalPlayerPageMoveKind::PageToCursor, 0, 0) == Result::OwnerMismatch);
	CHECK(pages.MovePageToStock(owner.key.generation + 1, handle, 0, 0) == Result::OwnerMismatch);
	CHECK(pages.MoveStockToPage(owner.key.generation + 1, handle, 0, 0) == Result::OwnerMismatch);

	// Unbound / unsupported game hooks fail closed with Unsupported.
	f.game.moveResult = Result::Unsupported;
	CHECK(pages.LocalPageMove(owner.key.generation, handle, InventoryProvider::FromCompatMoveKind(0u), 1, 2) == Result::Unsupported);
	CHECK(f.game.lastKind == LocalPlayerPageMoveKind::PageToCursor);
	CHECK_EQ(f.game.lastX, 1u);
	CHECK_EQ(f.game.lastY, 2u);
	CHECK(pages.MovePageToStock(owner.key.generation, handle, 1, 2) == Result::Unsupported);
	CHECK(pages.MoveStockToPage(owner.key.generation, handle, 1, 2) == Result::Unsupported);
	CHECK(f.game.InventoryGame::ExecuteMovePageToStock(handle, 1, 2) == Result::Unsupported);
	CHECK(f.game.InventoryGame::ExecuteMoveStockToPage(handle, 1, 2) == Result::Unsupported);
}

GAMEDATA_TEST(ForwardLocalAndStockPageMoves) {
	Fixture        f;
	auto&          owner   = f.Owner("test.owner");
	auto&          pages   = f.Provider();
	const auto*    service = f.Service(owner);
	const uint64_t handle  = f.Register(owner);

	const Result results[] {
		Result::Success,
		Result::Conflict,
		Result::NotFound,
		Result::PolicyRejected,
		Result::CallbackFault,
		Result::Busy,
		Result::Unavailable,
	};

	int expectedLocalMoves       = 0;
	int expectedPageToStockMoves = 0;
	int expectedStockToPageMoves = 0;

	for (size_t i = 0; i < std::size(results); ++i) {
		const Result                  expected = results[i];
		const LocalPlayerPageMoveKind kind     = (i % 2 == 0) ? LocalPlayerPageMoveKind::PageToCursor : LocalPlayerPageMoveKind::CursorToPage;
		const uint32_t                lx       = 1u + static_cast<uint32_t>(i);
		const uint32_t                ly       = 2u + static_cast<uint32_t>(i);

		f.game.moveResult = expected;
		CHECK(pages.LocalPageMove(owner.key.generation, handle, kind, lx, ly) == expected);
		CHECK_EQ(f.game.moves, ++expectedLocalMoves);
		CHECK_EQ(f.game.lastPage, handle);
		CHECK(f.game.lastKind == kind);
		CHECK_EQ(f.game.lastX, lx);
		CHECK_EQ(f.game.lastY, ly);

		const int32_t px = 3 + static_cast<int32_t>(i);
		const int32_t py = 4 + static_cast<int32_t>(i);
		f.game.pageToStockResult = expected;
		CHECK(pages.MovePageToStock(owner.key.generation, handle, px, py) == expected);
		CHECK_EQ(f.game.pageToStockMoves, ++expectedPageToStockMoves);
		CHECK_EQ(f.game.lastPageToStockPage, handle);
		CHECK_EQ(f.game.lastPageToStockX, px);
		CHECK_EQ(f.game.lastPageToStockY, py);

		const int32_t sx = 5 + static_cast<int32_t>(i);
		const int32_t sy = 6 + static_cast<int32_t>(i);
		f.game.stockToPageResult = expected;
		CHECK(pages.MoveStockToPage(owner.key.generation, handle, sx, sy) == expected);
		CHECK_EQ(f.game.stockToPageMoves, ++expectedStockToPageMoves);
		CHECK_EQ(f.game.lastStockToPagePage, handle);
		CHECK_EQ(f.game.lastStockToPageX, sx);
		CHECK_EQ(f.game.lastStockToPageY, sy);

		const LocalPlayerPageMoveKind apiKind = (i % 2 == 0) ? LocalPlayerPageMoveKind::CursorToPage : LocalPlayerPageMoveKind::PageToCursor;
		const uint32_t                ax      = 7u + static_cast<uint32_t>(i);
		const uint32_t                ay      = 8u + static_cast<uint32_t>(i);
		LocalPlayerPageMoveRequest    request {LocalPlayerPageMoveRequestSize, 0, apiKind, ax, ay};
		f.game.moveResult = expected;
		CHECK(service->executeLocalPlayerMove(&owner.context, handle, &request) == expected);
		CHECK_EQ(f.game.moves, ++expectedLocalMoves);
		CHECK_EQ(f.game.lastPage, handle);
		CHECK(f.game.lastKind == apiKind);
		CHECK_EQ(f.game.lastX, ax);
		CHECK_EQ(f.game.lastY, ay);
	}

	GameData unbound;
	unbound.units = &f.units;
	f.host.Bind(unbound);
	LocalPlayerPageMoveRequest request {LocalPlayerPageMoveRequestSize, 0, LocalPlayerPageMoveKind::PageToCursor, 0, 0};
	CHECK(pages.LocalPageMove(owner.key.generation, handle, LocalPlayerPageMoveKind::PageToCursor, 0, 0) == Result::Unavailable);
	CHECK(pages.MovePageToStock(owner.key.generation, handle, 0, 0) == Result::Unavailable);
	CHECK(pages.MoveStockToPage(owner.key.generation, handle, 0, 0) == Result::Unavailable);
	CHECK(service->executeLocalPlayerMove(&owner.context, handle, &request) == Result::Unavailable);
	CHECK_EQ(f.game.moves, expectedLocalMoves);
	CHECK_EQ(f.game.pageToStockMoves, expectedPageToStockMoves);
	CHECK_EQ(f.game.stockToPageMoves, expectedStockToPageMoves);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
