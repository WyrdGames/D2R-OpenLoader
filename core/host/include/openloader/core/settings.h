#pragma once

#include <openloader/core/config.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

inline constexpr uint32_t kEntityPoolMinMb     = 70u;
inline constexpr uint32_t kEntityPoolMaxMb     = 2040u;
inline constexpr uint32_t kEntityPoolDefaultMb = 70u;

// Clamps a configured entity pool size to the supported range, warning when the value had to change.
[[nodiscard]] inline uint32_t ClampEntityPoolMb(std::string_view key, int64_t requested, std::vector<std::string>& warnings) {
	const auto clamped = static_cast<uint32_t>(std::clamp<int64_t>(requested, kEntityPoolMinMb, kEntityPoolMaxMb));
	if (requested != static_cast<int64_t>(clamped)) {
		warnings.push_back(std::string(key) + ": " + std::to_string(requested) + " is out of range [" + std::to_string(kEntityPoolMinMb)
		                   + ", " + std::to_string(kEntityPoolMaxMb) + "]; clamped to " + std::to_string(clamped));
	}
	return clamped;
}

// [LH-12] A plugin fault outside gameplay stops the plugin and marks it failed under either policy; during gameplay it ends the process.
enum class FaultPolicy : uint8_t {
	Disable, // the default; the log line says policy=disable
	Report   // accepted so existing configs load; the log line says policy=report
};

[[nodiscard]] const char* FaultPolicyName(FaultPolicy policy) noexcept;
[[nodiscard]] bool        ParseFaultPolicy(std::string_view text, FaultPolicy& out) noexcept;

enum class LoaderLogLevel : uint8_t { Error, Warn, Info, Debug, Trace };

struct RenderSettings {
	uint32_t aspectNumerator   = 0;     // 0/0 = stock
	uint32_t aspectDenominator = 0;     // 0/0 = stock
	bool     aspectPillarboxUi = false; // OL_ASPECT_PILLARBOX
};

// [CF-03] The loader settings from OpenLoader.toml, read once at attach. The
// host never writes the file and never changes this struct afterwards; every
// consumer holds a const reference. A bad value is replaced by its default and
// reported in `warnings`.
//
//   [core]    log_level = "info"            error | warn | info | debug | trace
//             enable_hooks = true
//             no_dialogs = false
//             crash_dumps = true
//             debug_mode = true
//             entity_pool_mb = 70            70..2040, clamped
//   [plugins] load_order = ["a", "*", "z"]
//             default_fault_policy = "disable"   disable | report
//             allow_global_extensions = true
//             allow_mod_extensions = true
//   [plugins.fault_policy]  "some.plugin" = "report"
//   [plugins.requires]      "some.plugin" = ["other.plugin"]
//   [paths]   data_dir = "data"             plain-file root for Resource reads
//   [diagnostics] probes = false
//   [ui]      settings_hotkey = "F10"
//             hide_charselect_online_tabs = true
//   [backup]  enabled = false
//             max_backups = 10               1..100
//             include_shared_stashes = true
//   [render]  aspect = "stock"              stock | ultrawide | unclamped | "<num>:<den>" (1:4..8:1)
//             aspect_pillarbox_ui = false
struct HostSettings {
	static constexpr uint16_t kDefaultMultiplayerHostPort = 4000;
	static constexpr uint16_t kMinMultiplayerHostPort     = 1024;
	static constexpr uint16_t kMaxMultiplayerHostPort     = 65535;

	LoaderLogLevel           logLevel                   = LoaderLogLevel::Info;
	bool                     enableHooks                = true;
	bool                     noDialogs                  = false;
	bool                     crashDumps                 = true;
	bool                     debugMode                  = true;
	bool                     allowDevTools              = true;
	bool                     testHarness                = true;
	bool                     allowDevToolsExplicit      = false;
	bool                     testHarnessExplicit        = false;
	bool                     allowGlobalExtensions      = true;
	bool                     allowModExtensions         = true;
	bool                     allowModExtensionsExplicit = false;
	uint32_t                 entityPoolMb               = kEntityPoolDefaultMb;
	bool                     entityPoolMbExplicit       = false;
	bool                     diagnosticsProbes          = false;
	bool                     hideCharSelectOnlineTabs   = true;
	bool                     showMultiplayerButton      = true;
	std::string              settingsHotkey             = "F10";
	uint16_t                 multiplayerHostPort        = kDefaultMultiplayerHostPort;
	std::string              multiplayerRecentIps;
	bool                     multiplayerAllowLan        = false;
	bool                     backupEnabled              = false;
	uint32_t                 backupMaxBackups           = 10;
	bool                     backupIncludeSharedStashes = true;
	RenderSettings           render;
	std::vector<std::string> loadOrder;
	FaultPolicy              defaultFaultPolicy    = FaultPolicy::Disable;
	std::map<std::string, FaultPolicy>               faultPolicies;
	std::map<std::string, std::vector<std::string>>  dependencies;
	// Relative paths resolve against the directory of OpenLoader.toml (or the
	// plugin directory's parent when there is no config file).
	std::filesystem::path    dataDirectory;
	std::vector<std::string> warnings;
	bool                     fromFile = false; // an OpenLoader.toml was read

	[[nodiscard]] FaultPolicy FaultPolicyFor(std::string_view pluginId) const;
	[[nodiscard]] bool        EffectiveLocalAllowDevTools() const noexcept { return allowDevTools && testHarness; }
};

// `baseDirectory` anchors relative paths. An empty `configPath` gives defaults.
// A missing file gives defaults silently; an unreadable or malformed file gives
// defaults and one warning.
[[nodiscard]] HostSettings LoadHostSettings(const std::filesystem::path& configPath, const std::filesystem::path& baseDirectory);
[[nodiscard]] HostSettings ParseHostSettings(const ConfigDocument& document, const std::filesystem::path& baseDirectory);

}
