#pragma once

#include <openloader/core/console.h>
#include <openloader/core/manifest.h>
#include <openloader/core/owners.h>

#include <D2RLPlugin/context.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::core {

// One plugin's runtime record. The PluginContext comes first, as in the
// reference record, and its string fields point into the owned strings below.
// The record never moves once created (it is held through shared_ptr).
struct PluginRuntime {
	D2RL::PluginContext context {};

	std::string  id;
	std::string  name;
	std::string  author;
	std::string  version;
	std::string  description;
	std::string  activeMod;
	std::string  buildVersion;
	std::string  buildName;
	std::wstring modDirectory;
	std::wstring configPath;
	std::wstring logPath;
	std::wstring scopeRootDirectory;
	std::wstring pluginDirectory;
	std::wstring pluginPath;
	std::wstring modSupportDirectory;

	D2RL::LoadScope      scope  = D2RL::LoadScope::Mod;
	D2RL::PluginFlags    flags  = D2RL::PluginFlags::None; // role-normalized
	uint32_t             abi    = 0;
	OwnerKey             owner;
	void*                module = nullptr; // set once the loaded record commits
	D2RL::UnloadPluginFn unload = nullptr;
	PluginKind           kind   = PluginKind::Abi;
	// Open API plugins only: the handle the core passed as `self` and the unload export.
	ol_plugin            openHandle {};
	ol_plugin_unload_fn  openUnload = nullptr;
	uint64_t             loadSequence = 0;
	// Set when a hook removal timed out: its detour code must stay mapped.
	mutable std::atomic<bool> keepModuleLoaded {false};
	// Open API plugins only: another plugin still leased from this one at its teardown, so the record
	// and what it registered stay until the session ends.
	std::atomic<bool> leaseRetained {false};
	// Set at the start of fault teardown, so a load that was running meanwhile cannot complete.
	mutable std::atomic<bool>          faulted {false};
	mutable std::atomic<unsigned long> faultCode {0};

	// Console commands: queued while loading, published once the loaded
	// record commits.
	std::mutex                        commandMutex;
	std::vector<ConsoleCommandRecord> commands;
	bool                              deferConsole = true;

	// Serializes config file access for this plugin.
	std::mutex configMutex;
	std::mutex logMutex;

	// Points the context's string fields at the owned strings.
	void BindContext(const D2RL::PluginApi* api, uintptr_t exeBase, uint32_t runtimeFlags, uint32_t launchPlatform,
	                 uint32_t modDataVersionBuild) noexcept;
};

}
