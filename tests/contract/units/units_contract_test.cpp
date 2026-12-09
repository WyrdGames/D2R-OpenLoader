/* SPDX-License-Identifier: MIT
 * Contract tests for the units service (ol_world_api, ol_item_actions_api).
 * Covers WU-01..03, WU-04/05 (session), WU-06, WU-12..15, NW-05, IT-18,
 * IT-19; structSize copy-out, enumUnits growth, backend re-entrancy.
 *
 * The test constructs a UnitService with local test data (no backend needed
 * for most tests) and verifies the plugin-facing API.  Backend-driven tests
 * go through the bridge layer compiled in backend_bridge.cpp.
 */
#include <openloader/units/register.h>
#include <openloader/units/unit_service.h>

#include "test_backends.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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
    info.structSize = sizeof(info);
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
    info.structSize = sizeof(info);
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
    info.structSize = sizeof(info);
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
    grid.structSize = sizeof(grid);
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
    info.structSize = sizeof(info);
    CHECK(svc.getUnitInfo(self, u, &info) == OL_OK);

    svc.handles().newEpoch();
    CHECK(svc.getUnitInfo(self, u, &info) == OL_ERR_STALE_HANDLE);

    ol_unit u2{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u2) == OL_OK);
    CHECK(u2.value != u.value);
    CHECK(svc.getUnitInfo(self, u2, &info) == OL_OK);
}


// --- Backend-driven tests (test_backends.cpp) ---

openloader::units::UnitService* g_hookService = nullptr;
int g_hookCalls = 0;

// Re-enters the service from inside the backend: deadlocks if the service
// holds its mutex across host backend calls.
void reenterHook() {
    ol_unit u{};
    g_hookService->getHoveredUnit(ol_plugin{9}, &u);
    ol_session_info s{};
    s.structSize = sizeof(s);
    if (g_hookService->getSession(ol_plugin{9}, &s) == OL_OK) g_hookCalls++;
}

void test_enumUnits_growth() {
    using namespace openloader::units;
    units_test::reset();
    // More than the service's first-call buffer (256), and the backend keeps
    // spawning between the size query and the fill.
    for (uint32_t i = 0; i < 300; ++i) units_test::addUnit(OL_UNIT_MONSTER, 100 + i, 5, 1);
    units_test::setSpawnPerEnum(50);

    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    ol_plugin self = {1};
    std::vector<ol_unit> out(1000);
    uint32_t count = 0;
    CHECK(svc.enumUnits(self, OL_UNIT_MASK(OL_UNIT_MONSTER), out.data(),
                        static_cast<uint32_t>(out.size()), &count) == OL_OK);
    CHECK(units_test::enumCalls() == 2);
    // The first call reported 300, the second 350 (50 spawned) into a
    // 300-slot buffer: only the 300 ids actually written are returned.
    CHECK(count == 300);
    bool allValid = true;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t t = 0, id = 0;
        if (!svc.handles().resolve(out[i].value, t, id) || t != OL_UNIT_MONSTER) allValid = false;
    }
    CHECK(allValid);

    // Too-small caller buffer.
    units_test::setSpawnPerEnum(0);
    ol_unit small[4]{};
    CHECK(svc.enumUnits(self, OL_UNIT_MASK(OL_UNIT_MONSTER), small, 4, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count >= 300);
    CHECK(small[3].value != 0);
}

void test_enumUnits_mixedTypes() {
    using namespace openloader::units;
    units_test::reset();
    units_test::addUnit(OL_UNIT_PLAYER, 1, 0, 1);
    units_test::addUnit(OL_UNIT_MONSTER, 2, 7, 1);
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    ol_unit out[4]{};
    uint32_t count = 0;
    CHECK(svc.enumUnits(ol_plugin{1}, OL_UNIT_MASK(OL_UNIT_PLAYER) | OL_UNIT_MASK(OL_UNIT_MONSTER),
                        out, 4, &count) == OL_OK);
    CHECK(count == 2);
    uint32_t t = 0, id = 0;
    CHECK(svc.handles().resolve(out[1].value, t, id));
    CHECK(t == OL_UNIT_MONSTER && id == 2);
}

