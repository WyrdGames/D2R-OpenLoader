/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Resolvers over the Wave 1 services: ol_unit handles come from the units
// service's handle registry, ol_table names from the Open API v1 data
// service. Either service may be absent; its handles then read as stale.
#include <openloader/strings_ui/register.h>

#include <openloader/gamedata/v1/data_service.h>
#include <openloader/units/unit_service.h>

#include <cstring>

namespace openloader::strings_ui {

namespace {

bool UnitToRef(void*, ol_unit unit, ol_unit_ref* out) noexcept {
    units::UnitService* svc = units::currentUnitService();
    if (svc == nullptr || out == nullptr) return false;
    uint32_t type = 0;
    uint32_t id = 0;
    try {
        if (!svc->handles().resolve(unit.value, type, id)) return false;
    } catch (...) {
        return false;
    }
    *out = ol_unit_ref{type, id};
    return true;
}

ol_unit RefToUnit(void*, ol_unit_ref ref) noexcept {
    units::UnitService* svc = units::currentUnitService();
    if (svc == nullptr) return ol_unit{0};
    try {
        return ol_unit{svc->handles().acquire(ref.type, ref.id)};
    } catch (...) {
        return ol_unit{0};
    }
}

bool TableName(void*, ol_table table, char* buffer, size_t capacity) noexcept {
    gamedata::v1::DataService* svc = gamedata::v1::currentDataService();
    if (svc == nullptr || buffer == nullptr || capacity == 0) return false;
    ol_table_info info{};
    info.structSize = static_cast<uint32_t>(sizeof(info));
    try {
        if (svc->getTableInfo(ol_plugin{0}, table, &info) != OL_OK) return false;
    } catch (...) {
        return false;
    }
    info.name[sizeof(info.name) - 1] = '\0';
    const size_t n = std::strlen(info.name);
    if (n == 0 || n >= capacity) return false;
    std::memcpy(buffer, info.name, n + 1);
    return true;
}

} // namespace

Resolvers wave1_resolvers() noexcept {
    Resolvers r;
    r.unitToRef = UnitToRef;
    r.refToUnit = RefToUnit;
    r.tableName = TableName;
    return r;
}

} // namespace openloader::strings_ui
