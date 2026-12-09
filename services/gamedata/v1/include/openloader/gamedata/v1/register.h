/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Registration entry points of the Open API v1 data service (internal: the
// core's composition calls these; plugins see only the ol_data_api table).
#pragma once

#include <openloader/client_world.h>
#include <openloader/host/backend/data_items.h>

namespace openloader::gamedata::v1 {

class DataService;

// Bind the host backend (may be NULL) and return the process-wide
// ol_data_api table. The returned pointer stays valid for the process.
const ol_data_api* register_data_service(const ol_data_items_backend* backend,
                                         void* userData) noexcept;
// Detach the backend; the table then answers OL_ERR_UNAVAILABLE.
void unregister_data_service() noexcept;
// The process-wide service behind register_data_service.
DataService& data_service_instance() noexcept;

} // namespace openloader::gamedata::v1
