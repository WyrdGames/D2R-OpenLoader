/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/gamedata/v1/register.h>
#include <openloader/gamedata/v1/data_service.h>

namespace openloader::gamedata::v1 {

namespace {
DataService g_service;
ol_data_api g_api;
} // namespace

const ol_data_api* register_data_service(
    const ol_data_items_backend* backend, void* userData) noexcept {
    g_service.bindBackend(backend, userData);
    g_service.fillApi(&g_api);
    setCurrentDataService(&g_service);
    return &g_api;
}

void unregister_data_service() noexcept {
    setCurrentDataService(nullptr);
    g_service.unbindBackend();
}

DataService& data_service_instance() noexcept {
    return g_service;
}

} // namespace openloader::gamedata::v1
