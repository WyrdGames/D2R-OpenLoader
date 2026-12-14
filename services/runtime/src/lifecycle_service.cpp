#include <openloader/runtime/detail/common.h>

#include <algorithm>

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

// The registration whose callback this thread is running .
thread_local const LifecycleServiceProvider::Registration* t_current = nullptr;

LifecycleServiceProvider* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->lifecycle : nullptr;
}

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

const char* KindWhat(LifecycleServiceProvider::Kind kind) noexcept {
	switch (kind) {
	case LifecycleServiceProvider::Kind::DataTables: return "data-tables-loaded";
	case LifecycleServiceProvider::Kind::Gameplay: return "gameplay lifecycle";
	default: return "monster-death";
	}
}

}

LifecycleServiceProvider::LifecycleServiceProvider()  = default;
LifecycleServiceProvider::~LifecycleServiceProvider() = default;

const void* LifecycleServiceProvider::Table() const noexcept {
	return &g_table;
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
	if (shutdown_.load()) {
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
				if (registration->state != RegistrationState::Active) {
					continue;
				}
				++registration->inFlight.count;
			}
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

void LifecycleServiceProvider::BeginGameSession() noexcept {
	if (shutdown_.load()) {
		return;
	}
	session_.fetch_add(1);
	inGame_.store(true);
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
	inGame_.store(false);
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
	return session_.load();
}

void LifecycleServiceProvider::PollGameplay(const GameplaySnapshot& snapshot) noexcept {
	std::vector<L::GameplayEvent> pending;
	auto emit = [&](L::GameplayEventKind kind, uint32_t playerId, int32_t previous, int32_t current, uint32_t difficulty = 0,
	                uint32_t quest = 0) {
		L::GameplayEvent event {};
		event.structSize        = L::GameplayEventSize;
		event.flags             = 0;
		event.kind              = kind;
		event.playerId          = playerId;
		event.sessionGeneration = session_.load();
		event.previousValue     = previous;
		event.currentValue      = current;
		event.difficulty        = difficulty;
		event.questRecordId     = quest;
		pending.push_back(event);
	};
	auto resetPlayer = [&] {
		const uintptr_t game = tracked_.game;
		tracked_             = Tracked {};
		tracked_.game        = game;
	};

	if (snapshot.game != tracked_.game) {
		if (tracked_.game != 0) {
			emit(L::GameplayEventKind::GameLeft, tracked_.hasPlayer ? tracked_.playerId : L::InvalidUnitId, 0, 0);
		}
		uint64_t next = session_.load() + 1;
		if (next == 0) {
			next = 1;
		}
		session_.store(next);
		tracked_      = Tracked {};
		tracked_.game = snapshot.game;
		if (snapshot.game != 0) {
			emit(L::GameplayEventKind::GameJoined, L::InvalidUnitId, 0, 0);
		}
	}

	if (snapshot.game == 0 || !snapshot.hasPlayer) {
		resetPlayer();
	} else if (!tracked_.hasPlayer || tracked_.playerId != snapshot.playerId) {
		tracked_.hasPlayer = true;
		tracked_.playerId  = snapshot.playerId;
		tracked_.quests    = snapshot.quests; // completions so far are the baseline
		tracked_.act       = snapshot.act;
		tracked_.level     = snapshot.level;
		tracked_.charLevel = snapshot.characterLevel;
		tracked_.mode      = snapshot.mode;
		emit(L::GameplayEventKind::LocalPlayerReady, snapshot.playerId, 0, 0);
		emit(L::GameplayEventKind::ActChanged, snapshot.playerId, -1, snapshot.act);
		if (snapshot.level >= 0) {
			emit(L::GameplayEventKind::LevelChanged, snapshot.playerId, -1, snapshot.level);
		}
	} else {
		const uint32_t player = snapshot.playerId;
		if (snapshot.act != tracked_.act) {
			emit(L::GameplayEventKind::ActChanged, player, tracked_.act, snapshot.act);
		}
		if (snapshot.level >= 0 && snapshot.level != tracked_.level) {
			emit(L::GameplayEventKind::LevelChanged, player, tracked_.level, snapshot.level);
		}
		if (snapshot.characterLevel >= 0 && tracked_.charLevel >= 0 && snapshot.characterLevel != tracked_.charLevel) {
			emit(L::GameplayEventKind::PlayerLevelChanged, player, tracked_.charLevel, snapshot.characterLevel);
		}
		for (uint32_t difficulty = 0; difficulty < 3; ++difficulty) {
			for (uint32_t quest = 0; quest < 48; ++quest) {
				const bool was = (tracked_.quests[difficulty][quest] & QuestPrimaryGoalDone) != 0;
				const bool is  = (snapshot.quests[difficulty][quest] & QuestPrimaryGoalDone) != 0;
				if (!was && is) {
					emit(L::GameplayEventKind::QuestCompleted, player, 0, 0, difficulty, quest);
				}
			}
		}
		const bool wasDead = tracked_.mode == 0 || tracked_.mode == 0x11;
		const bool isDead  = snapshot.mode == 0 || snapshot.mode == 0x11;
		if (wasDead && !isDead) {
			emit(L::GameplayEventKind::PlayerResurrected, player, 0, 0);
		}
		tracked_.act       = snapshot.act;
		tracked_.level     = snapshot.level;
		tracked_.charLevel = snapshot.characterLevel;
		tracked_.mode      = snapshot.mode;
		tracked_.quests    = snapshot.quests;
	}

	for (const auto& event : pending) {
		DispatchGameplayEvent(event);
	}
}

}
