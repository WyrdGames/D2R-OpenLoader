#include <openloader/core/host_session.h>

namespace openloader::core {

namespace {

using internal::compat::QueryResult;

D2RL::ServiceQueryResult ToSdk(QueryResult result) noexcept {
	return static_cast<D2RL::ServiceQueryResult>(static_cast<uint32_t>(result));
}

QueryResult FromSdk(D2RL::ServiceQueryResult result) noexcept {
	return static_cast<QueryResult>(static_cast<uint32_t>(result));
}

void LogUnsupported(void* user, const char* line) noexcept {
	static_cast<internal::HostServices*>(user)->log(OL_LOG_WARN, "plugin", line);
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
	if (core_ == nullptr || !internal::compat::isMvpServiceId(serviceId)) {
		return QueryResult::Unavailable;
	}
	return FromSdk(core_->Services().Query(static_cast<const D2RL::PluginContext*>(pluginContext),
	                                      static_cast<D2RL::ServiceId>(serviceId), version, service));
}

bool ServiceTables::registerTable(uint32_t serviceId, uint32_t version, const void* table) noexcept {
	if (core_ == nullptr || table == nullptr || !internal::compat::isMvpServiceId(serviceId)) {
		return false;
	}
	try {
		std::lock_guard lock(mutex_);
		const auto      id = static_cast<D2RL::ServiceId>(serviceId);
		// Ids the core's own providers answer (1, 2, 9, 13, 21) are already taken.
		if (tables_.contains(serviceId) || core_->Services().Find(id)->Table() != nullptr) {
			return false;
		}
		auto entry = std::make_unique<Entry>(id, version, table);
		if (!core_->Services().Register(*entry)) {
			return false;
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
	internal::compat::PluginBinding binding;
	if (adapter_ == nullptr || !adapter_->findBinding(context, binding)) {
		return D2RL::ServiceQueryResult::OwnerInactive;
	}
	return ToSdk(internal::compat::routeServiceQuery(&source_, once_, &LogUnsupported, &host_, context, binding.pluginId,
	                                                 binding.abi, id, version, service));
}

}
