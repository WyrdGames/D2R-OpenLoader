/* SPDX-License-Identifier: MIT
 * Controllable host backends for the units contract test. Built in their own
 * TU (test_backends.cpp): host/backend/units.h and client_world.h both define
 * ol_area_info, so the test itself only sees forward declarations.
 */
#pragma once

#include <cstdint>

struct ol_units_backend;
struct ol_data_items_backend;

namespace units_test {

const ol_units_backend* unitsBackend() noexcept;
const ol_data_items_backend* dataItemsBackend() noexcept;

// Units the backend knows: (type, id) pairs. Reset clears all knobs.
void reset() noexcept;
void addUnit(uint32_t type, uint32_t id, uint32_t classId, uint32_t areaId) noexcept;
void addStat(uint32_t type, uint32_t id, uint32_t statId, uint32_t layer, int32_t value) noexcept;
void addArea(uint32_t areaId, uint32_t act, uint32_t level, uint32_t flags) noexcept;
// Units spawned by every enumUnits call after the first (simulates units
// entering view between the service's size query and its fill).
void setSpawnPerEnum(uint32_t count) noexcept;
// Called from inside every backend getUnit (re-entrancy probe).
void setOnGetUnit(void (*hook)()) noexcept;
uint32_t enumCalls() noexcept;
uint32_t getStatCalls() noexcept;

} // namespace units_test
