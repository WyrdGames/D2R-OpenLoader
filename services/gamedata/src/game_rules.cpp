#include <openloader/gamedata/game_rules.h>

#include <openloader/core/core.h>
#include <openloader/gamedata/gamedata.h>

#include <algorithm>

namespace openloader::gamedata {

using D2RL::GameRules::Result;

namespace {

// Handle resolution status of: 0 resolved, 1 null
// handle, 8 another owner's handle, 9 stale (unknown handle, old session, or
// the unit is gone).
constexpr uint32_t kResolved      = 0;
constexpr uint32_t kNullHandle    = 1;
constexpr uint32_t kOwnerMismatch = 8;
constexpr uint32_t kStale         = 9;

// Maps the item status through the byte table
// {0,1,2,3,3,4,5,6,7,7,8}; values past it give Unavailable.
constexpr uint8_t kItemStatusMap[11] = {0, 1, 2, 3, 3, 4, 5, 6, 7, 7, 8};

Result MapItemStatus(uint32_t status) noexcept {
	return status < 11 ? static_cast<Result>(kItemStatusMap[status]) : Result::Unavailable;
}

uint32_t ResolveItem(GameDataServices& services, GameUnits& units, const core::OwnerKey& owner, uint64_t handle,
                     void*& item) noexcept {
	item = nullptr;
	if (handle == 0) {
		return kNullHandle;
	}
	HandleRegistry::Item entry;
	switch (services.Handles().ResolveItem(owner, handle, entry)) {
	case HandleRegistry::Status::Ok:
		break;
	case HandleRegistry::Status::OwnerMismatch:
		return kOwnerMismatch;
	case HandleRegistry::Status::Stale:
		return kStale;
	}
	void* unit = units.FindItem(ItemIdentity {entry.unitId, entry.seed0, entry.seed1, entry.ownerUnitId});
	if (unit == nullptr || services.Handles().Epoch() != entry.epoch) {
		return kStale;
	}
	item = unit;
	return kResolved;
}

uint32_t ResolvePlayer(GameDataServices& services, GameUnits& units, const core::OwnerKey& owner, uint64_t handle,
                       void*& player) noexcept {
	player = nullptr;
	if (handle == 0) {
		return kNullHandle;
	}
	HandleRegistry::Player entry;
	switch (services.Handles().ResolvePlayer(owner, handle, entry)) {
	case HandleRegistry::Status::Ok:
		break;
	case HandleRegistry::Status::OwnerMismatch:
		return kOwnerMismatch;
	case HandleRegistry::Status::Stale:
		return kStale;
	}
	void* unit = units.FindPlayer(entry.unitId);
	if (unit == nullptr || services.Handles().Epoch() != entry.epoch) {
		return kStale;
	}
	player = unit;
	return kResolved;
}

// Ordinary reads run on the UI thread or inside a scheduled game-thread
// callback (then with .
bool ReadThreadOk(const GameRuntime& runtime) noexcept {
	return runtime.OnUiThread() || (runtime.OnGameThread() && runtime.ScheduledGame() != nullptr);
}

// Reference quirk (confirmed in the disassembly at
//): a null context with a valid output pointer returns 8.
Result NullArgumentResult(const void* output) noexcept {
	return output != nullptr ? Result::CallbackFault : Result::InvalidArgument;
}

// The most sockets a cube recipe that returns the input item
// ("useitem" output, type 0xfe) can give it.
GameRead CubeSockets(GameRuleGame& game, void* item, const SocketItemFacts& facts, const ItemRowFacts& self,
                     uint8_t base, uint8_t& sockets) noexcept {
	sockets = 0;
	const uint32_t count = base != 0 ? game.CubeRecipeCount(facts.bank) : 0;
	uint8_t        best  = 0;
	for (uint32_t row = 0; row < count; ++row) {
		CubeRecipeFacts recipe;
		const GameRead  read = game.ReadCubeRecipe(facts.bank, row, recipe);
		if (read == GameRead::Unsupported) {
			return read;
		}
		if (read != GameRead::Ok || !recipe.enabled) {
			continue;
		}
		for (int k = 0; k < 3; ++k) {
			const CubeSocketOutput& output = recipe.outputs[k];
			if (output.type != 0xfe) {
				continue;
			}
			const uint32_t quality = output.quality == 9 ? 9u : facts.quality;
			uint8_t        given   = 0;
			if ((output.flags & 2) != 0 && output.sockets != 0) {
				given = std::min(output.sockets, base);
				if (quality - 5 < 4) {
					given = 1;
				} else if (quality == 9 || quality == 4) {
					given = std::min<uint8_t>(given, 3);
				}
			}
			for (const CubeSocketMod& mod : output.mods) {
				bool           adds = false;
				const GameRead prop = game.PropertyAddsSockets(facts.bank, mod.property, adds);
				if (prop == GameRead::Unsupported) {
					return prop;
				}
				if (prop != GameRead::Ok || !adds) {
					continue;
				}
				// max(1, param, min, max), capped at 0xff, then at base.
				int32_t value = std::max({1, static_cast<int32_t>(mod.param), static_cast<int32_t>(mod.min),
				                          static_cast<int32_t>(mod.max)});
				value         = std::min(value, 0xff);
				const uint8_t capped = std::min(static_cast<uint8_t>(value), base);
				given                = std::max(given, capped);
			}
			if (given == 0) {
				continue;
			}

			const CubeSocketInput& input = recipe.inputs[k];
			ItemRowFacts           inputRow;
			const GameRead         inputRead = game.ReadItemRow(facts.bank, input.id, inputRow);
			if (inputRead == GameRead::Unsupported) {
				return inputRead;
			}
			bool isType = false;
			if (input.id <= 0xffff && (input.flags & 2) != 0) {
				const GameRead typeRead = game.ItemIsType(item, input.id, isType);
				if (typeRead == GameRead::Unsupported) {
					return typeRead;
				}
			}

			bool matches = false;
			if ((input.flags & 1) == 0) {
				matches = isType && (input.flags & 2) != 0;
			} else if (input.id == 0xffffffff) {
				matches = true;
			} else if ((input.flags & 0x80) != 0) {
				// Any tier of the same base: the input code must be the item's
				// own code or a lower tier of it.
				if (inputRead == GameRead::Ok) {
					const uint32_t code = inputRow.code;
					if (self.code == self.normCode) {
						matches = code == self.code;
					} else if (self.code == self.uberCode) {
						matches = code == self.normCode || code == self.code;
					} else if (self.code == self.ultraCode) {
						matches = code == self.code || code == self.normCode || code == self.uberCode;
					}
				}
			} else {
				matches = facts.classId == input.id;
			}
			if (!matches) {
				continue;
			}

			const uint16_t flags = input.flags;
			if (input.quality != 0 && input.quality != static_cast<uint8_t>(facts.quality)) {
				continue;
			}
			if ((flags & 0x004) != 0 && facts.hasSockets) { // nos
				continue;
			}
			if ((flags & 0x008) != 0 && !facts.hasSockets) { // sock
				continue;
			}
			const bool ethereal = (facts.itemFlags & 0x400000) != 0;
			if ((flags & 0x010) != 0 && !ethereal) { // eth
				continue;
			}
			if ((flags & 0x020) != 0 && ethereal) { // noe
				continue;
			}
			if ((flags & 0x800) != 0 && (facts.itemFlags & 0x4000000) != 0) { // not a runeword
				continue;
			}
			if ((flags & 0x100) != 0 && self.code != self.normCode) {
				continue;
			}
			if ((flags & 0x200) != 0 && self.code != self.uberCode) {
				continue;
			}
			if ((flags & 0x400) != 0 && self.code != self.ultraCode) {
				continue;
			}
			if ((flags & 0x040) != 0 && (input.level == 0 || facts.inputLevel != static_cast<uint32_t>(input.level) - 1)) {
				continue;
			}
			best = std::max(best, given);
		}
	}
	sockets = best;
	return GameRead::Ok;
}

}

GameRead ComputeMaxSockets(GameRuleGame& game, void* item, uint32_t& sockets) noexcept {
	sockets = 0;
	SocketItemFacts facts;
	GameRead        read = game.ReadSocketItem(item, facts);
	if (read != GameRead::Ok) {
		return read == GameRead::Missing ? GameRead::Ok : read;
	}
	ItemRowFacts self;
	read = game.ReadItemRow(facts.bank, facts.classId, self);
	if (read != GameRead::Ok) {
		return read == GameRead::Missing ? GameRead::Ok : read;
	}
	ItemTypeSocketFacts type;
	read = game.ReadItemTypeSockets(facts.bank, self.typeIndex, type);
	if (read != GameRead::Ok) {
		return read == GameRead::Missing ? GameRead::Ok : read;
	}

	// MaxSockets1..3 by item level against the two thresholds.
	size_t tier = 0;
	if (type.levelThreshold[0] < facts.itemLevel) {
		tier = type.levelThreshold[1] < facts.itemLevel ? 2 : 1;
	}
	const uint16_t cells     = static_cast<uint16_t>(self.invWidth * self.invHeight);
	const uint8_t  sizeLimit = static_cast<uint8_t>(std::min<uint16_t>(cells, 6));
	const uint8_t  base      = std::min({self.gemSockets, type.maxSockets[tier], sizeLimit});

	// The socket quest limit by quality: set/unique/crafted/tempered (5-9) 1,
	// low/normal/superior (1-3) the base, magic (4) at most 2, others none.
	uint8_t quest = 0;
	if (base != 0) {
		if (facts.quality - 5 < 5) {
			quest = 1;
		} else if (facts.quality - 1 < 3) {
			quest = base;
		} else if (facts.quality == 4) {
			quest = std::min<uint8_t>(base, 2);
		}
	}

	uint8_t cube = 0;
	read         = CubeSockets(game, item, facts, self, base, cube);
	if (read == GameRead::Unsupported) {
		return read;
	}
	sockets = std::max(cube, quest);
	return GameRead::Ok;
}

GameRuleProvider::GameRuleProvider(GameDataServices& services) noexcept : services_(services) {}

Result GameRuleProvider::ResolveItemForRead(const D2RL::PluginContext* context, D2RL::ItemHandle handle,
                                            void*& item) noexcept {
	item = nullptr;
	if (context == nullptr) {
		return Result::InvalidArgument;
	}
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.gameRules == nullptr) {
		return Result::Unavailable;
	}
	if (!ReadThreadOk(*game.runtime)) {
		return Result::Busy;
	}
	core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	return MapItemStatus(ResolveItem(services_, *game.units, use.Snapshot().key, handle, item));
}

