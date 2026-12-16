#include <openloader/runtime/detail/common.h>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <cstring>
#include <new>

namespace openloader::runtime {

using namespace detail;
using D2RL::Lifecycle::Result;
namespace L = D2RL::Lifecycle;

enum class RegistrationState : uint8_t { Staged = 0, Active = 1, Closing = 2 };

struct LifecycleServiceProvider::Registration {
	OwnerKey          owner;
	L::ListenerHandle handle = L::InvalidHandle;
	Kind              kind   = Kind::DataTables;
	uint32_t          gameplayKind = 0;
	AnyCallback       callback     = nullptr;
	void*             userData     = nullptr;
	RegistrationState state        = RegistrationState::Staged;
	InFlight          inFlight;
};

namespace {

// The registration whose callback this thread is running, and dispatch nesting depth (covering fault reporting).
thread_local const LifecycleServiceProvider::Registration* t_current       = nullptr;
thread_local uint32_t                                      t_dispatchDepth = 0;

struct DevSessionState {
	std::mutex                mutex;
	LifecycleServiceProvider* standaloneOwner = nullptr;
};

// Immortal storage prevents static destruction order races with global RuntimeServices.
DevSessionState& DevSession() noexcept {
	alignas(DevSessionState) static unsigned char storage[sizeof(DevSessionState)];
	static DevSessionState* state = ::new (static_cast<void*>(storage)) DevSessionState();
	return *state;
}

LifecycleServiceProvider* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->lifecycle : nullptr;
}

}

struct DevSessionBridge {
	static bool Snapshot(DevSessionHooks& outHooks, bool* outFallbackInGame) noexcept {
		auto&           state = DevSession();
		std::lock_guard lock(state.mutex);
		LifecycleServiceProvider* owner = Provider();
		if (owner == nullptr) {
			owner = state.standaloneOwner;
		}
		if (owner == nullptr) {
			return false;
		}
		outHooks = owner->devSessionHooks_;
		if (outFallbackInGame != nullptr && outHooks.isInGame == nullptr) {
			*outFallbackInGame = owner->InActiveGame();
		}
		return true;
	}
};

