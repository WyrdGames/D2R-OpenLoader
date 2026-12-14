// Contract test: GameRule (service 11) over a fake game-symbol resolver with synthetic layouts.
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/game_rules.h>
#include <openloader/gamedata/items.h>

#include <D2RLPlugin/game_rules.h>
#include <D2RLPlugin/item.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "gamedata_test_support.h"
#include "seam_fakes.h"

using namespace openloader;
using namespace openloader::gamedata::test;
using D2RL::GameRules::Result;

namespace {

constexpr uint32_t kSkill        = 2;
constexpr uint32_t kSkillCount   = 4;
constexpr uint32_t kPointsStatId = 5;
constexpr int32_t  kCostCalc     = 77;

uint64_t DefaultFn() noexcept { return 0; }
alignas(8) uint8_t g_defaultVar[64] {};

class FakeHost final : public internal::HostServices {
public:
	std::string                     omit;
	std::vector<std::string>        requested;
	std::map<std::string, uint64_t> overrides;
	internal::AttachSnapshot        snapshot;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return false; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		if (omit == name) {
			return OL_SYM_NOT_FOUND;
		}
		if (std::find(requested.begin(), requested.end(), name) == requested.end()) {
			requested.emplace_back(name);
		}
		if (const auto it = overrides.find(name); it != overrides.end()) {
			*outValue = it->second;
			return OL_SYM_OK;
		}
		switch (kind) {
		case OL_SYM_FN: *outValue = reinterpret_cast<uintptr_t>(&DefaultFn); break;
		case OL_SYM_VAR: *outValue = reinterpret_cast<uintptr_t>(g_defaultVar); break;
		default: *outValue = 1; break;
		}
		return OL_SYM_OK;
	}
};

// Fake world: a player, one item it can ask about and two editions of the data tables.
struct FakeWorld {
	struct GameObj {
		uint32_t pad     = 0;
		uint8_t  dataSet = 2;
	};
	struct UnitObj {
		uint32_t kind    = 0;
		uint32_t id      = 0;
		void*    data    = nullptr;
		uint8_t  dataSet = 1;
		uint32_t classId = 0;
	};
	struct ItemDataObj {
		uint32_t quality        = 2;
		uint32_t seed0          = 11;
		uint32_t seed1          = 22;
		uint32_t flags          = 0;
		uint32_t itemLevel      = 50;
		void*    ownerInventory = nullptr;
		void*    nextItem       = nullptr;
	};
	struct ItemRow {
		uint32_t code       = 0;
		uint32_t normCode   = 0;
		uint32_t uberCode   = 0;
		uint32_t ultraCode  = 0;
		uint8_t  invHeight  = 2;
		uint8_t  invWidth   = 2;
		uint16_t typeIndex  = 0;
		uint8_t  gemSockets = 4;
	};
	struct ItemTypeRow {
		uint8_t maxSockets[3] {2, 3, 4};
		uint8_t thresholds[2] {25, 40};
	};
	struct PropertyRow {
		uint8_t  funcs[7] {};
		uint16_t stats[7] {};
	};
	struct CubeMod {
		uint32_t property = 0;
		int16_t  param    = 0;
		int16_t  min      = 0;
		int16_t  max      = 0;
	};
	struct CubeInput {
		uint16_t flags   = 0;
		uint32_t id      = 0;
		uint8_t  quality = 0;
		uint16_t level   = 0;
	};
	struct CubeOutput {
		uint8_t flags   = 0;
		uint8_t quality = 0;
		uint8_t sockets = 0;
		uint8_t type    = 0;
		CubeMod mods[5];
	};
	struct CubeRow {
		uint8_t    enabled = 0;
		CubeInput  inputs[3];
		CubeOutput outputs[3];
	};
	struct SkillRow {
		uint32_t pad           = 0;
		uint16_t maxLevel      = 0;
		int32_t  pointCostCalc = -1;
	};
	struct DataTablesObj {
		ItemRow*     itemsRows       = nullptr;
		uint64_t     itemsCount      = 0;
		ItemTypeRow* itemTypeRows    = nullptr;
		uint64_t     itemTypeCount   = 0;
		PropertyRow* propertiesRows  = nullptr;
		uint64_t     propertiesCount = 0;
		CubeRow*     cubeMainRows    = nullptr;
		uint64_t     cubeMainCount   = 0;
		SkillRow*    skillRows       = nullptr;
		uint64_t     skillCount      = 0;
	};
	static_assert(offsetof(DataTablesObj, skillRows) % sizeof(uint64_t) == 0);
	static_assert(offsetof(DataTablesObj, skillCount) == offsetof(DataTablesObj, skillRows) + sizeof(uint64_t));

	GameObj       gameObj;
	UnitObj       player;
	UnitObj       item;
	ItemDataObj   itemData;
	ItemRow       itemRows[1] {};
	ItemTypeRow   itemTypes[1] {};
	PropertyRow   properties[2] {};
	CubeRow       cubeRows[1] {};
	SkillRow      skillsBank1[kSkillCount] {};
	SkillRow      skillsBank2[kSkillCount] {};
	DataTablesObj tablesBank1;
	DataTablesObj tablesBank2;

