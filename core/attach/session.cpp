#include "session.hpp"

#include <openloader_boot/log_lines.hpp>
#include <openloader_boot/stats.hpp>
#include <openloader_internal/attach_contract.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/thread_queue.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

namespace openloader::attach {

namespace {

std::mutex g_lifecycleMutex;
std::unique_ptr<Session> g_owner;
std::atomic<Session*> g_active{nullptr};
std::atomic<CallbackDispatcher*> g_dispatcher{nullptr};
std::atomic<internal::GameEventSink*> g_gameEvents{nullptr};
std::atomic<internal::PluginHost*> g_pluginHost{nullptr};
std::atomic<uint32_t> g_townQueryActive{0};

void drainTownQueries() noexcept {
    while (g_townQueryActive.load(std::memory_order_seq_cst) != 0) {
        std::this_thread::yield();
    }
}

[[nodiscard]] internal::GameEventSink* gameEvents() noexcept {
    return g_gameEvents.load(std::memory_order_acquire);
}

void OL_CALL onFrame(uint64_t frameIndex) noexcept {
    if (CallbackDispatcher* dispatcher = g_dispatcher.load(std::memory_order_acquire)) dispatcher->frame(frameIndex);
}
void OL_CALL onUiFrame(uint64_t frameIndex) noexcept {
    if (CallbackDispatcher* dispatcher = g_dispatcher.load(std::memory_order_acquire)) dispatcher->uiFrame(frameIndex);
}
void OL_CALL onGameCreate(uint32_t sessionId) noexcept {
    if (CallbackDispatcher* dispatcher = g_dispatcher.load(std::memory_order_acquire)) dispatcher->gameCreate(sessionId);
}
void OL_CALL onGameDestroy(uint32_t sessionId) noexcept {
    if (CallbackDispatcher* dispatcher = g_dispatcher.load(std::memory_order_acquire)) dispatcher->gameDestroy(sessionId);
}
void OL_CALL onShutdown() noexcept {
    if (CallbackDispatcher* dispatcher = g_dispatcher.load(std::memory_order_acquire)) dispatcher->shutdown();
}
void OL_CALL onOverlayFrame() noexcept {
    if (internal::GameEventSink* events = gameEvents()) events->onOverlayFrame();
}
int32_t OL_CALL onKeyEvent(uint32_t virtualKey, uint32_t down) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onKeyEvent(virtualKey, down != 0) ? 1 : 0;
}
int32_t OL_CALL onUiMessage(void* nativeMessage) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && nativeMessage != nullptr && events->onUiMessage(nativeMessage) ? 1 : 0;
}
int32_t OL_CALL onItemGridEvent(const ol_item_grid_event* event) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && event != nullptr && event->structSize >= OL_ITEM_GRID_EVENT_V1_SIZE &&
                   events->onItemGridEvent(*event)
               ? 1
               : 0;
}
void OL_CALL onPluginPacket(uint32_t clientId, const uint8_t* packet, size_t size) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events != nullptr && packet != nullptr && size != 0) events->onPluginPacket(clientId, packet, size);
}
void* OL_CALL onSavedPageLoadBegin(void* game, void* player) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onSavedPageLoadBegin(game, player) : nullptr;
}
int32_t OL_CALL onSavedPagePlace(void* token, void* game, void* player, void** item, void** parentSlot) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onSavedPagePlace(token, game, player, item, parentSlot) : 0;
}
int32_t OL_CALL onSavedPageLoadEnd(void* token, int32_t loadSucceeded) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onSavedPageLoadEnd(token, loadSucceeded) : 0;
}
int32_t OL_CALL onNativePageGridDimensions(uint32_t* width, uint32_t* height) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && width != nullptr && height != nullptr ? events->onNativePageGridDimensions(width, height) : 0;
}
int32_t OL_CALL readPluginResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
                                   size_t* outBytesRead) noexcept {
    if (outBytesRead == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    *outBytesRead = 0;
    if (virtualPath == nullptr || (buffer == nullptr && bufferCapacity != 0)) {
        return OL_ERR_INVALID_ARG;
    }
    internal::PluginHost* host = g_pluginHost.load(std::memory_order_acquire);
    if (host == nullptr) {
        return OL_ERR_UNAVAILABLE;
    }
    return host->readPluginResource(virtualPath, buffer, bufferCapacity, outBytesRead);
}
bool OL_CALL onCheckInventoryPage(intptr_t owner) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onCheckInventoryPage(owner);
}
void OL_CALL onDispatchMonsterDeath(const void* eventData, uint32_t eventSize) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events != nullptr && eventData != nullptr && eventSize != 0) {
        events->onDispatchMonsterDeath(eventData, eventSize);
    }
}
uint32_t OL_CALL onInventoryResolvePage(uint64_t ownerToken, uint64_t page, ol_resolved_page* out) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && out != nullptr ? events->onInventoryResolvePage(ownerToken, page, out)
                                               : internal::GameEventSink::kInventoryResultUnavailable;
}
uint32_t OL_CALL onInventoryLocalPageMove(uint64_t ownerToken, uint64_t page, uint32_t kind, uint32_t x, uint32_t y) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onInventoryLocalPageMove(ownerToken, page, kind, x, y)
                             : internal::GameEventSink::kInventoryResultUnavailable;
}
uint32_t OL_CALL onInventoryMovePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onInventoryMovePageToStock(ownerToken, page, x, y)
                             : internal::GameEventSink::kInventoryResultUnavailable;
}
uint32_t OL_CALL onInventoryMoveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onInventoryMoveStockToPage(ownerToken, page, x, y)
                             : internal::GameEventSink::kInventoryResultUnavailable;
}
bool OL_CALL onInventoryAcquirePageUse(ol_page_use* out) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && out != nullptr && events->onInventoryAcquirePageUse(out);
}
void OL_CALL onInventoryReleasePageUse(const ol_page_use* use) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events != nullptr && use != nullptr) {
        events->onInventoryReleasePageUse(use);
    }
}
bool OL_CALL onInventoryPageUseValid(const ol_page_use* use) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && use != nullptr && events->onInventoryPageUseValid(use);
}
bool OL_CALL onInventoryPageCellOf(void* item, const ol_page_use* use, int32_t* outX, int32_t* outY) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && use != nullptr && outX != nullptr && outY != nullptr &&
           events->onInventoryPageCellOf(item, use, outX, outY);
}
bool OL_CALL onInventoryPageSnapshot(void* inventory, const ol_page_use* use, void** outItems, uint32_t capacity,
                                     uint32_t* outCount) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && use != nullptr && outCount != nullptr && (outItems != nullptr || capacity == 0) &&
           events->onInventoryPageSnapshot(inventory, use, outItems, capacity, outCount);
}
bool OL_CALL onInventoryPageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && (items != nullptr || count == 0) &&
           events->onInventoryPageSnapshotConsistent(inventory, items, count);
}
bool OL_CALL onInventoryCharmContainerActive(uint8_t page) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events == nullptr) {
        return page == 0;
    }
    const int32_t result = events->onInventoryCharmContainerActive(page);
    return result < 0 ? (page == 0) : (result != 0);
}
uint32_t OL_CALL onInventoryInactiveCharmTint() noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onInventoryInactiveCharmTint()
                             : internal::GameEventSink::kInactiveCharmTintDefault;
}
uint32_t OL_CALL onInventoryEvaluateItemPolicy(uint64_t page, void* item, uint32_t reason, uint32_t* outDecision) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && outDecision != nullptr ? events->onInventoryEvaluateItemPolicy(page, item, reason, outDecision)
                                                       : internal::GameEventSink::kInventoryResultUnavailable;
}
uint32_t OL_CALL onPanelClassifyGridWidget(void* grid, ol_grid_claim* out) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events == nullptr) {
        if (out != nullptr) {
            *out = {};
        }
        return internal::GameEventSink::kGridClassNative;
    }
    return events->onPanelClassifyGridWidget(grid, out);
}
uint32_t OL_CALL onPanelApplyPageGrid(void* grid, const ol_resolved_page* page) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && page != nullptr ? events->onPanelApplyPageGrid(grid, page)
                                                : internal::GameEventSink::kApplyPageGridUnavailable;
}
bool OL_CALL onPanelGridAcceptsPage(void* grid, const ol_resolved_page* page) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && page != nullptr && events->onPanelGridAcceptsPage(grid, page);
}
bool OL_CALL onPanelPlayerPageOpenWithStockInventory() noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onPanelPlayerPageOpenWithStockInventory();
}
bool OL_CALL onSharedEventRunItemTooltipListeners(void* item, ol_item_tooltip_contribution_visitor_fn visitor,
                                                  void* userData) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && visitor != nullptr &&
           events->onSharedEventRunItemTooltipListeners(item, visitor, userData);
}
uint8_t OL_CALL onPanelVisitChildLayouts(void* /*userData*/, uint32_t stockPanel, uint8_t controllerLayout,
                                         ol_panel_child_layout_visitor_fn visitor, void* visitorUserData) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && visitor != nullptr &&
                   events->onPanelVisitChildLayouts(stockPanel, controllerLayout != 0, visitor, visitorUserData)
               ? 1u
               : 0u;
}
uint8_t OL_CALL onPanelVisitControllerRoutes(void* /*userData*/, uint8_t clearDirty,
                                             ol_panel_controller_route_visitor_fn visitor,
                                             void* visitorUserData) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr &&
                   events->onPanelVisitControllerRoutes(clearDirty != 0, visitor, visitorUserData)
               ? 1u
               : 0u;
}
uint8_t OL_CALL onPanelSetControllerRouteActive(void* /*userData*/, uint8_t active) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onPanelSetControllerRouteActive(active != 0) ? 1u : 0u;
}
uint8_t OL_CALL tcpenvDeliverClientManifest(void* /*userData*/) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onTcpEnvDeliverClientManifest() ? 1u : 0u;
}
int32_t OL_CALL tcpenvClassifyOutgoing(void* /*userData*/, const uint8_t* packet, uint32_t size) noexcept {
    internal::GameEventSink* events = gameEvents();
    int32_t verdict = OL_TCPENV_OUT_FORWARD;
    return events != nullptr && events->onTcpEnvClassifyOutgoing(packet, size, &verdict) ? verdict
                                                                                         : OL_TCPENV_OUT_NO_SESSION;
}
uint8_t OL_CALL tcpenvAdmit(void* /*userData*/, uint32_t clientId) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onTcpEnvAdmit(clientId) ? 1u : 0u;
}
uint8_t OL_CALL tcpenvIsAdmitted(void* /*userData*/, uint32_t clientId) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onTcpEnvIsAdmitted(clientId) ? 1u : 0u;
}
void OL_CALL tcpenvForgetClient(void* /*userData*/, uint32_t clientId) noexcept {
    if (internal::GameEventSink* events = gameEvents()) {
        events->onTcpEnvForgetClient(clientId);
    }
}
void OL_CALL tcpenvReset(void* /*userData*/) noexcept {
    if (internal::GameEventSink* events = gameEvents()) {
        events->onTcpEnvReset();
    }
}
uint8_t OL_CALL isCustomTownLevel(uint32_t levelId) noexcept {
    struct Scope {
        Scope() noexcept { g_townQueryActive.fetch_add(1, std::memory_order_seq_cst); }
        ~Scope() noexcept { g_townQueryActive.fetch_sub(1, std::memory_order_release); }
    } scope;
    internal::PluginHost* host = g_pluginHost.load(std::memory_order_seq_cst);
    return host != nullptr && host->isCustomTownLevel(levelId) ? 1u : 0u;
}
uint32_t OL_CALL onKeybindEnumActions(void* /*userData*/, ol_keybind_action_visitor_fn visitor,
                                      void* visitorUserData) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onKeybindEnumActions(visitor, visitorUserData) : 0u;
}
uint8_t OL_CALL onKeybindAssign(void* /*userData*/, int32_t actionId, int32_t slot, uint32_t encodedKey,
                                const char** errOut) noexcept {
    internal::GameEventSink* events = gameEvents();
    if (events == nullptr) {
        if (errOut != nullptr) {
            *errOut = nullptr;
        }
        return 0u;
    }
    return events->onKeybindAssign(actionId, slot, encodedKey, errOut) ? 1u : 0u;
}
uint8_t OL_CALL onKeybindClear(void* /*userData*/, int32_t actionId, int32_t slot) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onKeybindClear(actionId, slot) ? 1u : 0u;
}
const char* OL_CALL onKeybindActionName(void* /*userData*/, int32_t actionId) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onKeybindActionName(actionId) : nullptr;
}
const char* OL_CALL onKeybindKeyText(void* /*userData*/, int32_t actionId, int32_t slot) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr ? events->onKeybindKeyText(actionId, slot) : nullptr;
}
uint8_t OL_CALL onKeybindIsBound(void* /*userData*/, int32_t actionId, int32_t slot) noexcept {
    internal::GameEventSink* events = gameEvents();
    return events != nullptr && events->onKeybindIsBound(actionId, slot) ? 1u : 0u;
}
void OL_CALL onKeybindPanelEvent(void* /*userData*/, uint32_t eventKind, uint32_t arg) noexcept {
    if (internal::GameEventSink* events = gameEvents()) {
        events->onKeybindPanelEvent(eventKind, arg);
    }
}

} // namespace

