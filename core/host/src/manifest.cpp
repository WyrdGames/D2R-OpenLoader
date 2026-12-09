#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/log.h>
#include <openloader/core/manifest.h>
#include <openloader/core/plugin_id.h>

#include <D2RLPlugin/resource.h>

#include <cstdio>
#include <cstring>

#include "seh.h"

namespace openloader::core {

namespace {

constexpr DWORD ResourceOnlyMapping = LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE; // 0x60
constexpr DWORD MaxEmbeddedConfigSize = 1024 * 1024;

template <typename... Args>
std::string Format(const char* format, Args... args) {
	char buffer[512] {};
	std::snprintf(buffer, sizeof(buffer), format, args...);
	return buffer;
}

const char* ScopeName(D2RL::LoadScope scope) noexcept {
	return scope == D2RL::LoadScope::Mod ? "mod" : "global";
}

bool HasText(const char* text) noexcept {
	return text != nullptr && text[0] != '\0';
}

InfoCheck Reject(std::string title, std::string detail) {
	InfoCheck check;
	check.title  = std::move(title);
	check.detail = std::move(detail);
	return check;
}

std::string DescribeWindowsError(DWORD error) {
	char*       message = nullptr;
	const DWORD length  = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
	                                     nullptr, error, 0, reinterpret_cast<char*>(&message), 0, nullptr);
	std::string text;
	if (length != 0 && message != nullptr) {
		text.assign(message, length);
		while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ' || text.back() == '.')) {
			text.pop_back();
		}
	}
	if (message != nullptr) {
		LocalFree(message);
	}
	return text.empty() ? Format("Windows error %lu", error) : Format("Windows error %lu (%s)", error, text.c_str());
}

ProbeResult Outcome(ProbeOutcome outcome, std::string title, std::string detail) {
	ProbeResult result;
	result.outcome = outcome;
	result.title   = std::move(title);
	result.detail  = std::move(detail);
	return result;
}

}

std::optional<uint32_t> ReadManifestAbi(const std::wstring& path) {
	const HMODULE image = LoadLibraryExW(path.c_str(), nullptr, ResourceOnlyMapping);
	if (image == nullptr) {
		return std::nullopt;
	}
	std::optional<uint32_t> abi;
	if (const HRSRC resource = FindResourceW(image, MAKEINTRESOURCEW(D2RL_PLUGIN_MANIFEST_RESOURCE_ID), MAKEINTRESOURCEW(10))) {
		const HGLOBAL loaded = LoadResource(image, resource);
		const void*   data   = loaded != nullptr ? LockResource(loaded) : nullptr;
		if (data != nullptr && SizeofResource(image, resource) >= sizeof(uint32_t)) {
			uint32_t value = 0;
			std::memcpy(&value, data, sizeof(value));
			abi = value;
		}
	}
	FreeLibrary(image);
	return abi;
}

bool ReadEmbeddedConfig(void* module, EmbeddedConfig& config, std::string& error) {
	config = {};
	const auto  handle   = static_cast<HMODULE>(module);
	const HRSRC resource = FindResourceW(handle, MAKEINTRESOURCEW(D2RL_PLUGIN_CONFIG_RESOURCE_ID), MAKEINTRESOURCEW(10));
	if (resource == nullptr) {
		return true;
	}
	const DWORD   size   = SizeofResource(handle, resource);
	const HGLOBAL loaded = LoadResource(handle, resource);
	const char*   data   = loaded != nullptr ? static_cast<const char*>(LockResource(loaded)) : nullptr;
	if (data == nullptr || size == 0 || size > MaxEmbeddedConfigSize || std::memchr(data, 0, size) != nullptr) {
		error = "OpenLoader could not read the plugin's embedded config";
		return false;
	}
	config.present = true;
	config.text.assign(data, size);
	return true;
}

InfoCheck ValidatePluginInfo(const D2RL::PluginInfo* info, D2RL::LoadScope scope) {
	constexpr const char* InvalidInfo = "Plugin information is missing or invalid";
	if (info == nullptr) {
		return Reject(InvalidInfo, "The plugin did not provide its plugin information");
	}
	if (info->infoSize < PluginInfoMinimumSize) {
		return Reject(InvalidInfo, Format("The plugin information is incomplete (%u bytes; expected at least %u)", info->infoSize,
		                                  PluginInfoMinimumSize));
	}
	if (!HasText(info->id)) {
		return Reject(InvalidInfo, "The plugin is missing its id");
	}
	if (!IsValidPluginId(info->id)) {
		return Reject("Plugin id is invalid", "Use only lowercase letters, numbers, '.', '_' or '-'");
	}
	if (info->abiVersion < MinPluginAbi) {
		return Reject("Plugin is too old",
		              Format("Plugin ABI %u is too old; OpenLoader requires ABI %u or newer", info->abiVersion, MinPluginAbi));
	}
	if (info->abiVersion > MaxPluginAbi) {
		return Reject("Plugin needs a newer OpenLoader version",
		              Format("Plugin ABI %u; this OpenLoader supports up to ABI %u", info->abiVersion, MaxPluginAbi));
	}
	if (!HasText(info->name) || !HasText(info->author)) {
		return Reject(InvalidInfo, "The plugin is missing one of: id, name, or author");
	}
	if (IsReservedPluginId(info->id)) {
		return Reject("Plugin id is reserved by OpenLoader", Format("The id '%s' cannot be used by third-party plugins", info->id));
	}
	if (scope == D2RL::LoadScope::Global && D2RL::HasFlag(info->flags, D2RL::PluginFlags::ModScopedOnly)) {
		return Reject("Plugin is mod-only", "Move it into the active mod's OpenLoader plugins folder");
	}
	const D2RL::PluginFlags flags = D2RL::NormalizePluginFlagsForAbiVersion(info->abiVersion, info->flags);
	if (D2RL::PluginRoleValue(flags) == 0) {
		return Reject("Plugin execution role is invalid", "Set exactly one role: client, server, or shared");
	}
	if (!D2RL::HasOnlyKnownPluginFlags(flags)) {
		return Reject("Plugin flags are invalid", "The plugin uses flags this OpenLoader version does not recognize");
	}
	InfoCheck check;
	check.ok    = true;
	check.flags = flags;
	return check;
}

