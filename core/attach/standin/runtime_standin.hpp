#pragma once

// STAND-IN lanes (OPENLOADER_ATTACH_STANDIN): small, real implementations of the Runtime lane's
// ManifestStore / HookService / ThreadQueues and a Host lane without plugins, so OpenLoaderCore.dll
// attaches to the fakehost on the M-L1 branch alone. M-MERGE links the real M-L2 / M-L3 / M-L7 lanes
// instead and deletes this directory. The stand-in HookService orders links by install order and
// supports Before and Replace links of priority 0 only; it does not track calls in flight.

#include <openloader_internal/hook_service.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/thread_queue.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::attach::standin {

struct AttachPhase {
    std::atomic<bool> open{false};
};

class ManifestStoreStandin final : public internal::ManifestStore {
public:
    ManifestStoreStandin(internal::HostServices& services, internal::Registry& registry, AttachPhase& phase) noexcept
        : services_(services), registry_(registry), phase_(phase) {}

    internal::ManifestState load(const internal::AttachSnapshot& attach) noexcept override;
    [[nodiscard]] internal::ManifestState state() const noexcept override { return state_; }
    [[nodiscard]] internal::ImageIdentity identity() const noexcept override;
    [[nodiscard]] bool findSite(std::string_view name, internal::SiteInfo& out) const noexcept override;
    [[nodiscard]] size_t siteCount() const noexcept override { return state_ == internal::ManifestState::Verified ? sites_.size() : 0; }

private:
    struct Site {
        std::string name;
        std::string section;
        internal::ImageSide side = internal::ImageSide::Client;
        internal::SiteKind kind = internal::SiteKind::Function;
        uint32_t rva = 0;
        uint32_t length = 0;
        std::string mask;
        std::string sha256;
    };
    struct Section {
        std::string name;
        std::string imageKey;
        std::string imageSha256;
        std::vector<Site> sites;
    };

    bool loadSections(const internal::AttachSnapshot& attach, std::vector<Section>& sections);
    bool parseSection(const std::string& text, Section& section);
    bool verify(const internal::AttachSnapshot& attach, const std::vector<Section>& sections);
    void error(const Section* section, const Site* site, const char* reason, const std::string& detail = {});
    internal::ManifestState finish(bool ok, const char* detail);

    internal::HostServices& services_;
    internal::Registry& registry_;
    AttachPhase& phase_;
    internal::ManifestState state_ = internal::ManifestState::NotLoaded;
    std::vector<Site> sites_;
    std::string imageKey_;
    std::string imageHash_;
    bool hashPinned_ = false;
    uintptr_t moduleBase_ = 0;
};

class HookServiceStandin final : public internal::HookService {
public:
    HookServiceStandin(internal::ManifestStore& manifest, internal::Registry& registry, AttachPhase& phase) noexcept
        : manifest_(manifest), registry_(registry), phase_(phase) {}

    internal::HookStatus install(const internal::HookRequest& request, internal::HookLinkId& outId) noexcept override;
    internal::HookStatus remove(internal::HookLinkId id, std::chrono::milliseconds budget) noexcept override;
    internal::HookStatus removeOwner(internal::OwnerToken owner, std::chrono::milliseconds budget) noexcept override;
    size_t queryChain(std::string_view site, internal::HookLinkInfo* out, size_t capacity) const noexcept override;
    [[nodiscard]] bool attachPhaseOpen() const noexcept override { return phase_.open.load(std::memory_order_acquire); }

    void removeAll() noexcept;

private:
    struct Link {
        internal::HookLinkId id = 0;
        uint64_t engineLink = 0;
        void* target = nullptr;
        std::string site;
        internal::OwnerToken owner = internal::kCoreOwner;
        std::string ownerName;
        internal::HookPlacement placement = internal::HookPlacement::Before;
    };

    internal::ManifestStore& manifest_;
    internal::Registry& registry_;
    AttachPhase& phase_;
    mutable std::mutex mutex_;
    std::vector<Link> links_;
    internal::HookLinkId nextId_ = 1;
};

class ThreadQueuesStandin final : public internal::ThreadQueues {
public:
    explicit ThreadQueuesStandin(internal::HostServices& services) noexcept : services_(services) {}

    [[nodiscard]] bool isGameThread() const noexcept override { return game_.is(); }
    [[nodiscard]] bool isUiThread() const noexcept override { return ui_.is(); }
    internal::QueueStatus postToGame(const internal::Task& task) noexcept override;
    internal::QueueStatus postToUi(const internal::Task& task) noexcept override;
    internal::ThreadRoleLatch::Result enterCallback(internal::ThreadRole role) noexcept override;
    size_t drain(internal::ThreadRole role) noexcept override;
    void cancelOwner(internal::OwnerToken owner) noexcept override;
    void shutdown() noexcept override;

private:
    std::vector<internal::Task>& queue(internal::ThreadRole role) noexcept {
        return role == internal::ThreadRole::Game ? gameQueue_ : uiQueue_;
    }
    internal::QueueStatus post(internal::ThreadRole role, const internal::Task& task) noexcept;
    static void OL_CALL drainFromHost(void* self) noexcept;

    internal::HostServices& services_;
    internal::ThreadRoleLatch game_;
    internal::ThreadRoleLatch ui_;
    std::mutex mutex_;
    std::vector<internal::Task> gameQueue_;
    std::vector<internal::Task> uiQueue_;
    bool shuttingDown_ = false;
};

class NullPluginHost final : public internal::PluginHost {
public:
    int32_t loadAll() noexcept override { return OL_OK; }
    void unloadAll() noexcept override {}
    [[nodiscard]] size_t loadedCount() const noexcept override { return 0; }
};

// Closes the attach phase when the host starts calling back (the game has started).
class PhaseCloser final : public internal::LifecycleSink {
public:
    explicit PhaseCloser(AttachPhase& phase) noexcept : phase_(phase) {}
    void onFrame(uint64_t) noexcept override { phase_.open.store(false, std::memory_order_release); }
    void onUiFrame(uint64_t) noexcept override { phase_.open.store(false, std::memory_order_release); }
    void onGameCreate(uint32_t) noexcept override { phase_.open.store(false, std::memory_order_release); }

private:
    AttachPhase& phase_;
};

} // namespace openloader::attach::standin