Session::Session(const ol_host_attach_info& info, const ol_host_services& services)
    : imageKey(internal::cstrView(info.imageKey)),
      imageHash(internal::cstrView(info.imageHash)),
      manifestPath(internal::cstrView(info.manifestPath)),
      configPath(internal::cstrView(info.configPath)),
      pluginDir(internal::cstrView(info.pluginDir)),
      hostServices(internal::snapshotServices(services)) {
    snapshot.interfaceVersion = info.interfaceVersion;
    snapshot.hostInfoSize = info.structSize;
    snapshot.hostServicesSize = services.structSize;
    snapshot.moduleBase = reinterpret_cast<uintptr_t>(info.moduleBase);
    snapshot.moduleSize = info.moduleSize;
    snapshot.imageKey = imageKey;
    snapshot.imageHash = imageHash;
    snapshot.manifestPath = manifestPath;
    const internal::ManifestBufferInput manifest = internal::manifestBufferInput(info);
    manifestBufferStorage.reserve(manifest.count);
    for (uint32_t i = 0; i < manifest.count; ++i) {
        const ol_host_manifest_buffer& entry = manifest.buffers[i];
        manifestBufferStorage.emplace_back(entry.name, std::string(std::string_view(entry.bytes, entry.byteLength)));
    }
    for (const auto& [name, bytes] : manifestBufferStorage) {
        manifestBuffers.push_back({name, bytes});
    }
    snapshot.manifestBuffers = manifestBuffers;
    snapshot.configPath = configPath;
    snapshot.pluginDir = pluginDir;
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, gameVersion)) {
        gameVersion_ = internal::cstrView(info.gameVersion);
    }
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, gameBuild)) {
        gameBuild_ = internal::cstrView(info.gameBuild);
    }
    snapshot.gameVersion = gameVersion_.empty() ? nullptr : gameVersion_.c_str();
    snapshot.gameBuild = gameBuild_.empty() ? nullptr : gameBuild_.c_str();
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, dataBuildNumber)) {
        snapshot.dataBuildNumber = info.dataBuildNumber;
    }
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, launchPlatform)) {
        snapshot.launchPlatform = info.launchPlatform;
    }
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, runtimeFlags)) {
        snapshot.runtimeFlags = info.runtimeFlags;
    }
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, sessionPolicy) && info.sessionPolicy != nullptr) {
        const ol_session_policy& policy = *info.sessionPolicy;
        snapshot.hasSessionPolicy = true;
        snapshot.sessionPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
        snapshot.sessionPolicy.sessionMode = policy.sessionMode;
        snapshot.sessionPolicy.allowDevTools = policy.allowDevTools;
        snapshot.sessionPolicy.serverManaged = policy.serverManaged;
        snapshot.sessionPolicy.reserved[0] = 0;
        snapshot.sessionPolicy.reserved[1] = 0;
        snapshot.sessionPolicy.policyFlags =
            policy.allowDevTools != 0 ? (policy.policyFlags & OL_POLICY_ALLOW_ALL_DEV) : 0u;
    } else {
        snapshot.hasSessionPolicy = false;
        snapshot.sessionPolicy = {};
    }
}

