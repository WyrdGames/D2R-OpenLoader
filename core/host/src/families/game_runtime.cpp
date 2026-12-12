#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "data_family.h"

#include <openloader/core/game_symbols.h>
#include <openloader/runtime/lifecycle_service.h>

#include <openloader_internal/thread_queue.h>

namespace openloader::core {

namespace {

using CurrentServerGameFn = void* (*)();

void* CallCurrentServerGame(CurrentServerGameFn fn) noexcept {
#ifdef _WIN32
	__try {
		return fn();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
#else
	return fn();
#endif
}

class HostGameRuntime final : public gamedata::GameRuntime {
public:
	HostGameRuntime(const internal::ThreadQueues& threads, const runtime::LifecycleServiceProvider& lifecycle,
	                const GameSymbols* symbols) noexcept
		: threads_(threads),
		  lifecycle_(lifecycle),
		  currentServerGame_(symbols != nullptr ? symbols->Fn<CurrentServerGameFn>("host.fn.current_server_game") : nullptr) {}

	[[nodiscard]] bool OnUiThread() const noexcept override { return threads_.isUiThread(); }
	[[nodiscard]] bool OnGameThread() const noexcept override { return threads_.isGameThread(); }
	// Only game-thread callbacks see a scheduled server game via the optional host binding.
	[[nodiscard]] void* ScheduledGame() const noexcept override {
		if (!threads_.isGameThread() || currentServerGame_ == nullptr) {
			return nullptr;
		}
		return CallCurrentServerGame(currentServerGame_);
	}
	[[nodiscard]] uint64_t SessionToken() const noexcept override {
		return lifecycle_.InActiveGame() ? lifecycle_.SessionGeneration() : 0;
	}

private:
	const internal::ThreadQueues&            threads_;
	const runtime::LifecycleServiceProvider& lifecycle_;
	CurrentServerGameFn                      currentServerGame_ = nullptr;
};

}

std::unique_ptr<gamedata::GameRuntime> CreateGameRuntime(const internal::ThreadQueues& threads,
                                                         const runtime::LifecycleServiceProvider& lifecycle,
                                                         const GameSymbols* symbols) {
	return std::make_unique<HostGameRuntime>(threads, lifecycle, symbols);
}

}
