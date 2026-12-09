#pragma once

// Stage-1 init of one attach session: loader settings, the host-service wrapper, the log-line contract
// [SP-06], attach-time links, the ready signal [SP-01] and no_dialogs [SP-04].

#include <openloader_boot/attach_hooks.hpp>
#include <openloader_boot/host_services.hpp>
#include <openloader_boot/settings.hpp>
#include <openloader_guards/guard_lane.hpp>
#include <openloader_internal/plugin_host.h>

#include <atomic>
#include <memory>
#include <string>

namespace openloader::boot {

class BootLane {
public:
    BootLane(const internal::AttachSnapshot& snapshot, const ol_host_services& hostServices);
    ~BootLane();
    BootLane(const BootLane&) = delete;
    BootLane& operator=(const BootLane&) = delete;

    [[nodiscard]] HostServicesImpl& services() noexcept { return services_; }
    [[nodiscard]] const Settings& settings() const noexcept { return settings_; }

    // Compose step: loads OpenLoader.toml and the environment, writes OL-BOOT / OL-CONFIG / OL-NO-DIALOGS.
    [[nodiscard]] int32_t stage1() noexcept;
    // Link step: resolves ManifestStore and HookService, registers the diagnostic probes with the hub.
    [[nodiscard]] bool link(internal::Registry& registry) noexcept;
    void unlink() noexcept;

    // Attach steps 4..7. Each is safe to call when its prerequisite failed.
    void afterManifestLoad(internal::ManifestState state) noexcept;
    void installAttachHooks() noexcept;
    void signalReady(size_t plugins) noexcept;
    // Detach step 3 and attach rollback.
    void removeAttachHooks() noexcept;
    void logDetached(uint32_t hooksRemoved) noexcept;
    void removeReadyFile() noexcept;

    [[nodiscard]] bool readySignalled() const noexcept { return ready_.load(std::memory_order_acquire); }
    [[nodiscard]] uint32_t attachHooksInstalled() const noexcept { return hooks_.installed(); }
    [[nodiscard]] uint32_t guardsInstalled() const noexcept { return guards_.installed(); }

private:
    class ProbeSink;

    const internal::AttachSnapshot& snapshot_;
    HostServicesImpl services_;
    Settings settings_;
    AttachHooks hooks_;
    guards::GuardLane guards_;
    internal::Registry* registry_ = nullptr;
    internal::ManifestStore* manifest_ = nullptr;
    internal::HookService* hookService_ = nullptr;
    internal::LifecycleHub* hub_ = nullptr;
    std::unique_ptr<ProbeSink> probes_;
    std::atomic<bool> ready_{false};
    bool readyFileWritten_ = false;
};

} // namespace openloader::boot