Session* activeSession() noexcept {
    return g_active.load(std::memory_order_acquire);
}

int32_t Session::start(ol_core_callbacks& outCallbacks) noexcept {
    using internal::Availability;
    using internal::Capability;
    try {
        boot::sessionStats().reset();
        const auto supplied = [this](Capability capability, bool present, const char* detail) {
            registry.setCapability(capability, present ? Availability::Available : Availability::NotSupplied, detail);
        };
        supplied(Capability::HostLog, hostServices.logSink != nullptr, "host log sink");
        supplied(Capability::HostPostToGameThread, hostServices.postToGameThread != nullptr, "host game-thread post");
        supplied(Capability::HostVfsRead, hostServices.vfsRead != nullptr, "host virtual file system");
        supplied(Capability::HostGameSymbols, hostServices.resolveGameSymbol != nullptr, "host game symbols");
        supplied(Capability::ImageHash, !imageHash.empty(), "host image hash");

        compose::ComposeContext ctx = context();
        const auto fail = [this](const char* phase, const char* lane) noexcept {
            if (boot != nullptr) {
                try {
                    const boot::lines::Line line = std::move(boot::lines::Line(boot::lines::kAttachFailed).kv("status", static_cast<int32_t>(OL_ERR_INTERNAL)).kv("step", phase).kv("lane", lane));
                    boot->services().log(OL_LOG_ERROR, boot::lines::kSubsystemAttach, line.c_str());
                } catch (...) {
                }
            }
            rollback();
            return static_cast<int32_t>(OL_ERR_INTERNAL);
        };

        for (const compose::ComposeStep& step : compose::kComposeOrder) {
            if (step.compose(ctx) != OL_OK) {
                return fail("compose", step.name);
            }
            ++composed_;
        }
        for (const compose::ComposeStep& step : compose::kComposeOrder) {
            if (step.link(ctx) != OL_OK) {
                return fail("link", step.name);
            }
            ++linked_;
        }

        auto* manifest = registry.findAs<internal::ManifestStore>();
        if (manifest == nullptr) {
            return fail("manifest", "runtime");
        }
        boot->afterManifestLoad(manifest->load(snapshot));
        boot->installAttachHooks();

        size_t plugins = 0;
        if (auto* host = registry.findAs<internal::PluginHost>()) {
            if (host->loadAll() != OL_OK) {
                return fail("plugins", "host");
            }
            pluginsLoaded_ = true;
            plugins = host->loadedCount();
        }
        boot->signalReady(plugins);
        if (auto* host = registry.findAs<internal::PluginHost>()) {
            host->attachEnded();
        }

        internal::writeCallbacks(outCallbacks, coreCallbacks());
        g_dispatcher.store(dispatcher.get(), std::memory_order_release);
        g_gameEvents.store(registry.findAs<internal::GameEventSink>(), std::memory_order_release);
        g_pluginHost.store(registry.findAs<internal::PluginHost>(), std::memory_order_release);
        boot::sessionStats().attached.store(1);
        return OL_OK;
    } catch (...) {
        rollback();
        return OL_ERR_INTERNAL;
    }
}

