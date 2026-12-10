#pragma once

#include <D2RLPlugin/console.h>
#include <D2RLPlugin/context.h>

#include <cstdint>
#include <openloader/api.h>
#include <openloader/core/manifest.h>

// Calls into plugin code with a structured-exception guard. These live in
// their own translation unit so no C++ object needs unwinding inside __try.
namespace openloader::core::detail {

enum class CallStatus { Ok, Faulted };

CallStatus GuardedGetInfo(D2RL::GetPluginInfoFn getInfo, const D2RL::PluginInfo** info) noexcept;
CallStatus GuardedLoad(D2RL::LoadPluginFn load, const D2RL::PluginContext* context, bool* result) noexcept;
CallStatus GuardedUnload(D2RL::UnloadPluginFn unload) noexcept;
CallStatus GuardedConsoleCommand(D2RL::ConsoleCommandCallback callback, D2R::Game::Client* client,
                                 const D2RL::ConsoleCommandContext* command, void* userData,
                                 D2RL::ConsoleCommandResult* result) noexcept;
// Calls ol_plugin_query and copies its manifest into *copy within one guard.
CallStatus GuardedOpenQuery(ol_plugin_query_fn query, OpenManifestCopy* copy) noexcept;
CallStatus GuardedOpenLoad(ol_plugin_load_fn load, const ol_load_params* params, ol_result* result) noexcept;
CallStatus GuardedOpenUnload(ol_plugin_unload_fn unload, ol_plugin self) noexcept;
CallStatus GuardedEventCallback(ol_event_fn callback, const ol_event* event, void* userData) noexcept;

// Exception code captured by the most recent fault on this thread.
unsigned long LastFaultCode() noexcept;
// EXCEPTION_POINTERS of a copy of the most recent exception caught on this thread, in this process's memory; 0 when none.
uintptr_t LastFaultPointers() noexcept;

}
