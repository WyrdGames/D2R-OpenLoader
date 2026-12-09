#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/threads.h>

#include <deque>
#include <mutex>

namespace openloader::runtime {

// ThreadService v1. Two FIFO queues (UI and authoritative
// game) under one mutex, each capped at 1024 tasks.
class ThreadServiceProvider final : public core::ServiceProvider {
public:
	static constexpr size_t QueueLimit = 0x400;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Thread; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::ThreadService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// DiscardOwnerThreadTasks on quiesce and finalize.
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// QueuePluginThreadTask.
	D2RL::Threads::Result Queue(const D2RL::PluginContext* context, D2RL::Threads::Callback callback, void* userData,
	                            bool gameThread) noexcept;

	// Game side. The UI drain runs from the root-widget update; the
	// game drain from the authoritative game update and drops work queued for
	// another game. Work queued while draining runs on the next pass.
	void DrainUi() noexcept;
	void DrainGame(uintptr_t currentGame) noexcept;

	[[nodiscard]] size_t PendingUi() const;
	[[nodiscard]] size_t PendingGame() const;

private:
	struct Task {
		core::OwnerKey          owner;
		D2RL::Threads::Callback callback = nullptr;
		void*                   userData = nullptr;
		uintptr_t               game     = 0; // 0 on the UI queue
	};

	void Run(std::deque<Task>& queue, bool gameThread, uintptr_t currentGame) noexcept;
	void Discard(const core::OwnerKey& owner) noexcept;

	mutable std::mutex mutex_;
	std::deque<Task>   ui_;
	std::deque<Task>   game_;
};

}
