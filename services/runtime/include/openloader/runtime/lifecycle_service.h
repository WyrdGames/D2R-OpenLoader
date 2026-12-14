#pragma once

#include <openloader/core/services.h>
#include <openloader/runtime/game_hooks.h>

#include <D2RLPlugin/lifecycle_events.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace openloader::runtime {

// LifecycleService v1. One registration vector for all three
// listener kinds, one handle counter, one mutex.
class LifecycleServiceProvider final : public core::ServiceProvider {
public:
	LifecycleServiceProvider();
	~LifecycleServiceProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Lifecycle; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::LifecycleService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerLifecycleListeners, QuiesceOwnerLifecycleListeners
	// FinalizeOwnerLifecycleListeners.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Game side. Data-tables dispatch bumps the revision (first is 1).
	void BeginDataTablesLoad() noexcept;
	void DispatchDataTablesLoaded() noexcept;
	[[nodiscard]] uint64_t DataTablesRevision() const noexcept;
	[[nodiscard]] bool     DataTablesReady() const noexcept;

	// Gameplay poll, run on the UI thread from the root-widget
	// update: compares the snapshot with the tracked state and dispatches the
	// resulting events in order.
	void PollGameplay(const GameplaySnapshot& snapshot) noexcept;
	void DispatchGameplayEvent(const D2RL::Lifecycle::GameplayEvent& event) noexcept;
	[[nodiscard]] uint64_t SessionGeneration() const noexcept;

	// The host's game callbacks (LifecycleSink): GameJoined and GameLeft go to
	// the Gameplay listeners with a new session generation. After Shutdown
	// nothing is dispatched.
	void BeginGameSession() noexcept;
	void DispatchGameJoined() noexcept;
	void DispatchGameLeft() noexcept;
	void EndGameSession() noexcept;
	void OnGameCreate(uint32_t hostSessionId) noexcept;
	void OnGameDestroy(uint32_t hostSessionId) noexcept;
	void Shutdown() noexcept {
		shutdown_.store(true);
		inGame_.store(false);
	}

	// True from BeginGameSession until EndGameSession (or Shutdown): a plugin fault in this window ends the process.
	[[nodiscard]] bool InActiveGame() const noexcept { return inGame_.load(); }

	// Monster-death export, after the game's own death handling.
	void DispatchMonsterDeath(const D2RL::Lifecycle::MonsterDeathEvent& event) noexcept;

	[[nodiscard]] size_t RegistrationCount() const;
	[[nodiscard]] size_t RegistrationCount(const core::OwnerKey& owner) const;

	struct Registration;
	using AnyCallback = void (*)();
	enum class Kind : uint8_t { DataTables, Gameplay, MonsterDeath };

	D2RL::Lifecycle::Result Register(const D2RL::PluginContext* context, Kind kind, uint32_t gameplayKind,
	                                 AnyCallback callback, void* userData, D2RL::Lifecycle::ListenerHandle* handle) noexcept;
	D2RL::Lifecycle::Result Unregister(const D2RL::PluginContext* context, Kind kind,
	                                   D2RL::Lifecycle::ListenerHandle handle) noexcept;

private:
	template <typename Invoke>
	void Dispatch(Kind kind, uint32_t gameplayKind, const char* what, Invoke&& invoke) noexcept;

	mutable std::mutex                          mutex_;
	std::vector<std::shared_ptr<Registration>> registrations_;
	uint64_t                                    nextHandle_ = 1;

	std::atomic<uint64_t> revision_ {0};
	std::atomic<bool>     ready_ {false};
	std::atomic<bool>     shutdown_ {false};
	std::atomic<bool>     inGame_ {false};

	// Gameplay tracking (UI thread only).
	struct Tracked {
		uintptr_t game        = 0;
		bool      hasPlayer   = false;
		uint32_t  playerId    = 0;
		int32_t   act         = -1;
		int32_t   level       = -1;
		int32_t   charLevel   = -1;
		uint32_t  mode        = 0;
		std::array<std::array<uint16_t, 48>, 3> quests {};
	};
	Tracked               tracked_;
	// Starts at 1 like the reference session generation, so
	// the first game is session 2 in both.
	std::atomic<uint64_t> session_ {1};
};

}
