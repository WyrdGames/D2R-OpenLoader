#include "dispatcher.hpp"

#include <openloader_boot/log_lines.hpp>
#include <openloader_boot/stats.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace openloader::attach {

namespace {

thread_local int t_fanOutDepth = 0;

} // namespace

bool CallbackDispatcher::addSink(internal::LifecycleSink& sink) noexcept {
    try {
        std::unique_lock<std::shared_mutex> lock(sinksMutex_);
        if (shutdownStarted_.load(std::memory_order_acquire) || std::find(sinks_.begin(), sinks_.end(), &sink) != sinks_.end()) {
            return false;
        }
        sinks_.push_back(&sink);
        return true;
    } catch (...) {
        return false;
    }
}

void CallbackDispatcher::removeSink(internal::LifecycleSink& sink) noexcept {
    try {
        if (t_fanOutDepth > 0) {
            // Called from inside a callback on this thread: the sink is skipped from now on, removed once the fan-out ends.
            std::lock_guard<std::mutex> lock(deferredMutex_);
            deferredRemovals_.push_back(&sink);
            return;
        }
        std::unique_lock<std::shared_mutex> lock(sinksMutex_);
        sinks_.erase(std::remove(sinks_.begin(), sinks_.end(), &sink), sinks_.end());
    } catch (...) {
    }
}

void CallbackDispatcher::applyDeferredRemovals() noexcept {
    try {
        std::vector<internal::LifecycleSink*> removals;
        {
            std::lock_guard<std::mutex> lock(deferredMutex_);
            removals.swap(deferredRemovals_);
        }
        if (removals.empty()) {
            return;
        }
        std::unique_lock<std::shared_mutex> lock(sinksMutex_);
        for (internal::LifecycleSink* sink : removals) {
            sinks_.erase(std::remove(sinks_.begin(), sinks_.end(), sink), sinks_.end());
        }
    } catch (...) {
    }
}

template <class Fn>
void CallbackDispatcher::fanOut(Fn&& call) noexcept {
    {
        std::shared_lock<std::shared_mutex> lock(sinksMutex_);
        ++t_fanOutDepth;
        for (internal::LifecycleSink* sink : sinks_) {
            bool removed = false;
            {
                std::lock_guard<std::mutex> pending(deferredMutex_);
                removed = std::find(deferredRemovals_.begin(), deferredRemovals_.end(), sink) != deferredRemovals_.end();
            }
            if (!removed) {
                call(*sink);
            }
        }
        --t_fanOutDepth;
    }
    if (t_fanOutDepth == 0) {
        applyDeferredRemovals();
    }
}

bool CallbackDispatcher::enter(internal::ThreadRole role) noexcept {
    if (queues_ == nullptr) {
        return false;
    }
    const bool game = role == internal::ThreadRole::Game;
    switch (queues_->enterCallback(role)) {
        case internal::ThreadRoleLatch::Result::Latched:
            registry_.setCapability(game ? internal::Capability::GameThread : internal::Capability::UiThread,
                                    internal::Availability::Available, "latched on the first callback");
            return true;
        case internal::ThreadRoleLatch::Result::Matched:
            return true;
        case internal::ThreadRoleLatch::Result::Mismatch:
            break;
    }
    if (!(game ? gameViolationLogged_ : uiViolationLogged_).exchange(true)) {
        const boot::lines::Line line = std::move(boot::lines::Line(boot::lines::kThreadViolation).word(game ? "game" : "ui"));
        services_.log(OL_LOG_ERROR, boot::lines::kSubsystemAttach, line.c_str());
    }
    return false;
}

void CallbackDispatcher::frame(uint64_t frameIndex) noexcept {
    if (!enter(internal::ThreadRole::Game)) {
        return;
    }
    queues_->drain(internal::ThreadRole::Game);
    fanOut([frameIndex](internal::LifecycleSink& sink) { sink.onFrame(frameIndex); });
    boot::sessionStats().frames.fetch_add(1, std::memory_order_relaxed);
}

void CallbackDispatcher::uiFrame(uint64_t frameIndex) noexcept {
    if (!enter(internal::ThreadRole::Ui)) {
        return;
    }
    queues_->drain(internal::ThreadRole::Ui);
    fanOut([frameIndex](internal::LifecycleSink& sink) { sink.onUiFrame(frameIndex); });
    boot::sessionStats().uiFrames.fetch_add(1, std::memory_order_relaxed);
}

void CallbackDispatcher::gameCreate(uint32_t sessionId) noexcept {
    if (!enter(internal::ThreadRole::Game)) {
        return;
    }
    fanOut([sessionId](internal::LifecycleSink& sink) { sink.onGameCreate(sessionId); });
    boot::sessionStats().gameCreates.fetch_add(1, std::memory_order_relaxed);
}

void CallbackDispatcher::gameDestroy(uint32_t sessionId) noexcept {
    if (!enter(internal::ThreadRole::Game)) {
        return;
    }
    fanOut([sessionId](internal::LifecycleSink& sink) { sink.onGameDestroy(sessionId); });
    boot::sessionStats().gameDestroys.fetch_add(1, std::memory_order_relaxed);
}

void CallbackDispatcher::shutdown() noexcept {
    if (shutdownStarted_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    services_.log(OL_LOG_INFO, boot::lines::kSubsystemAttach, std::string(boot::lines::kShutdown).c_str());
    fanOut([](internal::LifecycleSink& sink) { sink.onShutdown(); });
    boot::sessionStats().shutdowns.fetch_add(1, std::memory_order_relaxed);
}

} // namespace openloader::attach