	bool     hasLocalPlayer = true;
	bool     hasSkill       = true;
	int32_t  gates[3]       = {1, 1, 1};
	int32_t  baseLevel      = 3;
	int32_t  bonusLevel     = 5;
	int32_t  cost           = 1;
	int32_t  points         = 2;
	int32_t  maxStack       = 40;
	int32_t  socketsStat    = 0;
	int      skillToken     = 0;

	int                   gateCalls[3] {};
	int                   findSkillCalls = 0;
	int                   levelCalls     = 0;
	int                   bonusCalls     = 0;
	int                   evalCalls      = 0;
	int                   statCalls      = 0;
	int                   maxStackCalls  = 0;
	std::vector<uint32_t> tableSets;
	bool                  badArgument  = false;
	int32_t               evalLevel    = -1;
	int32_t               evalCalc     = 0;
	uint32_t              evalSkill    = 0;
	uint8_t               evalBank     = 0;

	static FakeWorld* current;

	FakeWorld() {
		player.kind = 0;
		player.id   = 7;

		item.kind = 4;
		item.id   = 1001;
		item.data = &itemData;

		itemRows[0].code     = D2RL::Items::MakeItemCode("swd ");
		itemRows[0].normCode = itemRows[0].code;

		properties[1].funcs[0] = 1;
		properties[1].stats[0] = static_cast<uint16_t>(gamedata::StatSockets);

		skillsBank1[kSkill].maxLevel = 25;
		skillsBank2[kSkill].maxLevel = 30;

		for (DataTablesObj* tables : {&tablesBank1, &tablesBank2}) {
			tables->itemsRows       = itemRows;
			tables->itemsCount      = 1;
			tables->itemTypeRows    = itemTypes;
			tables->itemTypeCount   = 1;
			tables->propertiesRows  = properties;
			tables->propertiesCount = 2;
			tables->cubeMainRows    = cubeRows;
			tables->cubeMainCount   = 1;
			tables->skillCount      = kSkillCount;
		}
		tablesBank1.skillRows = skillsBank1;
		tablesBank2.skillRows = skillsBank2;
	}

	// A recipe on this base whose output mod gives the input item `sockets` sockets.
	void AddSocketRecipe(int16_t sockets, uint16_t inputFlags) {
		CubeRow& recipe                    = cubeRows[0];
		recipe.enabled                     = 1;
		recipe.inputs[0].flags             = inputFlags;
		recipe.inputs[0].id                = item.classId;
		recipe.outputs[0].type             = 0xfe;
		recipe.outputs[0].mods[0].property = 1;
		recipe.outputs[0].mods[0].max      = sockets;
	}

	static void* FindServer(void* game, int32_t kind, uint32_t id) noexcept {
		if (game != &current->gameObj) return nullptr;
		return Find(kind, id);
	}
	static void* FindClient(uint32_t id, int32_t kind) noexcept { return Find(kind, id); }
	static void* Find(int32_t kind, uint32_t id) noexcept {
		if (kind == 0 && id == current->player.id) return &current->player;
		if (kind == 4 && id == current->item.id) return &current->item;
		return nullptr;
	}
	static uint32_t LocalIndex() noexcept { return 0; }
	static void* PlayerByIndex(uint32_t index) noexcept {
		return index == 0 && current->hasLocalPlayer ? &current->player : nullptr;
	}
	static uint8_t* DataTables(uint32_t set) noexcept {
		current->tableSets.push_back(set);
		return reinterpret_cast<uint8_t*>(set == 2 ? &current->tablesBank2 : &current->tablesBank1);
	}
	static int32_t HasFlag(void* unit, int32_t flag) noexcept {
		const auto* data = static_cast<ItemDataObj*>(static_cast<UnitObj*>(unit)->data);
		return data != nullptr && (data->flags & static_cast<uint32_t>(flag)) != 0 ? 1 : 0;
	}
	static int32_t ItemLevel(void* unit) noexcept {
		const auto* data = static_cast<ItemDataObj*>(static_cast<UnitObj*>(unit)->data);
		return data != nullptr ? static_cast<int32_t>(data->itemLevel) : 0;
	}
	static int32_t MaxStack(void* unit) noexcept {
		++current->maxStackCalls;
		current->badArgument |= unit != &current->item;
		return current->maxStack;
	}
	static int32_t ReadWideStat(void*, uint32_t stat, uint32_t) noexcept {
		return stat == gamedata::StatSockets ? current->socketsStat : 0;
	}
	static int32_t Gate(int index, void* player, uint32_t skillId) noexcept {
		++current->gateCalls[index];
		current->badArgument |= player != &current->player || skillId != kSkill;
		return current->gates[index];
	}
	static int32_t Gate0(void* player, uint32_t skillId) noexcept { return Gate(0, player, skillId); }
	static int32_t Gate1(void* player, uint32_t skillId) noexcept { return Gate(1, player, skillId); }
	static int32_t Gate2(void* player, uint32_t skillId) noexcept { return Gate(2, player, skillId); }
	static void* FindUnitSkill(void* player, int32_t skillId, int32_t ownerItemId) noexcept {
		++current->findSkillCalls;
		current->badArgument |= player != &current->player || skillId != static_cast<int32_t>(kSkill) || ownerItemId != -1;
		return current->hasSkill ? &current->skillToken : nullptr;
	}
	static int32_t ReadSkillLevel(void* unit, void* skill, int32_t withBonus, bool storedBonusOnly) noexcept {
		current->badArgument |= unit != &current->player || skill != &current->skillToken || storedBonusOnly;
		if (withBonus == 0) {
			++current->levelCalls;
			return current->baseLevel;
		}
		current->badArgument |= withBonus != 1;
		++current->bonusCalls;
		return current->bonusLevel;
	}
	static int32_t EvalSkillCalc(uint8_t bank, void* player, int32_t calc, uint32_t skillId, int32_t level) noexcept {
		++current->evalCalls;
		current->badArgument |= player != &current->player;
		current->evalBank  = bank;
		current->evalCalc  = calc;
		current->evalSkill = skillId;
		current->evalLevel = level;
		return current->cost;
	}
	static int32_t ReadBaseStat(void* unit, uint32_t stat, uint32_t layer) noexcept {
		++current->statCalls;
		current->badArgument |= unit != &current->player || stat != kPointsStatId || layer != 0;
		return current->points;
	}

