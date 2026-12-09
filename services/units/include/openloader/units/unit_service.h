/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

#include <openloader/client_world.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

// Forward declarations for backend types (defined in host/backend/ headers).
// We avoid including them here because ol_area_info is defined in both
// client_world.h and host/backend/units.h with different layouts.
struct ol_units_backend;
struct ol_data_items_backend;

namespace openloader::units {

struct UnitHandle {
    uint64_t handle = 0;
    uint32_t type = 0;
    uint32_t id = 0;
    uint64_t epoch = 0;
};

class HandleRegistry {
public:
    static constexpr size_t kCapacity = 0x4000;

    HandleRegistry() = default;

    uint64_t acquire(uint32_t type, uint32_t id);
    bool resolve(uint64_t handle, uint32_t& outType, uint32_t& outId) const;
    void newEpoch();
    void clear();

private:
    mutable std::mutex mutex_;
    std::vector<UnitHandle> entries_;
    uint64_t nextHandle_ = 1;
    uint64_t epoch_ = 1;
};

class UnitService {
public:
    UnitService() = default;
    ~UnitService() = default;
    UnitService(const UnitService&) = delete;
    UnitService& operator=(const UnitService&) = delete;

    void bindBackends(const ol_units_backend* units, void* unitsUserData,
                      const ol_data_items_backend* dataItems,
                      void* dataItemsUserData) noexcept;
    void unbindBackends() noexcept;

    HandleRegistry& handles() noexcept { return handles_; }

    void setLocalPlayer(uint32_t type, uint32_t id);
    void clearLocalPlayer();
    void setHoveredUnit(uint32_t type, uint32_t id);
    void clearHoveredUnit();

    // Plugin-facing ol_world_api (W1-L6 subset)
    ol_result getLocalPlayer(ol_plugin self, ol_unit* outUnit);
    ol_result resolveUnit(ol_plugin self, uint32_t type, uint32_t id,
                          ol_unit* outUnit);
    ol_result getHoveredUnit(ol_plugin self, ol_unit* outUnit);
    ol_result enumUnits(ol_plugin self, uint32_t typeMask, ol_unit* out,
                        uint32_t capacity, uint32_t* outCount);
    ol_result getUnitInfo(ol_plugin self, ol_unit unit, ol_unit_info* out);
    ol_result getUnitName(ol_plugin self, ol_unit unit, char* buffer,
                          size_t capacity, size_t* outLength);
    ol_result getStat(ol_plugin self, ol_unit unit, uint32_t statId,
                      uint32_t layer, uint32_t which, int32_t* outValue);
    ol_result enumStats(ol_plugin self, ol_unit unit, uint32_t which,
                        ol_stat_entry* out, uint32_t capacity,
                        uint32_t* outCount);
    ol_result hasState(ol_plugin self, ol_unit unit, uint32_t stateId,
                       int32_t* outHas);
    ol_result enumStates(ol_plugin self, ol_unit unit, uint32_t* out,
                         uint32_t capacity, uint32_t* outCount);
    ol_result getAreaInfo(ol_plugin self, uint32_t areaId, ol_area_info* out);

    // Items [IT-18, IT-19]
    ol_result getItemInfo(ol_plugin self, ol_unit item, ol_item_info* out);
    ol_result getItemName(ol_plugin self, ol_unit item, int32_t plain,
                          char* buffer, size_t capacity, size_t* outLength);
    ol_result enumSocketed(ol_plugin self, ol_unit item, ol_unit* out,
                           uint32_t capacity, uint32_t* outCount);

    // Inventory
    ol_result enumItems(ol_plugin self, ol_unit owner, uint32_t location,
                        uint32_t page, ol_unit* out, uint32_t capacity,
                        uint32_t* outCount);
    ol_result getGrid(ol_plugin self, ol_unit owner, uint32_t location,
                      uint32_t page, ol_grid_info* out);
    ol_result findFreeCell(ol_plugin self, ol_unit owner, uint32_t location,
                           uint32_t page, uint32_t width, uint32_t height,
                           int32_t* outX, int32_t* outY);

    void fillWorldApi(ol_world_api* api) noexcept;
    void fillItemActionsApi(ol_item_actions_api* api) noexcept;

    // For testing: set item data, stat data, area data externally
    struct ItemData {
        uint32_t id = 0;
        uint32_t classId = 0;
        uint32_t code = 0;
        uint32_t quality = 0;
        uint32_t itemLevel = 0;
        uint32_t flags = 0;
        uint32_t location = 0;
        uint32_t page = 0;
        int32_t gridX = 0;
        int32_t gridY = 0;
        uint32_t width = 1;
        uint32_t height = 1;
        uint32_t sockets = 0;
        uint32_t quantity = 1;
        uint32_t ownerType = OL_UNIT_NONE;
        uint32_t ownerId = 0;
        std::string name;
        std::vector<uint32_t> socketedItemIds;
    };
    void addItem(const ItemData& item);

    struct AreaData {
        uint32_t areaId = 0;
        uint32_t act = 0;
        uint32_t difficulty = 0;
        uint32_t areaLevel = 0;
        uint32_t flags = 0;
        uint32_t nameId = 0;
        uint32_t waypointIndex = UINT32_MAX;
    };
    void addArea(const AreaData& area);

    // Client-known stats and states, fed by the host's event stream. Local
    // values take precedence over the backend's getStat.
    void setUnitStat(uint32_t type, uint32_t id, uint32_t statId,
                     uint32_t layer, int32_t baseValue, int32_t effectiveValue);
    void setUnitState(uint32_t type, uint32_t id, uint32_t stateId, bool set);
    void forgetUnit(uint32_t type, uint32_t id);

    // Session [WU-04, WU-05, UI-14]. Outside a game the mode is FRONTEND.
    void setSession(const ol_session_info& session);
    ol_result getSession(ol_plugin self, ol_session_info* out);

    // enumStats probes the backend for stat ids [0, kStatProbeCount) at
    // layer 0; other (statId, layer) pairs come from setUnitStat.
    static constexpr uint32_t kStatProbeCount = 512;

private:
    struct Backends {
        const ol_units_backend* units = nullptr;
        void* unitsUserData = nullptr;
        const ol_data_items_backend* dataItems = nullptr;
        void* dataItemsUserData = nullptr;
    };
    // Snapshot of the backend pointers, taken under mutex_; host backend
    // calls are made with mutex_ released.
    Backends backends() const;

    struct LocalStat {
        uint32_t type = 0;
        uint32_t id = 0;
        uint32_t statId = 0;
        uint32_t layer = 0;
        int32_t base = 0;
        int32_t effective = 0;
    };
    struct LocalState {
        uint32_t type = 0;
        uint32_t id = 0;
        uint32_t stateId = 0;
    };

    mutable std::mutex mutex_;
    HandleRegistry handles_;
    const ol_units_backend* unitsBackend_ = nullptr;
    void* unitsUserData_ = nullptr;
    const ol_data_items_backend* dataItemsBackend_ = nullptr;
    void* dataItemsUserData_ = nullptr;

    bool hasLocalPlayer_ = false;
    uint32_t localPlayerType_ = 0;
    uint32_t localPlayerId_ = 0;

    bool hasHoveredUnit_ = false;
    uint32_t hoveredType_ = 0;
    uint32_t hoveredId_ = 0;

    std::vector<ItemData> items_;
    std::vector<AreaData> areas_;
    std::vector<LocalStat> stats_;
    std::vector<LocalState> states_;
    ol_session_info session_{};
};

UnitService* currentUnitService() noexcept;
void setCurrentUnitService(UnitService* service) noexcept;

} // namespace openloader::units
