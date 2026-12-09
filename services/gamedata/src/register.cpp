/* SPDX-License-Identifier: MIT */
#include <openloader/gamedata/data_service.h>

namespace openloader::gamedata {

static DataService g_service;
static ol_data_api g_api;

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

} // namespace openloader::gamedata
