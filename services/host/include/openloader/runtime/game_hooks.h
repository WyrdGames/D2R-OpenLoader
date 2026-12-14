#pragma once

#include <openloader/core/owners.h>

#include <D2RLPlugin/handles.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace openloader::runtime {

// What the gameplay-event poll reads from the client each root-widget update.
// The reference poll reads these fields straight from game memory;
// GameplayHooks::ReadGameplay fills them here.
struct GameplaySnapshot {
	bool      valid = true;      // false: the read faulted, so the poll skips this frame
	uintptr_t game = 0;          //0 when no game is running
	bool      hasPlayer = false; // local player unit present and of unit type 0
	uint32_t  playerId  = 0;     // unit id
	int32_t   act            = -1;
	int32_t   level          = -1; // level id of the unit's room, -1 when none
	int32_t   characterLevel = -1; // stat 12
	uint32_t  mode           = 0;  // unit mode; 0 (death) and 0x11 (dead) count as dead
	// Quest flag words, 48 per difficulty; bit 0x2000 is PrimaryGoalDone.
	std::array<std::array<uint16_t, 48>, 3> quests {};
	// Per difficulty: false until that difficulty's quest buffer exists; the poll baselines each once present.
	std::array<bool, 3> hasQuests {true, true, true};
};

inline constexpr uint16_t QuestPrimaryGoalDone = 0x2000;

// The gameplay poll's game side, installable apart from GameHooks; the default reads no game.
class GameplayHooks {
public:
	virtual ~GameplayHooks() = default;
	virtual GameplaySnapshot ReadGameplay() noexcept { return {}; }
};

// The game-side half of the runtime services. Everything the services need
// from the running game goes through here, so tests can use a fake. The
// default answers as if no game were running.
// A host drives the UI-thread and game-thread drains, the gameplay poll, the
// data-tables-loaded event, monster death, item tooltips and UI messages.
class GameHooks : public GameplayHooks {
public:

	// Localization. Strings are UTF-8 and stay valid until the next refresh.
	// Keys arrive qualified as "<namespace>:<key>".
	virtual const char* StringById(uint32_t id) noexcept { (void)id; return nullptr; }
	virtual const char* StringByKey(std::string_view qualifiedKey) noexcept { (void)qualifiedKey; return nullptr; }
	// Controller strings ("_xbox", "_ps4", "_ps5", "_switch" key suffixes).
	virtual bool     UseControllerStrings() noexcept { return false; }
	virtual uint32_t ControllerPlatform() noexcept { return 0; }
	// RefreshLocalizationStrings and
	// RefreshLocalizationStringsAfterRemoval, run when plugin string
	// resources change.
	virtual bool RefreshStrings() noexcept { return true; }
	virtual void RefreshStringsAfterRemoval() noexcept {}

	// Shared events: the per-plugin handle for the hovered item.
	virtual D2RL::ItemHandle ItemHandleFor(const core::OwnerKey& owner, const void* item) noexcept {
		(void)owner;
		(void)item;
		return D2RL::InvalidItemHandle;
	}
};

}
