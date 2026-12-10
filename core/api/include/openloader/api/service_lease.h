#pragma once

#include <openloader/api.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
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

	// (holder, publisher) for every lease one plugin holds on another's service.
	[[nodiscard]] std::vector<std::pair<ol_plugin, ol_plugin>> Held() const;

	// Refuses later publishes, withdraws the services and waits for their leases; OL_ERR_BUSY: some are still held.
	static constexpr uint32_t kDefaultDrainTimeoutMs = 2000;
	ol_result Withdraw(ol_plugin self, uint32_t drainTimeoutMs = kDefaultDrainTimeoutMs);
	// Drops the plugin's services and the leases it holds. Only for a plugin Withdraw answered OL_OK for.
	void Forget(ol_plugin self);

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
	bool OwnsLocked(ol_plugin self, ol_service service) const;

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
