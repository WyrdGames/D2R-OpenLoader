#pragma once

#include <openloader/core/console.h>
#include <openloader/core/discovery.h>
#include <openloader/core/log.h>
#include <openloader/core/manifest.h>
#include <openloader/core/owners.h>
#include <openloader/core/runtime.h>
#include <openloader/core/services.h>

#include <openloader/patching/patching.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/hooks.h>
#include <D2RLPlugin/patching.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace openloader::core {

// Implements the direct patch and inline-hook slots of the plugin API. The
// core resolves the calling runtime and holds an owner use (states 0 and 2)
// before forwarding. Without a backend these slots return false.
class PatchApiBackend {
public:
	virtual ~PatchApiBackend() = default;
	virtual bool PatchBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
	                        const void* bytes, uint32_t size) noexcept = 0;
	virtual bool PatchFill(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
	                       uint8_t value, uint32_t size) noexcept = 0;
	virtual bool PatchWrite(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
	                        uint64_t value, uint32_t size) noexcept = 0;
	virtual bool PatchRel32(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize,
	                        uint64_t targetRva, uint32_t size, D2RL::Rel32PatchKind kind) noexcept = 0;
	virtual bool CheckExpectedBytes(const OwnerKey& owner, uint64_t rva, const void* expected,
	                                uint32_t expectedSize) noexcept = 0;
	virtual bool InstallInlineHook(const OwnerKey& owner, const D2RL::InlineHookRegistration& hook) noexcept = 0;
	// RemovePluginInlineHooks: runs after quiesce and before the
	// unload export, and on failed loads after rollback.
	virtual void RemoveOwnerInlineHooks(const OwnerKey& owner) noexcept = 0;
};

// PreparePluginCompanionResources. Runs after the owner is
// registered and before the load callback; false rolls the owner back.
class CompanionResourceHook {
public:
	virtual ~CompanionResourceHook() = default;
	virtual bool PrepareCompanion(const OwnerKey& owner, const PluginRuntime& runtime) noexcept = 0;
};

// Consumer -> provider edges from outstanding PluginCommunication handles,
// used by BuildPluginServiceDependencyUnloadOrder.
class DependencySource {
public:
	virtual ~DependencySource() = default;
	[[nodiscard]] virtual std::vector<std::pair<OwnerKey, OwnerKey>> ServiceHandleEdges() = 0;
};

class PatchingHost;

struct CoreOptions {
	LogSink*               log          = nullptr; // DefaultLogSink when null
	ConsoleBackend*        console      = nullptr;
	// Backend for the direct patch and hook slots. When null and
	// builtinPatching is set, the ol_patching engine serves them.
	PatchApiBackend*       patching     = nullptr;
	// Runs the ol_patching engine inside this core: Mutation (19) and
	// Diagnostics (10) services, owner teardown of hooks and transactions, and
	// startup JSON memory patches.
	bool                    builtinPatching = true;
	patching::EngineOptions patchingEngine;
	CompanionResourceHook* companions   = nullptr;
	DependencySource*      dependencies = nullptr;
	// Base of the host's game image, or 0
	// when there is none. GameImageBase starts from it, so services
	// registered by the constructor can check the image before any
	// LoadStartupPlugins call.
	uintptr_t              gameImageBase = 0;
	// True during active gameplay; runtime faults then take the fatal path.
	std::function<bool()> isInGameplay;
	// Fatal path for a gameplay fault. Defaults to a fail-fast.
	std::function<void()> fatalFault;
};

struct LoadedPlugin {
	std::string                id;
	D2RL::LoadScope            scope = D2RL::LoadScope::Mod;
	std::wstring               path;
	const D2RL::PluginContext* context = nullptr;
	OwnerKey                   owner;
};

// Orders owners for unload: input in reverse load order; repeatedly take the
// first remaining owner whose consumers are already taken or not in the list.
// When none qualifies the rest is appended unchanged.
[[nodiscard]] std::vector<OwnerKey> OrderOwnersForUnload(const std::vector<OwnerKey>&                      reverseLoadOrder,
                                                         const std::vector<std::pair<OwnerKey, OwnerKey>>& edges);

// The plugin loader and its shared state. One core can be active at a time;
// the plugin API callbacks resolve it through Core::Active.
class Core {
public:
	explicit Core(CoreOptions options = {});
	~Core();
	Core(const Core&)            = delete;
	Core& operator=(const Core&) = delete;

	[[nodiscard]] static Core* Active() noexcept;

	[[nodiscard]] OwnerRegistry&   Owners() noexcept { return owners_; }
	[[nodiscard]] ServiceRegistry& Services() noexcept { return services_; }
	[[nodiscard]] LogSink&         Log() noexcept { return *log_; }
	[[nodiscard]] const CoreOptions& Options() const noexcept { return options_; }

