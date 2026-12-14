// Contract test: the item family over a fake game-symbol resolver. ItemInteraction (17), Inventory (5), and Item (15) enable only when their symbols resolve.
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/inventory.h>
#include <openloader/gamedata/item_interactions.h>

#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "gamedata_test_support.h"
#include "seam_fakes.h"

using namespace openloader;
using namespace openloader::gamedata::test;
using D2RL::Items::ItemContainer;

namespace {

// Offsets and kinds of the fake game objects; any coherent values do.
constexpr size_t kKind = 0x00, kClassId = 0x04, kId = 0x08, kMode = 0x0c, kData = 0x10, kDataSet = 0x18, kGenSeed = 0x1c;
constexpr size_t kSeed0 = 0x04, kSeed1 = 0x08, kItemSeed = 0x0c, kItemNext = 0x18, kOwnerInventory = 0xa0;
constexpr size_t kInventoryTag = 0x00, kInventoryOwner = 0x08, kInventoryFirstItem = 0x10;
constexpr size_t kLocPage = 0x00, kLocBody = 0x01, kLocX = 0x02, kLocY = 0x04, kLocSize = 0x10;
constexpr size_t kItemRecordCode = 0x04;
constexpr uint64_t kPlayerKind = 0, kItemKind = 4, kInventoryTagValue = 0x01020304;
constexpr uint64_t kModeStored = 0, kPageInventory = 0, kPageEquipment = 1, kPageTrade = 2, kPageCube = 3, kPageStash = 4, kPageBelt = 5, kPageCustom = 6;
constexpr uint64_t kStatGold = 14, kStatQuantity = 70, kStatDurability = 72, kStatSockets = 194;
constexpr uint32_t kCodeFirst = 0x31706874, kCodeSecond = 0x32706874;

uint64_t DefaultFn() noexcept { return 0; }
char     g_variable  = 0;

struct Unit {
	alignas(8) uint8_t bytes[0x300] {};
};

class FakeGame final : public internal::HostServices {
public:
	std::string                       omit;
	std::vector<std::string>          requested;
	std::map<std::string, uint64_t>   overrides;
	internal::AttachSnapshot          snapshot;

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
		requested.emplace_back(name);
		if (const auto it = overrides.find(name); it != overrides.end()) {
			*outValue = it->second;
			return OL_SYM_OK;
		}
		switch (kind) {
		case OL_SYM_FN: *outValue = reinterpret_cast<uintptr_t>(&DefaultFn); break;
		case OL_SYM_VAR: *outValue = reinterpret_cast<uintptr_t>(&g_variable); break;
		default: *outValue = 1; break;
		}
		return OL_SYM_OK;
	}
};

struct Seen {
	int                  calls = 0;
	D2RL::ItemInteractions::ItemInteractionEvent last {};
};

D2RL::ItemInteractions::Decision __cdecl Listener(const D2RL::PluginContext*, const D2RL::ItemInteractions::ItemInteractionEvent* event, void* userData) noexcept {
	auto* seen = static_cast<Seen*>(userData);
	++seen->calls;
	seen->last = *event;
	return D2RL::ItemInteractions::Decision::Consume;
}

struct World;
World* g_world = nullptr;

// A player, two items it carries and the symbol table that finds them.
struct World {
	Unit    player, inventory, item, itemData, item2, itemData2, record1, record2;
	int     wideStatCalls       = 0;
	int     maxDurabilityCalls  = 0;
	uint8_t itemPage            = static_cast<uint8_t>(kPageInventory);
	uint8_t itemWidth           = 1;
	uint8_t itemHeight          = 1;
	int     placeInGridCalls    = 0;
	uint8_t lastPlacedPage      = 0xff;
	uint32_t lastPlacedX        = 0;
	uint32_t lastPlacedY        = 0;
	int32_t lastPlacedGrid      = 0;

