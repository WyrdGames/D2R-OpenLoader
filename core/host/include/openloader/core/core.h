#pragma once

#include <openloader/api/fault_capture.h>
#include <openloader/core/console.h>
#include <openloader/core/crash_dump.h>
#include <openloader/core/discovery.h>
#include <openloader/core/log.h>
#include <openloader/core/manifest.h>
#include <openloader/core/owners.h>
#include <openloader/core/runtime.h>
#include <openloader/core/services.h>
#include <openloader/core/session_policy.h>
#include <openloader/core/settings.h>
#include <openloader/core/ui_thread.h>

#include <openloader/host/backend/render_audio.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/ui_ext.h>
#include <openloader/session_policy.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/hooks.h>
#include <D2RLPlugin/patching.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace openloader::api {
class OlSession;
}

namespace openloader::olnet {
class JoinSession;
}

namespace openloader::ui_ext {
struct ConfigValue;
}

namespace openloader::core {

class OpenServices;

// Implements the direct patch and inline-hook slots of the plugin API. The
// core resolves the calling runtime and holds an owner use (states 0 and 2)
// before forwarding. Without a backend these slots return false. The patching
// lane implements it over its hook service; the core links no patching code.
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

// Watches one plugin's life so the seam can bind it to the compat adapter and
// clean up what other lanes hold for it (queued tasks, hooks, workers).
class PluginObserver {
public:
	virtual ~PluginObserver() = default;
	// After the owner is registered, before the plugin's load export runs.
	// False refuses the plugin: it is rolled back and not loaded.
	virtual bool OnPluginPrepared(const PluginRuntime& runtime) noexcept { (void)runtime; return true; }
	// A load that did not complete (the plugin declined, faulted or could not publish).
	virtual void OnPluginRolledBack(const PluginRuntime& runtime) noexcept { (void)runtime; }
	// The plugin is disabled after a fault: stop calling it.
	virtual void OnPluginDisabled(const PluginRuntime& runtime) noexcept { (void)runtime; }
	// Unload, after the owner drained and before the unload export.
	virtual void OnPluginUnloading(const PluginRuntime& runtime) noexcept { (void)runtime; }
	// Unload, after the unload export returned.
	virtual void OnPluginUnloaded(const PluginRuntime& runtime) noexcept { (void)runtime; }
};

// Answers a plugin's service query. Without a router the registry answers.
class ServiceRouter {
public:
	virtual ~ServiceRouter() = default;
	virtual D2RL::ServiceQueryResult Query(const D2RL::PluginContext* context, uint32_t id, uint32_t version,
	                                       const void** service) noexcept = 0;
};

struct CoreOptions {
	LogSink*               log          = nullptr; // DefaultLogSink when null
	ConsoleBackend*        console      = nullptr;
	// Backend for the direct patch and hook slots; null makes them return false.
	PatchApiBackend*       patching     = nullptr;
	// Registers the Panel, Widget, Input, ... providers of the optional service
	// libraries. The plugin host turns it off: only the MVP services answer.
	bool                   optionalServices = true;
	PluginObserver*        observer     = nullptr;
	ServiceRouter*         router       = nullptr;
	// [LH-12] The policy for a plugin id; Disable when unset.
	std::function<FaultPolicy(std::string_view)> faultPolicy;
	CompanionResourceHook* companions   = nullptr;
	DependencySource*      dependencies = nullptr;
	// Base of the host's game image, or 0
	// when there is none. GameImageBase starts from it, so services
	// registered by the constructor can check the image before any
	// LoadStartupPlugins call.
	uintptr_t              gameImageBase = 0;
	// True during active gameplay; runtime faults then take the fatal path.
	std::function<bool()> isInGameplay;
	// Gameplay-fault fatal path; the default writes a local dump to the per-user crash folder, then ends the process.
	// It is handed the fault the guard caught, when there was one.
	std::function<void()> fatalFault;
	// How the default fatal path launches the dump helper and ends the process (the faulting thread and exception are
	// filled in per fault). Tests substitute the spawn and end steps.
	CrashDumpOptions      crashDump;
	bool                  enableCrashDumps = true;
	std::filesystem::path hostConfigPath;
	// Test seam: called once a plugin's load export has returned and passed its fault check, just before the plugin is
	// published. A fault raised from here must still stop the load.
	std::function<void(const PluginRuntime&)> beforePublish;
	// Test seam: called once the plugin has been published and passed its post-publish fault check, before its Open API
	// record is added and its console commands are published. A fault raised from here must not leave the plugin
	// listed as loaded, nor leave its commands published.
	std::function<void(const PluginRuntime&)> afterFaultCheck;
};

// Where a plugin directory is read and what its plugins see. [LH-07]
struct DirectoryLoadRequest {
	std::filesystem::path                           pluginDirectory;
	std::filesystem::path                           configDirectory; // per-plugin <id>.toml
	std::filesystem::path                           logDirectory;    // per-plugin <id>.log
	std::filesystem::path                           rootDirectory;   // the context's scope root
	std::vector<std::string>                        loadOrder;
	std::map<std::string, std::vector<std::string>> dependencies;
	uintptr_t                                       imageBase = 0;
	std::string                                     buildName;
	std::string                                     buildVersion;
	uint32_t                                        runtimeFlags        = 0;
	uint32_t                                        launchPlatform      = 0;
	uint32_t                                        modDataVersionBuild = 0;
};

struct LoadedPlugin {
	std::string                id;
	D2RL::LoadScope            scope = D2RL::LoadScope::Mod;
	std::wstring               path;
	const D2RL::PluginContext* context = nullptr;
	OwnerKey                   owner;
	std::string                name;
	std::string                author;
	std::string                version;
	std::string                description;
	D2RL::PluginFlags          flags   = D2RL::PluginFlags::None;
	uint32_t                   abi     = 0;
	PluginKind                 kind    = PluginKind::Abi;
	bool                       faulted = false;
	std::string                activeMod;
};

// Orders owners for unload: input in reverse load order; repeatedly take the
// first remaining owner whose consumers are already taken or not in the list.
// When none qualifies, a cycle that nothing outside it consumes is broken at
// its first owner.
[[nodiscard]] std::vector<OwnerKey> OrderOwnersForUnload(const std::vector<OwnerKey>&                      reverseLoadOrder,
                                                         const std::vector<std::pair<OwnerKey, OwnerKey>>& edges);

// The plugin loader and its shared state. One core can be active at a time;
// the plugin API callbacks resolve it through Core::Active.
class Core {
public:
	struct DevSessionCallbacks {
		void* userData = nullptr;
		bool (*isInGame)(void* userData) noexcept = nullptr;
		bool (*isDebugModeEnabled)(void* userData) noexcept = nullptr;
		ol_result (*executeConsoleCommand)(void* userData, const char* command) noexcept = nullptr;
		bool (*isUiThread)(void* userData) noexcept = nullptr;
	};

