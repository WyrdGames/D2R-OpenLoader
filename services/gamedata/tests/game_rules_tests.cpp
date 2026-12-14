#include <openloader/gamedata/game_rules.h>

#include "gamedata_test_support.h"

#include <map>
#include <vector>

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
using D2RL::GameRules::Result;

namespace {

struct FakeUnit {
	uint32_t unitId = 0;
	uint32_t seed0  = 0;
	uint32_t seed1  = 0;
	bool     item   = false;
};

class FakeUnits final : public GameUnits {
public:
	std::vector<FakeUnit*> units;
	void*                  localPlayer = nullptr;

	void* LocalPlayer() noexcept override { return localPlayer; }
	void* FindPlayer(uint32_t unitId) noexcept override {
		for (FakeUnit* unit : units) {
			if (!unit->item && unit->unitId == unitId) {
				return unit;
			}
		}
		return nullptr;
	}
	void* FindItem(const ItemIdentity& identity) noexcept override {
		for (FakeUnit* unit : units) {
			if (unit->item && unit->unitId == identity.unitId && unit->seed0 == identity.seed0 &&
			    unit->seed1 == identity.seed1) {
				return unit;
			}
		}
		return nullptr;
	}
	uint32_t PlayerUnitId(void* player) noexcept override { return static_cast<FakeUnit*>(player)->unitId; }
	bool     ReadItemIdentity(void* item, ItemIdentity& identity) noexcept override {
        const auto* unit = static_cast<FakeUnit*>(item);
        identity         = ItemIdentity {unit->unitId, unit->seed0, unit->seed1, 0};
        return unit->item;
	}
};

class FakeRules final : public GameRuleGame {
public:
	GameRead                                socketRead = GameRead::Ok;
	SocketItemFacts                         item;
	std::map<uint32_t, ItemRowFacts>        itemRows;
	std::map<uint32_t, ItemTypeSocketFacts> itemTypes;
	std::vector<CubeRecipeFacts>            recipes;
	std::map<uint32_t, bool>                socketProperties;
	std::map<uint32_t, bool>                itemTypesOfItem;
	bool                                    typeSupported = true;

	GameRead stackRead = GameRead::Ok;
	int32_t  stack     = 40;

	uint8_t                           gameBank = 3;
	uint8_t                           unitBank = 2;
	std::map<uint32_t, SkillRuleFacts> skills;
	GameRead                           skillRead = GameRead::Ok;
	bool                               gates[3]  = {true, true, true};
	int                                gateCalls = 0;
	bool                               hasSkill  = true;
	int32_t                            baseLevel = 3;
	int32_t                            bonusLevel = 5;
	int32_t                            cost      = 1;
	int32_t                            costCalcSeen  = 0;
	int32_t                            costLevelSeen = -1;
	int64_t                            points    = 2;
	bool                               allocSupported = true;
	int                                skillToken = 0;

