#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "seh.h"

namespace openloader::core::detail {

namespace {

thread_local unsigned long t_lastFaultCode = 0;

int Capture(unsigned long code) noexcept {
	t_lastFaultCode = code;
	return EXCEPTION_EXECUTE_HANDLER;
}

}

unsigned long LastFaultCode() noexcept {
	return t_lastFaultCode;
}

CallStatus GuardedGetInfo(D2RL::GetPluginInfoFn getInfo, const D2RL::PluginInfo** info) noexcept {
	*info = nullptr;
	__try {
		*info = getInfo();
	} __except (Capture(GetExceptionCode())) {
		*info = nullptr;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedLoad(D2RL::LoadPluginFn load, const D2RL::PluginContext* context, bool* result) noexcept {
	*result = false;
	__try {
		*result = load(context);
	} __except (Capture(GetExceptionCode())) {
		*result = false;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedUnload(D2RL::UnloadPluginFn unload) noexcept {
	__try {
		unload();
	} __except (Capture(GetExceptionCode())) {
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
	} __except (Capture(GetExceptionCode())) {
		*result = D2RL::ConsoleCommandResult::Failed;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenQuery(ol_plugin_query_fn query, const ol_plugin_manifest** manifest) noexcept {
	*manifest = nullptr;
	__try {
		*manifest = query();
	} __except (Capture(GetExceptionCode())) {
		*manifest = nullptr;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenLoad(ol_plugin_load_fn load, const ol_load_params* params, ol_result* result) noexcept {
	*result = OL_ERR_INTERNAL;
	__try {
		*result = load(params);
	} __except (Capture(GetExceptionCode())) {
		*result = OL_ERR_FAULTED;
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

CallStatus GuardedOpenUnload(ol_plugin_unload_fn unload, ol_plugin self) noexcept {
	__try {
		unload(self);
	} __except (Capture(GetExceptionCode())) {
		return CallStatus::Faulted;
	}
	return CallStatus::Ok;
}

}
