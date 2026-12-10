#include <openloader/api/ol_dispatch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <new>
#include <thread>

namespace openloader::api {

namespace {

std::atomic<OlSession*> g_activeSession {nullptr};

OlSession* S() noexcept { return g_activeSession.load(); }

void RecordDetail(ol_plugin self, ol_result code, uint32_t svc, const char* text) {
	if (auto* s = S()) s->Details().Record(self, code, svc, text);
}

ol_result Fail(ol_plugin self, ol_result code, uint32_t svc, const char* text) {
	RecordDetail(self, code, svc, text);
	return code;
}

// A plugin stopped after a fault gets nothing new: no subscriptions, events, services, commands or work.
// This is the early check; each registry checks again under its own lock at insert time, which is the one that counts.
bool Refused(OlSession* s, ol_plugin self) {
	if (s->IsClosed(self)) return true;
	if (s->afterRegistrationCheck) s->afterRegistrationCheck(self);
	return false;
}

// Writes one output record under the structSize convention: zero-fill callerSize bytes,
// copy the fields that fit, store the bytes written back into structSize.
void WriteRecord(const OlPluginRecord& src, void* dst, uint32_t callerSize) {
	ol_plugin_record rec {};
	rec.state = src.state;
	rec.handle = src.handle;
	rec.kind = src.kind;
	rec.loadIndex = src.loadIndex;
	rec.faultCount = src.faultCount;
	rec.reason = src.reason;
	std::strncpy(rec.id, src.id.c_str(), sizeof(rec.id) - 1);
	std::strncpy(rec.name, src.name.c_str(), sizeof(rec.name) - 1);
	std::strncpy(rec.version, src.version.c_str(), sizeof(rec.version) - 1);
	const uint32_t writeSize = std::min(callerSize, static_cast<uint32_t>(sizeof(ol_plugin_record)));
	rec.structSize = writeSize;
	std::memset(dst, 0, callerSize);
	std::memcpy(dst, &rec, writeSize);
}

// --- ol_core_api function implementations ---

ol_result OL_CALL Api_getLastDetail(ol_plugin self, ol_detail* out) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	return s->Details().GetLast(self, out);
}

ol_result OL_CALL Api_getCapabilities(ol_plugin self, uint64_t* outCaps) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (outCaps == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "outCaps is null");
	*outCaps = s->Capabilities();
	return OL_OK;
}

ol_result OL_CALL Api_getPhase(ol_plugin self, uint32_t* outPhase) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (outPhase == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "outPhase is null");
	*outPhase = s->Phase();
	return OL_OK;
}

ol_result OL_CALL Api_getImageIdentity(ol_plugin self, ol_image_identity* out) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (out == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "out is null");
	const uint32_t callerSize = out->structSize;
	if (callerSize < sizeof(uint32_t)) return Fail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_CORE, "structSize too small");
	const auto& src = s->ImageIdentity();
	const uint32_t writeSize = std::min(callerSize, static_cast<uint32_t>(sizeof(ol_image_identity)));
	std::memset(out, 0, callerSize);
	std::memcpy(out, &src, writeSize);
	out->structSize = writeSize;
	return OL_OK;
}

ol_result OL_CALL Api_getPath(ol_plugin self, uint32_t kind, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (s->onGetPath) return s->onGetPath(self, kind, buffer, capacity, outLength);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "getPath not available");
}

void OL_CALL Api_log(ol_plugin self, int32_t level, const char* text) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr || text == nullptr) return;
	if (s->onLog) s->onLog(self, level, text);
}

ol_result OL_CALL Api_queryService(ol_plugin self, uint32_t serviceId, uint32_t minVersion, const void** outTable) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (outTable == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "outTable is null");
	*outTable = nullptr;
	if (s->onQueryService) {
		const ol_result r = s->onQueryService(self, serviceId, minVersion, outTable);
		if (OL_FAILED(r)) RecordDetail(self, r, serviceId, "queryService failed");
		return r;
	}
	return Fail(self, OL_ERR_UNSUPPORTED, serviceId, "no service table provider");
}

ol_result OL_CALL Api_publishService(ol_plugin self, const char* name, uint32_t version,
                                     const void* table, ol_service* outService) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	const ol_result r = s->Leases().Publish(self, name, version, table, outService);
	if (OL_FAILED(r)) RecordDetail(self, r, OL_SERVICE_CORE, "publishService failed");
	return r;
}