namespace {

Result __cdecl RegisterDataTablesLoaded(const D2RL::PluginContext* context, const L::DataTablesLoadedListener* listener,
                                        L::ListenerHandle* handle) noexcept {
	if (handle == nullptr || listener == nullptr || context == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = L::InvalidHandle;
	if (listener->structSize < L::DataTablesLoadedListenerRequiredSize || listener->callback == nullptr) {
		return Result::InvalidArgument;
	}
	if (listener->flags != 0) {
		return Result::Unsupported;
	}
	auto* provider = Provider();
	if (provider == nullptr) {
		return Result::Unavailable;
	}
	return provider->Register(context, LifecycleServiceProvider::Kind::DataTables, 1,
	                          reinterpret_cast<LifecycleServiceProvider::AnyCallback>(listener->callback), listener->userData, handle);
}

Result __cdecl RegisterGameplayEvent(const D2RL::PluginContext* context, const L::GameplayEventListener* listener,
                                     L::ListenerHandle* handle) noexcept {
	if (handle == nullptr || listener == nullptr || context == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = L::InvalidHandle;
	if (listener->structSize < L::GameplayEventListenerRequiredSize) {
		return Result::InvalidArgument;
	}
	const uint32_t kind = static_cast<uint32_t>(listener->kind);
	if (kind < 1 || kind > 8 || listener->reserved != 0 || listener->flags != 0) {
		return Result::Unsupported;
	}
	if (listener->callback == nullptr) {
		return Result::InvalidArgument;
	}
	auto* provider = Provider();
	if (provider == nullptr) {
		return Result::Unavailable;
	}
	return provider->Register(context, LifecycleServiceProvider::Kind::Gameplay, kind,
	                          reinterpret_cast<LifecycleServiceProvider::AnyCallback>(listener->callback), listener->userData, handle);
}

Result __cdecl RegisterMonsterDeath(const D2RL::PluginContext* context, const L::MonsterDeathListener* listener,
                                    L::ListenerHandle* handle) noexcept {
	if (handle == nullptr || listener == nullptr || context == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = L::InvalidHandle;
	if (listener->structSize < L::MonsterDeathListenerRequiredSize || listener->callback == nullptr) {
		return Result::InvalidArgument;
	}
	if (listener->flags != 0) {
		return Result::Unsupported;
	}
	auto* provider = Provider();
	if (provider == nullptr) {
		return Result::Unavailable;
	}
	return provider->Register(context, LifecycleServiceProvider::Kind::MonsterDeath, 1,
	                          reinterpret_cast<LifecycleServiceProvider::AnyCallback>(listener->callback), listener->userData, handle);
}

template <LifecycleServiceProvider::Kind K>
Result __cdecl UnregisterListener(const D2RL::PluginContext* context, L::ListenerHandle handle) noexcept {
	if (context == nullptr || handle == L::InvalidHandle) {
		return Result::InvalidArgument;
	}
	auto* provider = Provider();
	return provider != nullptr ? provider->Unregister(context, K, handle) : Result::Unavailable;
}

bool __cdecl ThIsInGame() noexcept {
	DevSessionHooks hooks {};
	bool            fallbackInGame = false;
	if (!DevSessionBridge::Snapshot(hooks, &fallbackInGame)) {
		return false;
	}
	if (hooks.isInGame != nullptr) {
		return hooks.isInGame(hooks.userData);
	}
	return fallbackInGame;
}

bool __cdecl ThIsDebugModeEnabled() noexcept {
	DevSessionHooks hooks {};
	if (!DevSessionBridge::Snapshot(hooks, nullptr) || hooks.isDebugModeEnabled == nullptr) {
		return false;
	}
	return hooks.isDebugModeEnabled(hooks.userData);
}

bool __cdecl ThExecuteConsoleCommand(const char* command) noexcept {
	if (command == nullptr) {
		return false;
	}
	DevSessionHooks hooks {};
	if (!DevSessionBridge::Snapshot(hooks, nullptr) || hooks.executeConsoleCommand == nullptr) {
		return false;
	}
	return hooks.executeConsoleCommand(hooks.userData, command);
}

bool __cdecl ThGetSessionPolicy(L::SessionPolicy* out) noexcept {
	if (out == nullptr || out->structSize < L::SessionPolicyRequiredSize) {
		return false;
	}
	DevSessionHooks hooks {};
	if (!DevSessionBridge::Snapshot(hooks, nullptr)) {
		return false;
	}
	if (hooks.getSessionPolicy != nullptr) {
		return hooks.getSessionPolicy(hooks.userData, out);
	}
	const uint32_t callerSize = out->structSize;
	if (callerSize > L::SessionPolicySize) {
		std::memset(reinterpret_cast<uint8_t*>(out) + L::SessionPolicySize, 0, callerSize - L::SessionPolicySize);
	}
	out->structSize    = L::SessionPolicySize;
	out->sessionMode   = L::SessionMode::SinglePlayer;
	out->allowDevTools = 1;
	out->serverManaged = 0;
	out->reserved[0]   = 0;
	out->reserved[1]   = 0;
	out->policyFlags   = OL_POLICY_ALLOW_ALL_DEV;
	return true;
}

const D2RL::LifecycleService g_table {
	.serviceSize                        = D2RL::LifecycleServiceSize,
	.serviceVersion                     = D2RL::LifecycleService::AbiVersion,
	.registerDataTablesLoadedListener   = RegisterDataTablesLoaded,
	.unregisterDataTablesLoadedListener = UnregisterListener<LifecycleServiceProvider::Kind::DataTables>,
	.registerGameplayEventListener      = RegisterGameplayEvent,
	.unregisterGameplayEventListener    = UnregisterListener<LifecycleServiceProvider::Kind::Gameplay>,
	.registerMonsterDeathListener       = RegisterMonsterDeath,
	.unregisterMonsterDeathListener     = UnregisterListener<LifecycleServiceProvider::Kind::MonsterDeath>,
};

const D2RL::LifecycleServiceV2 g_table_v2 {
	.serviceSize                        = D2RL::LifecycleServiceV2Size,
	.serviceVersion                     = D2RL::LifecycleServiceV2::AbiVersion,
	.registerDataTablesLoadedListener   = RegisterDataTablesLoaded,
	.unregisterDataTablesLoadedListener = UnregisterListener<LifecycleServiceProvider::Kind::DataTables>,
	.registerGameplayEventListener      = RegisterGameplayEvent,
	.unregisterGameplayEventListener    = UnregisterListener<LifecycleServiceProvider::Kind::Gameplay>,
	.registerMonsterDeathListener       = RegisterMonsterDeath,
	.unregisterMonsterDeathListener     = UnregisterListener<LifecycleServiceProvider::Kind::MonsterDeath>,
	.isInGame                           = ThIsInGame,
	.isDebugModeEnabled                 = ThIsDebugModeEnabled,
	.executeConsoleCommand              = ThExecuteConsoleCommand,
	.getSessionPolicy                   = ThGetSessionPolicy,
};

const char* GameplayEventName(L::GameplayEventKind kind) noexcept {
	switch (kind) {
	case L::GameplayEventKind::GameJoined: return "GameJoined";
	case L::GameplayEventKind::GameLeft: return "GameLeft";
	case L::GameplayEventKind::LocalPlayerReady: return "LocalPlayerReady";
	case L::GameplayEventKind::ActChanged: return "ActChanged";
	case L::GameplayEventKind::LevelChanged: return "LevelChanged";
	case L::GameplayEventKind::PlayerResurrected: return "PlayerResurrected";
	case L::GameplayEventKind::PlayerLevelChanged: return "PlayerLevelChanged";
	case L::GameplayEventKind::QuestCompleted: return "QuestCompleted";
	default: return "Unknown";
	}
}

unsigned long CurrentThreadId() noexcept {
#ifdef _WIN32
	return GetCurrentThreadId();
#else
	return 0;
#endif
}

void LogGameplayEvent(const L::GameplayEvent& event) noexcept {
	try {
		std::string line = Format("OL-LIFECYCLE event=%s tid=%lu gen=%llu player=%u prev=%d curr=%d",
		                          GameplayEventName(event.kind), CurrentThreadId(),
		                          static_cast<unsigned long long>(event.sessionGeneration), event.playerId,
		                          event.previousValue, event.currentValue);
		if (event.kind == L::GameplayEventKind::QuestCompleted) {
			line += Format(" diff=%u quest=%u", event.difficulty, event.questRecordId);
		}
		Log(core::LogLevel::Info, line);
	} catch (...) {
	}
}

bool IsDeadMode(uint32_t mode) noexcept {
	return mode == 0 || mode == 0x11;
}

const char* KindWhat(LifecycleServiceProvider::Kind kind) noexcept {
	switch (kind) {
	case LifecycleServiceProvider::Kind::DataTables: return "data-tables-loaded";
	case LifecycleServiceProvider::Kind::Gameplay: return "gameplay lifecycle";
	default: return "monster-death";
	}
}

}

LifecycleServiceProvider::LifecycleServiceProvider() {
	auto&           state = DevSession();
	std::lock_guard lock(state.mutex);
	if (core::Core::Active() == nullptr) {
		state.standaloneOwner = this;
	}
}

LifecycleServiceProvider::~LifecycleServiceProvider() {
	auto&           state = DevSession();
	std::lock_guard lock(state.mutex);
	devSessionHooks_ = {};
	if (state.standaloneOwner == this) {
		state.standaloneOwner = nullptr;
	}
}

const void* LifecycleServiceProvider::Table() const noexcept {
	return &g_table;
}

const void* LifecycleServiceProvider::TableForVersion(uint32_t version) const noexcept {
	if (version == D2RL::LifecycleService::AbiVersion) {
		return &g_table;
	}
	if (version == D2RL::LifecycleServiceV2::AbiVersion) {
		return &g_table_v2;
	}
	return nullptr;
}

void LifecycleServiceProvider::SetDevSessionHooks(const DevSessionHooks& hooks) noexcept {
	auto&           state = DevSession();
	std::lock_guard lock(state.mutex);
	devSessionHooks_ = hooks;
}

Result LifecycleServiceProvider::Register(const D2RL::PluginContext* context, Kind kind, uint32_t gameplayKind,
                                          AnyCallback callback, void* userData, L::ListenerHandle* handle) noexcept {
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		// Listeners are registered from D2RLoaderLoadPlugin only.
		if (use.Snapshot().state != OwnerState::Loading) {
			return Result::Busy;
		}
		auto registration          = std::make_shared<Registration>();
		registration->owner        = use.Snapshot().key;
		registration->kind         = kind;
		registration->gameplayKind = gameplayKind;
		registration->callback     = callback;
		registration->userData     = userData;
		std::lock_guard lock(mutex_);
		registration->handle = nextHandle_++;
		registrations_.push_back(registration);
		*handle = registration->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result LifecycleServiceProvider::Unregister(const D2RL::PluginContext* context, Kind kind, L::ListenerHandle handle) noexcept {
	if (context == nullptr || handle == L::InvalidHandle) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::unique_lock lock(mutex_);
		const auto it = std::find_if(registrations_.begin(), registrations_.end(),
		                             [&](const auto& registration) { return registration->handle == handle; });
		if (it == registrations_.end() || (*it)->kind != kind) {
			return Result::NotFound;
		}
		std::shared_ptr<Registration> registration = *it;
		if (!(registration->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		registration->state = RegistrationState::Closing;
		registrations_.erase(it);
		// A listener may remove itself from its own callback without waiting.
		if (t_current != registration.get()) {
			registration->inFlight.idle.wait(lock, [&] { return registration->inFlight.count == 0; });
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

bool LifecycleServiceProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const auto& registration : registrations_) {
		if (registration->owner == owner && registration->state == RegistrationState::Staged) {
			registration->state = RegistrationState::Active;
		}
	}
	return true;
}

void LifecycleServiceProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const auto& registration : registrations_) {
		if (registration->owner == owner) {
			registration->state = RegistrationState::Closing;
		}
	}
}

void LifecycleServiceProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(registrations_, [&](const auto& registration) { return registration->owner == owner; });
}

size_t LifecycleServiceProvider::RegistrationCount() const {
	std::lock_guard lock(mutex_);
	return registrations_.size();
}

size_t LifecycleServiceProvider::RegistrationCount(const core::OwnerKey& owner) const {
	std::lock_guard lock(mutex_);
	return static_cast<size_t>(std::count_if(registrations_.begin(), registrations_.end(),
	                                         [&](const auto& registration) { return registration->owner == owner; }));
}

template <typename Invoke>
void LifecycleServiceProvider::Dispatch(Kind kind, uint32_t gameplayKind, const char* what, Invoke&& invoke) noexcept {
	if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire)) {
		return;
	}
	try {
		std::vector<std::shared_ptr<Registration>> snapshot;
		{
			std::lock_guard lock(mutex_);
			for (const auto& registration : registrations_) {
				if (registration->state == RegistrationState::Active && registration->kind == kind
				    && registration->callback != nullptr
				    && (kind != Kind::Gameplay || registration->gameplayKind == gameplayKind)) {
					snapshot.push_back(registration);
				}
			}
		}
		for (const auto& registration : snapshot) {
			OwnerUse use = AcquirePublishedOwner(registration->owner);
			if (!use) {
				continue;
			}
			{
				std::lock_guard lock(mutex_);
				if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire)
				    || registration->state != RegistrationState::Active) {
					continue;
				}
				++registration->inFlight.count;
				++activeDispatches_;
			}
			++t_dispatchDepth;
			struct DispatchGuard {
				LifecycleServiceProvider* self;
				~DispatchGuard() noexcept {
					--t_dispatchDepth;
					std::lock_guard lock(self->mutex_);
					if (--self->activeDispatches_ == 0) {
						self->shutdownIdle_.notify_all();
					}
				}
			} dispatchGuard {this};
			const Registration* previous = t_current;
			t_current                    = registration.get();
			const D2RL::PluginContext* context = registration->owner.context;
			api::FaultCapture fault;
			const bool ok = Guarded([&] { invoke(*registration, context); }, &fault);
			t_current     = previous;
			{
				std::lock_guard lock(mutex_);
				if (--registration->inFlight.count == 0) {
					registration->inFlight.idle.notify_all();
				}
			}
			if (!ok) {
				Log(core::LogLevel::Error,
				    Format("Plugin '%s' %s listener raised a structured exception.", PluginIdOf(context), what));
				use.Release();
				ReportRuntimeFault(context, Format("A %s listener raised a structured exception.", what), &fault);
			}
		}
	} catch (...) {
		const char* name = kind == Kind::DataTables ? "Data-table" : kind == Kind::Gameplay ? "Gameplay" : "Monster-death";
		Log(core::LogLevel::Error,
		    Format("%s lifecycle callback dispatch failed with an unexpected exception.", name));
	}
}

