// PRIVATE. Verifies svc.item_interaction.* ownership validation, container classification, SEH guards and modifiers.

#include "game_symbols.hpp"
#include "host_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kActionActivate = 1;
constexpr uint32_t kSourceKeyboardMouse = 1;
constexpr uint32_t kSourceController = 2;
constexpr uint32_t kModShift = 1, kModControl = 2, kModAlt = 4;
constexpr uint32_t kContainerBelt = 3, kContainerInventory = 4, kContainerCube = 5, kContainerPersonalStash = 7,
                   kContainerSharedStash = 8, kContainerCustomPage = 9;
constexpr uint32_t kVkShift = 0x10, kVkControl = 0x11, kVkAlt = 0x12;

constexpr uint32_t kUnitKindPlayer = 0;
constexpr uint32_t kUnitKindNpc = 1;
constexpr uint32_t kUnitKindItem = 4;
constexpr int32_t kSharedStashState = 0xba;

struct FakeInventory {
    uint64_t pad0 = 0;
    const void* owner = nullptr;
    const void* firstStashTab = nullptr;
};
static_assert(offsetof(FakeInventory, owner) == 0x8);

struct FakeItemData {
    uint8_t pad0[0xa0]{};
    const FakeInventory* ownerInventory = nullptr;
};
static_assert(offsetof(FakeItemData, ownerInventory) == 0xa0);

struct FakeUnit {
    uint32_t kind = 0;
    uint32_t pad4 = 0;
    uint32_t id = 0;
    uint32_t mode = 0;
    const void* data = nullptr;
    const FakeInventory* unitInventory = nullptr;
    bool hasSharedStashState = false;
    int32_t locKind = 0;
    uint8_t locPage = 0;
};
static_assert(offsetof(FakeUnit, kind) == 0x0);
static_assert(offsetof(FakeUnit, id) == 0x8);
static_assert(offsetof(FakeUnit, data) == 0x10);

struct FakeStashTab {
    uint32_t unitId = 0;
    uint32_t pad4 = 0;
    uint64_t pad8 = 0;
    const FakeStashTab* next = nullptr;
};
static_assert(offsetof(FakeStashTab, unitId) == 0x0);
static_assert(offsetof(FakeStashTab, next) == 0x10);

struct FakeRootUi {
    uint8_t pad0[0xdc]{};
    int32_t inputSource = 0;
};
static_assert(offsetof(FakeRootUi, inputSource) == 0xdc);

struct FakeItemLocation {
    int32_t kind = 0;
    uint8_t page = 0;
    uint8_t pad5[11]{};
};
static_assert(sizeof(FakeItemLocation) == 16);
static_assert(offsetof(FakeItemLocation, kind) == 0x0);
static_assert(offsetof(FakeItemLocation, page) == 0x4);

int g_failures = 0;
std::vector<std::string> g_logs;

uint32_t g_localPlayerIndex = 0;
FakeUnit* g_localPlayerPtr = nullptr;
FakeRootUi g_rootUi{};
FakeRootUi* g_rootUiPtr = &g_rootUi;
uint8_t g_keyShift = 0, g_keyControl = 0, g_keyAlt = 0;

int g_eventCalls = 0;
ol_item_grid_event g_lastEvent{};
int32_t g_eventReturn = 1;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void resetEvents(int32_t ret = 1) {
    g_eventCalls = 0;
    g_lastEvent = {};
    g_eventReturn = ret;
}

int32_t OL_CALL onGridEvent(const ol_item_grid_event* event) noexcept {
    ++g_eventCalls;
    if (event) g_lastEvent = *event;
    return g_eventReturn;
}

void fakeItemGetLocation(void* out, const void* item) {
    const auto* u = static_cast<const FakeUnit*>(item);
    FakeItemLocation loc{};
    loc.kind = u->locKind;
    loc.page = u->locPage;
    std::memcpy(out, &loc, sizeof loc);
}

uint32_t fakeLocalPlayerIndex() { return g_localPlayerIndex; }

void* fakePlayerByIndex(uint32_t index) { return index == g_localPlayerIndex ? g_localPlayerPtr : nullptr; }

