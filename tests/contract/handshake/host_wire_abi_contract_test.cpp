// Contract test: the layout of the host-attach structs that carry game symbols and game events, and their growth rule.
#include <openloader_internal/attach_contract.h>

#include <cstdio>
#include <cstring>
#include <type_traits>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

namespace {

using openloader::internal::clearCallbacks;
using openloader::internal::snapshotServices;
using openloader::internal::writeCallbacks;

static_assert(sizeof(void*) == 8);

static_assert(OL_HOST_SERVICES_V1_SIZE == 40);
static_assert(offsetof(ol_host_services, resolveGameSymbol) == 40);
static_assert(offsetof(ol_host_services, renderAudio) == 48);
static_assert(offsetof(ol_host_services, uiExt) == 56);
static_assert(sizeof(ol_host_services) == 64);

static_assert(OL_CORE_CALLBACKS_V1_SIZE == 48);
static_assert(offsetof(ol_core_callbacks, onOverlayFrame) == 48);
static_assert(offsetof(ol_core_callbacks, onKeyEvent) == 56);
static_assert(offsetof(ol_core_callbacks, onUiMessage) == 64);
static_assert(offsetof(ol_core_callbacks, onItemGridEvent) == 72);
static_assert(offsetof(ol_core_callbacks, onPluginPacket) == 80);
static_assert(offsetof(ol_core_callbacks, onSavedPageLoadBegin) == 88);
static_assert(offsetof(ol_core_callbacks, onSavedPagePlace) == 96);
static_assert(offsetof(ol_core_callbacks, onSavedPageLoadEnd) == 104);
static_assert(offsetof(ol_core_callbacks, onNativePageGridDimensions) == 112);
static_assert(offsetof(ol_core_callbacks, readPluginResource) == 120);
static_assert(offsetof(ol_core_callbacks, onCheckInventoryPage) == 128);
static_assert(offsetof(ol_core_callbacks, onDispatchMonsterDeath) == 136);
static_assert(offsetof(ol_core_callbacks, onInventoryResolvePage) == 144);
static_assert(offsetof(ol_core_callbacks, onInventoryLocalPageMove) == 152);
static_assert(offsetof(ol_core_callbacks, onInventoryMovePageToStock) == 160);
static_assert(offsetof(ol_core_callbacks, onInventoryMoveStockToPage) == 168);
static_assert(offsetof(ol_core_callbacks, onInventoryAcquirePageUse) == 176);
static_assert(offsetof(ol_core_callbacks, onInventoryReleasePageUse) == 184);
static_assert(offsetof(ol_core_callbacks, onInventoryPageUseValid) == 192);
static_assert(offsetof(ol_core_callbacks, onInventoryPageCellOf) == 200);
static_assert(offsetof(ol_core_callbacks, onInventoryPageSnapshot) == 208);
static_assert(offsetof(ol_core_callbacks, onInventoryPageSnapshotConsistent) == 216);
static_assert(offsetof(ol_core_callbacks, onInventoryCharmContainerActive) == 224);
static_assert(offsetof(ol_core_callbacks, onInventoryInactiveCharmTint) == 232);
static_assert(offsetof(ol_core_callbacks, onInventoryEvaluateItemPolicy) == 240);
static_assert(offsetof(ol_core_callbacks, onPanelClassifyGridWidget) == 248);
static_assert(offsetof(ol_core_callbacks, onPanelApplyPageGrid) == 256);
static_assert(offsetof(ol_core_callbacks, onPanelGridAcceptsPage) == 264);
static_assert(offsetof(ol_core_callbacks, onPanelPlayerPageOpenWithStockInventory) == 272);
static_assert(offsetof(ol_core_callbacks, onSharedEventRunItemTooltipListeners) == 280);
static_assert(offsetof(ol_core_callbacks, onPanelVisitChildLayouts) == 288);
static_assert(offsetof(ol_core_callbacks, onKeybindEnumActions) == 296);
static_assert(offsetof(ol_core_callbacks, onKeybindAssign) == 304);
static_assert(offsetof(ol_core_callbacks, onKeybindClear) == 312);
static_assert(offsetof(ol_core_callbacks, onKeybindActionName) == 320);
static_assert(offsetof(ol_core_callbacks, onKeybindKeyText) == 328);
static_assert(offsetof(ol_core_callbacks, onKeybindIsBound) == 336);
static_assert(offsetof(ol_core_callbacks, onKeybindPanelEvent) == 344);
static_assert(offsetof(ol_core_callbacks, onPanelVisitControllerRoutes) == 352);
static_assert(offsetof(ol_core_callbacks, onPanelSetControllerRouteActive) == 360);
static_assert(offsetof(ol_core_callbacks, tcpenvDeliverClientManifest) == 368);
static_assert(offsetof(ol_core_callbacks, tcpenvClassifyOutgoing) == 376);
static_assert(offsetof(ol_core_callbacks, tcpenvAdmit) == 384);
static_assert(offsetof(ol_core_callbacks, tcpenvIsAdmitted) == 392);
static_assert(offsetof(ol_core_callbacks, tcpenvForgetClient) == 400);
static_assert(offsetof(ol_core_callbacks, tcpenvReset) == 408);
static_assert(offsetof(ol_core_callbacks, isCustomTownLevel) == 416);
static_assert(sizeof(ol_core_callbacks) == 424);

static_assert(sizeof(ol_page_use) == 24);
static_assert(sizeof(ol_grid_claim) == 32);
static_assert(sizeof(ol_resolved_page) == 16);

static_assert(offsetof(ol_item_tooltip_contribution, structSize) == 0);
static_assert(offsetof(ol_item_tooltip_contribution, placement) == 4);
static_assert(offsetof(ol_item_tooltip_contribution, priority) == 8);
static_assert(offsetof(ol_item_tooltip_contribution, reserved) == 12);
static_assert(offsetof(ol_item_tooltip_contribution, text) == 16);
static_assert(offsetof(ol_item_tooltip_contribution, anchor) == 24);
static_assert(OL_ITEM_TOOLTIP_CONTRIBUTION_V1_SIZE == 32);
static_assert(offsetof(ol_item_tooltip_contribution, region) == 32);
static_assert(offsetof(ol_item_tooltip_contribution, anchorId) == 36);
static_assert(offsetof(ol_item_tooltip_contribution, fallback) == 40);
static_assert(offsetof(ol_item_tooltip_contribution, slot) == 44);
static_assert(sizeof(ol_item_tooltip_contribution) == 48);

static_assert(offsetof(ol_panel_controller_route, structSize) == 0);
static_assert(offsetof(ol_panel_controller_route, placement) == 4);
static_assert(offsetof(ol_panel_controller_route, flags) == 8);
static_assert(offsetof(ol_panel_controller_route, reserved) == 12);
static_assert(offsetof(ol_panel_controller_route, panelName) == 16);
static_assert(offsetof(ol_panel_controller_route, labelKey) == 24);
static_assert(offsetof(ol_panel_controller_route, dirty) == 32);
static_assert(offsetof(ol_panel_controller_route, applied) == 33);
static_assert(offsetof(ol_panel_controller_route, active) == 34);
static_assert(offsetof(ol_panel_controller_route, reserved2) == 35);
static_assert(sizeof(ol_panel_controller_route) == 40);

static_assert(offsetof(ol_item_grid_event, structSize) == 0);
static_assert(offsetof(ol_item_grid_event, flags) == 4);
static_assert(offsetof(ol_item_grid_event, player) == 8);
static_assert(offsetof(ol_item_grid_event, item) == 16);
static_assert(offsetof(ol_item_grid_event, action) == 24);
static_assert(offsetof(ol_item_grid_event, inputSource) == 28);
static_assert(offsetof(ol_item_grid_event, modifiers) == 32);
static_assert(offsetof(ol_item_grid_event, container) == 36);
static_assert(offsetof(ol_item_grid_event, inventoryPage) == 40);
static_assert(offsetof(ol_item_grid_event, cellX) == 44);
static_assert(offsetof(ol_item_grid_event, cellY) == 48);
static_assert(OL_ITEM_GRID_EVENT_V1_SIZE == 52);
static_assert(sizeof(ol_item_grid_event) == 56);

static_assert(OL_SYM_FN == 1 && OL_SYM_FIELD == 2 && OL_SYM_CONST == 3 && OL_SYM_VAR == 4);
static_assert(OL_SYM_OK == 0 && OL_SYM_NOT_FOUND == 1 && OL_SYM_BAD_ARGS == 2);
static_assert(OL_KEYBIND_PANEL_EVENT_CAPTURE_STATE == 0 && OL_KEYBIND_PANEL_EVENT_RESET_DEFAULTS == 1 &&
              OL_KEYBIND_PANEL_EVENT_SAVE_CUSTOM_DEFAULTS == 2 && OL_KEYBIND_PANEL_EVENT_RESTORE_CUSTOM_DEFAULTS == 3 &&
              OL_KEYBIND_PANEL_EVENT_DELETE_CUSTOM_DEFAULTS == 4);

static_assert(std::is_nothrow_invocable_r_v<void, ol_overlay_frame_cb>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_key_event_cb, uint32_t, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_ui_message_cb, void*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_item_grid_event_cb, const ol_item_grid_event*>);
static_assert(std::is_nothrow_invocable_r_v<void, ol_plugin_packet_cb, uint32_t, const uint8_t*, size_t>);
static_assert(std::is_nothrow_invocable_r_v<void*, ol_saved_page_load_begin_cb, void*, void*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_saved_page_place_cb, void*, void*, void*, void**, void**>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_saved_page_load_end_cb, void*, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_native_page_grid_dimensions_cb, uint32_t*, uint32_t*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_read_plugin_resource_cb, const char*, void*, size_t, size_t*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_check_inventory_page_cb, intptr_t>);
static_assert(std::is_nothrow_invocable_r_v<void, ol_dispatch_monster_death_cb, const void*, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_resolve_page_cb, uint64_t, uint64_t, ol_resolved_page*>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_local_page_move_cb, uint64_t, uint64_t, uint32_t, uint32_t, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_move_page_to_stock_cb, uint64_t, uint64_t, int32_t, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_move_stock_to_page_cb, uint64_t, uint64_t, int32_t, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_acquire_page_use_cb, ol_page_use*>);
static_assert(std::is_nothrow_invocable_r_v<void, ol_inventory_release_page_use_cb, const ol_page_use*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_page_use_valid_cb, const ol_page_use*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_page_cell_of_cb, void*, const ol_page_use*, int32_t*, int32_t*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_page_snapshot_cb, void*, const ol_page_use*, void**, uint32_t, uint32_t*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_page_snapshot_consistent_cb, void*, void* const*, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_inventory_charm_container_active_cb, uint8_t>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_inactive_charm_tint_cb>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_inventory_evaluate_item_policy_cb, uint64_t, void*, uint32_t, uint32_t*>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_panel_classify_grid_widget_cb, void*, ol_grid_claim*>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_panel_apply_page_grid_cb, void*, const ol_resolved_page*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_panel_grid_accepts_page_cb, void*, const ol_resolved_page*>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_panel_player_page_open_with_stock_inventory_cb>);
static_assert(std::is_nothrow_invocable_r_v<bool, ol_shared_event_run_item_tooltip_listeners_cb, void*, ol_item_tooltip_contribution_visitor_fn, void*>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_panel_visit_child_layouts_cb, void*, uint32_t, uint8_t, ol_panel_child_layout_visitor_fn, void*>);
static_assert(std::is_nothrow_invocable_r_v<uint32_t, ol_keybind_enum_actions_cb, void*, ol_keybind_action_visitor_fn, void*>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_keybind_assign_cb, void*, int32_t, int32_t, uint32_t, const char**>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_keybind_clear_cb, void*, int32_t, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<const char*, ol_keybind_action_name_cb, void*, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<const char*, ol_keybind_key_text_cb, void*, int32_t, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_keybind_is_bound_cb, void*, int32_t, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<void, ol_keybind_panel_event_cb, void*, uint32_t, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_panel_visit_controller_routes_cb, void*, uint8_t, ol_panel_controller_route_visitor_fn, void*>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_panel_set_controller_route_active_cb, void*, uint8_t>);
static_assert(std::is_nothrow_invocable_r_v<uint8_t, ol_is_custom_town_level_cb, uint32_t>);

int32_t resolveNothing(const char*, uint32_t, uint64_t*, void*) { return OL_SYM_NOT_FOUND; }

ol_core_callbacks everyCallback() {
    ol_core_callbacks core{};
    core.onShutdown = []() noexcept {};
    core.onOverlayFrame = []() noexcept {};
    core.onKeyEvent = [](uint32_t, uint32_t) noexcept -> int32_t { return 0; };
    core.onUiMessage = [](void*) noexcept -> int32_t { return 0; };
    core.onItemGridEvent = [](const ol_item_grid_event*) noexcept -> int32_t { return 0; };
    core.onPluginPacket = [](uint32_t, const uint8_t*, size_t) noexcept {};
    core.onSavedPageLoadBegin = [](void*, void*) noexcept -> void* { return nullptr; };
    core.onSavedPagePlace = [](void*, void*, void*, void**, void**) noexcept -> int32_t { return 0; };
    core.onSavedPageLoadEnd = [](void*, int32_t) noexcept -> int32_t { return 0; };
    core.onNativePageGridDimensions = [](uint32_t*, uint32_t*) noexcept -> int32_t { return 0; };
    core.readPluginResource = [](const char*, void*, size_t, size_t*) noexcept -> int32_t { return OL_OK; };
    core.onCheckInventoryPage = [](intptr_t) noexcept -> bool { return false; };
    core.onDispatchMonsterDeath = [](const void*, uint32_t) noexcept {};
    core.onInventoryResolvePage = [](uint64_t, uint64_t, ol_resolved_page*) noexcept -> uint32_t { return 3u; };
    core.onInventoryLocalPageMove = [](uint64_t, uint64_t, uint32_t, uint32_t, uint32_t) noexcept -> uint32_t { return 3u; };
    core.onInventoryMovePageToStock = [](uint64_t, uint64_t, int32_t, int32_t) noexcept -> uint32_t { return 3u; };
    core.onInventoryMoveStockToPage = [](uint64_t, uint64_t, int32_t, int32_t) noexcept -> uint32_t { return 3u; };
    core.onInventoryAcquirePageUse = [](ol_page_use*) noexcept -> bool { return false; };
    core.onInventoryReleasePageUse = [](const ol_page_use*) noexcept {};
    core.onInventoryPageUseValid = [](const ol_page_use*) noexcept -> bool { return false; };
    core.onInventoryPageCellOf = [](void*, const ol_page_use*, int32_t*, int32_t*) noexcept -> bool { return false; };
    core.onInventoryPageSnapshot = [](void*, const ol_page_use*, void**, uint32_t, uint32_t*) noexcept -> bool { return false; };
    core.onInventoryPageSnapshotConsistent = [](void*, void* const*, uint32_t) noexcept -> bool { return false; };
    core.onInventoryCharmContainerActive = [](uint8_t) noexcept -> bool { return false; };
    core.onInventoryInactiveCharmTint = []() noexcept -> uint32_t { return 3u; };
    core.onInventoryEvaluateItemPolicy = [](uint64_t, void*, uint32_t, uint32_t*) noexcept -> uint32_t { return 3u; };
    core.onPanelClassifyGridWidget = [](void*, ol_grid_claim*) noexcept -> uint32_t { return 0u; };
    core.onPanelApplyPageGrid = [](void*, const ol_resolved_page*) noexcept -> uint32_t { return 1u; };
    core.onPanelGridAcceptsPage = [](void*, const ol_resolved_page*) noexcept -> bool { return false; };
    core.onPanelPlayerPageOpenWithStockInventory = []() noexcept -> bool { return false; };
    core.onSharedEventRunItemTooltipListeners = [](void*, ol_item_tooltip_contribution_visitor_fn, void*) noexcept -> bool { return false; };
    core.onPanelVisitChildLayouts = [](void*, uint32_t, uint8_t, ol_panel_child_layout_visitor_fn, void*) noexcept -> uint8_t { return 0u; };
    core.onKeybindEnumActions = [](void*, ol_keybind_action_visitor_fn, void*) noexcept -> uint32_t { return 0u; };
    core.onKeybindAssign = [](void*, int32_t, int32_t, uint32_t, const char**) noexcept -> uint8_t { return 0u; };
    core.onKeybindClear = [](void*, int32_t, int32_t) noexcept -> uint8_t { return 0u; };
    core.onKeybindActionName = [](void*, int32_t) noexcept -> const char* { return nullptr; };
    core.onKeybindKeyText = [](void*, int32_t, int32_t) noexcept -> const char* { return nullptr; };
    core.onKeybindIsBound = [](void*, int32_t, int32_t) noexcept -> uint8_t { return 0u; };
    core.onKeybindPanelEvent = [](void*, uint32_t, uint32_t) noexcept {};
    core.onPanelVisitControllerRoutes = [](void*, uint8_t, ol_panel_controller_route_visitor_fn, void*) noexcept -> uint8_t { return 0u; };
    core.onPanelSetControllerRouteActive = [](void*, uint8_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvDeliverClientManifest = [](void*) noexcept -> uint8_t { return 0u; };
    core.tcpenvClassifyOutgoing = [](void*, const uint8_t*, uint32_t) noexcept -> int32_t { return OL_TCPENV_OUT_FORWARD; };
    core.tcpenvAdmit = [](void*, uint32_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvIsAdmitted = [](void*, uint32_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvForgetClient = [](void*, uint32_t) noexcept {};
    core.tcpenvReset = [](void*) noexcept {};
    core.isCustomTownLevel = [](uint32_t) noexcept -> uint8_t { return 0u; };
    return core;
}

void test_resolver_needs_struct_size() {
    ol_host_services host{};
    host.resolveGameSymbol = &resolveNothing;
    host.structSize = sizeof(host);
    CHECK(snapshotServices(host).resolveGameSymbol == &resolveNothing);
    host.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(snapshotServices(host).resolveGameSymbol == nullptr);
    CHECK(snapshotServices(host).structSize == OL_HOST_SERVICES_V1_SIZE);
    host.structSize = offsetof(ol_host_services, renderAudio) - 1;
    CHECK(snapshotServices(host).resolveGameSymbol == nullptr);
}

void test_render_audio_needs_struct_size() {
    int backend = 0;
    ol_host_services host{};
    host.renderAudio = reinterpret_cast<const ol_render_audio_backend*>(&backend);
    host.structSize = sizeof(host);
    CHECK(snapshotServices(host).renderAudio == host.renderAudio);
    CHECK(snapshotServices(host).structSize == sizeof(host));
    host.structSize = offsetof(ol_host_services, uiExt) - 1;
    CHECK(snapshotServices(host).renderAudio == nullptr);
    CHECK(snapshotServices(host).structSize == offsetof(ol_host_services, renderAudio));
    host.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(snapshotServices(host).renderAudio == nullptr);
}

void test_ui_ext_needs_struct_size() {
    int backend = 0;
    ol_host_services host{};
    host.uiExt = reinterpret_cast<const ol_ui_ext_backend*>(&backend);
    host.structSize = sizeof(host);
    CHECK(snapshotServices(host).uiExt == host.uiExt);
    CHECK(snapshotServices(host).structSize == sizeof(host));
    host.structSize = sizeof(host) - 1;
    CHECK(snapshotServices(host).uiExt == nullptr);
    CHECK(snapshotServices(host).structSize == offsetof(ol_host_services, uiExt));
    host.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(snapshotServices(host).uiExt == nullptr);
    CHECK(snapshotServices(host).structSize == OL_HOST_SERVICES_V1_SIZE);
}

void test_older_host_keeps_its_tail() {
    ol_core_callbacks out;
    std::memset(&out, 0xAB, sizeof(out));
    out.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    writeCallbacks(out, everyCallback());
    CHECK(out.structSize == OL_CORE_CALLBACKS_V1_SIZE);
    CHECK(!OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onOverlayFrame));
    unsigned char bytes[sizeof(out)];
    std::memcpy(bytes, &out, sizeof(out));
    for (size_t i = OL_CORE_CALLBACKS_V1_SIZE; i < sizeof(out); ++i) {
        CHECK(bytes[i] == 0xAB);
    }

    std::memset(&out, 0xCD, sizeof(out));
    out.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onPanelVisitControllerRoutes));
    writeCallbacks(out, everyCallback());
    CHECK(out.structSize == offsetof(ol_core_callbacks, onPanelVisitControllerRoutes));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onKeybindPanelEvent));
    CHECK(!OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPanelVisitControllerRoutes));
    CHECK(!OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPanelSetControllerRouteActive));
    std::memcpy(bytes, &out, sizeof(out));
    for (size_t i = offsetof(ol_core_callbacks, onPanelVisitControllerRoutes); i < sizeof(out); ++i) {
        CHECK(bytes[i] == 0xCD);
    }

    ol_item_tooltip_contribution v1Tooltip{};
    v1Tooltip.structSize = OL_ITEM_TOOLTIP_CONTRIBUTION_V1_SIZE;
    CHECK(OL_STRUCT_HAS_FIELD(&v1Tooltip, ol_item_tooltip_contribution, anchor));
    CHECK(!OL_STRUCT_HAS_FIELD(&v1Tooltip, ol_item_tooltip_contribution, region));
    CHECK(!OL_STRUCT_HAS_FIELD(&v1Tooltip, ol_item_tooltip_contribution, slot));
    ol_item_tooltip_contribution v2Tooltip{};
    v2Tooltip.structSize = sizeof(v2Tooltip);
    CHECK(OL_STRUCT_HAS_FIELD(&v2Tooltip, ol_item_tooltip_contribution, region));
    CHECK(OL_STRUCT_HAS_FIELD(&v2Tooltip, ol_item_tooltip_contribution, anchorId));
    CHECK(OL_STRUCT_HAS_FIELD(&v2Tooltip, ol_item_tooltip_contribution, fallback));
    CHECK(OL_STRUCT_HAS_FIELD(&v2Tooltip, ol_item_tooltip_contribution, slot));
}

