/* SPDX-License-Identifier: MIT
 * Template: minimal C plugin. Replace "my_plugin" with your plugin id. */

#include <openloader/api.h>

static ol_plugin s_self;
static const ol_core_api* s_api;

static const ol_plugin_manifest s_manifest = {
    .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
    .apiVersion = OL_API_VERSION,
    .id = "my_plugin",
    .name = "My Plugin",
    .version = "0.1.0",
    .flags = 0,
    .priority = 0,
    .requiredCaps = 0,
    .dependencies = NULL,
    .dependencyCount = 0,
    .reserved = 0,
};

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) {
    return &s_manifest;
}

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) {
    s_self = params->self;
    s_api = params->api;
    s_api->log(s_self, OL_LOG_INFO, "Plugin loaded.");
    return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) {
    (void)self;
}
