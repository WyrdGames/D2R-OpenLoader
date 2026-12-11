// Contract test: the item family over a fake game-symbol resolver. ItemInteraction (17) enables only when every symbol resolves.
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/item_interactions.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "gamedata_test_support.h"
#include "seam_fakes.h"

using namespace openloader;
using namespace openloader::gamedata::test;
using D2RL::Items::ItemContainer;

namespace {

// Offsets and kinds of the fake game objects; any coherent values do.
constexpr size_t kKind = 0x00, kId = 0x08, kData = 0x10, kSeed0 = 0x04, kSeed1 = 0x08, kOwnerInventory = 0xa0, kInventoryOwner = 0x08;
constexpr uint64_t kPlayerKind = 0, kItemKind = 4;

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

// A player, one item it carries and the symbol table that finds them.
struct World {
	Unit player, inventory, item, itemData;

	World() {
		const auto put = [](Unit& unit, size_t offset, uint64_t value) { std::memcpy(unit.bytes + offset, &value, sizeof(value)); };
		put(player, kKind, kPlayerKind);
		put(player, kId, 7);
		put(item, kKind, kItemKind);
		put(item, kId, 1001);
		put(item, kData, reinterpret_cast<uintptr_t>(&itemData));
		put(itemData, kSeed0, 11);
		put(itemData, kSeed1, 22);
		put(itemData, kOwnerInventory, reinterpret_cast<uintptr_t>(&inventory));
		put(inventory, kInventoryOwner, reinterpret_cast<uintptr_t>(&player));
	}

	void Describe(FakeGame& game) const {
		game.overrides = {
			{"game.field.unit.kind", kKind},
			{"game.field.unit.id", kId},
			{"game.field.unit.data", kData},
			{"game.field.item_data.seed", kSeed0},
			{"game.field.item_data.seed_secondary", kSeed1},
			{"game.field.item_data.owner_inventory", kOwnerInventory},
			{"game.field.inventory.owner", kInventoryOwner},
			{"game.const.unit_kind_player", kPlayerKind},
			{"game.const.unit_kind_item", kItemKind},
		};
	}
};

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
	                          D2RL::Items::ContainerBit(ItemContainer::Belt);
	CHECK_EQ(service->supportedContainerMask, expected);
}

GAMEDATA_TEST(AnyMissingSymbolLeavesItemInteractionUnavailable) {
	const std::vector<std::string> names = RequestedNames();
	CHECK(!names.empty());
	for (const std::string& name : names) {
		Rig rig;
		rig.game.omit = name;
		rig.Start();
		CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Unavailable);
		CHECK(rig.host.log.Contains(name));
	}
}

GAMEDATA_TEST(InventoryStaysUnavailable) {
	Rig rig;
	rig.Start();
	CHECK(rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(NoRuntimeEnablesNothing) {
	Rig rig;
	rig.data.runtime = nullptr;
	rig.Start();
	CHECK(rig.family == nullptr);
	CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Unavailable);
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
	listener.containerMask = D2RL::Items::ContainerBit(ItemContainer::CustomPage);
	CHECK(service->registerListener(&rig.owner->context, &listener, &handle) == D2RL::ItemInteractions::Result::Unsupported);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