void Session::rollback() noexcept {
    g_dispatcher.store(nullptr, std::memory_order_release);
    g_gameEvents.store(nullptr, std::memory_order_release);
    g_pluginHost.store(nullptr, std::memory_order_seq_cst);
    drainTownQueries();
    boot::sessionStats().attached.store(0);
    try {
        if (auto* host = registry.findAs<internal::PluginHost>(); host != nullptr && pluginsLoaded_) {
            host->unloadAll();
        }
        pluginsLoaded_ = false;
        if (auto* queues = registry.findAs<internal::ThreadQueues>()) {
            queues->shutdown();
        }
        if (boot != nullptr) {
            boot->removeAttachHooks();
            boot->removeReadyFile();
        }
    } catch (...) {
    }
    compose::ComposeContext ctx = context();
    for (size_t i = linked_; i > 0; --i) {
        compose::kComposeOrder[i - 1].unlink(ctx);
    }
    linked_ = 0;
    for (size_t i = composed_; i > 0; --i) {
        compose::kComposeOrder[i - 1].decompose(ctx);
    }
    composed_ = 0;
}

int32_t Session::stop() noexcept {
    g_dispatcher.store(nullptr, std::memory_order_release);
    g_gameEvents.store(nullptr, std::memory_order_release);
    g_pluginHost.store(nullptr, std::memory_order_seq_cst);
    drainTownQueries();
    int32_t status = OL_OK;
    try {
        if (dispatcher != nullptr) {
            dispatcher->shutdown();
        }
        if (auto* host = registry.findAs<internal::PluginHost>(); host != nullptr && pluginsLoaded_) {
            host->unloadAll();
        }
        pluginsLoaded_ = false;
        if (auto* queues = registry.findAs<internal::ThreadQueues>()) {
            queues->shutdown();
        }
        if (boot != nullptr) {
            const uint32_t removed = boot->attachHooksInstalled();
            boot->removeAttachHooks();
            boot->removeReadyFile();
            boot->logDetached(removed);
        }
    } catch (...) {
        status = OL_ERR_INTERNAL;
    }
    compose::ComposeContext ctx = context();
    for (size_t i = linked_; i > 0; --i) {
        compose::kComposeOrder[i - 1].unlink(ctx);
    }
    linked_ = 0;
    for (size_t i = composed_; i > 0; --i) {
        compose::kComposeOrder[i - 1].decompose(ctx);
    }
    composed_ = 0;
    boot::sessionStats().attached.store(0);
    return status;
}

