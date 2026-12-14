#pragma once

#include <openloader/gamedata/game.h>
#include <openloader/gamedata/inventory.h>
#include <openloader/gamedata/item_interactions.h>
#include <openloader_internal/registry.h>

#include <cstdint>
#include <memory>
#include <string>

namespace openloader::internal {
class ThreadQueues;
}

namespace openloader::core {

struct GameSymbols;

// Each factory returns null when a game symbol does not resolve and sets missing to the first one that did not.
std::unique_ptr<gamedata::GameUnits>     CreateGameUnits(const GameSymbols& symbols, const gamedata::GameData& game, std::string& missing);
std::unique_ptr<gamedata::InventoryGame> CreateInventoryGame(const GameSymbols& symbols, gamedata::InventoryProvider& pages,
                                                             internal::ThreadQueues& threads, std::string& missing);

// The input source and modifiers of the grid event being dispatched on this thread are the host's own reading.
class GridEventInteractionGame final : public gamedata::ItemInteractionGame {
public:
	explicit GridEventInteractionGame(uint32_t supportedContainers) noexcept : supportedContainers_(supportedContainers) {}

	class Scope {
	public:
		explicit Scope(const ol_item_grid_event& event) noexcept;
		~Scope();
		Scope(const Scope&)            = delete;
		Scope& operator=(const Scope&) = delete;

	private:
		const ol_item_grid_event* previous_;
	};

	[[nodiscard]] D2RL::ItemInteractions::InputSource CurrentInputSource() noexcept override;
	[[nodiscard]] uint32_t CurrentModifiers() noexcept override;
	[[nodiscard]] uint32_t SupportedContainerMask() noexcept override { return supportedContainers_; }

private:
	uint32_t supportedContainers_;
};

}
