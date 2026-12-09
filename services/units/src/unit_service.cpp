/* SPDX-License-Identifier: MIT */
#include <openloader/units/unit_service.h>
#include "backend_bridge.h"

#include <algorithm>
#include <cstring>

namespace openloader::units {
namespace {

UnitService* g_currentUnitService = nullptr;

} // namespace

UnitService* currentUnitService() noexcept { return g_currentUnitService; }
void setCurrentUnitService(UnitService* service) noexcept { g_currentUnitService = service; }

// --- HandleRegistry ---

uint64_t HandleRegistry::acquire(uint32_t type, uint32_t id) {
    std::lock_guard lock(mutex_);
    for (const auto& e : entries_) {
        if (e.type == type && e.id == id && e.epoch == epoch_)
            return e.handle;
    }
    if (entries_.size() >= kCapacity) return 0;
    UnitHandle h;
    h.handle = nextHandle_++;
    h.type = type;
    h.id = id;
    h.epoch = epoch_;
    entries_.push_back(h);
    return h.handle;
}

bool HandleRegistry::resolve(uint64_t handle, uint32_t& outType,
                             uint32_t& outId) const {
    std::lock_guard lock(mutex_);
    for (const auto& e : entries_) {
        if (e.handle == handle && e.epoch == epoch_) {
            outType = e.type;
            outId = e.id;
            return true;
        }
    }
    return false;
}

void HandleRegistry::newEpoch() {
    std::lock_guard lock(mutex_);
    epoch_++;
    entries_.clear();
}

void HandleRegistry::clear() {
    std::lock_guard lock(mutex_);
    entries_.clear();
    nextHandle_ = 1;
    epoch_ = 1;
}

// --- UnitService ---

void UnitService::bindBackends(const ol_units_backend* units,
                               void* unitsUserData,
                               const ol_data_items_backend* dataItems,
                               void* dataItemsUserData) noexcept {
    std::lock_guard lock(mutex_);
    unitsBackend_ = units;
    unitsUserData_ = unitsUserData;
    dataItemsBackend_ = dataItems;
    dataItemsUserData_ = dataItemsUserData;
}

void UnitService::unbindBackends() noexcept {
    std::lock_guard lock(mutex_);
    unitsBackend_ = nullptr;
    unitsUserData_ = nullptr;
    dataItemsBackend_ = nullptr;
    dataItemsUserData_ = nullptr;
}

void UnitService::setLocalPlayer(uint32_t type, uint32_t id) {
    std::lock_guard lock(mutex_);
    hasLocalPlayer_ = true;
    localPlayerType_ = type;
    localPlayerId_ = id;
}

void UnitService::clearLocalPlayer() {
    std::lock_guard lock(mutex_);
    hasLocalPlayer_ = false;
}

void UnitService::setHoveredUnit(uint32_t type, uint32_t id) {
    std::lock_guard lock(mutex_);
    hasHoveredUnit_ = true;
    hoveredType_ = type;
    hoveredId_ = id;
}

void UnitService::clearHoveredUnit() {
    std::lock_guard lock(mutex_);
    hasHoveredUnit_ = false;
}

void UnitService::addItem(const ItemData& item) {
    std::lock_guard lock(mutex_);
    items_.push_back(item);
}

void UnitService::addArea(const AreaData& area) {
    std::lock_guard lock(mutex_);
    areas_.push_back(area);
}

ol_result UnitService::getLocalPlayer(ol_plugin /*self*/, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (!hasLocalPlayer_) return OL_ERR_UNAVAILABLE;
    uint64_t h = handles_.acquire(localPlayerType_, localPlayerId_);
    if (h == 0) return OL_ERR_INTERNAL;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::resolveUnit(ol_plugin /*self*/, uint32_t type,
                                   uint32_t id, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (unitsBackend_ != nullptr) {
        bridge::UnitSnap snap{};
        if (!bridge::getUnit(unitsBackend_, unitsUserData_, type, id, snap))
            return OL_ERR_NOT_FOUND;
    }
    uint64_t h = handles_.acquire(type, id);
    if (h == 0) return OL_ERR_LIMIT;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::getHoveredUnit(ol_plugin /*self*/, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (!hasHoveredUnit_) return OL_ERR_NOT_FOUND;
    uint64_t h = handles_.acquire(hoveredType_, hoveredId_);
    if (h == 0) return OL_ERR_INTERNAL;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::enumUnits(ol_plugin /*self*/, uint32_t typeMask,
                                 ol_unit* out, uint32_t capacity,
                                 uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (unitsBackend_ == nullptr) {
        *outCount = 0;
        return OL_OK;
    }

    std::vector<uint32_t> ids(256);
    uint32_t total = 0;
    bool ok = bridge::enumUnits(unitsBackend_, unitsUserData_, typeMask,
                                ids.data(),
                                static_cast<uint32_t>(ids.size()), &total);
    if (!ok) { *outCount = 0; return OL_OK; }

    if (total > ids.size()) {
        ids.resize(total);
        bridge::enumUnits(unitsBackend_, unitsUserData_, typeMask,
                          ids.data(), total, &total);
    }

    *outCount = total;
    uint32_t written = std::min(capacity, total);
    for (uint32_t i = 0; i < written; ++i) {
        uint32_t unitType = 0;
        bool found = false;
        for (uint32_t t = 0; t <= OL_UNIT_TILE && !found; ++t) {
            if ((typeMask & OL_UNIT_MASK(t)) == 0) continue;
            bridge::UnitSnap snap{};
            if (bridge::getUnit(unitsBackend_, unitsUserData_, t, ids[i],
                                snap)) {
                unitType = t;
                found = true;
            }
        }
        uint64_t h = handles_.acquire(unitType, ids[i]);
        if (out != nullptr && i < capacity) out[i].value = h;
    }

    if (total > capacity) return OL_ERR_BUFFER_TOO_SMALL;
    return OL_OK;
}

ol_result UnitService::getUnitInfo(ol_plugin /*self*/, ol_unit unit,
                                   ol_unit_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    std::lock_guard lock(mutex_);
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_unit_info);
    out->type = type;
    out->id = id;

    if (unitsBackend_ != nullptr) {
        bridge::UnitSnap snap{};
        if (!bridge::getUnit(unitsBackend_, unitsUserData_, type, id, snap))
            return OL_ERR_STALE_HANDLE;
        out->classId = snap.classId;
        out->x = snap.x;
        out->y = snap.y;
        out->flags = snap.flags;
        out->areaId = snap.areaId;
        out->life = snap.life;
        out->maxLife = snap.lifeMax;
    }

    return OL_OK;
}

ol_result UnitService::getUnitName(ol_plugin /*self*/, ol_unit unit,
                                   char* buffer, size_t capacity,
                                   size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    std::lock_guard lock(mutex_);

    if (type == OL_UNIT_ITEM) {
        for (const auto& item : items_) {
            if (item.id == id && !item.name.empty()) {
                *outLength = item.name.size();
                if (buffer == nullptr && capacity == 0) return OL_OK;
                if (capacity <= item.name.size())
                    return OL_ERR_BUFFER_TOO_SMALL;
                std::memcpy(buffer, item.name.c_str(),
                            item.name.size() + 1);
                return OL_OK;
            }
        }
    }

    char nameBuf[64];
    int len = std::snprintf(nameBuf, sizeof(nameBuf), "Unit(%u,%u)", type, id);
    if (len < 0) len = 0;
    *outLength = static_cast<size_t>(len);
    if (buffer == nullptr && capacity == 0) return OL_OK;
    if (capacity <= static_cast<size_t>(len))
        return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, nameBuf, static_cast<size_t>(len) + 1);
    return OL_OK;
}

ol_result UnitService::getStat(ol_plugin /*self*/, ol_unit unit,
                               uint32_t statId, uint32_t layer,
                               uint32_t /*which*/, int32_t* outValue) {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    std::lock_guard lock(mutex_);
    if (unitsBackend_ == nullptr)
        return OL_ERR_UNSUPPORTED;

    if (bridge::getStat(unitsBackend_, unitsUserData_, type, id, statId,
                        layer, outValue))
        return OL_OK;
    return OL_ERR_NOT_FOUND;
}

ol_result UnitService::enumStats(ol_plugin /*self*/, ol_unit unit,
                                 uint32_t /*which*/, ol_stat_entry* out,
                                 uint32_t capacity, uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;
    (void)out; (void)capacity;
    *outCount = 0;
    return OL_OK;
}

ol_result UnitService::hasState(ol_plugin /*self*/, ol_unit unit,
                                uint32_t /*stateId*/, int32_t* outHas) {
    if (outHas == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;
    *outHas = 0;
    return OL_OK;
}

ol_result UnitService::enumStates(ol_plugin /*self*/, ol_unit unit,
                                  uint32_t* /*out*/, uint32_t /*capacity*/,
                                  uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;
    *outCount = 0;
    return OL_OK;
}

ol_result UnitService::getAreaInfo(ol_plugin /*self*/, uint32_t areaId,
                                   ol_area_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);

    for (const auto& a : areas_) {
        if (a.areaId == areaId) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = sizeof(ol_area_info);
            out->areaId = a.areaId;
            out->act = a.act;
            out->difficulty = a.difficulty;
            out->areaLevel = a.areaLevel;
            out->flags = a.flags;
            out->nameId = a.nameId;
            out->waypointIndex = a.waypointIndex;
            return OL_OK;
        }
    }

    if (unitsBackend_ != nullptr) {
        bridge::AreaSnap snap{};
        if (bridge::getArea(unitsBackend_, unitsUserData_, areaId, snap)) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = sizeof(ol_area_info);
            out->areaId = snap.areaId;
            out->act = snap.act;
            out->areaLevel = snap.level;
            out->flags = snap.flags;
            return OL_OK;
        }
    }

