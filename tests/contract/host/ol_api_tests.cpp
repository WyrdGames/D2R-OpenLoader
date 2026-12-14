// Open API v1 contract tests: detail store, event dispatch, service leases,
// console commands, capability bits and the ol_core_api dispatch table.
// Compilable with g++ C++20 on Linux for the platform-neutral logic.

#include <openloader/api/detail_store.h>
#include <openloader/api/event_dispatch.h>
#include <openloader/api/service_lease.h>
#include <openloader/api/ol_dispatch.h>
#include <openloader/client/ui_ext.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <future>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <new>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void Check(bool condition, const char* test, int line) {
	if (condition) {
		++g_pass;
	} else {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, test);
		++g_fail;
	}
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

// --- Detail Store ---

void TestDetailStore() {
	using namespace openloader::api;
	DetailStore store;

	ol_plugin p1 {1};
	ol_plugin p2 {2};

	store.Record(p1, OL_ERR_DENIED, OL_SERVICE_CORE, "capability missing");

	ol_detail detail {};
	detail.structSize = sizeof(ol_detail);
	CHECK(store.GetLast(p1, &detail) == OL_OK);
	CHECK(detail.code == OL_ERR_DENIED);
	CHECK(detail.serviceId == OL_SERVICE_CORE);
	CHECK(std::strcmp(detail.text, "capability missing") == 0);

	CHECK(store.GetLast(p2, &detail) == OL_ERR_NOT_FOUND);

	store.ClearPlugin(p1);
	CHECK(store.GetLast(p1, &detail) == OL_ERR_NOT_FOUND);
}

// --- Event Dispatch ---

struct EventCapture {
	uint32_t eventId = 0;
	uint64_t sequence = 0;
	int callCount = 0;
};

void OL_CALL TestEventCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	auto* capture = static_cast<EventCapture*>(userData);
	capture->eventId = event->eventId;
	capture->sequence = event->sequence;
	capture->callCount++;
}

void TestEventDispatch() {
	using namespace openloader::api;
	EventDispatch events;

	ol_plugin p1 {10};
	EventCapture cap {};
	ol_subscription sub {};

	CHECK(events.Subscribe(p1, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);
	CHECK(!OL_HANDLE_IS_NULL(sub));

	events.FireAllLoaded(3, 1);
	CHECK(cap.eventId == OL_EVENT_ALL_LOADED);
	CHECK(cap.callCount == 1);

	events.FireAllLoaded(5, 0);
	CHECK(cap.callCount == 2);

	CHECK(events.Unsubscribe(p1, sub) == OL_OK);
	events.FireAllLoaded(1, 0);
	CHECK(cap.callCount == 2);

	uint32_t customId = 0;
	CHECK(events.RegisterEvent(p1, "my.event", &customId) == OL_OK);
	CHECK(customId >= OL_EVENT_CUSTOM_FIRST);

	uint32_t sameId = 0;
	CHECK(events.RegisterEvent(p1, "my.event", &sameId) == OL_OK);
	CHECK(sameId == customId);

	EventCapture customCap {};
	ol_subscription customSub {};
	CHECK(events.Subscribe(p1, customId, OL_THREAD_ANY, 0, TestEventCallback, &customCap, &customSub) == OL_OK);

	uint32_t data = 42;
	CHECK(events.EmitEvent(p1, customId, &data, sizeof(data)) == OL_OK);
	CHECK(customCap.callCount == 1);

	CHECK(events.EmitEvent(p1, OL_EVENT_READY, nullptr, 0) == OL_ERR_DENIED);
}

// A stand-in for the host's SEH guard: the callback's userData says whether it "faults".
bool FaultingGuard(ol_event_fn callback, const ol_event* event, void* userData, openloader::api::FaultCapture* fault) noexcept {
	callback(event, userData);
	if (static_cast<EventCapture*>(userData)->sequence != 0xfa) return true;
	// A guard describes the fault it caught in the capture it was given.
	fault->code = 0xC0DE;
	fault->valid = false;
	return false;
}

void OL_CALL FaultMarkCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	auto* capture = static_cast<EventCapture*>(userData);
	capture->eventId = event->eventId;
	capture->callCount++;
}

void TestEventCallbackGuard() {
	using namespace openloader::api;
	EventDispatch events;
	std::vector<std::pair<uint64_t, uint32_t>> faults;
	unsigned long faultCode = 0;
	events.SetCallbackGuard(&FaultingGuard, [&](ol_plugin owner, uint32_t eventId, const FaultCapture& fault) {
		faults.emplace_back(owner.value, eventId);
		faultCode = fault.code;
	});

	ol_plugin bad {20};
	ol_plugin good {21};
	EventCapture badCap {};
	badCap.sequence = 0xfa;
	EventCapture goodCap {};
	ol_subscription badSub {};
	ol_subscription goodSub {};
	CHECK(events.Subscribe(bad, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 0, FaultMarkCallback, &badCap, &badSub) == OL_OK);
	CHECK(events.Subscribe(good, OL_EVENT_ALL_LOADED, OL_THREAD_ANY, 1, FaultMarkCallback, &goodCap, &goodSub) == OL_OK);

	events.FireAllLoaded(2, 0);
	CHECK(badCap.callCount == 1);
	CHECK(goodCap.callCount == 1);
	CHECK(faults.size() == 1);
	CHECK(faults.size() == 1 && faults[0].first == 20 && faults[0].second == OL_EVENT_ALL_LOADED);
	// The handler gets the capture of that very callback.
	CHECK(faultCode == 0xC0DE);

	// The faulted subscription is gone; the other one still delivers.
	events.FireAllLoaded(2, 0);
	CHECK(badCap.callCount == 1);
	CHECK(goodCap.callCount == 2);
	CHECK(events.Unsubscribe(bad, badSub) == OL_ERR_NOT_FOUND);
	CHECK(events.Unsubscribe(good, goodSub) == OL_OK);
}

struct FireToProbe {
	std::vector<int>* order = nullptr;
	int               tag   = 0;
};

void OL_CALL FireToCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	const auto* probe = static_cast<FireToProbe*>(userData);
	(void)event;
	probe->order->push_back(probe->tag);
}

// FireTo reaches only the target's own subscriptions, in priority order; Fire still reaches everyone.
void TestEventFireTo() {
	using namespace openloader::api;
	EventDispatch events;
	std::vector<std::pair<uint64_t, uint32_t>> faults;
	events.SetCallbackGuard(&FaultingGuard, [&](ol_plugin owner, uint32_t eventId, const FaultCapture&) {
		faults.emplace_back(owner.value, eventId);
	});

	const ol_plugin owner {30};
	const ol_plugin sibling {31};
	std::vector<int> order;
	FireToProbe      late {&order, 2};
	FireToProbe      early {&order, 1};
	FireToProbe      other {&order, 3};
	FireToProbe      unrelated {&order, 4};
	ol_subscription  lateSub {};
	ol_subscription  earlySub {};
	ol_subscription  otherSub {};
	ol_subscription  unrelatedSub {};
	CHECK(events.Subscribe(owner, OL_EVENT_SETTINGS_APPLIED, OL_THREAD_ANY, 5, FireToCallback, &late, &lateSub) == OL_OK);
	CHECK(events.Subscribe(sibling, OL_EVENT_SETTINGS_APPLIED, OL_THREAD_ANY, 0, FireToCallback, &other, &otherSub) == OL_OK);
	CHECK(events.Subscribe(owner, OL_EVENT_SETTINGS_APPLIED, OL_THREAD_ANY, 1, FireToCallback, &early, &earlySub) == OL_OK);
	CHECK(events.Subscribe(owner, OL_EVENT_READY, OL_THREAD_ANY, 0, FireToCallback, &unrelated, &unrelatedSub) == OL_OK);

	ol_event event {};
	event.structSize = sizeof(event);
	event.eventId    = OL_EVENT_SETTINGS_APPLIED;

	events.FireTo(owner, event);
	CHECK((order == std::vector<int> {1, 2}));
	order.clear();
	events.FireTo(sibling, event);
	CHECK((order == std::vector<int> {3}));
	order.clear();

	// A null target is not a broadcast, and an unknown one has no subscriptions.
	events.FireTo(ol_plugin {0}, event);
	events.FireTo(ol_plugin {99}, event);
	CHECK(order.empty());

	events.Fire(&event);
	CHECK(order.size() == 3);
	order.clear();

	CHECK(events.Unsubscribe(owner, earlySub) == OL_OK);
	events.FireTo(owner, event);
	CHECK((order == std::vector<int> {2}));
	order.clear();

	// A fault in a targeted callback is reported against its owner and drops only that subscription.
	EventCapture faulting {};
	faulting.sequence = 0xfa;
	ol_subscription faultingSub {};
	CHECK(events.Subscribe(sibling, OL_EVENT_SETTINGS_APPLIED, OL_THREAD_ANY, 1, FaultMarkCallback, &faulting, &faultingSub)
	      == OL_OK);
	events.FireTo(sibling, event);
	events.FireTo(sibling, event);
	CHECK(faulting.callCount == 1);
	CHECK(faults.size() == 1 && faults[0].first == 31 && faults[0].second == OL_EVENT_SETTINGS_APPLIED);
	CHECK((order == std::vector<int> {3, 3}));
	order.clear();

	events.RemovePlugin(owner);
	events.FireTo(owner, event);
	CHECK(order.empty());
}