	GameRead ReadSocketItem(void*, SocketItemFacts& out) noexcept override {
		out = item;
		return socketRead;
	}
	GameRead ReadItemRow(uint8_t, uint32_t row, ItemRowFacts& out) noexcept override {
		const auto it = itemRows.find(row);
		if (it == itemRows.end()) {
			return GameRead::Missing;
		}
		out = it->second;
		return GameRead::Ok;
	}
	GameRead ReadItemTypeSockets(uint8_t, uint32_t row, ItemTypeSocketFacts& out) noexcept override {
		const auto it = itemTypes.find(row);
		if (it == itemTypes.end()) {
			return GameRead::Missing;
		}
		out = it->second;
		return GameRead::Ok;
	}
	uint32_t CubeRecipeCount(uint8_t) noexcept override { return static_cast<uint32_t>(recipes.size()); }
	GameRead ReadCubeRecipe(uint8_t, uint32_t row, CubeRecipeFacts& out) noexcept override {
		if (row >= recipes.size()) {
			return GameRead::Missing;
		}
		out = recipes[row];
		return GameRead::Ok;
	}
	GameRead PropertyAddsSockets(uint8_t, uint32_t property, bool& adds) noexcept override {
		const auto it = socketProperties.find(property);
		if (it == socketProperties.end()) {
			adds = false;
			return GameRead::Missing;
		}
		adds = it->second;
		return GameRead::Ok;
	}
	GameRead ItemIsType(void*, uint32_t type, bool& is) noexcept override {
		if (!typeSupported) {
			return GameRead::Unsupported;
		}
		const auto it = itemTypesOfItem.find(type);
		is            = it != itemTypesOfItem.end() && it->second;
		return GameRead::Ok;
	}
	GameRead TotalMaxStack(void*, int32_t& maximum) noexcept override {
		maximum = stack;
		return stackRead;
	}
	uint8_t  GameBank(void*) noexcept override { return gameBank; }
	uint8_t  UnitBank(void*) noexcept override { return unitBank; }
	GameRead ReadSkillRules(uint8_t, uint32_t skillId, SkillRuleFacts& out) noexcept override {
		if (skillRead != GameRead::Ok) {
			return skillRead;
		}
		const auto it = skills.find(skillId);
		if (it == skills.end()) {
			return GameRead::Missing;
		}
		out = it->second;
		return GameRead::Ok;
	}
	GameRead SkillGate(uint32_t gate, void*, uint32_t, bool& passes) noexcept override {
		++gateCalls;
		passes = gates[gate];
		return allocSupported ? GameRead::Ok : GameRead::Unsupported;
	}
	GameRead PlayerSkill(void*, uint32_t, void*& skill) noexcept override {
		skill = hasSkill ? &skillToken : nullptr;
		return GameRead::Ok;
	}
	GameRead SkillLevel(void*, void* skill, bool withBonus, int32_t& level) noexcept override {
		CHECK(skill == &skillToken);
		level = withBonus ? bonusLevel : baseLevel;
		return GameRead::Ok;
	}
	GameRead EvaluateSkillCalc(uint8_t, void*, int32_t calc, uint32_t, int32_t level, int32_t& value) noexcept override {
		costCalcSeen  = calc;
		costLevelSeen = level;
		value         = cost;
		return GameRead::Ok;
	}
	GameRead UnitStat(void*, uint32_t stat, uint32_t layer, int64_t& value) noexcept override {
		CHECK_EQ(stat, 5u);
		CHECK_EQ(layer, 0u);
		value = points;
		return GameRead::Ok;
	}
};

constexpr uint32_t kSword = 10;
constexpr uint32_t kSkill = 54;

struct Fixture {
	TestHost                     host;
	FakeUnits                    units;
	FakeRules                    rules;
	FakeUnit                     itemUnit {100, 7, 8, true};
	FakeUnit                     playerUnit {1, 0, 0, false};
	TestOwner*                   owner   = nullptr;
	const D2RL::GameRuleService* service = nullptr;
	uint64_t                     item    = 0;
	uint64_t                     player  = 0;

	Fixture() {
		units.units = {&itemUnit, &playerUnit};
		GameData data;
		data.units     = &units;
		data.gameRules = &rules;
		host.Bind(data);
		owner   = &host.AddOwner("rules.owner");
		service = host.Get<D2RL::GameRuleService>(*owner);
		CHECK(service != nullptr);
		item   = host.Services().Handles().AcquireItem(owner->key, 100, 7, 8, 1);
		player = host.Services().Handles().AcquirePlayer(owner->key, 1);
		CHECK(item != 0 && player != 0);

		// A normal-quality item: gemsockets 4, 2x3 cells, type 3 with
		// MaxSockets 3/4/6 above levels 25 and 40.
		rules.item               = SocketItemFacts {2, kSword, 30, 2, 0, false, 0};
		rules.itemRows[kSword]   = ItemRowFacts {0x61, 0x61, 0x62, 0x63, 3, 2, 3, 4};
		rules.itemTypes[3]       = ItemTypeSocketFacts {{3, 4, 6}, {25, 40}};
		rules.skills[kSkill]     = SkillRuleFacts {0, -1};
	}
	const D2RL::PluginContext* ctx() const { return &owner->context; }

	uint32_t Sockets() {
		uint32_t maximum = 99;
		CHECK(service->getMaxSockets(ctx(), item, &maximum) == Result::Success);
		return maximum;
	}
	bool Allowed() {
		bool allowed = true;
		CHECK(service->canAllocateSkill(ctx(), player, kSkill, &allowed) == Result::Success);
		return allowed;
	}
};

// A recipe whose first output returns the input item (type 0xfe).
CubeRecipeFacts SocketRecipe(uint16_t inputFlags, uint32_t inputId) {
	CubeRecipeFacts recipe;
	recipe.enabled           = true;
	recipe.inputs[0].flags   = inputFlags;
	recipe.inputs[0].id      = inputId;
	recipe.outputs[0].type   = 0xfe;
	return recipe;
}

}

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::GameRule, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	FakeRules rules;
	FakeUnits units;
	GameData  data;
	data.gameRules = &rules;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::GameRule, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	data.units = &units;
	host.Bind(data);
	CHECK(host.Query(owner, D2RL::ServiceId::GameRule, 1, &table) == D2RL::ServiceQueryResult::Success);
}

