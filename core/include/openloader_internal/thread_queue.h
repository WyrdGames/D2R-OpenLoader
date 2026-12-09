#pragma once

// Game-thread and UI-thread identity and task queues [LH-21].
//
// Thread identity comes from the host's callbacks, never from guessing:
//  - the game thread is the thread that calls onFrame / onGameCreate /
//    onGameDestroy; the UI thread is the thread that calls onUiFrame (it may be
//    the same thread). attach.h requires the host to use one thread for each.
//  - The core latches each identity on the first such callback
//    (ThreadRoleLatch). Before that, isGameThread()/isUiThread() are false on
//    every thread.
//  - A later callback from another thread is a host contract violation: the
//    callback dispatcher logs `OL-THREAD-VIOLATION <role>` once per session
//    and skips the dispatch (fail closed: game-thread-only work never runs off
//    the game thread).
//
// Queues (implemented by M-L2 in core/runtime, published as ThreadQueues):
//  - postToGame / postToUi never run the task inline. Game tasks run when the
//    dispatcher drains the game queue at the start of onFrame; UI tasks at the
//    start of onUiFrame. When the host supplied postToGameThread, the queue
//    also posts one drain task to the host when it goes from empty to
//    non-empty, so game tasks run even while no frames tick.
//  - Every accepted task runs exactly once, either with TaskDisposition::Run
//    on its thread, or with TaskDisposition::Cancelled (on the thread that
//    cancels) when its owner unloads (cancelOwner) or the session ends
//    (shutdown). The task frees its own context in both cases.
//  - After shutdown() every post returns QueueStatus::ShuttingDown.

#include <openloader_internal/registry.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace openloader::internal {

enum class ThreadRole : uint8_t { Game = 1, Ui = 2 };

enum class TaskDisposition : uint8_t { Run = 0, Cancelled = 1 };

using TaskFn = void (*)(void* context, TaskDisposition disposition) noexcept;

struct Task {
    TaskFn fn = nullptr;
    void* context = nullptr;
    OwnerToken owner = kCoreOwner; // cancelOwner(owner) cancels it
};

enum class QueueStatus : uint8_t {
    Accepted = 0,
    InvalidArgument = 1, // fn is null
    ShuttingDown = 2,    // after shutdown(); the task was not taken
    OwnerInactive = 3,   // owner is unloading; the task was not taken
};

// Latches the first thread that enters a role. Lock-free, noexcept.
class ThreadRoleLatch {
public:
    enum class Result : uint8_t { Latched, Matched, Mismatch };

    Result enter(std::thread::id self = std::this_thread::get_id()) noexcept {
        std::thread::id expected{};
        if (owner_.compare_exchange_strong(expected, self, std::memory_order_acq_rel)) {
            return Result::Latched;
        }
        return expected == self ? Result::Matched : Result::Mismatch;
    }

    [[nodiscard]] bool is(std::thread::id self = std::this_thread::get_id()) const noexcept {
        const std::thread::id owner = owner_.load(std::memory_order_acquire);
        return owner != std::thread::id{} && owner == self;
    }

    [[nodiscard]] bool latched() const noexcept { return owner_.load(std::memory_order_acquire) != std::thread::id{}; }

    void reset() noexcept { owner_.store(std::thread::id{}, std::memory_order_release); }

private:
    std::atomic<std::thread::id> owner_{};
};

class ThreadQueues {
public:
    static constexpr ComponentId kComponentId = ComponentId::ThreadQueues;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ThreadQueues() = default;

    // [LH-21] Any thread.
    [[nodiscard]] virtual bool isGameThread() const noexcept = 0;
    [[nodiscard]] virtual bool isUiThread() const noexcept = 0;

    // Any thread. Never runs the task inline.
    virtual QueueStatus postToGame(const Task& task) noexcept = 0;
    virtual QueueStatus postToUi(const Task& task) noexcept = 0;

    // Called only by the callback dispatcher. `role` latches the calling
    // thread; Mismatch means the dispatcher must skip this callback.
    virtual ThreadRoleLatch::Result enterCallback(ThreadRole role) noexcept = 0;
    // Run queued tasks of that role on the calling (latched) thread. Returns
    // the number run. Tasks posted while draining run on the next drain.
    virtual size_t drain(ThreadRole role) noexcept = 0;

    // Cancels the owner's queued tasks (each sees Cancelled) and refuses new
    // ones from it. Any thread; returns once no task of the owner is running.
    virtual void cancelOwner(OwnerToken owner) noexcept = 0;
    // Session end: refuse new posts, cancel everything queued, reset latches.
    virtual void shutdown() noexcept = 0;
};

} // namespace openloader::internal