	void Describe(FakeHost& host) {
		current = this;
		const auto fn = [](auto ptr) { return reinterpret_cast<uintptr_t>(ptr); };
		host.overrides = {
			{"game.fn.server_find_unit", fn(&FindServer)},
			{"game.fn.client_find_unit", fn(&FindClient)},
			{"game.fn.client_local_player_index", fn(&LocalIndex)},
			{"game.fn.client_player_by_index", fn(&PlayerByIndex)},
			{"game.fn.get_data_tables", fn(&DataTables)},
			{"game.fn.item_has_flag", fn(&HasFlag)},
			{"game.fn.ItemLevel", fn(&ItemLevel)},
			{"game.fn.item_get_max_stack", fn(&MaxStack)},
			{"game.fn.skill_gate_0", fn(&Gate0)},
			{"game.fn.skill_gate_1", fn(&Gate1)},
			{"game.fn.skill_gate_2", fn(&Gate2)},
			{"game.fn.FindUnitSkill", fn(&FindUnitSkill)},
			{"game.fn.EvalSkillCalc", fn(&EvalSkillCalc)},
			{"compat.fn.read_wide_unit_stat", fn(&ReadWideStat)},
			{"compat.fn.read_wide_skill_level", fn(&ReadSkillLevel)},
			{"compat.fn.read_wide_unit_base_stat", fn(&ReadBaseStat)},
			{"game.field.game.data_set", offsetof(GameObj, dataSet)},
			{"game.field.unit.kind", offsetof(UnitObj, kind)},
			{"game.field.unit.id", offsetof(UnitObj, id)},
			{"game.field.unit.data", offsetof(UnitObj, data)},
			{"game.field.unit.data_set", offsetof(UnitObj, dataSet)},
			{"game.field.unit.class_id", offsetof(UnitObj, classId)},
			{"game.field.item_data.quality", offsetof(ItemDataObj, quality)},
			{"game.field.item_data.seed", offsetof(ItemDataObj, seed0)},
			{"game.field.item_data.seed_secondary", offsetof(ItemDataObj, seed1)},
			{"game.field.item_data.flags", offsetof(ItemDataObj, flags)},
			{"game.field.item_data.owner_inventory", offsetof(ItemDataObj, ownerInventory)},
			{"game.field.item_data.next_item", offsetof(ItemDataObj, nextItem)},
			{"game.field.item_record.code", offsetof(ItemRow, code)},
			{"game.field.item_record.norm_code", offsetof(ItemRow, normCode)},
			{"game.field.item_record.uber_code", offsetof(ItemRow, uberCode)},
			{"game.field.item_record.ultra_code", offsetof(ItemRow, ultraCode)},
			{"game.field.item_record.inv_height", offsetof(ItemRow, invHeight)},
			{"game.field.item_record.inv_width", offsetof(ItemRow, invWidth)},
			{"game.field.item_record.type_index", offsetof(ItemRow, typeIndex)},
			{"game.field.item_record.gem_sockets", offsetof(ItemRow, gemSockets)},
			{"game.field.item_type.max_sockets", offsetof(ItemTypeRow, maxSockets)},
			{"game.field.item_type.socket_thresholds", offsetof(ItemTypeRow, thresholds)},
			{"game.field.property_row.funcs", offsetof(PropertyRow, funcs)},
			{"game.field.property_row.stats", offsetof(PropertyRow, stats)},
			{"game.field.cubemain_row.enabled", offsetof(CubeRow, enabled)},
			{"game.field.cubemain_row.inputs", offsetof(CubeRow, inputs)},
			{"game.field.cubemain_row.outputs", offsetof(CubeRow, outputs)},
			{"game.field.cubemain_input.flags", offsetof(CubeInput, flags)},
			{"game.field.cubemain_input.id", offsetof(CubeInput, id)},
			{"game.field.cubemain_input.quality", offsetof(CubeInput, quality)},
			{"game.field.cubemain_input.level", offsetof(CubeInput, level)},
			{"game.field.cubemain_output.flags", offsetof(CubeOutput, flags)},
			{"game.field.cubemain_output.quality", offsetof(CubeOutput, quality)},
			{"game.field.cubemain_output.sockets", offsetof(CubeOutput, sockets)},
			{"game.field.cubemain_output.type", offsetof(CubeOutput, type)},
			{"game.field.cubemain_output.mods", offsetof(CubeOutput, mods)},
			{"game.field.cubemain_mod.property", offsetof(CubeMod, property)},
			{"game.field.cubemain_mod.param", offsetof(CubeMod, param)},
			{"game.field.cubemain_mod.min", offsetof(CubeMod, min)},
			{"game.field.cubemain_mod.max", offsetof(CubeMod, max)},
			{"game.field.tables.items.rows", offsetof(DataTablesObj, itemsRows)},
			{"game.field.tables.items.count", offsetof(DataTablesObj, itemsCount)},
			{"game.field.tables.item_types.rows", offsetof(DataTablesObj, itemTypeRows)},
			{"game.field.tables.item_types.count", offsetof(DataTablesObj, itemTypeCount)},
			{"game.field.data_tables.properties_rows", offsetof(DataTablesObj, propertiesRows)},
			{"game.field.data_tables.properties_count", offsetof(DataTablesObj, propertiesCount)},
			{"game.field.data_tables.cubemain_rows", offsetof(DataTablesObj, cubeMainRows)},
			{"game.field.data_tables.cubemain_count", offsetof(DataTablesObj, cubeMainCount)},
			{"game.field.skills_row.max_level", offsetof(SkillRow, maxLevel)},
			{"game.field.skills_row.point_cost_calc", offsetof(SkillRow, pointCostCalc)},
			{"game.const.data_table.skills.slot", offsetof(DataTablesObj, skillRows) / sizeof(uint64_t)},
			{"game.const.data_table.skills.row_size", sizeof(SkillRow)},
			{"game.const.item_record_stride", sizeof(ItemRow)},
			{"game.const.item_type_row_stride", sizeof(ItemTypeRow)},
			{"game.const.properties_row_stride", sizeof(PropertyRow)},
			{"game.const.cubemain_row_stride", sizeof(CubeRow)},
			{"game.const.cubemain_input_stride", sizeof(CubeInput)},
			{"game.const.cubemain_output_stride", sizeof(CubeOutput)},
			{"game.const.cubemain_mod_stride", sizeof(CubeMod)},
			{"game.const.unit_kind_player", 0},
			{"game.const.unit_kind_item", 4},
			{"game.const.stat_num_sockets", gamedata::StatSockets},
		};
	}
};

