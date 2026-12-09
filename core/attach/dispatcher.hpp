#pragma once

// The callback dispatcher behind ol_core_callbacks and the LifecycleHub (plugin_host.h): latches the game
// and UI threads, drains the task queues, fans every host callback out to the registered sinks.

#include <openloader_internal/plugin_host.h>
#include <openloader_internal/thread_queue.h>

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace openloader::attach {

class CallbackDispatcher final : public internal::LifecycleHub {
public:
    CallbackDispatcher(internal::HostServices& services, internal::Registry& registry) noexcept
        : services_(services), registry_(registry) {}

    void bindQueues(internal::ThreadQueues* queues) noexcept { queues_ = queues; }

    bool addSink(internal::LifecycleSink& sink) noexcept override;
    void removeSink(internal::LifecycleSink& sink) noexcept override;
    [[nodiscard]] bool shutdownRequested() const noexcept override { return shutdownStarted_.load(std::memory_order_acquire); }

    void frame(uint64_t frameIndex) noexcept;
    void uiFrame(uint64_t frameIndex) noexcept;
    void gameCreate(uint32_t sessionId) noexcept;
    void gameDestroy(uint32_t sessionId) noexcept;
    // Once per session: the host's onShutdown, else detach step 1.
    void shutdown() noexcept;

private:
    template <class Fn>
    void fanOut(Fn&& call) noexcept;
    bool enter(internal::ThreadRole role) noexcept;
    void applyDeferredRemovals() noexcept;

    internal::HostServices& services_;
    internal::Registry& registry_;
    internal::ThreadQueues* queues_ = nullptr;

    std::shared_mutex sinksMutex_;
    std::vector<internal::LifecycleSink*> sinks_;
    std::mutex deferredMutex_;
    std::vector<internal::LifecycleSink*> deferredRemovals_;

    std::atomic<bool> shutdownStarted_{false};
    std::atomic<bool> gameViolationLogged_{false};
    std::atomic<bool> uiViolationLogged_{false};
};

} // namespace openloader::attach
