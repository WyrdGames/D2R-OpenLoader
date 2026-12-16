// PRIVATE. svc.item_interaction.* hooks that validate ownership and forward to the core's onItemGridEvent.

#include "game_symbols.hpp"
#include "host_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <type_traits>

namespace olp::host {
namespace {

// Values of the SDK's ItemInteractions::Action and InputSource, Modifier bits and Items::ItemContainer.
constexpr uint32_t kActionActivate = 1;
constexpr uint32_t kSourceKeyboardMouse = 1;
constexpr uint32_t kSourceController = 2;
constexpr uint32_t kModShift = 1, kModControl = 2, kModAlt = 4;
constexpr uint32_t kContainerBelt = 3, kContainerInventory = 4, kContainerCube = 5, kContainerPersonalStash = 7,
                   kContainerSharedStash = 8, kContainerCustomPage = 9;
constexpr uint32_t kVkShift = 0x10, kVkControl = 0x11, kVkAlt = 0x12;

// Stored-item pages the table does not name (build 91923: cube 3, personal stash 4); inventory and custom page come from it.
constexpr uint8_t kPageCube = 3, kPageStash = 4;
constexpr size_t kLocationBytes = 16;
constexpr uint32_t kMaxSharedStashTabHops = 64;
constexpr uint64_t kInvalidUnitKind = ~0ull;

using ItemLocationFn = void (*)(void* out, const void* item);
using LocalPlayerIndexFn = uint32_t (*)();
using PlayerByIndexFn = void* (*)(uint32_t index);
using KeyDownFn = uint8_t (*)(uint32_t vk);
using HasStateFn = int32_t (*)(const void* unit, int32_t state);
using UnitGetInventoryFn = const void*(__fastcall*)(const void*);
using SharedStashFirstTabFn = const void*(__fastcall*)(const void*);

struct Game {
    ItemLocationFn itemLocation = nullptr;
    LocalPlayerIndexFn localPlayerIndex = nullptr;
    PlayerByIndexFn playerByIndex = nullptr;
    KeyDownFn keyDown = nullptr;
    HasStateFn hasState = nullptr;
    UnitGetInventoryFn unitGetInventory = nullptr;
    SharedStashFirstTabFn sharedStashFirstTab = nullptr;
    void** rootUi = nullptr;
    uint64_t locKind = 0, locPage = 0;
    uint64_t unitKind = 0, unitId = 0, unitData = 0;
    uint64_t dataOwnerInventory = 0, inventoryOwner = 0;
    uint64_t tabUnitId = 0, tabNext = 0;
    uint64_t inputSource = 0;
    uint64_t kindStored = 0, kindPlayer = 0, kindItem = 0;
    uint64_t pageInventory = 0, pageCustom = 0, sharedStashState = 0, sourceController = 0;
    bool ready = false;
};

Game g_game{};
bool g_loaded = false;

template <typename F>
bool symbol(const char* name, ol_cr_binding_kind_t kind, F& out) noexcept {
    uint64_t v = 0;
    if (!lookupGameSymbol(name, kind, v)) {
        logf(OL_LOG_WARN, "OLP-ITEM-GRID %s is not in the binding table; item interaction events are off", name);
        return false;
    }
    if constexpr (std::is_pointer_v<F>) out = reinterpret_cast<F>(static_cast<uintptr_t>(v));
    else out = static_cast<F>(v);
    return true;
}

const Game& game() noexcept {
    if (!g_loaded) {
        Game r{};
        r.ready = symbol("game.fn.item_get_location", OL_CR_BIND_FN, r.itemLocation) &&
                  symbol("game.fn.client_local_player_index", OL_CR_BIND_FN, r.localPlayerIndex) &&
                  symbol("game.fn.client_player_by_index", OL_CR_BIND_FN, r.playerByIndex) &&
                  symbol("game.fn.input_key_down", OL_CR_BIND_FN, r.keyDown) &&
                  symbol("game.fn.unit_has_state", OL_CR_BIND_FN, r.hasState) &&
                  symbol("game.fn.unit_get_inventory", OL_CR_BIND_FN, r.unitGetInventory) &&
                  symbol("game.fn.shared_stash_first_tab", OL_CR_BIND_FN, r.sharedStashFirstTab) &&
                  symbol("game.var.root_ui", OL_CR_BIND_VAR, r.rootUi) &&
                  symbol("game.field.item_location.kind", OL_CR_BIND_FIELD, r.locKind) &&
                  symbol("game.field.item_location.page", OL_CR_BIND_FIELD, r.locPage) &&
                  symbol("game.field.unit.kind", OL_CR_BIND_FIELD, r.unitKind) &&
                  symbol("game.field.unit.id", OL_CR_BIND_FIELD, r.unitId) &&
                  symbol("game.field.unit.data", OL_CR_BIND_FIELD, r.unitData) &&
                  symbol("game.field.item_data.owner_inventory", OL_CR_BIND_FIELD, r.dataOwnerInventory) &&
                  symbol("game.field.inventory.owner", OL_CR_BIND_FIELD, r.inventoryOwner) &&
                  symbol("game.field.stash_tab.unit_id", OL_CR_BIND_FIELD, r.tabUnitId) &&
                  symbol("game.field.stash_tab.next", OL_CR_BIND_FIELD, r.tabNext) &&
                  symbol("game.field.root_ui.input_source", OL_CR_BIND_FIELD, r.inputSource) &&
                  symbol("game.const.item_location_kind_stored", OL_CR_BIND_CONST, r.kindStored) &&
                  symbol("game.const.unit_kind_player", OL_CR_BIND_CONST, r.kindPlayer) &&
                  symbol("game.const.unit_kind_item", OL_CR_BIND_CONST, r.kindItem) &&
                  symbol("game.const.item_page_inventory", OL_CR_BIND_CONST, r.pageInventory) &&
                  symbol("game.const.item_page_custom", OL_CR_BIND_CONST, r.pageCustom) &&
                  symbol("game.const.state_shared_stash", OL_CR_BIND_CONST, r.sharedStashState) &&
                  symbol("game.const.input_source_controller", OL_CR_BIND_CONST, r.sourceController) &&
                  r.locKind <= kLocationBytes - sizeof(int32_t) &&
                  r.locPage <= kLocationBytes - sizeof(uint8_t);
        g_game = r;
        g_loaded = true;
    }
    return g_game;
}

template <typename T>
T read(const void* base, uint64_t offset) noexcept {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof v);
    return v;
}

uint64_t safeReadUnitKind(const Game& g, const void* unit) noexcept {
    if (!unit) return kInvalidUnitKind;
    __try {
        return read<uint32_t>(unit, g.unitKind);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kInvalidUnitKind;
    }
}

const void* safeItemOwner(const Game& g, const void* item) noexcept {
    if (!item) return nullptr;
    __try {
        const void* data = read<const void*>(item, g.unitData);
        const void* inv = data ? read<const void*>(data, g.dataOwnerInventory) : nullptr;
        return inv ? read<const void*>(inv, g.inventoryOwner) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool safeItemLocation(const Game& g, uint8_t (&record)[kLocationBytes], const void* item) noexcept {
    __try {
        g.itemLocation(record, item);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool isOwnSharedStashTab(const Game& g, const void* player, const void* owner) noexcept {
    if (safeReadUnitKind(g, owner) != g.kindPlayer) return false;
    __try {
        if (g.hasState(owner, static_cast<int32_t>(g.sharedStashState)) == 0) return false;
        const uint32_t ownerId = read<uint32_t>(owner, g.unitId);
        const void* playerInv = g.unitGetInventory(player);
        if (!playerInv) return false;
        const void* node = g.sharedStashFirstTab(playerInv);
        for (uint32_t hops = 0; node && hops < kMaxSharedStashTabHops; ++hops) {
            if (read<uint32_t>(node, g.tabUnitId) == ownerId) return true;
            node = read<const void*>(node, g.tabNext);
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint32_t modifiers(const Game& g) noexcept {
    return (g.keyDown(kVkShift) ? kModShift : 0u) | (g.keyDown(kVkControl) ? kModControl : 0u) |
           (g.keyDown(kVkAlt) ? kModAlt : 0u);
}

uint32_t inputSource(const Game& g) noexcept {
    if (!g.rootUi) return kSourceKeyboardMouse;
    __try {
        const void* ui = *g.rootUi;
        return ui && static_cast<uint64_t>(read<int32_t>(ui, g.inputSource)) == g.sourceController
                   ? kSourceController
                   : kSourceKeyboardMouse;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kSourceKeyboardMouse;
    }
}

// 0 for a location that is not an owned inventory-like container; the SDK emits no event for those.
uint32_t containerOf(const Game& g, const void* player, const void* item, uint8_t& page) noexcept {
    if (safeReadUnitKind(g, item) != g.kindItem) return 0;
    uint8_t record[kLocationBytes] = {};
    if (!safeItemLocation(g, record, item)) return 0;
    if (read<int32_t>(record, g.locKind) != static_cast<int32_t>(g.kindStored)) return 0;
    const void* owner = safeItemOwner(g, item);
    if (!owner) return 0;
    const uint8_t p = read<uint8_t>(record, g.locPage);
    // Check direct player ownership before shared-stash so a local player with state 0xba is never misclassified.
    if (owner == player) {
        if (p == g.pageInventory) {
            page = p;
            return kContainerInventory;
        }
        if (p == g.pageCustom) {
            page = p;
            return kContainerCustomPage;
        }
        if (p == kPageCube) {
            page = p;
            return kContainerCube;
        }
        if (p == kPageStash) {
            page = p;
            return kContainerPersonalStash;
        }
        return 0;
    }
    if (p == kPageStash && isOwnSharedStashTab(g, player, owner)) {
        page = p;
        return kContainerSharedStash;
    }
    return 0;
}

bool dispatch(const ol_item_grid_event& event) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onItemGridEvent) || !cb.onItemGridEvent) return false;
    return cb.onItemGridEvent(&event) != 0;
}

static_assert(sizeof(ol_item_grid_event) >= OL_ITEM_GRID_EVENT_V1_SIZE, "the event buffer covers the v1 fields");

ol_item_grid_event baseEvent(const Game& g, void* player, void* item, uint32_t container) noexcept {
    ol_item_grid_event e{};
    e.structSize = sizeof e;
    e.player = player;
    e.item = item;
    e.action = kActionActivate;
    e.inputSource = inputSource(g);
    e.modifiers = modifiers(g);
    e.container = container;
    return e;
}

void* localPlayer(const Game& g) noexcept {
    const uint32_t idx = g.localPlayerIndex();
    return idx != ~0u ? g.playerByIndex(idx) : nullptr;
}

// ActivateInventoryGridWidget (1048): `cell` packs x in the low 32 bits and y in the high 32 bits.
bool dispatchInventoryUse(void*, uint64_t cell, void* item) noexcept {
    const Game& g = game();
    if (!g.ready || !item) return false;
    void* const player = localPlayer(g);
    if (!player || safeReadUnitKind(g, player) != g.kindPlayer) return false;
    uint8_t page = 0;
    const uint32_t container = containerOf(g, player, item, page);
    if (!container) return false;
    ol_item_grid_event e = baseEvent(g, player, item, container);
    e.inventoryPage = static_cast<int32_t>(page);
    e.cellX = static_cast<int32_t>(static_cast<uint32_t>(cell));
    e.cellY = static_cast<int32_t>(static_cast<uint32_t>(cell >> 32));
    return dispatch(e);
}

// ActivateBeltItem (1371): the cell is the belt slot in x.
bool dispatchBeltUse(void* player, void* item, uint32_t beltSlot) noexcept {
    const Game& g = game();
    if (!g.ready || !player || !item) return false;
    if (player != localPlayer(g)) return false;
    if (safeReadUnitKind(g, player) != g.kindPlayer) return false;
    if (safeReadUnitKind(g, item) != g.kindItem) return false;
    if (safeItemOwner(g, item) != player) return false;
    ol_item_grid_event e = baseEvent(g, player, item, kContainerBelt);
    e.cellX = static_cast<int32_t>(beltSlot);
    return dispatch(e);
}

}  // namespace

void resetItemGridForTests() noexcept {
    g_game = {};
    g_loaded = false;
}

const olp_binding* itemGridBindings(size_t* count) {
    static const olp_binding kBindings[] = {
        {"svc.item_interaction.dispatch_inventory_use", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&dispatchInventoryUse)},
        {"svc.item_interaction.dispatch_belt_use", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&dispatchBeltUse)},
    };
    if (count) *count = sizeof kBindings / sizeof kBindings[0];
    return kBindings;
}

}  // namespace olp::host
