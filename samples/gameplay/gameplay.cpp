/* SPDX-License-Identifier: MIT
 * Demonstrates subscribing to gameplay events (header-only, no linking). */

#include <openloader/oop/openloader.hpp>
#include <openloader/gameplay.h>

class GameplayPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.gameplay",
            .name = "Gameplay Sample",
            .version = "1.0.0",
            .flags = OL_PLUGIN_FLAG_GAMEPLAY,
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

        auto caps = core.capabilities();
        if (!caps) return caps.raw();

        if (!(caps.value() & OL_CAP_GAMEPLAY)) {
            core.log(OL_LOG_INFO, "Gameplay not available in this session");
            return OL_OK;
        }

        auto svc = core.queryService<ol_gameplay_api>(OL_SERVICE_GAMEPLAY, OL_GAMEPLAY_VERSION);
        if (!svc) {
            core.log(OL_LOG_WARN, "Could not query gameplay service");
            return OL_OK;
        }

        gameplay_ = svc.value();

        ol_gameplay_sub sub{};
        ol_result r = gameplay_->subscribe(
            core.self(), OL_GAMEPLAY_EV_GAME_CREATE, 0, &onGameCreate, this, &sub);
        if (OL_FAILED(r)) return r;
        sub_ = sub;

        core.log(OL_LOG_INFO, "Gameplay sample subscribed to game-create events");
        return OL_OK;
    }

    void onUnload() override {
        if (gameplay_ && !OL_HANDLE_IS_NULL(sub_))
            gameplay_->unsubscribe(core_->self(), sub_);
    }

private:
    openloader::Core* core_{};
    const ol_gameplay_api* gameplay_{};
    ol_gameplay_sub sub_{};

    static int32_t OL_CALL onGameCreate(
            void* userData, const ol_gameplay_event* event, void*) noexcept {
        auto* self = static_cast<GameplayPlugin*>(userData);
        auto* ev = reinterpret_cast<const ol_ev_game_create*>(event);
        (void)ev;
        self->core_->log(OL_LOG_INFO, "Game created!");
        return OL_DECISION_OBSERVE;
    }
};

OL_DEFINE_PLUGIN(GameplayPlugin)