ol_result OL_CALL Api_unpublishService(ol_plugin self, ol_service service, uint32_t timeoutMs) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	const ol_result r = s->Leases().Unpublish(self, service, timeoutMs);
	if (OL_FAILED(r)) RecordDetail(self, r, OL_SERVICE_CORE, "unpublishService failed");
	return r;
}

ol_result OL_CALL Api_acquireService(ol_plugin self, const char* name, uint32_t minVersion,
                                     ol_lease* outLease, const void** outTable) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	const ol_result r = s->Leases().Acquire(self, name, minVersion, outLease, outTable);
	if (OL_FAILED(r)) RecordDetail(self, r, OL_SERVICE_CORE, "acquireService failed");
	return r;
}

ol_result OL_CALL Api_releaseService(ol_plugin self, ol_lease lease) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	return s->Leases().Release(self, lease);
}

ol_result OL_CALL Api_enumPlugins(ol_plugin self, ol_plugin_record* out, uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (outCount == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "outCount is null");
	// Arrays of structs: element 0's structSize is the stride for the whole array.
	uint32_t stride = 0;
	if (out != nullptr && capacity > 0) {
		stride = out->structSize;
		if (stride < sizeof(uint32_t)) return Fail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_CORE, "structSize too small");
	}
	try {
		const auto plugins = s->Plugins();
		*outCount = static_cast<uint32_t>(plugins.size());
		if (out != nullptr && capacity > 0) {
			const uint32_t writeCount = std::min(capacity, *outCount);
			auto* base = reinterpret_cast<unsigned char*>(out);
			for (uint32_t i = 0; i < writeCount; ++i) {
				WriteRecord(plugins[i], base + static_cast<size_t>(i) * stride, stride);
			}
		}
		return *outCount > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result OL_CALL Api_findPlugin(ol_plugin self, const char* id, ol_plugin_record* out) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (id == nullptr || out == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument");
	const uint32_t callerSize = out->structSize;
	if (callerSize < sizeof(uint32_t)) return Fail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_CORE, "structSize too small");
	try {
		const auto found = s->FindPlugin(id);
		if (!found) return Fail(self, OL_ERR_NOT_FOUND, OL_SERVICE_CORE, "plugin not found");
		WriteRecord(*found, out, callerSize);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result OL_CALL Api_subscribe(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
                                ol_event_fn callback, void* userData, ol_subscription* outSub) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	return s->Events().Subscribe(self, eventId, deliverOn, priority, callback, userData, outSub);
}

ol_result OL_CALL Api_unsubscribe(ol_plugin self, ol_subscription sub) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	return s->Events().Unsubscribe(self, sub);
}

ol_result OL_CALL Api_registerEvent(ol_plugin self, const char* name, uint32_t* outEventId) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	return s->Events().RegisterEvent(self, name, outEventId);
}

ol_result OL_CALL Api_emitEvent(ol_plugin self, uint32_t eventId, const void* data, uint32_t size) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	return s->Events().EmitEvent(self, eventId, data, size);
}

uint32_t OL_CALL Api_currentThread(ol_plugin self) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return 0;
	if (s->onCurrentThread) return s->onCurrentThread(self);
	return 0;
}

ol_result OL_CALL Api_postTask(ol_plugin self, uint32_t thread, ol_task_fn task, void* taskContext) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	if (task == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "task is null");
	if (s->onPostTask) {
		// The check that counts: made while ClosePlugin cannot complete, so a task queued here is queued before
		// the plugin's teardown sweeps the queue.
		std::shared_lock gate(s->WorkGate());
		if (s->IsClosed(self)) return OL_ERR_STALE_HANDLE;
		return s->onPostTask(self, thread, task, taskContext);
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "postTask not available");
}

ol_result OL_CALL Api_startWorker(ol_plugin self, const ol_worker_desc* desc, ol_worker* outWorker) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	if (desc == nullptr || outWorker == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument");
	if (desc->structSize < OL_WORKER_DESC_V1_SIZE) return Fail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_CORE, "worker desc too small");
	if (desc->run == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "worker run is null");
	if (s->onStartWorker) {
		std::shared_lock gate(s->WorkGate());
		if (s->IsClosed(self)) return OL_ERR_STALE_HANDLE;
		return s->onStartWorker(self, desc, outWorker);
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "startWorker not available");
}

ol_result OL_CALL Api_stopWorker(ol_plugin self, ol_worker worker, uint32_t timeoutMs) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (s->onStopWorker) return s->onStopWorker(self, worker, timeoutMs);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "stopWorker not available");
}

