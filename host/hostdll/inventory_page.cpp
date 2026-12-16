// PRIVATE. svc.inventory.*, svc.panel.* and svc.shared_event.* thunks forwarding to ol_core_callbacks.

#include "host_internal.hpp"

#include <cstddef>
#include <type_traits>
#include <vector>

namespace olp::host {
namespace {

constexpr uint32_t kInvUnavailable = 3u;
constexpr uint32_t kGridNative = 0u;
constexpr uint32_t kTintYellow = 3u;

struct PageUse {
    uint64_t handle = 0;
    uint64_t revision = 0;
    uint32_t w = 0;
    uint32_t h = 0;
};

struct GridClaim {
    uint64_t owner = 0;
    uint64_t page = 0;
    void* grid = nullptr;
    bool set = false;
};

struct ResolvedPage {
    void* player = nullptr;
    uint32_t w = 0;
    uint32_t h = 0;
};

struct ItemList {
    void** items = nullptr;
    uint32_t count = 0;
};

static_assert(std::is_trivially_copyable_v<PageUse> && std::is_standard_layout_v<PageUse>);
static_assert(sizeof(PageUse) == sizeof(ol_page_use));
static_assert(offsetof(PageUse, handle) == offsetof(ol_page_use, handle));
static_assert(offsetof(PageUse, revision) == offsetof(ol_page_use, revision));
static_assert(offsetof(PageUse, w) == offsetof(ol_page_use, width));
static_assert(offsetof(PageUse, h) == offsetof(ol_page_use, height));

static_assert(sizeof(ResolvedPage) == sizeof(ol_resolved_page));
static_assert(offsetof(ResolvedPage, player) == offsetof(ol_resolved_page, player));
static_assert(offsetof(ResolvedPage, w) == offsetof(ol_resolved_page, width));
static_assert(offsetof(ResolvedPage, h) == offsetof(ol_resolved_page, height));

static_assert(sizeof(GridClaim) == 32u && sizeof(GridClaim) == sizeof(ol_grid_claim));
static_assert(offsetof(GridClaim, owner) == offsetof(ol_grid_claim, ownerToken));
static_assert(offsetof(GridClaim, page) == offsetof(ol_grid_claim, page));
static_assert(offsetof(GridClaim, grid) == offsetof(ol_grid_claim, grid));
static_assert(offsetof(GridClaim, set) == offsetof(ol_grid_claim, isSet));

void* savedPageLoadBegin(void* game, void* player) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onSavedPageLoadBegin) || !cb.onSavedPageLoadBegin) return nullptr;
    return cb.onSavedPageLoadBegin(game, player);
}

int32_t savedPagePlace(void* token, void* game, void* player, void** item, void** parentSlot) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onSavedPagePlace) || !cb.onSavedPagePlace) return 0;
    return cb.onSavedPagePlace(token, game, player, item, parentSlot);
}

bool savedPageLoadEnd(void* token, bool loadSucceeded) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onSavedPageLoadEnd) || !cb.onSavedPageLoadEnd) return false;
    return cb.onSavedPageLoadEnd(token, loadSucceeded ? 1 : 0) != 0;
}

bool nativeGridDimensions(uint32_t* width, uint32_t* height) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onNativePageGridDimensions) || !cb.onNativePageGridDimensions)
        return false;
    return cb.onNativePageGridDimensions(width, height) != 0;
}

uint32_t resolvePage(uint64_t ownerToken, uint64_t page, ResolvedPage* out) noexcept {
    if (out) *out = {};
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryResolvePage) || !cb.onInventoryResolvePage)
        return kInvUnavailable;
    ol_resolved_page tmp{};
    const uint32_t result = cb.onInventoryResolvePage(ownerToken, page, out ? &tmp : nullptr);
    if (out) *out = {tmp.player, tmp.width, tmp.height};
    return result;
}

uint32_t localPageMove(uint64_t ownerToken, uint64_t page, uint32_t kind, uint32_t x, uint32_t y) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryLocalPageMove) || !cb.onInventoryLocalPageMove)
        return kInvUnavailable;
    return cb.onInventoryLocalPageMove(ownerToken, page, kind, x, y);
}

uint32_t movePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryMovePageToStock) || !cb.onInventoryMovePageToStock)
        return kInvUnavailable;
    return cb.onInventoryMovePageToStock(ownerToken, page, x, y);
}