uint8_t fakeKeyDown(uint32_t vk) {
    if (vk == kVkShift) return g_keyShift;
    if (vk == kVkControl) return g_keyControl;
    if (vk == kVkAlt) return g_keyAlt;
    return 0;
}

int32_t fakeUnitHasState(const void* unit, int32_t state) {
    const auto* u = static_cast<const FakeUnit*>(unit);
    return (u && state == kSharedStashState && u->hasSharedStashState) ? 1 : 0;
}

const void* __fastcall fakeUnitGetInventory(const void* unit) {
    const auto* u = static_cast<const FakeUnit*>(unit);
    return u ? u->unitInventory : nullptr;
}

const void* __fastcall fakeSharedStashFirstTab(const void* inv) {
    const auto* i = static_cast<const FakeInventory*>(inv);
    return i ? i->firstStashTab : nullptr;
}

std::string buildTable(const char* omitName) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    char head[256];
    std::snprintf(head, sizeof head,
                  "schema = \"olp-bindings/1\"\n[image]\nkey = \"item-grid-test\"\ntime_date_stamp = 0x1\n"
                  "size_of_image = 0x%x\nimage_base = 0x140000000\n",
                  static_cast<unsigned>(nt->OptionalHeader.SizeOfImage));
    std::string text = head;
    const auto addRva = [&](const char* name, const char* kind, const void* addr) {
        if (omitName && std::strcmp(name, omitName) == 0) return;
        char entry[256];
        std::snprintf(entry, sizeof entry,
                      "[[binding]]\nname = \"%s\"\nkind = \"%s\"\nrva = 0x%llx\ngroups = [\"host\"]\nevidence = \"test\"\n",
                      name, kind, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(addr) - base));
        text += entry;
    };
    const auto addVal = [&](const char* name, const char* kind, uint64_t val) {
        if (omitName && std::strcmp(name, omitName) == 0) return;
        char entry[256];
        std::snprintf(entry, sizeof entry,
                      "[[binding]]\nname = \"%s\"\nkind = \"%s\"\nvalue = 0x%llx\ngroups = [\"host\"]\nevidence = \"test\"\n",
                      name, kind, static_cast<unsigned long long>(val));
        text += entry;
    };

    addRva("game.fn.item_get_location", "fn", reinterpret_cast<const void*>(&fakeItemGetLocation));
    addRva("game.fn.client_local_player_index", "fn", reinterpret_cast<const void*>(&fakeLocalPlayerIndex));
    addRva("game.fn.client_player_by_index", "fn", reinterpret_cast<const void*>(&fakePlayerByIndex));
    addRva("game.fn.input_key_down", "fn", reinterpret_cast<const void*>(&fakeKeyDown));
    addRva("game.fn.unit_has_state", "fn", reinterpret_cast<const void*>(&fakeUnitHasState));
    addRva("game.fn.unit_get_inventory", "fn", reinterpret_cast<const void*>(&fakeUnitGetInventory));
    addRva("game.fn.shared_stash_first_tab", "fn", reinterpret_cast<const void*>(&fakeSharedStashFirstTab));
    addRva("game.var.root_ui", "var", reinterpret_cast<const void*>(&g_rootUiPtr));

    addVal("game.field.item_location.kind", "field", offsetof(FakeItemLocation, kind));
    addVal("game.field.item_location.page", "field", offsetof(FakeItemLocation, page));
    addVal("game.field.unit.kind", "field", offsetof(FakeUnit, kind));
    addVal("game.field.unit.id", "field", offsetof(FakeUnit, id));
    addVal("game.field.unit.data", "field", offsetof(FakeUnit, data));
    addVal("game.field.item_data.owner_inventory", "field", offsetof(FakeItemData, ownerInventory));
    addVal("game.field.inventory.owner", "field", offsetof(FakeInventory, owner));
    addVal("game.field.stash_tab.unit_id", "field", offsetof(FakeStashTab, unitId));
    addVal("game.field.stash_tab.next", "field", offsetof(FakeStashTab, next));
    addVal("game.field.root_ui.input_source", "field", offsetof(FakeRootUi, inputSource));

    addVal("game.const.item_location_kind_stored", "const", 0);
    addVal("game.const.unit_kind_player", "const", kUnitKindPlayer);
    addVal("game.const.unit_kind_item", "const", kUnitKindItem);
    addVal("game.const.item_page_inventory", "const", 0);
    addVal("game.const.item_page_custom", "const", 6);
    addVal("game.const.state_shared_stash", "const", static_cast<uint64_t>(kSharedStashState));
    addVal("game.const.input_source_controller", "const", 1);
    return text;
}

