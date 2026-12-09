#include <openloader/gamedata/handles.h>

#include <openloader/gamedata/game.h>

#include <algorithm>

namespace openloader::gamedata {

void HandleRegistry::SetRuntime(const GameRuntime* runtime) noexcept {
	std::lock_guard lock(mutex_);
	runtime_ = runtime;
}

void HandleRegistry::SyncSessionLocked() {
	const uint64_t token = runtime_ != nullptr ? runtime_->SessionToken() : 0;
	if (token != sessionToken_) {
		players_.clear();
		items_.clear();
		epoch_ = epoch_ + 1 + (epoch_ == UINT64_MAX ? 1 : 0);
		sessionToken_ = token;
	}
}

uint64_t HandleRegistry::Epoch() {
	std::lock_guard lock(mutex_);
	SyncSessionLocked();
	return epoch_;
}

uint64_t HandleRegistry::AcquirePlayer(const core::OwnerKey& owner, uint32_t unitId) {
	std::lock_guard lock(mutex_);
	SyncSessionLocked();
	for (const auto& entry : players_) {
		if (entry.owner == owner && entry.value.epoch == epoch_ && entry.value.unitId == unitId) {
			return entry.handle;
		}
	}
	if (players_.size() + items_.size() >= Capacity) {
		return 0;
	}
	const uint64_t handle = nextPlayer_++;
	players_.push_back({owner, handle, Player {epoch_, unitId}});
	return handle;
}

uint64_t HandleRegistry::AcquireItem(const core::OwnerKey& owner, uint32_t unitId, uint32_t seed0, uint32_t seed1,
                                     uint32_t ownerUnitId) {
	std::lock_guard lock(mutex_);
	SyncSessionLocked();
	for (auto& entry : items_) {
		const Item& item = entry.value;
		if (entry.owner == owner && item.epoch == epoch_ && item.unitId == unitId && item.seed0 == seed0 &&
		    item.seed1 == seed1) {
			if (entry.value.ownerUnitId == 0 && ownerUnitId != 0) {
				entry.value.ownerUnitId = ownerUnitId;
			}
			return entry.handle;
		}
	}
	if (players_.size() + items_.size() >= Capacity) {
		return 0;
	}
	const uint64_t handle = nextItem_++;
	items_.push_back({owner, handle, Item {epoch_, unitId, seed0, seed1, ownerUnitId}});
	return handle;
}

HandleRegistry::Status HandleRegistry::ResolvePlayer(const core::OwnerKey& owner, uint64_t handle, Player& out) {
	std::lock_guard lock(mutex_);
	SyncSessionLocked();
	const auto it = std::find_if(players_.begin(), players_.end(), [&](const PlayerEntry& e) { return e.handle == handle; });
	if (handle == 0 || it == players_.end()) {
		return Status::Stale;
	}
	if (!(it->owner == owner)) {
		return Status::OwnerMismatch;
	}
	if (it->value.epoch != epoch_) {
		return Status::Stale;
	}
	out = it->value;
	return Status::Ok;
}

HandleRegistry::Status HandleRegistry::ResolveItem(const core::OwnerKey& owner, uint64_t handle, Item& out) {
	std::lock_guard lock(mutex_);
	SyncSessionLocked();
	const auto it = std::find_if(items_.begin(), items_.end(), [&](const ItemEntry& e) { return e.handle == handle; });
	if (handle == 0 || it == items_.end()) {
		return Status::Stale;
	}
	if (!(it->owner == owner)) {
		return Status::OwnerMismatch;
	}
	if (it->value.epoch != epoch_) {
		return Status::Stale;
	}
	out = it->value;
	return Status::Ok;
}

void HandleRegistry::ReleaseOwner(const core::OwnerKey& owner) {
	std::lock_guard lock(mutex_);
	std::erase_if(players_, [&](const PlayerEntry& e) { return e.owner == owner; });
	std::erase_if(items_, [&](const ItemEntry& e) { return e.owner == owner; });
}

size_t HandleRegistry::Count() const {
	std::lock_guard lock(mutex_);
	return players_.size() + items_.size();
}

}