void test_backendUnitInfo() {
    using namespace openloader::units;
    units_test::reset();
    units_test::addUnit(OL_UNIT_MONSTER, 2, 7, 3);
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_MONSTER, 2, &u) == OL_OK);
    CHECK(svc.resolveUnit(self, OL_UNIT_MONSTER, 99, &u) == OL_ERR_NOT_FOUND);
    CHECK(svc.resolveUnit(self, OL_UNIT_MONSTER, 2, &u) == OL_OK);
    ol_unit_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getUnitInfo(self, u, &info) == OL_OK);
    CHECK(info.structSize == sizeof(ol_unit_info));
    CHECK(info.classId == 7);
    CHECK(info.areaId == 3);
    CHECK(info.maxLife == 256 * 60);

    // 16-byte caller struct: exactly 16 bytes written (ASan guards the rest).
    auto* raw = static_cast<uint8_t*>(std::malloc(16));
    const uint32_t sz = 16;
    std::memcpy(raw, &sz, 4);
    CHECK(svc.getUnitInfo(self, u, reinterpret_cast<ol_unit_info*>(raw)) == OL_OK);
    uint32_t written = 0, classId = 0;
    std::memcpy(&written, raw, 4);
    std::memcpy(&classId, raw + offsetof(ol_unit_info, classId), 4);
    CHECK(written == 16);
    CHECK(classId == 7);
    std::free(raw);
}

void test_structSize_world() {
    using namespace openloader::units;
    units_test::reset();
    UnitService svc;
    UnitService::ItemData item;
    item.id = 100; item.classId = 50; item.location = OL_ITEM_LOC_INVENTORY;
    item.ownerType = OL_UNIT_PLAYER; item.ownerId = 1;
    svc.addItem(item);
    UnitService::AreaData area;
    area.areaId = 7; area.act = 1;
    svc.addArea(area);
    ol_plugin self = {1};
    ol_unit itemUnit{}; itemUnit.value = svc.handles().acquire(OL_UNIT_ITEM, 100);
    ol_unit owner{}; owner.value = svc.handles().acquire(OL_UNIT_PLAYER, 1);

    // Heap buffers of the caller's exact size: ASan flags any write past them.
    auto probe = [&](uint32_t size, auto call) {
        auto* raw = static_cast<uint8_t*>(std::malloc(size));
        std::memset(raw, 0xEE, size);
        std::memcpy(raw, &size, 4);
        const ol_result rc = call(raw);
        uint32_t written = 0;
        std::memcpy(&written, raw, 4);
        std::free(raw);
        return rc == OL_OK && written == size;
    };
    CHECK(probe(16, [&](uint8_t* p) { return svc.getItemInfo(self, itemUnit, reinterpret_cast<ol_item_info*>(p)); }));
    CHECK(probe(16, [&](uint8_t* p) { return svc.getGrid(self, owner, OL_ITEM_LOC_INVENTORY, 0, reinterpret_cast<ol_grid_info*>(p)); }));
    CHECK(probe(12, [&](uint8_t* p) { return svc.getAreaInfo(self, 7, reinterpret_cast<ol_area_info*>(p)); }));
    CHECK(probe(8, [&](uint8_t* p) { return svc.getSession(self, reinterpret_cast<ol_session_info*>(p)); }));

    // structSize 0 is rejected before anything is written.
    ol_item_info zi{};
    CHECK(svc.getItemInfo(self, itemUnit, &zi) == OL_ERR_BAD_STRUCT_SIZE);
    ol_grid_info zg{};
    CHECK(svc.getGrid(self, owner, OL_ITEM_LOC_INVENTORY, 0, &zg) == OL_ERR_BAD_STRUCT_SIZE);
    ol_area_info za{};
    CHECK(svc.getAreaInfo(self, 7, &za) == OL_ERR_BAD_STRUCT_SIZE);
    ol_session_info zs{};
    CHECK(svc.getSession(self, &zs) == OL_ERR_BAD_STRUCT_SIZE);
}