Result GameRuleProvider::GetMaxSockets(const D2RL::PluginContext* context, D2RL::ItemHandle handle,
                                       uint32_t* maximum) noexcept {
	if (maximum == nullptr) {
		return Result::InvalidArgument;
	}
	*maximum      = 0;
	void*  item   = nullptr;
	Result result = ResolveItemForRead(context, handle, item);
	if (result != Result::Success) {
		return result;
	}
	uint32_t sockets = 0;
	if (ComputeMaxSockets(*services_.Game().gameRules, item, sockets) != GameRead::Ok) {
		return Result::Unavailable;
	}
	*maximum = sockets;
	return Result::Success;
}

Result GameRuleProvider::GetTotalMaxStack(const D2RL::PluginContext* context, D2RL::ItemHandle handle,
                                          uint32_t* maximum) noexcept {
	if (maximum == nullptr) {
		return Result::InvalidArgument;
	}
	*maximum      = 0;
	void*  item   = nullptr;
	Result result = ResolveItemForRead(context, handle, item);
	if (result != Result::Success) {
		return result;
	}
	int32_t stack = -1;
	if (services_.Game().gameRules->TotalMaxStack(item, stack) != GameRead::Ok || stack < 0) {
		return Result::Unavailable;
	}
	*maximum = static_cast<uint32_t>(stack);
	return Result::Success;
}

