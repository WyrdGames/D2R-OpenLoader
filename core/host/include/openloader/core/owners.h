#pragma once

#include <D2RLPlugin/context.h>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace openloader::core {

// Owner record states (state byte at record offset 0x10).
enum class OwnerState : uint8_t {
	Loading    = 0,
	Publishing = 1,
	Published  = 2,
	Quiesced   = 3,
	Draining   = 4,
	Finalizing = 5,
};

// Identifies one registration of a plugin context. Registries key their
// per-owner entries on both fields so a reused context address with a new
// generation never matches stale entries.
struct OwnerKey {
	const D2RL::PluginContext* context    = nullptr;
	uint64_t                   generation = 0;

	friend bool operator==(const OwnerKey&, const OwnerKey&) = default;
};

struct OwnerSnapshot {
	OwnerKey   key;
	OwnerState state = OwnerState::Loading;
};

// Per-service registries attach here. Every hook sees each owner phase:
// PublishOwner while the owner is Publishing; false fails publication.
// QuiesceOwner on drain, failed publication and runtime-fault quiesce.
// Registrations stop being reachable; the unload export has
// not run yet.
// FinalizeOwner once the owner is Finalizing and no use is in flight.
// Erase everything recorded for the key.
// Hooks run without the registry mutex held and may call back into the
// registry for other owners. They must not throw.
class OwnerLifecycleHook {
public:
	virtual ~OwnerLifecycleHook() = default;
	virtual bool PublishOwner(const OwnerKey& owner) noexcept { (void)owner; return true; }
	virtual void QuiesceOwner(const OwnerKey& owner) noexcept { (void)owner; }
	virtual void FinalizeOwner(const OwnerKey& owner) noexcept { (void)owner; }
};

// AcquirePluginOwnerUse policy flag.
enum class AcquirePolicy {
	Active,           // states 0 and 2
	IncludeTeardown,  // states 0, 2, 3 and 4 (QueryService and handle releases)
};

class OwnerRegistry;

// Holds an in-flight use of an owner. Release wakes waiters at zero
class OwnerUse {
public:
	OwnerUse() noexcept = default;
	OwnerUse(OwnerUse&& other) noexcept;
	OwnerUse& operator=(OwnerUse&& other) noexcept;
	OwnerUse(const OwnerUse&)            = delete;
	OwnerUse& operator=(const OwnerUse&) = delete;
	~OwnerUse();

	explicit operator bool() const noexcept { return registry_ != nullptr; }
	[[nodiscard]] const OwnerSnapshot& Snapshot() const noexcept { return snapshot_; }
	void Release() noexcept;

private:
	friend class OwnerRegistry;
	OwnerUse(OwnerRegistry* registry, OwnerSnapshot snapshot) noexcept : registry_(registry), snapshot_(snapshot) {}

	OwnerRegistry* registry_ = nullptr;
	OwnerSnapshot  snapshot_;
};

// Plugin service owner registry. Records are keyed by the address of the
// context the loader handed to the plugin, so a copy of the struct is unknown.
class OwnerRegistry {
public:
	OwnerRegistry()                                = default;
	OwnerRegistry(const OwnerRegistry&)            = delete;
	OwnerRegistry& operator=(const OwnerRegistry&) = delete;

	// Hooks run in registration order for publish and in the order given for
	// quiesce and finalize. Callers attach hooks before any owner exists.
	void AddHook(OwnerLifecycleHook* hook);
	void RemoveHook(OwnerLifecycleHook* hook);

	// RegisterPluginServiceOwner. Fails if the context is already
	// registered. Generations start at 1 and never repeat.
	[[nodiscard]] std::optional<OwnerKey> Register(const D2RL::PluginContext* context);

	// AcquirePluginOwnerUse and AcquirePublishedPluginOwnerUse.
	[[nodiscard]] OwnerUse Acquire(const D2RL::PluginContext* context, AcquirePolicy policy);
	[[nodiscard]] OwnerUse AcquirePublished(const D2RL::PluginContext* context);
	// Acquire bound to a generation, for handles captured earlier.
	[[nodiscard]] OwnerUse Acquire(const OwnerKey& key, AcquirePolicy policy);

	// PublishPluginServiceOwner: 0 -> 1, wait for uses, run every
	// hook's PublishOwner. A failure moves to 4 and quiesces all hooks;
	// success moves to 2.
	bool Publish(const OwnerKey& key);

	// DrainPluginServiceOwner and BeginPluginServiceTeardown
	// States below 4 move to 4, wait for uses, quiesce hooks.
	// Fails when the owner is missing or already finalizing.
	bool Drain(const OwnerKey& key);

	// FinalizePluginServiceOwner and FinishPluginServiceTeardown
	// Requires 4, moves to 5, waits for uses, finalizes hooks and
	// erases the record.
	bool Finalize(const OwnerKey& key);

	// RollbackPluginServiceOwner: Drain then Finalize.
	bool Rollback(const OwnerKey& key);

	// QuiescePublishedPluginOwner: 2 -> 3 and quiesce hooks after
	// unlocking. True when the owner is already quiesced.
	bool QuiescePublished(const OwnerKey& key);

	[[nodiscard]] std::optional<OwnerSnapshot> Find(const D2RL::PluginContext* context) const;
	[[nodiscard]] size_t Count() const;
	[[nodiscard]] uint32_t UseCount(const D2RL::PluginContext* context) const;

private:
	friend class OwnerUse;

	struct Record {
		uint64_t   generation = 0;
		OwnerState state      = OwnerState::Loading;
		uint32_t   uses       = 0;
	};

	void ReleaseUse(const OwnerKey& key) noexcept;
	Record* FindLocked(const OwnerKey& key);
	void WaitForUses(std::unique_lock<std::mutex>& lock, const OwnerKey& key);
	std::vector<OwnerLifecycleHook*> HooksSnapshot() const;
	void QuiesceHooks(const OwnerKey& key);

	mutable std::mutex                                             mutex_;
	std::condition_variable                                        idle_;
	std::unordered_map<const D2RL::PluginContext*, Record>         records_;
	std::vector<OwnerLifecycleHook*>                               hooks_;
	uint64_t                                                       nextGeneration_ = 1;
};

}
