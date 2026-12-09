#pragma once

#include "runtime_state.h"

#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

namespace openloader::runtime {

class ThreadQueuesImpl final : public internal::ThreadQueues {
public:
	ThreadQueuesImpl(internal::Registry& registry, internal::HostServices& host, AttachPhase& phase) noexcept;
	~ThreadQueuesImpl() override;

	[[nodiscard]] bool isGameThread() const noexcept override { return game_.latch.is(); }
	[[nodiscard]] bool isUiThread() const noexcept override { return ui_.latch.is(); }

	internal::QueueStatus postToGame(const internal::Task& task) noexcept override;
	internal::QueueStatus postToUi(const internal::Task& task) noexcept override;
	internal::ThreadRoleLatch::Result enterCallback(internal::ThreadRole role) noexcept override;
	size_t drain(internal::ThreadRole role) noexcept override;
	void cancelOwner(internal::OwnerToken owner) noexcept override;
	void shutdown() noexcept override;

private:
	struct Queued {
		internal::Task task;
		uint64_t       sequence = 0;
	};
	struct Role {
		internal::ThreadRoleLatch latch;
		std::deque<Queued>         queue;
		internal::OwnerToken       runningOwner = internal::kCoreOwner;
		bool                       running = false;
		std::thread::id            runningThread;
		bool                       hostDrainPending = false;
	};

	Role&                 role(internal::ThreadRole which) noexcept { return which == internal::ThreadRole::Game ? game_ : ui_; }
	internal::QueueStatus post(Role& target, const internal::Task& task, bool hostDrain) noexcept;
	size_t                drainRole(Role& target, internal::ThreadRole which) noexcept;
	static void           hostDrainTask(void* context) noexcept;

	internal::Registry&     registry_;
	internal::HostServices& host_;
	AttachPhase&            phase_;
	std::mutex              mutex_;
	std::condition_variable idle_;
	Role                    game_;
	Role                    ui_;
	std::set<internal::OwnerToken> cancelled_;
	bool                    shuttingDown_ = false;
	uint64_t                nextSequence_ = 1;
};

}
