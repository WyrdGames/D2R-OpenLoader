/* SPDX-License-Identifier: MIT
 * Demonstrates subscribing to the game-frame event (a minimal overlay plugin
 * that tracks frames). The presentation API itself is host-dependent; this
 * sample only uses the core event. */

#include <openloader/oop/openloader.hpp>

static openloader::ScopedSubscription s_frameSub;

class OverlayPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.overlay",
            .name = "Overlay Sample",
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
        auto sub = core.subscribe(OL_EVENT_GAME_FRAME, OL_THREAD_GAME, 0, &onFrame, this);
        if (!sub) return sub.raw();
        s_frameSub = std::move(sub.value());
        core.log(OL_LOG_INFO, "Overlay sample subscribed to game frames");
        return OL_OK;
    }

    void onUnload() override { s_frameSub.reset(); }

private:
    openloader::Core* core_{};
    uint64_t frameCount_{};

    static void OL_CALL onFrame(const ol_event* /*event*/, void* userData) noexcept {
        auto* self = static_cast<OverlayPlugin*>(userData);
        ++self->frameCount_;
        if (self->frameCount_ == 1)
            self->core_->log(OL_LOG_INFO, "First frame received by overlay sample");
    }
};

OL_DEFINE_PLUGIN(OverlayPlugin)
