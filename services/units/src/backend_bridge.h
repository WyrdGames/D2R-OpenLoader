/* SPDX-License-Identifier: MIT */
#pragma once

// Bridge between the host backend types and the unit service.
// Avoids including both client_world.h and host/backend/units.h in one TU
// (they both define ol_area_info with different layouts).

#include <cstdint>

namespace openloader::units::bridge {

struct UnitSnap {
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

struct AreaSnap {
    uint32_t areaId;
    uint32_t act;
    uint32_t level;
    uint32_t flags;
};

bool getUnit(const void* backend, void* userData, uint32_t type, uint32_t id,
             UnitSnap& out) noexcept;
bool enumUnits(const void* backend, void* userData, uint32_t typeMask,
               uint32_t* outIds, uint32_t capacity,
               uint32_t* outCount) noexcept;
bool getStat(const void* backend, void* userData, uint32_t type, uint32_t id,
             uint32_t statId, uint32_t layer, int32_t* outValue) noexcept;
bool getArea(const void* backend, void* userData, uint32_t areaId,
             AreaSnap& out) noexcept;
bool readItem(const void* backend, void* userData, uint32_t unitId,
              void* buffer, uint32_t capacity, uint32_t* outSize) noexcept;

} // namespace openloader::units::bridge
