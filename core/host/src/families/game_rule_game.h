#pragma once

#include <openloader/core/game_symbols.h>
#include <openloader/gamedata/game_rules.h>

#include <excpt.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

namespace openloader::core {

// SEH-guarded game access and symbol binding shared by the item and game-rule backends.
namespace game_access {

inline bool ReadBytes(const void* base, size_t offset, void* out, size_t size) noexcept {
	__try {
		std::memcpy(out, static_cast<const uint8_t*>(base) + offset, size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

template <class T>
bool TryRead(const void* base, size_t offset, T& out) noexcept {
	if (base == nullptr) {
		return false;
	}
	return ReadBytes(base, offset, &out, sizeof(T));
}

template <class T>
T Read(const void* base, size_t offset) noexcept {
	T value {};
	(void)TryRead(base, offset, value);
	return value;
}

template <class R, class... A>
R Call(R (*fn)(A...), std::type_identity_t<R> fallback, std::type_identity_t<A>... args) noexcept {
	__try {
		return fn(args...);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return fallback;
	}
}

template <class R, class... A>
bool TryCall(R (*fn)(A...), std::type_identity_t<R>& out, std::type_identity_t<A>... args) noexcept {
	__try {
		out = fn(args...);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

// Resolves each symbol and remembers the first one that is not bound.
class Resolver {
public:
	Resolver(const GameSymbols& symbols, std::string& missing) noexcept : symbols_(symbols), missing_(missing) {}

	template <class F>
	F Fn(const char* name) {
		F fn = symbols_.Fn<F>(name);
		if (fn == nullptr) {
			Miss(name);
		}
		return fn;
	}

	void* Var(const char* name) {
		void* address = symbols_.Var(name);
		if (address == nullptr) {
			Miss(name);
		}
		return address;
	}

	size_t Field(const char* name) {
		const std::optional<uintptr_t> offset = symbols_.Field(name);
		if (!offset) {
			Miss(name);
		}
		return offset.value_or(0);
	}

	uint32_t Const(const char* name) { return static_cast<uint32_t>(Const64(name)); }

	uint64_t Const64(const char* name) {
		const std::optional<uint64_t> value = symbols_.Const(name);
		if (!value) {
			Miss(name);
		}
		return value.value_or(0);
	}

	[[nodiscard]] bool Ok() const noexcept { return missing_.empty(); }

private:
	void Miss(const char* name) {
		if (missing_.empty()) {
			missing_ = name;
		}
	}

	const GameSymbols& symbols_;
	std::string&       missing_;
};

using DataTablesFn       = uint8_t* (*)(uint32_t set);
using ItemIntFn          = int32_t (*)(void* item);
using ItemIndexFn        = int32_t (*)(void* item, int32_t value);
using ReadWideUnitStatFn = int32_t (*)(void* unit, uint32_t statId, uint32_t layer);

}

// The max-sockets reads of GameRuleGame; every other read is Unsupported until a subclass provides it.
class SocketRuleAdapter : public gamedata::GameRuleGame {
public:
	explicit SocketRuleAdapter(game_access::Resolver& r);

	gamedata::GameRead ReadSocketItem(void* item, gamedata::SocketItemFacts& out) noexcept override;
	gamedata::GameRead ReadItemRow(uint8_t bank, uint32_t row, gamedata::ItemRowFacts& out) noexcept override;
	gamedata::GameRead ReadItemTypeSockets(uint8_t bank, uint32_t row, gamedata::ItemTypeSocketFacts& out) noexcept override;
	uint32_t           CubeRecipeCount(uint8_t bank) noexcept override;
	gamedata::GameRead ReadCubeRecipe(uint8_t bank, uint32_t row, gamedata::CubeRecipeFacts& out) noexcept override;
	gamedata::GameRead PropertyAddsSockets(uint8_t bank, uint32_t property, bool& adds) noexcept override;
	gamedata::GameRead ItemIsType(void* item, uint32_t type, bool& is) noexcept override;

	gamedata::GameRead TotalMaxStack(void*, int32_t&) noexcept override { return gamedata::GameRead::Unsupported; }
	uint8_t            GameBank(void*) noexcept override { return 0; }
	uint8_t            UnitBank(void*) noexcept override { return 0; }
	gamedata::GameRead ReadSkillRules(uint8_t, uint32_t, gamedata::SkillRuleFacts&) noexcept override {
		return gamedata::GameRead::Unsupported;
	}
	gamedata::GameRead SkillGate(uint32_t, void*, uint32_t, bool&) noexcept override { return gamedata::GameRead::Unsupported; }
	gamedata::GameRead PlayerSkill(void*, uint32_t, void*&) noexcept override { return gamedata::GameRead::Unsupported; }
	gamedata::GameRead SkillLevel(void*, void*, bool, int32_t&) noexcept override { return gamedata::GameRead::Unsupported; }
	gamedata::GameRead EvaluateSkillCalc(uint8_t, void*, int32_t, uint32_t, int32_t, int32_t&) noexcept override {
		return gamedata::GameRead::Unsupported;
	}
	gamedata::GameRead UnitStat(void*, uint32_t, uint32_t, int64_t&) noexcept override { return gamedata::GameRead::Unsupported; }

protected:
	game_access::DataTablesFn dataTables_;
	size_t                    unitKind_, unitDataSet_;
	uint32_t                  kindItem_;

private:
	gamedata::GameRead Row(uint8_t bank, size_t rowsOffset, size_t countOffset, uint32_t stride, uint32_t row,
	                       const uint8_t*& record) noexcept;

	game_access::ItemIndexFn        itemIsType_;
	game_access::ItemIndexFn        hasFlag_;
	game_access::ItemIntFn          itemLevel_;
	game_access::ItemIntFn          qualityRecord_;
	game_access::ReadWideUnitStatFn readWideStat_;
	size_t                          unitData_, unitClassId_;
	size_t                          itemDataQuality_, itemDataFlags_;
	size_t                          itemRows_, itemCount_, itemRecordCode_;
	size_t                          itemTypeRows_, itemTypeCount_;
	size_t                          propertiesRows_, propertiesCount_;
	size_t                          cubeMainRows_, cubeMainCount_;
	size_t   itemNormCode_, itemUberCode_, itemUltraCode_, itemInvHeight_, itemInvWidth_, itemTypeIndex_, itemGemSockets_;
	size_t   itemTypeMaxSockets_, itemTypeThresholds_;
	size_t   cubeMainEnabled_, cubeMainInputs_, cubeInputFlags_, cubeInputId_, cubeInputQuality_, cubeInputLevel_;
	size_t   cubeMainOutputs_, cubeOutputFlags_, cubeOutputQuality_, cubeOutputSockets_, cubeOutputType_, cubeOutputMods_;
	size_t   cubeModProperty_, cubeModParam_, cubeModMin_, cubeModMax_;
	size_t   propertyFuncs_, propertyStats_;
	uint32_t itemRecordStride_, itemTypeStride_;
	uint32_t propertiesRowStride_, cubeMainRowStride_, cubeMainInputStride_, cubeMainOutputStride_, cubeMainModStride_;
	int32_t  statSockets_;
};

// Returns null when any required game or compat symbol does not resolve, setting missing to the first one.
std::unique_ptr<gamedata::GameRuleGame> CreateGameRuleGame(const GameSymbols& symbols, std::string& missing);

}