    return OL_ERR_NOT_FOUND;
}

ol_result UnitService::getItemInfo(ol_plugin /*self*/, ol_unit item,
                                   ol_item_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    std::lock_guard lock(mutex_);
    for (const auto& it : items_) {
        if (it.id == id) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = sizeof(ol_item_info);
            out->id = it.id;
            out->classId = it.classId;
            out->code = it.code;
            out->quality = it.quality;
            out->itemLevel = it.itemLevel;
            out->flags = it.flags;
            out->location = it.location;
            out->page = it.page;
            out->gridX = it.gridX;
            out->gridY = it.gridY;
            out->width = it.width;
            out->height = it.height;
            out->sockets = it.sockets;
            out->quantity = it.quantity;
            if (it.ownerType != OL_UNIT_NONE) {
                out->owner.value = handles_.acquire(it.ownerType, it.ownerId);
            }
            return OL_OK;
        }
    }

    if (dataItemsBackend_ != nullptr) {
        uint8_t buf[256]{};
        uint32_t outSize = 0;
        if (bridge::readItem(dataItemsBackend_, dataItemsUserData_, id,
                             buf, sizeof(buf), &outSize)) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = sizeof(ol_item_info);
            out->id = id;
            return OL_OK;
        }
    }

    return OL_ERR_NOT_FOUND;
}