	World() {
		const auto put32 = [](Unit& unit, size_t offset, uint32_t value) { std::memcpy(unit.bytes + offset, &value, sizeof(value)); };
		const auto put64 = [](Unit& unit, size_t offset, uint64_t value) { std::memcpy(unit.bytes + offset, &value, sizeof(value)); };
		put32(player, kKind, static_cast<uint32_t>(kPlayerKind));
		put32(player, kId, 7);

		put32(inventory, kInventoryTag, static_cast<uint32_t>(kInventoryTagValue));
		put64(inventory, kInventoryOwner, reinterpret_cast<uintptr_t>(&player));
		put64(inventory, kInventoryFirstItem, reinterpret_cast<uintptr_t>(&item));

		put32(item, kKind, static_cast<uint32_t>(kItemKind));
		put32(item, kClassId, 1);
		put32(item, kId, 1001);
		put32(item, kMode, static_cast<uint32_t>(kModeStored));
		put64(item, kData, reinterpret_cast<uintptr_t>(&itemData));
		put32(item, kGenSeed, 31);
		put32(itemData, kSeed0, 11);
		put32(itemData, kSeed1, 22);
		put32(itemData, kItemSeed, 41);
		put64(itemData, kItemNext, reinterpret_cast<uintptr_t>(&item2));
		put64(itemData, kOwnerInventory, reinterpret_cast<uintptr_t>(&inventory));

		put32(item2, kKind, static_cast<uint32_t>(kItemKind));
		put32(item2, kClassId, 2);
		put32(item2, kId, 1002);
		put32(item2, kMode, static_cast<uint32_t>(kModeStored));
		put64(item2, kData, reinterpret_cast<uintptr_t>(&itemData2));
		put32(item2, kGenSeed, 32);
		put32(itemData2, kSeed0, 12);
		put32(itemData2, kSeed1, 23);
		put32(itemData2, kItemSeed, 42);
		put64(itemData2, kOwnerInventory, reinterpret_cast<uintptr_t>(&inventory));

		put32(record1, kItemRecordCode, kCodeFirst);
		put32(record2, kItemRecordCode, kCodeSecond);
		g_world = this;
	}

	~World() {
		if (g_world == this) {
			g_world = nullptr;
		}
	}

	static uint32_t LocalPlayerIndex() noexcept { return 0; }

	static void* PlayerByIndex(uint32_t index) noexcept {
		return g_world != nullptr && index == 0 ? &g_world->player : nullptr;
	}

	static void* FindServerUnit(void*, int32_t type, uint32_t id) noexcept { return FindClientUnit(id, type); }

	static void* FindClientUnit(uint32_t id, int32_t type) noexcept {
		if (g_world == nullptr) {
			return nullptr;
		}
		if (type == static_cast<int32_t>(kPlayerKind) && id == 7) {
			return &g_world->player;
		}
		if (type == static_cast<int32_t>(kItemKind) && id == 1001) {
			return &g_world->item;
		}
		if (type == static_cast<int32_t>(kItemKind) && id == 1002) {
			return &g_world->item2;
		}
		return nullptr;
	}

	static void* UnitGetInventory(void* unit, const char*, int) noexcept {
		return g_world != nullptr && unit == &g_world->player ? &g_world->inventory : nullptr;
	}

	static void ItemGetLocation(int32_t* out, void* unit) noexcept {
		if (g_world == nullptr || out == nullptr) {
			return;
		}
		auto* raw = reinterpret_cast<uint8_t*>(out);
		std::memset(raw, 0, kLocSize);
		const uint8_t  page = unit == &g_world->item ? g_world->itemPage : static_cast<uint8_t>(kPageInventory);
		const uint16_t x    = unit == &g_world->item2 ? 4 : 1;
		const uint16_t y    = unit == &g_world->item2 ? 3 : 2;
		std::memcpy(raw + kLocPage, &page, sizeof(page));
		std::memcpy(raw + kLocX, &x, sizeof(x));
		std::memcpy(raw + kLocY, &y, sizeof(y));
	}

	static void ItemGetSize(void*, uint8_t* w, uint8_t* h, const char*, int32_t) noexcept {
		if (g_world != nullptr && w != nullptr && h != nullptr) {
			*w = g_world->itemWidth;
			*h = g_world->itemHeight;
		}
	}

	static int32_t ItemSetMode(void* unit, int32_t mode) noexcept {
		if (unit != nullptr) {
			std::memcpy(static_cast<uint8_t*>(unit) + kMode, &mode, sizeof(mode));
		}
		return 1;
	}

