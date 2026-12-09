#pragma once

#include <openloader/core/services.h>

#include <openloader_internal/thread_queue.h>

#include <D2RLPlugin/threads.h>

#include <atomic>

namespace openloader::runtime {

// ThreadService v1. Plugin work goes to the host's ThreadQueues (the UI queue
// drains at the start of onUiFrame, the game queue at the start of onFrame);
// each queue holds at most 1024 tasks of this service. A game task is bound to
// the game session it was queued in and is dropped when the session changed.
class ThreadServiceProvider final : public core::ServiceProvider {
public:
	static constexpr size_t QueueLimit = 0x400;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Thread; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::ThreadService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// The queues of the session; null (the default) makes both calls Unavailable.
	void Attach(internal::ThreadQueues* queues) noexcept { queues_.store(queues); }
	// Game session changes (onGameCreate / onGameDestroy); queued game work of an older session is dropped.
	void BeginSession(uint32_t sessionId) noexcept { session_.store(sessionId); }
	void EndSession(uint32_t sessionId) noexcept;
	// After this, both calls return Unavailable and nothing more is posted.
	void Shutdown() noexcept { shutdown_.store(true); }

	// QueuePluginThreadTask.
	D2RL::Threads::Result Queue(const D2RL::PluginContext* context, D2RL::Threads::Callback callback, void* userData,
	                            bool gameThread) noexcept;

	[[nodiscard]] size_t PendingUi() const noexcept { return pendingUi_.load(); }
	[[nodiscard]] size_t PendingGame() const noexcept { return pendingGame_.load(); }

private:
	struct Posted;
	static void Run(void* context, internal::TaskDisposition disposition) noexcept;

	std::atomic<internal::ThreadQueues*> queues_ {nullptr};
	std::atomic<uint32_t>                session_ {0};
	std::atomic<bool>                    shutdown_ {false};
	std::atomic<size_t>                  pendingUi_ {0};
	std::atomic<size_t>                  pendingGame_ {0};
};

}