FakeWorld* FakeWorld::current = nullptr;

struct Rig {
	TestHost                             host;
	core::ServiceTables                  tables;
	core::CoreEventHub                   hub;
	FakeHost                             game;
	core::GameSymbols                    symbols {game};
	fake::ThreadQueues                   queues;
	fake::LifecycleHub                   lifecycle;
	gamedata::GameData                   data;
	TestOwner*                           owner = nullptr;
	std::unique_ptr<core::ServiceFamily> family;

	Rig() {
		tables.Bind(&host.Core());
		data.runtime = &host.runtime;
		owner        = &host.AddOwner("test.gamerule");
	}

	void Start() {
		core::ServiceFamilyContext context {host.Core(), tables, data, &symbols, &hub, host.log, game, queues, lifecycle};
		family = core::CreateItemFamily(context);
		host.Services().Bind(data);
	}

	~Rig() {
		host.Services().Unbind();
		family.reset();
	}

	D2RL::ServiceQueryResult Query(D2RL::ServiceId id, uint32_t version = 1) {
		const void* table = nullptr;
		return host.Query(*owner, id, version, &table);
	}
};

// The family running over the fake world, with a player and an item handle; starts inside a scheduled game callback.
struct Fixture {
	FakeWorld                      world;
	Rig                            rig;
	const D2RL::GameRuleService*   service = nullptr;
	D2RL::PlayerHandle             player  = 0;
	D2RL::ItemHandle               item    = 0;

	Fixture() {
		world.Describe(rig.game);
		rig.Start();
		rig.host.runtime.scheduledGame = &world.gameObj;
		service                        = rig.host.Get<D2RL::GameRuleService>(*rig.owner);
		CHECK(service != nullptr);
		player = rig.host.Services().Handles().AcquirePlayer(rig.owner->key, world.player.id);
		item   = rig.host.Services().Handles().AcquireItem(rig.owner->key, world.item.id, world.itemData.seed0, world.itemData.seed1,
		                                                   world.player.id);
		CHECK(player != 0);
		CHECK(item != 0);
	}

	const D2RL::PluginContext* ctx() const { return &rig.owner->context; }