olp_bindings_t* parseAndBind(const char* omitName) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const std::string text = buildTable(omitName);
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
    if (!table) {
        std::printf("FAIL table parse (omit=%s): %s\n", omitName ? omitName : "none", err);
        ++g_failures;
        return nullptr;
    }
    olp::host::bindGameSymbols(table, base);
    olp::host::resetItemGridForTests();
    return table;
}

const olp_binding* findBinding(const olp_binding* table, size_t count, const char* name) {
    for (size_t i = 0; i < count; ++i) {
        if (table[i].name && std::strcmp(table[i].name, name) == 0) return &table[i];
    }
    return nullptr;
}

uint64_t packCell(uint32_t x, uint32_t y) { return (static_cast<uint64_t>(y) << 32) | x; }

FakeUnit makeItem(FakeItemData& data, const FakeInventory* inv, int32_t locKind, uint8_t locPage, uint32_t id = 900) {
    data.ownerInventory = inv;
    FakeUnit item{};
    item.kind = kUnitKindItem;
    item.id = id;
    item.data = &data;
    item.locKind = locKind;
    item.locPage = locPage;
    return item;
}

}  // namespace

namespace olp::host {

void logf(int32_t, const char* fmt, ...) noexcept {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_logs.emplace_back(buf);
}

Session& session() {
    static Session s;
    return s;
}

void refreshModSettings() noexcept {}
const char* activeSaveDirectory() noexcept { return nullptr; }

}  // namespace olp::host

