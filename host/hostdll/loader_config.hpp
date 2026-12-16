// PRIVATE. The OpenLoader.toml keys the private host itself reads, and the entity pool size they select.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace olp::host {

inline constexpr uint32_t kEntityPoolMinMb = 70u;
inline constexpr uint32_t kEntityPoolMaxMb = 2040u;  // The imm32 is sign-extended at one site, so bytes stay below 2 GiB.
inline constexpr uint32_t kEntityPoolDefaultMb = 70u;
inline constexpr uint32_t kEntityPoolStockBytes = 70u << 20u;

struct LoaderConfig {
    bool allowLan = false;                        // [multiplayer] allow_lan
    bool crashDumps = true;                       // [core] crash_dumps
    bool debugMode = true;                        // [core] debug_mode
    uint32_t entityPoolMb = kEntityPoolDefaultMb; // [core] entity_pool_mb
    bool entityPoolMbExplicit = false;
    std::vector<std::string> warnings;
};

// A missing key keeps its default; a wrong type or invalid TOML keeps it too and adds a warning.
LoaderConfig parseLoaderConfig(std::string_view text) noexcept;

struct GlobalEntityPoolConfig {
    std::optional<uint32_t> entityPoolMb;
    std::vector<std::string> warnings;
};

// Reads only [d2rloader.advanced] entity_pool_mb of the global d2rloader.toml.
GlobalEntityPoolConfig parseGlobalD2rLoaderEntityPool(std::string_view tomlText);

// OpenLoader.toml, then <gameDir>/d2rloader/config/d2rloader.toml (never a mod's), then the default.
uint32_t resolveEntityPoolMb(const LoaderConfig& config, const std::filesystem::path& gameDir,
                             std::vector<std::string>& warnings);

struct EntityPoolPatchSites {
    uintptr_t imm[4] = {0, 0, 0, 0};  // imm32 operand addresses
};

struct EntityPoolResizeResult {
    bool applied = false;               // all 4 sites were patched
    bool noOp = false;                  // the stock size was requested
    bool protectRestoreFailed = false;  // patch applied, but restoring page protection failed
    uint32_t effectiveMb = kEntityPoolDefaultMb;
    std::string diagnostic;
};

// Patches all 4 sites or none; each must still hold its stock instruction.
EntityPoolResizeResult applyEntityPoolResize(const EntityPoolPatchSites& sites, uint32_t poolMb);

}  // namespace olp::host
