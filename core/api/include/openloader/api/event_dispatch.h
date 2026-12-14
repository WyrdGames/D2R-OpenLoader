#pragma once

#include <openloader/api.h>
#include <openloader/api/fault_capture.h>
#include <openloader/api/plugin_call_gate.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openloader::api {

class EventDispatch {
public:
	EventDispatch();
	~EventDispatch();

	ol_result Subscribe(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
	                    ol_event_fn callback, void* userData, ol_subscription* outSub);
	// Returns once no other thread is still running the callback. A callback that unsubscribes
	// itself (or another subscription) on its own thread does not wait for itself.
	ol_result Unsubscribe(ol_plugin self, ol_subscription sub);
	ol_result RegisterEvent(ol_plugin self, const char* name, uint32_t* outEventId);
	ol_result EmitEvent(ol_plugin self, uint32_t eventId, const void* data, uint32_t size);

	// Runs one subscriber callback and returns false when it faulted, having filled *fault with the exception it
	// caught. Without a guard the callback is called directly.
	using CallbackGuard = bool (*)(ol_event_fn callback, const ol_event* event, void* userData, FaultCapture* fault) noexcept;
	// Told about each faulted callback, on the firing thread, after its subscription is dropped. The capture is that
	// callback's own fault and stays valid until this returns.
	using FaultFn = std::function<void(ol_plugin owner, uint32_t eventId, const FaultCapture& fault)>;
	// Call before any event fires; Fire reads both without the lock.
	void SetCallbackGuard(CallbackGuard guard, FaultFn onFault);

	void Fire(const ol_event* event);
	// Fire, but only to target's own subscriptions; a null target delivers nothing.
	void FireTo(ol_plugin target, const ol_event& event) noexcept;
	void FireAllLoaded(uint32_t loadedCount, uint32_t notLoadedCount);
	void FireReady();
	void FireShutdown();
	void FireConfigChanged(uint32_t scope, const char* key);
	void FireServicePublished(ol_service service, uint32_t version, const char* name);
	void FireServiceWithdrawn(ol_service service, uint32_t version, const char* name);
	void FireGameFrame(uint64_t frameIndex);
	void FireSessionCreate(uint32_t sessionId);
	void FireSessionDestroy(uint32_t sessionId);

	// After this returns the plugin can register nothing here: Subscribe and RegisterEvent refuse it with
	// OL_ERR_STALE_HANDLE. The check and the insert happen under one lock, so a registration that was already past
	// its own earlier check cannot land after a RemovePlugin that follows this call.
	void Close(ol_plugin self);

	// Drops its subscriptions and drains its callbacks, self-unsubscribed and detached ones too; later Subscribe
	// calls are stale. Never call this from inside a callback: the callbacks of two plugins faulting on two threads
	// would wait for each other.
	void RemovePlugin(ol_plugin self);

	// RemovePlugin that never waits: drops the plugin's subscriptions (as DetachPlugin does) and returns true only
	// when none of its callbacks is running on any thread. Returns false, changing nothing more, while one is; the
	// caller tries again later. Safe from any thread, including one that holds a lock a plugin callback needs.
	bool TryRemovePlugin(ol_plugin self);

	// The part of RemovePlugin that does not wait: every subscription of the plugin is dropped (no new delivery
	// starts), and the callbacks still running are left for the RemovePlugin that follows. Safe in a fault handler,
	// on a firing thread inside any number of callbacks.
	void DetachPlugin(ol_plugin self);

	// Told, from inside Fire, when the last callback of a detached or removed plugin returns. Call before any event fires.
	void SetDrainedHook(std::function<void()> hook) { calls_.OnClosedIdle(std::move(hook)); }

	// Called on a thread each time its outermost Fire returns, i.e. when that thread is inside none of this
	// process's event callbacks. A hook that waits for callbacks (RemovePlugin) is only safe from here. Call before
	// any event fires.
	void SetIdleHook(std::function<void()> hook);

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
		bool removed = false;
		// Threads currently inside callback (a thread appears once per nested invocation).
		std::vector<std::thread::id> invokers;
	};
	using SubscriberPtr = std::shared_ptr<Subscriber>;

	// A null owner selects every plugin's subscriptions.
	std::vector<SubscriberPtr> GetSubscribers(uint32_t eventId, ol_plugin owner) const;
	void Deliver(const ol_event* event, ol_plugin owner);
	void WaitForCallbacksLocked(std::unique_lock<std::mutex>& lock, const SubscriberPtr& sub);

	mutable std::mutex mutex_;
	std::condition_variable callbacksDone_;
	std::vector<SubscriberPtr> subscribers_;
	std::unordered_map<std::string, uint32_t> namedEvents_;
	PluginCallGate calls_;
	std::unordered_set<uint64_t> closed_;
	uint64_t nextHandle_ = 1;
	uint32_t nextCustomId_ = OL_EVENT_CUSTOM_FIRST;
	std::atomic<uint64_t> sequence_ {1};
	CallbackGuard guard_ = nullptr;
	FaultFn onFault_;
	std::function<void()> idleHook_;
};

} // namespace openloader::api
