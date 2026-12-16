#pragma once

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/plugin_settings_store.h>
#include <openloader/core/service_family.h>
#include <openloader/core/settings.h>
#include <openloader/core/startup_settings.h>
#include <openloader/core/workers.h>

#include <openloader/gamedata/game.h>

#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace D2RL::Lifecycle {
struct SessionPolicy;
}

namespace openloader::internal {
class HookService;
class PatchApi;
}

namespace openloader::gamedata {
class GameRuleProvider;
}

namespace openloader::core {

void RegisterHostVirtualResource(std::string virtualPath, std::string content);
void UnregisterHostVirtualResource(std::string_view virtualPath);
[[nodiscard]] int32_t TryReadHostVirtualResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
                                                 size_t* outBytesRead) noexcept;

// Writes the core's log lines to the host's log sink, filtered by log_level.
class HostLogSink final : public LogSink {
public:
	HostLogSink(internal::HostServices& host, LoaderLogLevel level) noexcept : host_(host), level_(level) {}
	void Write(LogLevel level, std::string_view message) noexcept override;

private:
	internal::HostServices& host_;
	LoaderLogLevel          level_;
};

// The provider tables for plugin-facing services. An id answers only while it is enabled:
// 1, 2, 9, 13 and 21 (the core's own providers) from Bind, every other id while a registered
// table (registerTable) or a family's provider (Enable) serves it.
class ServiceTables final : public internal::compat::ServiceTableSource, public internal::compat::ServiceTableRegistrar {
public:
	ServiceTables();
	~ServiceTables() override;
	void Bind(Core* core) noexcept;

	// Registers provider with the core registry (idempotent for the same provider) and enables its id.
	// False: id outside the catalog, version mismatch, or another provider already serves the id.
	bool Enable(ServiceProvider& provider) noexcept;
	// Disables id and puts the registry placeholder back. Only ids Enable enabled are touched.
	void Disable(D2RL::ServiceId id) noexcept;
	[[nodiscard]] bool IsEnabled(uint32_t id) const noexcept;

	internal::compat::QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
	                                    const void** service) noexcept override;
	bool registerTable(uint32_t serviceId, uint32_t version, const void* table) noexcept override;
	void unregisterTable(uint32_t serviceId) noexcept override;

private:
	class Entry;
	Core*                                   core_ = nullptr;
	std::mutex                              mutex_;
	std::map<uint32_t, std::unique_ptr<Entry>> tables_;
	std::array<ServiceProvider*, internal::compat::kMaxServiceId + 1> enabledBy_ {};
	std::atomic<uint32_t>                   enabled_ {0}; // bit n = id n; read lock-free on the query path
};

// Routes a plugin's QueryService through CompatAdapter::query (one routing path, one log-once set); OwnerInactive without one.
class SeamServiceRouter final : public ServiceRouter {
public:
	void SetAdapter(internal::compat::CompatAdapter* adapter) noexcept { adapter_.store(adapter); }

	D2RL::ServiceQueryResult Query(const D2RL::PluginContext* context, uint32_t id, uint32_t version,
	                               const void** service) noexcept override;

private:
	std::atomic<internal::compat::CompatAdapter*> adapter_ {nullptr};
};

// Serves the PluginApi patch and inline-hook slots from the Runtime lane's PatchApi; every slot answers false without one.
class SeamPatchBackend final : public PatchApiBackend {
public:
	void SetApi(internal::PatchApi* api) noexcept { api_.store(api); }

	bool PatchBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, const void* bytes,
	                uint32_t size) noexcept override;
	bool PatchFill(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint8_t value,
	               uint32_t size) noexcept override;
	bool PatchWrite(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t value,
	                uint32_t size) noexcept override;
	bool PatchRel32(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t targetRva,
	                uint32_t size, D2RL::Rel32PatchKind kind) noexcept override;
	bool CheckExpectedBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize) noexcept override;
	bool InstallInlineHook(const OwnerKey& owner, const D2RL::InlineHookRegistration& hook) noexcept override;

private:
	std::atomic<internal::PatchApi*> api_ {nullptr};
};

