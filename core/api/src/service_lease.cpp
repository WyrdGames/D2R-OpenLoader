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

// Locking rule: mutex_ is never held while an event callback runs. A callback may call back
// into the registry (acquire on SERVICE_PUBLISHED, release on SERVICE_WITHDRAWN) on the same
// thread, and std::mutex is not recursive.

bool ServiceLeaseRegistry::OwnsLocked(ol_plugin self, ol_service service) const {
	return std::any_of(services_.begin(), services_.end(), [&](const PublishedService& s) {
		return s.handle.value == service.value && s.owner.value == self.value;
	});
}

bool ServiceLeaseRegistry::HoldsOnClosedLocked(ol_plugin self, uint64_t lease) const {
	return std::any_of(leases_.begin(), leases_.end(), [&](const Lease& l) {
		if (l.holder.value != self.value || (lease != 0 && l.handle.value != lease)) return false;
		return std::any_of(services_.begin(), services_.end(), [&](const PublishedService& s) {
			return s.handle.value == l.service.value && s.owner.value != self.value && closed_.count(s.owner.value) != 0;
		});
	});
}

bool ServiceLeaseRegistry::HasLeasesLocked(uint64_t serviceValue) const {
	return std::any_of(leases_.begin(), leases_.end(),
	                   [&](const Lease& l) { return l.service.value == serviceValue; });
}