	static void ItemSetBodyLocation(void*, uint8_t) noexcept {}

	static void ItemSetInventoryPage(void*, uint8_t page) noexcept {
		if (g_world != nullptr) {
			g_world->itemPage = page;
		}
	}

	static int32_t InventoryPlaceInGrid(void*, void*, uint32_t x, uint32_t y, int32_t grid, uint32_t, uint8_t page) noexcept {
		if (g_world == nullptr) {
			return 0;
		}
		++g_world->placeInGridCalls;
		g_world->lastPlacedX    = x;
		g_world->lastPlacedY    = y;
		g_world->lastPlacedGrid = grid;
		g_world->lastPlacedPage = page;
		return 1;
	}

	static uint8_t* GetItemRecord(uint8_t, uint32_t classId) noexcept {
		if (g_world == nullptr) {
			return nullptr;
		}
		if (classId == 1) {
			return g_world->record1.bytes;
		}
		if (classId == 2) {
			return g_world->record2.bytes;
		}
		return nullptr;
	}

	static int32_t ReadWideUnitStat(void* unit, uint32_t statId, uint32_t) noexcept {
		if (g_world == nullptr) {
			return 0;
		}
		++g_world->wideStatCalls;
		if (statId == kStatDurability) {
			return unit == &g_world->item2 ? 12 : 15;
		}
		if (statId == kStatSockets) {
			return unit == &g_world->item2 ? 3 : 2;
		}
		return 0;
	}

	static int32_t ReadWideMaxDurability(void* unit) noexcept {
		if (g_world == nullptr) {
			return 0;
		}
		++g_world->maxDurabilityCalls;
		return unit == &g_world->item2 ? 25 : 20;
	}

	void Describe(FakeGame& game) const {
		game.overrides = {
			{"game.fn.client_local_player_index", reinterpret_cast<uintptr_t>(&LocalPlayerIndex)},
			{"game.fn.client_player_by_index", reinterpret_cast<uintptr_t>(&PlayerByIndex)},
			{"game.fn.server_find_unit", reinterpret_cast<uintptr_t>(&FindServerUnit)},
			{"game.fn.client_find_unit", reinterpret_cast<uintptr_t>(&FindClientUnit)},
			{"game.fn.unit_get_inventory", reinterpret_cast<uintptr_t>(&UnitGetInventory)},
			{"game.fn.item_get_location", reinterpret_cast<uintptr_t>(&ItemGetLocation)},
			{"game.fn.item_get_size", reinterpret_cast<uintptr_t>(&ItemGetSize)},
			{"game.fn.item_set_mode", reinterpret_cast<uintptr_t>(&ItemSetMode)},
			{"game.fn.item_set_body_location", reinterpret_cast<uintptr_t>(&ItemSetBodyLocation)},
			{"game.fn.item_set_inventory_page", reinterpret_cast<uintptr_t>(&ItemSetInventoryPage)},
			{"game.fn.inventory_place_in_grid", reinterpret_cast<uintptr_t>(&InventoryPlaceInGrid)},
			{"game.fn.get_item_record", reinterpret_cast<uintptr_t>(&GetItemRecord)},
			{"compat.fn.read_wide_unit_stat", reinterpret_cast<uintptr_t>(&ReadWideUnitStat)},
			{"compat.fn.read_wide_max_durability", reinterpret_cast<uintptr_t>(&ReadWideMaxDurability)},
			{"game.field.unit.kind", kKind},
			{"game.field.unit.class_id", kClassId},
			{"game.field.unit.id", kId},
			{"game.field.unit.mode", kMode},
			{"game.field.unit.data", kData},
			{"game.field.unit.data_set", kDataSet},
			{"game.field.unit.generation_seed", kGenSeed},
			{"game.field.item_data.seed", kSeed0},
			{"game.field.item_data.seed_secondary", kSeed1},
			{"game.field.item_data.item_seed", kItemSeed},
			{"game.field.item_data.next_item", kItemNext},
			{"game.field.item_data.owner_inventory", kOwnerInventory},
			{"game.field.Inventory.tag", kInventoryTag},
			{"game.field.inventory.owner", kInventoryOwner},
			{"game.field.inventory.first_item", kInventoryFirstItem},
			{"game.field.item_location.page", kLocPage},
			{"game.field.item_location.body_location", kLocBody},
			{"game.field.item_location.x", kLocX},
			{"game.field.item_location.y", kLocY},
			{"game.field.item_record.code", kItemRecordCode},
			{"game.const.item_location_size", kLocSize},
			{"game.const.InventoryTag", kInventoryTagValue},
			{"game.const.unit_kind_player", kPlayerKind},
			{"game.const.unit_kind_item", kItemKind},
			{"game.const.item_mode_stored", kModeStored},
			{"game.const.item_page_inventory", kPageInventory},
			{"game.const.item_page_equipment", kPageEquipment},
			{"game.const.item_page_trade", kPageTrade},
			{"game.const.item_page_cube", kPageCube},
			{"game.const.inventory_page_stash", kPageStash},
			{"game.const.item_page_belt", kPageBelt},
			{"game.const.item_page_custom", kPageCustom},
			{"game.const.stat_gold", kStatGold},
			{"game.const.stat_quantity", kStatQuantity},
			{"game.const.stat_durability", kStatDurability},
			{"game.const.stat_num_sockets", kStatSockets},
		};
	}
};

