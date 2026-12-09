// Open API v1 contract tests: detail store, event dispatch, service leases,
// console commands, capability bits and the ol_core_api dispatch table.
// Compilable with g++ C++20 on Linux for the platform-neutral logic.

#include <openloader/api/detail_store.h>
#include <openloader/api/event_dispatch.h>
#include <openloader/api/service_lease.h>
#include <openloader/api/ol_dispatch.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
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
	count = 0;
	CHECK(table.enumPlugins(p1, records, 4, &count) == OL_OK);
	CHECK(count == 2);
	CHECK(std::strcmp(records[0].id, "test.plugin") == 0);
	CHECK(records[0].state == OL_PLUGIN_STATE_LOADED);
	CHECK(std::strcmp(records[1].id, "other.plugin") == 0);
	CHECK(records[1].state == OL_PLUGIN_STATE_SKIPPED);

	ol_plugin_record found {};
	CHECK(table.findPlugin(p1, "test.plugin", &found) == OL_OK);
	CHECK(std::strcmp(found.id, "test.plugin") == 0);
	CHECK(found.kind == OL_PLUGIN_KIND_OPEN);

	CHECK(table.findPlugin(p1, "nonexistent", &found) == OL_ERR_NOT_FOUND);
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
	run("service_leases", TestServiceLeases);
	run("ol_session", TestOlSession);
	run("console_commands", TestConsoleCommands);
	run("plugin_registry", TestPluginRegistry);
	run("config_change_event", TestConfigChangeEvent);

	std::fprintf(stderr, "\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail > 0 ? 1 : 0;
}
