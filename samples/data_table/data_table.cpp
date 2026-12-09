/* SPDX-License-Identifier: MIT
 * Demonstrates reading data tables via the core API's configuration methods
 * (a simple proxy for data-table reads in the client_world header). */

#include <openloader/oop/openloader.hpp>

class DataTablePlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.data_table",
            .name = "Data Table Read Sample",
            .version = "1.0.0",
            .flags = 0,
            .priority = 0,
            .requiredCaps = 0,
            .dependencies = nullptr,
            .dependencyCount = 0,
            .reserved = 0,
        };
        return &m;
    }

    ol_result onLoad(openloader::Core& core) override {
        auto caps = core.capabilities();
        if (!caps) return caps.raw();

        if (!(caps.value() & OL_CAP_DATA_TABLES)) {
            core.log(OL_LOG_WARN, "Data tables not available in this session");
            return OL_OK;
        }

        core.log(OL_LOG_INFO, "Data table sample: OL_CAP_DATA_TABLES is present");
        return OL_OK;
    }
};

OL_DEFINE_PLUGIN(DataTablePlugin)
