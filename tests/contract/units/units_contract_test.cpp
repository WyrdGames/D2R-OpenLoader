/* SPDX-License-Identifier: MIT
 * Contract tests for the units service (ol_world_api, ol_item_actions_api).
 * Covers WU-01..03, WU-06, WU-12..15, NW-05, IT-18, IT-19.
 *
 * The test constructs a UnitService with local test data (no backend needed
 * for most tests) and verifies the plugin-facing API.  Backend-driven tests
 * go through the bridge layer compiled in backend_bridge.cpp.
 */
#include <openloader/units/unit_service.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* msg, int line) {
    if (cond) { g_passed++; } else { std::fprintf(stderr, "FAIL line %d: %s\n", line, msg); g_failed++; }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

// --- Tests (no backend — local data only) ---

void test_handleRegistry() {
    using namespace openloader::units;
    HandleRegistry reg;

    uint64_t h1 = reg.acquire(OL_UNIT_PLAYER, 1);
    CHECK(h1 != 0);
    uint64_t h2 = reg.acquire(OL_UNIT_PLAYER, 1);
    CHECK(h1 == h2);
    uint64_t h3 = reg.acquire(OL_UNIT_MONSTER, 2);
    CHECK(h3 != h1);

    uint32_t type = 0, id = 0;
    CHECK(reg.resolve(h1, type, id));
    CHECK(type == OL_UNIT_PLAYER && id == 1);
    CHECK(!reg.resolve(99999, type, id));

    reg.newEpoch();
    CHECK(!reg.resolve(h1, type, id));
}

void test_localPlayer() {
    using namespace openloader::units;
    UnitService svc;
    svc.setLocalPlayer(OL_UNIT_PLAYER, 1);

    ol_plugin self = {1};
    ol_unit player{};
    CHECK(svc.getLocalPlayer(self, &player) == OL_OK);
    CHECK(player.value != 0);

    uint32_t t = 0, id = 0;
    CHECK(svc.handles().resolve(player.value, t, id));
    CHECK(t == OL_UNIT_PLAYER && id == 1);

    svc.clearLocalPlayer();
    CHECK(svc.getLocalPlayer(self, &player) == OL_ERR_UNAVAILABLE);
}

void test_resolveUnit_noBackend() {
    using namespace openloader::units;
    UnitService svc;
    // Without a backend, resolveUnit still works (no verification)
    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);
    CHECK(u.value != 0);
    ol_unit u2{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u2) == OL_OK);
    CHECK(u.value == u2.value);
}

void test_hoveredUnit() {
    using namespace openloader::units;
    UnitService svc;
    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.getHoveredUnit(self, &u) == OL_ERR_NOT_FOUND);
    svc.setHoveredUnit(OL_UNIT_MONSTER, 2);
    CHECK(svc.getHoveredUnit(self, &u) == OL_OK);
    CHECK(u.value != 0);
    svc.clearHoveredUnit();
    CHECK(svc.getHoveredUnit(self, &u) == OL_ERR_NOT_FOUND);
}

void test_getUnitInfo_noBackend() {
    using namespace openloader::units;
    UnitService svc;
    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);

    ol_unit_info info{};
    CHECK(svc.getUnitInfo(self, u, &info) == OL_OK);
    CHECK(info.type == OL_UNIT_PLAYER);
    CHECK(info.id == 1);
}

void test_getUnitName() {
    using namespace openloader::units;
    UnitService svc;
    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);

    char buf[64]{};
    size_t len = 0;
    CHECK(svc.getUnitName(self, u, buf, sizeof(buf), &len) == OL_OK);
    CHECK(len > 0);

    size_t needed = 0;
    CHECK(svc.getUnitName(self, u, nullptr, 0, &needed) == OL_OK);
    CHECK(needed == len);
}

void test_getAreaInfo_local() {
    using namespace openloader::units;
    UnitService svc;
    UnitService::AreaData area;
    area.areaId = 42;
    area.act = 2;
    area.difficulty = OL_DIFFICULTY_HELL;
    area.areaLevel = 85;
    area.flags = OL_AREA_TOWN | OL_AREA_WAYPOINT;
    area.nameId = 123;
    area.waypointIndex = 5;
    svc.addArea(area);

    ol_plugin self = {1};
    ol_area_info info{};
    CHECK(svc.getAreaInfo(self, 42, &info) == OL_OK);
    CHECK(info.act == 2);
    CHECK(info.difficulty == OL_DIFFICULTY_HELL);
    CHECK(info.areaLevel == 85);
    CHECK((info.flags & OL_AREA_TOWN) != 0);
    CHECK(info.waypointIndex == 5);

    CHECK(svc.getAreaInfo(self, 999, &info) == OL_ERR_NOT_FOUND);
}