// --- Service Leases ---

void TestServiceLeases() {
	using namespace openloader::api;
	EventDispatch events;
	ServiceLeaseRegistry leases(events);

	ol_plugin pub {20};
	ol_plugin consumer {21};

	struct FakeTable { int value; } table {99};
	ol_service svc {};
	CHECK(leases.Publish(pub, "my.service", 1, &table, &svc) == OL_OK);
	CHECK(!OL_HANDLE_IS_NULL(svc));

	ol_service svc2 {};
	CHECK(leases.Publish(pub, "my.service", 1, &table, &svc2) == OL_ERR_CONFLICT);

	ol_lease lease {};
	const void* acquired = nullptr;
	CHECK(leases.Acquire(consumer, "my.service", 1, &lease, &acquired) == OL_OK);
	CHECK(acquired == &table);
	CHECK(!OL_HANDLE_IS_NULL(lease));

	CHECK(leases.Unpublish(pub, svc, 0) == OL_ERR_BUSY);

	CHECK(leases.Release(consumer, lease) == OL_OK);
	CHECK(leases.Unpublish(pub, svc, 100) == OL_OK);

	ol_lease lease2 {};
	const void* acquired2 = nullptr;
	CHECK(leases.Acquire(consumer, "my.service", 1, &lease2, &acquired2) == OL_ERR_NOT_FOUND);
}

// Runs fn on a worker thread; a deadlock fails the run instead of hanging until the ctest timeout.
void RunWithDeadline(const char* what, void (*fn)()) {
	std::packaged_task<void()> task(fn);
	auto done = task.get_future();
	std::thread worker(std::move(task));
	if (done.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
		std::fprintf(stderr, "FAIL: %s deadlocked\n", what);
		std::fflush(stderr);
		std::_Exit(2);
	}
	worker.join();
}

struct ReentrantConsumer {
	const ol_core_api* api = nullptr;
	ol_plugin self {};
	ol_lease lease {};
	const void* table = nullptr;
	ol_result acquireResult = OL_ERR_INTERNAL;
	ol_result releaseResult = OL_ERR_INTERNAL;
	int published = 0;
	int withdrawn = 0;
};

void OL_CALL OnPublishedAcquire(const ol_event* event, void* userData) OL_NOEXCEPT {
	auto* c = static_cast<ReentrantConsumer*>(userData);
	const auto* e = reinterpret_cast<const ol_event_service*>(event);
	++c->published;
	c->acquireResult = c->api->acquireService(c->self, e->name, 1, &c->lease, &c->table);
}

void OL_CALL OnWithdrawnRelease(const ol_event* event, void* userData) OL_NOEXCEPT {
	(void)event;
	auto* c = static_cast<ReentrantConsumer*>(userData);
	++c->withdrawn;
	if (!OL_HANDLE_IS_NULL(c->lease)) {
		c->releaseResult = c->api->releaseService(c->self, c->lease);
		c->lease = ol_lease {0};
	}
}

void ServiceLeaseReentrancyBody() {
	using namespace openloader::api;
	OlSession session;
	const auto& api = session.Table();

	ReentrantConsumer consumer;
	consumer.api = &api;
	consumer.self = ol_plugin {41};
	ol_subscription pubSub {};
	ol_subscription wdSub {};
	CHECK(api.subscribe(consumer.self, OL_EVENT_SERVICE_PUBLISHED, OL_THREAD_ANY, 0, OnPublishedAcquire, &consumer, &pubSub) == OL_OK);
	CHECK(api.subscribe(consumer.self, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, OnWithdrawnRelease, &consumer, &wdSub) == OL_OK);

	ol_plugin publisher {40};
	struct FakeTable { int value; } table {7};
	ol_service svc {};
	CHECK(api.publishService(publisher, "reentrant.svc", 1, &table, &svc) == OL_OK);
	CHECK(consumer.published == 1);
	CHECK(consumer.acquireResult == OL_OK);
	CHECK(consumer.table == &table);

	// The withdrawal callback releases the only lease on the firing thread, so the drain wait
	// finishes immediately instead of timing out (or deadlocking on the registry lock).
	const auto start = std::chrono::steady_clock::now();
	CHECK(api.unpublishService(publisher, svc, 5000) == OL_OK);
	CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
	CHECK(consumer.withdrawn == 1);
	CHECK(consumer.releaseResult == OL_OK);

	// Withdraw takes the owner's services the same way.
	ol_service svc2 {};
	CHECK(api.publishService(publisher, "reentrant.svc2", 1, &table, &svc2) == OL_OK);
	CHECK(consumer.acquireResult == OL_OK);
	CHECK(session.Leases().Withdraw(publisher, 5000) == OL_OK);
	CHECK(consumer.withdrawn == 2);
	CHECK(consumer.releaseResult == OL_OK);
	ol_lease gone {};
	const void* goneTable = nullptr;
	CHECK(api.acquireService(consumer.self, "reentrant.svc2", 1, &gone, &goneTable) == OL_ERR_NOT_FOUND);
}

void TestServiceLeaseReentrancy() {
	RunWithDeadline("service_lease_reentrancy", ServiceLeaseReentrancyBody);
}

void TestServiceLeaseRemovePlugin() {
	using namespace openloader::api;
	EventDispatch events;
	ServiceLeaseRegistry leases(events);
	ol_plugin pub {50};
	ol_plugin consumer {51};
	int table = 3;
	ol_service svc {};
	CHECK(leases.Publish(pub, "held.svc", 1, &table, &svc) == OL_OK);
	ol_lease lease {};
	const void* t = nullptr;
	CHECK(leases.Acquire(consumer, "held.svc", 1, &lease, &t) == OL_OK);

	// A lease released from another thread lets Withdraw drain cleanly.
	std::thread releaser([&]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		leases.Release(consumer, lease);
	});
	CHECK(leases.Withdraw(pub, 5000) == OL_OK);
	releaser.join();
	leases.Forget(pub);

	// A lease nobody releases leaves Withdraw busy; it stays held until the consumer lets go.
	ol_plugin again {52};
	CHECK(leases.Publish(again, "held.svc", 1, &table, &svc) == OL_OK);
	CHECK(leases.Acquire(consumer, "held.svc", 1, &lease, &t) == OL_OK);
	CHECK(leases.Withdraw(again, 20) == OL_ERR_BUSY);
	CHECK(leases.Acquire(consumer, "held.svc", 1, &lease, &t) == OL_ERR_NOT_FOUND);
	CHECK(leases.Release(consumer, lease) == OL_OK);
	CHECK(leases.Withdraw(again, 0) == OL_OK);
}

// --- Callbacks in flight on unsubscribe ---

struct SlowCallback {
	std::atomic<bool> entered {false};
	std::atomic<bool> finished {false};
};

void OL_CALL SlowEventCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	(void)event;
	auto* s = static_cast<SlowCallback*>(userData);
	s->entered = true;
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	s->finished = true;
}

struct SelfUnsubscriber {
	openloader::api::EventDispatch* events = nullptr;
	ol_plugin self {};
	ol_subscription sub {};
	ol_result result = OL_ERR_INTERNAL;
	int calls = 0;
};

void OL_CALL SelfUnsubscribeCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	(void)event;
	auto* s = static_cast<SelfUnsubscriber*>(userData);
	++s->calls;
	s->result = s->events->Unsubscribe(s->self, s->sub);
}

void UnsubscribeInFlightBody() {
	using namespace openloader::api;
	ol_plugin p1 {60};

	for (int mode = 0; mode < 2; ++mode) {
		EventDispatch events;
		SlowCallback slow;
		ol_subscription sub {};
		CHECK(events.Subscribe(p1, OL_EVENT_READY, OL_THREAD_ANY, 0, SlowEventCallback, &slow, &sub) == OL_OK);
		std::thread firer([&]() { events.FireReady(); });
		while (!slow.entered) std::this_thread::yield();
		if (mode == 0) {
			CHECK(events.Unsubscribe(p1, sub) == OL_OK);
		} else {
			events.RemovePlugin(p1);
		}
		// Returning means the callback on the other thread has finished.
		CHECK(slow.finished.load());
		firer.join();
	}

	// Re-entrant: a callback unsubscribing itself on the firing thread must not wait for itself.
	EventDispatch events;
	SelfUnsubscriber self;
	self.events = &events;
	self.self = p1;
	CHECK(events.Subscribe(p1, OL_EVENT_READY, OL_THREAD_ANY, 0, SelfUnsubscribeCallback, &self, &self.sub) == OL_OK);
	events.FireReady();
	CHECK(self.result == OL_OK);
	events.FireReady();
	CHECK(self.calls == 1);
}