ol_result UnitService::getItemName(ol_plugin /*self*/, ol_unit item,
                                   int32_t /*plain*/, char* buffer,
                                   size_t capacity, size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    std::lock_guard lock(mutex_);
    for (const auto& it : items_) {
        if (it.id == id && !it.name.empty()) {
            *outLength = it.name.size();
            if (buffer == nullptr && capacity == 0) return OL_OK;
            if (capacity <= it.name.size()) return OL_ERR_BUFFER_TOO_SMALL;
            std::memcpy(buffer, it.name.c_str(), it.name.size() + 1);
            return OL_OK;
        }
    }

    char nameBuf[64];
    int len = std::snprintf(nameBuf, sizeof(nameBuf), "Item(%u)", id);
    if (len < 0) len = 0;
    *outLength = static_cast<size_t>(len);
    if (buffer == nullptr && capacity == 0) return OL_OK;
    if (capacity <= static_cast<size_t>(len))
        return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, nameBuf, static_cast<size_t>(len) + 1);
    return OL_OK;
}

ol_result UnitService::enumSocketed(ol_plugin /*self*/, ol_unit item,
                                    ol_unit* out, uint32_t capacity,
                                    uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    std::lock_guard lock(mutex_);
    for (const auto& it : items_) {
        if (it.id == id) {
            uint32_t total = static_cast<uint32_t>(it.socketedItemIds.size());
            *outCount = total;
            uint32_t written = std::min(capacity, total);
            for (uint32_t i = 0; i < written; ++i) {
                if (out != nullptr) {
                    out[i].value = handles_.acquire(OL_UNIT_ITEM,
                                                    it.socketedItemIds[i]);
                }
            }
            if (total > capacity) return OL_ERR_BUFFER_TOO_SMALL;
            return OL_OK;
        }
    }

    *outCount = 0;
    return OL_OK;
}

