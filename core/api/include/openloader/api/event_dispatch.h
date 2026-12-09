#pragma once

#include <openloader/api.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::api {

class EventDispatch {
public:
	EventDispatch();
	~EventDispatch();

	ol_result Subscribe(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
	                    ol_event_fn callback, void* userData, ol_subscription* outSub);
	ol_result Unsubscribe(ol_plugin self, ol_subscription sub);
	ol_result RegisterEvent(ol_plugin self, const char* name, uint32_t* outEventId);
	ol_result EmitEvent(ol_plugin self, uint32_t eventId, const void* data, uint32_t size);

	void Fire(const ol_event* event);
	void FireAllLoaded(uint32_t loadedCount, uint32_t notLoadedCount);
	void FireReady();
	void FireShutdown();
	void FireConfigChanged(uint32_t scope, const char* key);
	void FireServicePublished(ol_service service, uint32_t version, const char* name);
	void FireServiceWithdrawn(ol_service service, uint32_t version, const char* name);
	void FireGameFrame(uint64_t frameIndex);
	void FireSessionCreate(uint32_t sessionId);
	void FireSessionDestroy(uint32_t sessionId);

	void RemovePlugin(ol_plugin self);

	uint64_t NextSequence() noexcept { return sequence_.fetch_add(1); }

private:
	struct Subscriber {
		ol_subscription handle;
		ol_plugin owner;
		uint32_t eventId;
		uint32_t deliverOn;
		int32_t priority;
		ol_event_fn callback;
		void* userData;
	};

	std::vector<Subscriber> GetSubscribers(uint32_t eventId) const;

	mutable std::mutex mutex_;
	std::vector<Subscriber> subscribers_;
	std::unordered_map<std::string, uint32_t> namedEvents_;
	uint64_t nextHandle_ = 1;
	uint32_t nextCustomId_ = OL_EVENT_CUSTOM_FIRST;
	std::atomic<uint64_t> sequence_ {1};
};

} // namespace openloader::api