GAMEDATA_TEST(QueryReturnsTable) {
	Fixture f;
	CHECK_EQ(f.service->serviceSize, 0x40u);
	CHECK_EQ(f.service->serviceVersion, 1u);
	CHECK(f.service->serviceSize >= D2RL::GameRuleServiceSize);
	CHECK(D2RL::HasGameRuleServiceField(f.service, D2RL::GameRuleServiceRequiredSize));
	CHECK(D2RL::HasGameRuleServiceField(f.service, GameRuleServiceV050Size));
	CHECK(f.service->getMaxSockets != nullptr && f.service->getTotalMaxStack != nullptr);
	CHECK(f.service->getRuntimeMaxSkillLevel != nullptr && f.service->canAllocateSkill != nullptr);
	const auto* full = reinterpret_cast<const GameRuleServiceV050*>(f.service);
	CHECK(full->getMaxSockets == f.service->getMaxSockets && full->canAllocateSkill == f.service->canAllocateSkill);
	CHECK(full->registerTownLevel != nullptr && full->registerTownRule != nullptr && full->unregisterTownRule != nullptr);
	const void* table = nullptr;
	CHECK(f.host.Query(*f.owner, D2RL::ServiceId::GameRule, 0, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
}

GAMEDATA_TEST(NullArguments) {
	Fixture  f;
	uint32_t maximum = 5;
	bool     allowed = true;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, nullptr) == Result::InvalidArgument);
	CHECK(f.service->getMaxSockets(nullptr, f.item, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	maximum = 5;
	CHECK(f.service->getTotalMaxStack(nullptr, f.item, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, nullptr) == Result::InvalidArgument);
	// Reference: a null context with an output pointer is CallbackFault.
	maximum = 5;
	CHECK(f.service->getRuntimeMaxSkillLevel(nullptr, kSkill, &maximum) == Result::CallbackFault);
	CHECK_EQ(maximum, 5u);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, nullptr) == Result::InvalidArgument);
	CHECK(f.service->getRuntimeMaxSkillLevel(nullptr, kSkill, nullptr) == Result::InvalidArgument);
	CHECK(f.service->canAllocateSkill(nullptr, f.player, kSkill, &allowed) == Result::CallbackFault);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, nullptr) == Result::InvalidArgument);
	CHECK(f.service->canAllocateSkill(nullptr, f.player, kSkill, nullptr) == Result::InvalidArgument);
	// Null handles.
	CHECK(f.service->getMaxSockets(f.ctx(), 0, &maximum) == Result::InvalidArgument);
	CHECK(f.service->canAllocateSkill(f.ctx(), 0, kSkill, &allowed) == Result::InvalidArgument);
	CHECK(!allowed);
}

GAMEDATA_TEST(ThreadChecks) {
	Fixture  f;
	uint32_t maximum = 0;
	bool     allowed = false;
	// UI thread only: reads work, canAllocateSkill needs the game callback.
	f.host.runtime.gameThread = false;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Success);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Busy);
	// Neither thread.
	f.host.runtime.uiThread = false;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Busy);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Busy);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Busy);
	// Game thread without a scheduled game.
	f.host.runtime.gameThread    = true;
	f.host.runtime.scheduledGame = nullptr;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Busy);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Busy);
	// Thread errors come before the owner check.
	f.host.Quiesce(*f.owner);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Busy);
}

GAMEDATA_TEST(OwnerTeardown) {
	Fixture  f;
	auto&    other   = f.host.AddOwner("rules.other");
	uint32_t maximum = 0;
	bool     allowed = false;
	// Quiesce drops the owner's handles.
	const size_t before = f.host.Services().Handles().Count();
	f.host.Quiesce(*f.owner);
	CHECK_EQ(f.host.Services().Handles().Count(), before - 2);
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::OwnerInactive);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::OwnerInactive);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::OwnerInactive);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::OwnerInactive);
	CHECK(f.service->getRuntimeMaxSkillLevel(&other.context, kSkill, &maximum) == Result::Success);
	f.host.Unload(*f.owner);
	CHECK_EQ(f.host.Services().Handles().Count(), before - 2);
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::OwnerInactive);
}

