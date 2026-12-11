#pragma once

#include <openloader/core/core.h>
#include <openloader/core/settings.h>
#include <openloader/core/startup_settings.h>
#include <openloader/core/workers.h>

#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include <atomic>
#include <memory>
#include <mutex>

namespace openloader::internal {
class HookService;
class PatchApi;
}

namespace openloader::core {

// Writes the core's log lines to the host's log sink, filtered by log_level.
class HostLogSink final : public LogSink {
public:
	HostLogSink(internal::HostServices& host, LoaderLogLevel level) noexcept : host_(host), level_(level) {}
	void Write(LogLevel level, std::string_view message) noexcept override;

private:
	internal::HostServices& host_;
	LoaderLogLevel          level_;
};

// The provider tables for the MVP ServiceIds. Plugin-facing services
// (1, 2, 9, 13, 21) come from the core's own providers; other lanes add theirs
// through registerTable.
class ServiceTables final : public internal::compat::ServiceTableSource, public internal::compat::ServiceTableRegistrar {
public:
	ServiceTables();
	~ServiceTables() override;
	void Bind(Core* core) noexcept { core_ = core; }

	internal::compat::QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
	                                    const void** service) noexcept override;
	bool registerTable(uint32_t serviceId, uint32_t version, const void* table) noexcept override;
	void unregisterTable(uint32_t serviceId) noexcept override;

private:
	class Entry;
	Core*                                   core_ = nullptr;
	std::mutex                              mutex_;
	std::map<uint32_t, std::unique_ptr<Entry>> tables_;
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

	// Looks up the other lanes' interfaces and registers the lifecycle sinks.
	bool Link();
	void Unlink() noexcept;

	// internal::PluginHost
	int32_t loadAll() noexcept override;
	void    attachEnded() noexcept override;
	void    unloadAll() noexcept override;
	[[nodiscard]] size_t loadedCount() const noexcept override;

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
	[[nodiscard]] WorkerRegistry&     Workers() noexcept { return workers_; }
	[[nodiscard]] ServiceTables&      Tables() noexcept { return tables_; }
	[[nodiscard]] const LoadReport&   Report() const noexcept { return report_; }

private:
	class ShutdownSink final : public internal::LifecycleSink {
	public:
		explicit ShutdownSink(HostSession& session) noexcept : session_(session) {}
		void onShutdown() noexcept override;

	private:
		HostSession& session_;
	};

	void ReleaseOwnerResources(const PluginRuntime& runtime) noexcept;
	// Loads the mod and global scopes of the launcher's game folder.
	void LoadScopes(const LaunchScope& launch);

	internal::Registry&               registry_;
	const internal::AttachSnapshot&   attach_;
	internal::HostServices&           host_;
	HostSettings                      settings_;
	HostLogSink                       log_;
	std::unique_ptr<Core>             core_;
	ServiceTables                     tables_;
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
};

}
