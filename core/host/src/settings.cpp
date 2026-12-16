#include <openloader/backup/backup_manager.h>
#include <openloader/core/load_order.h>
#include <openloader/core/plugin_id.h>
#include <openloader/core/settings.h>
#include <openloader/core/log.h>

#include <charconv>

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
	if (text == "trace") { out = LoaderLogLevel::Trace; return true; }
	return false;
}

bool ParsePositive(std::string_view text, uint32_t& out) noexcept {
	const char* const end    = text.data() + text.size();
	const auto [next, error] = std::from_chars(text.data(), end, out);
	return error == std::errc {} && next == end && out != 0;
}

// Leaves `out` untouched when the text is not an aspect.
bool ParseAspect(std::string_view text, RenderSettings& out) {
	constexpr std::string_view kSpace = " \t\r\n\f\v";
	const size_t first = text.find_first_not_of(kSpace);
	std::string  word(first == std::string_view::npos ? std::string_view {} : text.substr(first, text.find_last_not_of(kSpace) - first + 1));
	for (char& c : word) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}

	uint32_t numerator = 0;
	uint32_t denominator = 0;
	if (word == "ultrawide" || word == "unclamped") {
		numerator   = 8;
		denominator = 1;
	} else if (!word.empty() && word != "stock") {
		const std::string_view ratio(word);
		const size_t           colon = ratio.find(':');
		if (colon == std::string_view::npos || !ParsePositive(ratio.substr(0, colon), numerator)
		    || !ParsePositive(ratio.substr(colon + 1), denominator)) {
			return false;
		}
		// 1:4 <= ratio <= 8:1
		if (uint64_t {numerator} * 4 < denominator || numerator > uint64_t {denominator} * 8) {
			return false;
		}
	}
	out.aspectNumerator   = numerator;
	out.aspectDenominator = denominator;
	return true;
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
	if (const auto noDialogs = document.GetBool("core.no_dialogs"); noDialogs.ok()) {
		settings.noDialogs = noDialogs.value;
	} else {
		note("core.no_dialogs", noDialogs.status);
	}
	if (const auto crashDumps = document.GetBool("core.crash_dumps"); crashDumps.ok()) {
		settings.crashDumps = crashDumps.value;
	} else {
		note("core.crash_dumps", crashDumps.status);
	}
	if (const auto debugMode = document.GetBool("core.debug_mode"); debugMode.ok()) {
		settings.debugMode = debugMode.value;
	} else {
		note("core.debug_mode", debugMode.status);
	}
	if (const auto allowDev = document.GetBool("core.allow_dev_tools"); allowDev.ok()) {
		settings.allowDevTools         = allowDev.value;
		settings.allowDevToolsExplicit = true;
	} else {
		note("core.allow_dev_tools", allowDev.status);
	}
	if (const auto testHarness = document.GetBool("core.test_harness"); testHarness.ok()) {
		settings.testHarness         = testHarness.value;
		settings.testHarnessExplicit = true;
	} else {
		note("core.test_harness", testHarness.status);
	}

	if (const auto pool = document.GetInt("core.entity_pool_mb"); pool.ok()) {
		settings.entityPoolMb         = ClampEntityPoolMb("core.entity_pool_mb", pool.value, settings.warnings);
		settings.entityPoolMbExplicit = true;
	} else {
		note("core.entity_pool_mb", pool.status);
	}

	if (const auto allowGlobal = document.GetBool("plugins.allow_global_extensions"); allowGlobal.ok()) {
		settings.allowGlobalExtensions = allowGlobal.value;
	} else {
		note("plugins.allow_global_extensions", allowGlobal.status);
	}
	if (const auto allowMod = document.GetBool("plugins.allow_mod_extensions"); allowMod.ok()) {
		settings.allowModExtensions         = allowMod.value;
		settings.allowModExtensionsExplicit = true;
	} else {
		note("plugins.allow_mod_extensions", allowMod.status);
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
	if (const auto probes = document.GetBool("diagnostics.probes"); probes.ok()) {
		settings.diagnosticsProbes = probes.value;
	} else {
		note("diagnostics.probes", probes.status);
	}
	if (const auto hotkey = document.GetString("ui.settings_hotkey"); hotkey.ok() && !hotkey.value.empty()) {
		settings.settingsHotkey = hotkey.value;
	} else {
		note("ui.settings_hotkey", hotkey.status);
	}
	if (const auto hideTabs = document.GetBool("ui.hide_charselect_online_tabs"); hideTabs.ok()) {
		settings.hideCharSelectOnlineTabs = hideTabs.value;
	} else {
		note("ui.hide_charselect_online_tabs", hideTabs.status);
	}
	if (const auto showMp = document.GetBool("ui.show_multiplayer_button"); showMp.ok()) {
		settings.showMultiplayerButton = showMp.value;
	} else {
		note("ui.show_multiplayer_button", showMp.status);
	}
	if (const auto hostPort = document.GetInt("multiplayer.host_port", HostSettings::kMinMultiplayerHostPort,
	                                          HostSettings::kMaxMultiplayerHostPort);
	    hostPort.ok()) {
		settings.multiplayerHostPort = static_cast<uint16_t>(hostPort.value);
	} else {
		note("multiplayer.host_port", hostPort.status);
	}
	if (const auto recentIps = document.GetString("multiplayer.recent_ips"); recentIps.ok()) {
		settings.multiplayerRecentIps = recentIps.value;
	} else {
		note("multiplayer.recent_ips", recentIps.status);
	}
	if (const auto allowLan = document.GetBool("multiplayer.allow_lan"); allowLan.ok()) {
		settings.multiplayerAllowLan = allowLan.value;
	} else {
		note("multiplayer.allow_lan", allowLan.status);
	}
	if (const auto backupEnabled = document.GetBool("backup.enabled"); backupEnabled.ok()) {
		settings.backupEnabled = backupEnabled.value;
	} else {
		note("backup.enabled", backupEnabled.status);
	}
	if (const auto maxBackups = document.GetInt("backup.max_backups", backup::kMinMaxBackups, backup::kMaxMaxBackups);
	    maxBackups.ok()) {
		settings.backupMaxBackups = static_cast<uint32_t>(maxBackups.value);
	} else {
		note("backup.max_backups", maxBackups.status);
	}
	if (const auto includeShared = document.GetBool("backup.include_shared_stashes"); includeShared.ok()) {
		settings.backupIncludeSharedStashes = includeShared.value;
	} else {
		note("backup.include_shared_stashes", includeShared.status);
	}
	if (const auto aspect = document.GetString("render.aspect"); aspect.ok()) {
		if (!ParseAspect(aspect.value, settings.render)) {
			Warn(settings, "render.aspect: invalid aspect '" + aspect.value + "'; using the default");
		}
	} else {
		note("render.aspect", aspect.status);
	}
	if (const auto pillarbox = document.GetBool("render.aspect_pillarbox_ui"); pillarbox.ok()) {
		settings.render.aspectPillarboxUi = pillarbox.value;
	} else {
		note("render.aspect_pillarbox_ui", pillarbox.status);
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
