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
#include <shared_mutex>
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

	// A handle already set to FAULTED (see SetPluginState) is added as FAULTED, whatever state the record carries.
	void AddPlugin(const OlPluginRecord& record);
	// Sets the state of the record with this handle. Setting FAULTED is remembered even when there is no record yet:
	// the record that is added later takes it. Other states are a no-op without a record.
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
	// Closes, quiesces and removes what the plugin registered. A plugin still leased from keeps its services and
	// leases. Waits for the plugin's callbacks still running on other threads and for service leases to drain, so
	// never call it from inside a plugin callback (see DetachPlugin).
	void RemovePlugin(ol_plugin self, uint32_t leaseTimeoutMs = ServiceLeaseRegistry::kDefaultDrainTimeoutMs);

	// What a fault handler does instead of RemovePlugin: closes the plugin and drops its subscriptions and commands
	// without waiting for anything, then leaves the rest (waiting out callbacks, withdrawing services, draining
	// leases) to SweepDetached. Safe on a thread that is inside event callbacks: two plugins faulting on two threads,
	// each waiting for the other's callback, would otherwise never return.
	void DetachPlugin(ol_plugin self);
	// Finishes the DetachPlugin calls that can be finished right now, and never waits: a detached plugin with a
	// callback still running on any thread, or a lease still held on one of its services, is skipped and stays
	// pending for a later sweep. Runs by itself when a thread's outermost event firing returns (the dispatcher's idle
	// hook), when a detached plugin's last command or a lease on its service ends (NotifyDrained) - often inside
	// another plugin's API call, holding that plugin's locks, so it must not block - and the host runs it at plugin
	// unload. A sweep that starts while another is running returns at once.
	void SweepDetached();
	// Sweeps until every detached plugin is finished, for at most timeoutMs (session teardown; also runs from the
	// destructor). Returns true when none is left. What remains at the limit has its leases revoked and its commands
	// and details removed; callbacks that are still running cannot be waited for any longer.
	bool DrainDetached(uint32_t timeoutMs);
	// Something a detached plugin was waiting for ended (a call into it, or a lease on its service): sweeps again,
	// and a sweep already running goes round once more instead of missing it. Never waits.
	void NotifyDrained();
	// How many detached plugins a sweep has not finished yet.
	[[nodiscard]] size_t DetachedCount() const;

	// A closed handle belongs to a plugin that was stopped after a fault, or that is being torn down: the calls
	// that register something, emit or start work refuse it with OL_ERR_STALE_HANDLE. Handles are never reused, so
	// a close is permanent.
	//
	// Every registry refuses a closed handle at the moment it inserts, under the lock the insert takes, so the
	// check and the insert cannot be separated by a close. When this returns, no registration of the plugin is in
	// flight (the ones that run through a host hook have finished) and none can start: a RemovePlugin that follows
	// sweeps everything the plugin ever registered. Host hooks (onPostTask, onStartWorker) must not call this or run
	// plugin code.
	void ClosePlugin(ol_plugin self);
	[[nodiscard]] bool IsClosed(ol_plugin self) const;

	// A host service that calls into plugins, next to events and commands, connects here before plugins load.
	// onClosePlugin: start no further call into this plugin, without waiting (any thread, inside callbacks too).
	// onPluginIdle: none of those calls is running; call NotifyDrained when the last one of a closed plugin returns.
	std::function<void(ol_plugin)> onClosePlugin;
	std::function<bool(ol_plugin)> onPluginIdle;

	// Test seam: called, with the handle, after a registering API call passed its first closed check and before the
	// call inserts anything. Lets a test run a teardown inside that window.
	std::function<void(ol_plugin)> afterRegistrationCheck;
	// Held shared around a host hook that registers work (postTask, startWorker); ClosePlugin takes it exclusively
	// once, so it returns only after those calls are done.
	[[nodiscard]] std::shared_mutex& WorkGate() noexcept { return workGate_; }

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
	// One non-waiting attempt to finish a detached plugin; false while it still has a callback running or a lease out.
	bool TryFinishPlugin(ol_plugin self);
	void SweepOnce() noexcept;
	void DropPluginRemnants(ol_plugin self);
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
	std::unordered_set<uint64_t> faultedPlugins_;
	std::vector<uint64_t> detachedPlugins_;
	std::atomic<bool> hasDetached_ {false};
	std::atomic<bool> sweeping_ {false};
	std::atomic<bool> sweepAgain_ {false};
	std::unordered_set<uint64_t> closed_;
	std::shared_mutex workGate_;
	uint64_t nextCommandHandle_ = 1;
};

} // namespace openloader::api
