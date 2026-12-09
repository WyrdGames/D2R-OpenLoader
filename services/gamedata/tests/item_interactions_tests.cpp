#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/gamedata/item_interactions.h>

#include <string>
#include <vector>

#include "gamedata_test_support.h"

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using namespace D2RL::ItemInteractions;
using D2RL::Items::ItemContainer;

namespace {

struct FakeItem {
	ItemIdentity identity;
};
struct FakePlayer {
	uint32_t unitId = 0;
};

class FakeUnits final : public GameUnits {
public:
	void*    LocalPlayer() noexcept override { return nullptr; }
	void*    FindPlayer(uint32_t) noexcept override { return nullptr; }
	void*    FindItem(const ItemIdentity&) noexcept override { return nullptr; }
	uint32_t PlayerUnitId(void* player) noexcept override { return static_cast<FakePlayer*>(player)->unitId; }
	bool     ReadItemIdentity(void* item, ItemIdentity& identity) noexcept override {
		identity = static_cast<FakeItem*>(item)->identity;
		return identity.unitId != 0;
	}
};

class FakeInteractionGame final : public ItemInteractionGame {
public:
	InputSource input     = InputSource::Controller;
	uint32_t    modifiers = 0xff;
	InputSource CurrentInputSource() noexcept override { return input; }
	uint32_t    CurrentModifiers() noexcept override { return modifiers; }
};

// What each listener saw, in call order.
struct Calls {
	std::vector<std::string>          names;
	std::vector<ItemInteractionEvent> events;
};

struct ListenerData {
	std::string name;
	Calls*      calls  = nullptr;
	uint32_t    answer = 0;
	// Self-unregistration from inside the callback.
	const D2RL::ItemInteractionService* service = nullptr;
	ListenerHandle                      handle  = 0;
	Result                              unregisterResult = Result::Unavailable;
};

Decision __cdecl Record(const D2RL::PluginContext* context, const ItemInteractionEvent* event, void* userData) noexcept {
	auto* data = static_cast<ListenerData*>(userData);
	data->calls->names.push_back(data->name);
	data->calls->events.push_back(*event);
	if (data->service != nullptr) {
		data->unregisterResult = data->service->unregisterListener(context, data->handle);
	}
	return static_cast<Decision>(data->answer);
}

Decision __cdecl Raise(const D2RL::PluginContext*, const ItemInteractionEvent*, void* userData) noexcept {
	auto* data = static_cast<ListenerData*>(userData);
	data->calls->names.push_back(data->name);
	RaiseException(0xE0001236, 0, 0, nullptr);
	return Decision::Continue;
}

struct Fixture {
	FakeUnits           units;
	FakeInteractionGame game;
	FakePlayer          player {7};
	FakeItem            item {{100, 1, 2, 0}};
	TestHost            host;

	Fixture() {
		GameData data;
		data.units            = &units;
		data.itemInteractions = &game;
		host.Bind(data);
	}

	const D2RL::ItemInteractionService* Service(const TestOwner& owner) {
		auto* service = host.Get<D2RL::ItemInteractionService>(owner);
		CHECK(service != nullptr);
		return service;
	}

	ListenerHandle Register(const TestOwner& owner, ListenerData& data, int32_t priority, uint32_t mask = 0,
	                        ItemInteractionCallback callback = &Record) {
		ItemInteractionListener listener {ItemInteractionListenerSize, 0, priority, 0, callback, &data, mask, 0};
		ListenerHandle          handle = 0;
		CHECK(Service(owner)->registerListener(&owner.context, &listener, &handle) == Result::Success);
		CHECK(handle != 0);
		return handle;
	}

	bool Dispatch(ItemContainer container = ItemContainer::Inventory) {
		return host.Services().ItemInteractions().Dispatch(&player, &item, container, 0, 3, 4);
	}
};

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::ItemInteraction, 1, &table) == D2RL::ServiceQueryResult::Unavailable);

	FakeUnits units;
	GameData  data;
	data.units = &units;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::ItemInteraction, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	FakeInteractionGame game;
	data.units            = nullptr;
	data.itemInteractions = &game;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::ItemInteraction, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(QueryReturnsTable) {
	Fixture     f;
	auto&       owner   = f.host.AddOwner("test.owner");
	const auto* service = f.Service(owner);
	CHECK_EQ(service->serviceSize, 32u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->registerListener != nullptr && service->unregisterListener != nullptr);
	CHECK_EQ(service->supportedContainerMask, 0x3b8u);
	CHECK_EQ(service->reserved, 0u);
	CHECK(D2RL::HasItemInteractionServiceField(service, D2RL::ItemInteractionServiceSupportedContainerMaskFieldEnd));
}