void TestUnsubscribeInFlight() {
	RunWithDeadline("unsubscribe_in_flight", UnsubscribeInFlightBody);
}

// --- Stopping a plugin's callbacks before its unload export ---

struct UnloadState {
	std::atomic<bool> entered {false};
	std::atomic<bool> finished {false};
	std::atomic<bool> alive {true};
	std::atomic<int> calls {0};
	std::atomic<int> afterFree {0};
	std::chrono::milliseconds hold {0};
};

void OL_CALL UnloadStateCallback(const ol_event* event, void* userData) OL_NOEXCEPT {
	(void)event;
	auto* s = static_cast<UnloadState*>(userData);
	s->entered = true;
	if (!s->alive) ++s->afterFree;
	++s->calls;
	if (s->hold.count() > 0) std::this_thread::sleep_for(s->hold);
	if (!s->alive) ++s->afterFree;
	s->finished = true;
}

void TestStopCallbacksBeforeUnload() {
	using namespace openloader::api;
	ol_plugin p1 {500};

	// A callback in flight finishes before StopPluginCallbacks returns; the plugin's state is freed only after.
	{
		OlSession session;
		UnloadState state;
		state.hold = std::chrono::milliseconds(150);
		ol_subscription sub {};
		CHECK(session.Events().Subscribe(p1, OL_EVENT_READY, OL_THREAD_ANY, 0, UnloadStateCallback, &state, &sub) == OL_OK);
		std::thread firer([&]() { session.Events().FireReady(); });
		while (!state.entered) std::this_thread::yield();
		CHECK(session.QuiescePlugin(p1));
		CHECK(state.finished.load());
		state.alive = false;
		firer.join();
		session.Events().FireReady();
		session.Events().FireReady();
		CHECK(state.calls == 1);
		CHECK(state.afterFree == 0);
		// The unload export may not bring callbacks back.
		CHECK(session.Events().Subscribe(p1, OL_EVENT_READY, OL_THREAD_ANY, 0, UnloadStateCallback, &state, &sub) == OL_ERR_STALE_HANDLE);
		// A plugin loaded later gets its own handle and subscribes as usual.
		ol_plugin reloaded {501};
		CHECK(session.Events().Subscribe(reloaded, OL_EVENT_READY, OL_THREAD_ANY, 0, UnloadStateCallback, &state, &sub) == OL_OK);
		session.RemovePlugin(reloaded);
		session.RemovePlugin(p1);
	}

	// Events firing without pause on other threads never reach a callback once the plugin's state is gone.
	{
		OlSession session;
		UnloadState state;
		ol_subscription sub {};
		CHECK(session.Events().Subscribe(p1, OL_EVENT_READY, OL_THREAD_ANY, 0, UnloadStateCallback, &state, &sub) == OL_OK);
		std::atomic<bool> stop {false};
		std::vector<std::thread> firers;
		for (int i = 0; i < 4; ++i) {
			firers.emplace_back([&]() {
				while (!stop) session.Events().FireReady();
			});
		}
		while (state.calls < 100) std::this_thread::yield();
		CHECK(session.QuiescePlugin(p1));
		state.alive = false;
		const int callsAtStop = state.calls;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		stop = true;
		for (auto& firer : firers) firer.join();
		CHECK(state.afterFree == 0);
		CHECK(state.calls == callsAtStop);
	}
}

// --- Nothing of a plugin runs once its unload export starts ---

bool Quiesce(openloader::api::OlSession& session, ol_plugin plugin, uint32_t leaseTimeoutMs = 2000) {
	return session.QuiescePlugin(plugin, leaseTimeoutMs);
}

struct SlowCall {
	std::atomic<bool> entered {false};
	std::atomic<bool> finished {false};
	void Run() {
		entered = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		finished = true;
	}
};

struct OneShot : SlowCall {
	openloader::api::EventDispatch* events = nullptr;
	ol_plugin self {};
	ol_subscription sub {};
};

void OL_CALL OneShotCallback(const ol_event*, void* userData) OL_NOEXCEPT {
	auto* s = static_cast<OneShot*>(userData);
	s->events->Unsubscribe(s->self, s->sub);
	s->Run();
}

// A one-shot callback is gone from the subscription list while it still runs; the unload waits for it all the same.
void OneShotCallbackBody() {
	using namespace openloader::api;
	OlSession session;
	OneShot state;
	state.events = &session.Events();
	state.self = ol_plugin {600};
	CHECK(session.Events().Subscribe(state.self, OL_EVENT_READY, OL_THREAD_ANY, 0, OneShotCallback, &state, &state.sub) == OL_OK);
	std::thread firer([&]() { session.Events().FireReady(); });
	while (!state.entered) std::this_thread::yield();
	CHECK(Quiesce(session, state.self));
	CHECK(state.finished.load());
	firer.join();
}

void TestOneShotCallbackDrained() {
	RunWithDeadline("one_shot_callback_drained", OneShotCallbackBody);
}

ol_result OL_CALL SlowCommandHandler(const char*, const ol_console_output*, void* userData) OL_NOEXCEPT {
	static_cast<SlowCall*>(userData)->Run();
	return OL_OK;
}

void CommandHandlersBody() {
	using namespace openloader::api;
	OlSession session;
	const ol_plugin owner {610};
	const ol_plugin other {611};
	SlowCall state;
	ol_command_desc desc {};
	desc.structSize = OL_COMMAND_DESC_V1_SIZE;
	desc.thread = OL_THREAD_ANY;
	desc.name = "slow";
	desc.handler = SlowCommandHandler;
	desc.userData = &state;
	ol_command command {};
	CHECK(session.RegisterCommand(owner, &desc, &command) == OL_OK);
	std::thread runner([&]() { CHECK(session.RunCommand(other, "slow", nullptr, 0, nullptr) == OL_OK); });
	while (!state.entered) std::this_thread::yield();
	CHECK(Quiesce(session, owner));
	CHECK(state.finished.load());
	runner.join();
	// Dispatch is closed while the unload export runs, and the export cannot register anew.
	state.entered = false;
	CHECK(session.RunCommand(other, "slow", nullptr, 0, nullptr) == OL_ERR_NOT_FOUND);
	CHECK(!state.entered.load());
	desc.name = "late";
	CHECK(session.RegisterCommand(owner, &desc, &command) == OL_ERR_STALE_HANDLE);
	session.RemovePlugin(owner);
}

void TestCommandHandlersDrained() {
	RunWithDeadline("command_handlers_drained", CommandHandlersBody);
}

void LeasesBeforeUnloadBody() {
	using namespace openloader::api;
	OlSession session;
	ServiceLeaseRegistry& leases = session.Leases();
	const ol_plugin provider {620};
	const ol_plugin consumer {621};
	int table = 1;
	ol_service service {};
	ol_lease lease {};
	const void* got = nullptr;
	CHECK(leases.Publish(provider, "drain.svc", 1, &table, &service) == OL_OK);
	CHECK(leases.Acquire(consumer, "drain.svc", 1, &lease, &got) == OL_OK);
	std::atomic<bool> released {false};
	std::thread releaser([&]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		released = true;
		CHECK(leases.Release(consumer, lease) == OL_OK);
	});
	// The unload export starts only once the consumer let go, and nothing new can be leased while it runs.
	CHECK(Quiesce(session, provider, 5000));
	CHECK(released.load());
	releaser.join();
	ol_lease late {};
	CHECK(leases.Acquire(consumer, "drain.svc", 1, &late, &got) == OL_ERR_NOT_FOUND);
	ol_service again {};
	CHECK(leases.Publish(provider, "drain.late", 1, &table, &again) == OL_ERR_STALE_HANDLE);
	CHECK(leases.Unpublish(provider, service, 0) == OL_OK);
	session.RemovePlugin(provider);

	// A lease held past the timeout: the provider is not quiet, and what it and its consumer hold stays held.
	const ol_plugin stuck {630};
	const ol_plugin dependency {631};
	ol_service base {};
	ol_service held {};
	ol_lease onBase {};
	ol_lease onHeld {};
	CHECK(leases.Publish(dependency, "base.svc", 1, &table, &base) == OL_OK);
	CHECK(leases.Publish(stuck, "held.svc", 1, &table, &held) == OL_OK);
	CHECK(leases.Acquire(stuck, "base.svc", 1, &onBase, &got) == OL_OK);
	CHECK(leases.Acquire(consumer, "held.svc", 1, &onHeld, &got) == OL_OK);
	CHECK(!Quiesce(session, stuck, 20));
	// A consumer letting go afterwards does not change that: the unload was skipped, so the base lease stays.
	CHECK(leases.Release(consumer, onHeld) == OL_OK);
	session.RemovePlugin(stuck);
	CHECK(!Quiesce(session, dependency, 20));
}

void TestLeasesDrainedBeforeUnload() {
	RunWithDeadline("leases_drained_before_unload", LeasesBeforeUnloadBody);
}