	// UI thread only, outside any game callback.
	void OnUiThreadOnly() {
		rig.host.runtime.uiThread   = true;
		rig.host.runtime.gameThread = false;
	}

	void OnNoGameThreadCallback() {
		rig.host.runtime.uiThread   = false;
		rig.host.runtime.gameThread = false;
	}

	uint32_t Sockets() {
		uint32_t maximum = 99;
		CHECK(service->getMaxSockets(ctx(), item, &maximum) == Result::Success);
		return maximum;
	}

	uint32_t SkillLevel(uint32_t skillId) {
		uint32_t maximum = 99;
		CHECK(service->getRuntimeMaxSkillLevel(ctx(), skillId, &maximum) == Result::Success);
		return maximum;
	}

	bool Allowed() {
		bool allowed = false;
		CHECK(service->canAllocateSkill(ctx(), player, kSkill, &allowed) == Result::Success);
		return allowed;
	}
};

const std::vector<std::string>& GameRuleOnlySymbols() {
	static const std::vector<std::string> names {
		"game.field.game.data_set",
		"game.const.data_table.skills.slot",
		"game.const.data_table.skills.row_size",
		"game.field.skills_row.max_level",
		"game.field.skills_row.point_cost_calc",
		"game.fn.skill_gate_0",
		"game.fn.skill_gate_1",
		"game.fn.skill_gate_2",
		"game.fn.FindUnitSkill",
		"compat.fn.read_wide_skill_level",
		"game.fn.EvalSkillCalc",
		"compat.fn.read_wide_unit_base_stat",
	};
	return names;
}

}

GAMEDATA_TEST(FullResolverEnablesGameRuleTable) {
	Rig rig;
	rig.Start();
	CHECK(rig.family != nullptr);
	CHECK(rig.data.gameRules != nullptr);
	CHECK(rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Success);
	CHECK(rig.Query(D2RL::ServiceId::GameRule, 2) == D2RL::ServiceQueryResult::UnsupportedVersion);
	const auto* service = rig.host.Get<D2RL::GameRuleService>(*rig.owner);
	CHECK(service != nullptr);
	CHECK_EQ(static_cast<uint32_t>(D2RL::GameRuleService::Id), 11u);
	CHECK_EQ(service->serviceSize, static_cast<uint32_t>(sizeof(gamedata::GameRuleServiceV050)));
	CHECK_EQ(service->serviceSize, 0x40u);
	CHECK_EQ(service->serviceVersion, 1u);
	// A 0.3.0 plugin still sees its 0x28-byte prefix.
	CHECK(service->serviceSize >= 0x28u);
	CHECK(D2RL::HasGameRuleServiceField(service, D2RL::GameRuleServiceRequiredSize));
	CHECK(service->getMaxSockets != nullptr);
	CHECK(service->getTotalMaxStack != nullptr);
	CHECK(service->getRuntimeMaxSkillLevel != nullptr);
	CHECK(service->canAllocateSkill != nullptr);
	const auto* full = reinterpret_cast<const gamedata::GameRuleServiceV050*>(service);
	CHECK(D2RL::HasGameRuleServiceField(service, gamedata::GameRuleServiceV050Size));
	CHECK(full->getMaxSockets == service->getMaxSockets);
	CHECK(full->getTotalMaxStack == service->getTotalMaxStack);
	CHECK(full->getRuntimeMaxSkillLevel == service->getRuntimeMaxSkillLevel);
	CHECK(full->canAllocateSkill == service->canAllocateSkill);
	CHECK(full->registerTownLevel != nullptr);
	CHECK(full->registerTownRule != nullptr);
	CHECK(full->unregisterTownRule != nullptr);
}

GAMEDATA_TEST(TownLevelRegistrationFollowsOwnerLifecycle) {
	Rig rig;
	rig.Start();
	auto& a = rig.host.AddOwner("test.gamerule.town.a", false);
	auto& b = rig.host.AddOwner("test.gamerule.town.b", false);
	const auto* table = rig.host.Get<D2RL::GameRuleService>(a);
	CHECK(table != nullptr);
	const auto*                 service  = reinterpret_cast<const gamedata::GameRuleServiceV050*>(table);
	gamedata::GameRuleProvider& provider = rig.host.Services().GameRules();

	CHECK(service->registerTownLevel(&a.context, 0) == Result::InvalidArgument);
	CHECK(service->registerTownLevel(&a.context, 65536) == Result::InvalidArgument);
	CHECK(service->registerTownLevel(nullptr, 150) == Result::InvalidArgument);
	CHECK(service->registerTownLevel(&a.context, 75) == Result::Success);
	CHECK(!provider.IsCustomTownLevel(75));
	CHECK(provider.IsTownLevel(75));

	CHECK(service->registerTownLevel(&a.context, 150) == Result::Success);
	CHECK(service->registerTownLevel(&a.context, 150) == Result::Success);
	CHECK(service->registerTownLevel(&b.context, 150) == Result::Success);
	CHECK(provider.IsTownLevel(150));
	CHECK(rig.host.Publish(a));
	CHECK(rig.host.Publish(b));
	CHECK(service->registerTownLevel(&a.context, 151) == Result::Unavailable);
	CHECK(!provider.IsTownLevel(151));
	CHECK(service->registerTownLevel(&rig.owner->context, 152) == Result::Unavailable);

	rig.host.Unload(a);
	CHECK(provider.IsCustomTownLevel(150));
	rig.host.Unload(b);
	CHECK(!provider.IsCustomTownLevel(150));
	CHECK(!provider.IsTownLevel(150));
}