// One attach session of the plugin host: loads the plugins of the launcher's game folder (mod and global scopes), or of pluginDir when none is named,
// answers owner and service queries, and keeps each plugin's tasks, hooks,
// workers and compat binding in step with its life.
class HostSession final : public internal::PluginHost,
                          public internal::OwnerResolver,
                          public PluginObserver {
public:
	HostSession(internal::Registry& registry, const internal::AttachSnapshot& attach, internal::HostServices& host);
	~HostSession() override;

	// Looks up the other lanes' interfaces, registers the lifecycle sinks and runs the service families.
	bool Link();
	// Keeps family until Unlink; the session disables the ids it enabled before the core goes.
	void AddFamily(std::unique_ptr<ServiceFamily> family) { families_.push_back(std::move(family)); }
	void Unlink() noexcept;

	// internal::PluginHost
	int32_t loadAll() noexcept override;
	void    attachEnded() noexcept override;
	void    unloadAll() noexcept override;
	[[nodiscard]] size_t loadedCount() const noexcept override;
	int32_t readPluginResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
	                           size_t* outBytesRead) noexcept override;
	[[nodiscard]] bool isCustomTownLevel(uint32_t levelId) const noexcept override;
	void    registerHostVirtualResource(std::string virtualPath, std::string content);
	void    unregisterHostVirtualResource(std::string_view virtualPath);

	// internal::OwnerResolver
	[[nodiscard]] bool find(const void* pluginContext, internal::OwnerRef& out) const noexcept override;
	[[nodiscard]] bool acquireUse(const void* pluginContext, internal::OwnerRef& out, uintptr_t& use) noexcept override;
	void               releaseUse(uintptr_t use) noexcept override;

	// PluginObserver
	bool OnPluginPrepared(const PluginRuntime& runtime) noexcept override;
	void OnPluginRolledBack(const PluginRuntime& runtime) noexcept override;
	void OnPluginDisabled(const PluginRuntime& runtime) noexcept override;
	void OnPluginUnloading(const PluginRuntime& runtime) noexcept override;
	void OnPluginUnloaded(const PluginRuntime& runtime) noexcept override;

	[[nodiscard]] const HostSettings& Settings() const noexcept { return settings_; }
	[[nodiscard]] Core&               CoreRef() noexcept { return *core_; }
	[[nodiscard]] LogConsoleBackend&  Console() noexcept { return console_; }
	[[nodiscard]] WorkerRegistry&     Workers() noexcept { return workers_; }
	[[nodiscard]] ServiceTables&      Tables() noexcept { return tables_; }
	[[nodiscard]] CoreEventHub&       Events() noexcept { return events_; }
	[[nodiscard]] const LoadReport&   Report() const noexcept { return report_; }

private:
	class OpenLifecycleSink final : public internal::LifecycleSink {
	public:
		explicit OpenLifecycleSink(HostSession& session) noexcept : session_(session) {}
		void onFrame(uint64_t frameIndex) noexcept override;
		void onUiFrame(uint64_t frameIndex) noexcept override;
		void onGameCreate(uint32_t sessionId) noexcept override;
		void onGameDestroy(uint32_t sessionId) noexcept override;
		void onShutdown() noexcept override;

	private:
		HostSession& session_;
	};

	void ReleaseOwnerResources(const PluginRuntime& runtime) noexcept;
	// Loads the mod and global scopes of the launcher's game folder.
	void LoadScopes(const LaunchScope& launch);
	void ReleaseFamilies() noexcept;
	// Binds the host's UI-ext table, when it has one, with settings pages served by the plugin settings store.
	void BindUiExt() noexcept;
	// The UI thread's queue: filled from any thread while open, run by each UI frame.
	void PostUiTask(std::function<void()> task);
	void DrainUiTasks() noexcept;
	void CloseUiTasks() noexcept;

#if defined(_WIN32) || defined(_MSC_VER)
	using CompatExecConsoleFn  = bool(__cdecl*)(const char*);
	using DirectExecConsoleFn  = void(__cdecl*)(const char*);
	using GetCheatsEnabledFn   = int32_t(__cdecl*)();
	using SetCheatsEnabledFn   = void(__cdecl*)(int32_t);
	using SetCompatDevPolicyFn = void(__cdecl*)(uint8_t allowDebugMode, uint8_t allowConsoleExec);
