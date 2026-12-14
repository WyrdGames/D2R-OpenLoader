#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/load_order.h>
#include <openloader/core/log.h>
#include <openloader/core/startup_settings.h>

#include <openloader_internal/mod_name.h>

#include <fstream>
#include <iterator>
#include <optional>

namespace openloader::core {

namespace {

constexpr std::uintmax_t MaxSettingsBytes = 1024 * 1024;

// False when the file cannot be read within the size cap; a missing file succeeds and leaves text empty.
bool ReadSettingsFile(const std::filesystem::path& file, std::optional<std::string>& text) {
	std::error_code error;
	if (!std::filesystem::exists(file, error)) {
		return !error;
	}
	const auto size = std::filesystem::file_size(file, error);
	if (error || size > MaxSettingsBytes) {
		return false;
	}
	std::ifstream input(file, std::ios::binary);
	if (!input) {
		return false;
	}
	std::string content((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	if (input.bad()) {
		return false;
	}
	text = std::move(content);
	return true;
}

void ApplyGlobalLoaderToml(const HostSettings& host, StartupSettings& result) {
	const std::filesystem::path file = ResolveScope(result.loader, D2RL::LoadScope::Global).configDirectory / L"d2rloader.toml";
	const std::string           name = Narrow(file.wstring());
	std::optional<std::string>  text;
	if (!ReadSettingsFile(file, text)) {
		result.warnings.push_back("d2rloader.toml: " + name + ": could not be read");
		return;
	}
	if (!text) {
		return;
	}
	const GlobalLoaderTomlResult global = ParseGlobalLoaderToml(*text);
	for (const std::string& warning : global.warnings) {
		result.warnings.push_back("d2rloader.toml: " + name + ": " + warning);
	}
	if (!ConfigDocument::Parse(*text).ok()) {
		return;
	}
	std::string inherited;
	const auto  inherit = [&inherited](const std::string& setting) { inherited += (inherited.empty() ? "" : ", ") + setting; };
	if (!host.allowModExtensionsExplicit && global.allowModExtensions) {
		result.loader.allowModExtensions = *global.allowModExtensions;
		inherit(std::string("allow_mod_extensions = ") + (*global.allowModExtensions ? "true" : "false"));
	}
	if (!host.entityPoolMbExplicit && global.entityPoolMb) {
		result.loader.entityPoolMb = *global.entityPoolMb;
		inherit("entity_pool_mb = " + std::to_string(*global.entityPoolMb));
	}
	result.notes.push_back("d2rloader.toml: " + name + ": existing D2RLoader configuration, read-only and left untouched; inherited " +
	                       (inherited.empty() ? std::string("nothing") : inherited) + " (keys set in OpenLoader.toml take precedence)");
}

}

EnvLookup ProcessEnvironment() {
	return [](const char* name) -> std::string {
		const std::wstring wide = Widen(name);
		const DWORD        size = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
		if (size == 0) {
			return {};
		}
		std::wstring value(size, L'\0');
		const DWORD  length = GetEnvironmentVariableW(wide.c_str(), value.data(), size);
		if (length == 0 || length >= size) {
			return {};
		}
		value.resize(length);
		return Narrow(value);
	};
}

LaunchScope ResolveLaunchScope(const EnvLookup& env) {
	LaunchScope launch;
	const std::string game = env("OPENLOADER_GAME_DIR");
	if (!game.empty()) {
		launch.gameDirectory = std::filesystem::path(Widen(game));
	}
	std::string mod = env("OPENLOADER_ACTIVE_MOD");
	if (!mod.empty()) {
		if (internal::IsValidModName(mod)) {
			launch.activeMod = std::move(mod);
		} else {
			launch.warnings.push_back("Ignoring active mod '" + mod + "': it is not a single folder name");
		}
	}
	return launch;
}

StartupSettings ReadStartupSettings(const LaunchScope& launch, const HostSettings& host, uintptr_t imageBase,
                                    const AttachBuildMetadata& buildMeta) {
	StartupSettings result;
	LoaderSettings& settings       = result.loader;
	settings.gameDirectory         = launch.gameDirectory;
	settings.activeMod             = launch.activeMod;
	settings.allowModExtensions    = host.allowModExtensions;
	settings.allowGlobalExtensions = host.allowGlobalExtensions;
	settings.exeBase               = imageBase;
	settings.loadOrder             = host.loadOrder;
	settings.dependencies          = host.dependencies;
	settings.entityPoolMb          = host.entityPoolMb;
	settings.buildVersion          = buildMeta.buildVersion;
	settings.buildName             = buildMeta.buildName;
	settings.runtimeFlags          = buildMeta.runtimeFlags;
	settings.launchPlatform        = buildMeta.launchPlatform;
	settings.modDataVersionBuild   = buildMeta.modDataVersionBuild;
	if (!launch.gameDirectory.empty() && (!host.allowModExtensionsExplicit || !host.entityPoolMbExplicit)) {
		ApplyGlobalLoaderToml(host, result);
	}
	if (launch.activeMod.empty()) {
		return result;
	}

	const ScopeLayout mod = ResolveScope(settings, D2RL::LoadScope::Mod);
	std::error_code   error;
	if (!launch.gameDirectory.empty() && !std::filesystem::is_directory(mod.root, error)) {
		result.warnings.push_back("Active mod '" + launch.activeMod + "': mod folder not found: " + Narrow(mod.root.wstring()) +
		                          "; check the mod name, no mod plugins or patches will load");
	}

	const std::filesystem::path file = mod.configDirectory / L"d2rloader.toml";
	const std::string           name = Narrow(file.wstring());
	std::optional<std::string>  text;
	if (!ReadSettingsFile(file, text)) {
		result.warnings.push_back(name + ": could not be read");
		return result;
	}
	if (!text) {
		return result;
	}

	const ModLoaderTomlResult parsed = ParseModLoaderToml(*text);
	if (parsed.loadOrder.status == LoadOrderParseStatus::Valid) {
		settings.loadOrder = parsed.loadOrder.entries;
	} else if (parsed.loadOrder.status == LoadOrderParseStatus::Invalid) {
		result.warnings.push_back(name + ": " + parsed.loadOrder.error);
	}
	if (!parsed.suppressError.empty()) {
		result.warnings.push_back(name + ": " + parsed.suppressError);
	}
	settings.modDisablesGlobal = parsed.suppressGlobalExtensions;
	return result;
}

}