ol_result ServiceLeaseRegistry::Publish(ol_plugin self, const char* name, uint32_t version,
                                        const void* table, ol_service* outService) {
	if (OL_HANDLE_IS_NULL(self) || !IsValidServiceName(name) || table == nullptr || outService == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		ol_service handle {};
		{
			std::lock_guard lock(mutex_);
			if (closed_.count(self.value) != 0 || withdrawn_.count(self.value) != 0) {
				return OL_ERR_STALE_HANDLE;
			}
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
			services_.push_back(std::move(svc));
			handle = services_.back().handle;
		}
		*outService = handle;
		events_.FireServicePublished(handle, version, name);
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
		const auto findService = [&]() {
			return std::find_if(services_.begin(), services_.end(),
			                    [&](const PublishedService& s) { return s.handle.value == service.value; });
		};

		std::string name;
		uint32_t version = 0;
		bool fire = false;
		{
			std::lock_guard lock(mutex_);
			const auto it = findService();
			if (it == services_.end()) {
				return OL_ERR_NOT_FOUND;
			}
			if (it->owner.value != self.value) {
				return OL_ERR_DENIED;
			}
			// A repeated call after OL_ERR_BUSY only waits again; the withdrawal event fired once.
			if (!it->withdrawn) {
				it->withdrawn = true;
				name = it->name;
				version = it->version;
				fire = true;
			}
		}

		if (fire) {
			events_.FireServiceWithdrawn(service, version, name.c_str());
		}

		std::unique_lock lock(mutex_);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		leasesDrained_.wait_until(lock, deadline, [&]() { return !HasLeasesLocked(service.value); });
		if (HasLeasesLocked(service.value)) {
			return OL_ERR_BUSY;
		}
		const auto it = findService();
		if (it != services_.end()) {
			services_.erase(it);
		}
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
		if (closed_.count(self.value) != 0) {
			return OL_ERR_STALE_HANDLE;
		}
		const auto it = std::find_if(services_.begin(), services_.end(), [&](const PublishedService& s) {
			return !s.withdrawn && closed_.count(s.owner.value) == 0 && s.name == name;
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
		bool drained = false;
		{
			std::lock_guard lock(mutex_);
			const auto it = std::find_if(leases_.begin(), leases_.end(),
			                             [&](const Lease& l) { return l.handle.value == lease.value && l.holder.value == self.value; });
			if (it == leases_.end()) {
				return OL_ERR_NOT_FOUND;
			}
			drained = HoldsOnClosedLocked(self, lease.value);
			leases_.erase(it);
			leasesDrained_.notify_all();
		}
		if (drained && drained_) drained_();
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void ServiceLeaseRegistry::Close(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		closed_.insert(self.value);
	} catch (...) {}
}

bool ServiceLeaseRegistry::TryRemovePlugin(ol_plugin self) {
	struct Withdrawal {
		ol_service handle;
		uint32_t version;
		std::string name;
	};
	try {
		std::vector<Withdrawal> withdrawn;
		bool drained = false;
		{
			std::lock_guard lock(mutex_);
			drained = HoldsOnClosedLocked(self);
			std::erase_if(leases_, [&](const Lease& l) { return l.holder.value == self.value; });
			leasesDrained_.notify_all();
			for (auto& svc : services_) {
				if (svc.owner.value != self.value || svc.withdrawn) continue;
				svc.withdrawn = true;
				withdrawn.push_back(Withdrawal {svc.handle, svc.version, svc.name});
			}
		}
		if (drained && drained_) drained_();
		for (const auto& w : withdrawn) {
			events_.FireServiceWithdrawn(w.handle, w.version, w.name.c_str());
		}
		std::lock_guard lock(mutex_);
		const bool leased = std::any_of(leases_.begin(), leases_.end(), [&](const Lease& l) {
			return std::any_of(services_.begin(), services_.end(), [&](const PublishedService& s) {
				return s.handle.value == l.service.value && s.owner.value == self.value;
			});
		});
		if (leased) return false;
		std::erase_if(services_, [&](const PublishedService& s) { return s.owner.value == self.value; });
		leasesDrained_.notify_all();
		return true;
	} catch (...) {
		return false;
	}
}

std::vector<std::pair<ol_plugin, ol_plugin>> ServiceLeaseRegistry::Held() const {
	std::lock_guard lock(mutex_);
	std::vector<std::pair<ol_plugin, ol_plugin>> held;
	for (const Lease& lease : leases_) {
		for (const PublishedService& service : services_) {
			if (service.handle.value == lease.service.value && service.owner.value != lease.holder.value) {
				held.emplace_back(lease.holder, service.owner);
			}
		}
	}
	return held;
}

ol_result ServiceLeaseRegistry::Withdraw(ol_plugin self, uint32_t drainTimeoutMs) {
	struct Withdrawal {
		ol_service handle;
		uint32_t version;
		std::string name;
	};
	std::vector<Withdrawal> withdrawn;
	try {
		{
			std::lock_guard lock(mutex_);
			withdrawn_.insert(self.value);
			for (auto& svc : services_) {
				if (svc.owner.value != self.value || svc.withdrawn) continue;
				svc.withdrawn = true;
				withdrawn.push_back(Withdrawal {svc.handle, svc.version, svc.name});
			}
		}

		// Consumers learn about the withdrawal (and may release their leases) without the lock held.
		for (const auto& w : withdrawn) {
			events_.FireServiceWithdrawn(w.handle, w.version, w.name.c_str());
		}

		std::unique_lock lock(mutex_);
		const auto heldByOthers = [&]() {
			return std::any_of(leases_.begin(), leases_.end(), [&](const Lease& l) {
				return l.holder.value != self.value && OwnsLocked(self, l.service);
			});
		};
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(drainTimeoutMs);
		leasesDrained_.wait_until(lock, deadline, [&]() { return !heldByOthers(); });
		return heldByOthers() ? static_cast<ol_result>(OL_ERR_BUSY) : static_cast<ol_result>(OL_OK);
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void ServiceLeaseRegistry::Forget(ol_plugin self) {
	bool drained = false;
	{
		std::lock_guard lock(mutex_);
		drained = HoldsOnClosedLocked(self);
		std::erase_if(leases_, [&](const Lease& l) { return l.holder.value == self.value || OwnsLocked(self, l.service); });
		std::erase_if(services_, [&](const PublishedService& s) { return s.owner.value == self.value; });
	}
	leasesDrained_.notify_all();
	if (drained && drained_) drained_();
}

} // namespace openloader::api