GAMEDATA_TEST(RegisterValidation) {
	Fixture      f;
	auto&        owner   = f.host.AddOwner("test.owner");
	const auto*  service = f.Service(owner);
	const auto*  ctx     = &owner.context;
	Calls        calls;
	ListenerData data {"a", &calls};

	ItemInteractionListener listener {ItemInteractionListenerSize, 0, 0, 0, &Record, &data, 0, 0};
	ListenerHandle          handle = 77;
	CHECK(service->registerListener(ctx, nullptr, &handle) == Result::InvalidArgument);
	listener.structSize = ItemInteractionListenerRequiredSize - 1;
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::InvalidArgument);
	listener.structSize = ItemInteractionListenerSize;
	listener.flags      = 1;
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::Unsupported);
	listener.flags    = 0;
	listener.reserved = 1;
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::Unsupported);
	listener.reserved  = 0;
	listener.reserved2 = 1;
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::Unsupported);
	listener.reserved2 = 0;
	for (ItemContainer unsupported : {ItemContainer::Unknown, ItemContainer::Equipment, ItemContainer::Cursor, ItemContainer::Trade,
	                                  ItemContainer::Ground}) {
		listener.containerMask = D2RL::Items::ContainerBit(unsupported) | DefaultContainerMask;
		CHECK(service->registerListener(ctx, &listener, &handle) == Result::Unsupported);
	}
	listener.containerMask = 0;
	CHECK(service->registerListener(ctx, &listener, nullptr) == Result::InvalidArgument);
	listener.callback = nullptr;
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 77u); // untouched before the handle check
	listener.callback = &Record;

	D2RL::PluginContext stranger = owner.context;
	CHECK(service->registerListener(&stranger, &listener, &handle) == Result::OwnerInactive);
	CHECK_EQ(handle, 0u);

	// A 32-byte listener (no containerMask) keeps the default mask.
	listener.structSize    = ItemInteractionListenerRequiredSize;
	listener.containerMask = D2RL::Items::ContainerBit(ItemContainer::SharedStash);
	CHECK(service->registerListener(ctx, &listener, &handle) == Result::Success);
	CHECK(!f.Dispatch(ItemContainer::SharedStash));
	CHECK(calls.names.empty());
	CHECK(!f.Dispatch(ItemContainer::Inventory));
	CHECK_EQ(calls.names.size(), 1u);
	CHECK_EQ(f.host.Services().ItemInteractions().ListenerCount(), 1u);
}

GAMEDATA_TEST(DispatchOrderAndConsume) {
	Fixture      f;
	auto&        owner   = f.host.AddOwner("test.owner");
	auto&        other   = f.host.AddOwner("test.other");
	Calls        calls;
	ListenerData low {"low", &calls}, first {"first", &calls}, second {"second", &calls}, mid {"mid", &calls};
	f.Register(owner, low, -1);
	f.Register(owner, first, 10);
	f.Register(other, mid, 5);
	f.Register(other, second, 10);

	CHECK(!f.Dispatch());
	CHECK_EQ(calls.names.size(), 4u);
	CHECK(calls.names == (std::vector<std::string> {"first", "second", "mid", "low"}));

	const auto& event = calls.events[0];
	CHECK_EQ(event.structSize, ItemInteractionEventSize);
	CHECK_EQ(event.flags, 0u);
	CHECK(event.player != 0 && event.item != 0);
	CHECK(event.action == Action::Activate);
	CHECK(event.inputSource == InputSource::Controller);
	CHECK_EQ(event.modifiers, AllModifiers);
	CHECK(event.container == ItemContainer::Inventory);
	CHECK_EQ(event.inventoryPage, 0);
	CHECK_EQ(event.cellX, 3);
	CHECK_EQ(event.cellY, 4);
	// Handles belong to each listener's plugin.
	CHECK(calls.events[0].player != calls.events[1].player);

	// Consume stops lower priorities.
	calls      = {};
	mid.answer = static_cast<uint32_t>(Decision::Consume);
	CHECK(f.Dispatch());
	CHECK(calls.names == (std::vector<std::string> {"first", "second", "mid"}));
}

GAMEDATA_TEST(ContainerMasks) {
	Fixture      f;
	auto&        owner = f.host.AddOwner("test.owner");
	Calls        calls;
	ListenerData normal {"default", &calls}, stash {"stash", &calls};
	f.Register(owner, normal, 0);
	f.Register(owner, stash, 0, D2RL::Items::ContainerBit(ItemContainer::SharedStash) | D2RL::Items::ContainerBit(ItemContainer::Belt));

	for (ItemContainer container : {ItemContainer::Inventory, ItemContainer::Cube, ItemContainer::PersonalStash, ItemContainer::CustomPage}) {
		calls = {};
		CHECK(!f.Dispatch(container));
		CHECK(calls.names == (std::vector<std::string> {"default"}));
	}
	for (ItemContainer container : {ItemContainer::SharedStash, ItemContainer::Belt}) {
		calls = {};
		CHECK(!f.Dispatch(container));
		CHECK(calls.names == (std::vector<std::string> {"stash"}));
	}
	calls = {};
	CHECK(!f.Dispatch(static_cast<ItemContainer>(40)));
	CHECK(calls.names.empty());
}