void LifecycleServiceProvider::BeginDataTablesLoad() noexcept {
	ready_.store(false);
}

void LifecycleServiceProvider::DispatchDataTablesLoaded() noexcept {
	const uint64_t revision = revision_.fetch_add(1) + 1;
	ready_.store(true);
	const L::DataTablesLoadedEvent event {L::DataTablesLoadedEventSize, 0, revision};
	Dispatch(Kind::DataTables, 0, KindWhat(Kind::DataTables), [&](const Registration& registration, const D2RL::PluginContext* context) {
		reinterpret_cast<L::DataTablesLoadedCallback>(registration.callback)(context, &event, registration.userData);
	});
}

uint64_t LifecycleServiceProvider::DataTablesRevision() const noexcept {
	return revision_.load();
}

bool LifecycleServiceProvider::DataTablesReady() const noexcept {
	return ready_.load();
}

void LifecycleServiceProvider::DispatchGameplayEvent(const L::GameplayEvent& event) noexcept {
	Dispatch(Kind::Gameplay, static_cast<uint32_t>(event.kind), KindWhat(Kind::Gameplay),
	         [&](const Registration& registration, const D2RL::PluginContext* context) {
		         reinterpret_cast<L::GameplayEventCallback>(registration.callback)(context, &event, registration.userData);
	         });
}

