// Registration, binding and the shared handle registry.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/gamedata/game.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/gamedata/handles.h>

#include "gamedata_test_support.h"

using namespace openloader;
using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using D2RL::ServiceId;
using D2RL::ServiceQueryResult;

namespace {

const ServiceId kGameDataIds[] = {ServiceId::CustomTable, ServiceId::Inventory, ServiceId::DataTable,     ServiceId::GameRule,
                                  ServiceId::Item,        ServiceId::ItemInteraction, ServiceId::Encounter};

}

GAMEDATA_TEST(EveryCoreRegistersTheServices) {
	TestHost host;
	CHECK(GameDataServices::Current() == &host.Services());
	CHECK(&host.Services().Core() == &host.Core());
	for (const ServiceId id : kGameDataIds) {
		const core::ServiceProvider* provider = host.Core().Services().Find(id);
		CHECK(provider != nullptr);
		CHECK(provider->Id() == id);
		CHECK(provider->Version() == 1);
	}
	// The test executable is not D2R , so nothing is bound.
	const GameData game = host.Services().Game();
	CHECK(game.runtime == nullptr && game.units == nullptr && game.items == nullptr);
	auto& owner = host.AddOwner("common.owner");
	for (const ServiceId id : kGameDataIds) {
		const void* table = &owner;
		CHECK(host.Query(owner, id, 1, &table) == ServiceQueryResult::Unavailable);
		CHECK(table == nullptr);
	}
}

GAMEDATA_TEST(HandlesAreStablePerOwnerAndUnit) {
	FakeRuntime    runtime;
	HandleRegistry handles(&runtime);
	const D2RL::PluginContext a {}, b {};
	const core::OwnerKey      ownerA {&a, 1}, ownerB {&b, 2};

	const uint64_t p1 = handles.AcquirePlayer(ownerA, 7);
	CHECK(p1 == 1);
	CHECK(handles.AcquirePlayer(ownerA, 7) == p1);
	const uint64_t p2 = handles.AcquirePlayer(ownerB, 7);
	CHECK(p2 == 2);
	const uint64_t i1 = handles.AcquireItem(ownerA, 30, 0x11, 0x22, 0);
	CHECK(i1 == 1); // separate counter from players
	CHECK(handles.AcquireItem(ownerA, 30, 0x11, 0x22, 7) == i1);
	CHECK(handles.AcquireItem(ownerA, 30, 0x11, 0x23, 7) == 2); // different seed, different item

	HandleRegistry::Player player;
	CHECK(handles.ResolvePlayer(ownerA, p1, player) == HandleRegistry::Status::Ok && player.unitId == 7);
	CHECK(handles.ResolvePlayer(ownerB, p1, player) == HandleRegistry::Status::OwnerMismatch);
	CHECK(handles.ResolvePlayer(ownerA, 99, player) == HandleRegistry::Status::Stale);
	CHECK(handles.ResolvePlayer(ownerA, 0, player) == HandleRegistry::Status::Stale);

	HandleRegistry::Item item;
	CHECK(handles.ResolveItem(ownerA, i1, item) == HandleRegistry::Status::Ok);
	CHECK(item.unitId == 30 && item.seed0 == 0x11 && item.seed1 == 0x22 && item.ownerUnitId == 7);
	CHECK(handles.ResolveItem(ownerB, i1, item) == HandleRegistry::Status::OwnerMismatch);

	// A generation change is another owner.
	const core::OwnerKey ownerA2 {&a, 3};
	CHECK(handles.ResolvePlayer(ownerA2, p1, player) == HandleRegistry::Status::OwnerMismatch);

	handles.ReleaseOwner(ownerA);
	CHECK(handles.ResolvePlayer(ownerA, p1, player) == HandleRegistry::Status::Stale);
	CHECK(handles.ResolvePlayer(ownerB, p2, player) == HandleRegistry::Status::Ok);
}

GAMEDATA_TEST(SessionChangeMakesHandlesStale) {
	FakeRuntime    runtime;
	HandleRegistry handles(&runtime);
	const D2RL::PluginContext a {};
	const core::OwnerKey      owner {&a, 1};
	const uint64_t            epoch  = handles.Epoch();
	const uint64_t            player = handles.AcquirePlayer(owner, 1);
	runtime.sessionToken             = 2;
	CHECK(handles.Epoch() == epoch + 1);
	HandleRegistry::Player resolved;
	CHECK(handles.ResolvePlayer(owner, player, resolved) == HandleRegistry::Status::Stale);
	// Counters keep running across sessions, so an old handle is never reused.
	CHECK(handles.AcquirePlayer(owner, 1) != player);
	CHECK(handles.Count() == 1);
}

GAMEDATA_TEST(HandleCapacityIsShared) {
	FakeRuntime    runtime;
	HandleRegistry handles(&runtime);
	const D2RL::PluginContext a {};
	const core::OwnerKey      owner {&a, 1};
	for (uint32_t i = 0; i < HandleRegistry::Capacity - 1; ++i) {
		CHECK(handles.AcquirePlayer(owner, i + 1) != 0);
	}
	CHECK(handles.AcquireItem(owner, 1, 1, 1, 0) != 0);
	CHECK(handles.AcquireItem(owner, 2, 1, 1, 0) == 0);
	CHECK(handles.AcquirePlayer(owner, 0x7fffffff) == 0);
	// Existing entries still resolve at capacity.
	CHECK(handles.AcquirePlayer(owner, 1) == 1);
}

GAMEDATA_TEST(FinalizeReleasesOwnerHandles) {
	TestHost host;
	host.Bind(GameData {});
	auto& owner = host.AddOwner("handles.owner");
	auto& other = host.AddOwner("handles.other");
	CHECK(host.Services().Handles().AcquirePlayer(owner.key, 5) != 0);
	CHECK(host.Services().Handles().AcquirePlayer(other.key, 5) != 0);
	CHECK(host.Services().Handles().Count() == 2);
	// Reference (inventory quiesce) already calls, which drops
	// the owner's handles; finalize drops any acquired after that.
	host.Quiesce(owner);
	CHECK(host.Services().Handles().Count() == 1);
	CHECK(host.Services().Handles().AcquirePlayer(owner.key, 6) != 0);
	host.Unload(owner);
	CHECK(host.Services().Handles().Count() == 1);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
