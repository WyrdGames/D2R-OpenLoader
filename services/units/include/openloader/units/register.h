/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Registration entry points of the units service (internal: the core's
// composition calls these; plugins see only the ol_world_api and
// ol_item_actions_api tables).
#pragma once

#include <openloader/client_world.h>

// Forward declarations: host/backend/units.h and client_world.h both define
// ol_area_info, so this header does not include the backend headers.
struct ol_units_backend;
struct ol_data_items_backend;

namespace openloader::units {

class UnitService;

// Bind the host backends (either may be NULL) and return the process-wide
// ol_world_api table. The returned pointers stay valid for the process.
const ol_world_api* register_unit_service(const ol_units_backend* units,
                                          void* unitsUserData,
                                          const ol_data_items_backend* dataItems,
                                          void* dataItemsUserData) noexcept;
// The process-wide ol_item_actions_api table.
const ol_item_actions_api* item_actions_api() noexcept;
// Detach the backends; the tables then answer OL_ERR_UNAVAILABLE.
void unregister_unit_service() noexcept;
// The process-wide service behind register_unit_service.
UnitService& unit_service_instance() noexcept;

} // namespace openloader::units
