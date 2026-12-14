#include <openloader/gamedata/encounters.h>

#include "gamedata_test_support.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstring>

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;

namespace EN = D2RL::Encounters;

namespace {

class FakeEncounterGame final : public EncounterGame {
public:
	EncounterTargetStatus status = EncounterTargetStatus::Ready;
	EncounterTarget       target;
	bool                  monsterExists = true;
	bool                  heraldCreated = true;
	int32_t               heraldMonster = 700;
	HeraldSpawn           herald {0x0a, 3, true, 0x60, "Herald replacement created: test"};
	uint32_t              bossSpawned = 0;

	int                      resolveCalls = 0;
	uint32_t                 lastAct      = 0;
	int32_t                  lastOriginal = -1;
	bool                     lastDecided  = false;
	uint32_t                 lastCount    = 0;
	bool                     lastHadPolicy = false;
	EN::ModifierPolicy       lastPolicy {};

	EncounterTargetStatus ResolveTarget(D2R::Game::Client* client, EncounterTarget& out) noexcept override {
		++resolveCalls;
		out        = target;
		out.client = client;
		return status;
	}
	bool MonsterExists(const EncounterTarget&, int32_t) noexcept override { return monsterExists; }
	bool SpawnHeraldReplacement(const EncounterTarget& at, uint32_t act, int32_t original, const HeraldDecider& decider,
	                            int32_t& monsterIndex, HeraldSpawn& spawn) noexcept override {
		lastAct      = act;
		lastOriginal = original;
		EN::HeraldDecision decision {};
		decision.structSize = EN::HeraldDecisionSize;
		lastDecided = decider.decide(decider.self, at.levelId, act, at.heraldTier, original, EN::RequestForced, decision);
		if (!heraldCreated) {
			return false;
		}
		monsterIndex = heraldMonster;
		spawn        = herald;
		return true;
	}
	uint32_t SpawnBossGroup(const EncounterTarget&, int32_t, uint32_t count, const EN::ModifierPolicy* policy) noexcept override {
		lastCount     = count;
		lastHadPolicy = policy != nullptr;
		if (policy != nullptr) {
			lastPolicy = *policy;
		}
		return bossSpawned;
	}
};

struct Callbacks {
	EN::Result         heraldResult = EN::Result::Success;
	EN::Result         bossResult   = EN::Result::Success;
	uint32_t           shrinkTo     = 0;
	bool               raise        = false;
	int                heraldCalls  = 0;
	int                bossCalls    = 0;
	EN::HeraldRequest  heraldRequest {};
	EN::BossRequest    bossRequest {};
	EN::HeraldDecision heraldPrefill {};
	EN::BossDecision   bossPrefill {};
	EN::ModifierPolicy bossPolicy {EN::SupportedModifierMask, 1, 2, 0x3, 0, 1, 50, 100};
};

EN::Result __cdecl DecideHeraldCallback(const D2RL::PluginContext*, const EN::HeraldRequest* request,
                                        EN::HeraldDecision* decision, void* userData) noexcept {
	auto& state = *static_cast<Callbacks*>(userData);
	++state.heraldCalls;
	state.heraldRequest = *request;
	state.heraldPrefill = *decision;
	decision->flags     = EN::HeraldDecisionReplace;
	decision->replacementMonsterIndex = 42;
	if (state.shrinkTo != 0) {
		decision->structSize = state.shrinkTo;
	}
	if (state.raise) {
		RaiseException(0xE0001237, 0, 0, nullptr);
	}
	return state.heraldResult;
}

EN::Result __cdecl DecideBossCallback(const D2RL::PluginContext*, const EN::BossRequest* request, EN::BossDecision* decision,
                                      void* userData) noexcept {
	auto& state = *static_cast<Callbacks*>(userData);
	++state.bossCalls;
	state.bossRequest = *request;
	state.bossPrefill = *decision;
	decision->flags      = EN::BossDecisionApplyHeraldModifiers;
	decision->cloneCount = 4;
	decision->modifiers  = state.bossPolicy;
	if (state.shrinkTo != 0) {
		decision->structSize = state.shrinkTo;
	}
	if (state.raise) {
		RaiseException(0xE0001238, 0, 0, nullptr);
	}
	return state.bossResult;
}

struct Fixture {
	TestHost          host;
	FakeEncounterGame game;
	Callbacks         callbacks;
	TestOwner*        owner = nullptr;
	int               clientStorage = 0;