struct InventorySeen {
	std::vector<D2RL::Items::ItemInfo> items;
};

D2RL::Inventory::IterationAction __cdecl InventoryVisitor(const D2RL::PluginContext*, const D2RL::Items::ItemInfo* info, void* userData) noexcept {
	static_cast<InventorySeen*>(userData)->items.push_back(*info);
	return D2RL::Inventory::IterationAction::Continue;
}

struct Rig {
	TestHost                         host;
	core::ServiceTables              tables;
	core::CoreEventHub               hub;
	FakeGame                         game;
	core::GameSymbols                symbols {game};
	fake::ThreadQueues               queues;
	fake::LifecycleHub               lifecycle;
	gamedata::GameData               data;
	TestOwner*                       owner = nullptr;
	std::unique_ptr<core::ServiceFamily> family;

	Rig() {
		tables.Bind(&host.Core());
		data.runtime = &host.runtime;
		owner        = &host.AddOwner("test.owner");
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

// Every symbol the family asks the resolver for.
std::vector<std::string> RequestedNames() {
	Rig rig;
	rig.Start();
	return rig.game.requested;
}

}

GAMEDATA_TEST(FullResolverEnablesItemInteraction) {
	Rig rig;
	rig.Start();
	CHECK(rig.family != nullptr);
	CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Success);
	const auto* service = rig.host.Get<D2RL::ItemInteractionService>(*rig.owner);
	CHECK(service != nullptr);
	const uint32_t expected = D2RL::Items::ContainerBit(ItemContainer::Inventory) | D2RL::Items::ContainerBit(ItemContainer::Cube) |
	                          D2RL::Items::ContainerBit(ItemContainer::PersonalStash) | D2RL::Items::ContainerBit(ItemContainer::SharedStash) |
	                          D2RL::Items::ContainerBit(ItemContainer::Belt) | D2RL::Items::ContainerBit(ItemContainer::CustomPage);
	CHECK_EQ(service->supportedContainerMask, expected);
}

