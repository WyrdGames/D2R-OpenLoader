#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "seh.h"

#include <cstring>

namespace openloader::core::detail {

namespace {

thread_local unsigned long t_lastFaultCode = 0;

// A copy of the last exception, kept for the crash dump: the system's own records live on the stack, which the handler
// unwinds. The dump helper reads these from this process's memory while the faulting thread waits.
struct alignas(16) FaultSnapshot {
	EXCEPTION_RECORD   record {};
	CONTEXT            context {};
	EXCEPTION_POINTERS pointers {};
};
thread_local FaultSnapshot t_snapshot;
thread_local bool          t_hasSnapshot = false;

int Capture(EXCEPTION_POINTERS* info) noexcept {
	t_lastFaultCode = info != nullptr && info->ExceptionRecord != nullptr ? info->ExceptionRecord->ExceptionCode : 0;
	t_hasSnapshot   = false;
	if (info != nullptr && info->ExceptionRecord != nullptr && info->ContextRecord != nullptr) {
		t_snapshot.record                   = *info->ExceptionRecord;
		t_snapshot.record.ExceptionRecord   = nullptr; // a nested record would point into the dead stack
		t_snapshot.context                  = *info->ContextRecord;
		t_snapshot.pointers.ExceptionRecord = &t_snapshot.record;
		t_snapshot.pointers.ContextRecord   = &t_snapshot.context;
		t_hasSnapshot                       = true;
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

// Copies at most capacity - 1 bytes of a NUL-terminated string; reads no further than that.
void CopyText(const char* text, char* out, size_t capacity) noexcept {
	const size_t length = strnlen(text, capacity - 1);
	std::memcpy(out, text, length);
	out[length] = '\0';
}

// Runs inside the caller's guard; every read of plugin memory happens here.
void CopyManifest(const ol_plugin_manifest* manifest, OpenManifestCopy* copy) noexcept {
	copy->present    = true;
	copy->structSize = manifest->structSize;
	if (copy->structSize < OL_PLUGIN_MANIFEST_V1_SIZE) {
		return;
	}
	copy->apiVersion      = manifest->apiVersion;
	copy->flags           = manifest->flags;
	copy->priority        = manifest->priority;
	copy->requiredCaps    = manifest->requiredCaps;
	copy->dependencyCount = manifest->dependencyCount;
	if (manifest->id != nullptr) {
		copy->hasId = true;
		CopyText(manifest->id, copy->id, sizeof(copy->id));
	}
	if (manifest->name != nullptr) {
		CopyText(manifest->name, copy->name, sizeof(copy->name));
	}
	if (manifest->version != nullptr) {
		CopyText(manifest->version, copy->version, sizeof(copy->version));
	}
	if (copy->dependencyCount == 0 || manifest->dependencies == nullptr) {
		return;
	}
	copy->hasDependencies  = true;
	copy->dependencyStride = manifest->dependencies[0].structSize;
	if (copy->dependencyCount > OpenDependencyMax || copy->dependencyStride < OL_DEPENDENCY_V1_SIZE
	    || copy->dependencyStride > OpenDependencyStrideMax) {
		return;
	}
	const auto* bytes = reinterpret_cast<const unsigned char*>(manifest->dependencies);
	for (uint32_t i = 0; i < copy->dependencyCount; ++i) {
		const auto* dependency = reinterpret_cast<const ol_dependency*>(bytes + static_cast<size_t>(i) * copy->dependencyStride);
		OpenDependencyCopy& out = copy->dependencies[i];
		out.kind                = dependency->kind;
		if (dependency->id != nullptr) {
			out.hasId = true;
			CopyText(dependency->id, out.id, sizeof(out.id));
		}
	}
	copy->dependenciesCopied = true;
}

}

unsigned long LastFaultCode() noexcept {
	return t_lastFaultCode;
}

uintptr_t LastFaultPointers() noexcept {
	return t_hasSnapshot ? reinterpret_cast<uintptr_t>(&t_snapshot.pointers) : 0;
}

CallStatus GuardedGetInfo(D2RL::GetPluginInfoFn getInfo, const D2RL::PluginInfo** info) noexcept {
	*info = nullptr;
	__try {
		*info = getInfo();
	} __except (Capture(GetExceptionInformation())) {
		*info = nullptr;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedLoad(D2RL::LoadPluginFn load, const D2RL::PluginContext* context, bool* result) noexcept {
	*result = false;
	__try {
		*result = load(context);
	} __except (Capture(GetExceptionInformation())) {
		*result = false;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedUnload(D2RL::UnloadPluginFn unload) noexcept {
	__try {
		unload();
	} __except (Capture(GetExceptionInformation())) {
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedConsoleCommand(D2RL::ConsoleCommandCallback callback, D2R::Game::Client* client,
                                 const D2RL::ConsoleCommandContext* command, void* userData,
                                 D2RL::ConsoleCommandResult* result) noexcept {
	*result = D2RL::ConsoleCommandResult::Failed;
	__try {
		*result = callback(client, command, userData);
	} __except (Capture(GetExceptionInformation())) {
		*result = D2RL::ConsoleCommandResult::Failed;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenQuery(ol_plugin_query_fn query, OpenManifestCopy* copy) noexcept {
	__try {
		const ol_plugin_manifest* manifest = query();
		if (manifest != nullptr) {
			CopyManifest(manifest, copy);
		}
	} __except (Capture(GetExceptionInformation())) {
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenLoad(ol_plugin_load_fn load, const ol_load_params* params, ol_result* result) noexcept {
	*result = OL_ERR_INTERNAL;
	__try {
		*result = load(params);
	} __except (Capture(GetExceptionInformation())) {
		*result = OL_ERR_FAULTED;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedEventCallback(ol_event_fn callback, const ol_event* event, void* userData) noexcept {
	__try {
		callback(event, userData);
	} __except (Capture(GetExceptionInformation())) {
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenUnload(ol_plugin_unload_fn unload, ol_plugin self) noexcept {
	__try {
		unload(self);
	} __except (Capture(GetExceptionInformation())) {
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

}
