#include <openloader/core/service_family.h>

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/gamedata/gamedata.h>

#include "game_rule_game.h"
#include "item_game.h"
#include "units_inventory_game.h"

#include <memory>
#include <string>
#include <vector>

namespace openloader::core {

namespace {

using D2RL::Items::ContainerBit;
using D2RL::Items::ItemContainer;

// The grids the private host dispatches an item activation from today; needs a live check.
constexpr uint32_t HostDispatchedContainers = ContainerBit(ItemContainer::Inventory) | ContainerBit(ItemContainer::Cube) |
                                              ContainerBit(ItemContainer::PersonalStash) | ContainerBit(ItemContainer::SharedStash) |
                                              ContainerBit(ItemContainer::Belt) | ContainerBit(ItemContainer::CustomPage);

// ItemInteraction (17), Inventory (5), Item (15), and GameRule (11).
class ItemFamily final : public ServiceFamily, private internal::GameEventSink {
public:
	explicit ItemFamily(const ServiceFamilyContext& context) : context_(context), interaction_(HostDispatchedContainers) {}

	~ItemFamily() override {
		if (context_.events != nullptr && subscribed_) {
			context_.events->Unsubscribe(*this);
		}
		for (const D2RL::ServiceId id : enabled_) {
			context_.tables.Disable(id);
		}
		Release();
	}

	// True when it enabled at least one id.
	bool Enable() {
		if (context_.symbols == nullptr || context_.gamedata.runtime == nullptr) {
			Warn(context_.symbols == nullptr ? "The item services are not enabled: the host supplies no game symbol table."
			                                 : "The item services are not enabled: the host supplies no game runtime.");
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return false;
		}
		std::string missing;
		units_ = CreateGameUnits(*context_.symbols, context_.gamedata, missing);
		if (units_ == nullptr) {
			NotEnabled("Item interaction (service 17)", missing);
			return false;
		}
		context_.gamedata.units            = units_.get();
		context_.gamedata.itemInteractions = &interaction_;
		if (context_.tables.Enable(services->ItemInteractions())) {
			enabled_.push_back(D2RL::ServiceId::ItemInteraction);
			subscribed_ = context_.events != nullptr && context_.events->Subscribe(*this);
		}
		missing.clear();
		inventory_ = CreateInventoryGame(*context_.symbols, services->Inventory(), context_.threads, missing);
		if (inventory_ == nullptr) {
			NotEnabled("Inventory (service 5)", missing);
		} else {
			context_.gamedata.inventory = inventory_.get();
			if (context_.tables.Enable(services->Inventory())) {
				enabled_.push_back(D2RL::ServiceId::Inventory);
				if (!subscribed_ && context_.events != nullptr) {
					subscribed_ = context_.events->Subscribe(*this);
				}
			}
		}
		std::string itemMissing;
		items_ = CreateItemGame(*context_.symbols, *units_, itemMissing);
		if (items_ != nullptr) {
			context_.gamedata.items = items_.get();
			if (context_.tables.Enable(services->Items())) {
				enabled_.push_back(D2RL::ServiceId::Item);
			}
		} else {
			NotEnabled("Item (service 15)", itemMissing);
		}
		std::string gameRuleMissing;
		gameRules_ = CreateGameRuleGame(*context_.symbols, gameRuleMissing);
		if (gameRules_ != nullptr) {
			context_.gamedata.gameRules = gameRules_.get();
			if (context_.tables.Enable(services->GameRules())) {
				enabled_.push_back(D2RL::ServiceId::GameRule);
			}
		} else {
			NotEnabled("Game rules (service 11)", gameRuleMissing);
		}
		return !enabled_.empty();
	}

	bool onItemGridEvent(const ol_item_grid_event& event) noexcept override {
		if (event.structSize < OL_ITEM_GRID_EVENT_V1_SIZE || event.player == nullptr || event.item == nullptr ||
		    event.action != static_cast<uint32_t>(D2RL::ItemInteractions::Action::Activate)) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return false;
		}
		const GridEventInteractionGame::Scope scope(event);
		return services->ItemInteractions().Dispatch(event.player, event.item, static_cast<ItemContainer>(event.container), event.inventoryPage,
		                                             event.cellX, event.cellY);
	}

