#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/log.h>
#include <openloader/core/manifest.h>
#include <openloader/core/plugin_id.h>

#include <D2RLPlugin/resource.h>

#include <cstdio>
#include <cstring>
#include <mutex>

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

const uint8_t* ResolvePeRva(const uint8_t* base, bool isDatafile, uint32_t imageSize, uint32_t sizeOfHeaders,
                            size_t mappedSize, const IMAGE_SECTION_HEADER* sections, uint16_t sectionCount,
                            uint64_t rva, uint64_t size) noexcept {
	if (!isDatafile) {
		return (rva <= imageSize && size <= imageSize - rva) ? base + rva : nullptr;
	}
	if (rva < sizeOfHeaders && size <= sizeOfHeaders - rva && rva <= mappedSize && size <= mappedSize - rva) {
		return base + rva;
	}
	for (uint16_t i = 0; i < sectionCount; ++i) {
		const IMAGE_SECTION_HEADER& sec = sections[i];
		if (sec.PointerToRawData == 0 || sec.SizeOfRawData == 0 || rva < sec.VirtualAddress) {
			continue;
		}
		const uint64_t delta = rva - sec.VirtualAddress;
		if (delta > sec.SizeOfRawData || size > sec.SizeOfRawData - delta) {
			continue;
		}
		const uint64_t offset = uint64_t {sec.PointerToRawData} + delta;
		if (offset <= mappedSize && size <= mappedSize - offset) {
			return base + offset;
		}
		return nullptr;
	}
	return nullptr;
}

bool ImageExportsNameUnchecked(HMODULE mapping, const char* name) noexcept {
	const auto raw            = reinterpret_cast<uintptr_t>(mapping);
	const bool isImageMapping = (raw & uintptr_t {2}) != 0;
	const bool isDatafile     = !isImageMapping && (raw & uintptr_t {1}) != 0;
	const auto* base          = reinterpret_cast<const uint8_t*>(raw & ~uintptr_t {3});
	size_t      mappedSize    = 0;
	if (isDatafile) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(base, &mbi, sizeof(mbi)) == 0 || mbi.RegionSize < sizeof(IMAGE_DOS_HEADER)) {
			return false;
		}
		mappedSize = mbi.RegionSize;
	}
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0
	    || static_cast<size_t>(dos->e_lfanew) > 0x1000 - sizeof(IMAGE_NT_HEADERS64)) {
		return false;
	}
	if (isDatafile && static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS32) > mappedSize) {
		return false;
	}
	const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE) {
		return false;
	}
	uint32_t                    imageSize     = 0;
	uint32_t                    sizeOfHeaders = 0;
	const IMAGE_DATA_DIRECTORY* directory     = nullptr;
	if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		if (isDatafile && static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > mappedSize) {
			return false;
		}
		if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
			return false;
		}
		imageSize     = nt->OptionalHeader.SizeOfImage;
		sizeOfHeaders = nt->OptionalHeader.SizeOfHeaders;
		directory     = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
	} else if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
		const auto* nt32 = reinterpret_cast<const IMAGE_NT_HEADERS32*>(nt);
		if (nt32->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
			return false;
		}
		imageSize     = nt32->OptionalHeader.SizeOfImage;
		sizeOfHeaders = nt32->OptionalHeader.SizeOfHeaders;
		directory     = &nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
	} else {
		return false;
	}
	const uint16_t sectionCount   = nt->FileHeader.NumberOfSections;
	const uint64_t sectionsOffset = static_cast<uint64_t>(dos->e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader)
	                                + nt->FileHeader.SizeOfOptionalHeader;
	const uint64_t sectionsBytes = uint64_t {sectionCount} * sizeof(IMAGE_SECTION_HEADER);
	if (isDatafile && (sectionsOffset > mappedSize || sectionsBytes > mappedSize - sectionsOffset)) {
		return false;
	}
	const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(base + sectionsOffset);
	if (directory->VirtualAddress == 0) {
		return false;
	}
	const auto* exportsBytes = ResolvePeRva(base, isDatafile, imageSize, sizeOfHeaders, mappedSize, sections, sectionCount,
	                                        directory->VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY));
	if (exportsBytes == nullptr) {
		return false;
	}
	const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(exportsBytes);
	const auto* namesBytes = ResolvePeRva(base, isDatafile, imageSize, sizeOfHeaders, mappedSize, sections, sectionCount,
	                                      exports->AddressOfNames, uint64_t {exports->NumberOfNames} * sizeof(uint32_t));
	if (namesBytes == nullptr) {
		return false;
	}
	const auto*  names  = reinterpret_cast<const uint32_t*>(namesBytes);
	const size_t length = std::strlen(name);
	for (uint32_t i = 0; i < exports->NumberOfNames; ++i) {
		const uint8_t* candidate = ResolvePeRva(base, isDatafile, imageSize, sizeOfHeaders, mappedSize, sections, sectionCount,
		                                        names[i], length + 1);
		if (candidate != nullptr && std::memcmp(candidate, name, length + 1) == 0) {
			return true;
		}
	}
	return false;
}