uint64_t LifecycleServiceProvider::NextSessionGeneration() noexcept {
	uint64_t current = session_.load(std::memory_order_acquire);
	uint64_t next    = 0;
	do {
		next = current + 1 != 0 ? current + 1 : 1;
	} while (!session_.compare_exchange_weak(current, next, std::memory_order_acq_rel, std::memory_order_acquire));
	return next;
}

void LifecycleServiceProvider::BeginGameSession() noexcept {
	std::lock_guard lock(sessionMutex_);
	if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire)) {
		return;
	}
	// A late create for the game the poll already joined keeps that game's generation.
	if (!(pollInGameLocked_ && hostDestroyEpoch_ == pollSeenDestroyEpoch_)) {
		NextSessionGeneration();
	}
	hostInGameLocked_ = true;
	hostInGame_.store(true, std::memory_order_release);
	++hostCreateEpoch_;
}

void LifecycleServiceProvider::DispatchGameJoined() noexcept {
	L::GameplayEvent event {};
	event.structSize        = sizeof(event);
	event.kind              = L::GameplayEventKind::GameJoined;
	event.sessionGeneration = session_.load();
	DispatchGameplayEvent(event);
}

void LifecycleServiceProvider::DispatchGameLeft() noexcept {
	L::GameplayEvent event {};
	event.structSize        = sizeof(event);
	event.kind              = L::GameplayEventKind::GameLeft;
	event.sessionGeneration = session_.load();
	DispatchGameplayEvent(event);
}