	void* onSavedPageLoadBegin(void* game, void* player) noexcept override {
		if (inventory_ == nullptr) {
			return nullptr;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr ? services->Inventory().SavedPageLoadBegin(game, player) : nullptr;
	}

	int32_t onSavedPagePlace(void* token, void* game, void* player, void** item, void** parentSlot) noexcept override {
		if (inventory_ == nullptr) {
			return 0;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr ? services->Inventory().SavedPagePlace(token, game, player, item, parentSlot) : 0;
	}

	int32_t onSavedPageLoadEnd(void* token, int32_t loadSucceeded) noexcept override {
		if (inventory_ == nullptr) {
			return 0;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr && services->Inventory().SavedPageLoadEnd(token, loadSucceeded != 0) ? 1 : 0;
	}

	int32_t onNativePageGridDimensions(uint32_t* width, uint32_t* height) noexcept override {
		if (inventory_ == nullptr || width == nullptr || height == nullptr) {
			return 0;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return 0;
		}
		uint32_t w = 0;
		uint32_t h = 0;
		if (!services->Inventory().NativeGridDimensions(w, h)) {
			return 0;
		}
		*width  = w;
		*height = h;
		return 1;
	}

	bool onCheckInventoryPage(intptr_t owner) noexcept override {
		if (inventory_ == nullptr || owner == 0) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr && services->Inventory().CheckInventoryPage(reinterpret_cast<void*>(owner));
	}

	uint32_t onInventoryResolvePage(uint64_t ownerToken, uint64_t page, ol_resolved_page* out) noexcept override {
		if (out != nullptr) {
			*out = {};
		}
		if (inventory_ == nullptr) {
			return kInventoryResultUnavailable;
		}
		if (out == nullptr) {
			return static_cast<uint32_t>(D2RL::Inventory::Result::InvalidArgument);
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInventoryResultUnavailable;
		}
		gamedata::InventoryProvider::ResolvedPage resolved {};
		const D2RL::Inventory::Result             rc = services->Inventory().ResolvePageByOwnerToken(ownerToken, page, resolved);
		if (rc == D2RL::Inventory::Result::Success) {
			out->player = resolved.player;
			out->width  = resolved.width;
			out->height = resolved.height;
		}
		return static_cast<uint32_t>(rc);
	}

	uint32_t onInventoryLocalPageMove(uint64_t ownerToken, uint64_t page, uint32_t kind, uint32_t x, uint32_t y) noexcept override {
		if (inventory_ == nullptr) {
			return kInventoryResultUnavailable;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInventoryResultUnavailable;
		}
		const auto mappedKind = gamedata::InventoryProvider::FromCompatMoveKind(kind);
		return static_cast<uint32_t>(services->Inventory().LocalPageMove(ownerToken, page, mappedKind, x, y));
	}

	uint32_t onInventoryMovePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept override {
		if (inventory_ == nullptr) {
			return kInventoryResultUnavailable;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInventoryResultUnavailable;
		}
		return static_cast<uint32_t>(services->Inventory().MovePageToStock(ownerToken, page, x, y));
	}

	uint32_t onInventoryMoveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept override {
		if (inventory_ == nullptr) {
			return kInventoryResultUnavailable;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInventoryResultUnavailable;
		}
		return static_cast<uint32_t>(services->Inventory().MoveStockToPage(ownerToken, page, x, y));
	}

	bool onInventoryAcquirePageUse(ol_page_use* out) noexcept override {
		if (out != nullptr) {
			*out = {};
		}
		if (inventory_ == nullptr || out == nullptr) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return false;
		}
		const gamedata::InventoryProvider::PageUse use = services->Inventory().AcquirePageUse();
		if (use.handle == 0) {
			return false;
		}
		*out = ol_page_use {use.handle, use.revision, use.width, use.height};
		return true;
	}

	void onInventoryReleasePageUse(const ol_page_use* use) noexcept override {
		if (inventory_ == nullptr || use == nullptr) {
			return;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return;
		}
		services->Inventory().ReleasePageUse(gamedata::InventoryProvider::PageUse {use->handle, use->revision, use->width, use->height});
	}

	bool onInventoryPageUseValid(const ol_page_use* use) noexcept override {
		if (inventory_ == nullptr || use == nullptr) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr &&
		       services->Inventory().PageUseValid(gamedata::InventoryProvider::PageUse {use->handle, use->revision, use->width, use->height});
	}

	bool onInventoryPageCellOf(void* item, const ol_page_use* use, int32_t* outX, int32_t* outY) noexcept override {
		if (outX != nullptr) {
			*outX = 0;
		}
		if (outY != nullptr) {
			*outY = 0;
		}
		if (inventory_ == nullptr || item == nullptr || use == nullptr || outX == nullptr || outY == nullptr) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr &&
		       services->Inventory().PageCellOf(item, gamedata::InventoryProvider::PageUse {use->handle, use->revision, use->width, use->height},
		                                        *outX, *outY);
	}

	bool onInventoryPageSnapshot(void* inventory, const ol_page_use* use, void** outItems, uint32_t capacity,
	                             uint32_t* outCount) noexcept override {
		if (outCount != nullptr) {
			*outCount = 0;
		}
		if (inventory_ == nullptr || inventory == nullptr || use == nullptr || outCount == nullptr) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr &&
		       services->Inventory().PageSnapshot(
		           inventory, gamedata::InventoryProvider::PageUse {use->handle, use->revision, use->width, use->height}, outItems, capacity,
		           *outCount);
	}

	bool onInventoryPageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept override {
		if (inventory_ == nullptr || inventory == nullptr || (count > 0 && items == nullptr)) {
			return false;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		return services != nullptr && services->Inventory().PageSnapshotConsistent(inventory, items, count);
	}

	int32_t onInventoryCharmContainerActive(uint8_t page) noexcept override {
		if (inventory_ == nullptr) {
			return -1;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return -1;
		}
		return services->Inventory().CharmContainerActive(page) ? 1 : 0;
	}

	uint32_t onInventoryInactiveCharmTint() noexcept override {
		if (inventory_ == nullptr) {
			return kInactiveCharmTintDefault;
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInactiveCharmTintDefault;
		}
		return gamedata::InventoryProvider::CompatInactiveCharmTint(services->Inventory().InactiveCharmTint());
	}

	uint32_t onInventoryEvaluateItemPolicy(uint64_t page, void* item, uint32_t reason, uint32_t* outDecision) noexcept override {
		if (outDecision != nullptr) {
			*outDecision = 1u;
		}
		if (inventory_ == nullptr) {
			return kInventoryResultUnavailable;
		}
		if (outDecision == nullptr) {
			return static_cast<uint32_t>(D2RL::Inventory::Result::InvalidArgument);
		}
		gamedata::GameDataServices* services = gamedata::GameDataServices::For(context_.core);
		if (services == nullptr) {
			return kInventoryResultUnavailable;
		}
		D2RL::Inventory::ItemPolicyDecision decision = D2RL::Inventory::ItemPolicyDecision::Unknown;
		const D2RL::Inventory::Result       rc =
		    services->Inventory().EvaluateItemPolicy(page, item, gamedata::InventoryProvider::FromCompatPolicyReason(reason), &decision);
		if (rc == D2RL::Inventory::Result::Success) {
			*outDecision = gamedata::InventoryProvider::ToCompatPolicyDecision(decision);
		}
		return static_cast<uint32_t>(rc);
	}

private:
	void Warn(const std::string& text) { context_.log.Write(LogLevel::Warn, text); }

	void NotEnabled(const char* service, const std::string& missing) {
		Warn(std::string(service) + " is not enabled: the game symbol " + missing + " is not bound.");
	}

	void Release() noexcept {
		if (context_.gamedata.units == units_.get()) {
			context_.gamedata.units = nullptr;
		}
		if (context_.gamedata.items == items_.get()) {
			context_.gamedata.items = nullptr;
		}
		if (context_.gamedata.itemInteractions == &interaction_) {
			context_.gamedata.itemInteractions = nullptr;
		}
		if (context_.gamedata.inventory == inventory_.get()) {
			context_.gamedata.inventory = nullptr;
		}
		if (context_.gamedata.gameRules == gameRules_.get()) {
			context_.gamedata.gameRules = nullptr;
		}
	}

	ServiceFamilyContext                     context_; // the context's members outlive the family
	GridEventInteractionGame                 interaction_;
	std::unique_ptr<gamedata::GameUnits>     units_;
	std::unique_ptr<gamedata::InventoryGame> inventory_;
	std::unique_ptr<gamedata::ItemGame>      items_;
	std::unique_ptr<gamedata::GameRuleGame>  gameRules_;
	std::vector<D2RL::ServiceId>             enabled_;
	bool                                     subscribed_ = false;
};

}

std::unique_ptr<ServiceFamily> CreateItemFamily(ServiceFamilyContext& context) {
	auto family = std::make_unique<ItemFamily>(context);
	return family->Enable() ? std::unique_ptr<ServiceFamily>(std::move(family)) : nullptr;
}

}