GAMEDATA_TEST(AnyMissingSymbolDisablesAffectedServices) {
	const std::vector<std::string> requested = RequestedNames();
	const std::set<std::string>    names(requested.begin(), requested.end());
	CHECK(!names.empty());
	CHECK(names.count("compat.fn.read_wide_unit_stat") == 1);
	CHECK(names.count("compat.fn.read_wide_max_durability") == 1);
	int unitOnlyDisables  = 0;
	int inventoryDisables = 0;
	int itemDisables      = 0;
	int ruleOnlyDisables  = 0;
	{
		Rig baseline;
		baseline.Start();
		CHECK(baseline.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Success);
	}
	for (const std::string& name : names) {
		Rig rig;
		rig.game.omit = name;
		rig.Start();
		const bool interactionOff = rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Unavailable;
		const bool inventoryOff   = rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Unavailable;
		const bool itemOff        = rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Unavailable;
		const bool ruleOff        = rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Unavailable;
		CHECK(interactionOff || inventoryOff || itemOff || ruleOff);
		if (ruleOff && !interactionOff && !inventoryOff && !itemOff) {
			++ruleOnlyDisables;
		}
		CHECK(rig.host.log.Contains(name));
		if (interactionOff) {
			CHECK(inventoryOff);
			CHECK(itemOff);
			CHECK(ruleOff);
			CHECK(rig.family == nullptr);
			++unitOnlyDisables;
		} else {
			CHECK(rig.family != nullptr);
			if (inventoryOff) {
				++inventoryDisables;
			}
			if (itemOff) {
				++itemDisables;
			}
		}
	}
	CHECK(unitOnlyDisables > 0);
	CHECK(inventoryDisables > 0);
	CHECK(itemDisables > 0);
	CHECK(ruleOnlyDisables > 0);
}

GAMEDATA_TEST(FullResolverEnablesInventory) {
	Rig rig;
	rig.Start();
	CHECK(rig.family != nullptr);
	CHECK(rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Success);
	CHECK(rig.host.Get<D2RL::InventoryService>(*rig.owner) != nullptr);
}

