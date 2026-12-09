#include "thread_queues.h"

#include <vector>

namespace openloader::runtime {

using internal::QueueStatus;
using internal::Task;
using internal::TaskDisposition;
using internal::ThreadRole;
using internal::ThreadRoleLatch;

ThreadQueuesImpl::ThreadQueuesImpl(internal::Registry& registry, internal::HostServices& host, AttachPhase& phase) noexcept
    : registry_(registry), host_(host), phase_(phase) {}

ThreadQueuesImpl::~ThreadQueuesImpl() {
	shutdown();
}

QueueStatus ThreadQueuesImpl::post(Role& target, const Task& task, bool hostDrain) noexcept {
	if (task.fn == nullptr) return QueueStatus::InvalidArgument;
	bool needHostPost = false;
	try {
		std::lock_guard lock(mutex_);
		if (shuttingDown_) return QueueStatus::ShuttingDown;
		if (cancelled_.count(task.owner) != 0) return QueueStatus::OwnerInactive;
		target.queue.push_back({task, nextSequence_++});
		if (hostDrain && !target.hostDrainPending && host_.hasPostToGameThread()) {
			target.hostDrainPending = true;
			needHostPost            = true;
		}
	}
	catch (...) {
		return QueueStatus::ShuttingDown;
	}
	if (needHostPost && host_.postToGameThread(&ThreadQueuesImpl::hostDrainTask, this) != OL_OK) {
		std::lock_guard lock(mutex_);
		target.hostDrainPending = false;
	}
	return QueueStatus::Accepted;
}

QueueStatus ThreadQueuesImpl::postToGame(const Task& task) noexcept {
	return post(game_, task, true);
}

QueueStatus ThreadQueuesImpl::postToUi(const Task& task) noexcept {
	return post(ui_, task, false);
}

ThreadRoleLatch::Result ThreadQueuesImpl::enterCallback(ThreadRole which) noexcept {
	phase_.open.store(false, std::memory_order_release);
	const ThreadRoleLatch::Result result = role(which).latch.enter();
	if (result == ThreadRoleLatch::Result::Latched) {
		if (which == ThreadRole::Game) registry_.setCapability(internal::Capability::GameThread, internal::Availability::Available, "latched on the first game callback");
		else registry_.setCapability(internal::Capability::UiThread, internal::Availability::Available, "latched on the first UI callback");
	}
	return result;
}

size_t ThreadQueuesImpl::drain(ThreadRole which) noexcept {
	return drainRole(role(which), which);
}

size_t ThreadQueuesImpl::drainRole(Role& target, ThreadRole which) noexcept {
	uint64_t limit = 0;
	{
		std::lock_guard lock(mutex_);
		if (target.running) return 0;
		if (which == ThreadRole::Game) target.hostDrainPending = false;
		if (target.queue.empty()) return 0;
		limit = nextSequence_ - 1;
	}
	size_t ran = 0;
	for (;;) {
		Task task;
		{
			std::lock_guard lock(mutex_);
			if (target.queue.empty() || target.queue.front().sequence > limit) return ran;
			task = target.queue.front().task;
			target.queue.pop_front();
			target.running       = true;
			target.runningOwner  = task.owner;
			target.runningThread = std::this_thread::get_id();
		}
		task.fn(task.context, TaskDisposition::Run);
		++ran;
		{
			std::lock_guard lock(mutex_);
			target.running = false;
		}
		idle_.notify_all();
	}
}

void ThreadQueuesImpl::hostDrainTask(void* context) noexcept {
	auto* self = static_cast<ThreadQueuesImpl*>(context);
	if (self->game_.latch.is()) self->drainRole(self->game_, ThreadRole::Game);
	else {
		std::lock_guard lock(self->mutex_);
		self->game_.hostDrainPending = false;
	}
}

void ThreadQueuesImpl::cancelOwner(internal::OwnerToken owner) noexcept {
	std::vector<Task> cancelled;
	try {
		std::unique_lock lock(mutex_);
		if (owner != internal::kCoreOwner) cancelled_.insert(owner);
		for (Role* target : {&game_, &ui_}) {
			for (auto it = target->queue.begin(); it != target->queue.end();) {
				if (it->task.owner == owner) {
					cancelled.push_back(it->task);
					it = target->queue.erase(it);
				}
				else {
					++it;
				}
			}
		}
		const std::thread::id self = std::this_thread::get_id();
		idle_.wait(lock, [&] {
			for (const Role* target : {&game_, &ui_}) {
				if (target->running && target->runningOwner == owner && target->runningThread != self) return false;
			}
			return true;
		});
	}
	catch (...) {
	}
	for (const Task& task : cancelled) task.fn(task.context, TaskDisposition::Cancelled);
}

void ThreadQueuesImpl::shutdown() noexcept {
	std::vector<Task> cancelled;
	try {
		std::unique_lock lock(mutex_);
		shuttingDown_ = true;
		for (Role* target : {&game_, &ui_}) {
			for (const Queued& queued : target->queue) cancelled.push_back(queued.task);
			target->queue.clear();
		}
		const std::thread::id self = std::this_thread::get_id();
		idle_.wait(lock, [&] {
			for (const Role* target : {&game_, &ui_}) {
				if (target->running && target->runningThread != self) return false;
			}
			return true;
		});
	}
	catch (...) {
	}
	for (const Task& task : cancelled) task.fn(task.context, TaskDisposition::Cancelled);
	game_.latch.reset();
	ui_.latch.reset();
}

}
