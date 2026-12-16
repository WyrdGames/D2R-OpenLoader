// PRIVATE. Verifies svc.inventory.*, svc.panel.* and svc.shared_event.* thunks forward ol_core_callbacks and fail closed.

#include "host_internal.hpp"

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

const olp_binding* findBinding(const olp_binding* table, size_t count, const char* name) {
    for (size_t i = 0; i < count; ++i) {
        if (table[i].name && std::strcmp(table[i].name, name) == 0) return &table[i];
    }
    return nullptr;
}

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

}  // namespace

namespace olp::host {

Session& session() {
    static Session s;
    return s;
}

}  // namespace olp::host

int main() {
    using BeginFn = void* (*)(void*, void*);
    using PlaceFn = int32_t (*)(void*, void*, void*, void**, void**);
    using EndFn = bool (*)(void*, bool);
    using DimsFn = bool (*)(uint32_t*, uint32_t*);
    using ResolvePageFn = uint32_t (*)(uint64_t, uint64_t, ResolvedPage*);
    using LocalPageMoveFn = uint32_t (*)(uint64_t, uint64_t, uint32_t, uint32_t, uint32_t);
    using MoveStockFn = uint32_t (*)(uint64_t, uint64_t, int32_t, int32_t);
    using AcquirePageUseFn = PageUse (*)();
    using ReleasePageUseFn = void (*)(PageUse);
    using PageUseValidFn = bool (*)(PageUse);
    using PageCellOfFn = bool (*)(void*, PageUse, int32_t*, int32_t*);
    using PageSnapshotFn = bool (*)(void*, PageUse, ItemList*);
    using PageSnapshotConsistentFn = bool (*)(void*, const ItemList*);
    using CharmActiveFn = bool (*)(uint8_t);
    using InactiveTintFn = uint32_t (*)();
    using EvalPolicyFn = uint32_t (*)(uint64_t, void*, uint32_t, uint32_t*);
    using ClassifyGridFn = uint32_t (*)(void*, GridClaim*);
    using ApplyPageGridFn = uint32_t (*)(void*, const ResolvedPage*);
    using GridAcceptsPageFn = bool (*)(void*, const ResolvedPage*);
    using PlayerPageOpenFn = bool (*)();
    using VisitChildLayoutsFn = uint8_t (OL_CALL*)(uint32_t, uint8_t, ol_panel_child_layout_visitor_fn, void*);
    using VisitControllerRoutesFn = uint8_t (OL_CALL*)(uint8_t, ol_panel_controller_route_visitor_fn, void*);
    using SetControllerRouteActiveFn = uint8_t (OL_CALL*)(uint8_t);
    using TooltipListenersFn = bool (*)(void*, ol_item_tooltip_contribution_visitor_fn, void*);

    static_assert(sizeof(ol_panel_controller_route) == 40u);
    static_assert(offsetof(ol_core_callbacks, onPanelVisitControllerRoutes) == 352u);
    static_assert(offsetof(ol_core_callbacks, onPanelSetControllerRouteActive) == 360u);
    static_assert(sizeof(ol_item_tooltip_contribution) == 48u);
    static_assert(OL_ITEM_TOOLTIP_CONTRIBUTION_V1_SIZE == 32u);

    size_t count = 0;
    const olp_binding* bindings = olp::host::inventoryPageBindings(&count);
    check(bindings != nullptr && count == 25, "inventoryPageBindings returns 25 entries");

    const auto requireFn = [&](const char* name) -> intptr_t {
        const olp_binding* entry = findBinding(bindings, count, name);
        const bool ok = entry && entry->kind == OLP_BIND_FN && entry->value != 0;
        check(ok, name);
        return ok ? entry->value : 0;
    };

    auto beginFn = reinterpret_cast<BeginFn>(requireFn("svc.inventory.saved_page_load_begin"));
    auto placeFn = reinterpret_cast<PlaceFn>(requireFn("svc.inventory.saved_page_place"));
    auto endFn = reinterpret_cast<EndFn>(requireFn("svc.inventory.saved_page_load_end"));
    auto dimsFn = reinterpret_cast<DimsFn>(requireFn("svc.inventory.native_grid_dimensions"));
    auto resolveFn = reinterpret_cast<ResolvePageFn>(requireFn("svc.inventory.resolve_page"));
    auto localMoveFn = reinterpret_cast<LocalPageMoveFn>(requireFn("svc.inventory.local_page_move"));
    auto pageToStockFn = reinterpret_cast<MoveStockFn>(requireFn("svc.inventory.move_page_to_stock"));
    auto stockToPageFn = reinterpret_cast<MoveStockFn>(requireFn("svc.inventory.move_stock_to_page"));
    auto acquireFn = reinterpret_cast<AcquirePageUseFn>(requireFn("svc.inventory.acquire_page_use"));
    auto releaseFn = reinterpret_cast<ReleasePageUseFn>(requireFn("svc.inventory.release_page_use"));
    auto validFn = reinterpret_cast<PageUseValidFn>(requireFn("svc.inventory.page_use_valid"));
    auto cellOfFn = reinterpret_cast<PageCellOfFn>(requireFn("svc.inventory.page_cell_of"));
    auto snapshotFn = reinterpret_cast<PageSnapshotFn>(requireFn("svc.inventory.page_snapshot"));
    auto consistentFn = reinterpret_cast<PageSnapshotConsistentFn>(requireFn("svc.inventory.page_snapshot_consistent"));
    auto charmActiveFn = reinterpret_cast<CharmActiveFn>(requireFn("svc.inventory.charm_container_active"));
    auto inactiveTintFn = reinterpret_cast<InactiveTintFn>(requireFn("svc.inventory.inactive_charm_tint"));
    auto evalPolicyFn = reinterpret_cast<EvalPolicyFn>(requireFn("svc.inventory.evaluate_item_policy"));
    auto classifyGridFn = reinterpret_cast<ClassifyGridFn>(requireFn("svc.panel.classify_grid_widget"));
    auto applyGridFn = reinterpret_cast<ApplyPageGridFn>(requireFn("svc.panel.apply_page_grid"));
    auto acceptsPageFn = reinterpret_cast<GridAcceptsPageFn>(requireFn("svc.panel.grid_accepts_page"));
    auto playerPageOpenFn = reinterpret_cast<PlayerPageOpenFn>(requireFn("svc.panel.player_page_open_with_stock_inventory"));
    auto visitChildLayoutsFn = reinterpret_cast<VisitChildLayoutsFn>(requireFn("svc.panel.visit_child_layouts"));
    auto visitControllerRoutesFn =
        reinterpret_cast<VisitControllerRoutesFn>(requireFn("svc.panel.visit_controller_routes"));
    auto setControllerRouteActiveFn =
        reinterpret_cast<SetControllerRouteActiveFn>(requireFn("svc.panel.set_controller_route_active"));
    auto tooltipFn = reinterpret_cast<TooltipListenersFn>(requireFn("svc.shared_event.run_item_tooltip_listeners"));

    if (g_failures) {
        std::printf("FAIL inventory_page_test (%d failures)\n", g_failures);
        return 1;
    }

    void* const fakeGame = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1000));
    void* const fakePlayer = reinterpret_cast<void*>(static_cast<uintptr_t>(0x2000));
    void* const fakeToken = reinterpret_cast<void*>(static_cast<uintptr_t>(0x3000));
    void* fakeItem = reinterpret_cast<void*>(static_cast<uintptr_t>(0x4000));
    void* fakeSlot = reinterpret_cast<void*>(static_cast<uintptr_t>(0x5000));
    void* const fakeInv = reinterpret_cast<void*>(static_cast<uintptr_t>(0x6000));
    void* const fakeGrid = reinterpret_cast<void*>(static_cast<uintptr_t>(0x7000));
    void* const fakeUserData = reinterpret_cast<void*>(static_cast<uintptr_t>(0x8000));
    uint32_t width = 0;
    uint32_t height = 0;

    auto& cb = olp::host::session().callbacks;
    cb = {};
    cb.structSize = sizeof(ol_core_callbacks);

    check(beginFn(fakeGame, fakePlayer) == nullptr, "null onSavedPageLoadBegin returns nullptr");
    check(placeFn(fakeToken, fakeGame, fakePlayer, &fakeItem, &fakeSlot) == 0, "null onSavedPagePlace returns 0");
    check(!endFn(fakeToken, true), "null onSavedPageLoadEnd returns false");
    check(!dimsFn(&width, &height), "null onNativePageGridDimensions returns false");

    ResolvedPage rp{};
    check(resolveFn(1u, 2u, &rp) == 3u, "null onInventoryResolvePage returns kUnavailable");
    check(localMoveFn(1u, 2u, 0u, 3u, 4u) == 3u, "null onInventoryLocalPageMove returns kUnavailable");
    check(pageToStockFn(1u, 2u, 3, 4) == 3u, "null onInventoryMovePageToStock returns kUnavailable");
    check(stockToPageFn(1u, 2u, 3, 4) == 3u, "null onInventoryMoveStockToPage returns kUnavailable");
    const PageUse emptyUse = acquireFn();
    check(emptyUse.handle == 0 && emptyUse.revision == 0 && emptyUse.w == 0 && emptyUse.h == 0,
          "null onInventoryAcquirePageUse returns empty PageUse");
    releaseFn(PageUse{1u, 2u, 10u, 4u});
    check(!validFn(PageUse{1u, 2u, 10u, 4u}), "null onInventoryPageUseValid returns false");
    int32_t cellX = -1, cellY = -1;
    check(!cellOfFn(fakeItem, PageUse{1u, 2u, 10u, 4u}, &cellX, &cellY), "null onInventoryPageCellOf returns false");
    ItemList snapList{&fakeItem, 99u};
    check(!snapshotFn(fakeInv, PageUse{1u, 2u, 10u, 4u}, &snapList) && snapList.items == nullptr && snapList.count == 0,
          "null onInventoryPageSnapshot returns false and zeroes ItemList");
    check(!consistentFn(fakeInv, &snapList), "null onInventoryPageSnapshotConsistent returns false");
    check(charmActiveFn(0u) && !charmActiveFn(6u), "null onInventoryCharmContainerActive defaults to page == 0");
    check(inactiveTintFn() == 3u, "null onInventoryInactiveCharmTint returns 3 (Yellow)");
    uint32_t decision = 99u;
    check(evalPolicyFn(6u, fakeItem, 0u, &decision) == 3u, "null onInventoryEvaluateItemPolicy returns kUnavailable");
    GridClaim dirtyClaim{11u, 22u, fakeGrid, true};
    check(classifyGridFn(fakeGrid, &dirtyClaim) == 0u && dirtyClaim.owner == 0u && dirtyClaim.page == 0u &&
              dirtyClaim.grid == nullptr && !dirtyClaim.set,
          "null onPanelClassifyGridWidget returns kNative and zeroes GridClaim");
    check(applyGridFn(fakeGrid, &rp) == 1u, "null onPanelApplyPageGrid returns 1");
    check(!acceptsPageFn(fakeGrid, &rp), "null onPanelGridAcceptsPage returns false");
    check(!playerPageOpenFn(), "null onPanelPlayerPageOpenWithStockInventory returns false");
    check(visitChildLayoutsFn(3u, 1u, nullptr, fakeUserData) == 0u, "null onPanelVisitChildLayouts returns 0");
    check(visitControllerRoutesFn(1u, nullptr, fakeUserData) == 0u, "null onPanelVisitControllerRoutes returns 0");
    check(setControllerRouteActiveFn(1u) == 0u, "null onPanelSetControllerRouteActive returns 0");
    check(!tooltipFn(fakeItem, nullptr, fakeUserData), "null onSharedEventRunItemTooltipListeners returns false");

    static int beginCalls = 0, placeCalls = 0, endCalls = 0, dimsCalls = 0;
    static int resolveCalls = 0, localMoveCalls = 0, pageToStockCalls = 0, stockToPageCalls = 0;
    static int acquireCalls = 0, releaseCalls = 0, validCalls = 0, cellOfCalls = 0;
    static int snapshotCalls = 0, consistentCalls = 0, charmActiveCalls = 0, tintCalls = 0, policyCalls = 0;
    static int classifyCalls = 0, applyGridCalls = 0, acceptsPageCalls = 0, playerOpenCalls = 0, tooltipCalls = 0;
    static int visitChildCalls = 0, childLayoutVisitorCalls = 0;
    static int visitRoutesCalls = 0, routeVisitorCalls = 0, setRouteActiveCalls = 0;
    static void* seenChildUserData = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    static void* seenRouteUserData = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    static void* seenSetActiveUserData = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    static uint8_t seenClearDirty = 0xFFu;
    static uint8_t seenRouteActiveArg = 0xFFu;
    static uint8_t visitRoutesReturnValue = 1u;
    static uint8_t setRouteActiveReturnValue = 1u;
    static ol_panel_controller_route seenRoute{};
    static uint32_t seenStockPanel = 0;
    static uint8_t seenControllerLayout = 0;
    static const char* seenChildLayoutName = nullptr;
    static void* seenGame = nullptr;
    static void* seenPlayer = nullptr;
    static void* seenToken = nullptr;
    static void** seenItem = nullptr;
    static void** seenSlot = nullptr;
    static int32_t seenSucceeded = -1;
    static int32_t endReturnValue = 1;
    static int32_t dimsReturnValue = 1;
    static bool acquireOk = true;
    static uint32_t snapshotTargetCount = 2u;
    static uint8_t classifyIsSetValue = 1u;
    static ol_page_use seenPageUse{};
    static ol_resolved_page seenResolvedPage{};
    static uint64_t seenOwner = 0, seenPage = 0;
    static uint32_t seenMoveKind = 0, seenUx = 0, seenUy = 0;
    static int32_t seenIx = 0, seenIy = 0;
    static uint32_t seenReason = 0;
    static uint8_t seenCharmPage = 0;
    static uint32_t seenConsistentCount = 0;
    static void* const* seenConsistentItems = nullptr;
    static int visitorCalls = 0;
    static ol_item_tooltip_contribution seenTooltip{};

    cb.onSavedPageLoadBegin = [](void* game, void* player) noexcept -> void* {
        ++beginCalls;
        seenGame = game;
        seenPlayer = player;
        return reinterpret_cast<void*>(static_cast<uintptr_t>(0x3000));
    };
    cb.onSavedPagePlace = [](void* token, void* game, void* player, void** item, void** parentSlot) noexcept -> int32_t {
        ++placeCalls;
        seenToken = token;
        seenGame = game;
        seenPlayer = player;
        seenItem = item;
        seenSlot = parentSlot;
        return 7;
    };
    cb.onSavedPageLoadEnd = [](void* token, int32_t loadSucceeded) noexcept -> int32_t {
        ++endCalls;
        seenToken = token;
        seenSucceeded = loadSucceeded;
        return endReturnValue;
    };
    cb.onNativePageGridDimensions = [](uint32_t* w, uint32_t* h) noexcept -> int32_t {
        ++dimsCalls;
        if (w) *w = 10u;
        if (h) *h = 4u;
        return dimsReturnValue;
    };
    cb.onInventoryResolvePage = [](uint64_t owner, uint64_t page, ol_resolved_page* out) noexcept -> uint32_t {
        ++resolveCalls;
        seenOwner = owner;
        seenPage = page;
        if (out) {
            out->player = reinterpret_cast<void*>(static_cast<uintptr_t>(0x2000));
            out->width = 10u;
            out->height = 8u;
        }
        return 0u;
    };
    cb.onInventoryLocalPageMove = [](uint64_t owner, uint64_t page, uint32_t kind, uint32_t x, uint32_t y) noexcept -> uint32_t {
        ++localMoveCalls;
        seenOwner = owner;
        seenPage = page;
        seenMoveKind = kind;
        seenUx = x;
        seenUy = y;
        return 11u;
    };
    cb.onInventoryMovePageToStock = [](uint64_t owner, uint64_t page, int32_t x, int32_t y) noexcept -> uint32_t {
        ++pageToStockCalls;
        seenOwner = owner;
        seenPage = page;
        seenIx = x;
        seenIy = y;
        return 0u;
    };
    cb.onInventoryMoveStockToPage = [](uint64_t owner, uint64_t page, int32_t x, int32_t y) noexcept -> uint32_t {
        ++stockToPageCalls;
        seenOwner = owner;
        seenPage = page;
        seenIx = x;
        seenIy = y;
        return 0u;
    };
    cb.onInventoryAcquirePageUse = [](ol_page_use* out) noexcept -> bool {
        ++acquireCalls;
        if (!acquireOk || !out) return false;
        *out = {42u, 7u, 10u, 8u};
        return true;
    };
    cb.onInventoryReleasePageUse = [](const ol_page_use* use) noexcept {
        ++releaseCalls;
        if (use) seenPageUse = *use;
    };
    cb.onInventoryPageUseValid = [](const ol_page_use* use) noexcept -> bool {
        ++validCalls;
        if (use) seenPageUse = *use;
        return use && use->handle == 42u && use->revision == 7u;
    };
    cb.onInventoryPageCellOf = [](void*, const ol_page_use* use, int32_t* outX, int32_t* outY) noexcept -> bool {
        ++cellOfCalls;
        if (use) seenPageUse = *use;
        if (outX) *outX = 5;
        if (outY) *outY = 3;
        return true;
    };
    cb.onInventoryPageSnapshot = [](void*, const ol_page_use* use, void** outItems, uint32_t cap,
                                    uint32_t* outCount) noexcept -> bool {
        ++snapshotCalls;
        if (use) seenPageUse = *use;
        if (outCount) *outCount = snapshotTargetCount;
        if (snapshotTargetCount > cap) return false;
        for (uint32_t i = 0; i < snapshotTargetCount; ++i)
            outItems[i] = reinterpret_cast<void*>(static_cast<uintptr_t>(0xA000u + i));
        return true;
    };
    cb.onInventoryPageSnapshotConsistent = [](void*, void* const* items, uint32_t cnt) noexcept -> bool {
        ++consistentCalls;
        seenConsistentItems = items;
        seenConsistentCount = cnt;
        return true;
    };
    cb.onInventoryCharmContainerActive = [](uint8_t page) noexcept -> bool {
        ++charmActiveCalls;
        seenCharmPage = page;
        return page == 6u;
    };
    cb.onInventoryInactiveCharmTint = []() noexcept -> uint32_t {
        ++tintCalls;
        return 4u;
    };
    cb.onInventoryEvaluateItemPolicy = [](uint64_t page, void*, uint32_t reason, uint32_t* outDecision) noexcept -> uint32_t {
        ++policyCalls;
        seenPage = page;
        seenReason = reason;
        if (outDecision) *outDecision = 0u;
        return 0u;
    };
    cb.onPanelClassifyGridWidget = [](void* grid, ol_grid_claim* out) noexcept -> uint32_t {
        ++classifyCalls;
        if (out) {
            out->ownerToken = 101u;
            out->page = 6u;
            out->grid = grid;
            out->isSet = classifyIsSetValue;
        }
        return 1u;
    };
    cb.onPanelApplyPageGrid = [](void*, const ol_resolved_page* page) noexcept -> uint32_t {
        ++applyGridCalls;
        if (page) seenResolvedPage = *page;
        return 0u;
    };
    cb.onPanelGridAcceptsPage = [](void*, const ol_resolved_page* page) noexcept -> bool {
        ++acceptsPageCalls;
        if (page) seenResolvedPage = *page;
        return page && page->width == 10u && page->height == 8u;
    };
    cb.onPanelPlayerPageOpenWithStockInventory = []() noexcept -> bool {
        ++playerOpenCalls;
        return true;
    };
    cb.onPanelVisitChildLayouts = [](void* userData, uint32_t stockPanel, uint8_t controllerLayout,
                                     ol_panel_child_layout_visitor_fn visitor, void* visitorUserData) noexcept -> uint8_t {
        ++visitChildCalls;
        seenChildUserData = userData;
        seenStockPanel = stockPanel;
        seenControllerLayout = controllerLayout;
        if (visitor) visitor("PanelChildLayout", visitorUserData);
        return 1u;
    };
    cb.onPanelVisitControllerRoutes = [](void* userData, uint8_t clearDirty,
                                         ol_panel_controller_route_visitor_fn visitor,
                                         void* visitorUserData) noexcept -> uint8_t {
        ++visitRoutesCalls;
        seenRouteUserData = userData;
        seenClearDirty = clearDirty;
        if (visitor) {
            ol_panel_controller_route route{};
            route.structSize = sizeof route;
            route.placement = 1u;
            route.flags = 1u;
            route.panelName = "ExtraStashPanel";
            route.labelKey = "@ExtraStash";
            route.dirty = clearDirty ? 0u : 1u;
            route.applied = 1u;
            route.active = 1u;
            visitor(&route, visitorUserData);
        }
        return visitRoutesReturnValue;
    };
    cb.onPanelSetControllerRouteActive = [](void* userData, uint8_t active) noexcept -> uint8_t {
        ++setRouteActiveCalls;
        seenSetActiveUserData = userData;
        seenRouteActiveArg = active;
        return setRouteActiveReturnValue;
    };
    cb.onSharedEventRunItemTooltipListeners = [](void*, ol_item_tooltip_contribution_visitor_fn visitor,
                                                 void* userData) noexcept -> bool {
        ++tooltipCalls;
        if (visitor) {
            ol_item_tooltip_contribution contrib{};
            contrib.structSize = sizeof contrib;
            contrib.placement = 2u;
            contrib.priority = 10;
            contrib.text = "custom-line";
            contrib.anchor = "anchor-key";
            contrib.region = 2u;
            contrib.anchorId = 7u;
            contrib.fallback = 1u;
            contrib.slot = -3;
            visitor(&contrib, userData);
        }
        return true;
    };

    void* gotToken = beginFn(fakeGame, fakePlayer);
    check(gotToken == fakeToken && beginCalls == 1 && seenGame == fakeGame && seenPlayer == fakePlayer,
          "saved_page_load_begin forwards args and returns token");
    const int32_t placeRc = placeFn(fakeToken, fakeGame, fakePlayer, &fakeItem, &fakeSlot);
    check(placeRc == 7 && placeCalls == 1 && seenToken == fakeToken && seenItem == &fakeItem && seenSlot == &fakeSlot,
          "saved_page_place forwards all args and returns status");
    endReturnValue = 1;
    check(endFn(fakeToken, true) && endCalls == 1 && seenSucceeded == 1, "saved_page_load_end forwards true");
    dimsReturnValue = 1;
    check(dimsFn(&width, &height) && dimsCalls == 1 && width == 10u && height == 4u,
          "native_grid_dimensions forwards pointers");

    rp = {};
    check(resolveFn(77u, 6u, &rp) == 0u && resolveCalls == 1 && seenOwner == 77u && seenPage == 6u &&
              rp.player == fakePlayer && rp.w == 10u && rp.h == 8u,
          "resolve_page forwards args and populates ResolvedPage");
    check(localMoveFn(77u, 6u, 1u, 3u, 5u) == 11u && localMoveCalls == 1 && seenMoveKind == 1u && seenUx == 3u &&
              seenUy == 5u,
          "local_page_move forwards all args");
    check(pageToStockFn(77u, 6u, 2, 4) == 0u && pageToStockCalls == 1 && seenIx == 2 && seenIy == 4,
          "move_page_to_stock forwards all args");
    check(stockToPageFn(77u, 6u, 6, 7) == 0u && stockToPageCalls == 1 && seenIx == 6 && seenIy == 7,
          "move_stock_to_page forwards all args");

    acquireOk = true;
    const PageUse gotUse = acquireFn();
    check(acquireCalls == 1 && gotUse.handle == 42u && gotUse.revision == 7u && gotUse.w == 10u && gotUse.h == 8u,
          "acquire_page_use returns PageUse by value");
    acquireOk = false;
    const PageUse failedUse = acquireFn();
    check(acquireCalls == 2 && failedUse.handle == 0u && failedUse.revision == 0u && failedUse.w == 0u &&
              failedUse.h == 0u,
          "acquire_page_use returns empty PageUse when callback returns false");

    seenPageUse = {};
    releaseFn(gotUse);
    check(releaseCalls == 1 && seenPageUse.handle == 42u && seenPageUse.revision == 7u && seenPageUse.width == 10u &&
              seenPageUse.height == 8u,
          "release_page_use forwards by-value PageUse");
    check(validFn(gotUse) && validCalls == 1, "page_use_valid forwards PageUse and returns true");
    check(cellOfFn(fakeItem, gotUse, &cellX, &cellY) && cellOfCalls == 1 && cellX == 5 && cellY == 3,
          "page_cell_of forwards args and outputs coordinates");

    snapshotTargetCount = 2u;
    snapList = {};
    check(snapshotFn(fakeInv, gotUse, &snapList) && snapshotCalls == 1 && snapList.count == 2u &&
              snapList.items != nullptr &&
              snapList.items[0] == reinterpret_cast<void*>(static_cast<uintptr_t>(0xA000u)) &&
              snapList.items[1] == reinterpret_cast<void*>(static_cast<uintptr_t>(0xA001u)),
          "page_snapshot fills ItemList within initial buffer");

    snapshotTargetCount = 80u;
    snapList = {};
    check(snapshotFn(fakeInv, gotUse, &snapList) && snapshotCalls == 3 && snapList.count == 80u &&
              snapList.items != nullptr &&
              snapList.items[0] == reinterpret_cast<void*>(static_cast<uintptr_t>(0xA000u)) &&
              snapList.items[79] == reinterpret_cast<void*>(static_cast<uintptr_t>(0xA04Fu)),
          "page_snapshot grows thread_local buffer and retries once");
    void** const grownBacking = snapList.items;

    snapshotTargetCount = 3u;
    snapList = {};
    check(snapshotFn(fakeInv, gotUse, &snapList) && snapshotCalls == 4 && snapList.count == 3u &&
              snapList.items == grownBacking,
          "page_snapshot keeps grown thread_local backing stable");
    check(!snapshotFn(fakeInv, gotUse, nullptr) && snapshotCalls == 4, "page_snapshot rejects null out");

    check(consistentFn(fakeInv, &snapList) && consistentCalls == 1 && seenConsistentItems == snapList.items &&
              seenConsistentCount == 3u,
          "page_snapshot_consistent forwards ItemList fields");
    check(!consistentFn(fakeInv, nullptr) && consistentCalls == 1, "page_snapshot_consistent rejects null ItemList");

    check(charmActiveFn(6u) && charmActiveCalls == 1 && seenCharmPage == 6u,
          "charm_container_active forwards page and returns true");
    check(!charmActiveFn(0u) && charmActiveCalls == 2 && seenCharmPage == 0u,
          "charm_container_active forwards page and returns false");
    check(inactiveTintFn() == 4u && tintCalls == 1, "inactive_charm_tint returns callback value");
    decision = 99u;
    check(evalPolicyFn(6u, fakeItem, 2u, &decision) == 0u && policyCalls == 1 && seenPage == 6u && seenReason == 2u &&
              decision == 0u,
          "evaluate_item_policy forwards args and outputs decision");

    GridClaim claim{};
    classifyIsSetValue = 0x55u;
    check(classifyGridFn(fakeGrid, &claim) == 1u && classifyCalls == 1 && claim.owner == 101u && claim.page == 6u &&
              claim.grid == fakeGrid && claim.set,
          "classify_grid_widget maps non-zero isSet to bool true");
    classifyIsSetValue = 0u;
    check(classifyGridFn(fakeGrid, &claim) == 1u && classifyCalls == 2 && !claim.set,
          "classify_grid_widget maps zero isSet to bool false");

    seenResolvedPage = {};
    check(applyGridFn(fakeGrid, &rp) == 0u && applyGridCalls == 1 && seenResolvedPage.player == fakePlayer &&
              seenResolvedPage.width == 10u && seenResolvedPage.height == 8u,
          "apply_page_grid forwards ResolvedPage");
    seenResolvedPage = {};
    check(acceptsPageFn(fakeGrid, &rp) && acceptsPageCalls == 1 && seenResolvedPage.player == fakePlayer,
          "grid_accepts_page forwards ResolvedPage and returns true");
    check(playerPageOpenFn() && playerOpenCalls == 1, "player_page_open_with_stock_inventory returns true");

    auto childLayoutVisitor = [](const char* fullName, void* ud) {
        ++childLayoutVisitorCalls;
        if (ud == reinterpret_cast<void*>(static_cast<uintptr_t>(0x8000))) seenChildLayoutName = fullName;
    };
    check(visitChildLayoutsFn(7u, 1u, childLayoutVisitor, fakeUserData) == 1u && visitChildCalls == 1 &&
              seenChildUserData == nullptr && seenStockPanel == 7u && seenControllerLayout == 1u &&
              childLayoutVisitorCalls == 1 && seenChildLayoutName != nullptr &&
              std::strcmp(seenChildLayoutName, "PanelChildLayout") == 0,
          "visit_child_layouts forwards args, visitor and userData");

    auto routeVisitor = [](const ol_panel_controller_route* route, void* ud) {
        ++routeVisitorCalls;
        if (route && ud == reinterpret_cast<void*>(static_cast<uintptr_t>(0x8000))) seenRoute = *route;
    };
    visitRoutesReturnValue = 1u;
    seenRoute = {};
    check(visitControllerRoutesFn(0u, routeVisitor, fakeUserData) == 1u && visitRoutesCalls == 1 &&
              seenRouteUserData == nullptr && seenClearDirty == 0u && routeVisitorCalls == 1 &&
              seenRoute.structSize == sizeof(ol_panel_controller_route) && seenRoute.placement == 1u &&
              seenRoute.flags == 1u && seenRoute.panelName != nullptr &&
              std::strcmp(seenRoute.panelName, "ExtraStashPanel") == 0 && seenRoute.labelKey != nullptr &&
              std::strcmp(seenRoute.labelKey, "@ExtraStash") == 0 && seenRoute.dirty == 1u &&
              seenRoute.applied == 1u && seenRoute.active == 1u,
          "visit_controller_routes forwards clearDirty=0, route fields, userData and returns 1");
    visitRoutesReturnValue = 0u;
    seenRoute = {};
    seenRouteUserData = fakeUserData;
    check(visitControllerRoutesFn(1u, routeVisitor, fakeUserData) == 0u && visitRoutesCalls == 2 &&
              seenRouteUserData == nullptr && seenClearDirty == 1u && routeVisitorCalls == 2 &&
              seenRoute.dirty == 0u && seenRoute.applied == 1u && seenRoute.active == 1u,
          "visit_controller_routes forwards clearDirty=1 and returns 0");

    setRouteActiveReturnValue = 1u;
    seenSetActiveUserData = fakeUserData;
    check(setControllerRouteActiveFn(1u) == 1u && setRouteActiveCalls == 1 && seenSetActiveUserData == nullptr &&
              seenRouteActiveArg == 1u,
          "set_controller_route_active forwards active=1 and returns 1");
    setRouteActiveReturnValue = 0u;
    seenSetActiveUserData = fakeUserData;
    check(setControllerRouteActiveFn(0u) == 0u && setRouteActiveCalls == 2 && seenSetActiveUserData == nullptr &&
              seenRouteActiveArg == 0u,
          "set_controller_route_active forwards active=0 and returns 0");

    auto visitor = [](const ol_item_tooltip_contribution* c, void* ud) {
        ++visitorCalls;
        if (c && ud == reinterpret_cast<void*>(static_cast<uintptr_t>(0x8000))) seenTooltip = *c;
    };
    seenTooltip = {};
    check(tooltipFn(fakeItem, visitor, fakeUserData) && tooltipCalls == 1 && visitorCalls == 1 &&
              seenTooltip.structSize == 48u && OL_STRUCT_HAS_FIELD(&seenTooltip, ol_item_tooltip_contribution, slot) &&
              seenTooltip.placement == 2u && seenTooltip.priority == 10 && seenTooltip.text != nullptr &&
              std::strcmp(seenTooltip.text, "custom-line") == 0 && seenTooltip.anchor != nullptr &&
              std::strcmp(seenTooltip.anchor, "anchor-key") == 0 && seenTooltip.region == 2u &&
              seenTooltip.anchorId == 7u && seenTooltip.fallback == 1u && seenTooltip.slot == -3,
          "run_item_tooltip_listeners forwards v2 ol_item_tooltip_contribution and userData");

    cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onCheckInventoryPage));
    check(resolveFn(1u, 2u, &rp) == 3u && resolveCalls == 1 && rp.player == nullptr && rp.w == 0u && rp.h == 0u,
          "truncated structSize skips onInventoryResolvePage and zeroes ResolvedPage");
    check(localMoveFn(1u, 2u, 0u, 0u, 0u) == 3u && localMoveCalls == 1,
          "truncated structSize skips onInventoryLocalPageMove");
    check(pageToStockFn(1u, 2u, 0, 0) == 3u && pageToStockCalls == 1,
          "truncated structSize skips onInventoryMovePageToStock");
    check(stockToPageFn(1u, 2u, 0, 0) == 3u && stockToPageCalls == 1,
          "truncated structSize skips onInventoryMoveStockToPage");
    const PageUse truncUse = acquireFn();
    check(truncUse.handle == 0u && acquireCalls == 2, "truncated structSize skips onInventoryAcquirePageUse");
    releaseFn(gotUse);
    check(releaseCalls == 1, "truncated structSize skips onInventoryReleasePageUse");
    check(!validFn(gotUse) && validCalls == 1, "truncated structSize skips onInventoryPageUseValid");
    check(!cellOfFn(fakeItem, gotUse, &cellX, &cellY) && cellOfCalls == 1,
          "truncated structSize skips onInventoryPageCellOf");
    check(!snapshotFn(fakeInv, gotUse, &snapList) && snapshotCalls == 4,
          "truncated structSize skips onInventoryPageSnapshot");
    check(!consistentFn(fakeInv, &snapList) && consistentCalls == 1,
          "truncated structSize skips onInventoryPageSnapshotConsistent");
    check(charmActiveFn(0u) && !charmActiveFn(6u) && charmActiveCalls == 2,
          "truncated structSize skips onInventoryCharmContainerActive and defaults to page == 0");
    check(inactiveTintFn() == 3u && tintCalls == 1, "truncated structSize skips onInventoryInactiveCharmTint");
    check(evalPolicyFn(6u, fakeItem, 0u, &decision) == 3u && policyCalls == 1,
          "truncated structSize skips onInventoryEvaluateItemPolicy");
    dirtyClaim = {11u, 22u, fakeGrid, true};
    check(classifyGridFn(fakeGrid, &dirtyClaim) == 0u && classifyCalls == 2 && !dirtyClaim.set &&
              dirtyClaim.owner == 0u,
          "truncated structSize skips onPanelClassifyGridWidget and zeroes claim");
    check(applyGridFn(fakeGrid, &rp) == 1u && applyGridCalls == 1, "truncated structSize skips onPanelApplyPageGrid");
    check(!acceptsPageFn(fakeGrid, &rp) && acceptsPageCalls == 1, "truncated structSize skips onPanelGridAcceptsPage");
    check(!playerPageOpenFn() && playerOpenCalls == 1,
          "truncated structSize skips onPanelPlayerPageOpenWithStockInventory");
    check(!tooltipFn(fakeItem, visitor, fakeUserData) && tooltipCalls == 1,
          "truncated structSize skips onSharedEventRunItemTooltipListeners");

    cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onPanelVisitChildLayouts));
    check(visitChildLayoutsFn(7u, 1u, childLayoutVisitor, fakeUserData) == 0u && visitChildCalls == 1,
          "truncated structSize skips onPanelVisitChildLayouts");

    cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onPanelVisitControllerRoutes));
    visitRoutesReturnValue = 1u;
    setRouteActiveReturnValue = 1u;
    check(visitControllerRoutesFn(1u, routeVisitor, fakeUserData) == 0u && visitRoutesCalls == 2,
          "truncated structSize before offset 352 skips onPanelVisitControllerRoutes");
    check(setControllerRouteActiveFn(1u) == 0u && setRouteActiveCalls == 2,
          "truncated structSize before offset 352 skips onPanelSetControllerRouteActive");

    cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onPanelSetControllerRouteActive));
    check(visitControllerRoutesFn(0u, routeVisitor, fakeUserData) == 1u && visitRoutesCalls == 3,
          "structSize at offset 360 allows onPanelVisitControllerRoutes");
    check(setControllerRouteActiveFn(1u) == 0u && setRouteActiveCalls == 2,
          "truncated structSize at offset 360 skips onPanelSetControllerRouteActive");

    cb.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    width = 0;
    height = 0;
    check(beginFn(fakeGame, fakePlayer) == nullptr && beginCalls == 1,
          "v1 structSize skips onSavedPageLoadBegin and returns nullptr");
    check(placeFn(fakeToken, fakeGame, fakePlayer, &fakeItem, &fakeSlot) == 0 && placeCalls == 1,
          "v1 structSize skips onSavedPagePlace and returns 0");
    check(!endFn(fakeToken, true) && endCalls == 1, "v1 structSize skips onSavedPageLoadEnd and returns false");
    check(!dimsFn(&width, &height) && dimsCalls == 1 && width == 0u && height == 0u,
          "v1 structSize skips onNativePageGridDimensions and returns false");

    std::printf("%s inventory_page_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