ol_result OL_CALL Api_waitForStop(ol_plugin self, ol_worker worker, uint32_t timeoutMs) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (s->onWaitForStop) return s->onWaitForStop(self, worker, timeoutMs);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "waitForStop not available");
}

ol_result OL_CALL Api_configGetBool(ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr || outValue == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument");
	if (s->onConfigGetBool) return s->onConfigGetBool(self, scope, key, outValue);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configGetBool not available");
}

ol_result OL_CALL Api_configGetInt(ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr || outValue == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument");
	if (s->onConfigGetInt) return s->onConfigGetInt(self, scope, key, outValue);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configGetInt not available");
}

ol_result OL_CALL Api_configGetFloat(ol_plugin self, uint32_t scope, const char* key, double* outValue) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr || outValue == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument");
	if (s->onConfigGetFloat) return s->onConfigGetFloat(self, scope, key, outValue);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configGetFloat not available");
}

ol_result OL_CALL Api_configGetString(ol_plugin self, uint32_t scope, const char* key, char* buffer,
                                      size_t capacity, size_t* outLength) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "key is null");
	if (s->onConfigGetString) return s->onConfigGetString(self, scope, key, buffer, capacity, outLength);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configGetString not available");
}

ol_result OL_CALL Api_configSetBool(ol_plugin self, const char* key, int32_t value) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "key is null");
	if (s->onConfigSetBool) {
		try {
			const ol_result r = s->onConfigSetBool(self, key, value);
			if (OL_SUCCEEDED(r)) s->Events().FireConfigChanged(OL_CONFIG_PLUGIN, key);
			return r;
		} catch (const std::bad_alloc&) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "out of memory");
		} catch (...) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "configSetBool threw");
		}
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configSetBool not available");
}

ol_result OL_CALL Api_configSetInt(ol_plugin self, const char* key, int64_t value) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "key is null");
	if (s->onConfigSetInt) {
		try {
			const ol_result r = s->onConfigSetInt(self, key, value);
			if (OL_SUCCEEDED(r)) s->Events().FireConfigChanged(OL_CONFIG_PLUGIN, key);
			return r;
		} catch (const std::bad_alloc&) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "out of memory");
		} catch (...) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "configSetInt threw");
		}
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configSetInt not available");
}

ol_result OL_CALL Api_configSetFloat(ol_plugin self, const char* key, double value) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "key is null");
	if (s->onConfigSetFloat) {
		try {
			const ol_result r = s->onConfigSetFloat(self, key, value);
			if (OL_SUCCEEDED(r)) s->Events().FireConfigChanged(OL_CONFIG_PLUGIN, key);
			return r;
		} catch (const std::bad_alloc&) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "out of memory");
		} catch (...) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "configSetFloat threw");
		}
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configSetFloat not available");
}

ol_result OL_CALL Api_configSetString(ol_plugin self, const char* key, const char* value) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (key == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "key is null");
	if (s->onConfigSetString) {
		try {
			const ol_result r = s->onConfigSetString(self, key, value);
			if (OL_SUCCEEDED(r)) s->Events().FireConfigChanged(OL_CONFIG_PLUGIN, key);
			return r;
		} catch (const std::bad_alloc&) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "out of memory");
		} catch (...) {
			return Fail(self, OL_ERR_INTERNAL, OL_SERVICE_CORE, "configSetString threw");
		}
	}
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "configSetString not available");
}

ol_result OL_CALL Api_vfsRead(ol_plugin self, const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (virtualPath == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "virtualPath is null");
	if (s->onVfsRead) return s->onVfsRead(self, virtualPath, buffer, capacity, outBytesRead);
	return Fail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "vfsRead not available");
}

ol_result OL_CALL Api_registerCommand(ol_plugin self, const ol_command_desc* desc, ol_command* outCommand) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	if (Refused(s, self)) return OL_ERR_STALE_HANDLE;
	return s->RegisterCommand(self, desc, outCommand);
}

ol_result OL_CALL Api_unregisterCommand(ol_plugin self, ol_command command) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	return s->UnregisterCommand(self, command);
}

ol_result OL_CALL Api_runCommand(ol_plugin self, const char* line, char* outputBuffer,
                                 size_t capacity, size_t* outLength) OL_NOEXCEPT {
	auto* s = S();
	if (s == nullptr) return OL_ERR_NOT_ATTACHED;
	return s->RunCommand(self, line, outputBuffer, capacity, outLength);
}

} // namespace

// --- OlSession implementation ---

