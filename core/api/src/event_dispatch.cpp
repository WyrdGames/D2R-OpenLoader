#include <openloader/api/event_dispatch.h>

#include <algorithm>
#include <cstring>

namespace openloader::api {

namespace {
// How many Fire calls this thread is inside, across all dispatchers. Callbacks only ever run inside Fire, so a thread
// at depth 0 is inside none of them.
thread_local int t_fireDepth = 0;
}

EventDispatch::EventDispatch() = default;
EventDispatch::~EventDispatch() = default;

std::vector<EventDispatch::SubscriberPtr> EventDispatch::GetSubscribers(uint32_t eventId) const {
	std::lock_guard lock(mutex_);
	std::vector<SubscriberPtr> result;
	for (const auto& sub : subscribers_) {
		if (sub->eventId == eventId && !sub->removed) {
			result.push_back(sub);
		}
	}
	std::stable_sort(result.begin(), result.end(), [](const SubscriberPtr& a, const SubscriberPtr& b) {
		return a->priority < b->priority;
	});
	return result;
}

void EventDispatch::WaitForCallbacksLocked(std::unique_lock<std::mutex>& lock, const SubscriberPtr& sub) {
	const auto self = std::this_thread::get_id();
	callbacksDone_.wait(lock, [&]() {
		return std::all_of(sub->invokers.begin(), sub->invokers.end(),
		                   [&](const std::thread::id& id) { return id == self; });
	});
}

ol_result EventDispatch::Subscribe(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
                                   ol_event_fn callback, void* userData, ol_subscription* outSub) {
	if (OL_HANDLE_IS_NULL(self) || callback == nullptr || outSub == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		auto sub = std::make_shared<Subscriber>();
		sub->owner = self;
		sub->eventId = eventId;
		sub->deliverOn = deliverOn;
		sub->priority = priority;
		sub->callback = callback;
		sub->userData = userData;
		std::lock_guard lock(mutex_);
		// Checked under the lock the insert happens under: a plugin that was closed cannot gain a subscription.
		if (closed_.count(self.value) != 0) {
			return OL_ERR_STALE_HANDLE;
		}
		sub->handle.value = nextHandle_++;
		subscribers_.push_back(sub);
		*outSub = sub->handle;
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
		std::unique_lock lock(mutex_);
		const auto it = std::find_if(subscribers_.begin(), subscribers_.end(), [&](const SubscriberPtr& s) {
			return s->handle.value == sub.value && s->owner.value == self.value;
		});
		if (it == subscribers_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		const SubscriberPtr removed = *it;
		removed->removed = true;
		subscribers_.erase(it);
		WaitForCallbacksLocked(lock, removed);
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
		if (closed_.count(self.value) != 0) {
			return OL_ERR_STALE_HANDLE;
		}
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
		{
			// A closed plugin emits nothing, whatever its caller's earlier check saw.
			std::lock_guard lock(mutex_);
			if (closed_.count(self.value) != 0) {
				return OL_ERR_STALE_HANDLE;
			}
		}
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

void EventDispatch::SetCallbackGuard(CallbackGuard guard, FaultFn onFault) {
	guard_ = guard;
	onFault_ = std::move(onFault);
}

void EventDispatch::SetIdleHook(std::function<void()> hook) {
	idleHook_ = std::move(hook);
}

void EventDispatch::Fire(const ol_event* event) {
	struct DepthGuard {
		explicit DepthGuard(const EventDispatch& owner) : owner_(owner) { ++t_fireDepth; }
		~DepthGuard() {
			if (--t_fireDepth == 0 && owner_.idleHook_) {
				try {
					owner_.idleHook_();
				} catch (...) {}
			}
		}
		const EventDispatch& owner_;
	} depth(*this);
	const auto subs = GetSubscribers(event->eventId);
	const auto self = std::this_thread::get_id();
	// One capture for the whole firing: a guard fills it only when its callback faults, and the fault handler below
	// reads it before the next callback runs.
	FaultCapture fault;
	for (const auto& sub : subs) {
		{
			std::lock_guard lock(mutex_);
			// Unsubscribed after the snapshot: the unsubscriber may already have returned.
			if (sub->removed) continue;
			// The source was closed after it started emitting (a fault or an unload on another thread, or in an
			// earlier callback of this very firing): nothing more is delivered for it. Not WorkGate: a callback that
			// faults closes a plugin on this same thread.
			if (!OL_HANDLE_IS_NULL(event->source) && closed_.count(event->source.value) != 0) return;
			sub->invokers.push_back(self);
		}
		bool ok = true;
		if (guard_ != nullptr) {
			ok = guard_(sub->callback, event, sub->userData, &fault);
		} else {
			sub->callback(event, sub->userData);
		}
		{
			std::lock_guard lock(mutex_);
			const auto mine = std::find(sub->invokers.begin(), sub->invokers.end(), self);
			if (mine != sub->invokers.end()) sub->invokers.erase(mine);
			if (!ok && !sub->removed) {
				// A faulted callback is not called again.
				sub->removed = true;
				std::erase_if(subscribers_, [&](const SubscriberPtr& s) { return s == sub; });
			}
		}
		callbacksDone_.notify_all();
		if (!ok && onFault_) {
			try {
				onFault_(sub->owner, event->eventId, fault);
			} catch (...) {}
		}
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

void EventDispatch::Close(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		closed_.insert(self.value);
	} catch (...) {}
}

void EventDispatch::DetachPlugin(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		for (const auto& sub : subscribers_) {
			if (sub->owner.value == self.value) {
				sub->removed = true;
				detached_.push_back(sub);
			}
		}
		std::erase_if(subscribers_, [&](const SubscriberPtr& s) { return s->owner.value == self.value; });
	} catch (...) {}
}

bool EventDispatch::TryRemovePlugin(ol_plugin self) {
	try {
		std::lock_guard lock(mutex_);
		const auto ownedBy = [&](const SubscriberPtr& s) { return s->owner.value == self.value; };
		for (const auto& sub : subscribers_) {
			if (ownedBy(sub)) {
				sub->removed = true;
				detached_.push_back(sub);
			}
		}
		std::erase_if(subscribers_, ownedBy);
		const bool running = std::any_of(detached_.begin(), detached_.end(), [&](const SubscriberPtr& s) {
			return ownedBy(s) && !s->invokers.empty();
		});
		if (running) return false;
		std::erase_if(detached_, ownedBy);
		return true;
	} catch (...) {
		return false;
	}
}

void EventDispatch::RemovePlugin(ol_plugin self) {
	try {
		std::unique_lock lock(mutex_);
		std::vector<SubscriberPtr> removed;
		for (const auto& sub : detached_) {
			if (sub->owner.value == self.value) removed.push_back(sub);
		}
		std::erase_if(detached_, [&](const SubscriberPtr& s) { return s->owner.value == self.value; });
		for (const auto& sub : subscribers_) {
			if (sub->owner.value == self.value) {
				sub->removed = true;
				removed.push_back(sub);
			}
		}
		std::erase_if(subscribers_, [&](const SubscriberPtr& s) { return s->owner.value == self.value; });
		for (const auto& sub : removed) {
			WaitForCallbacksLocked(lock, sub);
		}
	} catch (...) {}
}

} // namespace openloader::api