GAMEDATA_TEST(NoRuntimeEnablesNothing) {
	Rig rig;
	rig.data.runtime = nullptr;
	rig.Start();
	CHECK(rig.family == nullptr);
	CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(InventoryQueriesReachFakeGame) {
	World world;
	Rig   rig;
	world.Describe(rig.game);
	rig.Start();
	const auto* service = rig.host.Get<D2RL::InventoryService>(*rig.owner);
	CHECK(service != nullptr);

	D2RL::PlayerHandle player = D2RL::InvalidPlayerHandle;
	CHECK(service->getLocalPlayer(&rig.owner->context, &player) == D2RL::Inventory::Result::Success);
	CHECK(player != D2RL::InvalidPlayerHandle);

	InventorySeen seen;
	CHECK(service->forEachInventoryItem(&rig.owner->context, player, nullptr, &InventoryVisitor, &seen) == D2RL::Inventory::Result::Success);
	CHECK_EQ(seen.items.size(), 2u);
	CHECK_EQ(seen.items[0].code, kCodeFirst);
	CHECK_EQ(seen.items[0].classId, 1u);
	CHECK_EQ(seen.items[0].runtimeId, 1001u);
	CHECK(seen.items[0].container == ItemContainer::Inventory);
	CHECK_EQ(seen.items[0].x, 1u);
	CHECK_EQ(seen.items[0].y, 2u);
	CHECK_EQ(seen.items[0].durability, 15);
	CHECK_EQ(seen.items[0].maximumDurability, 20);
	CHECK_EQ(seen.items[0].socketCount, 2u);
	CHECK_EQ(seen.items[1].code, kCodeSecond);
	CHECK_EQ(seen.items[1].classId, 2u);
	CHECK_EQ(seen.items[1].runtimeId, 1002u);
	CHECK(seen.items[1].container == ItemContainer::Inventory);
	CHECK_EQ(seen.items[1].x, 4u);
	CHECK_EQ(seen.items[1].y, 3u);
	CHECK_EQ(seen.items[1].durability, 12);
	CHECK_EQ(seen.items[1].maximumDurability, 25);
	CHECK_EQ(seen.items[1].socketCount, 3u);
	CHECK(world.wideStatCalls >= 6);
	CHECK_EQ(world.maxDurabilityCalls, 2);
}

GAMEDATA_TEST(GridEventReachesListener) {
	World world;
	Rig   rig;
	world.Describe(rig.game);
	rig.Start();
	const auto* service = rig.host.Get<D2RL::ItemInteractionService>(*rig.owner);
	CHECK(service != nullptr);

	Seen seen;
	D2RL::ItemInteractions::ItemInteractionListener listener {D2RL::ItemInteractions::ItemInteractionListenerSize, 0, 0, 0, &Listener, &seen, 0, 0};
	D2RL::ItemInteractions::ListenerHandle handle = 0;
	CHECK(service->registerListener(&rig.owner->context, &listener, &handle) == D2RL::ItemInteractions::Result::Success);

	ol_item_grid_event event {};
	event.structSize    = sizeof(event);
	event.player        = &world.player;
	event.item          = &world.item;
	event.action        = static_cast<uint32_t>(D2RL::ItemInteractions::Action::Activate);
	event.inputSource   = static_cast<uint32_t>(D2RL::ItemInteractions::InputSource::Controller);
	event.modifiers     = 3;
	event.container     = static_cast<uint32_t>(ItemContainer::Cube);
	event.inventoryPage = 5;
	event.cellX         = 2;
	event.cellY         = 3;
	CHECK(rig.hub.onItemGridEvent(event));
	CHECK_EQ(seen.calls, 1);
	CHECK(seen.last.container == ItemContainer::Cube);
	CHECK_EQ(seen.last.inventoryPage, 5);
	CHECK_EQ(seen.last.cellX, 2);
	CHECK_EQ(seen.last.cellY, 3);
	CHECK(seen.last.inputSource == D2RL::ItemInteractions::InputSource::Controller);
	CHECK_EQ(seen.last.modifiers, 3u);

	// A container outside the advertised mask is dropped, and so is a listener asking for it.
	event.container = static_cast<uint32_t>(ItemContainer::Ground);
	CHECK(!rig.hub.onItemGridEvent(event));
	CHECK_EQ(seen.calls, 1);
	listener.containerMask = D2RL::Items::ContainerBit(ItemContainer::Ground);
	CHECK(service->registerListener(&rig.owner->context, &listener, &handle) == D2RL::ItemInteractions::Result::Unsupported);
}

GAMEDATA_TEST(CustomPageSavedLoadForwardsThroughEventHub) {
	World world;
	world.itemPage = static_cast<uint8_t>(kPageCustom);
	Rig rig;
	world.Describe(rig.game);
	rig.game.overrides["game.field.inventory.node_list"] = 0x40;
	rig.Start();

	// Without a configured custom page, saved-page begin and grid dimensions report none.
	CHECK(rig.hub.onSavedPageLoadBegin(nullptr, &world.player) == nullptr);
	uint32_t w = 0, h = 0;
	CHECK_EQ(rig.hub.onNativePageGridDimensions(&w, &h), 0);

	// Register and configure a 10x4 custom page.
	rig.owner->context.loadScope = D2RL::LoadScope::Mod;
	const auto* inv = rig.host.Get<D2RL::InventoryService>(*rig.owner);
	CHECK(inv != nullptr);
	D2RL::Inventory::PlayerPageRegistration reg {D2RL::Inventory::PlayerPageRegistrationSize, 0, "charm.page"};
	D2RL::Inventory::PageRegistrationHandle handle = 0;
	CHECK(inv->registerPlayerPage(&rig.owner->context, &reg, &handle) == D2RL::Inventory::Result::Success);
	D2RL::Inventory::PlayerPageConfiguration cfg {D2RL::Inventory::PlayerPageConfigurationSize, 0, 10, 4};
	CHECK(inv->configurePlayerPage(&rig.owner->context, handle, &cfg) == D2RL::Inventory::Result::Success);

	CHECK_EQ(rig.hub.onNativePageGridDimensions(&w, &h), 1);
	CHECK_EQ(w, 10u);
	CHECK_EQ(h, 4u);

	void* token = rig.hub.onSavedPageLoadBegin(nullptr, &world.player);
	CHECK(token != nullptr);
	void* itemPtr = &world.item;
	CHECK_EQ(rig.hub.onSavedPagePlace(token, nullptr, &world.player, &itemPtr, nullptr), 1);
	CHECK_EQ(rig.hub.onSavedPageLoadEnd(token, 1), 1);
	CHECK_EQ(world.placeInGridCalls, 1);
	CHECK_EQ(world.lastPlacedPage, static_cast<uint8_t>(kPageCustom));
	CHECK_EQ(world.lastPlacedX, 1u);
	CHECK_EQ(world.lastPlacedY, 2u);
	CHECK_EQ(world.lastPlacedGrid, INT32_MIN);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
