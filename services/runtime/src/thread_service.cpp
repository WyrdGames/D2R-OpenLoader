#include <openloader/runtime/detail/common.h>

#include <memory>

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

// One queued plugin callback. It frees itself when it runs or is cancelled.
struct ThreadServiceProvider::Posted {
	ThreadServiceProvider*     provider = nullptr;
	core::OwnerKey             owner;
	D2RL::Threads::Callback    callback = nullptr;
	void*                      userData = nullptr;
	bool                       game     = false;
	uint32_t                   session  = 0;
};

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
		internal::ThreadQueues* queues = queues_.load();
		if (queues == nullptr || shutdown_.load()) {
			return Result::Unavailable;
		}
		std::atomic<size_t>& pending = gameThread ? pendingGame_ : pendingUi_;
		if (pending.fetch_add(1) >= QueueLimit) {
			pending.fetch_sub(1);
			return Result::Busy;
		}
		auto posted      = std::make_unique<Posted>(Posted {this, use.Snapshot().key, callback, userData, gameThread, session_.load()});
		internal::Task task;
		task.fn      = &ThreadServiceProvider::Run;
		task.context = posted.get();
		task.owner   = posted->owner.generation;
		const internal::QueueStatus status = gameThread ? queues->postToGame(task) : queues->postToUi(task);
		if (status != internal::QueueStatus::Accepted) {
			pending.fetch_sub(1);
			return status == internal::QueueStatus::OwnerInactive ? Result::OwnerInactive : Result::Unavailable;
		}
		posted.release();
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

void ThreadServiceProvider::Run(void* context, internal::TaskDisposition disposition) noexcept {
	std::unique_ptr<Posted> posted(static_cast<Posted*>(context));
	ThreadServiceProvider&  provider = *posted->provider;
	(posted->game ? provider.pendingGame_ : provider.pendingUi_).fetch_sub(1);
	if (disposition != internal::TaskDisposition::Run) {
		return;
	}
	// A session change discards game work queued for the old game.
	if (posted->game && posted->session != 0 && posted->session != provider.session_.load()) {
		return;
	}
	// Run only for the same published owner generation.
	OwnerUse use = AcquirePublishedOwner(posted->owner);
	if (!use) {
		return;
	}
	const D2RL::PluginContext* plugin = posted->owner.context;
	api::FaultCapture fault;
	if (!Guarded([&] { posted->callback(plugin, posted->userData); }, &fault)) {
		Log(core::LogLevel::Error, Format("Plugin '%s' %s task raised a structured exception.", PluginIdOf(plugin),
		                                  posted->game ? "game-thread" : "UI-thread"));
		use.Release();
		ReportRuntimeFault(plugin, posted->game ? "A game-thread task raised a structured exception."
		                                        : "A UI-thread task raised a structured exception.", &fault);
	}
}

void ThreadServiceProvider::EndSession(uint32_t sessionId) noexcept {
	uint32_t expected = sessionId;
	session_.compare_exchange_strong(expected, 0);
}

}