GAMEDATA_TEST(HandleErrors) {
	Fixture  f;
	auto&    other   = f.host.AddOwner("rules.other");
	uint32_t maximum = 0;
	bool     allowed = false;
	// Unknown handle, another owner's handle: StaleHandle.
	CHECK(f.service->getMaxSockets(f.ctx(), 0x7777, &maximum) == Result::StaleHandle);
	CHECK(f.service->getTotalMaxStack(&other.context, f.item, &maximum) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(&other.context, f.player, kSkill, &allowed) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(f.ctx(), 0x7777, kSkill, &allowed) == Result::StaleHandle);
	// The unit is gone.
	f.units.units.clear();
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::StaleHandle);
	// A new session makes old handles stale even when the unit is back.
	f.units.units                = {&f.itemUnit, &f.playerUnit};
	f.host.runtime.sessionToken = 2;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::StaleHandle);
}

GAMEDATA_TEST(MaxSocketsByLevelSizeAndQuality) {
	Fixture f;
	CHECK_EQ(f.Sockets(), 4u); // level 30: MaxSockets2 = 4
	f.rules.item.itemLevel = 25;
	CHECK_EQ(f.Sockets(), 3u); // not above the first threshold
	f.rules.item.itemLevel = 41;
	CHECK_EQ(f.Sockets(), 4u); // MaxSockets3 = 6, gemsockets 4
	f.rules.itemRows[kSword].gemSockets = 6;
	CHECK_EQ(f.Sockets(), 6u);
	f.rules.itemRows[kSword].invHeight = 4; // 8 cells, capped at 6
	CHECK_EQ(f.Sockets(), 6u);
	f.rules.itemRows[kSword].invHeight = 1; // 2 cells
	CHECK_EQ(f.Sockets(), 2u);
	f.rules.itemRows[kSword].invHeight = 3;
	f.rules.item.quality               = 4; // magic: at most 2
	CHECK_EQ(f.Sockets(), 2u);
	for (uint32_t quality : {5u, 6u, 7u, 8u, 9u}) {
		f.rules.item.quality = quality; // set, rare, unique, crafted, tempered
		CHECK_EQ(f.Sockets(), 1u);
	}
	f.rules.item.quality = 1; // low quality
	CHECK_EQ(f.Sockets(), 6u);
	f.rules.item.quality = 0;
	CHECK_EQ(f.Sockets(), 0u);
	f.rules.item.quality = 10;
	CHECK_EQ(f.Sockets(), 0u);
	f.rules.item.quality                = 2;
	f.rules.itemRows[kSword].gemSockets = 0;
	CHECK_EQ(f.Sockets(), 0u);
}

GAMEDATA_TEST(MaxSocketsMissingAndUnsupported) {
	Fixture f;
	f.rules.itemTypes.clear();
	CHECK_EQ(f.Sockets(), 0u);
	f.rules.itemRows.clear();
	CHECK_EQ(f.Sockets(), 0u);
	f.rules.socketRead = GameRead::Missing;
	CHECK_EQ(f.Sockets(), 0u);
	f.rules.socketRead = GameRead::Unsupported;
	uint32_t maximum   = 5;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Unavailable);
	CHECK_EQ(maximum, 0u);
}

GAMEDATA_TEST(MaxSocketsFromCubeRecipes) {
	Fixture f;
	f.rules.item.quality = 7; // unique: 1 from the quality rule
	CHECK_EQ(f.Sockets(), 1u);

	// A recipe on this exact base whose output mod adds sockets 3..3.
	CubeRecipeFacts recipe        = SocketRecipe(1, kSword);
	recipe.outputs[0].mods[0]     = CubeSocketMod {40, 0, 3, 3};
	f.rules.socketProperties[40]  = true;
	f.rules.socketProperties[41]  = false;
	f.rules.recipes.push_back(recipe);
	CHECK_EQ(f.Sockets(), 3u);
	// Capped at the base (gemsockets 4).
	f.rules.recipes[0].outputs[0].mods[0].max = 9;
	CHECK_EQ(f.Sockets(), 4u);
	// A property that does not set stat 194 gives nothing.
	f.rules.recipes[0].outputs[0].mods[0].property = 41;
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.recipes[0].outputs[0].mods[0].property = 40;
	// Disabled recipes and outputs that are not the input item are skipped.
	f.rules.recipes[0].enabled = false;
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.recipes[0].enabled        = true;
	f.rules.recipes[0].outputs[0].type = 1;
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.recipes[0].outputs[0].type = 0xfe;
	// Another base does not match.
	f.rules.recipes[0].inputs[0].id = kSword + 1;
	CHECK_EQ(f.Sockets(), 1u);
	// "any" input.
	f.rules.recipes[0].inputs[0].id = 0xffffffff;
	CHECK_EQ(f.Sockets(), 4u);
}

