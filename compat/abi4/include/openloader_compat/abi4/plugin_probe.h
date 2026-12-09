#pragma once

// Finds out whether a plugin DLL is an ABI 4/5 plugin this core can bind.
// Kept free of SDK headers: the layouts used here (resource id, the first two
// PluginInfo fields, the export names) are checked against the vendored SDK
// in sdk_asserts.cpp of each ABI library.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace openloader::internal::compat {

inline constexpr uint32_t kManifestResourceId = 1001;

struct AbiRange {
    uint32_t min = 0;
    uint32_t max = 0;
    [[nodiscard]] constexpr bool contains(uint32_t abi) const noexcept { return abi >= min && abi <= max; }
};

// The plugin's manifest resource is one 32-bit ABI number; larger payloads
// carry it first. Absent or shorter than 4 bytes: no ABI.
[[nodiscard]] std::optional<uint32_t> parseManifestAbi(const void* data, size_t size) noexcept;

enum class ProbeStatus : uint8_t {
    Ok,
    NoManifest,
    AbiTooOld,
    AbiTooNew,
    LoadFailed,
    MissingEntryPoints,
    InfoUnavailable,
    InfoAbiMismatch,
};

[[nodiscard]] const char* probeStatusName(ProbeStatus status) noexcept;

// The plugin's three exports. Pointers are raw: info is a D2RL::PluginInfo,
// the context a D2RL::PluginContext. unload may be null (optional export).
struct PluginEntryPoints {
    const void*(__cdecl* getInfo)() noexcept = nullptr;
    bool(__cdecl* load)(const void* context) noexcept = nullptr;
    void(__cdecl* unload)() noexcept = nullptr;
};

struct PluginProbe {
    ProbeStatus status = ProbeStatus::NoManifest;
    uint32_t manifestAbi = 0; // 0 when the DLL has no manifest
    uint32_t infoAbi = 0;     // the plugin info's abiVersion, 0 when not read
    void* module = nullptr;   // HMODULE, loaded only when status is Ok
    PluginEntryPoints entry;
    const void* info = nullptr; // valid while the module stays loaded
};

// Reads the manifest ABI from the DLL's resources without running it.
[[nodiscard]] std::optional<uint32_t> readManifestAbi(const wchar_t* path) noexcept;

// Manifest check, then load, exports, plugin info. The DLL stays loaded only
// when the status is Ok; the caller frees it with releaseProbe.
[[nodiscard]] PluginProbe probePlugin(const wchar_t* path, AbiRange range) noexcept;
void releaseProbe(PluginProbe& probe) noexcept;

} // namespace openloader::internal::compat
