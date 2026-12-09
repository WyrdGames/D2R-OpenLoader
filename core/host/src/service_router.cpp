#include <openloader/core/host_session.h>

#include <openloader_internal/patch_api.h>

namespace openloader::core {

namespace {

using internal::compat::QueryResult;

D2RL::ServiceQueryResult ToSdk(QueryResult result) noexcept {
	return static_cast<D2RL::ServiceQueryResult>(static_cast<uint32_t>(result));
}

QueryResult FromSdk(D2RL::ServiceQueryResult result) noexcept {
	return static_cast<QueryResult>(static_cast<uint32_t>(result));
}

}

// A table another lane registered. The catalog version is the one it answers.
class ServiceTables::Entry final : public ServiceProvider {
public:
	Entry(D2RL::ServiceId id, uint32_t version, const void* table) noexcept : id_(id), version_(version), table_(table) {}
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return id_; }
	[[nodiscard]] uint32_t Version() const noexcept override { return version_; }
	[[nodiscard]] const void* Table() const noexcept override { return table_; }

private:
	D2RL::ServiceId id_;
	uint32_t        version_;
	const void*     table_;
};

ServiceTables::ServiceTables() = default;

ServiceTables::~ServiceTables() {
	for (auto& [id, table] : tables_) {
		(void)table;
		if (core_ != nullptr) {
			core_->Services().Reset(static_cast<D2RL::ServiceId>(id));
		}
	}
}

QueryResult ServiceTables::query(const void* pluginContext, uint32_t serviceId, uint32_t version, const void** service) noexcept {
	if (service == nullptr) {
		return QueryResult::InvalidArgument;
	}
	*service = nullptr;
	if (pluginContext == nullptr) {
		return QueryResult::InvalidArgument;
	}
	if (core_ == nullptr || !internal::compat::isRegistrableServiceId(serviceId)) {
		return QueryResult::Unavailable;
	}
	bool registered = false;
	try {
		std::lock_guard lock(mutex_);
		const auto      it = tables_.find(serviceId);
		if (it != tables_.end()) {
			registered = true;
			// Ids outside the core's catalog (ABI 5: 22..24) are answered here, not by the core registry.
			if (FindServiceDescriptor(static_cast<D2RL::ServiceId>(serviceId)) == nullptr) {
				if (version != it->second->Version()) {
					return QueryResult::UnsupportedVersion;
				}
				*service = it->second->Table();
				return QueryResult::Success;
			}
		}
	} catch (...) {
		return QueryResult::Unavailable;
	}
	// The MVP ids and every catalog id a lane registered go through the core registry (owner and version checks).
	if (!registered && !internal::compat::isMvpServiceId(serviceId)) {
		return QueryResult::Unavailable;
	}
	return FromSdk(core_->Services().Query(static_cast<const D2RL::PluginContext*>(pluginContext),
	                                      static_cast<D2RL::ServiceId>(serviceId), version, service));
}

bool ServiceTables::registerTable(uint32_t serviceId, uint32_t version, const void* table) noexcept {
	if (core_ == nullptr || table == nullptr || !internal::compat::isRegistrableServiceId(serviceId)) {
		return false;
	}
	try {
		std::lock_guard lock(mutex_);
		const auto      id = static_cast<D2RL::ServiceId>(serviceId);
		if (tables_.contains(serviceId)) {
			return false;
		}
		auto entry = std::make_unique<Entry>(id, version, table);
		if (FindServiceDescriptor(id) != nullptr) {
			// Ids the core's own providers answer (1, 2, 9, 13, 21 and the service lanes' ids) are already taken.
			const ServiceProvider* current = core_->Services().Find(id);
			if (current != nullptr && current->Table() != nullptr) {
				return false;
			}
			if (!core_->Services().Register(*entry)) {
				return false;
			}
		}
		tables_.emplace(serviceId, std::move(entry));
		return true;
	} catch (...) {
		return false;
	}
}

void ServiceTables::unregisterTable(uint32_t serviceId) noexcept {
	try {
		std::lock_guard lock(mutex_);
		if (tables_.erase(serviceId) != 0) {
			core_->Services().Reset(static_cast<D2RL::ServiceId>(serviceId));
		}
	} catch (...) {
	}
}

D2RL::ServiceQueryResult SeamServiceRouter::Query(const D2RL::PluginContext* context, uint32_t id, uint32_t version,
                                                  const void** service) noexcept {
	if (service == nullptr) {
		return D2RL::ServiceQueryResult::InvalidArgument;
	}
	*service = nullptr;
	if (context == nullptr) {
		return D2RL::ServiceQueryResult::InvalidArgument;
	}
	internal::compat::CompatAdapter* adapter = adapter_.load();
	if (adapter == nullptr) {
		return D2RL::ServiceQueryResult::OwnerInactive;
	}
	return ToSdk(adapter->query(context, id, version, service));
}

bool SeamPatchBackend::PatchBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
                                  const void* bytes, uint32_t size) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr && api->patchBytes(owner.context, rva, expected, expectedSize, bytes, size);
}

bool SeamPatchBackend::PatchFill(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
                                 uint8_t value, uint32_t size) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr && api->patchFill(owner.context, rva, expected, expectedSize, value, size);
}

bool SeamPatchBackend::PatchWrite(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
                                  uint64_t value, uint32_t size) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr && api->patchWrite(owner.context, rva, expected, expectedSize, value, size);
}

bool SeamPatchBackend::PatchRel32(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
                                  uint64_t targetRva, uint32_t size, D2RL::Rel32PatchKind kind) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr
	       && api->patchRel32(owner.context, rva, expected, expectedSize, targetRva, size, static_cast<uint32_t>(kind));
}

bool SeamPatchBackend::CheckExpectedBytes(const OwnerKey& owner, uint64_t rva, const void* expected,
                                          uint32_t expectedSize) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr && api->checkExpectedBytes(owner.context, rva, expected, expectedSize);
}

bool SeamPatchBackend::InstallInlineHook(const OwnerKey& owner, const D2RL::InlineHookRegistration& hook) noexcept {
	internal::PatchApi* api = api_.load();
	return api != nullptr && api->installInlineHook(owner.context, &hook);
}

}
