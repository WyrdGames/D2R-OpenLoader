#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/discovery.h>
#include <openloader/core/log.h>

#include <algorithm>

namespace openloader::core {

ScopeLayout ResolveScope(const LoaderSettings& settings, D2RL::LoadScope scope) {
	ScopeLayout layout;
	if (scope == D2RL::LoadScope::Mod) {
		layout.root = settings.gameDirectory / L"mods" / std::filesystem::path(Widen(settings.activeMod));
	} else {
		layout.root = settings.gameDirectory;
	}
	layout.loaderDirectory = layout.root / L"d2rloader";
	layout.pluginDirectory = layout.loaderDirectory / L"plugins";
	layout.configDirectory = layout.loaderDirectory / L"config";
	layout.logDirectory    = layout.loaderDirectory / L"logs";
	return layout;
}

ScopeGate GetScopeGate(const LoaderSettings& settings, D2RL::LoadScope scope) noexcept {
	if (scope == D2RL::LoadScope::Mod) {
		if (settings.activeMod.empty()) {
			return ScopeGate::NoActiveMod;
		}
		return settings.allowModExtensions ? ScopeGate::Enabled : ScopeGate::DisabledBySettings;
	}
	if (!settings.allowGlobalExtensions) {
		return ScopeGate::DisabledBySettings;
	}
	return settings.modDisablesGlobal ? ScopeGate::DisabledByMod : ScopeGate::Enabled;
}

const char* DescribeScopeGate(ScopeGate gate, D2RL::LoadScope scope) noexcept {
	switch (gate) {
	case ScopeGate::Enabled:
		return "enabled";
	case ScopeGate::NoActiveMod:
		return "no mod is active";
	case ScopeGate::DisabledBySettings:
		return scope == D2RL::LoadScope::Mod
		           ? "mod plugins and patches are disabled by allow_mod_extensions = false; enable it in OpenLoader.toml [plugins], "
		             "or, if that file does not set it, in d2rloader/config/d2rloader.toml [d2rloader.advanced]"
		           : "global plugins and patches are disabled in OpenLoader settings";
	case ScopeGate::DisabledByMod:
		return "the active mod disables global plugins and patches";
	}
	return "unknown";
}

EnumerationResult EnumeratePluginDlls(const std::filesystem::path& directory) {
	EnumerationResult result;
	// Joined as text with one backslash, as the reference walk does, so a
	// directory with a trailing separator yields the same strings.
	const std::wstring prefix  = directory.native() + L"\\";
	const std::wstring pattern = prefix + L"*.dll";
	WIN32_FIND_DATAW   data {};
	HANDLE             find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
	if (find == INVALID_HANDLE_VALUE) {
		const DWORD error = GetLastError();
		if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
			result.ok           = false;
			result.windowsError = error;
		}
		return result;
	}
	do {
		if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
			result.files.emplace_back(prefix + data.cFileName);
		}
	} while (FindNextFileW(find, &data));
	const DWORD error = GetLastError();
	FindClose(find);
	if (error != ERROR_NO_MORE_FILES) {
		result.ok           = false;
		result.windowsError = error;
		result.files.clear();
		return result;
	}
	SortPluginPaths(result.files);
	return result;
}

void SortPluginPaths(std::vector<std::filesystem::path>& paths) {
	std::sort(paths.begin(), paths.end(),
	          [](const std::filesystem::path& lhs, const std::filesystem::path& rhs) { return lhs.native() < rhs.native(); });
}

}
