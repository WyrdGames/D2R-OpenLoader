#include <openloader/gamedata/encounters.h>

#include <openloader/core/core.h>
#include <openloader/core/fault.h>
#include <openloader/gamedata/gamedata.h>

#include <excpt.h>

#include <cstdio>
#include <string>

namespace openloader::gamedata {

namespace EN = D2RL::Encounters;

namespace {

constexpr uint32_t RequiredRegistrationSize = 0x30;
constexpr uint32_t RequiredSpawnStructSize  = 0x20;
constexpr uint32_t MaxTestCloneCount        = 32;
constexpr uint32_t UnsupportedModifierBits  = 0x81f9fc1f; // ~SupportedModifierMask

template <typename Callback, typename Request, typename Decision>
EN::Result GuardedDecide(Callback callback, const D2RL::PluginContext* context, const Request* request, Decision* decision,
                         void* userData, api::FaultCapture* fault) noexcept {
	__try {
		return callback(context, request, decision, userData);
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return EN::Result::CallbackFault;
	}
}

EncounterProvider* Provider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->Encounters() : nullptr;
}

EN::Result __cdecl RegisterProviderEntry(const D2RL::PluginContext* context, const EN::ProviderRegistration* registration,
                                         EN::ProviderHandle* handle) noexcept {
	EncounterProvider* provider = Provider();
	return provider != nullptr ? provider->RegisterProvider(context, registration, handle) : EN::Result::Unavailable;
}

EN::Result __cdecl UnregisterProviderEntry(const D2RL::PluginContext* context, EN::ProviderHandle handle) noexcept {
	EncounterProvider* provider = Provider();
	return provider != nullptr ? provider->UnregisterProvider(context, handle) : EN::Result::Unavailable;
}

EN::Result __cdecl RunTestSpawnEntry(const D2RL::PluginContext* context, D2R::Game::Client* client,
                                     const EN::TestSpawnRequest* request, EN::TestSpawnResult* result) noexcept {
	EncounterProvider* provider = Provider();
	return provider != nullptr ? provider->RunTestSpawn(context, client, request, result) : EN::Result::Unavailable;
}

// Reference static table, size 0x20, version 1.
const D2RL::EncounterService ServiceTable {
	D2RL::EncounterServiceSize, D2RL::EncounterService::AbiVersion, &RegisterProviderEntry, &UnregisterProviderEntry,
	&RunTestSpawnEntry,
};

}

EncounterProvider::EncounterProvider(GameDataServices& services) noexcept : services_(services) {}

const void* EncounterProvider::Table() const noexcept {
	const GameData game = services_.Game();
	return game.runtime != nullptr && game.encounters != nullptr ? &ServiceTable : nullptr;
}

bool EncounterProvider::HasProvider() const {
	std::lock_guard lock(mutex_);
	return provider_.has_value();
}

bool EncounterProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	if (provider_ && provider_->owner == owner && provider_->activity == Activity::Registered) {
		provider_->activity = Activity::Active;
	}
	return true;
}

void EncounterProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	if (provider_ && provider_->owner == owner) {
		provider_->activity = Activity::Quiesced;
	}
}

void EncounterProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	if (provider_ && provider_->owner == owner) {
		provider_.reset();
	}
}

EN::Result EncounterProvider::RegisterProvider(const D2RL::PluginContext* context, const EN::ProviderRegistration* registration,
                                               EN::ProviderHandle* handle) noexcept {
	if (context == nullptr || registration == nullptr || handle == nullptr) {
		return EN::Result::InvalidArgument;
	}
	if (registration->structSize < RequiredRegistrationSize || registration->decideHerald == nullptr
	    || registration->decideBoss == nullptr) {
		return EN::Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use) {
			return EN::Result::OwnerInactive;
		}
		std::lock_guard lock(mutex_);
		if (provider_) {
			return EN::Result::Busy;
		}
		Registration record;
		record.context      = context;
		record.owner        = use.Snapshot().key;
		record.decideHerald = registration->decideHerald;
		record.decideBoss   = registration->decideBoss;
		record.userData     = registration->userData;
		record.handle       = nextHandle_++;
		provider_           = record;
		*handle             = record.handle;
		return EN::Result::Success;
	} catch (...) {
		return EN::Result::Unavailable;
	}
}

