#include "doubles.hpp"

#include <compose.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace contract {

using namespace openloader;
using namespace openloader::internal;

namespace {

DoubleConfig g_cfg;
std::vector<HookCall> g_hookCalls;
std::mutex g_hookMutex;
std::atomic<bool> g_phaseOpen{false};
HostServices* g_services = nullptr;
LifecycleHub* g_hub = nullptr;
Registry* g_registry = nullptr;
const AttachSnapshot* g_snapshot = nullptr;
ThreadQueues* g_queues = nullptr;

class ManifestDouble final : public ManifestStore {
public:
    ManifestState load(const AttachSnapshot&) noexcept override {
        NoFailScope scope;
        events().add("manifest.load");
        g_phaseOpen = true;
        state_ = g_cfg.manifestState;
        const bool ok = state_ == ManifestState::Verified;
        g_registry->setCapability(Capability::Manifest, ok ? Availability::Available : Availability::Refused, "double");
        g_registry->setCapability(Capability::Hooks, ok ? Availability::Available : Availability::Refused, "double");
        return state_;
    }
    ManifestState state() const noexcept override { return state_; }
    ImageIdentity identity() const noexcept override { return {}; }
    bool findSite(std::string_view name, SiteInfo& out) const noexcept override {
        if (state_ != ManifestState::Verified ||
            std::find(g_cfg.knownSites.begin(), g_cfg.knownSites.end(), std::string(name)) == g_cfg.knownSites.end()) {
            return false;
        }
        out.name = name;
        return true;
    }
    size_t siteCount() const noexcept override { return state_ == ManifestState::Verified ? g_cfg.manifestSites : 0; }

private:
    ManifestState state_ = ManifestState::NotLoaded;
};

class HookDouble final : public HookService {
public:
    HookStatus install(const HookRequest& request, HookLinkId& outId) noexcept override {
        NoFailScope scope;
        HookCall call;
        call.site = std::string(request.site);
        call.placement = request.placement;
        call.detour = request.detour;
        call.next = request.next;
        call.attachPhaseOpen = g_phaseOpen;
        call.ownerName = std::string(request.ownerName);
        events().add("hook.install " + call.site);
        if (g_cfg.installStatus != HookStatus::Ok) {
            return g_cfg.installStatus;
        }
        std::lock_guard<std::mutex> lock(g_hookMutex);
        call.id = ++nextId_;
        outId = call.id;
        g_hookCalls.push_back(call);
        return HookStatus::Ok;
    }
    HookStatus remove(HookLinkId id, std::chrono::milliseconds) noexcept override {
        events().add("hook.remove " + std::to_string(id));
        return HookStatus::Ok;
    }
    HookStatus removeOwner(OwnerToken, std::chrono::milliseconds) noexcept override { return HookStatus::Ok; }
    size_t queryChain(std::string_view, HookLinkInfo*, size_t) const noexcept override { return 0; }
    bool attachPhaseOpen() const noexcept override { return g_phaseOpen; }

private:
    HookLinkId nextId_ = 0;
};

class QueuesDouble final : public ThreadQueues {
public:
    bool isGameThread() const noexcept override { return game_.is(); }
    bool isUiThread() const noexcept override { return ui_.is(); }
    QueueStatus postToGame(const Task&) noexcept override { return QueueStatus::Accepted; }
    QueueStatus postToUi(const Task&) noexcept override { return QueueStatus::Accepted; }
    ThreadRoleLatch::Result enterCallback(ThreadRole role) noexcept override {
        const auto result = (role == ThreadRole::Game ? game_ : ui_).enter();
        events().add(std::string("queues.enter ") + (role == ThreadRole::Game ? "game" : "ui"));
        return result;
    }
    size_t drain(ThreadRole role) noexcept override {
        events().add(std::string("queues.drain ") + (role == ThreadRole::Game ? "game" : "ui"));
        return 0;
    }
    void cancelOwner(OwnerToken) noexcept override {}
    void shutdown() noexcept override {
        events().add("queues.shutdown");
        game_.reset();
        ui_.reset();
    }

private:
    ThreadRoleLatch game_;
    ThreadRoleLatch ui_;
};

class PluginHostDouble final : public PluginHost {
public:
    int32_t loadAll() noexcept override {
        events().add("plugins.loadAll");
        return g_cfg.pluginLoadStatus;
    }
    void attachEnded() noexcept override { events().add("plugins.running"); }
    void unloadAll() noexcept override { events().add("plugins.unloadAll"); }
    size_t loadedCount() const noexcept override { return g_cfg.pluginCount; }
};

class SinkDouble final : public LifecycleSink {
public:
    void onFrame(uint64_t index) noexcept override { events().add("sink.frame " + std::to_string(index)); }
    void onUiFrame(uint64_t index) noexcept override { events().add("sink.ui " + std::to_string(index)); }
    void onGameCreate(uint32_t id) noexcept override { events().add("sink.create " + std::to_string(id)); }
    void onGameDestroy(uint32_t id) noexcept override { events().add("sink.destroy " + std::to_string(id)); }
    void onShutdown() noexcept override { events().add("sink.shutdown"); }
};

class GameEventDouble final : public GameEventSink {
public:
    void onOverlayFrame() noexcept override { events().add("game overlay"); }
    bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
        events().add("game press " + std::to_string(virtualKey) + (down ? " down" : " up"));
        return down;
    }
    bool onUiMessage(void*) noexcept override {
        events().add("game message");
        return true;
    }
    bool onItemGridEvent(const ol_item_grid_event& event) noexcept override {
        events().add("game item " + std::to_string(event.cellX));
        return true;
    }
    void onPluginPacket(uint32_t client, const uint8_t*, size_t size) noexcept override {
        events().add("game packet " + std::to_string(client) + " " + std::to_string(size));
    }
};

