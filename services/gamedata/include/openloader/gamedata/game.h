#pragma once

#include <cstdint>
#include <memory>

namespace openloader::gamedata {

// Every read or write of game memory goes through one of these interfaces.
// Each is declared next to its service (<service>.h). The 
// implementations use the reference game RVAs and offsets; tests use fakes.
class DataTableGame;
class CustomTableGame;
class GameRuleGame;
class EncounterGame;
class ItemGame;
class ItemInteractionGame;
class InventoryGame;

// Thread and session state the reference core keeps in globals and every
// game-data service consults.
class GameRuntime {
public:
	virtual ~GameRuntime() = default;
	// UI thread id captured by the Thread service.
	[[nodiscard]] virtual bool OnUiThread() const noexcept = 0;
	// Game thread id captured by the Thread service.
	[[nodiscard]] virtual bool OnGameThread() const noexcept = 0;
	// The server game of the scheduled game-thread callback running on this
	// thread, or null outside one.
	[[nodiscard]] virtual void* ScheduledGame() const noexcept = 0;
	// Client session token,: [].
	// Zero when no game session exists. A change makes every handle stale.
	[[nodiscard]] virtual uint64_t SessionToken() const noexcept = 0;
};

// Identity of a native item, as recorded in an item handle.
struct ItemIdentity {
	uint32_t unitId      = 0;
	uint32_t seed0       = 0; // []
	uint32_t seed1       = 0; // []
	uint32_t ownerUnitId = 0; // owning player's unit id, 0 when unknown
};

// Native units are opaque to the services. This interface finds them and
// reads the identity fields handles are built from.
class GameUnits {
public:
	virtual ~GameUnits() = default;
	// The authoritative local player: on the UI thread the client unit of
	// through (id); null when none.
	[[nodiscard]] virtual void* LocalPlayer() noexcept = 0;
	// In a scheduled callback (game, 0, id),
	// on the UI thread (id, 0). Null unless a player unit with that id.
	[[nodiscard]] virtual void* FindPlayer(uint32_t unitId) noexcept = 0;
	// The item unit with this identity (unit id and both seeds must match), or null.
	[[nodiscard]] virtual void* FindItem(const ItemIdentity& identity) noexcept = 0;
	// Unit of a player unit.
	[[nodiscard]] virtual uint32_t PlayerUnitId(void* player) noexcept = 0;
	// Identity of an item unit (unit type 4 with item data), false otherwise.
	[[nodiscard]] virtual bool ReadItemIdentity(void* item, ItemIdentity& identity) noexcept = 0;
};

struct GameData {
	GameRuntime*         runtime          = nullptr; // required by every service
	GameUnits*           units            = nullptr; // required by the handle-based services
	DataTableGame*       dataTables       = nullptr;
	CustomTableGame*     customTables     = nullptr;
	GameRuleGame*        gameRules        = nullptr;
	EncounterGame*       encounters       = nullptr;
	ItemGame*            items            = nullptr;
	ItemInteractionGame* itemInteractions = nullptr;
	InventoryGame*       inventory        = nullptr;
};

}
