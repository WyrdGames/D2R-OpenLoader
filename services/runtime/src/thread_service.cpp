#include <openloader/runtime/detail/common.h>

#include <algorithm>

namespace openloader::runtime {

using namespace detail;
using D2RL::Threads::Result;

namespace {

ThreadServiceProvider* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->thread : nullptr;
}

Result __cdecl RunOnUiThread(const D2RL::PluginContext* context, D2RL::Threads::Callback callback, void* userData) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->Queue(context, callback, userData, false) : Result::Unavailable;
}

Result __cdecl RunOnGameThread(const D2RL::PluginContext* context, D2RL::Threads::Callback callback, void* userData) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->Queue(context, callback, userData, true) : Result::Unavailable;
}

const D2RL::ThreadService g_table {
	.serviceSize     = D2RL::ThreadServiceSize,
	.serviceVersion  = D2RL::ThreadService::AbiVersion,
	.runOnUiThread   = RunOnUiThread,
	.runOnGameThread = RunOnGameThread,
};

}

const void* ThreadServiceProvider::Table() const noexcept {
	return &g_table;
}

Result ThreadServiceProvider::Queue(const D2RL::PluginContext* context, D2RL::Threads::Callback callback, void* userData,
                                    bool gameThread) noexcept {
	if (context == nullptr || callback == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use || use.Snapshot().state != OwnerState::Published) {
			return Result::OwnerInactive;
		}
		uintptr_t game = 0;
		if (gameThread) {
			GameHooks& hooks = Services()->Hooks();
			if (!hooks.HasAuthoritativeGame()) {
				return Result::Unavailable;
			}
			game = hooks.CurrentGame();
		}
		std::lock_guard lock(mutex_);
		auto&           queue = gameThread ? game_ : ui_;
		if (queue.size() >= QueueLimit) {
			return Result::Busy;
		}
		queue.push_back(Task {use.Snapshot().key, callback, userData, game});
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

void ThreadServiceProvider::Run(std::deque<Task>& queue, bool gameThread, uintptr_t currentGame) noexcept {
	std::deque<Task> batch;
	{
		std::lock_guard lock(mutex_);
		batch.swap(queue);
	}
	for (const Task& task : batch) {
		// A session change discards game work queued for the old game.
		if (gameThread && task.game != 0 && task.game != currentGame) {
			continue;
		}
		// Run only for the same published owner generation.
		OwnerUse use = AcquirePublishedOwner(task.owner);
		if (!use || task.callback == nullptr) {
			continue;
		}
		const D2RL::PluginContext* context = task.owner.context;
		if (!Guarded([&] { task.callback(context, task.userData); })) {
			Log(core::LogLevel::Error, Format("Plugin '%s' %s task raised a structured exception.", PluginIdOf(context),
			                                  gameThread ? "game-thread" : "UI-thread"));
			use.Release();
			ReportRuntimeFault(context, gameThread ? "A game-thread task raised a structured exception."
			                                       : "A UI-thread task raised a structured exception.");
		}
	}
}

void ThreadServiceProvider::DrainUi() noexcept {
	Run(ui_, false, 0);
}

void ThreadServiceProvider::DrainGame(uintptr_t currentGame) noexcept {
	Run(game_, true, currentGame);
}

void ThreadServiceProvider::Discard(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(ui_, [&](const Task& task) { return task.owner == owner; });
	std::erase_if(game_, [&](const Task& task) { return task.owner == owner; });
}

void ThreadServiceProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	Discard(owner);
}

void ThreadServiceProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	Discard(owner);
}

size_t ThreadServiceProvider::PendingUi() const {
	std::lock_guard lock(mutex_);
	return ui_.size();
}

size_t ThreadServiceProvider::PendingGame() const {
	std::lock_guard lock(mutex_);
	return game_.size();
}

}
