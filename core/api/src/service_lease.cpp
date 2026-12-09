#include <openloader/api/service_lease.h>
#include <openloader/api/event_dispatch.h>

#include <algorithm>
#include <cstring>

namespace openloader::api {

namespace {

bool IsValidServiceName(const char* name) {
	if (name == nullptr || name[0] == '\0') return false;
	size_t len = 0;
	for (const char* p = name; *p; ++p, ++len) {
		if (len > 63) return false;
		const char c = *p;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
		      || c == '_' || c == '.' || c == '-'))
			return false;
	}
	return len >= 1;
}

} // namespace

ol_result ServiceLeaseRegistry::Publish(ol_plugin self, const char* name, uint32_t version,
                                        const void* table, ol_service* outService) {
	if (OL_HANDLE_IS_NULL(self) || !IsValidServiceName(name) || table == nullptr || outService == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		std::lock_guard lock(mutex_);
		for (const auto& svc : services_) {
			if (!svc.withdrawn && svc.name == name) {
				return OL_ERR_CONFLICT;
			}
		}
		PublishedService svc {};
		svc.handle.value = nextServiceHandle_++;
		svc.owner = self;
		svc.name = name;
		svc.version = version;
		svc.table = table;
		svc.withdrawn = false;
		services_.push_back(svc);
		*outService = svc.handle;

		events_.FireServicePublished(svc.handle, version, name);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result ServiceLeaseRegistry::Unpublish(ol_plugin self, ol_service service, uint32_t timeoutMs) {
	if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(service)) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		std::unique_lock lock(mutex_);
		const auto it = std::find_if(services_.begin(), services_.end(),
		                             [&](const PublishedService& s) { return s.handle.value == service.value; });
		if (it == services_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		if (it->owner.value != self.value) {
			return OL_ERR_DENIED;
		}

		it->withdrawn = true;

		const std::string name = it->name;
		const uint32_t version = it->version;
		events_.FireServiceWithdrawn(service, version, name.c_str());

		const auto hasLeases = [&]() {
			return std::any_of(leases_.begin(), leases_.end(),
			                   [&](const Lease& l) { return l.service.value == service.value; });
		};

		if (hasLeases()) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
			leasesDrained_.wait_until(lock, deadline, [&]() { return !hasLeases(); });
			if (hasLeases()) {
				return OL_ERR_BUSY;
			}
		}

		services_.erase(it);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result ServiceLeaseRegistry::Acquire(ol_plugin self, const char* name, uint32_t minVersion,
                                        ol_lease* outLease, const void** outTable) {
	if (OL_HANDLE_IS_NULL(self) || name == nullptr || outLease == nullptr || outTable == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	*outTable = nullptr;
	try {
		std::lock_guard lock(mutex_);
		const auto it = std::find_if(services_.begin(), services_.end(), [&](const PublishedService& s) {
			return !s.withdrawn && s.name == name;
		});
		if (it == services_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		if (it->version < minVersion) {
			return OL_ERR_UNSUPPORTED_VERSION;
		}
		Lease lease {};
		lease.handle.value = nextLeaseHandle_++;
		lease.holder = self;
		lease.service = it->handle;
		leases_.push_back(lease);
		*outLease = lease.handle;
		*outTable = it->table;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result ServiceLeaseRegistry::Release(ol_plugin self, ol_lease lease) {
	if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(lease)) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		std::lock_guard lock(mutex_);
		const auto it = std::find_if(leases_.begin(), leases_.end(),
		                             [&](const Lease& l) { return l.handle.value == lease.value && l.holder.value == self.value; });
		if (it == leases_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		leases_.erase(it);
		leasesDrained_.notify_all();
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void ServiceLeaseRegistry::RemovePlugin(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(leases_, [&](const Lease& l) { return l.holder.value == self.value; });
		std::erase_if(services_, [&](const PublishedService& s) { return s.owner.value == self.value; });
		leasesDrained_.notify_all();
	} catch (...) {}
}

} // namespace openloader::api
