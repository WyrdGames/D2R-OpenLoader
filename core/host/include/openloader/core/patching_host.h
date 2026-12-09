#pragma once

#include <openloader/core/core.h>

#include <openloader/patching/patching.h>

#include <D2RLPlugin/api.h>

namespace openloader::core {

// Connects ol_patching to the core. It is the engine's HostBridge (owners
// come from the core's owner registry, failure lines go to the plugin's log),
// the core's PatchApiBackend (the direct patch and hook slots run through the
// engine), and an owner lifecycle hook that drives the engine's teardown:
// QuiesceOwner -> OnOwnerQuiesce (Mutation restore)
// core, after quiesce and before the unload export
// -> OnOwnerRemoveInlineHooks (RemovePluginInlineHooks)
// FinalizeOwner -> OnOwnerRemoveInlineHooks, OnOwnerFinalize
// The engine's OwnerId is the owner generation, which never repeats.
// It also provides the Mutation (19) and Diagnostics (10) service tables.
// Constructing it initializes the engine; destroying it shuts the engine down.
class PatchingHost final : public patching::HostBridge, public PatchApiBackend, public OwnerLifecycleHook {
public:
	PatchingHost(Core& core, const patching::EngineOptions& options);
	~PatchingHost() override;
	PatchingHost(const PatchingHost&)            = delete;
	PatchingHost& operator=(const PatchingHost&) = delete;

	// Registers both services and attaches the lifecycle hook.
	void Attach();
	// Removes the services this host registered and the lifecycle hook.
	void Detach();

	[[nodiscard]] static patching::OwnerId EngineOwner(const OwnerKey& key) noexcept { return key.generation; }

	// patching::HostBridge
	bool      FindOwner(const D2RL::PluginContext* context, patching::OwnerInfo& owner) noexcept override;
	bool      AcquireOwnerUse(const D2RL::PluginContext* context, patching::OwnerInfo& owner, uintptr_t& use) noexcept override;
	void      ReleaseOwnerUse(uintptr_t use) noexcept override;
	void      Log(const D2RL::PluginContext* context, patching::LogLevel level, const char* message) noexcept override;
	uintptr_t GameImageBase() noexcept override;

	// PatchApiBackend
	bool PatchBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, const void* bytes,
	                uint32_t size) noexcept override;
	bool PatchFill(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint8_t value,
	               uint32_t size) noexcept override;
	bool PatchWrite(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t value,
	                uint32_t size) noexcept override;
	bool PatchRel32(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t targetRva,
	                uint32_t size, D2RL::Rel32PatchKind kind) noexcept override;
	bool CheckExpectedBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize) noexcept override;
	bool InstallInlineHook(const OwnerKey& owner, const D2RL::InlineHookRegistration& hook) noexcept override;
	void RemoveOwnerInlineHooks(const OwnerKey& owner) noexcept override;

	// OwnerLifecycleHook
	void QuiesceOwner(const OwnerKey& owner) noexcept override;
	void FinalizeOwner(const OwnerKey& owner) noexcept override;

private:
	class TableProvider final : public ServiceProvider {
	public:
		TableProvider(D2RL::ServiceId id, uint32_t version, const void* table) noexcept : id_(id), version_(version), table_(table) {}
		[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return id_; }
		[[nodiscard]] uint32_t Version() const noexcept override { return version_; }
		[[nodiscard]] const void* Table() const noexcept override { return table_; }

	private:
		D2RL::ServiceId id_;
		uint32_t        version_;
		const void*     table_;
	};

	bool Describe(const OwnerKey& key, const D2RL::PluginContext* context, patching::OwnerInfo& owner) noexcept;

	Core&           core_;
	D2RL::PluginApi engine_ {};
	TableProvider   mutation_;
	TableProvider   diagnostics_;
	bool            attached_ = false;
};

}