ol_core_callbacks coreCallbacks() noexcept {
    ol_core_callbacks callbacks{};
    callbacks.structSize = sizeof(callbacks);
    callbacks.onFrame = &onFrame;
    callbacks.onUiFrame = &onUiFrame;
    callbacks.onGameCreate = &onGameCreate;
    callbacks.onGameDestroy = &onGameDestroy;
    callbacks.onShutdown = &onShutdown;
    callbacks.onOverlayFrame = &onOverlayFrame;
    callbacks.onKeyEvent = &onKeyEvent;
    callbacks.onUiMessage = &onUiMessage;
    callbacks.onItemGridEvent = &onItemGridEvent;
    callbacks.onPluginPacket = &onPluginPacket;
    callbacks.onSavedPageLoadBegin = &onSavedPageLoadBegin;
    callbacks.onSavedPagePlace = &onSavedPagePlace;
    callbacks.onSavedPageLoadEnd = &onSavedPageLoadEnd;
    callbacks.onNativePageGridDimensions = &onNativePageGridDimensions;
    callbacks.readPluginResource = &readPluginResource;
    callbacks.onCheckInventoryPage = &onCheckInventoryPage;
    callbacks.onDispatchMonsterDeath = &onDispatchMonsterDeath;
    callbacks.onInventoryResolvePage = &onInventoryResolvePage;
    callbacks.onInventoryLocalPageMove = &onInventoryLocalPageMove;
    callbacks.onInventoryMovePageToStock = &onInventoryMovePageToStock;
    callbacks.onInventoryMoveStockToPage = &onInventoryMoveStockToPage;
    callbacks.onInventoryAcquirePageUse = &onInventoryAcquirePageUse;
    callbacks.onInventoryReleasePageUse = &onInventoryReleasePageUse;
    callbacks.onInventoryPageUseValid = &onInventoryPageUseValid;
    callbacks.onInventoryPageCellOf = &onInventoryPageCellOf;
    callbacks.onInventoryPageSnapshot = &onInventoryPageSnapshot;
    callbacks.onInventoryPageSnapshotConsistent = &onInventoryPageSnapshotConsistent;
    callbacks.onInventoryCharmContainerActive = &onInventoryCharmContainerActive;
    callbacks.onInventoryInactiveCharmTint = &onInventoryInactiveCharmTint;
    callbacks.onInventoryEvaluateItemPolicy = &onInventoryEvaluateItemPolicy;
    callbacks.onPanelClassifyGridWidget = &onPanelClassifyGridWidget;
    callbacks.onPanelApplyPageGrid = &onPanelApplyPageGrid;
    callbacks.onPanelGridAcceptsPage = &onPanelGridAcceptsPage;
    callbacks.onPanelPlayerPageOpenWithStockInventory = &onPanelPlayerPageOpenWithStockInventory;
    callbacks.onSharedEventRunItemTooltipListeners = &onSharedEventRunItemTooltipListeners;
    callbacks.onPanelVisitChildLayouts = &onPanelVisitChildLayouts;
    callbacks.onKeybindEnumActions = &onKeybindEnumActions;
    callbacks.onKeybindAssign = &onKeybindAssign;
    callbacks.onKeybindClear = &onKeybindClear;
    callbacks.onKeybindActionName = &onKeybindActionName;
    callbacks.onKeybindKeyText = &onKeybindKeyText;
    callbacks.onKeybindIsBound = &onKeybindIsBound;
    callbacks.onKeybindPanelEvent = &onKeybindPanelEvent;
    callbacks.onPanelVisitControllerRoutes = &onPanelVisitControllerRoutes;
    callbacks.onPanelSetControllerRouteActive = &onPanelSetControllerRouteActive;
    callbacks.tcpenvDeliverClientManifest = &tcpenvDeliverClientManifest;
    callbacks.tcpenvClassifyOutgoing = &tcpenvClassifyOutgoing;
    callbacks.tcpenvAdmit = &tcpenvAdmit;
    callbacks.tcpenvIsAdmitted = &tcpenvIsAdmitted;
    callbacks.tcpenvForgetClient = &tcpenvForgetClient;
    callbacks.tcpenvReset = &tcpenvReset;
    callbacks.isCustomTownLevel = &isCustomTownLevel;
    return callbacks;
}

