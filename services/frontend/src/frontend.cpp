#include <openloader/frontend/frontend.h>

#include <openloader/core/core.h>
#include <openloader/frontend/common.h>
#include <openloader/frontend/panel.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/gamedata/inventory.h>

namespace openloader::frontend {

namespace {

// The Inventory service's player page lookups for player page grid bindings,
// through the game-data services of the active core. Both services number
// their results the same way (0..10).
class InventoryPages final : public PanelPageSource {
public:
	D2RL::Panels::Result CheckPageOwner(const core::OwnerKey& owner, D2RL::Inventory::PageRegistrationHandle page) noexcept override {
		gamedata::GameDataServices* services = gamedata::GameDataServices::Current();
		if (services == nullptr) {
			return D2RL::Panels::Result::Unavailable;
		}
		return static_cast<D2RL::Panels::Result>(services->Inventory().CheckPageOwner(owner, page));
	}

	uint32_t ResolvePage(const core::OwnerKey& owner, D2RL::Inventory::PageRegistrationHandle page, PanelPageGrid& grid) noexcept override {
		gamedata::GameDataServices* services = gamedata::GameDataServices::Current();
		if (services == nullptr) {
			return static_cast<uint32_t>(D2RL::Inventory::Result::Unavailable);
		}
		gamedata::InventoryProvider::ResolvedPage resolved;
		const auto rc = services->Inventory().ResolvePage(owner, page, resolved);
		grid         = PanelPageGrid {resolved.player, resolved.width, resolved.height};
		return static_cast<uint32_t>(rc);
	}
};

InventoryPages g_pages;

}

PanelPageSource& InventoryPageSource() noexcept {
	return g_pages;
}

void register_frontend_services(core::Core& core) {
	(void)core;
}

}
