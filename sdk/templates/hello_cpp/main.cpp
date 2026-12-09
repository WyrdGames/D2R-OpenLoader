/* SPDX-License-Identifier: MIT
 * Template: minimal C++20 OOP plugin. Replace "my_plugin" with your plugin id. */

#include <openloader/oop/openloader.hpp>

class MyPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "my_plugin",
            .name = "My Plugin",
            .version = "0.1.0",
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
        core.log(OL_LOG_INFO, "Plugin loaded.");
        return OL_OK;
    }

    void onUnload() override {}
};

OL_DEFINE_PLUGIN(MyPlugin)