GAMEDATA_TEST(CubeOutputSocketCount) {
	Fixture         f;
	CubeRecipeFacts recipe   = SocketRecipe(1, kSword);
	recipe.outputs[0].flags  = 2;
	recipe.outputs[0].sockets = 6;
	f.rules.recipes.push_back(recipe);
	f.rules.item.quality = 2;
	CHECK_EQ(f.Sockets(), 4u); // min(6, base 4)
	f.rules.item.quality = 4;
	CHECK_EQ(f.Sockets(), 3u); // magic: at most 3 from the recipe
	f.rules.item.quality = 6;
	CHECK_EQ(f.Sockets(), 1u); // rare: 1
	// Output quality 9 replaces the item's quality: a unique gets 3, not 1.
	f.rules.item.quality                  = 7;
	f.rules.recipes[0].outputs[0].quality = 9;
	CHECK_EQ(f.Sockets(), 3u);
}

GAMEDATA_TEST(CubeInputConditions) {
	Fixture         f;
	f.rules.item.quality      = 7;
	CubeRecipeFacts recipe    = SocketRecipe(1, kSword);
	recipe.outputs[0].mods[0] = CubeSocketMod {40, 2, 0, 0};
	f.rules.socketProperties[40] = true;
	f.rules.recipes.push_back(recipe);
	auto& input = f.rules.recipes[0].inputs[0];
	CHECK_EQ(f.Sockets(), 2u);

	input.quality = 6; // needs rare
	CHECK_EQ(f.Sockets(), 1u);
	input.quality = 7;
	CHECK_EQ(f.Sockets(), 2u);
	input.quality = 0;

	input.flags = 1 | 0x8; // needs sockets
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.hasSockets = true;
	CHECK_EQ(f.Sockets(), 2u);
	input.flags = 1 | 0x4; // needs none
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.hasSockets = false;
	CHECK_EQ(f.Sockets(), 2u);

	input.flags = 1 | 0x10; // ethereal only
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.itemFlags = 0x400000;
	CHECK_EQ(f.Sockets(), 2u);
	input.flags = 1 | 0x20; // not ethereal
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.itemFlags = 0x4000000;
	CHECK_EQ(f.Sockets(), 2u);
	input.flags = 1 | 0x800; // not a runeword
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.itemFlags = 0;
	CHECK_EQ(f.Sockets(), 2u);

	input.flags = 1 | 0x100; // normal tier (code == normcode)
	CHECK_EQ(f.Sockets(), 2u);
	input.flags = 1 | 0x200; // exceptional
	CHECK_EQ(f.Sockets(), 1u);
	input.flags = 1 | 0x400; // elite
	CHECK_EQ(f.Sockets(), 1u);

	input.flags = 1 | 0x40; // level match: inputLevel == level - 1
	input.level = 0;
	CHECK_EQ(f.Sockets(), 1u);
	input.level = 5;
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.item.inputLevel = 4;
	CHECK_EQ(f.Sockets(), 2u);
}