	explicit Fixture(bool publish = false) {
		GameData data;
		data.encounters = &game;
		host.Bind(data);
		owner = &host.AddOwner("test.owner", publish);
		game.target.levelId    = 110;
		game.target.heraldTier = 2;
		game.target.difficulty = 1;
	}
	EncounterProvider&         Provider() { return host.Services().Encounters(); }
	const D2RL::PluginContext* Ctx() const { return &owner->context; }
	D2R::Game::Client*         Client() { return reinterpret_cast<D2R::Game::Client*>(&clientStorage); }
	EN::ProviderRegistration   Registration() {
		return {EN::ProviderRegistrationSize, 0, &DecideHeraldCallback, &DecideBossCallback, &callbacks, {0, 0}};
	}
	EN::Result Register(EN::ProviderHandle& handle) {
		const auto registration = Registration();
		return Provider().RegisterProvider(Ctx(), &registration, &handle);
	}
	// Registered while loading, then published: the provider is active.
	EN::ProviderHandle Activate() {
		EN::ProviderHandle handle = 0;
		CHECK(Register(handle) == EN::Result::Success);
		CHECK(host.Publish(*owner));
		return handle;
	}
	EN::Result Spawn(EN::TestAction action, int32_t monsterIndex, uint32_t count, EN::TestSpawnResult& result) {
		const EN::TestSpawnRequest request {EN::TestSpawnRequestSize, action, monsterIndex, count, 3, {0, 0, 0}};
		result            = EN::TestSpawnResult {};
		result.structSize = EN::TestSpawnResultSize;
		return Provider().RunTestSpawn(Ctx(), Client(), &request, &result);
	}
};

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::Encounter, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	host.Bind(GameData {});
	CHECK(host.Services().Encounters().Table() == nullptr);
	FakeEncounterGame game;
	GameData          data;
	data.encounters = &game;
	host.Bind(data);
	CHECK(host.Services().Encounters().Table() != nullptr);
	host.Services().Unbind();
	CHECK(host.Services().Encounters().Table() == nullptr);
}

GAMEDATA_TEST(QueryServiceReturnsTable) {
	Fixture     f(true);
	const auto* service = f.host.Get<D2RL::EncounterService>(*f.owner);
	CHECK(service != nullptr);
	CHECK_EQ(service->serviceSize, 32u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(D2RL::HasEncounterServiceField(service, D2RL::EncounterServiceRequiredSize));

	const auto         registration = f.Registration();
	EN::ProviderHandle handle       = 0;
	CHECK(service->registerProvider(f.Ctx(), &registration, &handle) == EN::Result::Success);
	CHECK_EQ(handle, EN::ProviderHandle {1});
	CHECK(service->unregisterProvider(f.Ctx(), handle) == EN::Result::Success);
	CHECK(service->runTestSpawn(f.Ctx(), nullptr, nullptr, nullptr) == EN::Result::InvalidArgument);
}

GAMEDATA_TEST(RegisterProviderResultCodes) {
	Fixture            f;
	auto&              p            = f.Provider();
	auto               registration = f.Registration();
	EN::ProviderHandle handle       = 0;
	CHECK(p.RegisterProvider(nullptr, &registration, &handle) == EN::Result::InvalidArgument);
	CHECK(p.RegisterProvider(f.Ctx(), nullptr, &handle) == EN::Result::InvalidArgument);
	CHECK(p.RegisterProvider(f.Ctx(), &registration, nullptr) == EN::Result::InvalidArgument);
	registration.structSize = 0x2f;
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &handle) == EN::Result::InvalidArgument);
	registration              = f.Registration();
	registration.decideHerald = nullptr;
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &handle) == EN::Result::InvalidArgument);
	registration            = f.Registration();
	registration.decideBoss = nullptr;
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &handle) == EN::Result::InvalidArgument);

	D2RL::PluginContext stranger {};
	registration = f.Registration();
	CHECK(p.RegisterProvider(&stranger, &registration, &handle) == EN::Result::OwnerInactive);
	CHECK_EQ(handle, EN::ProviderHandle {0});

	// flags and reserved are not checked in v1.
	registration.flags       = 0xffffffff;
	registration.reserved[1] = 9;
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &handle) == EN::Result::Success);
	CHECK_EQ(handle, EN::ProviderHandle {1});
	CHECK(p.HasProvider());

	// One provider at a time, whoever asks.
	auto&              other = f.host.AddOwner("other.owner");
	EN::ProviderHandle second = 0;
	CHECK(p.RegisterProvider(&other.context, &registration, &second) == EN::Result::Busy);
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &second) == EN::Result::Busy);
	CHECK_EQ(second, EN::ProviderHandle {0});

	// A quiesced owner cannot register.
	CHECK(p.UnregisterProvider(f.Ctx(), handle) == EN::Result::Success);
	f.host.Quiesce(other);
	CHECK(p.RegisterProvider(&other.context, &registration, &second) == EN::Result::OwnerInactive);
	// Handles keep counting.
	CHECK(p.RegisterProvider(f.Ctx(), &registration, &second) == EN::Result::Success);
	CHECK_EQ(second, EN::ProviderHandle {2});
}

