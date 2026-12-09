/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/units/register.h>
#include <openloader/units/unit_service.h>

namespace openloader::units {

namespace {
UnitService g_service;
ol_world_api g_worldApi;
ol_item_actions_api g_itemActionsApi;
} // namespace

const ol_world_api* register_unit_service(
    const ol_units_backend* units, void* unitsUserData,
    const ol_data_items_backend* dataItems,
    void* dataItemsUserData) noexcept {
    g_service.bindBackends(units, unitsUserData, dataItems,
                           dataItemsUserData);
    g_service.fillWorldApi(&g_worldApi);
    g_service.fillItemActionsApi(&g_itemActionsApi);
    setCurrentUnitService(&g_service);
    return &g_worldApi;
}

const ol_item_actions_api* item_actions_api() noexcept {
    return &g_itemActionsApi;
}

void unregister_unit_service() noexcept {
    setCurrentUnitService(nullptr);
    g_service.unbindBackends();
}

UnitService& unit_service_instance() noexcept {
    return g_service;
}

} // namespace openloader::units