void LifecycleServiceProvider::EndGameSession() noexcept {
	std::lock_guard lock(sessionMutex_);
	hostInGameLocked_ = false;
	hostInGame_.store(false, std::memory_order_release);
	++hostDestroyEpoch_;
}

void LifecycleServiceProvider::Shutdown() noexcept {
	{
		std::unique_lock lock(mutex_);
		stopping_.store(true, std::memory_order_release);
		// A listener (or its fault handler) that shuts the service down cannot wait for its own dispatch.
		if (t_dispatchDepth == 0) {
			shutdownIdle_.wait(lock, [&] { return activeDispatches_ == 0; });
		}
		shutdown_.store(true, std::memory_order_release);
	}
	std::lock_guard lock(sessionMutex_);
	hostInGameLocked_ = false;
	pollInGameLocked_ = false;
	hostInGame_.store(false, std::memory_order_release);
	pollInGame_.store(false, std::memory_order_release);
}

void LifecycleServiceProvider::OnGameCreate(uint32_t hostSessionId) noexcept {
	(void)hostSessionId;
	BeginGameSession();
	DispatchGameJoined();
}

void LifecycleServiceProvider::OnGameDestroy(uint32_t hostSessionId) noexcept {
	(void)hostSessionId;
	DispatchGameLeft();
	EndGameSession();
}