GAMEDATA_TEST(UnregisterProviderResultCodes) {
	Fixture            f;
	auto&              p      = f.Provider();
	EN::ProviderHandle handle = 0;
	CHECK(f.Register(handle) == EN::Result::Success);
	D2RL::PluginContext stranger {};
	CHECK(p.UnregisterProvider(&stranger, handle) == EN::Result::OwnerInactive);
	CHECK(p.UnregisterProvider(f.Ctx(), handle + 1) == EN::Result::NotFound);
	auto& other = f.host.AddOwner("other.owner");
	CHECK(p.UnregisterProvider(&other.context, handle) == EN::Result::OwnerMismatch);
	CHECK(p.UnregisterProvider(f.Ctx(), handle) == EN::Result::Success);
	CHECK(!p.HasProvider());
	CHECK(p.UnregisterProvider(f.Ctx(), handle) == EN::Result::NotFound);
}

GAMEDATA_TEST(HeraldDecisionDispatch) {
	Fixture f;
	auto&   p = f.Provider();
	EN::HeraldDecision decision {};
	CHECK(!p.DecideHerald(110, 2, 3, 600, 0, decision)); // no provider

	f.Activate();
	CHECK(p.DecideHerald(110, 2, 3, 600, EN::RequestForced, decision));
	CHECK_EQ(f.callbacks.heraldCalls, 1);
	const auto& request = f.callbacks.heraldRequest;
	CHECK_EQ(request.structSize, 32u);
	CHECK_EQ(request.flags, EN::RequestForced);
	CHECK_EQ(request.act, 2u);
	CHECK_EQ(request.heraldTier, 3);
	CHECK_EQ(request.levelId, 110);
	CHECK_EQ(request.originalMonsterIndex, 600);
	CHECK_EQ(request.reserved[0] | request.reserved[1], 0u);
	const auto& prefill = f.callbacks.heraldPrefill;
	CHECK_EQ(prefill.structSize, 0x48u);
	CHECK_EQ(prefill.flags, 0u);
	CHECK_EQ(prefill.replacementMonsterIndex, -1);
	CHECK_EQ(prefill.minionCount, 0u);
	CHECK_EQ(prefill.modifiers.allowedModifierMask, 0u);
	CHECK_EQ(decision.replacementMonsterIndex, 42);
	CHECK_EQ(decision.flags, EN::HeraldDecisionReplace);

	// A decision whose structSize shrank is ignored.
	f.callbacks.shrinkTo = 0x40;
	CHECK(!p.DecideHerald(110, 2, 3, 600, 0, decision));
	f.callbacks.shrinkTo = 0;

	// A plain failure keeps native behaviour without a fault.
	f.callbacks.heraldResult = EN::Result::InvalidArgument;
	CHECK(!p.DecideHerald(110, 2, 3, 600, 0, decision));
	CHECK(!f.host.log.Contains("failed in its encounter provider"));

	// CallbackFault is logged and reported as a runtime fault.
	f.callbacks.heraldResult = EN::Result::CallbackFault;
	CHECK(!p.DecideHerald(110, 2, 3, 600, 0, decision));
	CHECK(f.host.log.Contains("Plugin test.owner failed in its encounter provider."));
	CHECK(f.host.log.Contains("A Herald encounter callback failed while running."));
}

