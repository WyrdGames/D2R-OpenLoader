/* SPDX-License-Identifier: MIT
 * Minimal C++20 OOP plugin: logs a greeting using openloader::Core. */

#include <openloader/oop/openloader.hpp>

class HelloPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "hello_oop",
            .name = "Hello (C++20 OOP)",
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
        core.log(OL_LOG_INFO, "Hello from the C++20 OOP plugin!");
        return OL_OK;
    }

    void onUnload() override {}
};

OL_DEFINE_PLUGIN(HelloPlugin)