ol_result UnitService::enumItems(ol_plugin /*self*/, ol_unit owner,
                                 uint32_t location, uint32_t page,
                                 ol_unit* out, uint32_t capacity,
                                 uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t ownerType = 0, ownerId = 0;
    if (!handles_.resolve(owner.value, ownerType, ownerId))
        return OL_ERR_STALE_HANDLE;

    std::lock_guard lock(mutex_);
    std::vector<uint32_t> matched;
    for (const auto& it : items_) {
        if (it.ownerType != ownerType || it.ownerId != ownerId)
            continue;
        if (location != OL_ITEM_LOC_NONE && it.location != location)
            continue;
        if (location != OL_ITEM_LOC_NONE && it.page != page)
            continue;
        matched.push_back(it.id);
    }

    uint32_t total = static_cast<uint32_t>(matched.size());
    *outCount = total;
    uint32_t written = std::min(capacity, total);
    for (uint32_t i = 0; i < written; ++i) {
        if (out != nullptr) {
            out[i].value = handles_.acquire(OL_UNIT_ITEM, matched[i]);
        }
    }
    if (total > capacity) return OL_ERR_BUFFER_TOO_SMALL;
    return OL_OK;
}

ol_result UnitService::getGrid(ol_plugin /*self*/, ol_unit owner,
                               uint32_t location, uint32_t page,
                               ol_grid_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t ownerType = 0, ownerId = 0;
    if (!handles_.resolve(owner.value, ownerType, ownerId))
        return OL_ERR_STALE_HANDLE;

    std::lock_guard lock(mutex_);
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_grid_info);

    uint32_t w = 10, h = 4;
    if (location == OL_ITEM_LOC_INVENTORY) { w = 10; h = 4; }
    else if (location == OL_ITEM_LOC_STASH) { w = 10; h = 10; }
    else if (location == OL_ITEM_LOC_CUBE) { w = 3; h = 4; }
    out->width = w;
    out->height = h;

    for (const auto& it : items_) {
        if (it.ownerType != ownerType || it.ownerId != ownerId) continue;
        if (it.location != location || it.page != page) continue;
        for (uint32_t dy = 0; dy < it.height; ++dy) {
            uint32_t row = static_cast<uint32_t>(it.gridY) + dy;
            if (row >= out->height || row >= OL_GRID_MAX_ROWS) continue;
            for (uint32_t dx = 0; dx < it.width; ++dx) {
                uint32_t col = static_cast<uint32_t>(it.gridX) + dx;
                if (col >= out->width || col >= 64) continue;
                out->rows[row] |= UINT64_C(1) << col;
            }
        }
    }
    return OL_OK;
}

ol_result UnitService::findFreeCell(ol_plugin self, ol_unit owner,
                                    uint32_t location, uint32_t page,
                                    uint32_t width, uint32_t height,
                                    int32_t* outX, int32_t* outY) {
    if (outX == nullptr || outY == nullptr) return OL_ERR_INVALID_ARG;
    if (width == 0 || height == 0) return OL_ERR_INVALID_ARG;

    ol_grid_info grid{};
    ol_result rc = getGrid(self, owner, location, page, &grid);
    if (OL_FAILED(rc)) return rc;

    for (uint32_t y = 0; y + height <= grid.height; ++y) {
        for (uint32_t x = 0; x + width <= grid.width; ++x) {
            bool fits = true;
            for (uint32_t dy = 0; dy < height && fits; ++dy) {
                for (uint32_t dx = 0; dx < width && fits; ++dx) {
                    if (grid.rows[y + dy] & (UINT64_C(1) << (x + dx)))
                        fits = false;
                }
            }
            if (fits) {
                *outX = static_cast<int32_t>(x);
                *outY = static_cast<int32_t>(y);
                return OL_OK;
            }
        }
    }
    return OL_ERR_NOT_FOUND;
}