// --- configSet* exceptions ---

void TestConfigSetThrows() {
	using namespace openloader::api;
	OlSession session;
	ol_plugin p1 {70};
	session.onConfigSetBool = [](ol_plugin, const char*, int32_t) -> ol_result { throw std::bad_alloc(); };
	session.onConfigSetInt = [](ol_plugin, const char*, int64_t) -> ol_result { throw std::bad_alloc(); };
	session.onConfigSetFloat = [](ol_plugin, const char*, double) -> ol_result { throw std::bad_alloc(); };
	session.onConfigSetString = [](ol_plugin, const char*, const char*) -> ol_result { throw 1; };
	const auto& table = session.Table();
	CHECK(table.configSetBool(p1, "k", 1) == OL_ERR_INTERNAL);
	CHECK(table.configSetInt(p1, "k", 1) == OL_ERR_INTERNAL);
	CHECK(table.configSetFloat(p1, "k", 1.0) == OL_ERR_INTERNAL);
	CHECK(table.configSetString(p1, "k", "v") == OL_ERR_INTERNAL);
	ol_detail detail {};
	detail.structSize = sizeof(ol_detail);
	CHECK(table.getLastDetail(p1, &detail) == OL_OK);
	CHECK(detail.code == OL_ERR_INTERNAL);
}

// --- OlSession dispatch ---

void TestOlSession() {
	using namespace openloader::api;
	OlSession session;

	CHECK(OlSession::Active() == &session);
	CHECK(session.Phase() == OL_PHASE_ATTACH);

	session.SetPhase(OL_PHASE_RUNNING);
	session.SetCapabilities(OL_CAP_MANIFEST | OL_CAP_CONSOLE);

	const auto& table = session.Table();
	CHECK(table.structSize == OL_CORE_API_V1_SIZE);
	CHECK(table.version == OL_API_VERSION);

	ol_plugin p1 {100};
	uint64_t caps = 0;
	CHECK(table.getCapabilities(p1, &caps) == OL_OK);
	CHECK(caps == (OL_CAP_MANIFEST | OL_CAP_CONSOLE));

	uint32_t phase = 0;
	CHECK(table.getPhase(p1, &phase) == OL_OK);
	CHECK(phase == OL_PHASE_RUNNING);
}

// --- Console commands ---

ol_result OL_CALL TestCommandHandler(const char* args, const ol_console_output* output, void* userData) OL_NOEXCEPT {
	(void)userData;
	if (output != nullptr && output->write != nullptr) {
		std::string reply = "hello ";
		reply += (args != nullptr ? args : "");
		output->write(output->sink, reply.c_str());
	}
	return OL_OK;
}

void TestConsoleCommands() {
	using namespace openloader::api;
	OlSession session;

	ol_plugin p1 {200};
	ol_command cmd {};
	ol_command_desc desc {};
	desc.structSize = OL_COMMAND_DESC_V1_SIZE;
	desc.thread = OL_THREAD_ANY;
	desc.name = "greet";
	desc.help = "say hello";
	desc.handler = TestCommandHandler;
	desc.userData = nullptr;

	CHECK(session.RegisterCommand(p1, &desc, &cmd) == OL_OK);
	CHECK(!OL_HANDLE_IS_NULL(cmd));

	ol_command cmd2 {};
	CHECK(session.RegisterCommand(p1, &desc, &cmd2) == OL_ERR_CONFLICT);

	char output[256] {};
	size_t len = 0;
	CHECK(session.RunCommand(p1, "greet world", output, sizeof(output), &len) == OL_OK);
	CHECK(std::strcmp(output, "hello world") == 0);
	CHECK(len == 11);

	CHECK(session.UnregisterCommand(p1, cmd) == OL_OK);
	CHECK(session.RunCommand(p1, "greet x", output, sizeof(output), &len) == OL_ERR_NOT_FOUND);
}

// --- Plugin registry ---

// A fault that is recorded before the plugin's record exists (it lands between a load's last check and AddPlugin)
// is not undone by the record that is added afterwards.
void TestFaultBeforeRecordStands() {
	using namespace openloader::api;
	OlSession session;
	OlPluginRecord rec {};
	rec.handle = ol_plugin {30};
	rec.id = "late.fault";
	rec.state = OL_PLUGIN_STATE_LOADED;
	rec.kind = OL_PLUGIN_KIND_OPEN;
	session.SetPluginState(rec.handle, OL_PLUGIN_STATE_FAULTED);
	CHECK(session.Plugins().empty());
	session.AddPlugin(rec);
	const auto found = session.FindPlugin("late.fault");
	CHECK(found.has_value());
	if (found) CHECK(found->state == OL_PLUGIN_STATE_FAULTED);
	// Any other state set without a record is forgotten, and other plugins are unaffected.
	session.SetPluginState(ol_plugin {31}, OL_PLUGIN_STATE_UNLOADED);
	OlPluginRecord other {};
	other.handle = ol_plugin {31};
	other.id = "other.plugin";
	other.state = OL_PLUGIN_STATE_LOADED;
	other.kind = OL_PLUGIN_KIND_OPEN;
	session.AddPlugin(other);
	const auto foundOther = session.FindPlugin("other.plugin");
	CHECK(foundOther.has_value());
	if (foundOther) CHECK(foundOther->state == OL_PLUGIN_STATE_LOADED);
}

