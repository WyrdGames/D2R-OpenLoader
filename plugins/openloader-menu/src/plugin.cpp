/* SPDX-License-Identifier: LGPL-3.0-or-later */
// openloader-menu: the Open API v1 entry points around MenuController.
#include "menu_controller.hpp"

#include <exception>
#include <memory>

namespace {

using openloader::menu::MenuController;

std::unique_ptr<MenuController> g_controller;

const ol_plugin_manifest kManifest = {
    OL_PLUGIN_MANIFEST_V1_SIZE,
    OL_API_VERSION,
    openloader::menu::kPluginId,
    "OpenLoader Menu",
    "0.1.0",
    OL_PLUGIN_FLAG_NETWORK,
    0,
    0,
    nullptr,
    0,
    0,
};

} // namespace

extern "C" {

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) noexcept { return &kManifest; }

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) noexcept {
    if (params == nullptr || params->structSize < OL_LOAD_PARAMS_V1_SIZE || params->api == nullptr ||
        params->api->structSize < OL_CORE_API_V1_SIZE)
        return OL_ERR_BAD_STRUCT_SIZE;
    try {
        auto controller = std::make_unique<MenuController>(params->self, params->api);
        ol_result r = controller->Load(params->phase);
        if (OL_FAILED(r)) return r;
        g_controller = std::move(controller);
        return OL_OK;
    } catch (const std::exception&) {
        return OL_ERR_INTERNAL;
    }
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin) noexcept {
    if (!g_controller) return;
    g_controller->Unload();
    g_controller.reset();
}

} // extern "C"