void test_statsAndStates() {
    using namespace openloader::units;
    units_test::reset();
    units_test::addUnit(OL_UNIT_PLAYER, 1, 0, 1);
    units_test::addStat(OL_UNIT_PLAYER, 1, 0, 0, 25);   // strength
    units_test::addStat(OL_UNIT_PLAYER, 1, 2, 0, 30);
    units_test::addStat(OL_UNIT_PLAYER, 1, 3, 0, 15);
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    // Local (event-fed) values override and extend the backend's.
    svc.setUnitStat(OL_UNIT_PLAYER, 1, 2, 0, 28, 35);
    svc.setUnitStat(OL_UNIT_PLAYER, 1, 107, 5, 1, 3);

    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);

    int32_t v = 0;
    CHECK(svc.getStat(self, u, 0, 0, OL_STAT_EFFECTIVE, &v) == OL_OK && v == 25);
    CHECK(svc.getStat(self, u, 2, 0, OL_STAT_BASE, &v) == OL_OK && v == 28);
    CHECK(svc.getStat(self, u, 2, 0, OL_STAT_EFFECTIVE, &v) == OL_OK && v == 35);
    CHECK(svc.getStat(self, u, 9, 0, OL_STAT_EFFECTIVE, &v) == OL_ERR_NOT_FOUND);
    CHECK(svc.getStat(self, u, 0, 0, 7, &v) == OL_ERR_INVALID_ARG);

    // Size query, then a full read: sorted by (statId, layer).
    uint32_t count = 0;
    CHECK(svc.enumStats(self, u, OL_STAT_EFFECTIVE, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 4);
    ol_stat_entry stats[8]{};
    stats[0].structSize = sizeof(ol_stat_entry);
    CHECK(svc.enumStats(self, u, OL_STAT_EFFECTIVE, stats, 8, &count) == OL_OK);
    CHECK(count == 4);
    CHECK(stats[0].statId == 0 && stats[0].value == 25);
    CHECK(stats[1].statId == 2 && stats[1].value == 35);
    CHECK(stats[2].statId == 3 && stats[2].value == 15);
    CHECK(stats[3].statId == 107 && stats[3].layer == 5 && stats[3].value == 3);
    CHECK(stats[3].structSize == sizeof(ol_stat_entry));

    // Element 0's structSize is the stride: a 24-byte (newer) element.
    struct Wide { ol_stat_entry e; uint32_t extra[2]; };
    Wide wide[4]{};
    wide[0].e.structSize = sizeof(Wide);
    wide[1].extra[0] = 0xABCDu;
    CHECK(svc.enumStats(self, u, OL_STAT_BASE, &wide[0].e, 4, &count) == OL_OK);
    CHECK(wide[1].e.statId == 2 && wide[1].e.value == 28);
    CHECK(wide[1].e.structSize == sizeof(ol_stat_entry));
    CHECK(wide[1].extra[0] == 0xABCDu);
    CHECK(wide[3].e.statId == 107);

    // An 8-byte (older) element: structSize + statId only, packed.
    auto* raw = static_cast<uint8_t*>(std::malloc(8 * 4));
    const uint32_t stride = 8;
    std::memcpy(raw, &stride, 4);
    CHECK(svc.enumStats(self, u, OL_STAT_EFFECTIVE, reinterpret_cast<ol_stat_entry*>(raw), 4, &count) == OL_OK);
    uint32_t sid = 0, ssz = 0;
    std::memcpy(&ssz, raw + 8 * 2, 4);
    std::memcpy(&sid, raw + 8 * 2 + 4, 4);
    CHECK(ssz == 8 && sid == 3);
    std::free(raw);

    ol_stat_entry bad[2]{};
    CHECK(svc.enumStats(self, u, OL_STAT_EFFECTIVE, bad, 2, &count) == OL_ERR_BAD_STRUCT_SIZE);

    // States.
    int32_t has = -1;
    CHECK(svc.hasState(self, u, 11, &has) == OL_OK && has == 0);
    svc.setUnitState(OL_UNIT_PLAYER, 1, 40, true);
    svc.setUnitState(OL_UNIT_PLAYER, 1, 11, true);
    svc.setUnitState(OL_UNIT_PLAYER, 1, 25, true);
    svc.setUnitState(OL_UNIT_PLAYER, 1, 25, false);
    svc.setUnitState(OL_UNIT_MONSTER, 1, 99, true);  // another unit
    CHECK(svc.hasState(self, u, 11, &has) == OL_OK && has == 1);
    CHECK(svc.hasState(self, u, 25, &has) == OL_OK && has == 0);
    uint32_t ids[4]{};
    CHECK(svc.enumStates(self, u, ids, 4, &count) == OL_OK);
    CHECK(count == 2 && ids[0] == 11 && ids[1] == 40);
    CHECK(svc.enumStates(self, u, ids, 1, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 2 && ids[0] == 11);

    svc.forgetUnit(OL_UNIT_PLAYER, 1);
    CHECK(svc.enumStates(self, u, ids, 4, &count) == OL_OK && count == 0);
}

void test_backendItemInfo() {
    using namespace openloader::units;
    units_test::reset();
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr,
                     units_test::dataItemsBackend(), nullptr);
    ol_plugin self = {1};
    ol_unit it{}; it.value = svc.handles().acquire(OL_UNIT_ITEM, 500);
    ol_item_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getItemInfo(self, it, &info) == OL_OK);
    CHECK(info.structSize == sizeof(ol_item_info));
    CHECK(info.id == 500);
    CHECK(info.classId == 33);
    CHECK(info.code == 0x20327068u);
    CHECK(info.quality == 4);
    CHECK(info.itemLevel == 70);
    CHECK(info.flags == 0x41u);
    CHECK(info.location == OL_ITEM_LOC_INVENTORY);
    CHECK(info.gridX == 3 && info.gridY == 1);
    CHECK(info.width == 1 && info.height == 2);
    CHECK(info.quantity == 5);
    uint32_t ot = 0, oid = 0;
    CHECK(info.owner.value != 0 && svc.handles().resolve(info.owner.value, ot, oid));
    CHECK(ot == OL_UNIT_PLAYER && oid == 1);

    // A truncated record: fields past it keep their defaults.
    ol_unit it2{}; it2.value = svc.handles().acquire(OL_UNIT_ITEM, 501);
    ol_item_info info2{};
    info2.structSize = sizeof(info2);
    CHECK(svc.getItemInfo(self, it2, &info2) == OL_OK);
    CHECK(info2.classId == 33 && info2.quality == 4);
    CHECK(info2.itemLevel == 0);
    CHECK(info2.width == 1 && info2.height == 1 && info2.quantity == 1);
    CHECK(info2.owner.value == 0);

    ol_unit it3{}; it3.value = svc.handles().acquire(OL_UNIT_ITEM, 502);
    CHECK(svc.getItemInfo(self, it3, &info2) == OL_ERR_NOT_FOUND);
}