OlSession::OlSession() : leases_(events_) {
	BuildTable();
	events_.SetIdleHook([this] { SweepDetached(); });
	// The idle hook above sweeps once the firing is over; this only keeps a running sweep from missing it.
	events_.SetDrainedHook([this] { sweepAgain_.store(true); });
	commandCalls_.OnClosedIdle([this] { NotifyDrained(); });
	leases_.SetDrainedHook([this] { NotifyDrained(); });
	OlSession* expected = nullptr;
	g_activeSession.compare_exchange_strong(expected, this);
}

OlSession::~OlSession() {
	// Time-limited: a plugin callback that never returns must not hang the teardown.
	(void)DrainDetached(2000);
	OlSession* expected = this;
	g_activeSession.compare_exchange_strong(expected, nullptr);
}

OlSession* OlSession::Active() noexcept {
	return g_activeSession.load();
}

void OlSession::BuildTable() {
	std::memset(&table_, 0, sizeof(table_));
	table_.structSize = OL_CORE_API_V1_SIZE;
	table_.version = OL_API_VERSION;
	table_.getLastDetail = Api_getLastDetail;
	table_.getCapabilities = Api_getCapabilities;
	table_.getPhase = Api_getPhase;
	table_.getImageIdentity = Api_getImageIdentity;
	table_.getPath = Api_getPath;
	table_.log = Api_log;
	table_.queryService = Api_queryService;
	table_.publishService = Api_publishService;
	table_.unpublishService = Api_unpublishService;
	table_.acquireService = Api_acquireService;
	table_.releaseService = Api_releaseService;
	table_.enumPlugins = Api_enumPlugins;
	table_.findPlugin = Api_findPlugin;
	table_.subscribe = Api_subscribe;
	table_.unsubscribe = Api_unsubscribe;
	table_.registerEvent = Api_registerEvent;
	table_.emitEvent = Api_emitEvent;
	table_.currentThread = Api_currentThread;
	table_.postTask = Api_postTask;
	table_.startWorker = Api_startWorker;
	table_.stopWorker = Api_stopWorker;
	table_.waitForStop = Api_waitForStop;
	table_.configGetBool = Api_configGetBool;
	table_.configGetInt = Api_configGetInt;
	table_.configGetFloat = Api_configGetFloat;
	table_.configGetString = Api_configGetString;
	table_.configSetBool = Api_configSetBool;
	table_.configSetInt = Api_configSetInt;
	table_.configSetFloat = Api_configSetFloat;
	table_.configSetString = Api_configSetString;
	table_.vfsRead = Api_vfsRead;
	table_.registerCommand = Api_registerCommand;
	table_.unregisterCommand = Api_unregisterCommand;
	table_.runCommand = Api_runCommand;
}

void OlSession::AddPlugin(const OlPluginRecord& record) {
	std::lock_guard lock(mutex_);
	plugins_.push_back(record);
	// A fault recorded before the record existed stands: the plugin is listed as faulted, never as loaded.
	if (faultedPlugins_.count(record.handle.value) != 0) {
		plugins_.back().state = OL_PLUGIN_STATE_FAULTED;
	}
}

void OlSession::SetPluginState(ol_plugin handle, uint32_t state) {
	std::lock_guard lock(mutex_);
	if (state == OL_PLUGIN_STATE_FAULTED) {
		faultedPlugins_.insert(handle.value);
	}
	for (auto& p : plugins_) {
		if (p.handle.value == handle.value) p.state = state;
	}
}

std::vector<OlPluginRecord> OlSession::Plugins() const {
	std::lock_guard lock(mutex_);
	return plugins_;
}

std::optional<OlPluginRecord> OlSession::FindPlugin(const char* id) const {
	std::lock_guard lock(mutex_);
	for (const auto& p : plugins_) {
		if (p.id == id) return p;
	}
	return std::nullopt;
}