GAMEDATA_TEST(TownRuleSlotsFailClosed) {
	Rig rig;
	rig.Start();
	const auto* service = reinterpret_cast<const gamedata::GameRuleServiceV050*>(rig.host.Get<D2RL::GameRuleService>(*rig.owner));
	CHECK(service != nullptr);
	const D2RL::PluginContext* ctx      = &rig.owner->context;
	gamedata::TownRule         rule     = {sizeof(gamedata::TownRule), 0, 0, 0, nullptr, nullptr};
	gamedata::TownRuleHandle   handle   = 9;
	CHECK(service->registerTownRule(ctx, &rule, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 0u);
	rule.callback = [](const D2RL::PluginContext*, gamedata::TownRuleEvent*, void*) noexcept {};
	handle        = 9;
	CHECK(service->registerTownRule(ctx, &rule, &handle) == Result::Unsupported);
	CHECK_EQ(handle, 0u);
	rule.flags = 2;
	CHECK(service->registerTownRule(ctx, &rule, &handle) == Result::Unsupported);
	rule.flags    = 0;
	rule.reserved = 3;
	CHECK(service->registerTownRule(ctx, &rule, &handle) == Result::InvalidArgument);
	CHECK(service->registerTownRule(ctx, &rule, nullptr) == Result::InvalidArgument);
	CHECK(service->unregisterTownRule(ctx, 0) == Result::InvalidArgument);
	CHECK(service->unregisterTownRule(nullptr, 1) == Result::InvalidArgument);
	CHECK(service->unregisterTownRule(ctx, 1) == Result::NotFound);
}

GAMEDATA_TEST(TeardownDisablesGameRule) {
	Rig rig;
	rig.Start();
	CHECK(rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Success);
	rig.family.reset();
	CHECK(rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(rig.data.gameRules == nullptr);
}

GAMEDATA_TEST(NoRuntimeEnablesNoGameRule) {
	Rig rig;
	rig.data.runtime = nullptr;
	rig.Start();
	CHECK(rig.family == nullptr);
	CHECK(rig.data.gameRules == nullptr);
	CHECK(rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(MaxSocketsReachesFakeGame) {
	Fixture f;
	// Scheduled game thread: normal 2x2 item above both thresholds.
	CHECK_EQ(f.Sockets(), 4u);
	f.world.itemData.quality = 4;
	CHECK_EQ(f.Sockets(), 2u);
	f.world.itemData.quality = 7;
	CHECK_EQ(f.Sockets(), 1u);

	// Cube-socketable: the recipe raises the quality limit.
	f.world.AddSocketRecipe(3, 0x1);
	CHECK_EQ(f.Sockets(), 3u);
	f.OnUiThreadOnly();
	CHECK_EQ(f.Sockets(), 3u);

	// Socketed: a recipe for unsocketed inputs no longer applies, by flag or by stat.
	f.world.AddSocketRecipe(3, 0x1 | 0x4);
	CHECK_EQ(f.Sockets(), 3u);
	f.world.itemData.flags = gamedata::ItemFlagSocketed;
	CHECK_EQ(f.Sockets(), 1u);
	f.world.itemData.flags = 0;
	f.world.socketsStat    = 2;
	CHECK_EQ(f.Sockets(), 1u);
}

GAMEDATA_TEST(MaxSocketsRejectsBadCalls) {
	Fixture  f;
	auto&    other   = f.rig.host.AddOwner("test.gamerule.other");
	uint32_t maximum = 99;
	CHECK(f.service->getMaxSockets(f.ctx(), 0, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, nullptr) == Result::InvalidArgument);
	maximum = 99;
	CHECK(f.service->getMaxSockets(nullptr, f.item, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getMaxSockets(f.ctx(), 0x7777, &maximum) == Result::StaleHandle);
	CHECK(f.service->getMaxSockets(&other.context, f.item, &maximum) == Result::StaleHandle);
	f.OnNoGameThreadCallback();
	maximum = 99;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::Busy);
	CHECK_EQ(maximum, 0u);
	f.OnUiThreadOnly();
	f.world.item.id = 4040;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::StaleHandle);
	f.world.item.id                 = 1001;
	f.rig.host.runtime.sessionToken = 2;
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::StaleHandle);
	f.rig.host.Quiesce(*f.rig.owner);
	CHECK(f.service->getMaxSockets(f.ctx(), f.item, &maximum) == Result::OwnerInactive);
}

GAMEDATA_TEST(TotalMaxStackReachesFakeGame) {
	Fixture  f;
	uint32_t maximum = 0;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Success);
	CHECK_EQ(maximum, 40u);
	f.OnUiThreadOnly();
	f.world.maxStack = 500;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Success);
	CHECK_EQ(maximum, 500u);
	CHECK_EQ(f.world.maxStackCalls, 2);
	CHECK(!f.world.badArgument);
	f.world.maxStack = -1;
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Unavailable);
	CHECK_EQ(maximum, 0u);
}

