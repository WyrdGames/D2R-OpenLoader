#pragma once

#include <openloader/core/owners.h>

#include <D2RLPlugin/services.h>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

namespace openloader::core {

struct ServiceDescriptor {
	D2RL::ServiceId id;
	uint32_t        version; // the exact version the service query accepts
	const char*     name;
};

inline constexpr size_t ServiceCount = 21;

// The service ids 1..21 and the version each query accepts.
[[nodiscard]] const std::array<ServiceDescriptor, ServiceCount>& ServiceCatalog() noexcept;
[[nodiscard]] const ServiceDescriptor* FindServiceDescriptor(D2RL::ServiceId id) noexcept;

// One plugin-facing service. A provider is also an owner lifecycle hook: the
// registry attaches it to the owner registry so its per-owner registrations
// follow publish, quiesce and finalize.
class ServiceProvider : public OwnerLifecycleHook {
public:
	[[nodiscard]] virtual D2RL::ServiceId Id() const noexcept = 0;
	// Must equal the catalog version for Id.
	[[nodiscard]] virtual uint32_t Version() const noexcept = 0;
	// Table returned to plugins. It must stay valid for the core's lifetime.
	// Null reports Unavailable.
	[[nodiscard]] virtual const void* Table() const noexcept = 0;
	[[nodiscard]] virtual bool SupportsVersion(uint32_t version) const noexcept { return version == Version(); }
	[[nodiscard]] virtual const void* TableForVersion(uint32_t version) const noexcept {
		return version == Version() ? Table() : nullptr;
	}
	// Called after a successful lookup while the owner use is still held
	// (the reference Overlay query sets a core-global flag here).
	virtual void OnQueried(const OwnerSnapshot& owner) noexcept { (void)owner; }
};

// Placeholder for services that have no implementation yet.
class UnavailableServiceProvider final : public ServiceProvider {
public:
	explicit UnavailableServiceProvider(const ServiceDescriptor& descriptor) noexcept : descriptor_(descriptor) {}
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return descriptor_.id; }
	[[nodiscard]] uint32_t Version() const noexcept override { return descriptor_.version; }
	[[nodiscard]] const void* Table() const noexcept override { return nullptr; }

private:
	ServiceDescriptor descriptor_;
};

class ServiceRegistry {
public:
	// Every catalog id starts with an UnavailableServiceProvider.
	explicit ServiceRegistry(OwnerRegistry& owners);
	~ServiceRegistry();
	ServiceRegistry(const ServiceRegistry&)            = delete;
	ServiceRegistry& operator=(const ServiceRegistry&) = delete;

	// Installs a provider for its id, replacing the current one, and attaches
	// it as an owner hook. Fails for ids outside the catalog or a version that
	// differs from the catalog. Register providers before plugins load; the
	// provider must outlive the registry or be replaced first.
	bool Register(ServiceProvider& provider);
	// Puts the placeholder back.
	void Reset(D2RL::ServiceId id);
	[[nodiscard]] ServiceProvider* Find(D2RL::ServiceId id) const;

	// DispatchPluginServiceQuery:
	// null context or output -> InvalidArgument (output untouched if null)
	// clears *service
	// owner not acquirable (states 0,2,3,4 with the teardown policy) -> OwnerInactive
	// id outside the catalog -> UnknownService
	// version differs -> UnsupportedVersion
	// provider has no table -> Unavailable
	// otherwise Success, with the owner use held across OnQueried.
	D2RL::ServiceQueryResult Query(const D2RL::PluginContext* context, D2RL::ServiceId id, uint32_t version,
	                               const void** service) noexcept;

	[[nodiscard]] OwnerRegistry& Owners() noexcept { return owners_; }

private:
	OwnerRegistry&                                         owners_;
	mutable std::mutex                                     mutex_;
	std::array<std::unique_ptr<UnavailableServiceProvider>, ServiceCount> placeholders_;
	std::array<ServiceProvider*, ServiceCount>             providers_ {};
};

}