Result GameRuleProvider::GetRuntimeMaxSkillLevel(const D2RL::PluginContext* context, uint32_t skillId,
                                                 uint32_t* maximum) noexcept {
	if (context == nullptr || maximum == nullptr) {
		return NullArgumentResult(maximum);
	}
	*maximum            = 0;
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.gameRules == nullptr) {
		return Result::Unavailable;
	}
	const GameRuntime& runtime = *game.runtime;
	if (!ReadThreadOk(runtime)) {
		return Result::Busy;
	}
	core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}

	// The edition byte: the scheduled server game's, else on the UI
	// thread with a session the local player's.
	uint8_t bank = 0;
	if (runtime.OnGameThread() && runtime.ScheduledGame() != nullptr) {
		bank = game.gameRules->GameBank(runtime.ScheduledGame());
	} else {
		if (!runtime.OnUiThread() || runtime.SessionToken() == 0) {
			return Result::Unavailable;
		}
		void* player = game.units->LocalPlayer();
		if (player == nullptr) {
			return Result::Unavailable;
		}
		bank = game.gameRules->UnitBank(player);
	}
	if (bank == 0) {
		return Result::Unavailable;
	}
	SkillRuleFacts rules;
	switch (game.gameRules->ReadSkillRules(bank, skillId, rules)) {
	case GameRead::Ok:
		break;
	case GameRead::Missing:
		return Result::NotFound;
	case GameRead::Unsupported:
		return Result::Unavailable;
	}
	*maximum = rules.maxLevel != 0 ? rules.maxLevel : 20u;
	return Result::Success;
}