ol_result OlSession::RegisterCommand(ol_plugin self, const ol_command_desc* desc, ol_command* outCmd) {
	if (OL_HANDLE_IS_NULL(self) || desc == nullptr || outCmd == nullptr) {
		return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null argument to registerCommand");
	}
	if (desc->structSize < OL_COMMAND_DESC_V1_SIZE) {
		return Fail(self, OL_ERR_BAD_STRUCT_SIZE, OL_SERVICE_CORE, "command desc too small");
	}
	if (desc->name == nullptr || desc->name[0] == '\0' || desc->handler == nullptr) {
		return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "command name or handler is null");
	}
	try {
		const std::string name(desc->name);
		std::lock_guard lock(mutex_);
		// Under the lock the insert happens under, so a close cannot fall between the two.
		if (closed_.count(self.value) != 0 || commandCalls_.Closed(self.value)) {
			return Fail(self, OL_ERR_STALE_HANDLE, OL_SERVICE_CORE, "plugin is unloading");
		}
		for (const auto& cmd : commands_) {
			if (cmd.name == name) {
				return Fail(self, OL_ERR_CONFLICT, OL_SERVICE_CORE, "command name already registered");
			}
		}
		OlConsoleCommand cmd {};
		cmd.handle.value = nextCommandHandle_++;
		cmd.owner = self;
		cmd.desc = *desc;
		cmd.name = name;
		cmd.help = desc->help != nullptr ? desc->help : "";
		commands_.push_back(std::move(cmd));
		*outCmd = commands_.back().handle;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result OlSession::UnregisterCommand(ol_plugin self, ol_command cmd) {
	if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(cmd)) {
		return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "null handle");
	}
	try {
		std::lock_guard lock(mutex_);
		const auto it = std::find_if(commands_.begin(), commands_.end(),
		                             [&](const OlConsoleCommand& c) { return c.handle.value == cmd.value && c.owner.value == self.value; });
		if (it == commands_.end()) return OL_ERR_NOT_FOUND;
		commands_.erase(it);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result OlSession::RunCommand(ol_plugin self, const char* line, char* outputBuffer,
                                size_t capacity, size_t* outLength) {
	if (line == nullptr) return Fail(self, OL_ERR_INVALID_ARG, OL_SERVICE_CORE, "line is null");
	try {
		std::string_view input(line);
		size_t nameStart = 0;
		while (nameStart < input.size() && (input[nameStart] == ' ' || input[nameStart] == '\t')) ++nameStart;
		size_t nameEnd = nameStart;
		while (nameEnd < input.size() && input[nameEnd] != ' ' && input[nameEnd] != '\t') ++nameEnd;
		const std::string name(input.substr(nameStart, nameEnd - nameStart));
		size_t argsStart = nameEnd;
		while (argsStart < input.size() && (input[argsStart] == ' ' || input[argsStart] == '\t')) ++argsStart;

		OlConsoleCommand found {};
		{
			std::lock_guard lock(mutex_);
			const auto it = std::find_if(commands_.begin(), commands_.end(),
			                             [&](const OlConsoleCommand& c) { return c.name == name; });
			if (it == commands_.end()) return Fail(self, OL_ERR_NOT_FOUND, OL_SERVICE_CORE, "command not found");
			found = *it;
		}
		const PluginCallGate::Call call(commandCalls_, found.owner.value);
		if (!call) return Fail(self, OL_ERR_NOT_FOUND, OL_SERVICE_CORE, "command not found");

		std::string captured;
		ol_console_output sink {};
		sink.structSize = static_cast<uint32_t>(sizeof(ol_console_output));
		sink.sink = &captured;
		sink.write = [](void* ctx, const char* text) OL_NOEXCEPT {
			try {
				if (text != nullptr) static_cast<std::string*>(ctx)->append(text);
			} catch (...) {}
		};

		const std::string args(input.substr(argsStart));
		const ol_result cmdResult = found.desc.handler(args.c_str(), &sink, found.desc.userData);

		if (outLength != nullptr) *outLength = captured.size();
		if (outputBuffer != nullptr && capacity > 0) {
			const size_t writeLen = std::min(captured.size(), capacity - 1);
			std::memcpy(outputBuffer, captured.data(), writeLen);
			outputBuffer[writeLen] = '\0';
			if (captured.size() >= capacity) return cmdResult >= 0 ? OL_ERR_BUFFER_TOO_SMALL : cmdResult;
		} else if (!captured.empty() && (outputBuffer == nullptr || capacity == 0)) {
			return cmdResult >= 0 ? OL_ERR_BUFFER_TOO_SMALL : cmdResult;
		}
		return cmdResult;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void OlSession::ClosePlugin(ol_plugin self) {
	try {
		{
			std::lock_guard lock(mutex_);
			closed_.insert(self.value);
		}
		events_.Close(self);
		leases_.Close(self);
		if (onClosePlugin) onClosePlugin(self);
		// Barrier: a postTask or startWorker call that read "open" before the close holds the gate shared until its
		// hook returns; new ones see the close. Nothing is held across the barrier.
		std::unique_lock barrier(workGate_);
	} catch (...) {}
}

bool OlSession::IsClosed(ol_plugin self) const {
	try {
		std::lock_guard lock(mutex_);
		return closed_.count(self.value) != 0;
	} catch (...) {
		return true;
	}
}

void OlSession::DetachPlugin(ol_plugin self) {
	ClosePlugin(self);
	commandCalls_.Close(self.value);
	events_.DetachPlugin(self);
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(commands_, [&](const OlConsoleCommand& c) { return c.owner.value == self.value; });
		detachedPlugins_.push_back(self.value);
		hasDetached_ = true;
	} catch (...) {}
}

void OlSession::DropPluginRemnants(ol_plugin self) {
	details_.ClearPlugin(self);
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(commands_, [&](const OlConsoleCommand& c) { return c.owner.value == self.value; });
	} catch (...) {}
}

bool OlSession::TryFinishPlugin(ol_plugin self) {
	if (!events_.TryRemovePlugin(self) || !commandCalls_.Idle(self.value)) return false;
	if (onPluginIdle && !onPluginIdle(self)) return false;
	if (!leases_.TryRemovePlugin(self)) return false;
	DropPluginRemnants(self);
	return true;
}

void OlSession::NotifyDrained() {
	sweepAgain_.store(true);
	SweepDetached();
}

void OlSession::SweepDetached() {
	// One sweeper at a time, and nobody waits for it: it goes round again for whatever drained meanwhile. The
	// withdrawals it fires end a firing on this thread, which comes back here and returns at once.
	while (hasDetached_.load()) {
		if (sweeping_.exchange(true)) return;
		do {
			sweepAgain_.store(false);
			SweepOnce();
		} while (sweepAgain_.load() && hasDetached_.load());
		sweeping_.store(false);
		if (!sweepAgain_.load()) return;
	}
}

void OlSession::SweepOnce() noexcept {
	std::vector<uint64_t> plugins;
	try {
		std::lock_guard lock(mutex_);
		plugins = detachedPlugins_;
	} catch (...) {
		return;
	}
	std::vector<uint64_t> finished;
	for (const uint64_t value : plugins) {
		try {
			if (TryFinishPlugin(ol_plugin {value})) finished.push_back(value);
		} catch (...) {}
	}
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(detachedPlugins_, [&](uint64_t v) {
			return std::find(finished.begin(), finished.end(), v) != finished.end();
		});
		hasDetached_.store(!detachedPlugins_.empty());
	} catch (...) {}
}