void test_backendArea() {
    using namespace openloader::units;
    units_test::reset();
    units_test::addArea(10, 0, 15, 0x01);
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    ol_session_info s{};
    s.difficulty = OL_DIFFICULTY_NIGHTMARE;
    svc.setSession(s);
    ol_area_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getAreaInfo(ol_plugin{1}, 10, &info) == OL_OK);
    CHECK(info.areaLevel == 15);
    CHECK((info.flags & OL_AREA_TOWN) != 0);
    CHECK(info.difficulty == OL_DIFFICULTY_NIGHTMARE);
    CHECK(info.waypointIndex == UINT32_MAX);
    CHECK(svc.getAreaInfo(ol_plugin{1}, 11, &info) == OL_ERR_NOT_FOUND);
}

void test_session() {
    using namespace openloader::units;
    UnitService svc;
    setCurrentUnitService(&svc);
    ol_world_api api{};
    svc.fillWorldApi(&api);
    ol_session_info s{};
    s.structSize = sizeof(s);
    CHECK(api.getSession(ol_plugin{1}, &s) == OL_OK);
    CHECK(s.mode == OL_SESSION_FRONTEND);
    CHECK(s.structSize == sizeof(ol_session_info));

    ol_session_info set{};
    set.mode = OL_SESSION_SINGLE_PLAYER;
    set.flags = OL_SESSION_HARDCORE;
    set.frame = 1234;
    set.areaId = 1;
    svc.setSession(set);
    s = ol_session_info{};
    s.structSize = sizeof(s);
    CHECK(api.getSession(ol_plugin{1}, &s) == OL_OK);
    CHECK(s.mode == OL_SESSION_SINGLE_PLAYER && s.frame == 1234);
    CHECK((s.flags & OL_SESSION_HARDCORE) != 0);

    ol_item_request_desc d{};
    ol_request r{};
    ol_item_actions_api ia{};
    svc.fillItemActionsApi(&ia);
    CHECK(ia.submit(ol_plugin{1}, &d, &r) == OL_ERR_BAD_STRUCT_SIZE);
    setCurrentUnitService(nullptr);
    CHECK(api.getSession(ol_plugin{1}, &s) == OL_ERR_UNAVAILABLE);
}