void test_itemInfo() {
    using namespace openloader::units;
    UnitService svc;

    UnitService::ItemData item;
    item.id = 100;
    item.classId = 50;
    item.code = OL_ITEM_CODE('h', 'p', '1', ' ');
    item.quality = OL_QUALITY_UNIQUE;
    item.itemLevel = 85;
    item.flags = OL_ITEMF_IDENTIFIED | OL_ITEMF_SOCKETED;
    item.location = OL_ITEM_LOC_INVENTORY;
    item.page = 0;
    item.gridX = 2;
    item.gridY = 1;
    item.width = 2;
    item.height = 3;
    item.sockets = 3;
    item.quantity = 1;
    item.ownerType = OL_UNIT_PLAYER;
    item.ownerId = 1;
    item.name = "Windforce";
    svc.addItem(item);

    ol_plugin self = {1};
    ol_unit itemUnit{};
    itemUnit.value = svc.handles().acquire(OL_UNIT_ITEM, 100);
    CHECK(itemUnit.value != 0);

    ol_item_info info{};
    CHECK(svc.getItemInfo(self, itemUnit, &info) == OL_OK);
    CHECK(info.id == 100);
    CHECK(info.classId == 50);
    CHECK(info.code == OL_ITEM_CODE('h', 'p', '1', ' '));
    CHECK(info.quality == OL_QUALITY_UNIQUE);
    CHECK(info.itemLevel == 85);
    CHECK((info.flags & OL_ITEMF_IDENTIFIED) != 0);
    CHECK((info.flags & OL_ITEMF_SOCKETED) != 0);
    CHECK(info.location == OL_ITEM_LOC_INVENTORY);
    CHECK(info.gridX == 2);
    CHECK(info.gridY == 1);
    CHECK(info.width == 2);
    CHECK(info.height == 3);
    CHECK(info.sockets == 3);

    // Type mismatch
    ol_unit playerUnit{};
    playerUnit.value = svc.handles().acquire(OL_UNIT_PLAYER, 1);
    CHECK(svc.getItemInfo(self, playerUnit, &info) == OL_ERR_TYPE_MISMATCH);
}