ModuleHandle& ModuleHandle::operator=(ModuleHandle&& other) noexcept {
	if (this != &other) {
		Reset();
		module_ = other.Release();
	}
	return *this;
}

ModuleHandle::~ModuleHandle() {
	Reset();
}

void ModuleHandle::Reset() noexcept {
	if (module_ != nullptr) {
		FreeLibrary(static_cast<HMODULE>(module_));
		module_ = nullptr;
	}
}

ProbeResult ProbePluginCandidate(const std::wstring& path, D2RL::LoadScope scope, size_t discoveryIndex,
                                 const LoadedScopeLookup& loadedScope) {
	const std::optional<uint32_t> manifestAbi = ReadManifestAbi(path);
	if (!manifestAbi) {
		return Outcome(ProbeOutcome::Rejected, "Plugin is not compatible with this OpenLoader version",
		               "This looks like an old alpha plugin. Update the plugin before using it");
	}
	if (*manifestAbi < MinPluginAbi) {
		// The reference probe reuses the missing-manifest title here.
		return Outcome(ProbeOutcome::Rejected, "Plugin is not compatible with this OpenLoader version",
		               Format("Plugin ABI %u is too old; OpenLoader requires ABI %u or newer", *manifestAbi, MinPluginAbi));
	}
	if (*manifestAbi > MaxPluginAbi) {
		return Outcome(ProbeOutcome::Rejected, "Plugin needs a newer OpenLoader version",
		               Format("Plugin ABI %u; this OpenLoader supports up to ABI %u", *manifestAbi, MaxPluginAbi));
	}

	ModuleHandle module(LoadLibraryW(path.c_str()));
	if (module.Get() == nullptr) {
		return Outcome(ProbeOutcome::Failed, "Windows could not load the plugin", DescribeWindowsError(GetLastError()));
	}
	const auto handle  = static_cast<HMODULE>(module.Get());
	const auto getInfo = reinterpret_cast<D2RL::GetPluginInfoFn>(reinterpret_cast<void*>(GetProcAddress(handle, D2RL_PLUGIN_GET_INFO_EXPORT)));
	const auto load    = reinterpret_cast<D2RL::LoadPluginFn>(reinterpret_cast<void*>(GetProcAddress(handle, D2RL_PLUGIN_LOAD_EXPORT)));
	const auto unload  = reinterpret_cast<D2RL::UnloadPluginFn>(reinterpret_cast<void*>(GetProcAddress(handle, D2RL_PLUGIN_UNLOAD_EXPORT)));
	if (getInfo == nullptr || load == nullptr) {
		return Outcome(ProbeOutcome::Rejected, "Plugin is missing required entry points",
		               "The plugin must provide D2RLoaderGetPluginInfo and D2RLoaderLoadPlugin");
	}

	const D2RL::PluginInfo* info = nullptr;
	if (detail::GuardedGetInfo(getInfo, &info) != detail::CallStatus::Ok) {
		info = nullptr;
	}
	InfoCheck check = ValidatePluginInfo(info, scope);
	if (!check.ok) {
		return Outcome(ProbeOutcome::Rejected, std::move(check.title), std::move(check.detail));
	}

	if (loadedScope) {
		if (const auto existing = loadedScope(info->id)) {
			if (scope == D2RL::LoadScope::Global && *existing == D2RL::LoadScope::Mod) {
				return Outcome(ProbeOutcome::Skipped, "mod version already active",
				               Format("The active mod already loaded plugin '%s'", info->id));
			}
			return Outcome(ProbeOutcome::Rejected, "Another plugin with this id is already loaded",
			               Format("Plugin id '%s' is already in use by a %s plugin", info->id, ScopeName(*existing)));
		}
	}

	ProbeResult result;
	result.outcome = ProbeOutcome::Accepted;
	PluginCandidate candidate;
	candidate.module         = std::move(module);
	candidate.getInfo        = getInfo;
	candidate.load           = load;
	candidate.unload         = unload;
	candidate.info           = info;
	candidate.id             = info->id;
	candidate.path           = path;
	candidate.scope          = scope;
	candidate.discoveryIndex = discoveryIndex;
	candidate.manifestAbi    = *manifestAbi;
	candidate.flags          = check.flags;
	result.candidate.emplace(std::move(candidate));
	return result;
}

}
