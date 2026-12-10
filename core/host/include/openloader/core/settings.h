#pragma once

#include <openloader/core/config.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

// [LH-12] What the host does when a plugin faults in a callback it runs.
enum class FaultPolicy : uint8_t {
	Disable, // quiesce the plugin: cancel its tasks, remove its hooks, stop calling it; others keep running
	Report   // log it and keep calling the plugin
};

[[nodiscard]] const char* FaultPolicyName(FaultPolicy policy) noexcept;
[[nodiscard]] bool        ParseFaultPolicy(std::string_view text, FaultPolicy& out) noexcept;

enum class LoaderLogLevel : uint8_t { Error, Warn, Info, Debug };

// [CF-03] The loader settings from OpenLoader.toml, read once at attach. The
// host never writes the file and never changes this struct afterwards; every
// consumer holds a const reference. A bad value is replaced by its default and
// reported in `warnings`.
//
//   [core]    log_level = "info"            error | warn | info | debug
//             enable_hooks = true
//   [plugins] load_order = ["a", "*", "z"]
//             default_fault_policy = "disable"   disable | report
//   [plugins.fault_policy]  "some.plugin" = "report"
//   [plugins.requires]      "some.plugin" = ["other.plugin"]
//   [paths]   data_dir = "data"             plain-file root for Resource reads
struct HostSettings {
	LoaderLogLevel           logLevel    = LoaderLogLevel::Info;
	bool                     enableHooks = true;
	std::vector<std::string> loadOrder;
	FaultPolicy              defaultFaultPolicy = FaultPolicy::Disable;
	std::map<std::string, FaultPolicy>               faultPolicies;
	std::map<std::string, std::vector<std::string>>  dependencies;
	// Relative paths resolve against the directory of OpenLoader.toml (or the
	// plugin directory's parent when there is no config file).
	std::filesystem::path    dataDirectory;
	// Where a plugin fault during gameplay writes its local crash dump.
	std::filesystem::path    crashDirectory;
	std::vector<std::string> warnings;
	bool                     fromFile = false; // an OpenLoader.toml was read

	[[nodiscard]] FaultPolicy FaultPolicyFor(std::string_view pluginId) const;
};

// `baseDirectory` anchors relative paths. An empty `configPath` gives defaults.
// A missing file gives defaults silently; an unreadable or malformed file gives
// defaults and one warning.
[[nodiscard]] HostSettings LoadHostSettings(const std::filesystem::path& configPath, const std::filesystem::path& baseDirectory);
[[nodiscard]] HostSettings ParseHostSettings(const ConfigDocument& document, const std::filesystem::path& baseDirectory);

}
