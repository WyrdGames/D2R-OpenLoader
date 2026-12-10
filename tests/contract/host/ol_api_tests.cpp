// Open API v1 contract tests: detail store, event dispatch, service leases,
// console commands, capability bits and the ol_core_api dispatch table.
// Compilable with g++ C++20 on Linux for the platform-neutral logic.

#include <openloader/api/detail_store.h>
#include <openloader/api/event_dispatch.h>
#include <openloader/api/service_lease.h>
#include <openloader/api/ol_dispatch.h>

#include <atomic>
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
bool FaultingGuard(ol_event_fn callback, const ol_event* event, void* userData) noexcept {
	callback(event, userData);
	return static_cast<EventCapture*>(userData)->sequence != 0xfa;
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
	events.SetCallbackGuard(&FaultingGuard, [&](ol_plugin owner, uint32_t eventId) { faults.emplace_back(owner.value, eventId); });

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

	// The faulted subscription is gone; the other one still delivers.
	events.FireAllLoaded(2, 0);
	CHECK(badCap.callCount == 1);
	CHECK(goodCap.callCount == 2);
	CHECK(events.Unsubscribe(bad, badSub) == OL_ERR_NOT_FOUND);
	CHECK(events.Unsubscribe(good, goodSub) == OL_OK);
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
	run("service_leases", TestServiceLeases);
	run("ol_session", TestOlSession);
	run("console_commands", TestConsoleCommands);
	run("plugin_registry", TestPluginRegistry);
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

	std::fprintf(stderr, "\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail > 0 ? 1 : 0;
}
