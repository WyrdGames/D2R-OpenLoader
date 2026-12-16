#include <openloader/core/services.h>

#include <optional>

namespace openloader::core {

namespace {

using D2RL::ServiceId;

constexpr std::array<ServiceDescriptor, ServiceCount> Catalog {{
	{ServiceId::Lifecycle, 1, "Lifecycle"},
	{ServiceId::Resource, 1, "Resource"},
	{ServiceId::CustomTable, 1, "CustomTable"},
	{ServiceId::Panel, 1, "Panel"},
	{ServiceId::Inventory, 1, "Inventory"},
	{ServiceId::Network, 1, "Network"},
	{ServiceId::Input, 1, "Input"},
	{ServiceId::DataTable, 1, "DataTable"},
	{ServiceId::SharedEvent, 1, "SharedEvent"},
	{ServiceId::Diagnostics, 1, "Diagnostics"},
	{ServiceId::GameRule, 1, "GameRule"},
	{ServiceId::Widget, 1, "Widget"},
	{ServiceId::Thread, 1, "Thread"},
	{ServiceId::Localization, 2, "Localization"},
	{ServiceId::Item, 1, "Item"},
	{ServiceId::Http, 1, "Http"},
	{ServiceId::ItemInteraction, 1, "ItemInteraction"},
	{ServiceId::Encounter, 1, "Encounter"},
	{ServiceId::Mutation, 1, "Mutation"},
	{ServiceId::Overlay, 1, "Overlay"},
	{ServiceId::PluginCommunication, 1, "PluginCommunication"},
}};

static_assert([] {
	for (size_t i = 0; i < Catalog.size(); ++i) {
		if (static_cast<size_t>(Catalog[i].id) != i + 1) {
			return false;
		}
	}
	return true;
}());

std::optional<size_t> SlotOf(ServiceId id) noexcept {
	const auto value = static_cast<uint32_t>(id);
	if (value < 1 || value > ServiceCount) {
		return std::nullopt;
	}
	return static_cast<size_t>(value - 1);
}

}

const std::array<ServiceDescriptor, ServiceCount>& ServiceCatalog() noexcept {
	return Catalog;
}

const ServiceDescriptor* FindServiceDescriptor(D2RL::ServiceId id) noexcept {
	const auto slot = SlotOf(id);
	return slot ? &Catalog[*slot] : nullptr;
}

ServiceRegistry::ServiceRegistry(OwnerRegistry& owners) : owners_(owners) {
	for (size_t i = 0; i < ServiceCount; ++i) {
		placeholders_[i] = std::make_unique<UnavailableServiceProvider>(Catalog[i]);
		providers_[i]    = placeholders_[i].get();
	}
}

ServiceRegistry::~ServiceRegistry() {
	std::lock_guard lock(mutex_);
	for (size_t i = 0; i < ServiceCount; ++i) {
		if (providers_[i] != placeholders_[i].get()) {
			owners_.RemoveHook(providers_[i]);
		}
	}
}

bool ServiceRegistry::Register(ServiceProvider& provider) {
	const auto slot = SlotOf(provider.Id());
	if (!slot || provider.Version() != Catalog[*slot].version) {
		return false;
	}
	std::lock_guard lock(mutex_);
	ServiceProvider* previous = providers_[*slot];
	if (previous == &provider) {
		return true;
	}
	if (previous != placeholders_[*slot].get()) {
		owners_.RemoveHook(previous);
	}
	providers_[*slot] = &provider;
	owners_.AddHook(&provider);
	return true;
}

void ServiceRegistry::Reset(D2RL::ServiceId id) {
	const auto slot = SlotOf(id);
	if (!slot) {
		return;
	}
	std::lock_guard lock(mutex_);
	if (providers_[*slot] != placeholders_[*slot].get()) {
		owners_.RemoveHook(providers_[*slot]);
		providers_[*slot] = placeholders_[*slot].get();
	}
}

ServiceProvider* ServiceRegistry::Find(D2RL::ServiceId id) const {
	const auto slot = SlotOf(id);
	if (!slot) {
		return nullptr;
	}
	std::lock_guard lock(mutex_);
	return providers_[*slot];
}

D2RL::ServiceQueryResult ServiceRegistry::Query(const D2RL::PluginContext* context, D2RL::ServiceId id, uint32_t version,
                                                const void** service) noexcept {
	using Result = D2RL::ServiceQueryResult;
	if (context == nullptr || service == nullptr) {
		return Result::InvalidArgument;
	}
	*service = nullptr;
	try {
		OwnerUse use = owners_.Acquire(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto slot = SlotOf(id);
		if (!slot) {
			return Result::UnknownService;
		}
		ServiceProvider* provider = nullptr;
		{
			std::lock_guard lock(mutex_);
			provider = providers_[*slot];
		}
		if (provider == nullptr) {
			return Result::Unavailable;
		}
		if (!provider->SupportsVersion(version)) {
			return Result::UnsupportedVersion;
		}
		const void* table = provider->TableForVersion(version);
		if (table == nullptr) {
			return Result::Unavailable;
		}
		provider->OnQueried(use.Snapshot());
		*service = table;
		return Result::Success;
	} catch (...) {
		*service = nullptr;
		return Result::Unavailable;
	}
}

}
