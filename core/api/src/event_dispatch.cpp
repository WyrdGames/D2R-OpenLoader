#include <openloader/api/event_dispatch.h>

#include <algorithm>
#include <cstring>

namespace openloader::api {

EventDispatch::EventDispatch() = default;
EventDispatch::~EventDispatch() = default;

std::vector<EventDispatch::Subscriber> EventDispatch::GetSubscribers(uint32_t eventId) const {
	std::lock_guard lock(mutex_);
	std::vector<Subscriber> result;
	for (const auto& sub : subscribers_) {
		if (sub.eventId == eventId) {
			result.push_back(sub);
		}
	}
	std::stable_sort(result.begin(), result.end(), [](const Subscriber& a, const Subscriber& b) {
		return a.priority < b.priority;
	});
	return result;
}

ol_result EventDispatch::Subscribe(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
                                   ol_event_fn callback, void* userData, ol_subscription* outSub) {
	if (OL_HANDLE_IS_NULL(self) || callback == nullptr || outSub == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		std::lock_guard lock(mutex_);
		Subscriber sub {};
		sub.handle.value = nextHandle_++;
		sub.owner = self;
		sub.eventId = eventId;
		sub.deliverOn = deliverOn;
		sub.priority = priority;
		sub.callback = callback;
		sub.userData = userData;
		subscribers_.push_back(sub);
		*outSub = sub.handle;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result EventDispatch::Unsubscribe(ol_plugin self, ol_subscription sub) {
	if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(sub)) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		std::lock_guard lock(mutex_);
		const auto it = std::find_if(subscribers_.begin(), subscribers_.end(),
		                             [&](const Subscriber& s) { return s.handle.value == sub.value && s.owner.value == self.value; });
		if (it == subscribers_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		subscribers_.erase(it);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result EventDispatch::RegisterEvent(ol_plugin self, const char* name, uint32_t* outEventId) {
	if (OL_HANDLE_IS_NULL(self) || name == nullptr || name[0] == '\0' || outEventId == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		const std::string key(name);
		std::lock_guard lock(mutex_);
		const auto it = namedEvents_.find(key);
		if (it != namedEvents_.end()) {
			*outEventId = it->second;
			return OL_OK;
		}
		const uint32_t id = nextCustomId_++;
		namedEvents_[key] = id;
		*outEventId = id;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result EventDispatch::EmitEvent(ol_plugin self, uint32_t eventId, const void* data, uint32_t size) {
	if (OL_HANDLE_IS_NULL(self)) {
		return OL_ERR_INVALID_ARG;
	}
	if (eventId < OL_EVENT_CUSTOM_FIRST) {
		return OL_ERR_DENIED;
	}
	if (size > OL_EVENT_DATA_MAX) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		ol_event_custom event {};
		event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_custom));
		event.header.eventId = eventId;
		event.header.source = self;
		event.header.sequence = sequence_.fetch_add(1);
		event.data = data;
		event.size = size;
		event.reserved = 0;
		Fire(reinterpret_cast<const ol_event*>(&event));
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void EventDispatch::Fire(const ol_event* event) {
	const auto subs = GetSubscribers(event->eventId);
	for (const auto& sub : subs) {
		sub.callback(event, sub.userData);
	}
}

void EventDispatch::FireAllLoaded(uint32_t loadedCount, uint32_t notLoadedCount) {
	ol_event_all_loaded event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_all_loaded));
	event.header.eventId = OL_EVENT_ALL_LOADED;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.loadedCount = loadedCount;
	event.notLoadedCount = notLoadedCount;
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireReady() {
	ol_event event {};
	event.structSize = static_cast<uint32_t>(sizeof(ol_event));
	event.eventId = OL_EVENT_READY;
	event.source = ol_plugin {0};
	event.sequence = sequence_.fetch_add(1);
	Fire(&event);
}

void EventDispatch::FireShutdown() {
	ol_event event {};
	event.structSize = static_cast<uint32_t>(sizeof(ol_event));
	event.eventId = OL_EVENT_SHUTDOWN;
	event.source = ol_plugin {0};
	event.sequence = sequence_.fetch_add(1);
	Fire(&event);
}

void EventDispatch::FireConfigChanged(uint32_t scope, const char* key) {
	ol_event_config_changed event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_config_changed));
	event.header.eventId = OL_EVENT_CONFIG_CHANGED;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.scope = scope;
	event.reserved = 0;
	if (key != nullptr) {
		const size_t len = std::min(std::strlen(key), sizeof(event.key) - 1);
		std::memcpy(event.key, key, len);
		event.key[len] = '\0';
	}
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireServicePublished(ol_service service, uint32_t version, const char* name) {
	ol_event_service event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_service));
	event.header.eventId = OL_EVENT_SERVICE_PUBLISHED;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.service = service;
	event.version = version;
	if (name != nullptr) {
		const size_t len = std::min(std::strlen(name), sizeof(event.name) - 1);
		std::memcpy(event.name, name, len);
		event.name[len] = '\0';
	}
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireServiceWithdrawn(ol_service service, uint32_t version, const char* name) {
	ol_event_service event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_service));
	event.header.eventId = OL_EVENT_SERVICE_WITHDRAWN;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.service = service;
	event.version = version;
	if (name != nullptr) {
		const size_t len = std::min(std::strlen(name), sizeof(event.name) - 1);
		std::memcpy(event.name, name, len);
		event.name[len] = '\0';
	}
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireGameFrame(uint64_t frameIndex) {
	ol_event_frame event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_frame));
	event.header.eventId = OL_EVENT_GAME_FRAME;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.frameIndex = frameIndex;
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireSessionCreate(uint32_t sessionId) {
	ol_event_session event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_session));
	event.header.eventId = OL_EVENT_SESSION_CREATE;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.sessionId = sessionId;
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::FireSessionDestroy(uint32_t sessionId) {
	ol_event_session event {};
	event.header.structSize = static_cast<uint32_t>(sizeof(ol_event_session));
	event.header.eventId = OL_EVENT_SESSION_DESTROY;
	event.header.source = ol_plugin {0};
	event.header.sequence = sequence_.fetch_add(1);
	event.sessionId = sessionId;
	Fire(reinterpret_cast<const ol_event*>(&event));
}

void EventDispatch::RemovePlugin(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(subscribers_, [&](const Subscriber& s) { return s.owner.value == self.value; });
	} catch (...) {}
}

} // namespace openloader::api
