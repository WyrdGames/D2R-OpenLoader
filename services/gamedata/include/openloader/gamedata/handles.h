#pragma once

#include <openloader/core/owners.h>

#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

namespace openloader::gamedata {

class GameRuntime;

// Player and item handles shared by the Inventory, Item, GameRule and
// ItemInteraction services. State: mutex, player entries, item entries,
// player counter, item counter, session epoch, last session token.
// A handle belongs to the owner {context, generation} that received it and to
// the session epoch it was minted in. Players and items together are capped
// at 0x4000 entries; past that, acquisition returns 0.
class HandleRegistry {
public:
	enum class Status { Ok, Stale, OwnerMismatch };

	struct Player {
		uint64_t epoch  = 0;
		uint32_t unitId = 0;
	};
	struct Item {
		uint64_t epoch       = 0;
		uint32_t unitId      = 0;
		uint32_t seed0       = 0;
		uint32_t seed1       = 0;
		uint32_t ownerUnitId = 0; // owning player's unit id, 0 when unknown
	};

	static constexpr size_t Capacity = 0x4000;

	explicit HandleRegistry(const GameRuntime* runtime = nullptr) noexcept : runtime_(runtime) {}

	void SetRuntime(const GameRuntime* runtime) noexcept;

	// The existing handle for (owner, epoch, unitId) or a new one.
	[[nodiscard]] uint64_t AcquirePlayer(const core::OwnerKey& owner, uint32_t unitId);
	// Matches on owner, epoch, unit id and both seeds. A known
	// entry with no owner unit id adopts ownerUnitId.
	[[nodiscard]] uint64_t AcquireItem(const core::OwnerKey& owner, uint32_t unitId, uint32_t seed0, uint32_t seed1,
	                                   uint32_t ownerUnitId);

	// (first half): missing handle -> Stale, other owner ->
	// OwnerMismatch, older epoch -> Stale.
	[[nodiscard]] Status ResolvePlayer(const core::OwnerKey& owner, uint64_t handle, Player& out);
	[[nodiscard]] Status ResolveItem(const core::OwnerKey& owner, uint64_t handle, Item& out);

	// The current epoch after checking the session token.
	[[nodiscard]] uint64_t Epoch();

	// Drops every entry of the owner (on finalize).
	void ReleaseOwner(const core::OwnerKey& owner);
	[[nodiscard]] size_t Count() const;

private:
	struct PlayerEntry {
		core::OwnerKey owner;
		uint64_t       handle = 0;
		Player         value;
	};
	struct ItemEntry {
		core::OwnerKey owner;
		uint64_t       handle = 0;
		Item           value;
	};

	void SyncSessionLocked();

	const GameRuntime*       runtime_ = nullptr;
	mutable std::mutex       mutex_;
	std::vector<PlayerEntry> players_;
	std::vector<ItemEntry>   items_;
	uint64_t                 nextPlayer_   = 1;
	uint64_t                 nextItem_     = 1;
	uint64_t                 epoch_        = 1;
	uint64_t                 sessionToken_ = 0;
};

}
