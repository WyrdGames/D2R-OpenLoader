#include <openloader/gamedata/gamedata.h>

#include <openloader/core/core.h>
#include <openloader/gamedata/custom_tables.h>
#include <openloader/gamedata/data_tables.h>
#include <openloader/gamedata/encounters.h>
#include <openloader/gamedata/game_rules.h>
#include <openloader/gamedata/inventory.h>
#include <openloader/gamedata/item_interactions.h>
#include <openloader/gamedata/items.h>

#include <unordered_map>

namespace openloader::gamedata {
namespace {

struct Registration {
	std::unique_ptr<GameDataServices> services;
};

std::mutex& RegistryMutex() {
	static std::mutex mutex;
	return mutex;
}

// Keyed by core address. Entries are never erased, only replaced when a new
// core registers at the same address: the old core is gone by then, and a
// plugin callback racing core destruction still finds live providers.
std::unordered_map<const core::Core*, Registration>& Registry() {
	static auto* registry = new std::unordered_map<const core::Core*, Registration>();
	return *registry;
}

}

GameDataServices::GameDataServices(core::Core& core)
	: core_(core),
	  dataTables_(std::make_unique<DataTableProvider>(*this)),
	  customTables_(std::make_unique<CustomTableProvider>(*this)),
	  gameRules_(std::make_unique<GameRuleProvider>(*this)),
	  encounters_(std::make_unique<EncounterProvider>(*this)),
	  items_(std::make_unique<ItemProvider>(*this)),
	  itemInteractions_(std::make_unique<ItemInteractionProvider>(*this)),
	  inventory_(std::make_unique<InventoryProvider>(*this)) {
	handleHook_.handles = &handles_;
}

GameDataServices::~GameDataServices() = default;

bool GameDataServices::RegisterAll() {
	auto& registry = core_.Services();
	bool  ok       = true;
	ok             = registry.Register(*customTables_) && ok;
	ok             = registry.Register(*inventory_) && ok;
	ok             = registry.Register(*dataTables_) && ok;
	ok             = registry.Register(*gameRules_) && ok;
	ok             = registry.Register(*items_) && ok;
	ok             = registry.Register(*itemInteractions_) && ok;
	ok             = registry.Register(*encounters_) && ok;
	core_.Owners().AddHook(&handleHook_);
	return ok;
}

void GameDataServices::Bind(const GameData& game) noexcept {
	std::lock_guard lock(mutex_);
	game_ = game;
	handles_.SetRuntime(game.runtime);
}

GameData GameDataServices::Game() const noexcept {
	std::lock_guard lock(mutex_);
	return game_;
}

GameDataServices* GameDataServices::For(const core::Core& core) noexcept {
	std::lock_guard lock(RegistryMutex());
	const auto      it = Registry().find(&core);
	return it != Registry().end() ? it->second.services.get() : nullptr;
}

GameDataServices* GameDataServices::Current() noexcept {
	const core::Core* core = core::Core::Active();
	return core != nullptr ? For(*core) : nullptr;
}

GameDataServices* register_gamedata_services(core::Core& core) {
	Registration registration;
	registration.services = std::make_unique<GameDataServices>(core);
	if (!registration.services->RegisterAll()) {
		core.Log().Write(core::LogLevel::Error, "Could not register the game data services");
	}
	GameDataServices* services = registration.services.get();
	std::lock_guard   lock(RegistryMutex());
	Registry()[&core] = std::move(registration);
	return services;
}

}