void test_itemName() {
    using namespace openloader::units;
    UnitService svc;
    UnitService::ItemData item;
    item.id = 100;
    item.name = "Windforce";
    svc.addItem(item);

    ol_plugin self = {1};
    ol_unit itemUnit{};
    itemUnit.value = svc.handles().acquire(OL_UNIT_ITEM, 100);

    char buf[64]{};
    size_t len = 0;
    CHECK(svc.getItemName(self, itemUnit, 1, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::string(buf) == "Windforce");
    CHECK(len == 9);

    char small[5]{};
    size_t slen = 0;
    CHECK(svc.getItemName(self, itemUnit, 1, small, sizeof(small), &slen) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(slen == 9);
}

void test_enumSocketed() {
    using namespace openloader::units;
    UnitService svc;
    UnitService::ItemData item;
    item.id = 100;
    item.socketedItemIds = {200, 201, 202};
    svc.addItem(item);

    ol_plugin self = {1};
    ol_unit itemUnit{};
    itemUnit.value = svc.handles().acquire(OL_UNIT_ITEM, 100);

    ol_unit socketed[8]{};
    uint32_t count = 0;
    CHECK(svc.enumSocketed(self, itemUnit, socketed, 8, &count) == OL_OK);
    CHECK(count == 3);
    CHECK(socketed[0].value != 0);
    CHECK(socketed[1].value != 0);
    CHECK(socketed[2].value != 0);
}

void test_enumItems() {
    using namespace openloader::units;
    UnitService svc;

    UnitService::ItemData item1; item1.id = 100; item1.location = OL_ITEM_LOC_INVENTORY;
    item1.ownerType = OL_UNIT_PLAYER; item1.ownerId = 1; svc.addItem(item1);
    UnitService::ItemData item2; item2.id = 101; item2.location = OL_ITEM_LOC_INVENTORY;
    item2.ownerType = OL_UNIT_PLAYER; item2.ownerId = 1; svc.addItem(item2);
    UnitService::ItemData item3; item3.id = 102; item3.location = OL_ITEM_LOC_STASH;
    item3.ownerType = OL_UNIT_PLAYER; item3.ownerId = 1; svc.addItem(item3);

    ol_plugin self = {1};
    ol_unit owner{}; owner.value = svc.handles().acquire(OL_UNIT_PLAYER, 1);

    ol_unit items[8]{};
    uint32_t count = 0;
    CHECK(svc.enumItems(self, owner, OL_ITEM_LOC_NONE, 0, items, 8, &count) == OL_OK);
    CHECK(count == 3);
    CHECK(svc.enumItems(self, owner, OL_ITEM_LOC_INVENTORY, 0, items, 8, &count) == OL_OK);
    CHECK(count == 2);
    CHECK(svc.enumItems(self, owner, OL_ITEM_LOC_STASH, 0, items, 8, &count) == OL_OK);
    CHECK(count == 1);
}

void test_grid() {
    using namespace openloader::units;
    UnitService svc;

    UnitService::ItemData item1;
    item1.id = 100; item1.location = OL_ITEM_LOC_INVENTORY;
    item1.ownerType = OL_UNIT_PLAYER; item1.ownerId = 1;
    item1.gridX = 0; item1.gridY = 0; item1.width = 2; item1.height = 3;
    svc.addItem(item1);

    ol_plugin self = {1};
    ol_unit owner{}; owner.value = svc.handles().acquire(OL_UNIT_PLAYER, 1);

    ol_grid_info grid{};
    CHECK(svc.getGrid(self, owner, OL_ITEM_LOC_INVENTORY, 0, &grid) == OL_OK);
    CHECK(grid.width == 10);
    CHECK(grid.height == 4);
    CHECK((grid.rows[0] & 0x03) == 0x03);
    CHECK((grid.rows[1] & 0x03) == 0x03);
    CHECK((grid.rows[2] & 0x03) == 0x03);
    CHECK((grid.rows[3] & 0x03) == 0x00);
}

void test_findFreeCell() {
    using namespace openloader::units;
    UnitService svc;

    UnitService::ItemData item1;
    item1.id = 100; item1.location = OL_ITEM_LOC_INVENTORY;
    item1.ownerType = OL_UNIT_PLAYER; item1.ownerId = 1;
    item1.gridX = 0; item1.gridY = 0; item1.width = 2; item1.height = 3;
    svc.addItem(item1);

    ol_plugin self = {1};
    ol_unit owner{}; owner.value = svc.handles().acquire(OL_UNIT_PLAYER, 1);

    int32_t x = -1, y = -1;
    CHECK(svc.findFreeCell(self, owner, OL_ITEM_LOC_INVENTORY, 0, 1, 1, &x, &y) == OL_OK);
    CHECK(x >= 2 || y >= 3);

    int32_t x2 = -1, y2 = -1;
    CHECK(svc.findFreeCell(self, owner, OL_ITEM_LOC_INVENTORY, 0, 2, 2, &x2, &y2) == OL_OK);
    CHECK(x2 >= 0 && y2 >= 0);
}

void test_fillWorldApi() {
    using namespace openloader::units;
    UnitService svc;
    svc.setLocalPlayer(OL_UNIT_PLAYER, 1);
    setCurrentUnitService(&svc);

    ol_world_api api{};
    svc.fillWorldApi(&api);
    CHECK(api.structSize == OL_WORLD_API_V1_SIZE);
    CHECK(api.version == OL_WORLD_VERSION);
    CHECK(api.getLocalPlayer != nullptr);
    CHECK(api.resolveUnit != nullptr);
    CHECK(api.getHoveredUnit != nullptr);
    CHECK(api.enumUnits != nullptr);
    CHECK(api.getUnitInfo != nullptr);
    CHECK(api.getUnitName != nullptr);
    CHECK(api.getStat != nullptr);
    CHECK(api.enumStats != nullptr);
    CHECK(api.hasState != nullptr);
    CHECK(api.enumStates != nullptr);
    CHECK(api.getAreaInfo != nullptr);
    CHECK(api.getItemInfo != nullptr);
    CHECK(api.getItemName != nullptr);
    CHECK(api.enumSocketed != nullptr);
    CHECK(api.enumItems != nullptr);
    CHECK(api.getGrid != nullptr);
    CHECK(api.findFreeCell != nullptr);
    CHECK(api.getSession != nullptr);
    CHECK(api.getStateTimer != nullptr);
    CHECK(api.getCooldown != nullptr);
    CHECK(api.setCostPrediction != nullptr);

    ol_plugin self = {1};
    ol_unit player{};
    CHECK(api.getLocalPlayer(self, &player) == OL_OK);
    CHECK(player.value != 0);

    setCurrentUnitService(nullptr);
}

void test_fillItemActionsApi() {
    using namespace openloader::units;
    UnitService svc;
    setCurrentUnitService(&svc);

    ol_item_actions_api api{};
    svc.fillItemActionsApi(&api);
    CHECK(api.structSize == OL_ITEM_ACTIONS_API_V1_SIZE);
    CHECK(api.version == OL_ITEM_ACTIONS_VERSION);
    CHECK(api.submit != nullptr);

    setCurrentUnitService(nullptr);
}

void test_staleHandle() {
    using namespace openloader::units;
    UnitService svc;

    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);

    ol_unit_info info{};
    CHECK(svc.getUnitInfo(self, u, &info) == OL_OK);

    svc.handles().newEpoch();
    CHECK(svc.getUnitInfo(self, u, &info) == OL_ERR_STALE_HANDLE);

    ol_unit u2{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u2) == OL_OK);
    CHECK(u2.value != u.value);
    CHECK(svc.getUnitInfo(self, u2, &info) == OL_OK);
}

} // namespace

int main() {
    test_handleRegistry();
    test_localPlayer();
    test_resolveUnit_noBackend();
    test_hoveredUnit();
    test_getUnitInfo_noBackend();
    test_getUnitName();
    test_getAreaInfo_local();
    test_itemInfo();
    test_itemName();
    test_enumSocketed();
    test_enumItems();
    test_grid();
    test_findFreeCell();
    test_fillWorldApi();
    test_fillItemActionsApi();
    test_staleHandle();

    std::fprintf(stderr, "units contract: %d passed, %d failed\n",
                 g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