GAMEDATA_TEST(BossDecisionDispatch) {
	Fixture f;
	auto&   p = f.Provider();
	f.Activate();
	EN::BossDecision decision {};
	CHECK(p.DecideBoss(2, 120, 333, 4, 0, decision));
	const auto& request = f.callbacks.bossRequest;
	CHECK_EQ(request.structSize, 32u);
	CHECK_EQ(request.flags, 0u);
	CHECK_EQ(request.monsterIndex, 333);
	CHECK_EQ(request.heraldTier, 4);
	CHECK_EQ(request.levelId, 120);
	CHECK_EQ(request.difficulty, 2u);
	CHECK_EQ(f.callbacks.bossPrefill.structSize, 0x40u);
	CHECK_EQ(f.callbacks.bossPrefill.cloneCount, 0u);
	CHECK_EQ(decision.cloneCount, 4u);

	f.callbacks.shrinkTo = 0x3f;
	CHECK(!p.DecideBoss(2, 120, 333, 4, 0, decision));
	f.callbacks.shrinkTo = 0;

	f.callbacks.bossResult = EN::Result::CallbackFault;
	CHECK(!p.DecideBoss(2, 120, 333, 4, 0, decision));
	CHECK(f.host.log.Contains("Plugin test.owner failed in its encounter provider."));
	CHECK(f.host.log.Contains("A boss encounter callback failed while running."));
}

GAMEDATA_TEST(HeraldCallbackRaisesStructuredException) {
	Fixture f;
	f.Activate();
	f.callbacks.raise = true;
	EN::HeraldDecision decision {};
	CHECK(!f.Provider().DecideHerald(110, 2, 3, 600, 0, decision));
	CHECK(f.host.log.Contains("Plugin test.owner failed in its encounter provider."));
	CHECK(f.host.log.Contains("faulted in A Herald encounter callback failed while running."));
	CHECK_EQ(f.host.Core().Owners().UseCount(f.Ctx()), 0u);

	// The fault quiesced the owner, so the callback is not entered again.
	CHECK(!f.Provider().DecideHerald(110, 2, 3, 600, 0, decision));
	CHECK_EQ(f.callbacks.heraldCalls, 1);
	f.host.Unload(*f.owner);
	CHECK(!f.Provider().HasProvider());
}

GAMEDATA_TEST(BossCallbackRaisesStructuredException) {
	Fixture f;
	f.Activate();
	f.callbacks.raise = true;
	EN::BossDecision decision {};
	CHECK(!f.Provider().DecideBoss(2, 120, 333, 4, 0, decision));
	CHECK(f.host.log.Contains("Plugin test.owner failed in its encounter provider."));
	CHECK(f.host.log.Contains("faulted in A boss encounter callback failed while running."));
	CHECK_EQ(f.host.Core().Owners().UseCount(f.Ctx()), 0u);

	CHECK(!f.Provider().DecideBoss(2, 120, 333, 4, 0, decision));
	CHECK_EQ(f.callbacks.bossCalls, 1);
	f.host.Unload(*f.owner);
	CHECK(!f.Provider().HasProvider());
}

GAMEDATA_TEST(ProviderActivityFollowsOwner) {
	// Registered after publication: the reference publish hook never ran for it,
	// so it stays inactive.
	{
		Fixture            f(true);
		EN::ProviderHandle handle = 0;
		CHECK(f.Register(handle) == EN::Result::Success);
		EN::HeraldDecision decision {};
		CHECK(!f.Provider().DecideHerald(1, 1, 1, 1, 0, decision));
		CHECK_EQ(f.callbacks.heraldCalls, 0);
	}
	// Quiesce stops decisions; finalize removes the provider.
	{
		Fixture f;
		f.Activate();
		EN::BossDecision decision {};
		CHECK(f.Provider().DecideBoss(0, 1, 1, 1, 0, decision));
		f.host.Quiesce(*f.owner);
		CHECK(!f.Provider().DecideBoss(0, 1, 1, 1, 0, decision));
		CHECK_EQ(f.callbacks.bossCalls, 1);
		CHECK(f.Provider().HasProvider());
		f.host.Unload(*f.owner);
		CHECK(!f.Provider().HasProvider());

		auto&              next         = f.host.AddOwner("next.owner", false);
		const auto         registration = f.Registration();
		EN::ProviderHandle handle       = 0;
		CHECK(f.Provider().RegisterProvider(&next.context, &registration, &handle) == EN::Result::Success);
	}
}