void TestPluginRegistry() {
	using namespace openloader::api;
	OlSession session;

	ol_plugin p1 {300};

	OlPluginRecord rec {};
	rec.handle = ol_plugin {1};
	rec.id = "test.plugin";
	rec.name = "Test Plugin";
	rec.version = "1.0.0";
	rec.state = OL_PLUGIN_STATE_LOADED;
	rec.kind = OL_PLUGIN_KIND_OPEN;
	rec.loadIndex = 0;
	rec.faultCount = 0;
	rec.reason = OL_OK;
	session.AddPlugin(rec);

	OlPluginRecord rec2 {};
	rec2.handle = ol_plugin {2};
	rec2.id = "other.plugin";
	rec2.name = "Other";
	rec2.version = "2.0.0";
	rec2.state = OL_PLUGIN_STATE_SKIPPED;
	rec2.kind = OL_PLUGIN_KIND_ABI4;
	rec2.loadIndex = 1;
	rec2.faultCount = 0;
	rec2.reason = OL_ERR_DENIED;
	session.AddPlugin(rec2);

	const auto& table = session.Table();
	uint32_t count = 0;
	CHECK(table.enumPlugins(p1, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
	CHECK(count == 2);

	ol_plugin_record records[4] {};
	records[0].structSize = sizeof(ol_plugin_record);
	count = 0;
	CHECK(table.enumPlugins(p1, records, 4, &count) == OL_OK);
	CHECK(count == 2);
	CHECK(std::strcmp(records[0].id, "test.plugin") == 0);
	CHECK(records[0].state == OL_PLUGIN_STATE_LOADED);
	CHECK(std::strcmp(records[1].id, "other.plugin") == 0);
	CHECK(records[1].state == OL_PLUGIN_STATE_SKIPPED);

	ol_plugin_record found {};
	found.structSize = sizeof(ol_plugin_record);
	CHECK(table.findPlugin(p1, "test.plugin", &found) == OL_OK);
	CHECK(std::strcmp(found.id, "test.plugin") == 0);
	CHECK(found.kind == OL_PLUGIN_KIND_OPEN);

	CHECK(table.findPlugin(p1, "nonexistent", &found) == OL_ERR_NOT_FOUND);

	// structSize = 0 on element 0 is rejected rather than treated as a full record.
	ol_plugin_record zero[2] {};
	CHECK(table.enumPlugins(p1, zero, 2, &count) == OL_ERR_BAD_STRUCT_SIZE);
	ol_plugin_record zeroFound {};
	CHECK(table.findPlugin(p1, "test.plugin", &zeroFound) == OL_ERR_BAD_STRUCT_SIZE);
}

// An older caller whose record ends after `id`: element 0's structSize is the array stride and
// nothing past it is written.
struct OldPluginRecord {
	uint32_t structSize;
	uint32_t state;
	ol_plugin handle;
	uint32_t kind;
	uint32_t loadIndex;
	uint32_t faultCount;
	ol_result reason;
	char id[64];
};

void TestPluginRecordStride() {
	using namespace openloader::api;
	OlSession session;
	ol_plugin p1 {310};
	for (int i = 0; i < 3; ++i) {
		OlPluginRecord rec {};
		rec.handle = ol_plugin {static_cast<uint64_t>(i + 1)};
		rec.id = "stride.plugin" + std::to_string(i);
		rec.name = "Stride";
		rec.version = "1.0";
		rec.state = OL_PLUGIN_STATE_LOADED;
		session.AddPlugin(rec);
	}
	const auto& table = session.Table();

	struct Guarded {
		OldPluginRecord recs[2];
		unsigned char guard[64];
	} buf;
	std::memset(&buf, 0xAB, sizeof(buf));
	buf.recs[0].structSize = sizeof(OldPluginRecord);
	uint32_t count = 0;
	CHECK(table.enumPlugins(p1, reinterpret_cast<ol_plugin_record*>(buf.recs), 2, &count) == OL_ERR_BUFFER_TOO_SMALL);
	CHECK(count == 3);
	CHECK(buf.recs[0].structSize == sizeof(OldPluginRecord));
	CHECK(buf.recs[1].structSize == sizeof(OldPluginRecord));
	CHECK(std::strcmp(buf.recs[0].id, "stride.plugin0") == 0);
	CHECK(std::strcmp(buf.recs[1].id, "stride.plugin1") == 0);
	bool guardIntact = true;
	for (unsigned char b : buf.guard) guardIntact = guardIntact && b == 0xAB;
	CHECK(guardIntact);

	struct GuardedOne {
		OldPluginRecord rec;
		unsigned char guard[64];
	} one;
	std::memset(&one, 0xCD, sizeof(one));
	one.rec.structSize = sizeof(OldPluginRecord);
	CHECK(table.findPlugin(p1, "stride.plugin2", reinterpret_cast<ol_plugin_record*>(&one.rec)) == OL_OK);
	CHECK(one.rec.structSize == sizeof(OldPluginRecord));
	CHECK(std::strcmp(one.rec.id, "stride.plugin2") == 0);
	guardIntact = true;
	for (unsigned char b : one.guard) guardIntact = guardIntact && b == 0xCD;
	CHECK(guardIntact);
}

// --- Config change event ---

void TestConfigChangeEvent() {
	using namespace openloader::api;
	OlSession session;

	ol_plugin p1 {400};
	EventCapture cap {};
	ol_subscription sub {};
	CHECK(session.Events().Subscribe(p1, OL_EVENT_CONFIG_CHANGED, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);

	session.onConfigSetBool = [](ol_plugin, const char*, int32_t) -> ol_result { return OL_OK; };

	const auto& table = session.Table();
	CHECK(table.configSetBool(p1, "key", 1) == OL_OK);
	CHECK(cap.callCount == 1);
	CHECK(cap.eventId == OL_EVENT_CONFIG_CHANGED);
}


// --- Registration racing teardown ---

// A one-shot barrier: the registering thread parks inside the session's test seam, after its first closed check and
// before it inserts anything, until the main thread has run the whole teardown.
struct TeardownGate {
	std::mutex mutex;
	std::condition_variable changed;
	bool reached = false;
	bool released = false;
	std::thread::id worker;

	void Seam() {
		std::unique_lock lock(mutex);
		if (std::this_thread::get_id() != worker) return;
		reached = true;
		changed.notify_all();
		changed.wait(lock, [&] { return released; });
	}
	void WaitReached() {
		std::unique_lock lock(mutex);
		changed.wait(lock, [&] { return reached; });
	}
	void Release() {
		{
			std::lock_guard lock(mutex);
			released = true;
		}
		changed.notify_all();
	}
};

struct RaceHooks {
	std::atomic<int> tasksQueued {0};
	std::atomic<int> workersStarted {0};
};

ol_result OL_CALL RaceCommandHandler(const char*, const ol_console_output*, void*) OL_NOEXCEPT {
	return OL_OK;
}

void OL_CALL RaceTask(void*) OL_NOEXCEPT {}

void OL_CALL RaceWorkerRun(ol_worker, void*) OL_NOEXCEPT {}

// Runs one registering call on a worker thread that is held between its closed check and its insert, tears the plugin
// down completely meanwhile, and lets the call go on. The call must be refused and leave nothing behind.
template <typename Call>
ol_result RaceRegistrationAgainstTeardown(openloader::api::OlSession& session, ol_plugin self, Call call) {
	TeardownGate gate;
	session.afterRegistrationCheck = [&](ol_plugin who) {
		if (who.value == self.value) gate.Seam();
	};
	ol_result result = OL_OK;
	std::thread worker([&] {
		// Only the worker's own calls park in the seam; it reads this on the same thread.
		gate.worker = std::this_thread::get_id();
		result = call();
	});
	gate.WaitReached();
	// The full teardown: what a faulting or unloading plugin goes through.
	session.ClosePlugin(self);
	session.RemovePlugin(self);
	gate.Release();
	worker.join();
	session.afterRegistrationCheck = nullptr;
	return result;
}

void TestRegistrationRacesTeardown() {
	using namespace openloader::api;

	// subscribe
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin self {700};
		EventCapture cap {};
		ol_subscription sub {};
		const ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] {
			return table.subscribe(self, OL_EVENT_READY, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub);
		});
		CHECK(r == OL_ERR_STALE_HANDLE);
		session.Events().FireReady();
		CHECK(cap.callCount == 0);
	}
	// registerEvent
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin self {701};
		uint32_t id = 0;
		const ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] { return table.registerEvent(self, "race.event", &id); });
		CHECK(r == OL_ERR_STALE_HANDLE);
		CHECK(id == 0);
	}
	// publishService
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin self {702};
		int service = 1;
		ol_service handle {};
		const ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] {
			return table.publishService(self, "race.service", 1, &service, &handle);
		});
		CHECK(r == OL_ERR_STALE_HANDLE);
		ol_lease lease {};
		const void* out = nullptr;
		CHECK(session.Leases().Acquire(ol_plugin {703}, "race.service", 1, &lease, &out) == OL_ERR_NOT_FOUND);
	}
	// acquireService: the lease would pin whatever the plugin acquired for good
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin provider {704};
		ol_plugin self {705};
		int service = 1;
		ol_service handle {};
		CHECK(session.Leases().Publish(provider, "race.provided", 1, &service, &handle) == OL_OK);
		ol_lease lease {};
		const void* out = nullptr;
		const ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] {
			return table.acquireService(self, "race.provided", 1, &lease, &out);
		});
		CHECK(r == OL_ERR_STALE_HANDLE);
		// Nothing holds the provider: it leaves at once instead of waiting for a lease nobody will release.
		CHECK(session.Leases().Withdraw(provider, 20) == OL_OK);
	}
	// registerCommand
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin self {706};
		ol_command_desc desc {};
		desc.structSize = sizeof(desc);
		desc.name = "race.command";
		desc.handler = RaceCommandHandler;
		ol_command cmd {};
		const ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] { return table.registerCommand(self, &desc, &cmd); });
		CHECK(r == OL_ERR_STALE_HANDLE);
		CHECK(session.RunCommand(ol_plugin {707}, "race.command", nullptr, 0, nullptr) == OL_ERR_NOT_FOUND);
	}
	// postTask and startWorker go through host hooks
	{
		OlSession session;
		RaceHooks hooks;
		session.onPostTask = [&](ol_plugin, uint32_t, ol_task_fn, void*) {
			hooks.tasksQueued++;
			return OL_OK;
		};
		session.onStartWorker = [&](ol_plugin, const ol_worker_desc*, ol_worker*) {
			hooks.workersStarted++;
			return OL_OK;
		};
		const auto& table = session.Table();
		ol_plugin self {708};
		ol_result r = RaceRegistrationAgainstTeardown(session, self, [&] { return table.postTask(self, OL_THREAD_ANY, RaceTask, nullptr); });
		CHECK(r == OL_ERR_STALE_HANDLE);
		CHECK(hooks.tasksQueued.load() == 0);

		ol_plugin other {709};
		ol_worker_desc desc {};
		desc.structSize = OL_WORKER_DESC_V1_SIZE;
		desc.run = RaceWorkerRun;
		ol_worker worker {};
		r = RaceRegistrationAgainstTeardown(session, other, [&] { return table.startWorker(other, &desc, &worker); });
		CHECK(r == OL_ERR_STALE_HANDLE);
		CHECK(hooks.workersStarted.load() == 0);
	}
	// A plugin that is not closed still registers: the seam alone changes nothing.
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin self {710};
		EventCapture cap {};
		ol_subscription sub {};
		CHECK(table.subscribe(self, OL_EVENT_READY, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);
		session.Events().FireReady();
		CHECK(cap.callCount == 1);
	}
}

