/* SPDX-License-Identifier: MIT
 * Fakegame units backend site.
 *
 * Provides a minimal ol_units_backend with test units (one player, two
 * monsters, one item) and two areas for the fakegame end-to-end test.
 */
#include <openloader/host/backend/units.h>

#include <cstdint>
#include <cstring>

namespace {

struct TestUnit {
    uint32_t type;
    uint32_t id;
    uint32_t classId;
    int32_t  x, y;
    int32_t  life, lifeMax;
    int32_t  mana, manaMax;
    int32_t  stamina, staminaMax;
    uint32_t areaId;
    uint32_t flags;
};

static TestUnit g_units[] = {
    {0, 1, 3, 100, 200, 128000, 128000, 25600, 51200, 12800, 25600, 10, 0x05},
    {1, 2, 7, 150, 250, 76800, 76800, 0, 0, 0, 0, 10, 0x11},
    {1, 3, 8, 160, 260, 51200, 51200, 0, 0, 0, 0, 10, 0x21},
    {4, 4, 20, 110, 210, 0, 0, 0, 0, 0, 0, 10, 0},
};

struct TestArea {
    uint32_t areaId;
    uint32_t act;
    uint32_t level;
    uint32_t flags;
};

static TestArea g_areas[] = {
    {10, 0, 15, 0x01},
    {11, 0, 20, 0x00},
};

struct TestStat {
    uint32_t unitType, unitId, statId, layer;
    int32_t  value;
};

static TestStat g_stats[] = {
    {0, 1, 0, 0, 25},
    {0, 1, 1, 0, 20},
    {0, 1, 2, 0, 30},
    {0, 1, 3, 0, 15},
};

int32_t OL_CALL getUnit(uint32_t unitType, uint32_t unitId,
                        ol_unit_snapshot* out, void* /*userData*/) {
    for (const auto& u : g_units) {
        if (u.type == unitType && u.id == unitId) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = OL_UNIT_SNAPSHOT_V1_SIZE;
            out->unitType = u.type;
            out->unitId = u.id;
            out->classId = u.classId;
            out->x = u.x; out->y = u.y;
            out->life = u.life; out->lifeMax = u.lifeMax;
            out->mana = u.mana; out->manaMax = u.manaMax;
            out->stamina = u.stamina; out->staminaMax = u.staminaMax;
            out->areaId = u.areaId;
            out->flags = u.flags;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL enumUnits(uint32_t typeMask, uint32_t* outIds,
                          uint32_t capacity, uint32_t* outCount,
                          void* /*userData*/) {
    uint32_t total = 0;
    for (const auto& u : g_units) {
        if ((typeMask & (1u << u.type)) != 0) {
            if (total < capacity && outIds) outIds[total] = u.id;
            total++;
        }
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL getStat(uint32_t unitType, uint32_t unitId,
                        uint32_t statId, uint32_t layer,
                        int32_t* outValue, void* /*userData*/) {
    for (const auto& s : g_stats) {
        if (s.unitType == unitType && s.unitId == unitId &&
            s.statId == statId && s.layer == layer) {
            *outValue = s.value;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL getArea(uint32_t areaId, ol_area_info_t* out,
                        void* /*userData*/) {
    for (const auto& a : g_areas) {
        if (a.areaId == areaId) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = OL_AREA_INFO_V1_SIZE;
            out->areaId = a.areaId;
            out->act = a.act;
            out->level = a.level;
            out->flags = a.flags;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL resolveHandle(const char* name, uint32_t* outType,
                              uint32_t* outId, void* /*userData*/) {
    if (std::strcmp(name, "player") == 0) {
        *outType = 0; *outId = 1; return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

} // namespace

extern "C" {
ol_units_backend ol_fakegame_units_backend = {
    OL_UNITS_BACKEND_V1_SIZE,
    0,
    getUnit,
    enumUnits,
    getStat,
    getArea,
    resolveHandle,
};
}
