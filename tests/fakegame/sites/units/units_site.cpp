/* SPDX-License-Identifier: MIT
 * Fakegame units sites.
 *
 * The "game" half: exported, non-inlined unit routines (one player, two
 * monsters, one item, two areas, a few player stats) that
 * sites/units/sites.list names for the units manifest section. The data is
 * in-memory and deterministic.
 *
 * The "host" half: when the SDK headers are on the include path (the
 * fakegame target itself does not add them), an ol_units_backend wired to
 * those routines, ol_fakegame_units_backend.
 */
#include <stdint.h>

#if defined(_WIN32)
#define FG_UNITS_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_UNITS_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own unit and area records (not SDK types).
struct FgUnit {
    uint32_t type;
    uint32_t id;
    uint32_t classId;
    int32_t x, y;
    int32_t life, lifeMax;
    int32_t mana, manaMax;
    int32_t stamina, staminaMax;
    uint32_t areaId;
    uint32_t flags;
};

struct FgArea {
    uint32_t areaId;
    uint32_t act;
    uint32_t level;
    uint32_t flags;
};

namespace {

// Same values as OL_OK / OL_ERR_NOT_FOUND / OL_ERR_BUFFER_TOO_SMALL.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;

const FgUnit g_units[] = {
    {0, 1, 3, 100, 200, 128000, 128000, 25600, 51200, 12800, 25600, 10, 0x05},
    {1, 2, 7, 150, 250, 76800, 76800, 0, 0, 0, 0, 10, 0x11},
    {1, 3, 8, 160, 260, 51200, 51200, 0, 0, 0, 0, 10, 0x21},
    {4, 4, 20, 110, 210, 0, 0, 0, 0, 0, 0, 10, 0},
};

const FgArea g_areas[] = {
    {10, 0, 15, 0x01},
    {11, 0, 20, 0x00},
};

struct FgStat {
    uint32_t unitType, unitId, statId, layer;
    int32_t value;
};

const FgStat g_stats[] = {
    {0, 1, 0, 0, 25},
    {0, 1, 1, 0, 20},
    {0, 1, 2, 0, 30},
    {0, 1, 3, 0, 15},
};

bool namesEqual(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    return *a == *b;
}

} // namespace

FG_UNITS_SITE int32_t units_get_unit(uint32_t unitType, uint32_t unitId, FgUnit* out) {
    for (const auto& u : g_units) {
        if (u.type == unitType && u.id == unitId) {
            *out = u;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_UNITS_SITE int32_t units_enum(uint32_t typeMask, uint32_t* outIds,
                                 uint32_t capacity, uint32_t* outCount) {
    uint32_t total = 0;
    for (const auto& u : g_units) {
        if (u.type < 32 && (typeMask & (1u << u.type)) != 0) {
            if (outIds != nullptr && total < capacity) outIds[total] = u.id;
            total++;
        }
    }
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_UNITS_SITE int32_t units_get_stat(uint32_t unitType, uint32_t unitId,
                                     uint32_t statId, uint32_t layer,
                                     int32_t* outValue) {
    for (const auto& s : g_stats) {
        if (s.unitType == unitType && s.unitId == unitId &&
            s.statId == statId && s.layer == layer) {
            *outValue = s.value;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_UNITS_SITE int32_t units_get_area(uint32_t areaId, FgArea* out) {
    for (const auto& a : g_areas) {
        if (a.areaId == areaId) {
            *out = a;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_UNITS_SITE int32_t units_resolve_handle(const char* name, uint32_t* outType,
                                           uint32_t* outId) {
    if (namesEqual(name, "player")) {
        *outType = 0;
        *outId = 1;
        return kSiteOk;
    }
    return kSiteNotFound;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/units.h>)
#include <openloader/host/backend/units.h>

static_assert(kSiteOk == OL_OK && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL,
              "fakegame site codes follow the host-attach codes");

namespace {

int32_t OL_CALL backendGetUnit(uint32_t unitType, uint32_t unitId,
                               ol_unit_snapshot* out, void* /*userData*/) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    FgUnit u{};
    const int32_t rc = units_get_unit(unitType, unitId, &u);
    if (rc != OL_OK) return rc;
    *out = ol_unit_snapshot{};
    out->structSize = OL_UNIT_SNAPSHOT_V1_SIZE;
    out->unitType = u.type;
    out->unitId = u.id;
    out->classId = u.classId;
    out->x = u.x;
    out->y = u.y;
    out->life = u.life;
    out->lifeMax = u.lifeMax;
    out->mana = u.mana;
    out->manaMax = u.manaMax;
    out->stamina = u.stamina;
    out->staminaMax = u.staminaMax;
    out->areaId = u.areaId;
    out->flags = u.flags;
    return OL_OK;
}

int32_t OL_CALL backendEnumUnits(uint32_t typeMask, uint32_t* outIds,
                                 uint32_t capacity, uint32_t* outCount,
                                 void* /*userData*/) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    return units_enum(typeMask, outIds, capacity, outCount);
}

int32_t OL_CALL backendGetStat(uint32_t unitType, uint32_t unitId,
                               uint32_t statId, uint32_t layer,
                               int32_t* outValue, void* /*userData*/) noexcept {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    return units_get_stat(unitType, unitId, statId, layer, outValue);
}

int32_t OL_CALL backendGetArea(uint32_t areaId, ol_units_area_info* out,
                               void* /*userData*/) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    FgArea a{};
    const int32_t rc = units_get_area(areaId, &a);
    if (rc != OL_OK) return rc;
    *out = ol_units_area_info{};
    out->structSize = OL_UNITS_AREA_INFO_V1_SIZE;
    out->areaId = a.areaId;
    out->act = a.act;
    out->level = a.level;
    out->flags = a.flags;
    return OL_OK;
}

int32_t OL_CALL backendResolveHandle(const char* name, uint32_t* outType,
                                     uint32_t* outId, void* /*userData*/) noexcept {
    if (name == nullptr || outType == nullptr || outId == nullptr)
        return OL_ERR_INVALID_ARG;
    return units_resolve_handle(name, outType, outId);
}

} // namespace

extern "C" const ol_units_backend ol_fakegame_units_backend = {
    OL_UNITS_BACKEND_V1_SIZE,
    0,
    backendGetUnit,
    backendEnumUnits,
    backendGetStat,
    backendGetArea,
    backendResolveHandle,
};

#endif
#endif