	explicit Core(CoreOptions options = {});
	~Core();
	Core(const Core&)            = delete;
	Core& operator=(const Core&) = delete;

	[[nodiscard]] static Core* Active() noexcept;

	[[nodiscard]] OwnerRegistry&   Owners() noexcept { return owners_; }
	[[nodiscard]] ServiceRegistry& Services() noexcept { return services_; }
	[[nodiscard]] LogSink&         Log() noexcept { return *log_; }
	[[nodiscard]] const CoreOptions& Options() const noexcept { return options_; }
	// The Open API v1 session: the ol_core_api table Open API plugins receive at load.
	[[nodiscard]] api::OlSession& OpenApi() noexcept { return *openApi_; }

	// Serves OL_SERVICE_UI over the host's UI backend (null withdraws it); its calls must come
	// from ui.id. Until a backend is bound, queryService answers OL_ERR_UNSUPPORTED for it.
	void BindOpenUi(const ol_ui_backend* backend, void* userData, const UiThread& ui);
	// Serves OL_SERVICE_UI_EXT over the host's UI-ext backend, on the same thread rule; returns the bind result.
	ol_result BindOpenUiExt(const ol_ui_ext_backend* backend, void* userData, const UiThread& ui) noexcept;
	void      RunOpenOverlayFrame(uint64_t frameIndex, int32_t viewportWidth = 0, int32_t viewportHeight = 0);
	// Serves OL_SERVICE_RENDER / OL_SERVICE_AUDIO over the host's backend (null unbinds); every backend call gets
	// userData unchanged. Returns the bind result.
	ol_result BindRenderAudio(const ol_render_audio_backend* backend, void* userData) noexcept;
	// Clears the user aspect, so the host goes back to stock, and drops the backend. Call after plugins unload.
	void      UnbindRenderAudio() noexcept;
	// [RC-03] The [render] base aspect below every plugin override; null clears it.
	ol_result SetUserAspect(const ol_aspect_override* aspect) noexcept;
	void      SetRenderAudioUiThread(std::thread::id thread) noexcept;
	// The UI thread once it is known: every UI service moves to it and keeps the bound UiThread's post.
	void      SetUiThreadId(std::thread::id thread) noexcept;
	// The bound UiThread's queue takes nothing more: UI-ext teardown neither posts to it nor waits for it.
	void      ClearUiThreadPost() noexcept;