// C API thunks
namespace {

ol_result OL_CALL w_getLocalPlayer(ol_plugin self, ol_unit* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getLocalPlayer(self, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_resolveUnit(ol_plugin self, uint32_t type, uint32_t id, ol_unit* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->resolveUnit(self, type, id, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getHoveredUnit(ol_plugin self, ol_unit* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getHoveredUnit(self, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_enumUnits(ol_plugin self, uint32_t typeMask, ol_unit* out,
                              uint32_t capacity, uint32_t* outCount) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->enumUnits(self, typeMask, out, capacity, outCount) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getUnitInfo(ol_plugin self, ol_unit unit, ol_unit_info* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getUnitInfo(self, unit, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getUnitName(ol_plugin self, ol_unit unit, char* buffer, size_t capacity,
                                size_t* outLength) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getUnitName(self, unit, buffer, capacity, outLength) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getStat(ol_plugin self, ol_unit unit, uint32_t statId, uint32_t layer,
                            uint32_t which, int32_t* outValue) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getStat(self, unit, statId, layer, which, outValue) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_enumStats(ol_plugin self, ol_unit unit, uint32_t which, ol_stat_entry* out,
                              uint32_t capacity, uint32_t* outCount) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->enumStats(self, unit, which, out, capacity, outCount) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_hasState(ol_plugin self, ol_unit unit, uint32_t stateId, int32_t* outHas) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->hasState(self, unit, stateId, outHas) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_enumStates(ol_plugin self, ol_unit unit, uint32_t* out,
                               uint32_t capacity, uint32_t* outCount) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->enumStates(self, unit, out, capacity, outCount) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getAreaInfo(ol_plugin self, uint32_t areaId, ol_area_info* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getAreaInfo(self, areaId, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getItemInfo(ol_plugin self, ol_unit item, ol_item_info* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getItemInfo(self, item, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getItemName(ol_plugin self, ol_unit item, int32_t plain, char* buffer,
                                size_t capacity, size_t* outLength) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getItemName(self, item, plain, buffer, capacity, outLength) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_enumSocketed(ol_plugin self, ol_unit item, ol_unit* out,
                                 uint32_t capacity, uint32_t* outCount) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->enumSocketed(self, item, out, capacity, outCount) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_enumItems(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                              ol_unit* out, uint32_t capacity, uint32_t* outCount) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->enumItems(self, owner, location, page, out, capacity, outCount) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_getGrid(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                            ol_grid_info* out) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->getGrid(self, owner, location, page, out) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL w_findFreeCell(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                                 uint32_t width, uint32_t height,
                                 int32_t* outX, int32_t* outY) noexcept {
    auto* svc = currentUnitService();
    return svc ? svc->findFreeCell(self, owner, location, page, width, height, outX, outY) : OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL w_getSession(ol_plugin /*self*/, ol_session_info* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_session_info);
    return OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL w_getStateTimer(ol_plugin, ol_unit, uint32_t, ol_timer_info*) noexcept {
    return OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL w_getCooldown(ol_plugin, ol_unit, uint32_t, ol_timer_info*) noexcept {
    return OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL w_setCostPrediction(ol_plugin, uint32_t, int32_t) noexcept {
    return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL ia_submit(ol_plugin, const ol_item_request_desc* desc, ol_request*) noexcept {
    if (desc == nullptr) return OL_ERR_INVALID_ARG;
    return OL_ERR_UNSUPPORTED;
}

} // namespace

void UnitService::fillWorldApi(ol_world_api* api) noexcept {
    if (api == nullptr) return;
    std::memset(api, 0, sizeof(*api));
    api->structSize = OL_WORLD_API_V1_SIZE;
    api->version = OL_WORLD_VERSION;
    api->getLocalPlayer = w_getLocalPlayer;
    api->resolveUnit = w_resolveUnit;
    api->getHoveredUnit = w_getHoveredUnit;
    api->enumUnits = w_enumUnits;
    api->getUnitInfo = w_getUnitInfo;
    api->getUnitName = w_getUnitName;
    api->getStat = w_getStat;
    api->enumStats = w_enumStats;
    api->hasState = w_hasState;
    api->enumStates = w_enumStates;
    api->getAreaInfo = w_getAreaInfo;
    api->getItemInfo = w_getItemInfo;
    api->getItemName = w_getItemName;
    api->enumSocketed = w_enumSocketed;
    api->enumItems = w_enumItems;
    api->getGrid = w_getGrid;
    api->findFreeCell = w_findFreeCell;
    api->getSession = w_getSession;
    api->getStateTimer = w_getStateTimer;
    api->getCooldown = w_getCooldown;
    api->setCostPrediction = w_setCostPrediction;
}

void UnitService::fillItemActionsApi(ol_item_actions_api* api) noexcept {
    if (api == nullptr) return;
    std::memset(api, 0, sizeof(*api));
    api->structSize = OL_ITEM_ACTIONS_API_V1_SIZE;
    api->version = OL_ITEM_ACTIONS_VERSION;
    api->submit = ia_submit;
}

} // namespace openloader::units
