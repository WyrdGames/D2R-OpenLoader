#pragma once

#include <openloader/core/discovery.h>
#include <openloader/core/settings.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

// The launcher's description of the session: the game folder and the mod it started with.
struct LaunchScope {
	std::filesystem::path    gameDirectory; // empty: the launcher named none
	std::string              activeMod;     // empty: no active mod
	std::vector<std::string> warnings;
};

// UTF-8 value of an environment variable; empty when unset.
using EnvLookup = std::function<std::string(const char* name)>;

[[nodiscard]] EnvLookup ProcessEnvironment();

// The game folder comes from OPENLOADER_GAME_DIR and the mod from OPENLOADER_ACTIVE_MOD.
// A mod name that is not a single folder name is dropped with a warning.
[[nodiscard]] LaunchScope ResolveLaunchScope(const EnvLookup& env);

[[nodiscard]] bool IsValidModName(std::string_view name) noexcept;

struct StartupSettings {
	LoaderSettings           loader;
	std::vector<std::string> warnings;
};

// Builds the startup load settings. The host's [plugins] load_order applies unless the active mod's
// d2rloader/config/d2rloader.toml sets its own; that file's [d2rloader.advanced] suppress_global_extensions
// switches the global scope off. A missing file changes nothing; an unreadable or invalid one is warned about.
[[nodiscard]] StartupSettings ReadStartupSettings(const LaunchScope& launch, const HostSettings& host, uintptr_t imageBase);

}