GAMEDATA_TEST(StagedListenersWaitForPublish) {
	Fixture      f;
	auto&        owner = f.host.AddOwner("test.owner", false);
	Calls        calls;
	ListenerData data {"staged", &calls};
	f.Register(owner, data, 0);
	CHECK(!f.Dispatch());
	CHECK(calls.names.empty());
	CHECK(f.host.Publish(owner));
	CHECK(!f.Dispatch());
	CHECK_EQ(calls.names.size(), 1u);
}

GAMEDATA_TEST(UnregisterPaths) {
	Fixture      f;
	auto&        owner   = f.host.AddOwner("test.owner");
	auto&        other   = f.host.AddOwner("test.other");
	const auto*  service = f.Service(owner);
	Calls        calls;
	ListenerData data {"a", &calls};
	const ListenerHandle handle = f.Register(owner, data, 0);

	CHECK(service->unregisterListener(nullptr, handle) == Result::InvalidArgument);
	CHECK(service->unregisterListener(&owner.context, 0) == Result::InvalidArgument);
	D2RL::PluginContext stranger = owner.context;
	CHECK(service->unregisterListener(&stranger, handle) == Result::OwnerInactive);
	CHECK(service->unregisterListener(&owner.context, handle + 100) == Result::NotFound);
	CHECK(service->unregisterListener(&other.context, handle) == Result::OwnerMismatch);
	CHECK(service->unregisterListener(&owner.context, handle) == Result::Success);
	CHECK(service->unregisterListener(&owner.context, handle) == Result::NotFound);
	CHECK(!f.Dispatch());
	CHECK(calls.names.empty());

	// A listener may remove itself while running.
	ListenerData self {"self", &calls};
	self.service = service;
	self.handle  = f.Register(owner, self, 0);
	CHECK(!f.Dispatch());
	CHECK(self.unregisterResult == Result::Success);
	CHECK_EQ(f.host.Services().ItemInteractions().ListenerCount(), 0u);
	CHECK(!f.Dispatch());
	CHECK_EQ(calls.names.size(), 1u);
}

GAMEDATA_TEST(ListenerFaultsContinue) {
	Fixture      f;
	auto&        owner = f.host.AddOwner("test.owner");
	auto&        bad   = f.host.AddOwner("test.bad");
	auto&        raise = f.host.AddOwner("test.raise");
	Calls        calls;
	ListenerData invalid {"invalid", &calls, 9}, raising {"raising", &calls}, last {"last", &calls};
	f.Register(bad, invalid, 3);
	f.Register(raise, raising, 2, 0, &Raise);
	f.Register(owner, last, 1);

	// A fault quiesces its owner, so each faulting listener has an owner of
	// its own and the walk still reaches the last one.
	CHECK(!f.Dispatch());
	CHECK(calls.names == (std::vector<std::string> {"invalid", "raising", "last"}));
	CHECK(f.host.log.Contains("Plugin test.bad failed in its item-interaction listener."));
	CHECK(f.host.log.Contains("Plugin test.raise failed in its item-interaction listener."));
	CHECK(f.host.log.Contains("An item-interaction listener failed while running."));

	// A handle that cannot be minted skips the callback but still faults.
	calls                  = {};
	f.host.log.Clear();
	f.item.identity.unitId = 0;
	CHECK(!f.Dispatch());
	CHECK(calls.names.empty());
	CHECK(f.host.log.Contains("Plugin test.owner failed in its item-interaction listener."));
}

GAMEDATA_TEST(OwnerTeardown) {
	Fixture      f;
	auto&        owner = f.host.AddOwner("test.owner");
	auto&        other = f.host.AddOwner("test.other");
	Calls        calls;
	ListenerData a {"a", &calls}, b {"b", &calls};
	f.Register(owner, a, 0);
	f.Register(other, b, 0);

	f.host.Quiesce(owner);
	CHECK(!f.Dispatch());
	CHECK(calls.names == (std::vector<std::string> {"b"}));
	CHECK_EQ(f.host.Services().ItemInteractions().ListenerCount(), 2u);
	// Publishing again is not possible; a quiesced owner unregisters through teardown.
	f.host.Unload(owner);
	CHECK_EQ(f.host.Services().ItemInteractions().ListenerCount(), 1u);
	f.host.Unload(other);
	CHECK_EQ(f.host.Services().ItemInteractions().ListenerCount(), 0u);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