EN::Result EncounterProvider::UnregisterProvider(const D2RL::PluginContext* context, EN::ProviderHandle handle) noexcept {
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return EN::Result::OwnerInactive;
		}
		std::lock_guard lock(mutex_);
		if (!provider_ || provider_->handle != handle) {
			return EN::Result::NotFound;
		}
		if (!(provider_->owner == use.Snapshot().key)) {
			return EN::Result::OwnerMismatch;
		}
		provider_.reset();
		return EN::Result::Success;
	} catch (...) {
		return EN::Result::Unavailable;
	}
}

std::optional<EncounterProvider::Registration> EncounterProvider::ActiveSnapshot() const {
	std::lock_guard lock(mutex_);
	if (provider_ && provider_->activity == Activity::Active) {
		return provider_;
	}
	return std::nullopt;
}

void EncounterProvider::ReportCallbackFault(const D2RL::PluginContext* context, const char* text,
                                            const api::FaultCapture& fault) noexcept {
	try {
		core::Core& core = services_.Core();
		const char* id   = context != nullptr && context->pluginId != nullptr && context->pluginId[0] != '\0'
		                       ? context->pluginId
		                       : "unknown";
		char        line[512];
		std::snprintf(line, sizeof(line), "Plugin %s failed in its encounter provider.", id);
		core.Log().Write(core::LogLevel::Error, line);
		// The reference fault report is titled "Plugin callback failed".
		core.HandleRuntimeFault(context, text, &fault);
	} catch (...) {
	}
}

bool EncounterProvider::DecideHerald(int32_t levelId, uint32_t act, int32_t heraldTier, int32_t originalMonsterIndex,
                                     uint32_t flags, EN::HeraldDecision& decision) noexcept {
	try {
		const auto provider = ActiveSnapshot();
		if (!provider || provider->decideHerald == nullptr) {
			return false;
		}
		core::OwnerUse use = services_.Core().Owners().AcquirePublished(provider->context);
		if (!use || !(use.Snapshot().key == provider->owner)) {
			return false;
		}
		const EN::HeraldRequest request {EN::HeraldRequestSize, flags, act, heraldTier, levelId, originalMonsterIndex, {0, 0}};
		decision                         = EN::HeraldDecision {};
		decision.structSize              = EN::HeraldDecisionSize;
		decision.replacementMonsterIndex = -1;
		api::FaultCapture fault;
		const EN::Result  result =
			GuardedDecide(provider->decideHerald, provider->context, &request, &decision, provider->userData, &fault);
		if (result != EN::Result::Success) {
			if (result == EN::Result::CallbackFault) {
				use.Release();
				ReportCallbackFault(provider->context, "A Herald encounter callback failed while running.", fault);
			}
			return false;
		}
		return decision.structSize >= EN::HeraldDecisionSize;
	} catch (...) {
		return false;
	}
}

bool EncounterProvider::DecideBoss(uint32_t difficulty, int32_t levelId, int32_t monsterIndex, int32_t heraldTier,
                                   uint32_t flags, EN::BossDecision& decision) noexcept {
	try {
		const auto provider = ActiveSnapshot();
		if (!provider || provider->decideBoss == nullptr) {
			return false;
		}
		core::OwnerUse use = services_.Core().Owners().AcquirePublished(provider->context);
		if (!use || !(use.Snapshot().key == provider->owner)) {
			return false;
		}
		const EN::BossRequest request {EN::BossRequestSize, flags, monsterIndex, heraldTier, levelId, difficulty, {0, 0}};
		decision            = EN::BossDecision {};
		decision.structSize = EN::BossDecisionSize;
		api::FaultCapture fault;
		const EN::Result  result =
			GuardedDecide(provider->decideBoss, provider->context, &request, &decision, provider->userData, &fault);
		if (result != EN::Result::Success) {
			if (result == EN::Result::CallbackFault) {
				use.Release();
				ReportCallbackFault(provider->context, "A boss encounter callback failed while running.", fault);
			}
			return false;
		}
		return decision.structSize >= EN::BossDecisionSize;
	} catch (...) {
		return false;
	}
}

bool EncounterProvider::IsModifierPolicyValid(const EN::ModifierPolicy& policy) noexcept {
	return (policy.allowedModifierMask & UnsupportedModifierBits) == 0 && policy.allowedAuraMask < 0x400
	       && policy.maxModifiers < 10 && policy.minModifiers <= policy.maxModifiers && policy.minAuras <= policy.maxAuras
	       && policy.maxAuras < 3 && policy.maxAuraLevel < 100 && static_cast<uint32_t>(policy.damageBoostPercent) < 10001;
}

