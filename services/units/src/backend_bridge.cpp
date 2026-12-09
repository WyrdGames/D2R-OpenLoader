/* SPDX-License-Identifier: MIT */
// This TU includes ONLY the backend headers (not client_world.h) to avoid
// the ol_area_info name collision.
#include "backend_bridge.h"

#include <openloader/host/backend/units.h>
#include <openloader/host/backend/data_items.h>

#include <cstring>

namespace openloader::units::bridge {

bool getUnit(const void* backend, void* userData, uint32_t type, uint32_t id,
             UnitSnap& out) noexcept {
    auto* b = static_cast<const ol_units_backend*>(backend);
    if (b == nullptr || b->getUnit == nullptr) return false;
    ol_unit_snapshot snap{};
    snap.structSize = OL_UNIT_SNAPSHOT_V1_SIZE;
    int32_t rc = b->getUnit(type, id, &snap, userData);
    if (rc != OL_OK) return false;
    out.type = snap.unitType;
    out.id = snap.unitId;
    out.classId = snap.classId;
    out.x = snap.x; out.y = snap.y;
    out.life = snap.life; out.lifeMax = snap.lifeMax;
    out.mana = snap.mana; out.manaMax = snap.manaMax;
    out.stamina = snap.stamina; out.staminaMax = snap.staminaMax;
    out.areaId = snap.areaId;
    out.flags = snap.flags;
    return true;
}

bool enumUnits(const void* backend, void* userData, uint32_t typeMask,
               uint32_t* outIds, uint32_t capacity,
               uint32_t* outCount) noexcept {
    auto* b = static_cast<const ol_units_backend*>(backend);
    if (b == nullptr || b->enumUnits == nullptr) return false;
    int32_t rc = b->enumUnits(typeMask, outIds, capacity, outCount, userData);
    return rc == OL_OK || rc == OL_ERR_BUFFER_TOO_SMALL;
}

bool getStat(const void* backend, void* userData, uint32_t type, uint32_t id,
             uint32_t statId, uint32_t layer, int32_t* outValue) noexcept {
    auto* b = static_cast<const ol_units_backend*>(backend);
    if (b == nullptr || b->getStat == nullptr) return false;
    return b->getStat(type, id, statId, layer, outValue, userData) == OL_OK;
}

bool getArea(const void* backend, void* userData, uint32_t areaId,
             AreaSnap& out) noexcept {
    auto* b = static_cast<const ol_units_backend*>(backend);
    if (b == nullptr || b->getArea == nullptr) return false;
    ol_area_info info{};
    info.structSize = OL_AREA_INFO_V1_SIZE;
    int32_t rc = b->getArea(areaId, &info, userData);
    if (rc != OL_OK) return false;
    out.areaId = info.areaId;
    out.act = info.act;
    out.level = info.level;
    out.flags = info.flags;
    return true;
}

bool readItem(const void* backend, void* userData, uint32_t unitId,
              void* buffer, uint32_t capacity, uint32_t* outSize) noexcept {
    auto* b = static_cast<const ol_data_items_backend*>(backend);
    if (b == nullptr || b->readItem == nullptr) return false;
    return b->readItem(unitId, buffer, capacity, outSize, userData) == OL_OK;
}

} // namespace openloader::units::bridge