void test_newer_host_gets_every_event() {
    const ol_core_callbacks core = everyCallback();
    ol_core_callbacks out{};
    out.structSize = sizeof(out);
    writeCallbacks(out, core);
    CHECK(out.structSize == sizeof(out));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPluginPacket));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onNativePageGridDimensions));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, readPluginResource));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onSharedEventRunItemTooltipListeners));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPanelVisitChildLayouts));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onKeybindPanelEvent));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPanelVisitControllerRoutes));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPanelSetControllerRouteActive));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, tcpenvReset));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, isCustomTownLevel));
    CHECK(out.onOverlayFrame == core.onOverlayFrame && out.onKeyEvent == core.onKeyEvent);
    CHECK(out.onUiMessage == core.onUiMessage && out.onItemGridEvent == core.onItemGridEvent);
    CHECK(out.onPluginPacket == core.onPluginPacket);
    CHECK(out.onSavedPageLoadBegin == core.onSavedPageLoadBegin && out.onSavedPagePlace == core.onSavedPagePlace);
    CHECK(out.onSavedPageLoadEnd == core.onSavedPageLoadEnd && out.onNativePageGridDimensions == core.onNativePageGridDimensions);
    CHECK(out.readPluginResource == core.readPluginResource);
    CHECK(out.onCheckInventoryPage == core.onCheckInventoryPage && out.onDispatchMonsterDeath == core.onDispatchMonsterDeath);
    CHECK(out.onInventoryResolvePage == core.onInventoryResolvePage && out.onInventoryLocalPageMove == core.onInventoryLocalPageMove);
    CHECK(out.onInventoryMovePageToStock == core.onInventoryMovePageToStock && out.onInventoryMoveStockToPage == core.onInventoryMoveStockToPage);
    CHECK(out.onInventoryAcquirePageUse == core.onInventoryAcquirePageUse && out.onInventoryReleasePageUse == core.onInventoryReleasePageUse);
    CHECK(out.onInventoryPageUseValid == core.onInventoryPageUseValid && out.onInventoryPageCellOf == core.onInventoryPageCellOf);
    CHECK(out.onInventoryPageSnapshot == core.onInventoryPageSnapshot && out.onInventoryPageSnapshotConsistent == core.onInventoryPageSnapshotConsistent);
    CHECK(out.onInventoryCharmContainerActive == core.onInventoryCharmContainerActive && out.onInventoryInactiveCharmTint == core.onInventoryInactiveCharmTint);
    CHECK(out.onInventoryEvaluateItemPolicy == core.onInventoryEvaluateItemPolicy && out.onPanelClassifyGridWidget == core.onPanelClassifyGridWidget);
    CHECK(out.onPanelApplyPageGrid == core.onPanelApplyPageGrid && out.onPanelGridAcceptsPage == core.onPanelGridAcceptsPage);
    CHECK(out.onPanelPlayerPageOpenWithStockInventory == core.onPanelPlayerPageOpenWithStockInventory && out.onSharedEventRunItemTooltipListeners == core.onSharedEventRunItemTooltipListeners);
    CHECK(out.onPanelVisitChildLayouts == core.onPanelVisitChildLayouts && out.onKeybindEnumActions == core.onKeybindEnumActions);
    CHECK(out.onKeybindAssign == core.onKeybindAssign && out.onKeybindClear == core.onKeybindClear);
    CHECK(out.onKeybindActionName == core.onKeybindActionName && out.onKeybindKeyText == core.onKeybindKeyText);
    CHECK(out.onKeybindIsBound == core.onKeybindIsBound && out.onKeybindPanelEvent == core.onKeybindPanelEvent);
    CHECK(out.onPanelVisitControllerRoutes == core.onPanelVisitControllerRoutes && out.onPanelSetControllerRouteActive == core.onPanelSetControllerRouteActive);
    CHECK(out.tcpenvDeliverClientManifest == core.tcpenvDeliverClientManifest && out.tcpenvClassifyOutgoing == core.tcpenvClassifyOutgoing);
    CHECK(out.tcpenvAdmit == core.tcpenvAdmit && out.tcpenvIsAdmitted == core.tcpenvIsAdmitted);
    CHECK(out.tcpenvForgetClient == core.tcpenvForgetClient && out.tcpenvReset == core.tcpenvReset);
    CHECK(out.isCustomTownLevel == core.isCustomTownLevel);
    clearCallbacks(&out);
    CHECK(out.onOverlayFrame == nullptr && out.onKeyEvent == nullptr && out.onUiMessage == nullptr);
    CHECK(out.onItemGridEvent == nullptr && out.onPluginPacket == nullptr);
    CHECK(out.onSavedPageLoadBegin == nullptr && out.onSavedPagePlace == nullptr);
    CHECK(out.onSavedPageLoadEnd == nullptr && out.onNativePageGridDimensions == nullptr);
    CHECK(out.readPluginResource == nullptr);
    CHECK(out.onCheckInventoryPage == nullptr && out.onDispatchMonsterDeath == nullptr);
    CHECK(out.onInventoryResolvePage == nullptr && out.onInventoryLocalPageMove == nullptr);
    CHECK(out.onInventoryMovePageToStock == nullptr && out.onInventoryMoveStockToPage == nullptr);
    CHECK(out.onInventoryAcquirePageUse == nullptr && out.onInventoryReleasePageUse == nullptr);
    CHECK(out.onInventoryPageUseValid == nullptr && out.onInventoryPageCellOf == nullptr);
    CHECK(out.onInventoryPageSnapshot == nullptr && out.onInventoryPageSnapshotConsistent == nullptr);
    CHECK(out.onInventoryCharmContainerActive == nullptr && out.onInventoryInactiveCharmTint == nullptr);
    CHECK(out.onInventoryEvaluateItemPolicy == nullptr && out.onPanelClassifyGridWidget == nullptr);
    CHECK(out.onPanelApplyPageGrid == nullptr && out.onPanelGridAcceptsPage == nullptr);
    CHECK(out.onPanelPlayerPageOpenWithStockInventory == nullptr && out.onSharedEventRunItemTooltipListeners == nullptr);
    CHECK(out.onPanelVisitChildLayouts == nullptr && out.onKeybindEnumActions == nullptr);
    CHECK(out.onKeybindAssign == nullptr && out.onKeybindClear == nullptr);
    CHECK(out.onKeybindActionName == nullptr && out.onKeybindKeyText == nullptr);
    CHECK(out.onKeybindIsBound == nullptr && out.onKeybindPanelEvent == nullptr);
    CHECK(out.onPanelVisitControllerRoutes == nullptr && out.onPanelSetControllerRouteActive == nullptr);
    CHECK(out.tcpenvDeliverClientManifest == nullptr && out.tcpenvClassifyOutgoing == nullptr);
    CHECK(out.tcpenvAdmit == nullptr && out.tcpenvIsAdmitted == nullptr);
    CHECK(out.tcpenvForgetClient == nullptr && out.tcpenvReset == nullptr);
    CHECK(out.isCustomTownLevel == nullptr);
}

struct Case {
    const char* name;
    void (*run)();
};

const Case kCases[] = {
    {"resolver_needs_struct_size", test_resolver_needs_struct_size},
    {"render_audio_needs_struct_size", test_render_audio_needs_struct_size},
    {"ui_ext_needs_struct_size", test_ui_ext_needs_struct_size},
    {"older_host_keeps_its_tail",test_older_host_keeps_its_tail},
    {"newer_host_gets_every_event", test_newer_host_gets_every_event},
};

} // namespace

int main(int argc, char** argv) {
    for (const Case& test : kCases) {
        if (argc < 2 || std::strcmp(argv[1], test.name) == 0) {
            test.run();
            if (argc >= 2) {
                return g_failures == 0 ? 0 : 1;
            }
        }
    }
    return argc < 2 && g_failures == 0 ? 0 : 2;
}
