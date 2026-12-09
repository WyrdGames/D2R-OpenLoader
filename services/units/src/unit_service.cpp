/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/units/unit_service.h>
#include "backend_bridge.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace openloader::units {
namespace {

UnitService* g_currentUnitService = nullptr;

// Output-struct convention (api.h, rule 1): the caller's structSize is the
// size of its buffer; it must at least hold structSize itself.
bool outSizeOk(const void* out) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    return callerSize >= sizeof(uint32_t);
}

// Copy min(callerSize, sizeof(T)) bytes of `full` into `out` and store the
// number of bytes written back into out->structSize.
template <class T>
void copyOut(T* out, const T& full) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    const uint32_t n = std::min<uint32_t>(callerSize, static_cast<uint32_t>(sizeof(T)));
    std::memcpy(out, &full, n);
    std::memcpy(out, &n, sizeof(n));
}

// Text copy-out: *outLength = length without the terminator; a NULL buffer
// is a size query.
ol_result copyText(const std::string& text, char* buffer, size_t capacity,
                   size_t* outLength) noexcept {
    *outLength = text.size();
    if (buffer == nullptr) return OL_OK;
    if (capacity <= text.size()) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return OL_OK;
}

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

UnitService::Backends UnitService::backends() const {
    std::lock_guard lock(mutex_);
    Backends b;
    b.units = unitsBackend_;
    b.unitsUserData = unitsUserData_;
    b.dataItems = dataItemsBackend_;
    b.dataItemsUserData = dataItemsUserData_;
    return b;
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

void UnitService::setUnitStat(uint32_t type, uint32_t id, uint32_t statId,
                              uint32_t layer, int32_t baseValue,
                              int32_t effectiveValue) {
    std::lock_guard lock(mutex_);
    for (auto& s : stats_) {
        if (s.type == type && s.id == id && s.statId == statId && s.layer == layer) {
            s.base = baseValue;
            s.effective = effectiveValue;
            return;
        }
    }
    LocalStat s;
    s.type = type;
    s.id = id;
    s.statId = statId;
    s.layer = layer;
    s.base = baseValue;
    s.effective = effectiveValue;
    stats_.push_back(s);
}

void UnitService::setUnitState(uint32_t type, uint32_t id, uint32_t stateId,
                               bool set) {
    std::lock_guard lock(mutex_);
    auto it = std::find_if(states_.begin(), states_.end(), [&](const LocalState& s) {
        return s.type == type && s.id == id && s.stateId == stateId;
    });
    if (set && it == states_.end()) {
        LocalState s;
        s.type = type;
        s.id = id;
        s.stateId = stateId;
        states_.push_back(s);
    } else if (!set && it != states_.end()) {
        states_.erase(it);
    }
}

void UnitService::forgetUnit(uint32_t type, uint32_t id) {
    std::lock_guard lock(mutex_);
    std::erase_if(stats_, [&](const LocalStat& s) { return s.type == type && s.id == id; });
    std::erase_if(states_, [&](const LocalState& s) { return s.type == type && s.id == id; });
}

void UnitService::setSession(const ol_session_info& session) {
    std::lock_guard lock(mutex_);
    session_ = session;
}

ol_result UnitService::getSession(ol_plugin /*self*/, ol_session_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    ol_session_info full{};
    {
        std::lock_guard lock(mutex_);
        full = session_;
    }
    copyOut(out, full);
    return OL_OK;
}

ol_result UnitService::getLocalPlayer(ol_plugin /*self*/, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    {
        std::lock_guard lock(mutex_);
        if (!hasLocalPlayer_) return OL_ERR_UNAVAILABLE;
        type = localPlayerType_;
        id = localPlayerId_;
    }
    const uint64_t h = handles_.acquire(type, id);
    if (h == 0) return OL_ERR_LIMIT;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::resolveUnit(ol_plugin /*self*/, uint32_t type,
                                   uint32_t id, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    const Backends b = backends();
    if (b.units != nullptr) {
        bridge::UnitSnap snap{};
        if (!bridge::getUnit(b.units, b.unitsUserData, type, id, snap))
            return OL_ERR_NOT_FOUND;
    }
    const uint64_t h = handles_.acquire(type, id);
    if (h == 0) return OL_ERR_LIMIT;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::getHoveredUnit(ol_plugin /*self*/, ol_unit* outUnit) {
    if (outUnit == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    {
        std::lock_guard lock(mutex_);
        if (!hasHoveredUnit_) return OL_ERR_NOT_FOUND;
        type = hoveredType_;
        id = hoveredId_;
    }
    const uint64_t h = handles_.acquire(type, id);
    if (h == 0) return OL_ERR_LIMIT;
    outUnit->value = h;
    return OL_OK;
}

ol_result UnitService::enumUnits(ol_plugin /*self*/, uint32_t typeMask,
                                 ol_unit* out, uint32_t capacity,
                                 uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    const Backends b = backends();
    if (b.units == nullptr) {
        *outCount = 0;
        return OL_OK;
    }

    std::vector<uint32_t> ids(256);
    uint32_t total = 0;
    if (!bridge::enumUnits(b.units, b.unitsUserData, typeMask, ids.data(),
                           static_cast<uint32_t>(ids.size()), &total)) {
        *outCount = 0;
        return OL_OK;
    }
    if (total > ids.size()) {
        ids.resize(total);
        uint32_t again = 0;
        if (!bridge::enumUnits(b.units, b.unitsUserData, typeMask, ids.data(),
                               static_cast<uint32_t>(ids.size()), &again)) {
            *outCount = 0;
            return OL_OK;
        }
        total = again;
    }
    // Units may spawn between the two calls: only ids actually written count.
    const size_t avail = std::min<size_t>(total, ids.size());

    // Pair each id with its type: a single-type mask names it, otherwise ask
    // the backend. Units that left between the calls are dropped.
    uint32_t singleType = UINT32_MAX;
    for (uint32_t t = 0; t <= OL_UNIT_TILE; ++t) {
        if ((typeMask & OL_UNIT_MASK(t)) == 0) continue;
        singleType = singleType == UINT32_MAX ? t : UINT32_MAX - 1;
    }
    std::vector<std::pair<uint32_t, uint32_t>> units; // (type, id)
    units.reserve(avail);
    for (size_t i = 0; i < avail; ++i) {
        if (singleType <= OL_UNIT_TILE) {
            units.emplace_back(singleType, ids[i]);
            continue;
        }
        for (uint32_t t = 0; t <= OL_UNIT_TILE; ++t) {
            if ((typeMask & OL_UNIT_MASK(t)) == 0) continue;
            bridge::UnitSnap snap{};
            if (bridge::getUnit(b.units, b.unitsUserData, t, ids[i], snap)) {
                units.emplace_back(t, ids[i]);
                break;
            }
        }
    }

    const uint32_t count = static_cast<uint32_t>(units.size());
    *outCount = count;
    const uint32_t written = std::min(capacity, count);
    for (uint32_t i = 0; i < written; ++i)
        out[i].value = handles_.acquire(units[i].first, units[i].second);
    return count > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result UnitService::getUnitInfo(ol_plugin /*self*/, ol_unit unit,
                                   ol_unit_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    ol_unit_info full{};
    full.type = type;
    full.id = id;
    const Backends b = backends();
    if (b.units != nullptr) {
        bridge::UnitSnap snap{};
        if (!bridge::getUnit(b.units, b.unitsUserData, type, id, snap))
            return OL_ERR_STALE_HANDLE;
        full.classId = snap.classId;
        full.x = snap.x;
        full.y = snap.y;
        full.flags = snap.flags;
        full.areaId = snap.areaId;
        full.life = snap.life;
        full.maxLife = snap.lifeMax;
    }
    copyOut(out, full);
    return OL_OK;
}

ol_result UnitService::getUnitName(ol_plugin /*self*/, ol_unit unit,
                                   char* buffer, size_t capacity,
                                   size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    std::string name;
    if (type == OL_UNIT_ITEM) {
        std::lock_guard lock(mutex_);
        for (const auto& item : items_) {
            if (item.id == id && !item.name.empty()) { name = item.name; break; }
        }
    }
    if (name.empty()) {
        char nameBuf[64];
        const int len = std::snprintf(nameBuf, sizeof(nameBuf), "Unit(%u,%u)", type, id);
        name.assign(nameBuf, len > 0 ? static_cast<size_t>(len) : 0);
    }
    return copyText(name, buffer, capacity, outLength);
}

ol_result UnitService::getStat(ol_plugin /*self*/, ol_unit unit,
                               uint32_t statId, uint32_t layer,
                               uint32_t which, int32_t* outValue) {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    if (which != OL_STAT_EFFECTIVE && which != OL_STAT_BASE) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    {
        std::lock_guard lock(mutex_);
        for (const auto& s : stats_) {
            if (s.type == type && s.id == id && s.statId == statId && s.layer == layer) {
                *outValue = which == OL_STAT_BASE ? s.base : s.effective;
                return OL_OK;
            }
        }
    }
    const Backends b = backends();
    if (b.units != nullptr &&
        bridge::getStat(b.units, b.unitsUserData, type, id, statId, layer, outValue))
        return OL_OK;
    return OL_ERR_NOT_FOUND;
}

ol_result UnitService::enumStats(ol_plugin /*self*/, ol_unit unit,
                                 uint32_t which, ol_stat_entry* out,
                                 uint32_t capacity, uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    if (which != OL_STAT_EFFECTIVE && which != OL_STAT_BASE) return OL_ERR_INVALID_ARG;
    uint32_t stride = 0;
    if (capacity > 0) {
        // Arrays: element 0's structSize is the stride for the whole array.
        std::memcpy(&stride, out, sizeof(stride));
        if (stride < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    }
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;

    std::vector<ol_stat_entry> entries;
    {
        std::lock_guard lock(mutex_);
        for (const auto& s : stats_) {
            if (s.type != type || s.id != id) continue;
            ol_stat_entry e{};
            e.statId = s.statId;
            e.layer = s.layer;
            e.value = which == OL_STAT_BASE ? s.base : s.effective;
            entries.push_back(e);
        }
    }
    const Backends b = backends();
    if (b.units != nullptr) {
        for (uint32_t statId = 0; statId < kStatProbeCount; ++statId) {
            const bool known = std::any_of(entries.begin(), entries.end(), [&](const ol_stat_entry& e) {
                return e.statId == statId && e.layer == 0;
            });
            if (known) continue;
            int32_t value = 0;
            if (!bridge::getStat(b.units, b.unitsUserData, type, id, statId, 0, &value))
                continue;
            ol_stat_entry e{};
            e.statId = statId;
            e.layer = 0;
            e.value = value;
            entries.push_back(e);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const ol_stat_entry& a, const ol_stat_entry& c) {
        return a.statId != c.statId ? a.statId < c.statId : a.layer < c.layer;
    });

    const uint32_t total = static_cast<uint32_t>(entries.size());
    *outCount = total;
    const uint32_t written = std::min(capacity, total);
    const uint32_t n = std::min<uint32_t>(stride, sizeof(ol_stat_entry));
    auto* dst = reinterpret_cast<uint8_t*>(out);
    for (uint32_t i = 0; i < written; ++i) {
        ol_stat_entry e = entries[i];
        e.structSize = n;
        std::memcpy(dst + static_cast<size_t>(i) * stride, &e, n);
    }
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result UnitService::hasState(ol_plugin /*self*/, ol_unit unit,
                                uint32_t stateId, int32_t* outHas) {
    if (outHas == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;
    std::lock_guard lock(mutex_);
    const bool has = std::any_of(states_.begin(), states_.end(), [&](const LocalState& s) {
        return s.type == type && s.id == id && s.stateId == stateId;
    });
    *outHas = has ? 1 : 0;
    return OL_OK;
}

ol_result UnitService::enumStates(ol_plugin /*self*/, ol_unit unit,
                                  uint32_t* out, uint32_t capacity,
                                  uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(unit.value, type, id))
        return OL_ERR_STALE_HANDLE;
    std::vector<uint32_t> ids;
    {
        std::lock_guard lock(mutex_);
        for (const auto& s : states_)
            if (s.type == type && s.id == id) ids.push_back(s.stateId);
    }
    std::sort(ids.begin(), ids.end());
    const uint32_t total = static_cast<uint32_t>(ids.size());
    *outCount = total;
    const uint32_t written = std::min(capacity, total);
    for (uint32_t i = 0; i < written; ++i) out[i] = ids[i];
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result UnitService::getAreaInfo(ol_plugin /*self*/, uint32_t areaId,
                                   ol_area_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    ol_area_info full{};
    uint32_t difficulty = 0;
    {
        std::lock_guard lock(mutex_);
        for (const auto& a : areas_) {
            if (a.areaId != areaId) continue;
            full.areaId = a.areaId;
            full.act = a.act;
            full.difficulty = a.difficulty;
            full.areaLevel = a.areaLevel;
            full.flags = a.flags;
            full.nameId = a.nameId;
            full.waypointIndex = a.waypointIndex;
            copyOut(out, full);
            return OL_OK;
        }
        difficulty = session_.difficulty;
    }

    const Backends b = backends();
    if (b.units != nullptr) {
        bridge::AreaSnap snap{};
        if (bridge::getArea(b.units, b.unitsUserData, areaId, snap)) {
            full.areaId = snap.areaId;
            full.act = snap.act;
            full.difficulty = difficulty;
            full.areaLevel = snap.level;
            full.flags = (snap.flags & 0x1u) != 0 ? OL_AREA_TOWN : 0u;
            full.waypointIndex = UINT32_MAX; // the backend does not say
            copyOut(out, full);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result UnitService::getItemInfo(ol_plugin /*self*/, ol_unit item,
                                   ol_item_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    ol_item_info full{};
    bool found = false;
    bool hasOwner = false;
    uint32_t ownerType = 0, ownerId = 0;
    {
        std::lock_guard lock(mutex_);
        for (const auto& it : items_) {
            if (it.id != id) continue;
            full.id = it.id;
            full.classId = it.classId;
            full.code = it.code;
            full.quality = it.quality;
            full.itemLevel = it.itemLevel;
            full.flags = it.flags;
            full.location = it.location;
            full.page = it.page;
            full.gridX = it.gridX;
            full.gridY = it.gridY;
            full.width = it.width;
            full.height = it.height;
            full.sockets = it.sockets;
            full.quantity = it.quantity;
            hasOwner = it.ownerType != OL_UNIT_NONE;
            ownerType = it.ownerType;
            ownerId = it.ownerId;
            found = true;
            break;
        }
    }

    if (!found) {
        const Backends b = backends();
        bridge::ItemSnap snap{};
        if (b.dataItems == nullptr ||
            !bridge::readItem(b.dataItems, b.dataItemsUserData, id, snap))
            return OL_ERR_NOT_FOUND;
        const auto& r = snap.record;
        full.id = id;
        full.classId = r.classId;
        full.code = r.code;
        full.quality = r.quality;
        full.itemLevel = r.itemLevel;
        full.flags = r.flags;
        full.location = r.location;
        full.page = r.page;
        full.gridX = r.gridX;
        full.gridY = r.gridY;
        full.width = r.width;
        full.height = r.height;
        full.sockets = r.sockets;
        full.quantity = r.quantity;
        hasOwner = snap.hasOwner;
        ownerType = r.ownerType;
        ownerId = r.ownerId;
    }
    if (hasOwner) full.owner.value = handles_.acquire(ownerType, ownerId);
    copyOut(out, full);
    return OL_OK;
}

ol_result UnitService::getItemName(ol_plugin /*self*/, ol_unit item,
                                   int32_t /*plain*/, char* buffer,
                                   size_t capacity, size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    std::string name;
    {
        std::lock_guard lock(mutex_);
        for (const auto& it : items_) {
            if (it.id == id && !it.name.empty()) { name = it.name; break; }
        }
    }
    if (name.empty()) {
        char nameBuf[64];
        const int len = std::snprintf(nameBuf, sizeof(nameBuf), "Item(%u)", id);
        name.assign(nameBuf, len > 0 ? static_cast<size_t>(len) : 0);
    }
    return copyText(name, buffer, capacity, outLength);
}

ol_result UnitService::enumSocketed(ol_plugin /*self*/, ol_unit item,
                                    ol_unit* out, uint32_t capacity,
                                    uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    uint32_t type = 0, id = 0;
    if (!handles_.resolve(item.value, type, id))
        return OL_ERR_STALE_HANDLE;
    if (type != OL_UNIT_ITEM) return OL_ERR_TYPE_MISMATCH;

    std::vector<uint32_t> socketed;
    {
        std::lock_guard lock(mutex_);
        for (const auto& it : items_) {
            if (it.id == id) { socketed = it.socketedItemIds; break; }
        }
    }
    const uint32_t total = static_cast<uint32_t>(socketed.size());
    *outCount = total;
    const uint32_t written = std::min(capacity, total);
    for (uint32_t i = 0; i < written; ++i)
        out[i].value = handles_.acquire(OL_UNIT_ITEM, socketed[i]);
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result UnitService::enumItems(ol_plugin /*self*/, ol_unit owner,
                                 uint32_t location, uint32_t page,
                                 ol_unit* out, uint32_t capacity,
                                 uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    uint32_t ownerType = 0, ownerId = 0;
    if (!handles_.resolve(owner.value, ownerType, ownerId))
        return OL_ERR_STALE_HANDLE;

    std::vector<uint32_t> matched;
    {
        std::lock_guard lock(mutex_);
        for (const auto& it : items_) {
            if (it.ownerType != ownerType || it.ownerId != ownerId)
                continue;
            if (location != OL_ITEM_LOC_NONE && it.location != location)
                continue;
            if (location != OL_ITEM_LOC_NONE && it.page != page)
                continue;
            matched.push_back(it.id);
        }
    }

    const uint32_t total = static_cast<uint32_t>(matched.size());
    *outCount = total;
    const uint32_t written = std::min(capacity, total);
    for (uint32_t i = 0; i < written; ++i)
        out[i].value = handles_.acquire(OL_UNIT_ITEM, matched[i]);
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result UnitService::getGrid(ol_plugin /*self*/, ol_unit owner,
                               uint32_t location, uint32_t page,
                               ol_grid_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    uint32_t ownerType = 0, ownerId = 0;
    if (!handles_.resolve(owner.value, ownerType, ownerId))
        return OL_ERR_STALE_HANDLE;

    ol_grid_info full{};
    uint32_t w = 10, h = 4;
    if (location == OL_ITEM_LOC_STASH) { w = 10; h = 10; }
    else if (location == OL_ITEM_LOC_CUBE) { w = 3; h = 4; }
    full.width = w;
    full.height = h;

    {
        std::lock_guard lock(mutex_);
        for (const auto& it : items_) {
            if (it.ownerType != ownerType || it.ownerId != ownerId) continue;
            if (it.location != location || it.page != page) continue;
            if (it.gridX < 0 || it.gridY < 0) continue;
            for (uint32_t dy = 0; dy < it.height; ++dy) {
                const uint64_t row = static_cast<uint64_t>(it.gridY) + dy;
                if (row >= full.height || row >= OL_GRID_MAX_ROWS) break;
                for (uint32_t dx = 0; dx < it.width; ++dx) {
                    const uint64_t col = static_cast<uint64_t>(it.gridX) + dx;
                    if (col >= full.width || col >= 64) break;
                    full.rows[row] |= UINT64_C(1) << col;
                }
            }
        }
    }
    copyOut(out, full);
    return OL_OK;
}

ol_result UnitService::findFreeCell(ol_plugin self, ol_unit owner,
                                    uint32_t location, uint32_t page,
                                    uint32_t width, uint32_t height,
                                    int32_t* outX, int32_t* outY) {
    if (outX == nullptr || outY == nullptr) return OL_ERR_INVALID_ARG;
    if (width == 0 || height == 0) return OL_ERR_INVALID_ARG;

    ol_grid_info grid{};
    grid.structSize = sizeof(grid);
    const ol_result rc = getGrid(self, owner, location, page, &grid);
    if (OL_FAILED(rc)) return rc;
    if (width > grid.width || height > grid.height) return OL_ERR_NOT_FOUND;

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

// C API thunks: never let an exception (allocation failure) cross the ABI.
namespace {

template <class Fn>
ol_result guarded(Fn&& fn) noexcept {
    auto* svc = currentUnitService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    try {
        return fn(*svc);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result OL_CALL w_getLocalPlayer(ol_plugin self, ol_unit* out) noexcept {
    return guarded([&](UnitService& s) { return s.getLocalPlayer(self, out); });
}
ol_result OL_CALL w_resolveUnit(ol_plugin self, uint32_t type, uint32_t id, ol_unit* out) noexcept {
    return guarded([&](UnitService& s) { return s.resolveUnit(self, type, id, out); });
}
ol_result OL_CALL w_getHoveredUnit(ol_plugin self, ol_unit* out) noexcept {
    return guarded([&](UnitService& s) { return s.getHoveredUnit(self, out); });
}
ol_result OL_CALL w_enumUnits(ol_plugin self, uint32_t typeMask, ol_unit* out,
                              uint32_t capacity, uint32_t* outCount) noexcept {
    return guarded([&](UnitService& s) { return s.enumUnits(self, typeMask, out, capacity, outCount); });
}
ol_result OL_CALL w_getUnitInfo(ol_plugin self, ol_unit unit, ol_unit_info* out) noexcept {
    return guarded([&](UnitService& s) { return s.getUnitInfo(self, unit, out); });
}
ol_result OL_CALL w_getUnitName(ol_plugin self, ol_unit unit, char* buffer, size_t capacity,
                                size_t* outLength) noexcept {
    return guarded([&](UnitService& s) { return s.getUnitName(self, unit, buffer, capacity, outLength); });
}
ol_result OL_CALL w_getStat(ol_plugin self, ol_unit unit, uint32_t statId, uint32_t layer,
                            uint32_t which, int32_t* outValue) noexcept {
    return guarded([&](UnitService& s) { return s.getStat(self, unit, statId, layer, which, outValue); });
}
ol_result OL_CALL w_enumStats(ol_plugin self, ol_unit unit, uint32_t which, ol_stat_entry* out,
                              uint32_t capacity, uint32_t* outCount) noexcept {
    return guarded([&](UnitService& s) { return s.enumStats(self, unit, which, out, capacity, outCount); });
}
ol_result OL_CALL w_hasState(ol_plugin self, ol_unit unit, uint32_t stateId, int32_t* outHas) noexcept {
    return guarded([&](UnitService& s) { return s.hasState(self, unit, stateId, outHas); });
}
ol_result OL_CALL w_enumStates(ol_plugin self, ol_unit unit, uint32_t* out,
                               uint32_t capacity, uint32_t* outCount) noexcept {
    return guarded([&](UnitService& s) { return s.enumStates(self, unit, out, capacity, outCount); });
}
ol_result OL_CALL w_getAreaInfo(ol_plugin self, uint32_t areaId, ol_area_info* out) noexcept {
    return guarded([&](UnitService& s) { return s.getAreaInfo(self, areaId, out); });
}
ol_result OL_CALL w_getItemInfo(ol_plugin self, ol_unit item, ol_item_info* out) noexcept {
    return guarded([&](UnitService& s) { return s.getItemInfo(self, item, out); });
}
ol_result OL_CALL w_getItemName(ol_plugin self, ol_unit item, int32_t plain, char* buffer,
                                size_t capacity, size_t* outLength) noexcept {
    return guarded([&](UnitService& s) { return s.getItemName(self, item, plain, buffer, capacity, outLength); });
}
ol_result OL_CALL w_enumSocketed(ol_plugin self, ol_unit item, ol_unit* out,
                                 uint32_t capacity, uint32_t* outCount) noexcept {
    return guarded([&](UnitService& s) { return s.enumSocketed(self, item, out, capacity, outCount); });
}
ol_result OL_CALL w_enumItems(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                              ol_unit* out, uint32_t capacity, uint32_t* outCount) noexcept {
    return guarded([&](UnitService& s) {
        return s.enumItems(self, owner, location, page, out, capacity, outCount);
    });
}
ol_result OL_CALL w_getGrid(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                            ol_grid_info* out) noexcept {
    return guarded([&](UnitService& s) { return s.getGrid(self, owner, location, page, out); });
}
ol_result OL_CALL w_findFreeCell(ol_plugin self, ol_unit owner, uint32_t location, uint32_t page,
                                 uint32_t width, uint32_t height,
                                 int32_t* outX, int32_t* outY) noexcept {
    return guarded([&](UnitService& s) {
        return s.findFreeCell(self, owner, location, page, width, height, outX, outY);
    });
}
ol_result OL_CALL w_getSession(ol_plugin self, ol_session_info* out) noexcept {
    return guarded([&](UnitService& s) { return s.getSession(self, out); });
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

ol_result OL_CALL ia_submit(ol_plugin, const ol_item_request_desc* desc, ol_request* outRequest) noexcept {
    if (desc == nullptr || outRequest == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_ITEM_REQUEST_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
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