	using SessionPolicyObserver = void (*)(const ol_session_policy& policy, void* userData) noexcept;

	[[nodiscard]] ol_session_policy SessionPolicy() const noexcept;
	void                            ConfigureSessionPolicy(const ol_session_policy* attachPolicy, bool localAllowDevTools) noexcept;
	void                            SetServerPolicyOverride(const ServerPolicyOverride& override) noexcept;
	void                            SetSessionPolicyObserver(SessionPolicyObserver observer, void* userData) noexcept;
	void                            BindJoinSession(olnet::JoinSession& session) noexcept;
	void                            UnbindJoinSession(olnet::JoinSession& session) noexcept;
	void                            SetDevSessionCallbacks(const DevSessionCallbacks& callbacks) noexcept;

	// Replaces CoreOptions::dependencies. Call before any plugin loads; the
	// unload path reads it without synchronization.
	void SetDependencySource(DependencySource* source) noexcept;

	// The shared, read-only PluginApi table.
	[[nodiscard]] static const D2RL::PluginApi& Api() noexcept;

	// LoadStartupPlugins.
	LoadReport LoadStartupPlugins(const LoaderSettings& settings);

	// Loads every plugin in one directory in load_order + dependency order. A
	// plugin that fails is reported and skipped; the others still load.
	LoadReport LoadPluginDirectory(const DirectoryLoadRequest& request);

	// [CF-02] The plugin's own config file as a typed document. Missing file:
	// an empty document with fileMissing() set. Null for an unknown context.
	[[nodiscard]] std::optional<ConfigDocument> PluginConfig(const D2RL::PluginContext* context);

	// Plugin service query: the router when one is set, else the registry.
	D2RL::ServiceQueryResult QueryService(const D2RL::PluginContext* context, D2RL::ServiceId id, uint32_t version,
	                                      const void** service) noexcept;

	// UnloadLoadedPlugins. Takes all loaded records, orders them
	// (reverse load order, then service dependencies and live leases) and per owner runs
	// drain, inline-hook removal, the unload export, finalize. Modules stay
	// mapped unless freeLibrary is set. A plugin still leased from keeps its
	// record and registrations until the Core is destroyed.
	void UnloadLoadedPlugins(bool freeLibrary = false);

	// Runtime fault handler. Outside gameplay a published owner is quiesced and the plugin is marked failed,
	// whatever its fault policy; during gameplay the fatal path runs (CoreOptions::fatalFault).
	//
	// `fault` is the capture the guard that caught this fault filled (CaptureFault); it must stay alive until this
	// returns. The crash dump describes exactly that exception. With none, the dump carries no exception record: a
	// fault is never described by data from an earlier one.
	void HandleRuntimeFault(const D2RL::PluginContext* context, std::string_view what,
	                        const api::FaultCapture* fault = nullptr) noexcept;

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

	// The hosted image's base: CoreOptions::gameImageBase until a load call
	// supplies the one it was given.
	[[nodiscard]] uintptr_t GameImageBase() const noexcept { return gameImageBase_.load(); }

