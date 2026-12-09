/* SPDX-License-Identifier: MIT
 * Demonstrates publishing a service and exchanging custom events. */

#include <openloader/oop/openloader.hpp>

#include <cstring>

static openloader::ScopedService s_svc;
static openloader::ScopedSubscription s_sub;

struct GreetingTable {
    uint32_t structSize;
    uint32_t version;
    const char* greeting;
};

class MessagingPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.messaging",
            .name = "Messaging Sample",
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

        table_.structSize = sizeof(table_);
        table_.version = OL_MAKE_VERSION(1, 0);
        table_.greeting = "Hello from the messaging sample!";

        auto svc = core.publishService("sample.greeter", OL_MAKE_VERSION(1, 0), &table_);
        if (!svc) return svc.raw();
        s_svc = std::move(svc.value());

        auto eid = core.registerEvent("sample.ping");
        if (!eid) return eid.raw();
        pingEventId_ = eid.value();

        auto sub = core.subscribe(pingEventId_, OL_THREAD_ANY, 0, &onPing, this);
        if (!sub) return sub.raw();
        s_sub = std::move(sub.value());

        core.log(OL_LOG_INFO, "Messaging sample loaded: service published, event registered");
        return OL_OK;
    }

    void onUnload() override {
        s_sub.reset();
        s_svc.reset();
    }

private:
    openloader::Core* core_{};
    GreetingTable table_{};
    uint32_t pingEventId_{};

    static void OL_CALL onPing(const ol_event* event, void* userData) noexcept {
        (void)event;
        auto* self = static_cast<MessagingPlugin*>(userData);
        self->core_->log(OL_LOG_INFO, "Received sample.ping event");
    }
};

OL_DEFINE_PLUGIN(MessagingPlugin)