void LifecycleServiceProvider::DispatchMonsterDeath(const L::MonsterDeathEvent& event) noexcept {
	L::MonsterDeathEvent copy = event;
	copy.structSize           = L::MonsterDeathEventSize;
	copy.flags                = 0;
	Dispatch(Kind::MonsterDeath, 0, KindWhat(Kind::MonsterDeath),
	         [&](const Registration& registration, const D2RL::PluginContext* context) {
		         reinterpret_cast<L::MonsterDeathCallback>(registration.callback)(context, &copy, registration.userData);
	         });
}

uint64_t LifecycleServiceProvider::SessionGeneration() const noexcept {
	return session_.load(std::memory_order_acquire);
}

void LifecycleServiceProvider::PollGameplay(const GameplaySnapshot& snapshot) noexcept {
	if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire) || !snapshot.valid
	    || polling_) {
		return;
	}
	polling_ = true;
	struct PollingReset {
		bool& flag;
		~PollingReset() { flag = false; }
	} pollingReset {polling_};

	bool clearPollInGame = false;
	try {
		std::vector<L::GameplayEvent> pending;
		auto emit = [&](L::GameplayEventKind kind, uint32_t playerId, int32_t previous, int32_t current,
		                uint32_t difficulty = 0, uint32_t quest = 0) {
			L::GameplayEvent event {};
			event.structSize        = L::GameplayEventSize;
			event.flags             = 0;
			event.kind              = kind;
			event.playerId          = playerId;
			event.sessionGeneration = tracked_.sessionGeneration;
			event.previousValue     = previous;
			event.currentValue      = current;
			event.difficulty        = difficulty;
			event.questRecordId     = quest;
			pending.push_back(event);
		};

		{
			std::lock_guard lock(sessionMutex_);
			if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire)) {
				return;
			}
			const uint64_t createEpoch  = hostCreateEpoch_;
			const uint64_t destroyEpoch = hostDestroyEpoch_;
			const bool     hostActive   = hostInGameLocked_;

			if (tracked_.retiredGame != 0
			    && (snapshot.game != tracked_.retiredGame || (createEpoch != tracked_.seenCreateEpoch && hostActive))) {
				tracked_.retiredGame = 0;
			}
			const uintptr_t effectiveGame =
			    tracked_.retiredGame != 0 && snapshot.game == tracked_.retiredGame ? 0 : snapshot.game;

			const bool wasInGame     = tracked_.game != 0;
			const bool hostCreated   = createEpoch != tracked_.seenCreateEpoch;
			const bool hostDestroyed = destroyEpoch != tracked_.seenDestroyEpoch;
			const bool forcedLeave   = wasInGame && hostDestroyed;

			uintptr_t nextGame   = effectiveGame;
			uintptr_t newRetired = tracked_.retiredGame;
			// The host ended a game, with no newer one open, before the client pointer cleared:
			// retire the stale pointer whether the poll had joined it or missed the create/end pair.
			if (hostDestroyed && !hostActive && effectiveGame != 0
			    && (wasInGame ? effectiveGame == tracked_.game : hostCreated)) {
				nextGame   = 0;
				newRetired = effectiveGame;
			}
			const bool sessionChanged = nextGame != tracked_.game || forcedLeave;

			if (sessionChanged) {
				const uint64_t leftGeneration  = tracked_.sessionGeneration;
				const uint64_t prevCreateEpoch = tracked_.seenCreateEpoch;
				if (wasInGame) {
					emit(L::GameplayEventKind::GameLeft, tracked_.hasPlayer ? tracked_.playerId : L::InvalidUnitId, 0, 0);
				}
				uint64_t generation = 0;
				if (nextGame != 0 && hostCreated && hostActive) {
					generation = session_.load(std::memory_order_acquire);
					if (generation == leftGeneration) {
						generation = NextSessionGeneration();
					}
				} else {
					generation = NextSessionGeneration();
				}
				tracked_                  = Tracked {};
				tracked_.seenCreateEpoch  = nextGame != 0 ? createEpoch : prevCreateEpoch;
				tracked_.seenDestroyEpoch = destroyEpoch;
				tracked_.retiredGame      = newRetired;
				tracked_.game             = nextGame;
				pollSeenDestroyEpoch_     = destroyEpoch;
				if (nextGame != 0) {
					tracked_.sessionGeneration = generation;
					pollInGameLocked_          = true;
					pollInGame_.store(true, std::memory_order_release);
					emit(L::GameplayEventKind::GameJoined, L::InvalidUnitId, 0, 0);
				} else {
					clearPollInGame = wasInGame;
				}
			} else if (wasInGame && hostCreated) {
				// A server create arrived after the client poll already joined this same game.
				tracked_.seenCreateEpoch = createEpoch;
			} else if (!wasInGame && !hostCreated) {
				// A pending create stays unseen so the game it opens reuses BeginGameSession's generation.
				tracked_.seenDestroyEpoch = destroyEpoch;
				pollSeenDestroyEpoch_     = destroyEpoch;
			} else if (!wasInGame && !hostActive) {
				// A create and destroy that both landed outside any polled game are consumed together.
				tracked_.seenCreateEpoch  = createEpoch;
				tracked_.seenDestroyEpoch = destroyEpoch;
				tracked_.retiredGame      = newRetired;
				pollSeenDestroyEpoch_     = destroyEpoch;
			}
		}

		if (tracked_.game != 0) {
			if (!snapshot.hasPlayer) {
				Tracked fresh;
				fresh.game              = tracked_.game;
				fresh.sessionGeneration = tracked_.sessionGeneration;
				fresh.seenCreateEpoch   = tracked_.seenCreateEpoch;
				fresh.seenDestroyEpoch  = tracked_.seenDestroyEpoch;
				fresh.retiredGame       = tracked_.retiredGame;
				tracked_                = fresh;
			} else if (!tracked_.hasPlayer || tracked_.playerId != snapshot.playerId) {
				const uint32_t player = snapshot.playerId;
				tracked_.hasPlayer    = true;
				tracked_.playerId     = player;
				tracked_.act          = snapshot.act;
				tracked_.level        = snapshot.level;
				tracked_.charLevel    = snapshot.characterLevel;
				tracked_.mode         = snapshot.mode;
				// Completions present when the player appears are the baseline, not events.
				for (size_t d = 0; d < 3; ++d) {
					tracked_.questsBaselined[d] = snapshot.hasQuests[d];
					if (snapshot.hasQuests[d]) {
						tracked_.quests[d] = snapshot.quests[d];
					}
				}
				emit(L::GameplayEventKind::LocalPlayerReady, player, 0, 0);
				if (snapshot.act >= 0) {
					emit(L::GameplayEventKind::ActChanged, player, -1, snapshot.act);
				}
				if (snapshot.level >= 0) {
					emit(L::GameplayEventKind::LevelChanged, player, -1, snapshot.level);
				}
			} else {
				const uint32_t player = snapshot.playerId;
				if (snapshot.act >= 0 && snapshot.act != tracked_.act) {
					emit(L::GameplayEventKind::ActChanged, player, tracked_.act, snapshot.act);
					tracked_.act = snapshot.act;
				}
				if (snapshot.level >= 0 && snapshot.level != tracked_.level) {
					emit(L::GameplayEventKind::LevelChanged, player, tracked_.level, snapshot.level);
					tracked_.level = snapshot.level;
				}
				if (snapshot.characterLevel >= 0) {
					if (tracked_.charLevel >= 0 && snapshot.characterLevel != tracked_.charLevel) {
						emit(L::GameplayEventKind::PlayerLevelChanged, player, tracked_.charLevel, snapshot.characterLevel);
					}
					tracked_.charLevel = snapshot.characterLevel;
				}
				// A difficulty whose buffer is missing this frame keeps its baseline; a newly present one is baselined silently.
				for (uint32_t difficulty = 0; difficulty < 3; ++difficulty) {
					if (!snapshot.hasQuests[difficulty]) {
						continue;
					}
					if (tracked_.questsBaselined[difficulty]) {
						for (uint32_t quest = 0; quest < 48; ++quest) {
							const bool was = (tracked_.quests[difficulty][quest] & QuestPrimaryGoalDone) != 0;
							const bool is  = (snapshot.quests[difficulty][quest] & QuestPrimaryGoalDone) != 0;
							if (!was && is) {
								emit(L::GameplayEventKind::QuestCompleted, player, 0, 0, difficulty, quest);
							}
						}
					}
					tracked_.quests[difficulty]          = snapshot.quests[difficulty];
					tracked_.questsBaselined[difficulty] = true;
				}
				if (IsDeadMode(tracked_.mode) && !IsDeadMode(snapshot.mode)) {
					emit(L::GameplayEventKind::PlayerResurrected, player, 0, 0);
				}
				tracked_.mode = snapshot.mode;
			}
		}

		for (const auto& event : pending) {
			if (stopping_.load(std::memory_order_acquire) || shutdown_.load(std::memory_order_acquire)) {
				break;
			}
			LogGameplayEvent(event);
			DispatchGameplayEvent(event);
		}
	} catch (...) {
		Log(core::LogLevel::Error, "Gameplay poll failed with an unexpected exception.");
	}
	// Cleared only after GameLeft ran, so its listeners still count as in game.
	if (clearPollInGame) {
		std::lock_guard lock(sessionMutex_);
		pollInGameLocked_ = false;
		pollInGame_.store(false, std::memory_order_release);
	}
}

}