	[[nodiscard]] std::vector<LoadedPlugin> LoadedPlugins() const;
	[[nodiscard]] std::optional<D2RL::LoadScope> FindLoadedScope(std::string_view id) const;

	// Resolves a context to its runtime by the address of the context the
	// core handed out. The runtime is registered before the load callback
	// runs, so this also covers calls made from inside D2RLoaderLoadPlugin.
	[[nodiscard]] std::shared_ptr<PluginRuntime> ResolveRuntime(const D2RL::PluginContext* context) const;
	// Resolves a plugin's context by owner generation, including while loading or unloading.
	[[nodiscard]] const D2RL::PluginContext* FindOwnerContext(uint64_t ownerGeneration) const;

	// Console publication for one runtime (PublishPluginConsoleCommands).
	bool PublishConsoleCommands(PluginRuntime& runtime);
	bool RegisterConsoleCommand(PluginRuntime& runtime, const D2RL::ConsoleCommandRegistration* registration);

	void PluginLog(PluginRuntime& runtime, LogLevel level, const char* message) noexcept;

private:
	class UiExtConfigTables; // the plugins' config tables as the UI-ext service reads and writes them
	// What one plugin's runtime record is built from.
	struct ActivationEnv {
		std::string           activeMod;
		std::string           buildVersion;
		std::string           buildName;
		std::wstring          modDirectory;
		std::wstring          modSupportDirectory;
		ScopeLayout           layout;
		uintptr_t             exeBase             = 0;
		uint32_t              runtimeFlags        = 0;
		uint32_t              launchPlatform      = 0;
		uint32_t              modDataVersionBuild = 0;
	};
	[[nodiscard]] static ActivationEnv MakeEnv(const LoaderSettings& settings, D2RL::LoadScope scope);
	bool ActivateCandidate(PluginCandidate& candidate, const ActivationEnv& env, LoadReport& report);
	// Runs the load export of either kind. False with title and detail set when the plugin did not load.
	bool InvokeLoad(PluginCandidate& candidate, PluginRuntime& runtime, std::string& failTitle, std::string& failDetail);
	// Runs the unload export of either kind; for an Open API plugin then removes what it left registered.
	void InvokeUnload(PluginRuntime& runtime);
	// Stops every way into an Open API plugin. False when another plugin still leases from it: its module then stays.
	[[nodiscard]] bool QuiesceOpenPlugin(PluginRuntime& runtime);
	// Removes what an Open API plugin left registered in the session and in the served services.
	void RemoveOpenPlugin(ol_plugin self);
	// True, with the failure text set, when the plugin faulted while its load export ran.
	static bool FaultedDuringLoad(const PluginRuntime& runtime, std::string& failTitle, std::string& failDetail);
	// Fires OL_EVENT_ALL_LOADED after the session's first load round. excluded counts the
	// candidates OrderPlugins left out, which carry no per-plugin event.
	void FinishLoadRound(const LoadReport& report, size_t excluded = 0);
	[[nodiscard]] std::shared_ptr<PluginRuntime> ResolveOpenRuntime(ol_plugin self) const;
	ol_result OpenPath(ol_plugin self, uint32_t kind, char* buffer, size_t capacity, size_t* outLength) const;
	ol_result ResolveOpenConfig(ol_plugin self, uint32_t scope, const char* key, ConfigDocument& outDoc) const;
	ol_result OpenConfigGetBool(ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) const;
	ol_result OpenConfigGetInt(ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) const;
	ol_result OpenConfigGetFloat(ol_plugin self, uint32_t scope, const char* key, double* outValue) const;
	ol_result OpenConfigGetString(ol_plugin self, uint32_t scope, const char* key, char* buffer, size_t capacity,
	                              size_t* outLength) const;
	// The plugin's table: its own file, then its table in the host file. The caller holds runtime.configMutex.
	ol_result LookupPluginConfig(const PluginRuntime& runtime, const char* key, ConfigDocument& outDoc) const;
	ol_result OpenConfigSetBool(ol_plugin self, const char* key, int32_t value);
	ol_result OpenConfigSetInt(ol_plugin self, const char* key, int64_t value);
	ol_result OpenConfigSetFloat(ol_plugin self, const char* key, double value);
	ol_result OpenConfigSetString(ol_plugin self, const char* key, const char* value);
	// Writes the plugin's own file; a set key keeps its type, except that floatReplacesInt lets a float replace an integer.
	ol_result WriteOpenConfig(ol_plugin self, const char* key, const ui_ext::ConfigValue& value, bool floatReplacesInt);
	// The same rules for several keys: all are checked, then the file is written once, or not at all.
	ol_result WriteOpenConfigEntries(ol_plugin self, std::span<const std::pair<std::string, ui_ext::ConfigValue>> entries,
	                                 bool floatReplacesInt);
	[[nodiscard]] std::string ResolveOpenPluginDisplayName(uint64_t owner) const;
	size_t LoadEnabledScopes(const LoaderSettings& settings, const std::vector<D2RL::LoadScope>& scopes, LoadReport& report);
	void TeardownOwner(PluginRuntime& runtime);
	// During gameplay: logs the fault and takes the fatal path, returning true. Otherwise false and nothing is done.
	bool RunFatalPathInGameplay(const char* id, std::string_view what, const api::FaultCapture* fault) noexcept;
	// Outside gameplay: logs the fault, quiesces the owner and tells the observer.
	void DisableFaultedPlugin(const D2RL::PluginContext* context, const std::shared_ptr<PluginRuntime>& runtime,
	                          std::string_view what) noexcept;
	void HandleOpenEventFault(ol_plugin owner, uint32_t eventId, const api::FaultCapture& fault) noexcept;
	void HandleOpenOverlayFault(ol_plugin owner, const api::FaultCapture& fault) noexcept;
	// A lease-retained plugin keeps its id and module path until the session ends.
	[[nodiscard]] bool HeldFromEarlierLoad(const PluginCandidate& candidate) const;
	// Keeps the record of a lease-retained plugin; SweepRetainedPlugins drops it.
	void ForgetRuntime(const D2RL::PluginContext* context);
	// Session end: removes what the lease-retained plugins registered, and their records.
	void SweepRetainedPlugins();
	[[nodiscard]] ol_session_policy ApplyEffectiveSessionPolicyLocked() noexcept;
	void                            OnJoinSessionDevToolsPolicy(const olnet::JoinSession* session, bool joined,
	                                                            bool allowDevTools) noexcept;
	void SyncOpenCapabilities() noexcept;
	void Report(LoadReport& report, LoadEvent event);

