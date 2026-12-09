/* SPDX-License-Identifier: MIT
 * Demonstrates starting a background worker thread. */

#include <openloader/oop/openloader.hpp>

static openloader::ScopedWorker s_worker;

class WorkerPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.worker",
            .name = "Worker Sample",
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
        core_ = &core;

        ol_worker_desc desc{};
        desc.structSize = OL_WORKER_DESC_V1_SIZE;
        desc.name = "sample_worker";
        desc.run = &workerRun;
        desc.userData = &core;

        auto w = core.startWorker(&desc);
        if (!w) return w.raw();
        s_worker = std::move(w.value());
        core.log(OL_LOG_INFO, "Worker started");
        return OL_OK;
    }

    void onUnload() override {
        s_worker.reset();
    }

private:
    openloader::Core* core_{};

    static void OL_CALL workerRun(ol_worker worker, void* userData) noexcept {
        auto* core = static_cast<openloader::Core*>(userData);
        core->log(OL_LOG_INFO, "Worker running");
        while (true) {
            ol_result r = core->raw()->waitForStop(core->self(), worker, 1000);
            if (OL_SUCCEEDED(r)) break;
        }
        core->log(OL_LOG_INFO, "Worker stopping");
    }
};

OL_DEFINE_PLUGIN(WorkerPlugin)