int main(int argc, char** argv) {
    using DispatchInvFn = bool (*)(void*, uint64_t, void*);
    using DispatchBeltFn = bool (*)(void*, void*, uint32_t);

    size_t count = 0;
    const olp_binding* bindings = olp::host::itemGridBindings(&count);
    check(bindings != nullptr && count == 2, "itemGridBindings returns 2 entries");

    const olp_binding* invEntry = findBinding(bindings, count, "svc.item_interaction.dispatch_inventory_use");
    const olp_binding* beltEntry = findBinding(bindings, count, "svc.item_interaction.dispatch_belt_use");
    check(invEntry && invEntry->kind == OLP_BIND_FN && invEntry->value != 0,
          "svc.item_interaction.dispatch_inventory_use is registered");
    check(beltEntry && beltEntry->kind == OLP_BIND_FN && beltEntry->value != 0,
          "svc.item_interaction.dispatch_belt_use is registered");
    if (!invEntry || !beltEntry) return 1;

    auto dispatchInv = reinterpret_cast<DispatchInvFn>(invEntry->value);
    auto dispatchBelt = reinterpret_cast<DispatchBeltFn>(beltEntry->value);

    auto& cb = olp::host::session().callbacks;
    cb = {};
    cb.structSize = sizeof(ol_core_callbacks);
    cb.onItemGridEvent = &onGridEvent;

    olp_bindings_t* fullTable = parseAndBind(nullptr);
    if (!fullTable) return 2;

    FakeUnit localPlayer{};
    localPlayer.kind = kUnitKindPlayer;
    localPlayer.id = 100;
    FakeInventory playerInv{};
    playerInv.owner = &localPlayer;
    localPlayer.unitInventory = &playerInv;
    g_localPlayerIndex = 0;
    g_localPlayerPtr = &localPlayer;

    FakeUnit tab1Owner{};
    tab1Owner.kind = kUnitKindPlayer;
    tab1Owner.id = 201;
    tab1Owner.hasSharedStashState = true;
    FakeInventory tab1Inv{};
    tab1Inv.owner = &tab1Owner;

    FakeUnit tab2Owner{};
    tab2Owner.kind = kUnitKindPlayer;
    tab2Owner.id = 202;
    tab2Owner.hasSharedStashState = true;
    FakeInventory tab2Inv{};
    tab2Inv.owner = &tab2Owner;

    FakeStashTab tabNode2{202, 0, 0, nullptr};
    FakeStashTab tabNode1{201, 0, 0, &tabNode2};
    playerInv.firstStashTab = &tabNode1;

    // 1. Local player containers (Inventory, CustomPage, Cube, PersonalStash) and Trade/Equipment rejection.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 0, 0);
        resetEvents();
        check(dispatchInv(nullptr, packCell(3, 5), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerInventory && g_lastEvent.inventoryPage == 0 &&
                  g_lastEvent.cellX == 3 && g_lastEvent.cellY == 5 && g_lastEvent.player == &localPlayer &&
                  g_lastEvent.item == &item && g_lastEvent.action == kActionActivate &&
                  g_lastEvent.structSize == sizeof(ol_item_grid_event) && g_lastEvent.flags == 0,
              "local player page 0 -> Inventory (4) with unpacked cellX/cellY");

        item.locPage = 6;
        resetEvents();
        check(dispatchInv(nullptr, packCell(7, 2), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerCustomPage && g_lastEvent.inventoryPage == 6 &&
                  g_lastEvent.cellX == 7 && g_lastEvent.cellY == 2,
              "local player page 6 -> CustomPage (9)");

        item.locPage = 3;
        resetEvents();
        check(dispatchInv(nullptr, packCell(1, 1), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerCube && g_lastEvent.inventoryPage == 3,
              "local player page 3 -> Cube (5)");

        item.locPage = 4;
        resetEvents();
        check(dispatchInv(nullptr, packCell(9, 8), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerPersonalStash && g_lastEvent.inventoryPage == 4,
              "local player page 4 -> PersonalStash (7)");

        item.locPage = 2;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "local player trade page 2 is dropped");

        item.locPage = 1;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "local player equipment page 1 is dropped");

        item.locPage = 0;
        resetEvents(0);
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1,
              "onItemGridEvent returning 0 returns false");
    }

    // 2. Local player SharedStash, non-stash page on shared-stash body, missing state/kind, and cycle/hop guard.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &tab2Inv, 0, 4);
        resetEvents();
        check(dispatchInv(nullptr, packCell(4, 6), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerSharedStash && g_lastEvent.inventoryPage == 4 &&
                  g_lastEvent.player == &localPlayer && g_lastEvent.item == &item &&
                  g_lastEvent.cellX == 4 && g_lastEvent.cellY == 6,
              "local player shared stash tab2 page 4 -> SharedStash (8)");

        item.locPage = 0;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared stash body with non-stash page 0 is dropped");

        item.locPage = 3;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared stash body with cube page 3 is dropped");

        item.locPage = 4;
        tab2Owner.hasSharedStashState = false;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared stash tab without state 0xba is dropped");
        tab2Owner.hasSharedStashState = true;

        tab2Owner.kind = kUnitKindNpc;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared stash owner with non-player kind is dropped");
        tab2Owner.kind = kUnitKindPlayer;

        // Cycle in shared-stash tab list terminates within 64 hops and rejects non-member owner.
        FakeStashTab cycA{501, 0, 0, nullptr};
        FakeStashTab cycB{502, 0, 0, &cycA};
        cycA.next = &cycB;
        playerInv.firstStashTab = &cycA;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "cyclic shared-stash tab list terminates and drops non-matching owner");

        // Chain longer than 64 hops stops at hop limit.
        FakeStashTab chain[70]{};
        for (size_t i = 0; i < 69; ++i) {
            chain[i].unitId = static_cast<uint32_t>(1000 + i);
            chain[i].next = &chain[i + 1];
        }
        chain[69].unitId = tab2Owner.id;
        chain[69].next = nullptr;
        playerInv.firstStashTab = &chain[0];
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared-stash tab beyond 64-hop guard is dropped");

        playerInv.firstStashTab = nullptr;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared-stash tab with null firstStashTab is dropped");

        playerInv.firstStashTab = &tabNode1;
        localPlayer.unitInventory = nullptr;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "shared-stash tab with null player inventory is dropped");
        localPlayer.unitInventory = &playerInv;
    }

    // 3. Vendor / NPC shop & gamble items are always dropped across pages 0, 3, 4.
    {
        FakeUnit vendorNpc{};
        vendorNpc.kind = kUnitKindNpc;
        vendorNpc.id = 201;
        vendorNpc.hasSharedStashState = true;
        FakeInventory vendorInv{};
        vendorInv.owner = &vendorNpc;
        FakeItemData data{};
        FakeUnit item = makeItem(data, &vendorInv, 0, 0);

        for (uint8_t p : {uint8_t{0}, uint8_t{3}, uint8_t{4}}) {
            item.locPage = p;
            resetEvents();
            check(!dispatchInv(nullptr, packCell(1, 2), &item) && g_eventCalls == 0,
                  p == 0 ? "vendor NPC item page 0 is dropped"
                         : (p == 3 ? "vendor NPC item page 3 is dropped" : "vendor NPC item page 4 is dropped"));
        }
    }

    // 4. Other player and other player's shared-stash tab are dropped.
    {
        FakeUnit otherPlayer{};
        otherPlayer.kind = kUnitKindPlayer;
        otherPlayer.id = 300;
        FakeInventory otherInv{};
        otherInv.owner = &otherPlayer;
        FakeItemData data{};
        FakeUnit item = makeItem(data, &otherInv, 0, 0);

        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "other player inventory item page 0 is dropped");

        item.locPage = 4;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "other player stash item page 4 without shared-stash state is dropped");

        FakeUnit otherSharedTab{};
        otherSharedTab.kind = kUnitKindPlayer;
        otherSharedTab.id = 999;
        otherSharedTab.hasSharedStashState = true;
        FakeInventory otherSharedInv{};
        otherSharedInv.owner = &otherSharedTab;
        data.ownerInventory = &otherSharedInv;
        item.locPage = 4;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "other player's shared-stash tab (unitId not in localPlayer tab list) is dropped");
    }

    // 5. Non-stored locKind, 32-bit truncation trap (0x100), null chain links, non-item, bad player, and SEH faults.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 1, 0);
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "non-stored locKind=1 is dropped");

        item.locKind = 0x100;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "32-bit truncation trap locKind=0x100 is dropped");

        item.locKind = 0;
        item.data = nullptr;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "item with null unit.data is dropped");

        item.data = &data;
        data.ownerInventory = nullptr;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "item with null item_data.owner_inventory is dropped");

        FakeInventory nullOwnerInv{};
        nullOwnerInv.owner = nullptr;
        data.ownerInventory = &nullOwnerInv;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "item with null inventory.owner is dropped");

        data.ownerInventory = &playerInv;
        item.kind = kUnitKindPlayer;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "non-item unit (item.kind == 0) is dropped");
        item.kind = kUnitKindItem;

        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), nullptr) && g_eventCalls == 0,
              "null item is dropped");

        g_localPlayerIndex = ~0u;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "missing localPlayer (~0u index) is dropped");
        g_localPlayerIndex = 0;

        localPlayer.kind = kUnitKindNpc;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "non-player localPlayer unit is dropped");
        localPlayer.kind = kUnitKindPlayer;

        // Unmapped PAGE_NOACCESS pointer tests SEH fault handling in unit.kind, owner chain and stash tab list.
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const size_t pageSize = si.dwPageSize ? static_cast<size_t>(si.dwPageSize) : 4096u;
        void* noAccess = VirtualAlloc(nullptr, pageSize, MEM_RESERVE, PAGE_NOACCESS);
        if (noAccess) {
            item.data = noAccess;
            resetEvents();
            check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
                  "SEH catches faulting unit.data pointer and drops event");
            item.data = &data;

            data.ownerInventory = static_cast<const FakeInventory*>(noAccess);
            resetEvents();
            check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
                  "SEH catches faulting owner_inventory pointer and drops event");
            data.ownerInventory = &playerInv;

            resetEvents();
            check(!dispatchInv(nullptr, packCell(0, 0), noAccess) && g_eventCalls == 0,
                  "SEH catches faulting item pointer in safeReadUnitKind and drops event");

            FakeStashTab badNextTab{555, 0, 0, static_cast<const FakeStashTab*>(noAccess)};
            playerInv.firstStashTab = &badNextTab;
            data.ownerInventory = &tab2Inv;
            item.locPage = 4;
            resetEvents();
            check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
                  "SEH catches faulting stash_tab.next pointer and drops event");
            playerInv.firstStashTab = &tabNode1;

            FakeInventory badOwnerInv{};
            badOwnerInv.owner = noAccess;
            data.ownerInventory = &badOwnerInv;
            item.locPage = 4;
            resetEvents();
            check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
                  "SEH catches faulting inventory.owner pointer and drops event");

            item.data = noAccess;
            resetEvents();
            check(!dispatchBelt(&localPlayer, &item, 0u) && g_eventCalls == 0,
                  "SEH catches faulting belt item unit.data pointer and drops event");
            item.data = &data;

            data.ownerInventory = &playerInv;
            item.locPage = 0;

            VirtualFree(noAccess, 0, MEM_RELEASE);
        }
    }

    // 6. Local player carrying state 0xba still classifies own pages as Inventory / PersonalStash (never SharedStash).
    {
        localPlayer.hasSharedStashState = true;
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 0, 0);

        resetEvents();
        check(dispatchInv(nullptr, packCell(2, 1), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerInventory && g_lastEvent.inventoryPage == 0,
              "local player with state 0xba still classifies page 0 as Inventory (4)");

        item.locPage = 4;
        resetEvents();
        check(dispatchInv(nullptr, packCell(3, 4), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerPersonalStash && g_lastEvent.inventoryPage == 4,
              "local player with state 0xba still classifies page 4 as PersonalStash (7), not SharedStash");

        item.locPage = 3;
        resetEvents();
        check(dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerCube && g_lastEvent.inventoryPage == 3,
              "local player with state 0xba still classifies page 3 as Cube (5)");

        item.locPage = 6;
        resetEvents();
        check(dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerCustomPage && g_lastEvent.inventoryPage == 6,
              "local player with state 0xba still classifies page 6 as CustomPage (9)");
        localPlayer.hasSharedStashState = false;
    }

    // 7. Belt dispatch validation and ownership enforcement.
    {
        FakeItemData data{};
        FakeUnit beltItem = makeItem(data, &playerInv, 0, 5);
        resetEvents();
        check(dispatchBelt(&localPlayer, &beltItem, 11u) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerBelt && g_lastEvent.cellX == 11 && g_lastEvent.cellY == 0 &&
                  g_lastEvent.inventoryPage == 0 && g_lastEvent.player == &localPlayer &&
                  g_lastEvent.item == &beltItem && g_lastEvent.action == kActionActivate,
              "valid local player belt item -> kContainerBelt (3) with beltSlot in cellX");

        resetEvents();
        check(!dispatchBelt(nullptr, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects null player");

        resetEvents();
        check(!dispatchBelt(&localPlayer, nullptr, 0u) && g_eventCalls == 0,
              "belt dispatch rejects null item");

        FakeUnit otherPlayer{};
        otherPlayer.kind = kUnitKindPlayer;
        otherPlayer.id = 400;
        FakeInventory otherInv{};
        otherInv.owner = &otherPlayer;
        resetEvents();
        check(!dispatchBelt(&otherPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects non-local player");

        data.ownerInventory = &otherInv;
        resetEvents();
        check(!dispatchBelt(&localPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects item owned by another player");

        data.ownerInventory = &tab1Inv;
        resetEvents();
        check(!dispatchBelt(&localPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects item owned by shared-stash tab");

        data.ownerInventory = nullptr;
        resetEvents();
        check(!dispatchBelt(&localPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects item with null owner_inventory");

        data.ownerInventory = &playerInv;
        beltItem.kind = kUnitKindNpc;
        resetEvents();
        check(!dispatchBelt(&localPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects non-item unit");
        beltItem.kind = kUnitKindItem;

        localPlayer.kind = kUnitKindNpc;
        resetEvents();
        check(!dispatchBelt(&localPlayer, &beltItem, 0u) && g_eventCalls == 0,
              "belt dispatch rejects non-player localPlayer");
        localPlayer.kind = kUnitKindPlayer;
    }

    // 8. Controller vs KeyboardMouse inputSource and Shift/Ctrl/Alt modifiers.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 0, 0);

        g_rootUi.inputSource = 0;
        g_rootUiPtr = &g_rootUi;
        g_keyShift = 0;
        g_keyControl = 0;
        g_keyAlt = 0;
        resetEvents();
        check(dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1 &&
                  g_lastEvent.inputSource == kSourceKeyboardMouse && g_lastEvent.modifiers == 0u &&
                  g_lastEvent.flags == 0u,
              "keyboard/mouse inputSource (1) and zero modifiers");

        g_rootUi.inputSource = 1;
        g_keyShift = 1;
        g_keyControl = 1;
        g_keyAlt = 0;
        resetEvents();
        check(dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1 &&
                  g_lastEvent.inputSource == kSourceController &&
                  g_lastEvent.modifiers == (kModShift | kModControl) && g_lastEvent.flags == 0u,
              "controller inputSource (2) with Shift|Ctrl modifiers on inventory use");

        g_keyShift = 1;
        g_keyControl = 1;
        g_keyAlt = 1;
        resetEvents();
        check(dispatchBelt(&localPlayer, &item, 2u) && g_eventCalls == 1 &&
                  g_lastEvent.inputSource == kSourceController &&
                  g_lastEvent.modifiers == (kModShift | kModControl | kModAlt) && g_lastEvent.flags == 0u,
              "controller inputSource (2) with Shift|Ctrl|Alt modifiers on belt use");

        g_rootUiPtr = nullptr;
        g_keyShift = 0;
        g_keyControl = 0;
        g_keyAlt = 0;
        resetEvents();
        check(dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 1 &&
                  g_lastEvent.inputSource == kSourceKeyboardMouse,
              "null *root_ui falls back to KeyboardMouse (1)");
        g_rootUiPtr = &g_rootUi;
        g_rootUi.inputSource = 0;
    }

    // Callback structSize / null-callback guards.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 0, 0);
        cb.onItemGridEvent = nullptr;
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "null onItemGridEvent callback fails closed");
        cb.onItemGridEvent = &onGridEvent;
        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onItemGridEvent));
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && g_eventCalls == 0,
              "truncated ol_core_callbacks structSize fails closed");
        cb.structSize = sizeof(ol_core_callbacks);
    }

    // 9. Missing required symbol fails closed without crashing and reloads cleanly after resetItemGridForTests.
    {
        FakeItemData data{};
        FakeUnit item = makeItem(data, &playerInv, 0, 0);
        const char* kMissingChecks[] = {
            "game.field.unit.kind",
            "game.field.unit.id",
            "game.const.unit_kind_player",
            "game.const.unit_kind_item",
            "game.fn.unit_get_inventory",
            "game.fn.shared_stash_first_tab",
            "game.field.stash_tab.unit_id",
            "game.field.stash_tab.next",
        };
        for (const char* missingSym : kMissingChecks) {
            g_logs.clear();
            olp_bindings_t* partial = parseAndBind(missingSym);
            if (!partial) continue;
            resetEvents();
            const bool invRes = dispatchInv(nullptr, packCell(0, 0), &item);
            const bool beltRes = dispatchBelt(&localPlayer, &item, 0u);
            bool loggedMissing = false;
            for (const std::string& line : g_logs) {
                if (line.find("OLP-ITEM-GRID") != std::string::npos && line.find(missingSym) != std::string::npos)
                    loggedMissing = true;
            }
            const std::string label = std::string("missing ") + missingSym + " fails closed without crashing";
            check(!invRes && !beltRes && g_eventCalls == 0 && loggedMissing, label.c_str());
            olp::host::unbindGameSymbols();
            olp::host::resetItemGridForTests();
            olp_bindings_free(partial);
        }

        // Unbound table fails closed, then rebinding fullTable + resetItemGridForTests restores dispatch.
        olp::host::unbindGameSymbols();
        olp::host::resetItemGridForTests();
        resetEvents();
        check(!dispatchInv(nullptr, packCell(0, 0), &item) && !dispatchBelt(&localPlayer, &item, 0u) &&
                  g_eventCalls == 0,
              "unbound game symbols fail closed");

        const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        olp::host::bindGameSymbols(fullTable, base);
        olp::host::resetItemGridForTests();
        resetEvents();
        check(dispatchInv(nullptr, packCell(1, 2), &item) && g_eventCalls == 1 &&
                  g_lastEvent.container == kContainerInventory,
              "rebinding full table + resetItemGridForTests cleanly reloads symbols");
    }

    // Optional real binding-table verification (e.g., bindings/d2r-91923-clean.toml).
    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        char err[256] = {};
        olp_bindings_t* realTable = olp_bindings_load(argv[1], err, sizeof err);
        check(realTable != nullptr, "loaded real bindings TOML for symbol verification");
        if (realTable) {
            olp::host::bindGameSymbols(realTable, 0x140000000ull);
            struct SymSpec {
                const char* name;
                ol_cr_binding_kind_t kind;
            };
            const SymSpec kRequired[] = {
                {"game.fn.item_get_location", OL_CR_BIND_FN},
                {"game.fn.client_local_player_index", OL_CR_BIND_FN},
                {"game.fn.client_player_by_index", OL_CR_BIND_FN},
                {"game.fn.input_key_down", OL_CR_BIND_FN},
                {"game.fn.unit_has_state", OL_CR_BIND_FN},
                {"game.fn.unit_get_inventory", OL_CR_BIND_FN},
                {"game.fn.shared_stash_first_tab", OL_CR_BIND_FN},
                {"game.var.root_ui", OL_CR_BIND_VAR},
                {"game.field.item_location.kind", OL_CR_BIND_FIELD},
                {"game.field.item_location.page", OL_CR_BIND_FIELD},
                {"game.field.unit.kind", OL_CR_BIND_FIELD},
                {"game.field.unit.id", OL_CR_BIND_FIELD},
                {"game.field.unit.data", OL_CR_BIND_FIELD},
                {"game.field.item_data.owner_inventory", OL_CR_BIND_FIELD},
                {"game.field.inventory.owner", OL_CR_BIND_FIELD},
                {"game.field.stash_tab.unit_id", OL_CR_BIND_FIELD},
                {"game.field.stash_tab.next", OL_CR_BIND_FIELD},
                {"game.field.root_ui.input_source", OL_CR_BIND_FIELD},
                {"game.const.item_location_kind_stored", OL_CR_BIND_CONST},
                {"game.const.unit_kind_player", OL_CR_BIND_CONST},
                {"game.const.unit_kind_item", OL_CR_BIND_CONST},
                {"game.const.item_page_inventory", OL_CR_BIND_CONST},
                {"game.const.item_page_custom", OL_CR_BIND_CONST},
                {"game.const.state_shared_stash", OL_CR_BIND_CONST},
                {"game.const.input_source_controller", OL_CR_BIND_CONST},
            };
            bool allResolved = true;
            for (const SymSpec& spec : kRequired) {
                uint64_t val = 0;
                if (!olp::host::lookupGameSymbol(spec.name, spec.kind, val)) {
                    std::printf("FAIL missing real symbol %s\n", spec.name);
                    allResolved = false;
                }
            }
            check(allResolved, "all 25 item_grid symbols resolve via lookupGameSymbol against real TOML");
            olp::host::unbindGameSymbols();
            olp_bindings_free(realTable);
        }
    }

    olp::host::unbindGameSymbols();
    olp::host::resetItemGridForTests();
    olp_bindings_free(fullTable);

    std::printf("%s item_grid_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