GAMEDATA_TEST(CubeInputTypesAndTiers) {
	Fixture f;
	f.rules.item.quality         = 7;
	f.rules.socketProperties[40] = true;
	CubeRecipeFacts recipe       = SocketRecipe(2, 30);
	recipe.outputs[0].mods[0]    = CubeSocketMod {40, 3, 0, 0};
	f.rules.recipes.push_back(recipe);
	auto& input = f.rules.recipes[0].inputs[0];
	// Item type input.
	CHECK_EQ(f.Sockets(), 1u);
	f.rules.itemTypesOfItem[30] = true;
	CHECK_EQ(f.Sockets(), 3u);
	f.rules.typeSupported = false;
	uint32_t maximum      = 0;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Unavailable);
	f.rules.typeSupported = true;

	// Tier input (flag 0x80): an exceptional item matches its normal base.
	f.rules.itemRows[kSword] = ItemRowFacts {0x62, 0x61, 0x62, 0x63, 3, 2, 3, 4};
	f.rules.itemRows[20]     = ItemRowFacts {0x61, 0x61, 0x62, 0x63, 3, 2, 3, 4};
	f.rules.itemRows[21]     = ItemRowFacts {0x63, 0x61, 0x62, 0x63, 3, 2, 3, 4};
	input.flags              = 1 | 0x80;
	input.id                 = 20;
	CHECK_EQ(f.Sockets(), 3u);
	input.id = 21; // the elite does not
	CHECK_EQ(f.Sockets(), 1u);
	input.id = 99; // no such row
	CHECK_EQ(f.Sockets(), 1u);
	// An elite item matches all three tiers.
	f.rules.itemRows[kSword].code = 0x63;
	CHECK_EQ(f.Sockets(), 1u);
	input.id = 21;
	CHECK_EQ(f.Sockets(), 3u);
	input.id = 20;
	CHECK_EQ(f.Sockets(), 3u);
	// A normal item matches only itself.
	f.rules.itemRows[kSword].code = 0x61;
	CHECK_EQ(f.Sockets(), 3u);
	input.id = 21;
	CHECK_EQ(f.Sockets(), 1u);
}

GAMEDATA_TEST(TotalMaxStack) {
	Fixture  f;
	uint32_t maximum = 0;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Success);
	CHECK_EQ(maximum, 40u);
	f.rules.stack = -1;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Unavailable);
	CHECK_EQ(maximum, 0u);
	f.rules.stack     = 10;
	f.rules.stackRead = GameRead::Unsupported;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Unavailable);
}

GAMEDATA_TEST(RuntimeMaxSkillLevel) {
	Fixture  f;
	uint32_t maximum = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Success);
	CHECK_EQ(maximum, 20u); // maxlvl 0 -> 20
	f.rules.skills[kSkill].maxLevel = 35;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Success);
	CHECK_EQ(maximum, 35u);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill + 1, &maximum) == Result::NotFound);
	f.rules.skillRead = GameRead::Unsupported;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	f.rules.skillRead = GameRead::Ok;
	// No edition in the scheduled game.
	f.rules.gameBank = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);

	// UI thread: the local player's edition, only with a session.
	f.host.runtime.gameThread = false;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	f.units.localPlayer = &f.playerUnit;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Success);
	CHECK_EQ(maximum, 35u);
	f.rules.unitBank = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	f.rules.unitBank             = 2;
	f.host.runtime.sessionToken = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
}

GAMEDATA_TEST(CanAllocateSkill) {
	Fixture f;
	CHECK(f.Allowed()); // cost 1 (no calc), 2 points, level 3 < 20
	CHECK_EQ(f.rules.gateCalls, 3);
	f.rules.points = 0;
	CHECK(!f.Allowed());
	f.rules.points = 2;

	// Gates short-circuit in order.
	f.rules.gateCalls = 0;
	f.rules.gates[0]  = false;
	CHECK(!f.Allowed());
	CHECK_EQ(f.rules.gateCalls, 1);
	f.rules.gates[0] = true;
	f.rules.gates[2] = false;
	CHECK(!f.Allowed());
	f.rules.gates[2] = true;

	// At the max level.
	f.rules.skills[kSkill].maxLevel = 3;
	CHECK(!f.Allowed());
	f.rules.skills[kSkill].maxLevel = 4;
	CHECK(f.Allowed());

	// The skpoints calc runs at the bonus level.
	f.rules.skills[kSkill].pointCostCalc = 12;
	f.rules.cost                         = 2;
	CHECK(f.Allowed());
	CHECK_EQ(f.rules.costCalcSeen, 12);
	CHECK_EQ(f.rules.costLevelSeen, 5);
	f.rules.cost = 3;
	CHECK(!f.Allowed());
	f.rules.cost = -1;
	CHECK(!f.Allowed());
	// Without the skill: levels 0.
	f.rules.cost     = 1;
	f.rules.hasSkill = false;
	CHECK(f.Allowed());
	CHECK_EQ(f.rules.costLevelSeen, 0);

	bool allowed = true;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill + 1, &allowed) == Result::NotFound);
	CHECK(!allowed);
	f.rules.allocSupported = false;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Unavailable);
	f.rules.allocSupported = true;

	// No edition on the player.
	f.rules.unitBank  = 0;
	f.rules.gateCalls = 0;
	allowed           = true;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Unavailable);
	CHECK(!allowed);
	CHECK_EQ(f.rules.gateCalls, 0);
}

