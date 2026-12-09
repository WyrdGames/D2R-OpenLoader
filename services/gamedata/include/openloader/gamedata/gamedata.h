#pragma once

#include <openloader/gamedata/game.h>
#include <openloader/gamedata/handles.h>

#include <memory>
#include <mutex>

namespace openloader::core {
class Core;
}

namespace openloader::gamedata {

class DataTableProvider;
class CustomTableProvider;
class GameRuleProvider;
class EncounterProvider;
class ItemProvider;
class ItemInteractionProvider;
class InventoryProvider;

// The seven game-data services of one core: DataTable (8), CustomTable (3),
// GameRule (11), Encounter (18), Item (15), ItemInteraction (17) and
// Inventory (5). Each provider answers Unavailable until its game interface is
// bound. register_gamedata_services binds no backend; a host or a test binds
// one with Bind.
class GameDataServices {
public:
	explicit GameDataServices(core::Core& core);
	~GameDataServices();
	GameDataServices(const GameDataServices&)            = delete;
	GameDataServices& operator=(const GameDataServices&) = delete;

	// Registers every provider with core.Services. False when any registration fails.
	bool RegisterAll();

	// Replaces the game interfaces. Null members leave that service Unavailable.
	// Bind before plugins load; the interfaces must outlive the binding.
	void Bind(const GameData& game) noexcept;
	void Unbind() noexcept { Bind(GameData {}); }
	[[nodiscard]] GameData Game() const noexcept;

	[[nodiscard]] core::Core& Core() noexcept { return core_; }
	// Player and item handles shared by Inventory, Item, GameRule and
	// ItemInteraction. Entries of an owner are dropped when it finalizes.
	[[nodiscard]] HandleRegistry& Handles() noexcept { return handles_; }

	[[nodiscard]] DataTableProvider&       DataTables() noexcept { return *dataTables_; }
	[[nodiscard]] CustomTableProvider&     CustomTables() noexcept { return *customTables_; }
	[[nodiscard]] GameRuleProvider&        GameRules() noexcept { return *gameRules_; }
	[[nodiscard]] EncounterProvider&       Encounters() noexcept { return *encounters_; }
	[[nodiscard]] ItemProvider&            Items() noexcept { return *items_; }
	[[nodiscard]] ItemInteractionProvider& ItemInteractions() noexcept { return *itemInteractions_; }
	[[nodiscard]] InventoryProvider&       Inventory() noexcept { return *inventory_; }

	// The services registered for Core::Active, or null. The plugin-facing
	// callbacks resolve their provider through this.
	[[nodiscard]] static GameDataServices* Current() noexcept;
	[[nodiscard]] static GameDataServices* For(const core::Core& core) noexcept;

private:
	struct HandleOwnerHook final : core::OwnerLifecycleHook {
		HandleRegistry* handles = nullptr;
		void FinalizeOwner(const core::OwnerKey& owner) noexcept override { handles->ReleaseOwner(owner); }
	};

	core::Core&                              core_;
	mutable std::mutex                       mutex_;
	GameData                                 game_;
	HandleRegistry                           handles_;
	HandleOwnerHook                          handleHook_;
	std::unique_ptr<DataTableProvider>       dataTables_;
	std::unique_ptr<CustomTableProvider>     customTables_;
	std::unique_ptr<GameRuleProvider>        gameRules_;
	std::unique_ptr<EncounterProvider>       encounters_;
	std::unique_ptr<ItemProvider>            items_;
	std::unique_ptr<ItemInteractionProvider> itemInteractions_;
	std::unique_ptr<InventoryProvider>       inventory_;
};

// Creates the services for core and registers them. The services live until
// the process exits or another core registers at the same address.
GameDataServices* register_gamedata_services(core::Core& core);

}
