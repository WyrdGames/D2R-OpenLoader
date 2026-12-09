/* SPDX-License-Identifier: MIT */
#include "test_backends.h"

#include <openloader/host/backend/data_items.h>
#include <openloader/host/backend/units.h>

#include <cstring>
#include <vector>

namespace units_test {
namespace {

struct Unit { uint32_t type, id, classId, areaId; };
struct Stat { uint32_t type, id, statId, layer; int32_t value; };
struct Area { uint32_t areaId, act, level, flags; };

std::vector<Unit> g_units;
std::vector<Stat> g_stats;
std::vector<Area> g_areas;
uint32_t g_spawnPerEnum = 0;
uint32_t g_enumCalls = 0;
uint32_t g_getStatCalls = 0;
uint32_t g_nextSpawnId = 10000;
void (*g_onGetUnit)() = nullptr;

int32_t OL_CALL getUnit(uint32_t type, uint32_t id, ol_unit_snapshot* out, void*) noexcept {
    if (g_onGetUnit != nullptr) g_onGetUnit();
    for (const auto& u : g_units) {
        if (u.type != type || u.id != id) continue;
        *out = ol_unit_snapshot{};
        out->structSize = OL_UNIT_SNAPSHOT_V1_SIZE;
        out->unitType = type;
        out->unitId = id;
        out->classId = u.classId;
        out->x = 10;
        out->y = 20;
        out->life = 256 * 50;
        out->lifeMax = 256 * 60;
        out->areaId = u.areaId;
        out->flags = 0x1;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL enumUnits(uint32_t typeMask, uint32_t* outIds, uint32_t capacity,
                          uint32_t* outCount, void*) noexcept {
    if (g_enumCalls++ > 0) {
        for (uint32_t i = 0; i < g_spawnPerEnum; ++i)
            g_units.push_back({1, g_nextSpawnId++, 5, 1});
    }
    uint32_t total = 0;
    for (const auto& u : g_units) {
        if (u.type >= 32 || (typeMask & (1u << u.type)) == 0) continue;
        if (outIds != nullptr && total < capacity) outIds[total] = u.id;
        total++;
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL getStat(uint32_t type, uint32_t id, uint32_t statId, uint32_t layer,
                        int32_t* outValue, void*) noexcept {
    g_getStatCalls++;
    for (const auto& s : g_stats) {
        if (s.type == type && s.id == id && s.statId == statId && s.layer == layer) {
            *outValue = s.value;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL getArea(uint32_t areaId, ol_units_area_info* out, void*) noexcept {
    for (const auto& a : g_areas) {
        if (a.areaId != areaId) continue;
        *out = ol_units_area_info{};
        out->structSize = OL_UNITS_AREA_INFO_V1_SIZE;
        out->areaId = a.areaId;
        out->act = a.act;
        out->level = a.level;
        out->flags = a.flags;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL resolveHandle(const char*, uint32_t*, uint32_t*, void*) noexcept {
    return OL_ERR_NOT_FOUND;
}

// Item 500: a full v1 host item record (17 u32). Item 501: a truncated one
// (only through `quality`).
int32_t OL_CALL readItem(uint32_t unitId, void* buffer, uint32_t capacity,
                         uint32_t* outSize, void*) noexcept {
    uint32_t rec[17] = {68, unitId, 33, 0x20327068, 4, 70, 0x41, 2, 0, 3, 1, 1, 2, 0, 5, 0, 1};
    uint32_t size = sizeof(rec);
    if (unitId == 501) {
        rec[0] = 20;
        size = 20;
    } else if (unitId != 500) {
        return OL_ERR_NOT_FOUND;
    }
    *outSize = size;
    if (capacity < size) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, rec, size);
    return OL_OK;
}

const ol_units_backend g_unitsBackend = {
    OL_UNITS_BACKEND_V1_SIZE, 0, getUnit, enumUnits, getStat, getArea, resolveHandle,
};

const ol_data_items_backend g_dataItemsBackend = {
    OL_DATA_ITEMS_BACKEND_V1_SIZE, 0, nullptr, nullptr, nullptr, readItem, nullptr,
};

} // namespace

const ol_units_backend* unitsBackend() noexcept { return &g_unitsBackend; }
const ol_data_items_backend* dataItemsBackend() noexcept { return &g_dataItemsBackend; }

void reset() noexcept {
    g_units.clear();
    g_stats.clear();
    g_areas.clear();
    g_spawnPerEnum = 0;
    g_enumCalls = 0;
    g_getStatCalls = 0;
    g_onGetUnit = nullptr;
}
void addUnit(uint32_t type, uint32_t id, uint32_t classId, uint32_t areaId) noexcept {
    g_units.push_back({type, id, classId, areaId});
}
void addStat(uint32_t type, uint32_t id, uint32_t statId, uint32_t layer, int32_t value) noexcept {
    g_stats.push_back({type, id, statId, layer, value});
}
void addArea(uint32_t areaId, uint32_t act, uint32_t level, uint32_t flags) noexcept {
    g_areas.push_back({areaId, act, level, flags});
}
void setSpawnPerEnum(uint32_t count) noexcept { g_spawnPerEnum = count; }
void setOnGetUnit(void (*hook)()) noexcept { g_onGetUnit = hook; }
uint32_t enumCalls() noexcept { return g_enumCalls; }
uint32_t getStatCalls() noexcept { return g_getStatCalls; }

} // namespace units_test