uint32_t moveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryMoveStockToPage) || !cb.onInventoryMoveStockToPage)
        return kInvUnavailable;
    return cb.onInventoryMoveStockToPage(ownerToken, page, x, y);
}

PageUse acquirePageUse() noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryAcquirePageUse) || !cb.onInventoryAcquirePageUse)
        return {};
    ol_page_use tmp{};
    if (!cb.onInventoryAcquirePageUse(&tmp)) return {};
    return {tmp.handle, tmp.revision, tmp.width, tmp.height};
}

void releasePageUse(PageUse use) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryReleasePageUse) || !cb.onInventoryReleasePageUse)
        return;
    const ol_page_use tmp{use.handle, use.revision, use.w, use.h};
    cb.onInventoryReleasePageUse(&tmp);
}

bool pageUseValid(PageUse use) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryPageUseValid) || !cb.onInventoryPageUseValid)
        return false;
    const ol_page_use tmp{use.handle, use.revision, use.w, use.h};
    return cb.onInventoryPageUseValid(&tmp);
}

bool pageCellOf(void* item, PageUse use, int32_t* outX, int32_t* outY) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryPageCellOf) || !cb.onInventoryPageCellOf)
        return false;
    const ol_page_use tmp{use.handle, use.revision, use.w, use.h};
    return cb.onInventoryPageCellOf(item, &tmp, outX, outY);
}

bool pageSnapshot(void* inv, PageUse use, ItemList* out) noexcept {
    if (!out) return false;
    *out = {};
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryPageSnapshot) || !cb.onInventoryPageSnapshot)
        return false;
    thread_local std::vector<void*> tlsItems;
    try {
        if (tlsItems.size() < 64u) tlsItems.resize(64u);
    } catch (...) {
        return false;
    }
    const ol_page_use tmp{use.handle, use.revision, use.w, use.h};
    uint32_t count = 0;
    bool ok = cb.onInventoryPageSnapshot(inv, &tmp, tlsItems.data(), static_cast<uint32_t>(tlsItems.size()), &count);
    if (count > tlsItems.size()) {
        try {
            tlsItems.resize(count);
        } catch (...) {
            return false;
        }
        count = 0;
        ok = cb.onInventoryPageSnapshot(inv, &tmp, tlsItems.data(), static_cast<uint32_t>(tlsItems.size()), &count);
    }
    if (!ok || count > tlsItems.size()) return false;
    out->items = count ? tlsItems.data() : nullptr;
    out->count = count;
    return true;
}

bool pageSnapshotConsistent(void* inv, const ItemList* list) noexcept {
    if (!list) return false;
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryPageSnapshotConsistent) ||
        !cb.onInventoryPageSnapshotConsistent)
        return false;
    return cb.onInventoryPageSnapshotConsistent(inv, list->items, list->count);
}

bool charmContainerActive(uint8_t page) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryCharmContainerActive) ||
        !cb.onInventoryCharmContainerActive)
        return page == 0;
    return cb.onInventoryCharmContainerActive(page);
}

uint32_t inactiveCharmTint() noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryInactiveCharmTint) || !cb.onInventoryInactiveCharmTint)
        return kTintYellow;
    return cb.onInventoryInactiveCharmTint();
}

uint32_t evaluateItemPolicy(uint64_t page, void* item, uint32_t reason, uint32_t* decision) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onInventoryEvaluateItemPolicy) || !cb.onInventoryEvaluateItemPolicy)
        return kInvUnavailable;
    return cb.onInventoryEvaluateItemPolicy(page, item, reason, decision);
}

uint32_t classifyGridWidget(void* grid, GridClaim* out) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelClassifyGridWidget) || !cb.onPanelClassifyGridWidget) {
        if (out) *out = {};
        return kGridNative;
    }
    ol_grid_claim tmp{};
    const uint32_t result = cb.onPanelClassifyGridWidget(grid, out ? &tmp : nullptr);
    if (out) *out = {tmp.ownerToken, tmp.page, tmp.grid, tmp.isSet != 0};
    return result;
}

uint32_t applyPageGrid(void* grid, const ResolvedPage* page) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelApplyPageGrid) || !cb.onPanelApplyPageGrid) return 1u;
    if (!page) return cb.onPanelApplyPageGrid(grid, nullptr);
    const ol_resolved_page tmp{page->player, page->w, page->h};
    return cb.onPanelApplyPageGrid(grid, &tmp);
}