namespace {

// A host with game rules bound and owners that stay Loading until published.
struct TownFixture {
	TestHost                   host;
	FakeUnits                  units;
	FakeRules                  rules;
	const GameRuleServiceV050* service = nullptr;

	TownFixture() {
		GameData data;
		data.units     = &units;
		data.gameRules = &rules;
		host.Bind(data);
	}

	TestOwner& Loading(const std::string& id) {
		TestOwner& owner = host.AddOwner(id, false);
		const auto* table = host.Get<D2RL::GameRuleService>(owner);
		CHECK(table != nullptr);
		service = reinterpret_cast<const GameRuleServiceV050*>(table);
		return owner;
	}

	Result Register(const TestOwner& owner, uint32_t levelId) { return service->registerTownLevel(&owner.context, levelId); }
	GameRuleProvider& Provider() { return host.Services().GameRules(); }
};

void ExampleTownCallback(const D2RL::PluginContext*, TownRuleEvent*, void*) noexcept {}

}

GAMEDATA_TEST(TownLevelRegistersWhileLoading) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	CHECK(!f.Provider().IsCustomTownLevel(200));
	CHECK(!f.Provider().IsTownLevel(200));
	CHECK(f.Register(owner, 200) == Result::Success);
	CHECK(f.Provider().IsCustomTownLevel(200));
	CHECK(f.Provider().IsTownLevel(200));
	CHECK(!f.Provider().IsCustomTownLevel(201));
	CHECK(!f.Provider().IsCustomTownLevel(199));
	// Bit-word edges.
	CHECK(f.Register(owner, 63) == Result::Success);
	CHECK(f.Register(owner, 64) == Result::Success);
	CHECK(f.Register(owner, 65535) == Result::Success);
	CHECK(f.Provider().IsCustomTownLevel(63) && f.Provider().IsCustomTownLevel(64));
	CHECK(f.Provider().IsCustomTownLevel(65535));
	CHECK(!f.Provider().IsCustomTownLevel(62) && !f.Provider().IsCustomTownLevel(65));
	CHECK(!f.Provider().IsCustomTownLevel(0) && !f.Provider().IsCustomTownLevel(65536));
	CHECK(!f.Provider().IsTownLevel(0) && !f.Provider().IsTownLevel(65536));

	// Publication keeps the registrations; later calls are refused.
	CHECK(f.host.Publish(owner));
	CHECK(f.Provider().IsCustomTownLevel(200));
	CHECK(f.Register(owner, 300) == Result::Unavailable);
	CHECK(!f.Provider().IsCustomTownLevel(300));
	CHECK(f.Register(owner, 1) == Result::Unavailable);
}

GAMEDATA_TEST(TownLevelRejectsBadCalls) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	CHECK(f.Register(owner, 0) == Result::InvalidArgument);
	CHECK(f.Register(owner, 65536) == Result::InvalidArgument);
	CHECK(f.Register(owner, 0xffffffffu) == Result::InvalidArgument);
	CHECK(f.service->registerTownLevel(nullptr, 200) == Result::InvalidArgument);
	// An unknown context is not a loading owner.
	D2RL::PluginContext stranger = owner.context;
	CHECK(f.service->registerTownLevel(&stranger, 200) == Result::Unavailable);
	CHECK(!f.Provider().IsCustomTownLevel(200));
}

GAMEDATA_TEST(StockTownsAreTownsWithoutRegistration) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	for (uint32_t town : {1u, 40u, 75u, 103u, 109u}) {
		CHECK(f.Provider().IsTownLevel(town));
		CHECK(f.Register(owner, town) == Result::Success);
		CHECK(!f.Provider().IsCustomTownLevel(town));
	}
	CHECK(!f.Provider().IsTownLevel(2));
	f.host.Unload(owner);
	CHECK(f.Provider().IsTownLevel(1) && f.Provider().IsTownLevel(109));
}

GAMEDATA_TEST(TownLevelDuplicateIsIdempotent) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	CHECK(f.Register(owner, 200) == Result::Success);
	CHECK(f.Register(owner, 200) == Result::Success);
	CHECK(f.host.Publish(owner));
	f.host.Unload(owner);
	CHECK(!f.Provider().IsCustomTownLevel(200));
}