GAMEDATA_TEST(TotalMaxStackRejectsBadCalls) {
	Fixture  f;
	auto&    other   = f.rig.host.AddOwner("test.gamerule.other");
	uint32_t maximum = 99;
	CHECK(f.service->getTotalMaxStack(f.ctx(), 0, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, nullptr) == Result::InvalidArgument);
	maximum = 99;
	CHECK(f.service->getTotalMaxStack(nullptr, f.item, &maximum) == Result::InvalidArgument);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getTotalMaxStack(f.ctx(), 0x7777, &maximum) == Result::StaleHandle);
	CHECK(f.service->getTotalMaxStack(&other.context, f.item, &maximum) == Result::StaleHandle);
	f.OnNoGameThreadCallback();
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::Busy);
	f.OnUiThreadOnly();
	f.rig.host.Quiesce(*f.rig.owner);
	CHECK(f.service->getTotalMaxStack(f.ctx(), f.item, &maximum) == Result::OwnerInactive);
	CHECK_EQ(f.world.maxStackCalls, 0);
}

GAMEDATA_TEST(RuntimeMaxSkillLevelReadsCallerBank) {
	Fixture f;
	// Scheduled game thread: the server game's edition (bank 2), with no local player needed.
	f.world.hasLocalPlayer = false;
	CHECK_EQ(f.SkillLevel(kSkill), 30u);
	CHECK(!f.world.tableSets.empty() && f.world.tableSets.back() == 2u);

	// UI thread with a session: the local player's edition (bank 1).
	f.world.hasLocalPlayer = true;
	f.OnUiThreadOnly();
	CHECK_EQ(f.SkillLevel(kSkill), 25u);
	CHECK(f.world.tableSets.back() == 1u);

	// A row without its own cap means 20.
	f.world.skillsBank1[kSkill].maxLevel = 0;
	CHECK_EQ(f.SkillLevel(kSkill), 20u);
	CHECK_EQ(f.SkillLevel(0), 20u);
}

GAMEDATA_TEST(RuntimeMaxSkillLevelRejectsBadCalls) {
	Fixture  f;
	uint32_t maximum = 99;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkillCount, &maximum) == Result::NotFound);
	CHECK_EQ(maximum, 0u);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), 0xffffffffu, &maximum) == Result::NotFound);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, nullptr) == Result::InvalidArgument);
	CHECK(f.service->getRuntimeMaxSkillLevel(nullptr, kSkill, nullptr) == Result::InvalidArgument);
	maximum = 99;
	CHECK(f.service->getRuntimeMaxSkillLevel(nullptr, kSkill, &maximum) == Result::CallbackFault);
	CHECK_EQ(maximum, 99u);

	f.world.gameObj.dataSet = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	CHECK_EQ(maximum, 0u);

	f.OnUiThreadOnly();
	f.world.player.dataSet = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	f.world.player.dataSet = 1;
	f.world.hasLocalPlayer = false;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);
	f.world.hasLocalPlayer          = true;
	f.rig.host.runtime.sessionToken = 0;
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Unavailable);

	f.OnNoGameThreadCallback();
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::Busy);
	f.OnUiThreadOnly();
	f.rig.host.Quiesce(*f.rig.owner);
	CHECK(f.service->getRuntimeMaxSkillLevel(f.ctx(), kSkill, &maximum) == Result::OwnerInactive);
}

GAMEDATA_TEST(CanAllocateSkillChecksGatesCapAndPoints) {
	Fixture f;
	CHECK(f.Allowed());
	CHECK_EQ(f.world.gateCalls[0], 1);
	CHECK_EQ(f.world.gateCalls[1], 1);
	CHECK_EQ(f.world.gateCalls[2], 1);
	CHECK_EQ(f.world.findSkillCalls, 1);
	CHECK(f.world.levelCalls > 0);
	CHECK_EQ(f.world.bonusCalls, 0);
	CHECK_EQ(f.world.evalCalls, 0);
	CHECK_EQ(f.world.statCalls, 1);
	CHECK(!f.world.badArgument);

	f.world.points = 0;
	CHECK(!f.Allowed());
	f.world.points = 1;
	CHECK(f.Allowed());

	// The cap is the server game row or the player row of the player's edition (bank 1: 25).
	f.world.baseLevel = 24;
	CHECK(f.Allowed());
	f.world.baseLevel = 25;
	CHECK(!f.Allowed());
	f.world.skillsBank1[kSkill].maxLevel = 0;
	f.world.baseLevel                    = 19;
	CHECK(f.Allowed());
	f.world.baseLevel = 20;
	CHECK(!f.Allowed());

	// A skill the player does not have yet is at level 0.
	f.world.hasSkill   = false;
	f.world.levelCalls = 0;
	CHECK(f.Allowed());
	CHECK_EQ(f.world.levelCalls, 0);
	CHECK(!f.world.badArgument);
}