	// Replaces CoreOptions::dependencies. Call before any plugin loads; the
	// unload path reads it without synchronization.
	void SetDependencySource(DependencySource* source) noexcept;

	// The shared, read-only PluginApi table.
	[[nodiscard]] static const D2RL::PluginApi& Api() noexcept;

	// LoadStartupPlugins.
	LoadReport LoadStartupPlugins(const LoaderSettings& settings);

	// UnloadLoadedPlugins. Takes all loaded records, orders them
	// (reverse load order, then service dependencies) and per owner runs
	// drain, inline-hook removal, the unload export, finalize. Modules stay
	// mapped unless freeLibrary is set.
	void UnloadLoadedPlugins(bool freeLibrary = false);

	// Runtime fault handler. Outside gameplay a published owner is
	// quiesced; during gameplay the fatal path runs.
	void HandleRuntimeFault(const D2RL::PluginContext* context, std::string_view what) noexcept;

	// DispatchPluginConsoleCommand. Requires a published owner.
	D2RL::ConsoleCommandResult DispatchConsoleCommand(uint64_t token, D2R::Game::Client* client, std::string_view input);
	// Same, with the input, name and args a console already split. The name is
	// the one the console resolved (the command name for an alias), as the
	// reference dispatcher passes the console's invocation through.
	struct ConsoleInvocation {
		std::string_view input;
		std::string_view name;
		std::string_view args;
	};
	D2RL::ConsoleCommandResult DispatchConsoleCommand(uint64_t token, D2R::Game::Client* client,
	                                                  const ConsoleInvocation& invocation);

	// D2R.exe base: CoreOptions::gameImageBase until the first
	// LoadStartupPlugins call, then LoaderSettings::exeBase from the last one.
	// The patching engine resolves RVAs against it.
	[[nodiscard]] uintptr_t GameImageBase() const noexcept { return gameImageBase_.load(); }

	// Startup JSON memory patch files from the last LoadStartupPlugins call,
	// in the order they were applied or recorded as disabled.
	[[nodiscard]] std::vector<patching::MemoryPatchFileResult> MemoryPatchResults() const;

	// The built-in patching host, or null when builtinPatching is off.
	[[nodiscard]] PatchingHost* Patching() noexcept { return patchingHost_.get(); }

	[[nodiscard]] std::vector<LoadedPlugin> LoadedPlugins() const;
	[[nodiscard]] std::optional<D2RL::LoadScope> FindLoadedScope(std::string_view id) const;

	// Resolves a context to its runtime by the address of the context the
	// core handed out. The runtime is registered before the load callback
	// runs, so this also covers calls made from inside D2RLoaderLoadPlugin.
	[[nodiscard]] std::shared_ptr<PluginRuntime> ResolveRuntime(const D2RL::PluginContext* context) const;

	// Console publication for one runtime (PublishPluginConsoleCommands).
	bool PublishConsoleCommands(PluginRuntime& runtime);
	bool RegisterConsoleCommand(PluginRuntime& runtime, const D2RL::ConsoleCommandRegistration* registration);

	void PluginLog(PluginRuntime& runtime, LogLevel level, const char* message) noexcept;

private:
	bool ActivateCandidate(PluginCandidate& candidate, const LoaderSettings& settings, LoadReport& report);
	void LoadScopeDirect(const LoaderSettings& settings, D2RL::LoadScope scope, LoadReport& report);
	void LoadWithExplicitOrder(const LoaderSettings& settings, const std::vector<D2RL::LoadScope>& scopes,
	                           LoadReport& report);
	void ApplyScopeMemoryPatches(const LoaderSettings& settings, D2RL::LoadScope scope);
	void TeardownOwner(PluginRuntime& runtime, bool callUnload);
	void ForgetRuntime(const D2RL::PluginContext* context);
	void Report(LoadReport& report, LoadEvent event);

	CoreOptions     options_;
	LogSink*        log_;
	OwnerRegistry   owners_;
	ServiceRegistry services_;

	mutable std::mutex                                                               mutex_;
	std::unordered_map<const D2RL::PluginContext*, std::shared_ptr<PluginRuntime>> runtimes_;
	std::vector<std::shared_ptr<PluginRuntime>>                                     loaded_;
	std::unordered_map<uint64_t, std::pair<std::weak_ptr<PluginRuntime>, size_t>>   commandTokens_;
	uint64_t                                                                         nextToken_    = 1;
	uint64_t                                                                         nextSequence_ = 1;
	std::vector<patching::MemoryPatchFileResult>                                     memoryPatches_;

	std::atomic<uintptr_t>        gameImageBase_ {0};
	std::unique_ptr<PatchingHost> patchingHost_;
};

}