size_t OlSession::DetachedCount() const {
	try {
		std::lock_guard lock(mutex_);
		return detachedPlugins_.size();
	} catch (...) {
		return 0;
	}
}

bool OlSession::DrainDetached(uint32_t timeoutMs) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	for (;;) {
		SweepDetached();
		if (!hasDetached_.load()) return true;
		if (std::chrono::steady_clock::now() >= deadline) break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	std::vector<uint64_t> left;
	try {
		std::lock_guard lock(mutex_);
		left.swap(detachedPlugins_);
		hasDetached_.store(false);
	} catch (...) {
		return false;
	}
	for (const uint64_t value : left) {
		// Out of time: revoke what the plugin still holds instead of waiting for it.
		(void)leases_.Withdraw(ol_plugin {value}, 0);
		leases_.Forget(ol_plugin {value});
		DropPluginRemnants(ol_plugin {value});
	}
	return left.empty();
}

bool OlSession::QuiescePlugin(ol_plugin self, uint32_t leaseTimeoutMs) {
	commandCalls_.Close(self.value);
	// Subscriptions go before the withdrawal, so the plugin does not see its own SERVICE_WITHDRAWN events.
	events_.RemovePlugin(self);
	commandCalls_.Drain(self.value);
	const bool released = leases_.Withdraw(self, leaseTimeoutMs) == OL_OK;
	std::lock_guard lock(mutex_);
	if (!released) retained_.insert(self.value);
	return retained_.count(self.value) == 0;
}

void OlSession::RemovePlugin(ol_plugin self, uint32_t leaseTimeoutMs) {
	// Close first: from here no registration of this plugin can start, and any that was already past its early check
	// has either landed (and is swept below) or is refused at its insert.
	ClosePlugin(self);
	if (QuiescePlugin(self, leaseTimeoutMs)) leases_.Forget(self);
	DropPluginRemnants(self);
	// Whatever DetachPlugin left pending for this plugin is finished now.
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(detachedPlugins_, [&](uint64_t v) { return v == self.value; });
		hasDetached_.store(!detachedPlugins_.empty());
	} catch (...) {}
}

} // namespace openloader::api