	CoreOptions     options_;
	LogSink*        log_;
	OwnerRegistry   owners_;
	ServiceRegistry services_;
	std::unique_ptr<api::OlSession> openApi_;
	std::unique_ptr<OpenServices>   openServices_;

	mutable std::mutex                                                               mutex_;
	mutable std::mutex                                                               policyMutex_;
	bool                                                                             hasAttachPolicy_               = false;
	ol_session_policy                                                                attachPolicy_                  = DefaultSessionPolicy();
	bool                                                                             localAllowDevTools_            = true;
	bool                                                                             hasServerOverride_             = false;
	ServerPolicyOverride                                                             serverOverride_ {};
	SessionPolicyObserver                                                            sessionPolicyObserver_         = nullptr;
	void*                                                                            sessionPolicyObserverUserData_ = nullptr;
	olnet::JoinSession*                                                              boundJoinSession_              = nullptr;
	std::unordered_map<const D2RL::PluginContext*, std::shared_ptr<PluginRuntime>> runtimes_;
	std::vector<std::shared_ptr<PluginRuntime>>                                     loaded_;
	std::unordered_map<uint64_t, std::pair<std::weak_ptr<PluginRuntime>, size_t>>   commandTokens_;
	uint64_t                                                                         nextToken_    = 1;
	uint64_t                                                                         nextSequence_ = 1;
	uint64_t                                                                         nextOpenHandle_ = 1;
	std::atomic<bool>                                                                allLoadedFired_ {false};

	std::atomic<uintptr_t> gameImageBase_ {0};
};

}
