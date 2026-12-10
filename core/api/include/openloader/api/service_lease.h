#pragma once

#include <openloader/api.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openloader::api {

class EventDispatch;

class ServiceLeaseRegistry {
public:
	explicit ServiceLeaseRegistry(EventDispatch& events) noexcept : events_(events) {}

	ol_result Publish(ol_plugin self, const char* name, uint32_t version,
	                  const void* table, ol_service* outService);
	ol_result Unpublish(ol_plugin self, ol_service service, uint32_t timeoutMs);
	ol_result Acquire(ol_plugin self, const char* name, uint32_t minVersion,
	                  ol_lease* outLease, const void** outTable);
	ol_result Release(ol_plugin self, ol_lease lease);

	// After this returns the plugin can publish and acquire nothing: both refuse it with OL_ERR_STALE_HANDLE. The
	// check and the insert share one lock, so a call already past an earlier check cannot land after a RemovePlugin
	// that follows this call.
	void Close(ol_plugin self);

	// Withdraws every service the plugin published (firing OL_EVENT_SERVICE_WITHDRAWN without
	// the registry lock held), drops the leases it holds, then waits up to drainTimeoutMs for
	// other plugins to release their leases on its services. Returns OL_ERR_BUSY when leases
	// had to be revoked at the timeout.
	static constexpr uint32_t kDefaultDrainTimeoutMs = 2000;
	ol_result RemovePlugin(ol_plugin self, uint32_t drainTimeoutMs = kDefaultDrainTimeoutMs);

	// RemovePlugin that never waits: withdraws the plugin's services (firing OL_EVENT_SERVICE_WITHDRAWN once), drops
	// the leases it holds, and finishes only when no other plugin still holds a lease on its services. Returns false,
	// leaving the withdrawn services in place, while one does; the caller tries again later. It runs the
	// withdrawal callbacks like any event emit does, but waits for nothing.
	bool TryRemovePlugin(ol_plugin self);

private:
	struct PublishedService {
		ol_service handle;
		ol_plugin owner;
		std::string name;
		uint32_t version;
		const void* table;
		bool withdrawn;
	};

	struct Lease {
		ol_lease handle;
		ol_plugin holder;
		ol_service service;
	};

	bool HasLeasesLocked(uint64_t serviceValue) const;

	EventDispatch& events_;
	mutable std::mutex mutex_;
	std::condition_variable leasesDrained_;
	std::vector<PublishedService> services_;
	std::vector<Lease> leases_;
	std::unordered_set<uint64_t> closed_;
	uint64_t nextServiceHandle_ = 1;
	uint64_t nextLeaseHandle_ = 1;
};

} // namespace openloader::api
