#pragma once

#include <openloader/core/services.h>
#include <openloader/runtime/game_hooks.h>
#include <openloader/compat/lifecycle_v2.hpp>

#include <D2RLPlugin/lifecycle_events.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

namespace openloader::runtime {

struct DevSessionHooks {
	void* userData = nullptr;
	bool (*isInGame)(void* userData) noexcept = nullptr;
	bool (*isDebugModeEnabled)(void* userData) noexcept = nullptr;
	bool (*executeConsoleCommand)(void* userData, const char* command) noexcept = nullptr;
	bool (*getSessionPolicy)(void* userData, D2RL::Lifecycle::SessionPolicy* out) noexcept = nullptr;
};

// LifecycleService v1/v2. One registration vector for all three
// listener kinds, one handle counter, one registration mutex.
class LifecycleServiceProvider final : public core::ServiceProvider {
public:
	LifecycleServiceProvider();
	~LifecycleServiceProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Lifecycle; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::LifecycleService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;
	[[nodiscard]] bool SupportsVersion(uint32_t version) const noexcept override {
		return version == D2RL::LifecycleService::AbiVersion || version == D2RL::LifecycleServiceV2::AbiVersion;
	}
	[[nodiscard]] const void* TableForVersion(uint32_t version) const noexcept override;
	void SetDevSessionHooks(const DevSessionHooks& hooks) noexcept;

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
	// Blocks new callbacks and, unless called from a lifecycle listener, waits for in-flight ones.
	void Shutdown() noexcept;

	// True while the host session or the poll's game (through its GameLeft) is open: a plugin fault then ends the process.
	[[nodiscard]] bool InActiveGame() const noexcept {
		return !shutdown_.load(std::memory_order_acquire)
		    && (hostInGame_.load(std::memory_order_acquire) || pollInGame_.load(std::memory_order_acquire));
	}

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
	// Bumps the session generation by one, skipping 0, without losing concurrent bumps.
	uint64_t NextSessionGeneration() noexcept;

	template <typename Invoke>
	void Dispatch(Kind kind, uint32_t gameplayKind, const char* what, Invoke&& invoke) noexcept;

	mutable std::mutex                          mutex_;
	std::vector<std::shared_ptr<Registration>> registrations_;
	uint64_t                                    nextHandle_ = 1;
	size_t                                      activeDispatches_ = 0; // guarded by mutex_
	std::condition_variable                     shutdownIdle_;

	std::atomic<uint64_t> revision_ {0};
	std::atomic<bool>     ready_ {false};
	std::atomic<bool>     stopping_ {false};
	std::atomic<bool>     shutdown_ {false};
	// Lock-free mirrors of the session flags below, for InActiveGame.
	std::atomic<bool>     hostInGame_ {false};
	std::atomic<bool>     pollInGame_ {false};

	// Session boundaries; never held with mutex_ or across a dispatch.
	std::mutex sessionMutex_;
	bool       hostInGameLocked_ = false;
	bool       pollInGameLocked_ = false;
	// Bumped by BeginGameSession / EndGameSession so the poll sees host boundaries it missed between frames.
	uint64_t   hostCreateEpoch_      = 0;
	uint64_t   hostDestroyEpoch_     = 0;
	uint64_t   pollSeenDestroyEpoch_ = 0;

	// Gameplay tracking (UI thread only).
	struct Tracked {
		uintptr_t game              = 0;
		uint64_t  sessionGeneration = 0;
		uint64_t  seenCreateEpoch   = 0;
		uint64_t  seenDestroyEpoch  = 0;
		// A game EndGameSession closed while the client pointer still names it; not rejoined until a new create.
		uintptr_t retiredGame       = 0;
		bool      hasPlayer         = false;
		uint32_t  playerId          = 0;
		int32_t   act               = -1;
		int32_t   level             = -1;
		int32_t   charLevel         = -1;
		uint32_t  mode              = 0;
		std::array<bool, 3>                     questsBaselined {};
		std::array<std::array<uint16_t, 48>, 3> quests {};
	};
	Tracked               tracked_;
	bool                  polling_ = false;
	// Starts at 1 like the reference session generation, so
	// the first game is session 2 in both.
	std::atomic<uint64_t> session_ {1};
	DevSessionHooks       devSessionHooks_ {};

	friend struct DevSessionBridge;
};

}