GAMEDATA_TEST(ModifierPolicyLimits) {
	const EN::ModifierPolicy good {EN::SupportedModifierMask, 0, 9, EN::SupportedAuraMask, 0, 2, 99, 10000};
	CHECK(EncounterProvider::IsModifierPolicyValid(good));
	CHECK(EncounterProvider::IsModifierPolicyValid(EN::ModifierPolicy {}));
	auto bad = good;
	bad.allowedModifierMask |= 1;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.allowedAuraMask = 0x400;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.maxModifiers = 10;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.minModifiers = 3; bad.maxModifiers = 2;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.maxAuras = 3;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.minAuras = 2; bad.maxAuras = 1;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.maxAuraLevel = 100;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.damageBoostPercent = 10001;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
	bad = good; bad.damageBoostPercent = -1;
	CHECK(!EncounterProvider::IsModifierPolicyValid(bad));
}

GAMEDATA_TEST(RunTestSpawnValidation) {
	Fixture f(true);
	auto&   p = f.Provider();
	EN::TestSpawnRequest request {EN::TestSpawnRequestSize, EN::TestAction::BossClones, 5, 2, 1, {0, 0, 0}};
	EN::TestSpawnResult  result {};
	result.structSize = EN::TestSpawnResultSize;
	CHECK(p.RunTestSpawn(nullptr, f.Client(), &request, &result) == EN::Result::InvalidArgument);
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), nullptr, &result) == EN::Result::InvalidArgument);
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, nullptr) == EN::Result::InvalidArgument);
	request.structSize = 0x1f;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	request.structSize = EN::TestSpawnRequestSize;
	result.structSize  = 0x1f;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	result.structSize = EN::TestSpawnResultSize;

	f.host.runtime.gameThread = false;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::Busy);
	f.host.runtime.gameThread    = true;
	f.host.runtime.scheduledGame = nullptr;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::Busy);
	f.host.runtime.scheduledGame = &f.host.runtime;

	D2RL::PluginContext stranger {};
	CHECK(p.RunTestSpawn(&stranger, f.Client(), &request, &result) == EN::Result::OwnerInactive);
	CHECK(p.RunTestSpawn(f.Ctx(), nullptr, &request, &result) == EN::Result::InvalidArgument);
	CHECK_EQ(f.game.resolveCalls, 0);

	f.game.status = EncounterTargetStatus::NotInGame;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::NotInGame);
	f.game.status = EncounterTargetStatus::NotTerrorZone;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::NotTerrorZone);
	f.game.status = EncounterTargetStatus::NoHeraldTier;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::NoHeraldTier);
	f.game.status            = EncounterTargetStatus::Ready;
	f.game.target.heraldTier = 0;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::NoHeraldTier);
	f.game.target.heraldTier = 2;

	request.monsterIndex = -1;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	request.monsterIndex  = 5;
	f.game.monsterExists  = false;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	f.game.monsterExists = true;
	request.count        = 0;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	request.count = 33;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);
	request.action = static_cast<EN::TestAction>(9);
	request.count  = 2;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::InvalidArgument);

	// No early return wrote the result.
	CHECK_EQ(result.spawnedCount, 0u);
	CHECK_EQ(result.levelId, 0);

	// A quiesced owner is inactive.
	f.host.Quiesce(*f.owner);
	request.action = EN::TestAction::BossClones;
	CHECK(p.RunTestSpawn(f.Ctx(), f.Client(), &request, &result) == EN::Result::OwnerInactive);
}

