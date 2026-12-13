#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/load_order.h>
#include <openloader/core/log.h>
#include <openloader/core/startup_settings.h>

#include <openloader_internal/mod_name.h>

#include <fstream>
#include <iterator>

namespace openloader::core {

namespace {

constexpr std::uintmax_t MaxSettingsBytes = 1024 * 1024;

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

StartupSettings ReadStartupSettings(const LaunchScope& launch, const HostSettings& host, uintptr_t imageBase) {
	StartupSettings result;
	LoaderSettings& settings       = result.loader;
	settings.gameDirectory         = launch.gameDirectory;
	settings.activeMod             = launch.activeMod;
	settings.allowModExtensions    = host.allowModExtensions;
	settings.allowGlobalExtensions = host.allowGlobalExtensions;
	settings.exeBase               = imageBase;
	settings.loadOrder             = host.loadOrder;
	settings.dependencies          = host.dependencies;
	if (launch.activeMod.empty()) {
		return result;
	}

	const std::filesystem::path file = ResolveScope(settings, D2RL::LoadScope::Mod).configDirectory / L"d2rloader.toml";
	std::error_code             error;
	if (!std::filesystem::exists(file, error)) {
		return result;
	}
	const std::string name = Narrow(file.wstring());
	const auto        size = std::filesystem::file_size(file, error);
	if (error || size > MaxSettingsBytes) {
		result.warnings.push_back(name + ": could not be read");
		return result;
	}
	std::ifstream input(file, std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	if (input.bad()) {
		result.warnings.push_back(name + ": could not be read");
		return result;
	}

	const ModLoaderTomlResult parsed = ParseModLoaderToml(text);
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
