#pragma once

#include <D2RLPlugin/console.h>
#include <D2RLPlugin/context.h>

#include <cstdint>
#include <openloader/api/fault_capture.h>
#include <openloader/api.h>
#include <openloader/core/manifest.h>
#include <openloader/presentation.h>

// Calls into plugin code with a structured-exception guard. These live in
// their own translation unit so no C++ object needs unwinding inside __try.
namespace openloader::core::detail {

enum class CallStatus { Ok, Faulted };

CallStatus GuardedGetInfo(D2RL::GetPluginInfoFn getInfo, const D2RL::PluginInfo** info) noexcept;
CallStatus GuardedLoad(D2RL::LoadPluginFn load, const D2RL::PluginContext* context, bool* result) noexcept;
CallStatus GuardedUnload(D2RL::UnloadPluginFn unload) noexcept;
// The two guards below fill *fault with the exception they caught; nothing else keeps it.
CallStatus GuardedConsoleCommand(D2RL::ConsoleCommandCallback callback, D2R::Game::Client* client,
                                 const D2RL::ConsoleCommandContext* command, void* userData,
                                 D2RL::ConsoleCommandResult* result, api::FaultCapture* fault) noexcept;
// Calls ol_plugin_query and copies its manifest into *copy within one guard.
CallStatus GuardedOpenQuery(ol_plugin_query_fn query, OpenManifestCopy* copy) noexcept;
CallStatus GuardedOpenLoad(ol_plugin_load_fn load, const ol_load_params* params, ol_result* result) noexcept;
CallStatus GuardedOpenUnload(ol_plugin_unload_fn unload, ol_plugin self) noexcept;
CallStatus GuardedEventCallback(ol_event_fn callback, const ol_event* event, void* userData, api::FaultCapture* fault) noexcept;
CallStatus GuardedOverlayDraw(ol_draw_fn callback, const ol_draw_context* dc, void* userData, api::FaultCapture* fault) noexcept;
CallStatus GuardedFreeLibrary(void* module) noexcept;

// Exception code captured by the most recent fault on this thread. For a message about a guard that just returned
// Faulted; the crash dump never reads it.
unsigned long LastFaultCode() noexcept;

}
