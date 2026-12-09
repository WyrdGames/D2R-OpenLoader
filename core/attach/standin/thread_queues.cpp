#include "runtime_standin.hpp"

#include <algorithm>

namespace openloader::attach::standin {

using namespace internal;

QueueStatus ThreadQueuesStandin::post(ThreadRole role, const Task& task) noexcept {
    if (task.fn == nullptr) {
        return QueueStatus::InvalidArgument;
    }
    bool wakeHost = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shuttingDown_) {
            return QueueStatus::ShuttingDown;
        }
        try {
            std::vector<Task>& tasks = queue(role);
            wakeHost = role == ThreadRole::Game && tasks.empty();
            tasks.push_back(task);
        } catch (...) {
            return QueueStatus::ShuttingDown;
        }
    }
    if (wakeHost && services_.hasPostToGameThread()) {
        (void)services_.postToGameThread(&ThreadQueuesStandin::drainFromHost, this);
    }
    return QueueStatus::Accepted;
}

QueueStatus ThreadQueuesStandin::postToGame(const Task& task) noexcept { return post(ThreadRole::Game, task); }
QueueStatus ThreadQueuesStandin::postToUi(const Task& task) noexcept { return post(ThreadRole::Ui, task); }

void OL_CALL ThreadQueuesStandin::drainFromHost(void* self) noexcept {
    auto* queues = static_cast<ThreadQueuesStandin*>(self);
    if (queues->game_.is()) {
        queues->drain(ThreadRole::Game);
    }
}

ThreadRoleLatch::Result ThreadQueuesStandin::enterCallback(ThreadRole role) noexcept {
    return (role == ThreadRole::Game ? game_ : ui_).enter();
}

size_t ThreadQueuesStandin::drain(ThreadRole role) noexcept {
    std::vector<Task> batch;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        batch.swap(queue(role));
    }
    for (const Task& task : batch) {
        task.fn(task.context, TaskDisposition::Run);
    }
    return batch.size();
}

void ThreadQueuesStandin::cancelOwner(OwnerToken owner) noexcept {
    std::vector<Task> cancelled;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::vector<Task>* tasks : {&gameQueue_, &uiQueue_}) {
            for (const Task& task : *tasks) {
                if (task.owner == owner) {
                    cancelled.push_back(task);
                }
            }
            tasks->erase(std::remove_if(tasks->begin(), tasks->end(), [owner](const Task& task) { return task.owner == owner; }), tasks->end());
        }
    }
    for (const Task& task : cancelled) {
        task.fn(task.context, TaskDisposition::Cancelled);
    }
}

void ThreadQueuesStandin::shutdown() noexcept {
    std::vector<Task> cancelled;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        shuttingDown_ = true;
        cancelled.insert(cancelled.end(), gameQueue_.begin(), gameQueue_.end());
        cancelled.insert(cancelled.end(), uiQueue_.begin(), uiQueue_.end());
        gameQueue_.clear();
        uiQueue_.clear();
    }
    for (const Task& task : cancelled) {
        task.fn(task.context, TaskDisposition::Cancelled);
    }
    game_.reset();
    ui_.reset();
}

} // namespace openloader::attach::standin