// Every registry refuses a closed plugin by itself, at the insert, without help from the session's early check.
void TestRegistriesRefuseClosedPlugin() {
	using namespace openloader::api;
	EventDispatch events;
	ServiceLeaseRegistry leases(events);
	ol_plugin self {720};
	events.Close(self);
	leases.Close(self);
	EventCapture cap {};
	ol_subscription sub {};
	CHECK(events.Subscribe(self, OL_EVENT_READY, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_ERR_STALE_HANDLE);
	uint32_t id = 0;
	CHECK(events.RegisterEvent(self, "closed.event", &id) == OL_ERR_STALE_HANDLE);
	int service = 1;
	ol_service handle {};
	CHECK(leases.Publish(self, "closed.service", 1, &service, &handle) == OL_ERR_STALE_HANDLE);
	ol_lease lease {};
	const void* out = nullptr;
	CHECK(leases.Acquire(self, "closed.service", 1, &lease, &out) == OL_ERR_STALE_HANDLE);
	// Other plugins are unaffected.
	ol_plugin other {721};
	CHECK(events.Subscribe(other, OL_EVENT_READY, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);
}

// --- Two plugins faulting at once ---

// What the host does when a plugin's callback faults outside gameplay, and what it must never do: wait, on the firing
// thread, for the callbacks of the plugin that are still running on other threads.
struct FaultRace {
	openloader::api::OlSession session;
	uint32_t outerP = 0, outerQ = 0, innerP = 0, innerQ = 0;
	ol_plugin driver {902};
	ol_plugin p {900};
	ol_plugin q {901};
	std::atomic<int> inOuter {0};
	std::atomic<int> done {0};
};

thread_local bool t_callbackFaulted = false;

// userData is a FaultRace* with `emit` set: an outer callback, which waits until both threads are inside one and then
// emits the other plugin's inner event. Without `emit`: an inner callback, which "faults".
struct FaultRaceCall {
	FaultRace* race = nullptr;
	const uint32_t* emit = nullptr;
};

void OL_CALL FaultRaceCallback(const ol_event*, void* userData) OL_NOEXCEPT {
	auto* call = static_cast<FaultRaceCall*>(userData);
	if (call->emit == nullptr) {
		t_callbackFaulted = true;
		return;
	}
	call->race->inOuter++;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (call->race->inOuter.load() < 2 && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
	call->race->session.Table().emitEvent(call->race->driver, *call->emit, nullptr, 0);
}

bool FaultRaceGuard(ol_event_fn callback, const ol_event* event, void* userData, openloader::api::FaultCapture* fault) noexcept {
	t_callbackFaulted = false;
	callback(event, userData);
	if (!t_callbackFaulted) return true;
	fault->code = 0xC0000005;
	fault->valid = false;
	return false;
}

void TestConcurrentFaultsDoNotDeadlock() {
	using namespace openloader::api;
	// Leaked on a failure: the threads that are stuck in it must not outlive what they use.
	auto* race = new FaultRace();
	auto* callQ = new FaultRaceCall {race, &race->innerP};  // Q's outer callback emits P's inner event
	auto* callP = new FaultRaceCall {race, &race->innerQ};
	auto* inner = new FaultRaceCall {race, nullptr};
	race->session.Events().SetCallbackGuard(&FaultRaceGuard, [race](ol_plugin owner, uint32_t, const FaultCapture&) {
		race->session.DetachPlugin(owner);  // what Core::HandleOpenEventFault does outside gameplay
	});
	const auto& table = race->session.Table();
	CHECK(table.registerEvent(race->driver, "race.outer.p", &race->outerP) == OL_OK);
	CHECK(table.registerEvent(race->driver, "race.outer.q", &race->outerQ) == OL_OK);
	CHECK(table.registerEvent(race->driver, "race.inner.p", &race->innerP) == OL_OK);
	CHECK(table.registerEvent(race->driver, "race.inner.q", &race->innerQ) == OL_OK);
	ol_subscription s[4] {};
	CHECK(table.subscribe(race->p, race->outerP, OL_THREAD_ANY, 0, FaultRaceCallback, callP, &s[0]) == OL_OK);
	CHECK(table.subscribe(race->q, race->outerQ, OL_THREAD_ANY, 0, FaultRaceCallback, callQ, &s[1]) == OL_OK);
	CHECK(table.subscribe(race->p, race->innerP, OL_THREAD_ANY, 0, FaultRaceCallback, inner, &s[2]) == OL_OK);
	CHECK(table.subscribe(race->q, race->innerQ, OL_THREAD_ANY, 0, FaultRaceCallback, inner, &s[3]) == OL_OK);

	// T1 is in Q's callback, which emits P's event; P's callback faults on T1. T2 is in P's callback, which emits Q's
	// event; Q's callback faults on T2. A handler that waited for the other plugin's callbacks would wait for the
	// other thread, which waits for this one.
	std::thread t1([race] {
		race->session.Table().emitEvent(race->driver, race->outerQ, nullptr, 0);
		race->done++;
	});
	std::thread t2([race] {
		race->session.Table().emitEvent(race->driver, race->outerP, nullptr, 0);
		race->done++;
	});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (race->done.load() < 2 && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	const bool finished = race->done.load() == 2;
	CHECK(finished);
	if (!finished) {
		t1.detach();
		t2.detach();
		return;
	}
	t1.join();
	t2.join();
	CHECK(race->session.IsClosed(race->p));
	CHECK(race->session.IsClosed(race->q));
	// Both are fully torn down once the threads are out of their callbacks: nothing of either is left to fire.
	EventCapture cap {};
	ol_subscription gone {};
	CHECK(table.subscribe(race->p, race->outerP, OL_THREAD_ANY, 0, TestEventCallback, &cap, &gone) == OL_ERR_STALE_HANDLE);
	CHECK(race->session.Events().Unsubscribe(race->p, s[0]) == OL_ERR_NOT_FOUND);
	CHECK(race->session.Events().Unsubscribe(race->q, s[1]) == OL_ERR_NOT_FOUND);
	delete race;
	delete callQ;
	delete callP;
	delete inner;
}

// The fault handler and the sweep after it never wait. A detached plugin with a callback still running on another
// thread is skipped and stays pending (its services are not withdrawn yet); the sweep that runs once the callback
// has returned finishes it.
struct DrainState {
	openloader::api::OlSession session;
	ol_plugin p {910};
	ol_plugin driver {911};
	ol_plugin watcher {912};
	uint32_t blockEvent = 0, faultEvent = 0;
	std::mutex mutex;
	std::condition_variable changed;
	bool inCallback = false, release = false;
	std::atomic<bool> firingDone {false};
	std::atomic<int> withdrawn {0};
};

void OL_CALL DrainBlockCallback(const ol_event*, void* user) OL_NOEXCEPT {
	auto* state = static_cast<DrainState*>(user);
	std::unique_lock lock(state->mutex);
	state->inCallback = true;
	state->changed.notify_all();
	state->changed.wait(lock, [&] { return state->release; });
}

void OL_CALL CountWithdrawn(const ol_event*, void* user) OL_NOEXCEPT {
	++*static_cast<std::atomic<int>*>(user);
}

void TestDetachedPluginIsDrainedAfterTheCallbacks() {
	using namespace openloader::api;
	auto* st = new DrainState();
	st->session.Events().SetCallbackGuard(&FaultRaceGuard, [st](ol_plugin owner, uint32_t, const FaultCapture&) {
		st->session.DetachPlugin(owner);
	});
	const auto& table = st->session.Table();
	CHECK(table.registerEvent(st->driver, "drain.block", &st->blockEvent) == OL_OK);
	CHECK(table.registerEvent(st->driver, "drain.fault", &st->faultEvent) == OL_OK);
	ol_subscription sb {}, sf {}, sw {};
	CHECK(table.subscribe(st->p, st->blockEvent, OL_THREAD_ANY, 0, DrainBlockCallback, st, &sb) == OL_OK);
	FaultRaceCall faulting {nullptr, nullptr};
	CHECK(table.subscribe(st->p, st->faultEvent, OL_THREAD_ANY, 0, FaultRaceCallback, &faulting, &sf) == OL_OK);
	CHECK(table.subscribe(st->watcher, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, CountWithdrawn, &st->withdrawn, &sw) ==
	      OL_OK);
	static const int kTable = 0;
	ol_service service {};
	CHECK(table.publishService(st->p, "drain.svc", 1, &kTable, &service) == OL_OK);

	std::thread blocker([st] { st->session.Table().emitEvent(st->driver, st->blockEvent, nullptr, 0); });
	{
		std::unique_lock lock(st->mutex);
		st->changed.wait(lock, [&] { return st->inCallback; });
	}
	std::thread firer([st] {
		st->session.Table().emitEvent(st->driver, st->faultEvent, nullptr, 0);
		st->firingDone = true;
	});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!st->firingDone.load() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	// The firing returned while the blocked callback is still running: nothing waited for it.
	const bool finished = st->firingDone.load();
	CHECK(finished);
	if (!finished) {
		{
			std::lock_guard lock(st->mutex);
			st->release = true;
		}
		st->changed.notify_all();
		blocker.detach();
		firer.detach();
		return;
	}
	CHECK(st->session.IsClosed(st->p));
	// Skipped, not finished: the plugin is still pending and its service is not withdrawn.
	st->session.SweepDetached();
	CHECK(st->session.DetachedCount() == 1);
	CHECK(st->withdrawn.load() == 0);
	{
		std::lock_guard lock(st->mutex);
		st->release = true;
	}
	st->changed.notify_all();
	blocker.join();
	firer.join();
	// The blocked callback's own firing ended with a sweep, which finished the plugin.
	CHECK(st->session.DetachedCount() == 0);
	CHECK(st->withdrawn.load() == 1);
	delete st;
}

// Reviewer probe C. Plugin Q's worker holds Q's own mutex and calls emitEvent (nobody listens). Plugin P is detached
// and one of its callbacks is still running on T2, where it needs Q's mutex. The sweep that ends Q's emit runs on the
// worker, so it must skip P instead of waiting for T2's callback.
struct SweepProbe {
	openloader::api::OlSession session;
	ol_plugin p {920}, r {921}, q {922}, driver {923};
	uint32_t evFault = 0, evSlow = 0, evQ = 0;
	std::mutex qMutex;
	std::atomic<bool> detached {false}, slowIn {false}, wDone {false}, wReturned {false}, t2Done {false};
};

void SweepProbeWait(const std::atomic<bool>& flag, int ms) {
	const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
	while (!flag.load() && std::chrono::steady_clock::now() < end) std::this_thread::yield();
}

void OL_CALL SweepProbeFault(const ol_event*, void*) OL_NOEXCEPT {
	t_callbackFaulted = true;
}

// R runs after P on T1 and keeps T1 inside its firing, so T1 is not the thread that sweeps.
void OL_CALL SweepProbeHold(const ol_event*, void* user) OL_NOEXCEPT {
	SweepProbeWait(static_cast<SweepProbe*>(user)->wDone, 5000);
}

// P's other callback, already running on T2 when P is detached: it calls into Q, which takes Q's lock.
void OL_CALL SweepProbeSlow(const ol_event*, void* user) OL_NOEXCEPT {
	auto* probe = static_cast<SweepProbe*>(user);
	probe->slowIn = true;
	SweepProbeWait(probe->detached, 5000);
	std::lock_guard lock(probe->qMutex);
}

void TestSweepDoesNotBlockInAnotherPluginsCall() {
	using namespace openloader::api;
	// Leaked on a failure: the stuck threads must not outlive what they use.
	auto* probe = new SweepProbe();
	probe->session.Events().SetCallbackGuard(&FaultRaceGuard, [probe](ol_plugin owner, uint32_t, const FaultCapture&) {
		probe->session.DetachPlugin(owner);  // what Core::HandleOpenEventFault does outside gameplay
		probe->detached = true;
	});
	const auto& table = probe->session.Table();
	CHECK(table.registerEvent(probe->driver, "sweep.fault", &probe->evFault) == OL_OK);
	CHECK(table.registerEvent(probe->driver, "sweep.slow", &probe->evSlow) == OL_OK);
	CHECK(table.registerEvent(probe->driver, "sweep.q", &probe->evQ) == OL_OK);
	ol_subscription s1 {}, s2 {}, s3 {};
	CHECK(table.subscribe(probe->p, probe->evFault, OL_THREAD_ANY, 0, SweepProbeFault, probe, &s1) == OL_OK);
	CHECK(table.subscribe(probe->r, probe->evFault, OL_THREAD_ANY, 1, SweepProbeHold, probe, &s2) == OL_OK);
	CHECK(table.subscribe(probe->p, probe->evSlow, OL_THREAD_ANY, 0, SweepProbeSlow, probe, &s3) == OL_OK);

	std::thread t2([probe] {
		probe->session.Table().emitEvent(probe->driver, probe->evSlow, nullptr, 0);
		probe->t2Done = true;
	});
	SweepProbeWait(probe->slowIn, 5000);
	std::thread w([probe] {
		std::lock_guard lock(probe->qMutex);  // Q's worker holds its own lock while it emits
		SweepProbeWait(probe->detached, 5000);
		probe->session.Table().emitEvent(probe->q, probe->evQ, nullptr, 0);  // no listener; the sweep ends this firing
		probe->wReturned = true;
		probe->wDone = true;
	});
	std::thread t1([probe] { probe->session.Table().emitEvent(probe->driver, probe->evFault, nullptr, 0); });
	// Watchdog: a sweep that waited for P's callback on T2 would never return.
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!probe->wReturned.load() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	const bool returned = probe->wReturned.load();
	CHECK(returned);
	if (!returned) {
		t1.detach();
		t2.detach();
		w.detach();
		return;
	}
	t1.join();
	t2.join();
	w.join();
	// P was skipped by that sweep and is finished by the one that ends T2's own firing (or the teardown).
	CHECK(probe->session.DrainDetached(5000));
	CHECK(probe->session.DetachedCount() == 0);
	delete probe;
}

// A detached plugin whose service is still leased is skipped, then finished once the lease is released.
void TestSweepSkipsLeasedServiceThenFinishes() {
	using namespace openloader::api;
	OlSession session;
	const auto& table = session.Table();
	ol_plugin p {930}, consumer {931};
	static const int kTable = 0;
	ol_service service {};
	CHECK(table.publishService(p, "leased.svc", 1, &kTable, &service) == OL_OK);
	ol_lease lease {};
	const void* out = nullptr;
	CHECK(table.acquireService(consumer, "leased.svc", 1, &lease, &out) == OL_OK);
	session.DetachPlugin(p);
	session.SweepDetached();
	CHECK(session.DetachedCount() == 1);
	CHECK(table.releaseService(consumer, lease) == OL_OK);
	session.SweepDetached();
	CHECK(session.DetachedCount() == 0);
	CHECK(table.acquireService(consumer, "leased.svc", 1, &lease, &out) != OL_OK);
}

// Teardown finishes every detached plugin: with nothing busy nothing is left, and one whose callback never returns
// costs only the time limit.
struct ReclaimState {
	openloader::api::OlSession session;
	ol_plugin p {940}, other {941}, consumer {942}, watcher {943};
	std::atomic<int> withdrawn {0};
	ol_result acquiredWhileRunning = OL_OK;
	std::atomic<bool> inCommand {false}, release {false};
	std::thread running;
};

// Detaches its own plugin, as a fault in an event the command emitted would, and is still running.
ol_result OL_CALL DetachSelfCommand(const char*, const ol_console_output*, void* userData) OL_NOEXCEPT {
	auto* st = static_cast<ReclaimState*>(userData);
	st->session.DetachPlugin(st->p);
	st->session.SweepDetached();
	ol_lease lease {};
	const void* out = nullptr;
	st->acquiredWhileRunning = st->session.Table().acquireService(st->consumer, "reclaim.svc", 1, &lease, &out);
	return OL_OK;
}

ol_result OL_CALL BlockingCommand(const char*, const ol_console_output*, void* userData) OL_NOEXCEPT {
	auto* st = static_cast<ReclaimState*>(userData);
	st->inCommand = true;
	while (!st->release) std::this_thread::yield();
	return OL_OK;
}

// Ends the blocking command in the middle of the sweep that is withdrawing another plugin's service.
void OL_CALL FinishCommandDuringSweep(const ol_event*, void* userData) OL_NOEXCEPT {
	auto* st = static_cast<ReclaimState*>(userData);
	st->release = true;
	if (st->running.joinable()) st->running.join();
}

void TestDetachedPluginIsReclaimedWhenCallsEnd() {
	using namespace openloader::api;
	static const int kTable = 0;
	const auto command = [](const char* name, ol_command_fn handler, void* userData) {
		ol_command_desc desc {};
		desc.structSize = sizeof(desc);
		desc.name = name;
		desc.handler = handler;
		desc.userData = userData;
		return desc;
	};
	char output[16];
	size_t length = 0;
	// The end of a command sweeps again.
	{
		ReclaimState st;
		const auto& table = st.session.Table();
		ol_service service {};
		ol_command handle {};
		ol_subscription sub {};
		CHECK(table.subscribe(st.watcher, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, CountWithdrawn, &st.withdrawn, &sub) ==
		      OL_OK);
		CHECK(table.publishService(st.p, "reclaim.svc", 1, &kTable, &service) == OL_OK);
		const ol_command_desc desc = command("reclaim.self", DetachSelfCommand, &st);
		CHECK(table.registerCommand(st.p, &desc, &handle) == OL_OK);
		CHECK(table.runCommand(st.consumer, "reclaim.self", output, sizeof(output), &length) == OL_OK);
		// A stopped provider grants nothing, even before it is reclaimed.
		CHECK(st.acquiredWhileRunning == OL_ERR_NOT_FOUND);
		CHECK(st.session.DetachedCount() == 0);
		CHECK(st.withdrawn.load() == 1);
	}
	// So does the release of the last lease on its service.
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin p {944}, consumer {945};
		ol_service service {};
		ol_lease lease {};
		const void* out = nullptr;
		CHECK(table.publishService(p, "released.svc", 1, &kTable, &service) == OL_OK);
		CHECK(table.acquireService(consumer, "released.svc", 1, &lease, &out) == OL_OK);
		session.DetachPlugin(p);
		session.SweepDetached();
		CHECK(session.DetachedCount() == 1);
		CHECK(table.releaseService(consumer, lease) == OL_OK);
		CHECK(session.DetachedCount() == 0);
	}
	// A command that ends while a sweep is running is not missed by it.
	{
		ReclaimState st;
		const auto& table = st.session.Table();
		ol_service service {};
		ol_command handle {};
		ol_subscription sub {};
		ol_lease lease {};
		const void* out = nullptr;
		const ol_command_desc desc = command("reclaim.block", BlockingCommand, &st);
		CHECK(table.registerCommand(st.p, &desc, &handle) == OL_OK);
		CHECK(table.publishService(st.other, "other.svc", 1, &kTable, &service) == OL_OK);
		CHECK(table.acquireService(st.consumer, "other.svc", 1, &lease, &out) == OL_OK);
		CHECK(table.subscribe(st.watcher, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, FinishCommandDuringSweep, &st, &sub) ==
		      OL_OK);
		st.running = std::thread([&] {
			char buffer[16];
			size_t written = 0;
			(void)st.session.Table().runCommand(st.consumer, "reclaim.block", buffer, sizeof(buffer), &written);
		});
		while (!st.inCommand) std::this_thread::yield();
		st.session.DetachPlugin(st.p);
		st.session.DetachPlugin(st.other);
		st.session.SweepDetached();
		// Only the leased provider is left.
		CHECK(st.session.DetachedCount() == 1);
		if (st.running.joinable()) {
			st.release = true;
			st.running.join();
		}
	}
}

void TestTeardownFinalizesDetachedPlugins() {
	using namespace openloader::api;
	static const int kTable = 0;
	std::atomic<int> withdrawn {0};
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin watcher {940}, a {941}, b {942};
		ol_subscription sw {};
		CHECK(table.subscribe(watcher, OL_EVENT_SERVICE_WITHDRAWN, OL_THREAD_ANY, 0, CountWithdrawn, &withdrawn, &sw) == OL_OK);
		ol_service sa {}, sb {};
		CHECK(table.publishService(a, "teardown.a", 1, &kTable, &sa) == OL_OK);
		CHECK(table.publishService(b, "teardown.b", 1, &kTable, &sb) == OL_OK);
		session.DetachPlugin(a);
		session.DetachPlugin(b);
		CHECK(session.DetachedCount() == 2);
		// Destroyed here with both still detached: ~OlSession drains them.
	}
	CHECK(withdrawn.load() == 2);

	// A callback that never returns: the drain gives up at its limit instead of hanging.
	auto* st = new DrainState();
	const auto& table = st->session.Table();
	CHECK(table.registerEvent(st->driver, "teardown.block", &st->blockEvent) == OL_OK);
	ol_subscription sb {};
	CHECK(table.subscribe(st->p, st->blockEvent, OL_THREAD_ANY, 0, DrainBlockCallback, st, &sb) == OL_OK);
	std::thread blocker([st] { st->session.Table().emitEvent(st->driver, st->blockEvent, nullptr, 0); });
	{
		std::unique_lock lock(st->mutex);
		st->changed.wait(lock, [&] { return st->inCallback; });
	}
	st->session.DetachPlugin(st->p);
	const auto start = std::chrono::steady_clock::now();
	const bool drained = st->session.DrainDetached(100);
	const auto elapsed = std::chrono::steady_clock::now() - start;
	CHECK(!drained);
	CHECK(elapsed >= std::chrono::milliseconds(90));
	CHECK(elapsed < std::chrono::seconds(5));
	CHECK(st->session.DetachedCount() == 0);
	{
		std::lock_guard lock(st->mutex);
		st->release = true;
	}
	st->changed.notify_all();
	blocker.join();
	delete st;
}

// An emit is not delivered once its source plugin is closed: not by a call that passed the API's early check before
// the teardown, and not to the callbacks that come after the source was closed in the middle of its own firing.
void TestEmitAfterSourceClosed() {
	using namespace openloader::api;

	// emitEvent parked between its closed check and the delivery while the emitter is torn down completely.
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin emitter {800};
		ol_plugin listener {801};
		uint32_t id = 0;
		CHECK(table.registerEvent(listener, "probe.emit", &id) == OL_OK);
		EventCapture cap {};
		ol_subscription sub {};
		CHECK(table.subscribe(listener, id, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);
		int payload = 7;
		const ol_result r = RaceRegistrationAgainstTeardown(session, emitter, [&] {
			return table.emitEvent(emitter, id, &payload, sizeof(payload));
		});
		CHECK(r == OL_ERR_STALE_HANDLE);
		CHECK(cap.callCount == 0);
	}
	// The source is closed by the first callback of its own firing (what a fault handler does): the second does not run.
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin emitter {802};
		ol_plugin first {803};
		ol_plugin second {804};
		uint32_t id = 0;
		CHECK(table.registerEvent(emitter, "probe.mid", &id) == OL_OK);
		struct Ctx {
			OlSession* session;
			ol_plugin emitter;
			int calls;
		} ctx {&session, emitter, 0};
		EventCapture cap {};
		ol_subscription s1 {}, s2 {};
		CHECK(table.subscribe(first, id, OL_THREAD_ANY, 0, [](const ol_event*, void* user) OL_NOEXCEPT {
			auto* c = static_cast<Ctx*>(user);
			c->calls++;
			c->session->ClosePlugin(c->emitter);
		}, &ctx, &s1) == OL_OK);
		CHECK(table.subscribe(second, id, OL_THREAD_ANY, 1, TestEventCallback, &cap, &s2) == OL_OK);
		CHECK(table.emitEvent(emitter, id, nullptr, 0) == OL_OK);
		CHECK(ctx.calls == 1);
		CHECK(cap.callCount == 0);
		CHECK(table.emitEvent(emitter, id, nullptr, 0) == OL_ERR_STALE_HANDLE);
	}
	// An open emitter still delivers, and so do host events (source 0) while plugins are closed.
	{
		OlSession session;
		const auto& table = session.Table();
		ol_plugin emitter {805};
		ol_plugin listener {806};
		uint32_t id = 0;
		CHECK(table.registerEvent(listener, "probe.open", &id) == OL_OK);
		EventCapture cap {};
		ol_subscription sub {};
		CHECK(table.subscribe(listener, id, OL_THREAD_ANY, 0, TestEventCallback, &cap, &sub) == OL_OK);
		session.ClosePlugin(ol_plugin {899});
		CHECK(table.emitEvent(emitter, id, nullptr, 0) == OL_OK);
		CHECK(cap.callCount == 1);
		EventCapture ready {};
		ol_subscription rsub {};
		CHECK(table.subscribe(listener, OL_EVENT_READY, OL_THREAD_ANY, 0, TestEventCallback, &ready, &rsub) == OL_OK);
		session.Events().FireReady();
		CHECK(ready.callCount == 1);
	}
}

} // namespace

