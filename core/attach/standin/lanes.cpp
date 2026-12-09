#include "runtime_standin.hpp"

#include <compose.h>

#include <memory>

// Stand-in compose / link steps of the Runtime, Host and Compat lanes.

namespace openloader::compose {

namespace {

using namespace internal;
using namespace attach::standin;

struct RuntimeStandin {
    RuntimeStandin(HostServices& services, Registry& registry)
        : manifest(services, registry, phase), hooks(manifest, registry, phase), queues(services), closer(phase) {}
    AttachPhase phase;
    ManifestStoreStandin manifest;
    HookServiceStandin hooks;
    ThreadQueuesStandin queues;
    PhaseCloser closer;
};

std::unique_ptr<RuntimeStandin> g_runtime;
std::unique_ptr<NullPluginHost> g_plugins;

} // namespace

int32_t composeRuntime(ComposeContext& context) noexcept {
    auto* services = context.registry.findAs<HostServices>();
    if (services == nullptr) {
        return OL_ERR_INTERNAL;
    }
    try {
        g_runtime = std::make_unique<RuntimeStandin>(*services, context.registry);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    if (!context.registry.publishAs<ManifestStore>(g_runtime->manifest) || !context.registry.publishAs<HookService>(g_runtime->hooks) ||
        !context.registry.publishAs<ThreadQueues>(g_runtime->queues)) {
        decomposeRuntime(context);
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void decomposeRuntime(ComposeContext& context) noexcept {
    context.registry.withdraw(ComponentId::ThreadQueues);
    context.registry.withdraw(ComponentId::HookService);
    context.registry.withdraw(ComponentId::ManifestStore);
    if (g_runtime != nullptr) {
        g_runtime->hooks.removeAll();
    }
    g_runtime.reset();
}

int32_t linkRuntime(ComposeContext& context) noexcept {
    auto* hub = context.registry.findAs<LifecycleHub>();
    return hub != nullptr && g_runtime != nullptr && hub->addSink(g_runtime->closer) ? OL_OK : OL_ERR_INTERNAL;
}

void unlinkRuntime(ComposeContext& context) noexcept {
    if (auto* hub = context.registry.findAs<LifecycleHub>(); hub != nullptr && g_runtime != nullptr) {
        hub->removeSink(g_runtime->closer);
    }
}

int32_t composeHost(ComposeContext& context) noexcept {
    try {
        g_plugins = std::make_unique<NullPluginHost>();
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    if (!context.registry.publishAs<PluginHost>(*g_plugins)) {
        g_plugins.reset();
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void decomposeHost(ComposeContext& context) noexcept {
    context.registry.withdraw(ComponentId::PluginHost);
    g_plugins.reset();
}

int32_t linkHost(ComposeContext&) noexcept { return OL_OK; }
void unlinkHost(ComposeContext&) noexcept {}
int32_t composeCompat(ComposeContext&) noexcept { return OL_OK; }
void decomposeCompat(ComposeContext&) noexcept {}
int32_t linkCompat(ComposeContext&) noexcept { return OL_OK; }
void unlinkCompat(ComposeContext&) noexcept {}

} // namespace openloader::compose