// Guards PE export inspection against truncated or malformed resource mappings.
bool ImageExportsName(HMODULE mapping, const char* name) noexcept {
#if defined(_MSC_VER)
	__try {
		return ImageExportsNameUnchecked(mapping, name);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	return ImageExportsNameUnchecked(mapping, name);
#endif
}

}

std::optional<uint32_t> ReadManifestAbi(const std::wstring& path) {
	return ReadImageFacts(path).manifestAbi;
}

ImageFacts ReadImageFacts(const std::wstring& path) {
	ImageFacts    facts;
	const HMODULE image = LoadLibraryExW(path.c_str(), nullptr, ResourceOnlyMapping);
	if (image == nullptr) {
		facts.windowsError = GetLastError();
		return facts;
	}
	facts.mapped = true;
	if (const HRSRC resource = FindResourceW(image, MAKEINTRESOURCEW(D2RL_PLUGIN_MANIFEST_RESOURCE_ID), MAKEINTRESOURCEW(10))) {
		const HGLOBAL loaded = LoadResource(image, resource);
		const void*   data   = loaded != nullptr ? LockResource(loaded) : nullptr;
		if (data != nullptr && SizeofResource(image, resource) >= sizeof(uint32_t)) {
			uint32_t value = 0;
			std::memcpy(&value, data, sizeof(value));
			facts.manifestAbi = value;
		}
	}
	facts.exportsOpenQuery = ImageExportsName(image, OL_PLUGIN_QUERY_SYMBOL);
	FreeLibrary(image);
	return facts;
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

InfoCheck ValidateOpenManifest(const OpenManifestCopy& manifest) {
	constexpr const char* Invalid = "Open API plugin manifest is invalid";
	if (!manifest.present) {
		return Reject(Invalid, "ol_plugin_query returned no manifest");
	}
	if (manifest.structSize < OL_PLUGIN_MANIFEST_V1_SIZE) {
		return Reject(Invalid, Format("The manifest is incomplete (%u bytes; expected at least %u)", manifest.structSize,
		                              OL_PLUGIN_MANIFEST_V1_SIZE));
	}
	if (!manifest.hasId || manifest.id[0] == '\0') {
		return Reject(Invalid, "The manifest is missing its id");
	}
	if (!IsValidOpenPluginId(manifest.id)) {
		return Reject("Plugin id is invalid", "Use 1 to 63 of: letters, numbers, '.', '_' or '-'");
	}
	const uint32_t major = OL_VERSION_MAJOR_OF(manifest.apiVersion);
	const uint32_t minor = OL_VERSION_MINOR_OF(manifest.apiVersion);
	if (major < OL_API_VERSION_MAJOR) {
		return Reject("Plugin is too old", Format("Plugin uses Open API %u.%u; OpenLoader requires Open API %u", major, minor,
		                                          OL_API_VERSION_MAJOR));
	}
	if (major > OL_API_VERSION_MAJOR || manifest.apiVersion > OL_API_VERSION) {
		return Reject("Plugin needs a newer OpenLoader version", Format("Plugin uses Open API %u.%u; this OpenLoader supports up to %u.%u",
		                                                                major, minor, OL_API_VERSION_MAJOR, OL_API_VERSION_MINOR));
	}
	if (IsReservedPluginId(manifest.id)) {
		return Reject("Plugin id is reserved by OpenLoader", Format("The id '%s' cannot be used by third-party plugins", manifest.id));
	}
	if (manifest.dependencyCount != 0) {
		if (!manifest.hasDependencies || manifest.dependencyStride < OL_DEPENDENCY_V1_SIZE) {
			return Reject(Invalid, "The manifest's dependency list is missing or too small");
		}
		if (manifest.dependencyCount > OpenDependencyMax) {
			return Reject(Invalid, Format("The manifest lists %u dependencies; at most %u are allowed", manifest.dependencyCount,
			                              OpenDependencyMax));
		}
		if (manifest.dependencyStride > OpenDependencyStrideMax || !manifest.dependenciesCopied) {
			return Reject(Invalid, Format("The manifest's dependency entries are %u bytes; at most %u are allowed",
			                              manifest.dependencyStride, OpenDependencyStrideMax));
		}
		for (uint32_t i = 0; i < manifest.dependencyCount; ++i) {
			const OpenDependencyCopy& dependency = manifest.dependencies[i];
			const bool knownKind = dependency.kind == OL_DEP_REQUIRES || dependency.kind == OL_DEP_AFTER || dependency.kind == OL_DEP_BEFORE;
			if (!knownKind || !dependency.hasId || !IsValidOpenPluginId(dependency.id)) {
				return Reject(Invalid, Format("Dependency %u has an unknown kind or an invalid id", i));
			}
		}
	}
	InfoCheck check;
	check.ok = true;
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

namespace {

// Complete lazy Win32/Wine user32 and win32u builtin-class setup outside the loader lock before mapping plugins.
void WarmUpWin32UiSubsystem() {
	static std::once_flag once;
	std::call_once(once, [] { (void)GetDesktopWindow(); });
}

// A loaded plugin with this id: the global copy steps aside for the mod's, anything else is a conflict.
std::optional<ProbeResult> CheckLoadedId(const std::string& id, D2RL::LoadScope scope, const LoadedScopeLookup& loadedScope) {
	if (!loadedScope) {
		return std::nullopt;
	}
	const auto existing = loadedScope(id);
	if (!existing) {
		return std::nullopt;
	}
	if (scope == D2RL::LoadScope::Global && *existing == D2RL::LoadScope::Mod) {
		return Outcome(ProbeOutcome::Skipped, "mod version already active", Format("The active mod already loaded plugin '%s'", id.c_str()));
	}
	return Outcome(ProbeOutcome::Rejected, "Another plugin with this id is already loaded",
	               Format("Plugin id '%s' is already in use by a %s plugin", id.c_str(), ScopeName(*existing)));
}

ProbeResult ProbeOpenCandidate(const std::wstring& path, D2RL::LoadScope scope, size_t discoveryIndex,
                               const LoadedScopeLookup& loadedScope) {
	WarmUpWin32UiSubsystem();
	ModuleHandle module(LoadLibraryW(path.c_str()));
	if (module.Get() == nullptr) {
		return Outcome(ProbeOutcome::Failed, "Windows could not load the plugin", DescribeWindowsError(GetLastError()));
	}
	const auto   handle = static_cast<HMODULE>(module.Get());
	OpenApiEntry entry;
	entry.query  = reinterpret_cast<ol_plugin_query_fn>(reinterpret_cast<void*>(GetProcAddress(handle, OL_PLUGIN_QUERY_SYMBOL)));
	entry.load   = reinterpret_cast<ol_plugin_load_fn>(reinterpret_cast<void*>(GetProcAddress(handle, OL_PLUGIN_LOAD_SYMBOL)));
	entry.unload = reinterpret_cast<ol_plugin_unload_fn>(reinterpret_cast<void*>(GetProcAddress(handle, OL_PLUGIN_UNLOAD_SYMBOL)));
	if (entry.query == nullptr || entry.load == nullptr) {
		return Outcome(ProbeOutcome::Rejected, "Plugin is missing required entry points",
		               "The plugin must provide ol_plugin_query and ol_plugin_load");
	}
	if (detail::GuardedOpenQuery(entry.query, &entry.manifest) != detail::CallStatus::Ok) {
		// The copy may be partial; only the fault is reported.
		return Outcome(ProbeOutcome::Rejected, "Open API plugin manifest is invalid",
		               Format("ol_plugin_query raised exception 0x%08lx", detail::LastFaultCode()));
	}
	InfoCheck check = ValidateOpenManifest(entry.manifest);
	if (!check.ok) {
		return Outcome(ProbeOutcome::Rejected, std::move(check.title), std::move(check.detail));
	}
	const std::string id = entry.manifest.id;
	if (auto conflict = CheckLoadedId(id, scope, loadedScope)) {
		return std::move(*conflict);
	}

	ProbeResult result;
	result.outcome = ProbeOutcome::Accepted;
	PluginCandidate candidate;
	candidate.kind           = PluginKind::OpenApi;
	candidate.open           = entry;
	candidate.module         = std::move(module);
	candidate.id             = id;
	candidate.path           = path;
	candidate.scope          = scope;
	candidate.discoveryIndex = discoveryIndex;
	result.candidate.emplace(std::move(candidate));
	return result;
}

}

ProbeResult ProbePluginCandidate(const std::wstring& path, D2RL::LoadScope scope, size_t discoveryIndex,
                                 const LoadedScopeLookup& loadedScope) {
	const ImageFacts facts = ReadImageFacts(path);
	if (!facts.mapped) {
		return Outcome(ProbeOutcome::Failed, "Windows could not load the plugin", DescribeWindowsError(facts.windowsError));
	}
	const std::optional<uint32_t> manifestAbi = facts.manifestAbi;
	if (!manifestAbi && facts.exportsOpenQuery) {
		return ProbeOpenCandidate(path, scope, discoveryIndex, loadedScope);
	}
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

	WarmUpWin32UiSubsystem();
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

	if (auto conflict = CheckLoadedId(info->id, scope, loadedScope)) {
		return std::move(*conflict);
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