Result GameRuleProvider::CanAllocateSkill(const D2RL::PluginContext* context, D2RL::PlayerHandle handle,
                                          uint32_t skillId, bool* allowed) noexcept {
	if (context == nullptr || allowed == nullptr) {
		return NullArgumentResult(allowed);
	}
	*allowed            = false;
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.gameRules == nullptr) {
		return Result::Unavailable;
	}
	// Needs the scheduled game-thread callback.
	if (!game.runtime->OnGameThread() || game.runtime->ScheduledGame() == nullptr) {
		return Result::Busy;
	}
	core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	void*          player = nullptr;
	const uint32_t status = ResolvePlayer(services_, *game.units, use.Snapshot().key, handle, player);
	switch (status) {
	case kResolved:
		break;
	case 1:
	case 2:
		return static_cast<Result>(status);
	case 5:
		return Result::NotFound;
	case 6:
		return Result::Busy;
	case 7:
		return Result::OwnerInactive;
	case kOwnerMismatch:
	case kStale:
		return Result::StaleHandle;
	default:
		return Result::Unavailable;
	}

	GameRuleGame&  rulesGame = *game.gameRules;
	const uint8_t  bank      = rulesGame.UnitBank(player);
	SkillRuleFacts rules;
	switch (rulesGame.ReadSkillRules(bank, skillId, rules)) {
	case GameRead::Ok:
		break;
	case GameRead::Missing:
		return Result::NotFound;
	case GameRead::Unsupported:
		return Result::Unavailable;
	}

	// The three skill gates, short-circuited in order.
	bool gatesPass = false;
	for (uint32_t gate = 0; gate < 3; ++gate) {
		if (rulesGame.SkillGate(gate, player, skillId, gatesPass) != GameRead::Ok) {
			return Result::Unavailable;
		}
		if (!gatesPass) {
			break;
		}
	}
	void* skill = nullptr;
	if (rulesGame.PlayerSkill(player, skillId, skill) != GameRead::Ok) {
		return Result::Unavailable;
	}
	int32_t baseLevel = 0;
	if (skill != nullptr && rulesGame.SkillLevel(player, skill, false, baseLevel) != GameRead::Ok) {
		return Result::Unavailable;
	}
	const uint32_t maxLevel = rules.maxLevel != 0 ? rules.maxLevel : 20u;

	// Point cost: the skpoints calc at the current level, 1 without one.
	int32_t cost = 1;
	if (rules.pointCostCalc != -1) {
		int32_t level = 0;
		if (skill != nullptr && rulesGame.SkillLevel(player, skill, true, level) != GameRead::Ok) {
			return Result::Unavailable;
		}
		if (rulesGame.EvaluateSkillCalc(bank, player, rules.pointCostCalc, skillId, level, cost) != GameRead::Ok) {
			return Result::Unavailable;
		}
	}
	// Stat 5 (newskills): unspent skill points.
	int64_t points = 0;
	if (rulesGame.UnitStat(player, 5, 0, points) != GameRead::Ok) {
		return Result::Unavailable;
	}
	*allowed = cost >= 0 && cost <= points && gatesPass && baseLevel < static_cast<int32_t>(maxLevel);
	return Result::Success;
}

namespace {

GameRuleProvider* ActiveProvider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->GameRules() : nullptr;
}

// Slot trampolines.
Result __cdecl GetMaxSocketsThunk(const D2RL::PluginContext* context, D2RL::ItemHandle item, uint32_t* maximum) noexcept {
	GameRuleProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->GetMaxSockets(context, item, maximum) : Result::Unavailable;
}

Result __cdecl GetTotalMaxStackThunk(const D2RL::PluginContext* context, D2RL::ItemHandle item,
                                     uint32_t* maximum) noexcept {
	GameRuleProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->GetTotalMaxStack(context, item, maximum) : Result::Unavailable;
}

Result __cdecl GetRuntimeMaxSkillLevelThunk(const D2RL::PluginContext* context, uint32_t skillId,
                                            uint32_t* maximum) noexcept {
	GameRuleProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->GetRuntimeMaxSkillLevel(context, skillId, maximum) : Result::Unavailable;
}

Result __cdecl CanAllocateSkillThunk(const D2RL::PluginContext* context, D2RL::PlayerHandle player, uint32_t skillId,
                                     bool* allowed) noexcept {
	GameRuleProvider* provider = ActiveProvider();
	return provider != nullptr ? provider->CanAllocateSkill(context, player, skillId, allowed) : Result::Unavailable;
}

// Static service table: size 0x28, version 1, slots at
// 0x08 getMaxSockets, 0x10 getTotalMaxStack, 0x18 getRuntimeMaxSkillLevel,
// 0x20 canAllocateSkill.
constexpr D2RL::GameRuleService kTable {
	D2RL::GameRuleServiceSize,        D2RL::GameRuleService::AbiVersion, &GetMaxSocketsThunk, &GetTotalMaxStackThunk,
	&GetRuntimeMaxSkillLevelThunk, &CanAllocateSkillThunk,
};
static_assert(D2RL::GameRuleServiceSize == 0x28);

}

const void* GameRuleProvider::Table() const noexcept {
	const GameData game = services_.Game();
	return game.runtime != nullptr && game.units != nullptr && game.gameRules != nullptr ? &kTable : nullptr;
}

}
