#include <openloader/core/owners.h>

#include <algorithm>

namespace openloader::core {

OwnerUse::OwnerUse(OwnerUse&& other) noexcept : registry_(other.registry_), snapshot_(other.snapshot_) {
	other.registry_ = nullptr;
}

OwnerUse& OwnerUse::operator=(OwnerUse&& other) noexcept {
	if (this != &other) {
		Release();
		registry_       = other.registry_;
		snapshot_       = other.snapshot_;
		other.registry_ = nullptr;
	}
	return *this;
}

OwnerUse::~OwnerUse() {
	Release();
}

void OwnerUse::Release() noexcept {
	if (registry_ != nullptr) {
		registry_->ReleaseUse(snapshot_.key);
		registry_ = nullptr;
	}
}

void OwnerRegistry::AddHook(OwnerLifecycleHook* hook) {
	std::lock_guard lock(mutex_);
	if (hook != nullptr && std::find(hooks_.begin(), hooks_.end(), hook) == hooks_.end()) {
		hooks_.push_back(hook);
	}
}

void OwnerRegistry::RemoveHook(OwnerLifecycleHook* hook) {
	std::lock_guard lock(mutex_);
	hooks_.erase(std::remove(hooks_.begin(), hooks_.end(), hook), hooks_.end());
}

std::vector<OwnerLifecycleHook*> OwnerRegistry::HooksSnapshot() const {
	std::lock_guard lock(mutex_);
	return hooks_;
}

std::optional<OwnerKey> OwnerRegistry::Register(const D2RL::PluginContext* context) {
	if (context == nullptr) {
		return std::nullopt;
	}
	std::lock_guard lock(mutex_);
	if (records_.contains(context)) {
		return std::nullopt;
	}
	Record record;
	record.generation = nextGeneration_++;
	records_.emplace(context, record);
	return OwnerKey {context, record.generation};
}

OwnerRegistry::Record* OwnerRegistry::FindLocked(const OwnerKey& key) {
	const auto it = records_.find(key.context);
	if (it == records_.end() || it->second.generation != key.generation) {
		return nullptr;
	}
	return &it->second;
}

namespace {

bool Admits(OwnerState state, AcquirePolicy policy) noexcept {
	switch (state) {
	case OwnerState::Loading:
	case OwnerState::Published:
		return true;
	case OwnerState::Quiesced:
	case OwnerState::Draining:
		return policy == AcquirePolicy::IncludeTeardown;
	default:
		return false;
	}
}

}

OwnerUse OwnerRegistry::Acquire(const D2RL::PluginContext* context, AcquirePolicy policy) {
	std::lock_guard lock(mutex_);
	const auto      it = records_.find(context);
	if (it == records_.end() || !Admits(it->second.state, policy)) {
		return {};
	}
	++it->second.uses;
	return OwnerUse(this, OwnerSnapshot {OwnerKey {context, it->second.generation}, it->second.state});
}

OwnerUse OwnerRegistry::Acquire(const OwnerKey& key, AcquirePolicy policy) {
	std::lock_guard lock(mutex_);
	Record*         record = FindLocked(key);
	if (record == nullptr || !Admits(record->state, policy)) {
		return {};
	}
	++record->uses;
	return OwnerUse(this, OwnerSnapshot {key, record->state});
}

OwnerUse OwnerRegistry::AcquirePublished(const D2RL::PluginContext* context) {
	std::lock_guard lock(mutex_);
	const auto      it = records_.find(context);
	if (it == records_.end() || it->second.state != OwnerState::Published) {
		return {};
	}
	++it->second.uses;
	return OwnerUse(this, OwnerSnapshot {OwnerKey {context, it->second.generation}, it->second.state});
}

void OwnerRegistry::ReleaseUse(const OwnerKey& key) noexcept {
	bool notify = false;
	{
		std::lock_guard lock(mutex_);
		if (Record* record = FindLocked(key); record != nullptr && record->uses > 0) {
			notify = --record->uses == 0;
		}
	}
	if (notify) {
		idle_.notify_all();
	}
}

void OwnerRegistry::WaitForUses(std::unique_lock<std::mutex>& lock, const OwnerKey& key) {
	idle_.wait(lock, [&] {
		const Record* record = FindLocked(key);
		return record == nullptr || record->uses == 0;
	});
}

void OwnerRegistry::QuiesceHooks(const OwnerKey& key) {
	for (OwnerLifecycleHook* hook : HooksSnapshot()) {
		hook->QuiesceOwner(key);
	}
}

bool OwnerRegistry::Publish(const OwnerKey& key) {
	{
		std::unique_lock lock(mutex_);
		Record*          record = FindLocked(key);
		if (record == nullptr || record->state != OwnerState::Loading) {
			return false;
		}
		record->state = OwnerState::Publishing;
		WaitForUses(lock, key);
	}
	bool published = true;
	for (OwnerLifecycleHook* hook : HooksSnapshot()) {
		if (!hook->PublishOwner(key)) {
			published = false;
			break;
		}
	}
	{
		std::lock_guard lock(mutex_);
		Record*         record = FindLocked(key);
		if (record == nullptr) {
			return false;
		}
		record->state = published ? OwnerState::Published : OwnerState::Draining;
	}
	if (!published) {
		QuiesceHooks(key);
	}
	return published;
}

bool OwnerRegistry::Drain(const OwnerKey& key) {
	{
		std::unique_lock lock(mutex_);
		Record*          record = FindLocked(key);
		if (record == nullptr || record->state == OwnerState::Finalizing) {
			return false;
		}
		record->state = OwnerState::Draining;
		WaitForUses(lock, key);
	}
	QuiesceHooks(key);
	return true;
}

bool OwnerRegistry::Finalize(const OwnerKey& key) {
	{
		std::unique_lock lock(mutex_);
		Record*          record = FindLocked(key);
		if (record == nullptr || record->state != OwnerState::Draining) {
			return false;
		}
		record->state = OwnerState::Finalizing;
		WaitForUses(lock, key);
	}
	for (OwnerLifecycleHook* hook : HooksSnapshot()) {
		hook->FinalizeOwner(key);
	}
	std::lock_guard lock(mutex_);
	if (FindLocked(key) != nullptr) {
		records_.erase(key.context);
	}
	return true;
}

bool OwnerRegistry::Rollback(const OwnerKey& key) {
	const bool drained = Drain(key);
	return Finalize(key) && drained;
}

bool OwnerRegistry::QuiescePublished(const OwnerKey& key) {
	{
		std::lock_guard lock(mutex_);
		Record*         record = FindLocked(key);
		if (record == nullptr) {
			return false;
		}
		if (record->state == OwnerState::Quiesced) {
			return true;
		}
		if (record->state != OwnerState::Published) {
			return false;
		}
		record->state = OwnerState::Quiesced;
	}
	QuiesceHooks(key);
	return true;
}

std::optional<OwnerSnapshot> OwnerRegistry::Find(const D2RL::PluginContext* context) const {
	std::lock_guard lock(mutex_);
	const auto      it = records_.find(context);
	if (it == records_.end()) {
		return std::nullopt;
	}
	return OwnerSnapshot {OwnerKey {context, it->second.generation}, it->second.state};
}

size_t OwnerRegistry::Count() const {
	std::lock_guard lock(mutex_);
	return records_.size();
}

uint32_t OwnerRegistry::UseCount(const D2RL::PluginContext* context) const {
	std::lock_guard lock(mutex_);
	const auto      it = records_.find(context);
	return it == records_.end() ? 0 : it->second.uses;
}

}