#else
	using CompatExecConsoleFn  = bool (*)(const char*);
	using DirectExecConsoleFn  = void (*)(const char*);
	using GetCheatsEnabledFn   = int32_t (*)();
	using SetCheatsEnabledFn   = void (*)(int32_t);
	using SetCompatDevPolicyFn = void (*)(uint8_t allowDebugMode, uint8_t allowConsoleExec);
#endif

	struct DevSessionNative {
		const void*          clientSession      = nullptr;
		uintptr_t            activeGameField    = 0;
		bool                 hasActiveGameField = false;
		const uint8_t*       debugDisabled      = nullptr;
		const bool*          debugDisabledByMod = nullptr;
		CompatExecConsoleFn  compatExecConsole  = nullptr;
		DirectExecConsoleFn  consoleExecute     = nullptr;
		GetCheatsEnabledFn   getCheatsEnabled   = nullptr;
		SetCheatsEnabledFn   setCheatsEnabled   = nullptr;
		SetCompatDevPolicyFn setCompatDevPolicy = nullptr;
	};

	static void                    OnSessionPolicyChanged(const ol_session_policy& policy, void* userData) noexcept;
	void                           PushCompatDevSessionPolicy(const ol_session_policy& policy) const noexcept;
	void                           ResolveDevSessionSymbols() noexcept;
	[[nodiscard]] DevSessionNative SnapshotDevSessionNative() const noexcept;
	void                           BindDevSession() noexcept;
	void                           UnbindDevSession() noexcept;
	[[nodiscard]] bool             DevIsInGame() const noexcept;
	[[nodiscard]] bool             DevIsDebugModeEnabled() const noexcept;
	[[nodiscard]] bool             DevIsUiThread() const noexcept;
	[[nodiscard]] ol_result        DevExecuteConsoleCommand(const char* command) noexcept;
	[[nodiscard]] bool             DevGetSessionPolicy(D2RL::Lifecycle::SessionPolicy* out) const noexcept;

	internal::Registry&               registry_;
	const internal::AttachSnapshot&   attach_;
	internal::HostServices&           host_;
	HostSettings                      settings_;
	HostLogSink                       log_;
	LogConsoleBackend                 console_;
	std::mutex                        uiTasksMutex_;
	std::deque<std::function<void()>> uiTasks_;
	bool                              uiTasksOpen_ = false;
	std::unique_ptr<CompanionResourceHook> companions_;
	std::unique_ptr<Core>             core_;
	ServiceTables                     tables_;
	gamedata::GameData                gamedata_;
	std::atomic<const gamedata::GameRuleProvider*> gameRules_ {nullptr};
	const GameSymbols                 symbols_ {host_};
	CoreEventHub                      events_;
	// Before families_: a family borrows the store.
	std::unique_ptr<settings_ui::PluginSettingsStore>        pluginSettingsStore_;
	std::unique_ptr<settings_ui::PluginSettingsUiExtBackend> pluginSettingsBackend_;
	std::vector<std::unique_ptr<ServiceFamily>> families_;
	SeamServiceRouter                 router_;
	SeamPatchBackend                  patching_;
	WorkerRegistry                    workers_;
	internal::ThreadQueues*           queues_  = nullptr;
	internal::HookService*            hooks_   = nullptr;
	internal::compat::CompatAdapter*   adapter_ = nullptr;
	internal::LifecycleHub*           hub_     = nullptr;
	std::vector<internal::LifecycleSink*> sinks_;
	std::vector<std::unique_ptr<internal::LifecycleSink>> ownedSinks_;
	LoadReport                        report_;
	bool                              loaded_ = false;
	std::atomic<bool>                 readyFired_ {false};
	std::atomic<uint32_t>             activeHostSession_ {0}; // the poll's game when no GameplayHooks read the client
	mutable std::mutex                devSessionMutex_;
	DevSessionNative                  devSessionNative_ {};
	std::atomic<std::thread::id>      uiThreadId_ {};
	std::atomic<internal::ThreadQueues*> devQueues_ {nullptr};
};

}
