#pragma once

#include <openloader_internal/hook_service.h>
#include <openloader_internal/registry.h>

#include <atomic>

namespace openloader::boot {

// The host's service table behind internal::HostServices. Every call is safe whether or not the host
// supplied the service. close() waits for calls in flight and makes every later call a no-op, so the
// core makes no host-service call after ol_host_detach returns.
class HostServicesImpl final : public internal::HostServices {
public:
    HostServicesImpl(const internal::AttachSnapshot& snapshot, const ol_host_services& hostCopy) noexcept
        : snapshot_(snapshot), services_(hostCopy) {}

    void setMinLogLevel(int32_t level) noexcept { minLevel_.store(level, std::memory_order_relaxed); }
    void close() noexcept;

    [[nodiscard]] const internal::AttachSnapshot& attach() const noexcept override { return snapshot_; }
    [[nodiscard]] bool hasLogSink() const noexcept override { return services_.logSink != nullptr; }
    [[nodiscard]] bool hasPostToGameThread() const noexcept override { return services_.postToGameThread != nullptr; }
    [[nodiscard]] bool hasVfsRead() const noexcept override { return services_.vfsRead != nullptr; }
    [[nodiscard]] bool hasGameSymbols() const noexcept override { return services_.resolveGameSymbol != nullptr; }
    [[nodiscard]] const ol_render_audio_backend* renderAudio() const noexcept override { return services_.renderAudio; }
    [[nodiscard]] const ol_ui_ext_backend* uiExt() const noexcept override { return services_.uiExt; }
    [[nodiscard]] void* hostUserData() const noexcept override { return services_.userData; }

    void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override;
    int32_t postToGameThread(ol_task_fn task, void* taskContext) noexcept override;
    int32_t vfsRead(const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead) noexcept override;
    int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override;

private:
    const internal::AttachSnapshot& snapshot_;
    ol_host_services services_;
    std::atomic<int32_t> minLevel_{OL_LOG_INFO};
    internal::InFlightGate gate_;
};

} // namespace openloader::boot