void test_backendReentrancy() {
    using namespace openloader::units;
    units_test::reset();
    units_test::addUnit(OL_UNIT_PLAYER, 1, 0, 1);
    units_test::addUnit(OL_UNIT_MONSTER, 2, 7, 1);
    UnitService svc;
    svc.bindBackends(units_test::unitsBackend(), nullptr, nullptr, nullptr);
    g_hookService = &svc;
    g_hookCalls = 0;
    units_test::setOnGetUnit(reenterHook);

    ol_plugin self = {1};
    ol_unit u{};
    CHECK(svc.resolveUnit(self, OL_UNIT_PLAYER, 1, &u) == OL_OK);
    ol_unit_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getUnitInfo(self, u, &info) == OL_OK);
    ol_unit out[4]{};
    uint32_t count = 0;
    CHECK(svc.enumUnits(self, OL_UNIT_MASK(OL_UNIT_PLAYER) | OL_UNIT_MASK(OL_UNIT_MONSTER),
                        out, 4, &count) == OL_OK);
    CHECK(count == 2);
    CHECK(g_hookCalls >= 4);
    units_test::setOnGetUnit(nullptr);
    g_hookService = nullptr;
}

void test_registerEntryPoints() {
    using namespace openloader::units;
    units_test::reset();
    const ol_world_api* api = register_unit_service(units_test::unitsBackend(), nullptr,
                                                    units_test::dataItemsBackend(), nullptr);
    CHECK(api != nullptr && api->structSize == OL_WORLD_API_V1_SIZE);
    CHECK(item_actions_api()->submit != nullptr);
    unit_service_instance().setLocalPlayer(OL_UNIT_PLAYER, 1);
    ol_unit p{};
    CHECK(api->getLocalPlayer(ol_plugin{1}, &p) == OL_OK);
    unregister_unit_service();
    CHECK(api->getLocalPlayer(ol_plugin{1}, &p) == OL_ERR_UNAVAILABLE);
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
    test_enumUnits_growth();
    test_enumUnits_mixedTypes();
    test_backendUnitInfo();
    test_structSize_world();
    test_statsAndStates();
    test_backendItemInfo();
    test_backendArea();
    test_session();
    test_backendReentrancy();
    test_registerEntryPoints();

    std::fprintf(stderr, "units contract: %d passed, %d failed\n",
                 g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