GAMEDATA_TEST(RunTestSpawnBossClones) {
	Fixture             f(true);
	EN::TestSpawnResult result {};
	f.game.bossSpawned = 3;
	CHECK(f.Spawn(EN::TestAction::BossClones, 5, 2, result) == EN::Result::Success);
	CHECK_EQ(result.structSize, 32u);
	CHECK_EQ(result.requestedCount, 3u);
	CHECK_EQ(result.spawnedCount, 3u);
	CHECK_EQ(result.heraldTier, 2);
	CHECK_EQ(result.levelId, 110);
	CHECK_EQ(result.monsterIndex, 5);
	CHECK_EQ(f.game.lastCount, 2u);
	CHECK(!f.game.lastHadPolicy);

	f.game.bossSpawned = 0;
	CHECK(f.Spawn(EN::TestAction::BossClones, 5, 32, result) == EN::Result::SpawnFailed);
	CHECK_EQ(result.requestedCount, 33u);
	CHECK_EQ(result.spawnedCount, 0u);
}

GAMEDATA_TEST(RunTestSpawnHeraldBossGroup) {
	EN::TestSpawnResult result {};
	{
		Fixture f;
		f.game.bossSpawned = 5;
		CHECK(f.host.Publish(*f.owner));
		// Without an active provider the boss decision fails.
		CHECK(f.Spawn(EN::TestAction::HeraldBossGroup, 5, 4, result) == EN::Result::InvalidArgument);
	}

	Fixture g;
	g.game.bossSpawned = 5;
	g.Activate();
	CHECK(g.Spawn(EN::TestAction::HeraldBossGroup, 77, 4, result) == EN::Result::Success);
	CHECK_EQ(g.callbacks.bossRequest.flags, EN::RequestForced);
	CHECK_EQ(g.callbacks.bossRequest.difficulty, 1u);
	CHECK_EQ(g.callbacks.bossRequest.monsterIndex, 77);
	CHECK_EQ(g.callbacks.bossRequest.heraldTier, 2);
	CHECK_EQ(g.callbacks.bossRequest.levelId, 110);
	CHECK(g.game.lastHadPolicy);
	CHECK_EQ(g.game.lastPolicy.maxAuraLevel, 50u);
	CHECK_EQ(result.requestedCount, 5u);
	CHECK_EQ(result.spawnedCount, 5u);

	// An out-of-range policy is rejected before anything spawns.
	g.callbacks.bossPolicy.maxAuras = 3;
	g.game.lastCount                = 0;
	CHECK(g.Spawn(EN::TestAction::HeraldBossGroup, 77, 4, result) == EN::Result::InvalidArgument);
	CHECK_EQ(g.game.lastCount, 0u);
}

GAMEDATA_TEST(RunTestSpawnHeraldReplacement) {
	EN::TestSpawnResult result {};
	{
		Fixture f(true);
		CHECK(f.Spawn(EN::TestAction::HeraldReplacement, -1, 0, result) == EN::Result::Success);
		CHECK_EQ(f.game.lastAct, 3u);
		CHECK_EQ(f.game.lastOriginal, 0);
		CHECK(!f.game.lastDecided);
		CHECK_EQ(result.requestedCount, 1u);
		CHECK_EQ(result.spawnedCount, 1u);
		CHECK_EQ(result.monsterIndex, 700);
		CHECK_EQ(result.monsterDataFlags, uint16_t {0x0a});
		CHECK_EQ(result.uniqueModifierCount, uint8_t {3});
		CHECK_EQ(result.flags, EN::TestSpawnHealthBoostCapped);
		CHECK_EQ(result.uniqueModifierMask, 0x60u);

		f.game.heraldCreated = false;
		CHECK(f.Spawn(EN::TestAction::HeraldReplacement, 12, 0, result) == EN::Result::SpawnFailed);
		CHECK_EQ(result.requestedCount, 1u);
		CHECK_EQ(result.spawnedCount, 0u);
		CHECK_EQ(result.monsterIndex, 12);
		CHECK_EQ(result.flags, uint8_t {0});
	}

	// The spawn asks the active provider, forced, with original class 0.
	Fixture g;
	g.Activate();
	CHECK(g.Spawn(EN::TestAction::HeraldReplacement, 9, 0, result) == EN::Result::Success);
	CHECK(g.game.lastDecided);
	CHECK_EQ(g.callbacks.heraldCalls, 1);
	CHECK_EQ(g.callbacks.heraldRequest.originalMonsterIndex, 0);
	CHECK_EQ(g.callbacks.heraldRequest.flags, EN::RequestForced);
	CHECK_EQ(g.callbacks.heraldRequest.levelId, 110);
	CHECK_EQ(g.callbacks.heraldRequest.act, 3u);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
