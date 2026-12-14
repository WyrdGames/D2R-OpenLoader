#pragma once

#include <openloader/runtime/game_hooks.h>
#include <openloader/runtime/lifecycle_service.h>
#include <openloader/runtime/localization_service.h>
#include <openloader/runtime/plugin_communication_service.h>
#include <openloader/runtime/resource_service.h>
#include <openloader/runtime/shared_event_service.h>
#include <openloader/runtime/thread_service.h>

#include <atomic>

namespace openloader::core {
class Core;
}

namespace openloader::runtime {

// The Lifecycle, Resource, SharedEvent, Thread, Localization and
// PluginCommunication providers of one core.
class RuntimeServices {
public:
	explicit RuntimeServices(core::Core& core);
	~RuntimeServices();
	RuntimeServices(const RuntimeServices&)            = delete;
	RuntimeServices& operator=(const RuntimeServices&) = delete;

	[[nodiscard]] core::Core& Core() noexcept { return core_; }

	// The game side. Null restores the default (no game running). The hooks
	// must outlive their installation.
	void       SetGameHooks(GameHooks* hooks) noexcept;
	[[nodiscard]] GameHooks& Hooks() noexcept;

	// The gameplay poll's reader, separate from GameHooks so the two can be installed independently. Null falls back to Hooks().
	void SetGameplayHooks(GameplayHooks* hooks) noexcept;
	[[nodiscard]] bool             HasGameplayHooks() const noexcept;
	[[nodiscard]] GameplaySnapshot ReadGameplay() noexcept;

	LifecycleServiceProvider           lifecycle;
	ResourceServiceProvider            resource;
	SharedEventServiceProvider         sharedEvent;
	ThreadServiceProvider              thread;
	LocalizationServiceProvider        localization;
	PluginCommunicationServiceProvider communication;

private:
	core::Core&             core_;
	GameHooks               defaultHooks_;
	std::atomic<GameHooks*> hooks_;
	std::atomic<GameplayHooks*> gameplayHooks_ {nullptr};
};

// Registers the six providers with the core's service registry. When the core
// was built without a DependencySource, the PluginCommunication handle edges
// become its unload-order source. Called once per core from its constructor;
// the previous core's services are released first.
void register_runtime_services(core::Core& core);

// The services registered for the active core, or null.
[[nodiscard]] RuntimeServices* ActiveRuntimeServices() noexcept;

}
