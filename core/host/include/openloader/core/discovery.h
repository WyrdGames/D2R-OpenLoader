#pragma once

#include <D2RLPlugin/lifecycle.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace openloader::core {

// Inputs for one startup load. The host and its settings reader fill these in.
struct LoaderSettings {
	std::filesystem::path    gameDirectory;
	std::string              activeMod;                   // empty: no active mod, mod scope skipped
	bool                     allowModExtensions    = true; // d2rloader.toml allow_mod_extensions
	bool                     allowGlobalExtensions = true; // d2rloader.toml allow_global_extensions
	bool                     modDisablesGlobal     = false;
	uint32_t                 entityPoolMb          = 70u;  // entity pool size in MiB, already clamped by the settings reader
	std::vector<std::string> loadOrder;                   // validated [d2rloader.plugins] load_order
	std::map<std::string, std::vector<std::string>> dependencies; // [plugins.requires] plugin id -> required plugin ids
	uintptr_t                exeBase             = 0;
	std::string              buildVersion;
	std::string              buildName;
	uint32_t                 runtimeFlags        = 0;
	uint32_t                 launchPlatform      = 0;
	uint32_t                 modDataVersionBuild = 0;
};

struct ScopeLayout {
	std::filesystem::path root;             // <game> or <game>/mods/<mod>
	std::filesystem::path loaderDirectory;  // <root>/d2rloader
	std::filesystem::path pluginDirectory;  // <root>/d2rloader/plugins
	std::filesystem::path configDirectory;  // <root>/d2rloader/config
	std::filesystem::path logDirectory;     // <root>/d2rloader/logs
};

[[nodiscard]] ScopeLayout ResolveScope(const LoaderSettings& settings, D2RL::LoadScope scope);

enum class ScopeGate {
	Enabled,
	NoActiveMod,
	DisabledBySettings,
	DisabledByMod,
};

[[nodiscard]] ScopeGate GetScopeGate(const LoaderSettings& settings, D2RL::LoadScope scope) noexcept;
[[nodiscard]] const char* DescribeScopeGate(ScopeGate gate, D2RL::LoadScope scope) noexcept;

struct EnumerationResult {
	std::vector<std::filesystem::path> files;
	bool                               ok = true;
	unsigned long                      windowsError = 0;
};

// EnumeratePluginDlls: "<dir>\*.dll" through FindFirstFileW,
// skipping directories, then sorted. A missing directory is an empty scope.
[[nodiscard]] EnumerationResult EnumeratePluginDlls(const std::filesystem::path& directory);

// The discovery order: ordinal comparison of the full wide paths
// (std::wstring operator<, SortMemoryPatchPaths).
void SortPluginPaths(std::vector<std::filesystem::path>& paths);

}