int32_t attachSession(const ol_host_attach_info* info, const ol_host_services* services, ol_core_callbacks* outCallbacks) noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_lifecycleMutex);
        const internal::AttachCheck check = internal::checkAttachInputs(info, services, outCallbacks);
        if (check.status != OL_OK) {
            internal::clearCallbacks(outCallbacks);
            return check.status;
        }
        if (g_owner != nullptr) {
            internal::clearCallbacks(outCallbacks);
            return OL_ERR_ALREADY_ATTACHED;
        }
        g_owner = std::make_unique<Session>(*info, *services);
        g_active.store(g_owner.get(), std::memory_order_release);
        const int32_t status = g_owner->start(*outCallbacks);
        if (status != OL_OK) {
            internal::clearCallbacks(outCallbacks);
            g_active.store(nullptr, std::memory_order_release);
            g_owner.reset();
        }
        return status;
    } catch (...) {
        g_active.store(nullptr, std::memory_order_release);
        g_owner.reset();
        internal::clearCallbacks(outCallbacks);
        return OL_ERR_INTERNAL;
    }
}

int32_t detachSession() noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_lifecycleMutex);
        if (g_owner == nullptr) {
            return OL_ERR_NOT_ATTACHED;
        }
        const int32_t status = g_owner->stop();
        g_active.store(nullptr, std::memory_order_release);
        g_owner.reset();
        return status;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

} // namespace openloader::attach
