#pragma once

#include <D2RLPlugin/console.h>
#include <D2RLPlugin/context.h>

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

// Exception code captured by the most recent fault on this thread.
unsigned long LastFaultCode() noexcept;

}