ManifestDouble* g_manifest = nullptr;
HookDouble* g_hooks = nullptr;
QueuesDouble* g_queuesImpl = nullptr;
PluginHostDouble* g_plugins = nullptr;
SinkDouble* g_sink = nullptr;
GameEventDouble* g_gameEvents = nullptr;

int32_t composeStep(int lane, const char* name) {
    events().add(std::string("compose ") + name);
    return g_cfg.failComposeAt == lane ? OL_ERR_INTERNAL : OL_OK;
}
int32_t linkStep(int lane, const char* name) {
    events().add(std::string("link ") + name);
    return g_cfg.failLinkAt == lane ? OL_ERR_INTERNAL : OL_OK;
}

} // namespace

DoubleConfig& cfg() { return g_cfg; }
std::vector<HookCall>& hookCalls() { return g_hookCalls; }
void resetDoubles() {
    g_cfg = DoubleConfig{};
    g_hookCalls.clear();
    g_phaseOpen = false;
    events().clear();
}
HostServices* capturedServices() { return g_services; }
LifecycleHub* capturedHub() { return g_hub; }
Registry* capturedRegistry() { return g_registry; }
const AttachSnapshot* capturedSnapshot() { return g_snapshot; }
ThreadQueues* capturedQueues() { return g_queues; }
void setAttachPhaseOpen(bool open) { g_phaseOpen = open; }

} // namespace contract

namespace openloader::compose {

using namespace contract;
using namespace openloader::internal;

int32_t composeRuntime(ComposeContext& context) noexcept {
    NoFailScope scope;
    if (composeStep(1, "runtime") != OL_OK) {
        return OL_ERR_INTERNAL;
    }
    g_registry = &context.registry;
    g_snapshot = &context.attach;
    g_manifest = new ManifestDouble;
    g_hooks = new HookDouble;
    g_queuesImpl = new QueuesDouble;
    g_sink = new SinkDouble;
    context.registry.publishAs<ManifestStore>(*g_manifest);
    context.registry.publishAs<HookService>(*g_hooks);
    context.registry.publishAs<ThreadQueues>(*g_queuesImpl);
    return OL_OK;
}
void decomposeRuntime(ComposeContext& context) noexcept {
    events().add("decompose runtime");
    context.registry.withdraw(ComponentId::ThreadQueues);
    context.registry.withdraw(ComponentId::HookService);
    context.registry.withdraw(ComponentId::ManifestStore);
    delete g_manifest; delete g_hooks; delete g_queuesImpl; delete g_sink;
    g_manifest = nullptr; g_hooks = nullptr; g_queuesImpl = nullptr; g_sink = nullptr;
}
int32_t linkRuntime(ComposeContext& context) noexcept {
    NoFailScope scope;
    if (linkStep(1, "runtime") != OL_OK) {
        return OL_ERR_INTERNAL;
    }
    g_services = context.registry.findAs<HostServices>();
    g_hub = context.registry.findAs<LifecycleHub>();
    g_queues = context.registry.findAs<ThreadQueues>();
    return g_hub != nullptr && g_hub->addSink(*g_sink) ? OL_OK : OL_ERR_INTERNAL;
}
void unlinkRuntime(ComposeContext& context) noexcept {
    events().add("unlink runtime");
    if (auto* hub = context.registry.findAs<LifecycleHub>()) {
        hub->removeSink(*g_sink);
    }
}
int32_t composeHost(ComposeContext& context) noexcept {
    NoFailScope scope;
    if (composeStep(2, "host") != OL_OK) {
        return OL_ERR_INTERNAL;
    }
    g_plugins = new PluginHostDouble;
    context.registry.publishAs<PluginHost>(*g_plugins);
    g_gameEvents = new GameEventDouble;
    context.registry.publishAs<GameEventSink>(*g_gameEvents);
    return OL_OK;
}
void decomposeHost(ComposeContext& context) noexcept {
    events().add("decompose host");
    context.registry.withdraw(ComponentId::PluginHost);
    delete g_plugins;
    g_plugins = nullptr;
    context.registry.withdraw(ComponentId::GameEvents);
    delete g_gameEvents;
    g_gameEvents = nullptr;
}
int32_t linkHost(ComposeContext&) noexcept { return linkStep(2, "host"); }
void unlinkHost(ComposeContext&) noexcept { events().add("unlink host"); }
int32_t composeCompat(ComposeContext&) noexcept { return composeStep(3, "compat"); }
void decomposeCompat(ComposeContext&) noexcept { events().add("decompose compat"); }
int32_t linkCompat(ComposeContext&) noexcept { return linkStep(3, "compat"); }
void unlinkCompat(ComposeContext&) noexcept { events().add("unlink compat"); }

} // namespace openloader::compose