bool gridAcceptsPage(void* grid, const ResolvedPage* page) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelGridAcceptsPage) || !cb.onPanelGridAcceptsPage)
        return false;
    if (!page) return cb.onPanelGridAcceptsPage(grid, nullptr);
    const ol_resolved_page tmp{page->player, page->w, page->h};
    return cb.onPanelGridAcceptsPage(grid, &tmp);
}

bool playerPageOpenWithStockInventory() noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelPlayerPageOpenWithStockInventory) ||
        !cb.onPanelPlayerPageOpenWithStockInventory)
        return false;
    return cb.onPanelPlayerPageOpenWithStockInventory();
}

bool runItemTooltipListeners(void* item, ol_item_tooltip_contribution_visitor_fn visitor, void* userData) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onSharedEventRunItemTooltipListeners) ||
        !cb.onSharedEventRunItemTooltipListeners)
        return false;
    return cb.onSharedEventRunItemTooltipListeners(item, visitor, userData);
}

uint8_t OL_CALL visitChildLayouts(uint32_t stockPanel, uint8_t controllerLayout,
                                  ol_panel_child_layout_visitor_fn visitor, void* visitorUserData) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelVisitChildLayouts) || !cb.onPanelVisitChildLayouts)
        return 0u;
    return cb.onPanelVisitChildLayouts(nullptr, stockPanel, controllerLayout, visitor, visitorUserData);
}

uint8_t OL_CALL visitControllerRoutes(uint8_t clearDirty, ol_panel_controller_route_visitor_fn visitor,
                                      void* visitorUserData) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelVisitControllerRoutes) || !cb.onPanelVisitControllerRoutes)
        return 0u;
    return cb.onPanelVisitControllerRoutes(nullptr, clearDirty, visitor, visitorUserData);
}

uint8_t OL_CALL setControllerRouteActive(uint8_t active) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPanelSetControllerRouteActive) ||
        !cb.onPanelSetControllerRouteActive)
        return 0u;
    return cb.onPanelSetControllerRouteActive(nullptr, active);
}

}  // namespace

const olp_binding* inventoryPageBindings(size_t* count) {
    static const olp_binding kBindings[] = {
        {"svc.inventory.saved_page_load_begin", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&savedPageLoadBegin)},
        {"svc.inventory.saved_page_place", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&savedPagePlace)},
        {"svc.inventory.saved_page_load_end", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&savedPageLoadEnd)},
        {"svc.inventory.native_grid_dimensions", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&nativeGridDimensions)},
        {"svc.inventory.resolve_page", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&resolvePage)},
        {"svc.inventory.local_page_move", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&localPageMove)},
        {"svc.inventory.move_page_to_stock", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&movePageToStock)},
        {"svc.inventory.move_stock_to_page", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&moveStockToPage)},
        {"svc.inventory.acquire_page_use", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&acquirePageUse)},
        {"svc.inventory.release_page_use", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&releasePageUse)},
        {"svc.inventory.page_use_valid", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&pageUseValid)},
        {"svc.inventory.page_cell_of", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&pageCellOf)},
        {"svc.inventory.page_snapshot", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&pageSnapshot)},
        {"svc.inventory.page_snapshot_consistent", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&pageSnapshotConsistent)},
        {"svc.inventory.charm_container_active", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&charmContainerActive)},
        {"svc.inventory.inactive_charm_tint", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&inactiveCharmTint)},
        {"svc.inventory.evaluate_item_policy", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&evaluateItemPolicy)},
        {"svc.panel.classify_grid_widget", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&classifyGridWidget)},
        {"svc.panel.apply_page_grid", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&applyPageGrid)},
        {"svc.panel.grid_accepts_page", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&gridAcceptsPage)},
        {"svc.panel.player_page_open_with_stock_inventory", OLP_BIND_FN, 0,
         reinterpret_cast<intptr_t>(&playerPageOpenWithStockInventory)},
        {"svc.panel.visit_child_layouts", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&visitChildLayouts)},
        {"svc.panel.visit_controller_routes", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&visitControllerRoutes)},
        {"svc.panel.set_controller_route_active", OLP_BIND_FN, 0,
         reinterpret_cast<intptr_t>(&setControllerRouteActive)},
        {"svc.shared_event.run_item_tooltip_listeners", OLP_BIND_FN, 0,
         reinterpret_cast<intptr_t>(&runItemTooltipListeners)},
    };
    if (count) *count = sizeof kBindings / sizeof kBindings[0];
    return kBindings;
}

}  // namespace olp::host