EN::Result EncounterProvider::RunTestSpawn(const D2RL::PluginContext* context, D2R::Game::Client* client,
                                           const EN::TestSpawnRequest* request, EN::TestSpawnResult* result) noexcept {
	if (context == nullptr || request == nullptr || result == nullptr) {
		return EN::Result::InvalidArgument;
	}
	if (request->structSize < RequiredSpawnStructSize || result->structSize < RequiredSpawnStructSize) {
		return EN::Result::InvalidArgument;
	}
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.encounters == nullptr) {
		return EN::Result::Unavailable;
	}
	if (!game.runtime->OnGameThread() || game.runtime->ScheduledGame() == nullptr) {
		return EN::Result::Busy;
	}
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use) {
			return EN::Result::OwnerInactive;
		}
		if (client == nullptr) {
			return EN::Result::InvalidArgument;
		}
		EncounterGame&  encounters = *game.encounters;
		EncounterTarget target;
		switch (encounters.ResolveTarget(client, target)) {
		case EncounterTargetStatus::Ready: break;
		case EncounterTargetStatus::NotInGame: return EN::Result::NotInGame;
		case EncounterTargetStatus::NotTerrorZone: return EN::Result::NotTerrorZone;
		case EncounterTargetStatus::NoHeraldTier: return EN::Result::NoHeraldTier;
		}
		if (target.heraldTier < 1) {
			return EN::Result::NoHeraldTier;
		}

		int32_t     monsterIndex = request->monsterIndex;
		uint32_t    requested    = 0;
		uint32_t    spawned      = 0;
		HeraldSpawn herald;
		switch (request->action) {
		case EN::TestAction::BossClones:
		case EN::TestAction::HeraldBossGroup: {
			if (monsterIndex < 0 || !encounters.MonsterExists(target, monsterIndex) || request->count == 0
			    || request->count > MaxTestCloneCount) {
				return EN::Result::InvalidArgument;
			}
			EN::BossDecision decision {};
			const EN::ModifierPolicy* policy = nullptr;
			if (request->action == EN::TestAction::HeraldBossGroup) {
				if (!DecideBoss(target.difficulty, target.levelId, monsterIndex, target.heraldTier, EN::RequestForced, decision)
				    || !IsModifierPolicyValid(decision.modifiers)) {
					return EN::Result::InvalidArgument;
				}
				policy = &decision.modifiers;
			}
			spawned   = encounters.SpawnBossGroup(target, monsterIndex, request->count, policy);
			requested = request->count + 1;
			break;
		}
		case EN::TestAction::HeraldReplacement: {
			// The reference call passes class 0 as the original monster; the
			// request's index is only the result's default.
			const HeraldDecider decider {
			    [](void* self, int32_t levelId, uint32_t act, int32_t tier, int32_t original, uint32_t flags,
			       EN::HeraldDecision& decision) noexcept {
				    return static_cast<EncounterProvider*>(self)->DecideHerald(levelId, act, tier, original, flags, decision);
			    },
			    this};
			if (encounters.SpawnHeraldReplacement(target, request->act, 0, decider, monsterIndex, herald)) {
				spawned = 1;
			}
			if (!herald.report.empty()) {
				services_.Core().Log().Write(core::LogLevel::Info, herald.report);
			}
			requested = 1;
			break;
		}
		default: return EN::Result::InvalidArgument;
		}

		EN::TestSpawnResult out {};
		out.structSize          = EN::TestSpawnResultSize;
		out.requestedCount      = requested;
		out.spawnedCount        = spawned;
		out.heraldTier          = target.heraldTier;
		out.levelId             = target.levelId;
		out.monsterIndex        = monsterIndex;
		out.monsterDataFlags    = herald.monsterDataFlags;
		out.uniqueModifierCount = herald.uniqueModifierCount;
		out.flags               = herald.healthBoostCapped ? EN::TestSpawnHealthBoostCapped : 0;
		out.uniqueModifierMask  = herald.uniqueModifierMask;
		*result                 = out;
		return spawned != 0 ? EN::Result::Success : EN::Result::SpawnFailed;
	} catch (...) {
		services_.Core().Log().Write(core::LogLevel::Warn, "Encounter test group setup failed.");
		return EN::Result::SpawnFailed;
	}
}

}
