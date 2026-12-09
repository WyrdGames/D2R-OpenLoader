#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/game_rules.h>

#include <cstdint>
#include <memory>

namespace openloader::gamedata {

class GameDataServices;

// Result of one read through GameRuleGame. Missing is a normal answer the
// reference code handles (no record, index past the table); Unsupported means
// the backend cannot read it at all, and the service answers Unavailable.
enum class GameRead { Ok, Missing, Unsupported };

// The item facts (max sockets) reads.
struct SocketItemFacts {
	uint8_t  bank       = 0; // edition byte of the item
	uint32_t classId    = 0; //Row of Items
	uint32_t itemLevel  = 0;
	uint32_t quality    = 0;
	uint32_t itemFlags  = 0; // (0x400000 ethereal, 0x4000000 runeword)
	bool     hasSockets = false; // or stat 194 > 0
	uint32_t inputLevel = 0; //Matched by cube input flag 0x40
};

// One Items row (stride 0x1c0) as read.
struct ItemRowFacts {
	uint32_t code       = 0;
	uint32_t normCode   = 0;
	uint32_t uberCode   = 0;
	uint32_t ultraCode  = 0;
	uint8_t  invHeight  = 0;
	uint8_t  invWidth   = 0;
	uint16_t typeIndex  = 0; //Row of ItemTypes
	uint8_t  gemSockets = 0;
};

// One ItemTypes row (stride 0xe8).
struct ItemTypeSocketFacts {
	uint8_t maxSockets[3]     = {};
	uint8_t levelThreshold[2] = {};
};

// One CubeMain row (stride 0x16c) as read.
struct CubeSocketInput {
	uint16_t flags   = 0;
	uint32_t id      = 0;
	uint8_t  quality = 0;
	uint16_t level   = 0;
};
struct CubeSocketMod {
	uint32_t property = 0; // k m
	int16_t  param    = 0;
	int16_t  min      = 0;
	int16_t  max      = 0;
};
struct CubeSocketOutput {
	uint8_t       flags   = 0; // k
	uint8_t       quality = 0;
	uint8_t       sockets = 0;
	uint8_t       type    = 0; // = the input item itself
	CubeSocketMod mods[5];
};
struct CubeRecipeFacts {
	bool             enabled = false;
	CubeSocketInput  inputs[3];
	CubeSocketOutput outputs[3];
};

// The Skills row fields the rules read (stride 0x2ec).
struct SkillRuleFacts {
	uint16_t maxLevel        = 0;  //0 means 20
	int32_t  pointCostCalc   = -1; //-1 means a cost of 1
};

// Game access for the GameRule service. Every unit pointer comes from GameUnits.
class GameRuleGame {
public:
	virtual ~GameRuleGame() = default;

	// Max sockets.
	[[nodiscard]] virtual GameRead ReadSocketItem(void* item, SocketItemFacts& out) noexcept = 0;
	// Items row `row` of the bank (Missing past the table).
	[[nodiscard]] virtual GameRead ReadItemRow(uint8_t bank, uint32_t row, ItemRowFacts& out) noexcept = 0;
	[[nodiscard]] virtual GameRead ReadItemTypeSockets(uint8_t bank, uint32_t row, ItemTypeSocketFacts& out) noexcept = 0;
	[[nodiscard]] virtual uint32_t CubeRecipeCount(uint8_t bank) noexcept = 0;
	[[nodiscard]] virtual GameRead ReadCubeRecipe(uint8_t bank, uint32_t row, CubeRecipeFacts& out) noexcept = 0;
	// True when the Properties row has a func with stat 194 (item_numsockets).
	// Missing past the table.
	[[nodiscard]] virtual GameRead PropertyAddsSockets(uint8_t bank, uint32_t property, bool& adds) noexcept = 0;
	// Slot(item, type): the item is of ItemTypes row `type`.
	[[nodiscard]] virtual GameRead ItemIsType(void* item, uint32_t type, bool& is) noexcept = 0;

	// Slot(item): total max stack, negative when unknown.
	[[nodiscard]] virtual GameRead TotalMaxStack(void* item, int32_t& maximum) noexcept = 0;

	// Edition byte of a server game and of a unit.
	[[nodiscard]] virtual uint8_t GameBank(void* game) noexcept = 0;
	[[nodiscard]] virtual uint8_t UnitBank(void* unit) noexcept = 0;
	// Slot(bank, skill): the Skills row; Missing when none.
	[[nodiscard]] virtual GameRead ReadSkillRules(uint8_t bank, uint32_t skillId, SkillRuleFacts& out) noexcept = 0;

	// canAllocateSkill. gate 0, 1, 2 are slots
	// (player, skill) -> int, nonzero passes.
	[[nodiscard]] virtual GameRead SkillGate(uint32_t gate, void* player, uint32_t skillId, bool& passes) noexcept = 0;
	// Slot(player, skill, -1): the player's skill entry or null.
	[[nodiscard]] virtual GameRead PlayerSkill(void* player, uint32_t skillId, void*& skill) noexcept = 0;
	// Slot(player, skill, withBonus, 0): skill level.
	[[nodiscard]] virtual GameRead SkillLevel(void* player, void* skill, bool withBonus, int32_t& level) noexcept = 0;
	// Slot(bank, player, calc, skill, level): evaluates a skill calc.
	[[nodiscard]] virtual GameRead EvaluateSkillCalc(uint8_t bank, void* player, int32_t calc, uint32_t skillId,
	                                                 int32_t level, int32_t& value) noexcept = 0;
	// Slot(unit, stat, layer).
	[[nodiscard]] virtual GameRead UnitStat(void* unit, uint32_t stat, uint32_t layer, int64_t& value) noexcept = 0;
};

// over facts read through game: the most sockets the item can
// get (quality and size limits, then cube recipes that socket the item).
// Unsupported when a read the rule needs is not available.
[[nodiscard]] GameRead ComputeMaxSockets(GameRuleGame& game, void* item, uint32_t& sockets) noexcept;

class GameRuleProvider final : public core::ServiceProvider {
public:
	explicit GameRuleProvider(GameDataServices& services) noexcept;
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::GameRule; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	D2RL::GameRules::Result GetMaxSockets(const D2RL::PluginContext* context, D2RL::ItemHandle item,
	                                      uint32_t* maximum) noexcept;
	D2RL::GameRules::Result GetTotalMaxStack(const D2RL::PluginContext* context, D2RL::ItemHandle item,
	                                         uint32_t* maximum) noexcept;
	D2RL::GameRules::Result GetRuntimeMaxSkillLevel(const D2RL::PluginContext* context, uint32_t skillId,
	                                                uint32_t* maximum) noexcept;
	D2RL::GameRules::Result CanAllocateSkill(const D2RL::PluginContext* context, D2RL::PlayerHandle player,
	                                         uint32_t skillId, bool* allowed) noexcept;

private:
	// Thread and owner checks, then the item handle.
	D2RL::GameRules::Result ResolveItemForRead(const D2RL::PluginContext* context, D2RL::ItemHandle handle,
	                                           void*& item) noexcept;

	GameDataServices& services_;
};

}