int main(int argc, char** argv) {
	const char* filter = argc > 1 ? argv[1] : nullptr;

	auto run = [&](const char* name, void (*fn)()) {
		if (filter == nullptr || std::strcmp(filter, name) == 0) {
			std::fprintf(stderr, "--- %s ---\n", name);
			fn();
		}
	};

	run("detail_store", TestDetailStore);
	run("event_dispatch", TestEventDispatch);
	run("event_callback_guard", TestEventCallbackGuard);
	run("event_fire_to", TestEventFireTo);
	run("service_leases", TestServiceLeases);
	run("ol_session", TestOlSession);
	run("console_commands", TestConsoleCommands);
	run("plugin_registry", TestPluginRegistry);
	run("fault_before_record_stands", TestFaultBeforeRecordStands);
	run("config_change_event", TestConfigChangeEvent);
	run("plugin_record_stride", TestPluginRecordStride);
	run("service_lease_reentrancy", TestServiceLeaseReentrancy);
	run("service_lease_remove_plugin", TestServiceLeaseRemovePlugin);
	run("unsubscribe_in_flight", TestUnsubscribeInFlight);
	run("config_set_throws", TestConfigSetThrows);
	run("stop_callbacks_before_unload", TestStopCallbacksBeforeUnload);
	run("one_shot_callback_drained", TestOneShotCallbackDrained);
	run("command_handlers_drained", TestCommandHandlersDrained);
	run("leases_drained_before_unload", TestLeasesDrainedBeforeUnload);
	run("registration_races_teardown", TestRegistrationRacesTeardown);
	run("registries_refuse_closed_plugin", TestRegistriesRefuseClosedPlugin);
	run("emit_after_source_closed", TestEmitAfterSourceClosed);
	run("concurrent_faults_do_not_deadlock", TestConcurrentFaultsDoNotDeadlock);
	run("detached_plugin_is_drained", TestDetachedPluginIsDrainedAfterTheCallbacks);
	run("sweep_does_not_block_in_plugin_call", TestSweepDoesNotBlockInAnotherPluginsCall);
	run("sweep_skips_leased_service_then_finishes", TestSweepSkipsLeasedServiceThenFinishes);
	run("detached_plugin_reclaimed_when_calls_end", TestDetachedPluginIsReclaimedWhenCallsEnd);
	run("teardown_finalizes_detached_plugins", TestTeardownFinalizesDetachedPlugins);

	std::fprintf(stderr, "\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail > 0 ? 1 : 0;
}
