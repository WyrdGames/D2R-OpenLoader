/* SPDX-License-Identifier: MIT
 * Demonstrates installing a BEFORE + AFTER hook chain on a named site. */

#include <openloader/oop/openloader.hpp>

static openloader::ScopedHook s_before;
static openloader::ScopedHook s_after;

class ChainedHookPlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.chained_hook",
            .name = "Chained Hook Sample",
            .version = "1.0.0",
            .flags = OL_PLUGIN_FLAG_HOOKS,
            .priority = 0,
            .requiredCaps = 0,
            .dependencies = nullptr,
            .dependencyCount = 0,
            .reserved = 0,
        };
        return &m;
    }

    ol_result onLoad(openloader::Core& core) override {
        auto hooks = core.queryService<ol_hooks_api>(OL_SERVICE_HOOKS, OL_HOOKS_VERSION);
        if (!hooks) {
            core.log(OL_LOG_WARN, "Hooks service unavailable, skipping hook install");
            return OL_OK;
        }
        hooks_ = openloader::Hooks(core.self(), hooks.value());

        ol_hook_desc desc{};
        desc.structSize = OL_HOOK_DESC_V1_SIZE;
        desc.placement = OL_HOOK_BEFORE;
        desc.priority = 0;
        desc.site = "ExampleSite";
        desc.detour = reinterpret_cast<ol_proc_fn>(&beforeDetour);
        desc.nextSlot = &s_nextBefore;

        auto b = hooks_.install(&desc);
        if (b) {
            s_before = std::move(b.value());
            core.log(OL_LOG_INFO, "BEFORE hook installed on ExampleSite");
        }

        desc.placement = OL_HOOK_AFTER;
        desc.detour = reinterpret_cast<ol_proc_fn>(&afterDetour);
        desc.nextSlot = &s_nextAfter;

        auto a = hooks_.install(&desc);
        if (a) {
            s_after = std::move(a.value());
            core.log(OL_LOG_INFO, "AFTER hook installed on ExampleSite");
        }

        return OL_OK;
    }

    void onUnload() override {
        s_before.reset();
        s_after.reset();
    }

private:
    openloader::Hooks hooks_{ol_plugin{}, nullptr};

    using ExampleFn = void(OL_CALL*)(int);
    static inline ExampleFn s_nextBefore = nullptr;
    static inline ExampleFn s_nextAfter = nullptr;

    static void OL_CALL beforeDetour(int arg) noexcept {
        if (s_nextBefore) s_nextBefore(arg);
    }
    static void OL_CALL afterDetour(int arg) noexcept {
        if (s_nextAfter) s_nextAfter(arg);
    }
};

OL_DEFINE_PLUGIN(ChainedHookPlugin)
