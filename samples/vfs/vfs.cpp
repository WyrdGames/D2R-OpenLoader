/* SPDX-License-Identifier: MIT
 * Demonstrates reading a file through the core's virtual file system. */

#include <openloader/oop/openloader.hpp>

#include <cstring>
#include <vector>

class VfsPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.vfs",
            .name = "VFS Read Sample",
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

        if (!(caps.value() & OL_CAP_HOST_VFS)) {
            core.log(OL_LOG_WARN, "Host VFS not available");
            return OL_OK;
        }

        size_t needed = 0;
        auto r = core.vfsRead("data/sample.txt", nullptr, 0, &needed);
        if (!r) {
            core.log(OL_LOG_INFO, "VFS sample: data/sample.txt not found (expected in test)");
            return OL_OK;
        }

        std::vector<char> buf(needed);
        core.vfsRead("data/sample.txt", buf.data(), buf.size(), &needed);
        core.log(OL_LOG_INFO, "VFS sample: read file successfully");
        return OL_OK;
    }
};

OL_DEFINE_PLUGIN(VfsPlugin)