GAMEDATA_TEST(TownLevelRefCountsAcrossOwners) {
	TownFixture f;
	auto&       a = f.Loading("town.a");
	auto&       b = f.Loading("town.b");
	CHECK(f.Register(a, 200) == Result::Success);
	CHECK(f.Register(b, 200) == Result::Success);
	CHECK(f.Register(a, 201) == Result::Success);
	CHECK(f.host.Publish(a));
	CHECK(f.host.Publish(b));
	f.host.Unload(a);
	CHECK(f.Provider().IsCustomTownLevel(200));
	CHECK(!f.Provider().IsCustomTownLevel(201));
	f.host.Unload(b);
	CHECK(!f.Provider().IsCustomTownLevel(200));
	CHECK(!f.Provider().IsTownLevel(200));
}

GAMEDATA_TEST(TownLevelClearedOnFailedLoad) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	CHECK(f.Register(owner, 200) == Result::Success);
	CHECK(f.host.Core().Owners().Rollback(owner.key));
	CHECK(!f.Provider().IsCustomTownLevel(200));
	// The next loading plugin may register it again.
	auto& again = f.Loading("town.again");
	CHECK(f.Register(again, 200) == Result::Success);
	CHECK(f.Provider().IsCustomTownLevel(200));
}

GAMEDATA_TEST(TownLevelClearedOnFaultQuiesce) {
	TownFixture f;
	auto&       owner = f.Loading("town.owner");
	CHECK(f.Register(owner, 200) == Result::Success);
	CHECK(f.host.Publish(owner));
	f.host.Quiesce(owner);
	CHECK(!f.Provider().IsCustomTownLevel(200));
	// Finalize after quiesce is a no-op for the registry.
	f.host.Unload(owner);
	CHECK(!f.Provider().IsCustomTownLevel(200));
}

GAMEDATA_TEST(TownRuleFailsClosed) {
	TownFixture    f;
	auto&          owner = f.Loading("town.owner");
	TownRule       rule {sizeof(TownRule), 0, 0, 0, &ExampleTownCallback, nullptr};
	TownRuleHandle handle = 77;
	CHECK(f.service->registerTownRule(&owner.context, &rule, &handle) == Result::Unsupported);
	CHECK_EQ(handle, 0u);

	handle = 77;
	CHECK(f.service->registerTownRule(nullptr, &rule, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 0u);
	CHECK(f.service->registerTownRule(&owner.context, nullptr, &handle) == Result::InvalidArgument);
	CHECK(f.service->registerTownRule(&owner.context, &rule, nullptr) == Result::InvalidArgument);
	TownRule small = rule;
	small.structSize = sizeof(TownRule) - 1;
	handle           = 77;
	CHECK(f.service->registerTownRule(&owner.context, &small, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 0u);
	TownRule reserved = rule;
	reserved.reserved = 1;
	CHECK(f.service->registerTownRule(&owner.context, &reserved, &handle) == Result::InvalidArgument);
	TownRule noCallback = rule;
	noCallback.callback = nullptr;
	CHECK(f.service->registerTownRule(&owner.context, &noCallback, &handle) == Result::InvalidArgument);
	TownRule flagged = rule;
	flagged.flags    = 1;
	handle           = 77;
	CHECK(f.service->registerTownRule(&owner.context, &flagged, &handle) == Result::Unsupported);
	CHECK_EQ(handle, 0u);

	CHECK(f.service->unregisterTownRule(nullptr, 5) == Result::InvalidArgument);
	CHECK(f.service->unregisterTownRule(&owner.context, 0) == Result::InvalidArgument);
	CHECK(f.service->unregisterTownRule(&owner.context, 5) == Result::NotFound);

	// Fault containment on invalid non-null caller pointers.
	const auto* poisonedRule   = reinterpret_cast<const TownRule*>(uintptr_t {1});
	auto*       poisonedHandle = reinterpret_cast<TownRuleHandle*>(uintptr_t {1});
	handle                     = 77;
	CHECK(f.service->registerTownRule(&owner.context, poisonedRule, &handle) == Result::CallbackFault);
	CHECK_EQ(handle, 0u);
	CHECK(f.service->registerTownRule(&owner.context, &rule, poisonedHandle) == Result::CallbackFault);
}

GAMEDATA_TEST(UnboundAfterQueryIsUnavailable) {
	Fixture  f;
	uint32_t maximum = 0;
	bool     allowed = false;
	f.host.Services().Unbind();
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Unavailable);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Unavailable);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
