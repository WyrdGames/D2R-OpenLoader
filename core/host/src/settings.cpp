#include <openloader/core/load_order.h>
#include <openloader/core/plugin_id.h>
#include <openloader/core/settings.h>
#include <openloader/core/log.h>

namespace openloader::core {

namespace {

void Warn(HostSettings& settings, std::string text) {
	settings.warnings.push_back(std::move(text));
}

bool ParseLogLevel(std::string_view text, LoaderLogLevel& out) noexcept {
	if (text == "error") { out = LoaderLogLevel::Error; return true; }
	if (text == "warn") { out = LoaderLogLevel::Warn; return true; }
	if (text == "info") { out = LoaderLogLevel::Info; return true; }
	if (text == "debug") { out = LoaderLogLevel::Debug; return true; }
	return false;
}

}

const char* FaultPolicyName(FaultPolicy policy) noexcept {
	return policy == FaultPolicy::Report ? "report" : "disable";
}

bool ParseFaultPolicy(std::string_view text, FaultPolicy& out) noexcept {
	if (text == "disable") { out = FaultPolicy::Disable; return true; }
	if (text == "report") { out = FaultPolicy::Report; return true; }
	return false;
}

FaultPolicy HostSettings::FaultPolicyFor(std::string_view pluginId) const {
	const auto it = faultPolicies.find(std::string(pluginId));
	return it != faultPolicies.end() ? it->second : defaultFaultPolicy;
}

HostSettings ParseHostSettings(const ConfigDocument& document, const std::filesystem::path& baseDirectory) {
	HostSettings settings;
	settings.dataDirectory = baseDirectory / L"data";
	settings.crashDirectory = baseDirectory / L"crashes";

	// Reads one typed key; a wrong type is a warning and keeps the default.
	const auto note = [&](std::string_view key, ConfigStatus status) {
		if (status == ConfigStatus::WrongType || status == ConfigStatus::OutOfRange) {
			Warn(settings, std::string(key) + ": " + DescribeConfigStatus(status) + "; using the default");
		}
	};

	if (const auto level = document.GetString("core.log_level"); level.ok()) {
		if (!ParseLogLevel(level.value, settings.logLevel)) {
			Warn(settings, "core.log_level: unknown level '" + level.value + "'; using the default");
		}
	} else {
		note("core.log_level", level.status);
	}
	if (const auto hooks = document.GetBool("core.enable_hooks"); hooks.ok()) {
		settings.enableHooks = hooks.value;
	} else {
		note("core.enable_hooks", hooks.status);
	}

	if (const auto order = document.GetStringList("plugins.load_order"); order.ok()) {
		const std::string problem = ValidateLoadOrder(order.value);
		if (problem.empty()) {
			settings.loadOrder = order.value;
		} else {
			Warn(settings, "plugins.load_order " + problem + "; ignoring the load order");
		}
	} else {
		note("plugins.load_order", order.status);
	}
	if (const auto policy = document.GetString("plugins.default_fault_policy"); policy.ok()) {
		if (!ParseFaultPolicy(policy.value, settings.defaultFaultPolicy)) {
			Warn(settings, "plugins.default_fault_policy: unknown policy '" + policy.value + "'; using the default");
		}
	} else {
		note("plugins.default_fault_policy", policy.status);
	}
	if (const auto ids = document.Keys("plugins.fault_policy"); ids.ok()) {
		for (const std::string& id : ids.value) {
			const auto policy = document.GetString("plugins.fault_policy", id);
			FaultPolicy parsed = FaultPolicy::Disable;
			if (policy.ok() && IsValidPluginId(id) && ParseFaultPolicy(policy.value, parsed)) {
				settings.faultPolicies[id] = parsed;
			} else {
				Warn(settings, "plugins.fault_policy." + id + ": expected \"disable\" or \"report\"; ignored");
			}
		}
	} else {
		note("plugins.fault_policy", ids.status);
	}
	if (const auto ids = document.Keys("plugins.requires"); ids.ok()) {
		for (const std::string& id : ids.value) {
			const auto list = document.GetStringList("plugins.requires", id);
			bool       valid = list.ok() && IsValidPluginId(id);
			if (valid) {
				for (const std::string& dependency : list.value) {
					valid = valid && IsValidPluginId(dependency);
				}
			}
			if (valid) {
				settings.dependencies[id] = list.value;
			} else {
				Warn(settings, "plugins.requires." + id + ": expected an array of plugin ids; ignored");
			}
		}
	} else {
		note("plugins.requires", ids.status);
	}

	if (const auto dir = document.GetString("paths.data_dir"); dir.ok() && !dir.value.empty()) {
		const std::filesystem::path path(Widen(dir.value));
		settings.dataDirectory = path.is_absolute() ? path : baseDirectory / path;
	} else {
		note("paths.data_dir", dir.status);
	}
	return settings;
}

HostSettings LoadHostSettings(const std::filesystem::path& configPath, const std::filesystem::path& baseDirectory) {
	if (configPath.empty()) {
		return ParseHostSettings(ConfigDocument {}, baseDirectory);
	}
	const ConfigDocument document = ConfigDocument::ReadFile(configPath);
	if (!document.ok()) {
		HostSettings settings = ParseHostSettings(ConfigDocument {}, baseDirectory);
		settings.warnings.push_back("OpenLoader.toml: " + document.error() + "; using the defaults");
		return settings;
	}
	HostSettings settings = ParseHostSettings(document, baseDirectory);
	settings.fromFile     = !document.fileMissing();
	return settings;
}

}
