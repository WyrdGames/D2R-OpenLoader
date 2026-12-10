#pragma once

#include <openloader/api.h>
#include <openloader/api/detail_store.h>
#include <openloader/api/event_dispatch.h>
#include <openloader/api/service_lease.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openloader::api {

struct OlPluginRecord {
	ol_plugin handle;
	std::string id;
	std::string name;
	std::string version;
	uint32_t state;
	uint32_t kind;
	uint32_t loadIndex;
	uint32_t faultCount;
	ol_result reason;
};

struct OlConsoleCommand {
	ol_command handle;
	ol_plugin owner;
	ol_command_desc desc;
	std::string name;
	std::string help;
};

class OlSession {
public:
	OlSession();
	~OlSession();

	[[nodiscard]] const ol_core_api& Table() const noexcept { return table_; }

	DetailStore& Details() noexcept { return details_; }
	EventDispatch& Events() noexcept { return events_; }
	ServiceLeaseRegistry& Leases() noexcept { return leases_; }

	void SetPhase(uint32_t phase) noexcept {
		phase_ = phase;
		if (onPhaseChanged) onPhaseChanged(phase);
	}
	[[nodiscard]] uint32_t Phase() const noexcept { return phase_; }
	void SetCapabilities(uint64_t caps) noexcept { caps_ = caps; }
	void AddCapability(uint64_t cap) noexcept { caps_ |= cap; }
	[[nodiscard]] uint64_t Capabilities() const noexcept { return caps_; }

	void SetImageIdentity(const ol_image_identity& id) noexcept { image_ = id; }
	[[nodiscard]] const ol_image_identity& ImageIdentity() const noexcept { return image_; }

	void AddPlugin(const OlPluginRecord& record);
	// Sets the state of the record with this handle; no-op when there is none.
	void SetPluginState(ol_plugin handle, uint32_t state);
	[[nodiscard]] std::vector<OlPluginRecord> Plugins() const;
	// Returns a copy: the registry may change as soon as the lock is dropped.
	[[nodiscard]] std::optional<OlPluginRecord> FindPlugin(const char* id) const;

	ol_result RegisterCommand(ol_plugin self, const ol_command_desc* desc, ol_command* outCmd);
	ol_result UnregisterCommand(ol_plugin self, ol_command cmd);
	ol_result RunCommand(ol_plugin self, const char* line, char* outputBuffer,
	                     size_t capacity, size_t* outLength);

	// Call before the unload export; false (for good) means a service is still leased, so do not run or unmap it.
	[[nodiscard]] bool QuiescePlugin(ol_plugin self, uint32_t leaseTimeoutMs = ServiceLeaseRegistry::kDefaultDrainTimeoutMs);
	// Quiesces and removes what the plugin registered. A plugin still leased from keeps its services and leases.
	void RemovePlugin(ol_plugin self, uint32_t leaseTimeoutMs = ServiceLeaseRegistry::kDefaultDrainTimeoutMs);

	using LogFn = std::function<void(ol_plugin, int32_t, const char*)>;
	using PathFn = std::function<ol_result(ol_plugin, uint32_t, char*, size_t, size_t*)>;
	using ThreadFn = std::function<uint32_t(ol_plugin)>;
	using PostTaskFn = std::function<ol_result(ol_plugin, uint32_t, ol_task_fn, void*)>;
	using WorkerStartFn = std::function<ol_result(ol_plugin, const ol_worker_desc*, ol_worker*)>;
	using WorkerStopFn = std::function<ol_result(ol_plugin, ol_worker, uint32_t)>;
	using WorkerWaitFn = std::function<ol_result(ol_plugin, ol_worker, uint32_t)>;
	using ConfigGetBoolFn = std::function<ol_result(ol_plugin, uint32_t, const char*, int32_t*)>;
	using ConfigGetIntFn = std::function<ol_result(ol_plugin, uint32_t, const char*, int64_t*)>;
	using ConfigGetFloatFn = std::function<ol_result(ol_plugin, uint32_t, const char*, double*)>;
	using ConfigGetStringFn = std::function<ol_result(ol_plugin, uint32_t, const char*, char*, size_t, size_t*)>;
	using ConfigSetBoolFn = std::function<ol_result(ol_plugin, const char*, int32_t)>;
	using ConfigSetIntFn = std::function<ol_result(ol_plugin, const char*, int64_t)>;
	using ConfigSetFloatFn = std::function<ol_result(ol_plugin, const char*, double)>;
	using ConfigSetStringFn = std::function<ol_result(ol_plugin, const char*, const char*)>;
	using VfsReadFn = std::function<ol_result(ol_plugin, const char*, void*, size_t, size_t*)>;
	using QueryServiceFn = std::function<ol_result(ol_plugin, uint32_t, uint32_t, const void**)>;

	LogFn onLog;
	PathFn onGetPath;
	ThreadFn onCurrentThread;
	PostTaskFn onPostTask;
	WorkerStartFn onStartWorker;
	WorkerStopFn onStopWorker;
	WorkerWaitFn onWaitForStop;
	ConfigGetBoolFn onConfigGetBool;
	ConfigGetIntFn onConfigGetInt;
	ConfigGetFloatFn onConfigGetFloat;
	ConfigGetStringFn onConfigGetString;
	ConfigSetBoolFn onConfigSetBool;
	ConfigSetIntFn onConfigSetInt;
	ConfigSetFloatFn onConfigSetFloat;
	ConfigSetStringFn onConfigSetString;
	VfsReadFn onVfsRead;
	QueryServiceFn onQueryService;
	// Told of every SetPhase, for services that follow the session phase.
	std::function<void(uint32_t)> onPhaseChanged;

	static OlSession* Active() noexcept;

private:
	void BuildTable();

	ol_core_api table_ {};
	DetailStore details_;
	EventDispatch events_;
	ServiceLeaseRegistry leases_;
	std::atomic<uint32_t> phase_ {OL_PHASE_ATTACH};
	uint64_t caps_ = 0;
	ol_image_identity image_ {};

	mutable std::mutex mutex_;
	std::vector<OlPluginRecord> plugins_;
	std::vector<OlConsoleCommand> commands_;
	PluginCallGate commandCalls_;
	// Plugins found still leased from: their unload never ran, so what they hold stays held.
	std::unordered_set<uint64_t> retained_;
	uint64_t nextCommandHandle_ = 1;
};

} // namespace openloader::api