GAMEDATA_TEST(CanAllocateSkillShortCircuitsGates) {
	for (int failing = 0; failing < 3; ++failing) {
		Fixture f;
		f.world.gates[failing] = 0;
		CHECK(!f.Allowed());
		for (int gate = 0; gate < 3; ++gate) {
			CHECK_EQ(f.world.gateCalls[gate], gate <= failing ? 1 : 0);
		}
		CHECK(!f.world.badArgument);
	}
	// Any nonzero gate result passes.
	Fixture f;
	f.world.gates[0] = 2;
	f.world.gates[1] = -1;
	CHECK(f.Allowed());
}

GAMEDATA_TEST(CanAllocateSkillEvaluatesPointCostCalc) {
	Fixture f;
	f.world.skillsBank1[kSkill].pointCostCalc = kCostCalc;
	f.world.cost                              = 2;
	CHECK(f.Allowed());
	CHECK_EQ(f.world.evalCalls, 1);
	CHECK_EQ(f.world.bonusCalls, 1);
	CHECK_EQ(f.world.evalBank, static_cast<uint8_t>(1));
	CHECK_EQ(f.world.evalCalc, kCostCalc);
	CHECK_EQ(f.world.evalSkill, kSkill);
	CHECK_EQ(f.world.evalLevel, f.world.bonusLevel);

	f.world.cost = 3;
	CHECK(!f.Allowed());
	f.world.cost = -1;
	CHECK(!f.Allowed());
	f.world.cost   = 3;
	f.world.points = 3;
	CHECK(f.Allowed());

	// Only the base level counts against the cap.
	f.world.bonusLevel = 99;
	CHECK(f.Allowed());

	f.world.hasSkill   = false;
	f.world.bonusCalls = 0;
	CHECK(f.Allowed());
	CHECK_EQ(f.world.bonusCalls, 0);
	CHECK_EQ(f.world.evalLevel, 0);
	CHECK(!f.world.badArgument);
}

GAMEDATA_TEST(CanAllocateSkillRejectsBadCalls) {
	Fixture f;
	auto&   other   = f.rig.host.AddOwner("test.gamerule.other");
	bool    allowed = true;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkillCount, &allowed) == Result::NotFound);
	CHECK(!allowed);
	CHECK(f.service->canAllocateSkill(f.ctx(), 0, kSkill, &allowed) == Result::InvalidArgument);
	CHECK(f.service->canAllocateSkill(f.ctx(), 0x7777, kSkill, &allowed) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(&other.context, f.player, kSkill, &allowed) == Result::StaleHandle);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, nullptr) == Result::InvalidArgument);
	CHECK(f.service->canAllocateSkill(nullptr, f.player, kSkill, nullptr) == Result::InvalidArgument);
	allowed = true;
	CHECK(f.service->canAllocateSkill(nullptr, f.player, kSkill, &allowed) == Result::CallbackFault);
	CHECK(allowed);

	f.OnUiThreadOnly();
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Busy);
	CHECK(!allowed);
	f.rig.host.runtime.gameThread    = true;
	f.rig.host.runtime.scheduledGame = nullptr;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Busy);
	f.rig.host.runtime.scheduledGame = &f.world.gameObj;

	// No edition on the player: refused before any gate runs.
	f.world.player.dataSet = 0;
	allowed                = true;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::Unavailable);
	CHECK(!allowed);
	f.world.player.dataSet = 1;

	f.world.player.id = 8;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::StaleHandle);
	f.world.player.id               = 7;
	f.rig.host.runtime.sessionToken = 2;
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::StaleHandle);
	f.rig.host.Quiesce(*f.rig.owner);
	CHECK(f.service->canAllocateSkill(f.ctx(), f.player, kSkill, &allowed) == Result::OwnerInactive);
	CHECK_EQ(f.world.gateCalls[0], 0);
}

GAMEDATA_TEST(MissingGameRuleSymbolDisablesOnlyGameRule) {
	std::vector<std::string> requested;
	{
		Rig baseline;
		baseline.Start();
		CHECK(baseline.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Success);
		requested = baseline.game.requested;
	}
	for (const std::string& name : GameRuleOnlySymbols()) {
		CHECK(std::find(requested.begin(), requested.end(), name) != requested.end());
		Rig rig;
		rig.game.omit = name;
		rig.Start();
		CHECK(rig.family != nullptr);
		CHECK(rig.Query(D2RL::ServiceId::GameRule) == D2RL::ServiceQueryResult::Unavailable);
		CHECK(rig.data.gameRules == nullptr);
		CHECK(rig.host.log.Contains(name));
		CHECK(rig.Query(D2RL::ServiceId::Item) == D2RL::ServiceQueryResult::Success);
		CHECK(rig.Query(D2RL::ServiceId::Inventory) == D2RL::ServiceQueryResult::Success);
		CHECK(rig.Query(D2RL::ServiceId::ItemInteraction) == D2RL::ServiceQueryResult::Success);
	}
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
