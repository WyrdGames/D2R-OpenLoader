#include "data_family.h"

#include <openloader/runtime/lifecycle_service.h>

#include <openloader_internal/thread_queue.h>

namespace openloader::core {

namespace {

class HostGameRuntime final : public gamedata::GameRuntime {
public:
	HostGameRuntime(const internal::ThreadQueues& threads, const runtime::LifecycleServiceProvider& lifecycle) noexcept
		: threads_(threads), lifecycle_(lifecycle) {}

	[[nodiscard]] bool OnUiThread() const noexcept override { return threads_.isUiThread(); }
	[[nodiscard]] bool OnGameThread() const noexcept override { return threads_.isGameThread(); }
	// The host wire carries no server game, so no callback counts as a scheduled one.
	[[nodiscard]] void* ScheduledGame() const noexcept override { return nullptr; }
	[[nodiscard]] uint64_t SessionToken() const noexcept override {
		return lifecycle_.InActiveGame() ? lifecycle_.SessionGeneration() : 0;
	}

private:
	const internal::ThreadQueues&            threads_;
	const runtime::LifecycleServiceProvider& lifecycle_;
};

}

std::unique_ptr<gamedata::GameRuntime> CreateGameRuntime(const internal::ThreadQueues& threads,
                                                         const runtime::LifecycleServiceProvider& lifecycle) {
	return std::make_unique<HostGameRuntime>(threads, lifecycle);
}

}
