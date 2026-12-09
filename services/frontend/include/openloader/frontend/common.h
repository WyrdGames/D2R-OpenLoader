#pragma once

#include <openloader/core/core.h>
#include <openloader/core/log.h>
#include <openloader/core/owners.h>
#include <openloader/core/services.h>

#include <D2RLPlugin/context.h>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace openloader::frontend {

// Common base of the six frontend providers. A provider is attached to the
// core it is registered with; the static service-table callbacks reach the
// attached instance through a per-service pointer that the provider sets in
// OnAttach and clears in OnDetach.
class ProviderBase : public core::ServiceProvider {
public:
	ProviderBase()                               = default;
	ProviderBase(const ProviderBase&)            = delete;
	ProviderBase& operator=(const ProviderBase&) = delete;
	~ProviderBase() override;

	// Binds the provider to a core and installs it in the core's registry.
	// Fails when the registry rejects the provider.
	bool AttachTo(core::Core& core);
	// Puts the placeholder back in the core and unbinds.
	void Detach();

	[[nodiscard]] core::Core* AttachedCore() const noexcept { return core_; }

protected:
	virtual void OnAttach() noexcept {}
	virtual void OnDetach() noexcept {}

	// AcquirePluginOwnerUse through the attached core. Empty when
	// the provider is detached or the owner is not acquirable.
	[[nodiscard]] core::OwnerUse AcquireOwner(const D2RL::PluginContext* context, core::AcquirePolicy policy) const;
	[[nodiscard]] core::OwnerUse AcquireOwner(const core::OwnerKey& key, core::AcquirePolicy policy) const;

	// Writes a loader log line through the attached core's sink.
	void Log(core::LogLevel level, std::string_view message) const noexcept;

private:
	core::Core* core_ = nullptr;
};

// The context check used by the service entry points: a non-null
// context whose pluginId is a non-empty string.
[[nodiscard]] bool HasPluginId(const D2RL::PluginContext* context) noexcept;

// Monotonic 64-bit handle source. Never returns 0 and never repeats.
class HandleCounter {
public:
	[[nodiscard]] uint64_t Next() noexcept { return next_.fetch_add(1, std::memory_order_relaxed); }

private:
	std::atomic<uint64_t> next_ {1};
};

}
