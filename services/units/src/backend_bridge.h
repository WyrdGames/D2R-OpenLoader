/* SPDX-License-Identifier: LGPL-3.0-or-later */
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
// The item record a data-items backend copies out from readItem (v1): 17
// little-endian 32-bit fields, structSize first. Fields past the record's
// structSize (or the bytes the backend reported) keep their defaults.
struct HostItemRecordV1 {
    uint32_t structSize;
    uint32_t id;
    uint32_t classId;
    uint32_t code;
    uint32_t quality;
    uint32_t itemLevel;
    uint32_t flags;
    uint32_t location;
    uint32_t page;
    int32_t gridX;
    int32_t gridY;
    uint32_t width;
    uint32_t height;
    uint32_t sockets;
    uint32_t quantity;
    uint32_t ownerType; // OL_UNIT_*; meaningful when ownerId != 0
    uint32_t ownerId;   // 0 = no owner (on the ground)
};
static_assert(sizeof(HostItemRecordV1) == 68, "HostItemRecordV1 layout");

struct ItemSnap {
    HostItemRecordV1 record;
    bool hasOwner;
};

// Read and decode one item record; false when the backend has no such item.
bool readItem(const void* backend, void* userData, uint32_t unitId,
              ItemSnap& out) noexcept;

} // namespace openloader::units::bridge
