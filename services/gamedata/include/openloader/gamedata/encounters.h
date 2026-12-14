#pragma once

#include <openloader/api/fault_capture.h>
#include <openloader/core/services.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/encounters.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace openloader::gamedata {

class GameDataServices;

// Where runTestSpawn acts: the requesting player's server game and level.
struct EncounterTarget {
	void*    game       = nullptr;
	void*    player     = nullptr;
	void*    client     = nullptr;
	int32_t  levelId    = 0;
	int32_t  heraldTier = 0;
	uint8_t  difficulty = 0;
};

enum class EncounterTargetStatus : uint32_t {
	Ready,
	NotInGame,     // no game, no player unit, no path or no client room (Result::NotInGame)
	NotTerrorZone, // no level, or its monster region is not a Terror Zone (Result::NotTerrorZone)
	NoHeraldTier,  // heraldTier < 1 (Result::NoHeraldTier)
};

// Output of a herald replacement spawn.
struct HeraldSpawn {
	uint16_t monsterDataFlags    = 0;
	uint8_t  uniqueModifierCount = 0;
	bool     healthBoostCapped   = false;
	uint32_t uniqueModifierMask  = 0;
	std::string report; // the "Herald replacement ..." line, empty when not replaced
};

// The Herald decision the spawn asks.
struct HeraldDecider {
	bool (*decide)(void* self, int32_t levelId, uint32_t act, int32_t heraldTier, int32_t originalMonsterIndex,
	               uint32_t flags, D2RL::Encounters::HeraldDecision& decision) noexcept;
	void* self;
};

// Game access for the Encounter service. Every call runs on the game thread.
class EncounterGame {
public:
	virtual ~EncounterGame() = default;
	// Resolves client to its game, player, level and Herald tier in the order
	// runTestSpawn checks them.
	[[nodiscard]] virtual EncounterTargetStatus ResolveTarget(D2R::Game::Client* client, EncounterTarget& target) noexcept = 0;
	// The monstats row exists in the game's data bank ( -> game, with.
	[[nodiscard]] virtual bool MonsterExists(const EncounterTarget& target, int32_t monsterIndex) noexcept = 0;
	// forced at the player's position for originalMonsterIndex;
	// monsterIndex receives the class spawned when the spawn is attempted.
	[[nodiscard]] virtual bool SpawnHeraldReplacement(const EncounterTarget& target, uint32_t act,
	                                                  int32_t originalMonsterIndex, const HeraldDecider& decider,
	                                                  int32_t& monsterIndex, HeraldSpawn& spawn) noexcept = 0;
	// A boss of monsterIndex with count clones near the player;
	// heraldGroup applies policy. Returns the units created.
	[[nodiscard]] virtual uint32_t SpawnBossGroup(const EncounterTarget& target, int32_t monsterIndex, uint32_t count,
	                                              const D2RL::Encounters::ModifierPolicy* policy) noexcept = 0;
};

class EncounterProvider final : public core::ServiceProvider {
public:
	explicit EncounterProvider(GameDataServices& services) noexcept;
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Encounter; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	// The owner's provider becomes active.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	// The owner's provider stops receiving decisions.
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	// The owner's provider is removed.
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Service entry points.
	D2RL::Encounters::Result RegisterProvider(const D2RL::PluginContext* context,
	                                          const D2RL::Encounters::ProviderRegistration* registration,
	                                          D2RL::Encounters::ProviderHandle* handle) noexcept;
	D2RL::Encounters::Result UnregisterProvider(const D2RL::PluginContext* context,
	                                            D2RL::Encounters::ProviderHandle handle) noexcept;
	D2RL::Encounters::Result RunTestSpawn(const D2RL::PluginContext* context, D2R::Game::Client* client,
	                                      const D2RL::Encounters::TestSpawnRequest* request,
	                                      D2RL::Encounters::TestSpawnResult* result) noexcept;

	// Decision dispatch called by the game hooks. False keeps the native
	// behaviour: no active provider, an inactive owner, a failing callback or a
	// decision whose structSize shrank..
	bool DecideHerald(int32_t levelId, uint32_t act, int32_t heraldTier, int32_t originalMonsterIndex, uint32_t flags,
	                  D2RL::Encounters::HeraldDecision& decision) noexcept;
	bool DecideBoss(uint32_t difficulty, int32_t levelId, int32_t monsterIndex, int32_t heraldTier, uint32_t flags,
	                D2RL::Encounters::BossDecision& decision) noexcept;

	[[nodiscard]] static bool IsModifierPolicyValid(const D2RL::Encounters::ModifierPolicy& policy) noexcept;

	[[nodiscard]] bool HasProvider() const;

private:
	enum class Activity : uint8_t { Registered = 0, Active = 1, Quiesced = 2 };
	struct Registration {
		const D2RL::PluginContext*       context = nullptr;
		core::OwnerKey                   owner;
		D2RL::Encounters::ProviderHandle handle       = 0;
		D2RL::Encounters::DecideHeraldFn decideHerald = nullptr;
		D2RL::Encounters::DecideBossFn   decideBoss   = nullptr;
		void*                            userData     = nullptr;
		Activity                         activity     = Activity::Registered;
	};

	// The provider while it is active.
	std::optional<Registration> ActiveSnapshot() const;
	void                        ReportCallbackFault(const D2RL::PluginContext* context, const char* text,
	                                                const api::FaultCapture& fault) noexcept;

	GameDataServices&           services_;
	mutable std::mutex          mutex_;
	std::optional<Registration> provider_;
	uint64_t                    nextHandle_ = 1;
};

}
