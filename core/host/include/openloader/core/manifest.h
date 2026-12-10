#pragma once

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>

#include <openloader/api.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace openloader::core {

inline constexpr uint32_t MinPluginAbi = D2RL_PLUGIN_MIN_ABI_VERSION; // 2
inline constexpr uint32_t MaxPluginAbi = 5; // ABI 5 plugins load through the compat adapter; ABI 6 is refused
inline constexpr uint32_t PluginInfoMinimumSize = D2RL::PluginInfoRequiredSize; // 0x34

// Reads the first 32 bits of RT_RCDATA resource 0x03e9 from a resource-only
// mapping of the DLL. nullopt when the mapping, resource or 4 bytes are missing.
[[nodiscard]] std::optional<uint32_t> ReadManifestAbi(const std::wstring& path);

// What a resource-only mapping shows without running any of the DLL's code.
struct ImageFacts {
	bool                    mapped = false;
	std::optional<uint32_t> manifestAbi;              // as ReadManifestAbi
	bool                    exportsOpenQuery = false; // the export table names ol_plugin_query
};
[[nodiscard]] ImageFacts ReadImageFacts(const std::wstring& path);

// Reads RT_RCDATA 0x03ea from a loaded module. The resource must hold 1 byte to
// 1 MiB of text without a NUL byte. Returns false with an error message when
// present but invalid; returns true with present=false when absent.
struct EmbeddedConfig {
	bool        present = false;
	std::string text;
};
[[nodiscard]] bool ReadEmbeddedConfig(void* module, EmbeddedConfig& config, std::string& error);

struct InfoCheck {
	bool              ok = false;
	std::string       title;
	std::string       detail;
	D2RL::PluginFlags flags = D2RL::PluginFlags::None; // role-normalized for ABI 2
};

// ValidatePluginInfo. Checks run in the reference order: presence,
// size >= 0x34, id present and well formed, ABI 2..4, name and author present,
// reserved id, ModScopedOnly in global scope, execution role, unknown flags.
[[nodiscard]] InfoCheck ValidatePluginInfo(const D2RL::PluginInfo* info, D2RL::LoadScope scope);

// Checks an ol_plugin_query result: presence, V1 size, id, API version, dependency array.
[[nodiscard]] InfoCheck ValidateOpenManifest(const ol_plugin_manifest* manifest);

// Owns a module handle and frees it on destruction.
class ModuleHandle {
public:
	ModuleHandle() noexcept = default;
	explicit ModuleHandle(void* module) noexcept : module_(module) {}
	ModuleHandle(ModuleHandle&& other) noexcept : module_(other.Release()) {}
	ModuleHandle& operator=(ModuleHandle&& other) noexcept;
	ModuleHandle(const ModuleHandle&)            = delete;
	ModuleHandle& operator=(const ModuleHandle&) = delete;
	~ModuleHandle();

	[[nodiscard]] void* Get() const noexcept { return module_; }
	void* Release() noexcept {
		void* module = module_;
		module_      = nullptr;
		return module;
	}
	void Reset() noexcept;

private:
	void* module_ = nullptr;
};

enum class PluginKind {
	Abi,     // PluginSDK ABI 2..5: D2RLoaderGetPluginInfo / D2RLoaderLoadPlugin
	OpenApi, // Open API v1: ol_plugin_query / ol_plugin_load / ol_plugin_unload
};

struct OpenApiEntry {
	ol_plugin_query_fn        query    = nullptr;
	ol_plugin_load_fn         load     = nullptr;
	ol_plugin_unload_fn       unload   = nullptr;
	const ol_plugin_manifest* manifest = nullptr; // valid while the module is mapped
};

struct PluginCandidate {
	PluginKind              kind = PluginKind::Abi;
	OpenApiEntry            open; // set for PluginKind::OpenApi
	ModuleHandle            module;
	D2RL::GetPluginInfoFn   getInfo = nullptr;
	D2RL::LoadPluginFn      load    = nullptr;
	D2RL::UnloadPluginFn    unload  = nullptr;
	const D2RL::PluginInfo* info    = nullptr;
	std::string             id;
	std::wstring            path;
	D2RL::LoadScope         scope          = D2RL::LoadScope::Mod;
	size_t                  discoveryIndex = 0;
	uint32_t                manifestAbi    = 0;
	D2RL::PluginFlags       flags          = D2RL::PluginFlags::None;
};

enum class ProbeOutcome {
	Accepted,
	Rejected, // manifest, exports, metadata, Open API query result or duplicate id
	Failed,   // LoadLibraryW failed
	Skipped,  // global candidate whose id is already loaded from the mod scope
};

struct ProbeResult {
	ProbeOutcome                   outcome = ProbeOutcome::Rejected;
	std::string                    title;
	std::string                    detail;
	std::optional<PluginCandidate> candidate;
};

// Returns the scope of an already loaded plugin with this id.
using LoadedScopeLookup = std::function<std::optional<D2RL::LoadScope>(std::string_view id)>;

// ProbePluginCandidate.
[[nodiscard]] ProbeResult ProbePluginCandidate(const std::wstring& path, D2RL::LoadScope scope, size_t discoveryIndex,
                                               const LoadedScopeLookup& loadedScope);

}
