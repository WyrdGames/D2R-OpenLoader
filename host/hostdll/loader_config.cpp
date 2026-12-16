// PRIVATE. Reads the host's own keys out of OpenLoader.toml and applies the entity pool size.

#include "loader_config.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>

namespace olp::host {
namespace {

constexpr uintmax_t kGlobalConfigMaxBytes = 1u << 20u;

void readBool(const toml::table& doc, std::string_view table, std::string_view key, bool& out,
              std::vector<std::string>& warnings) {
    const toml::node* node = doc[table][key].node();
    if (!node) return;
    if (const auto* value = node->as_boolean()) out = value->get();
    else warnings.push_back("[" + std::string(table) + "] " + std::string(key) + " is not a boolean; using the default");
}

std::optional<uint32_t> readEntityPoolMb(const toml::node* node, const std::string& label,
                                         std::vector<std::string>& warnings) {
    if (!node) return std::nullopt;
    const auto* value = node->as_integer();
    if (!value) {
        warnings.push_back(label + " is not an integer; ignoring it");
        return std::nullopt;
    }
    const int64_t requested = value->get();
    const int64_t clamped = std::clamp<int64_t>(requested, kEntityPoolMinMb, kEntityPoolMaxMb);
    if (clamped != requested) {
        warnings.push_back(label + " = " + std::to_string(requested) + " is out of range; clamping to [" +
                           std::to_string(kEntityPoolMinMb) + ", " + std::to_string(kEntityPoolMaxMb) +
                           "], using " + std::to_string(clamped));
    }
    return static_cast<uint32_t>(clamped);
}

// The bytes that precede each site's imm32: three `mov edx, imm32` and one `mov qword [rbx+18h], imm32`.
constexpr std::string_view kEntityPoolSiteLeads[4] = {"\xBA", "\xBA", "\x48\xC7\x43\x18", "\xBA"};

std::string checkEntityPoolSites(const EntityPoolPatchSites& sites) {
    for (size_t i = 0; i < std::size(sites.imm); ++i) {
        const std::string site = "imm[" + std::to_string(i) + "]";
        const std::string_view lead = kEntityPoolSiteLeads[i];
        if (sites.imm[i] < lead.size()) return site + ": no site address";
        if (std::memcmp(reinterpret_cast<const void*>(sites.imm[i] - lead.size()), lead.data(), lead.size()) != 0) {
            return site + ": the instruction bytes before the imm32 are not the stock ones";
        }
        uint32_t value = 0;
        std::memcpy(&value, reinterpret_cast<const void*>(sites.imm[i]), sizeof value);
        if (value != kEntityPoolStockBytes) {
            char found[16] = {};
            std::snprintf(found, sizeof found, "0x%08X", value);
            return site + ": imm32 is " + found + ", not the stock pool size";
        }
    }
    return {};
}

}  // namespace

LoaderConfig parseLoaderConfig(std::string_view text) noexcept {
    LoaderConfig config;
    try {
        const toml::table doc = toml::parse(text);
        readBool(doc, "multiplayer", "allow_lan", config.allowLan, config.warnings);
        readBool(doc, "core", "crash_dumps", config.crashDumps, config.warnings);
        readBool(doc, "core", "debug_mode", config.debugMode, config.warnings);
        if (const auto mb = readEntityPoolMb(doc["core"]["entity_pool_mb"].node(), "[core] entity_pool_mb",
                                             config.warnings)) {
            config.entityPoolMb = *mb;
            config.entityPoolMbExplicit = true;
        }
    } catch (const toml::parse_error& e) {
        config.warnings.push_back("OpenLoader.toml parse error: " + std::string(e.description()) + "; using the defaults");
    } catch (...) {
        config.warnings.push_back("OpenLoader.toml could not be parsed; using the defaults");
    }
    return config;
}

GlobalEntityPoolConfig parseGlobalD2rLoaderEntityPool(std::string_view tomlText) {
    GlobalEntityPoolConfig config;
    try {
        const toml::table doc = toml::parse(tomlText);
        config.entityPoolMb = readEntityPoolMb(doc["d2rloader"]["advanced"]["entity_pool_mb"].node(),
                                               "d2rloader.toml [d2rloader.advanced] entity_pool_mb", config.warnings);
    } catch (const toml::parse_error& e) {
        config.warnings.push_back("d2rloader.toml parse error: " + std::string(e.description()) + "; ignoring it");
    }
    return config;
}

uint32_t resolveEntityPoolMb(const LoaderConfig& config, const std::filesystem::path& gameDir,
                             std::vector<std::string>& warnings) {
    if (config.entityPoolMbExplicit) return config.entityPoolMb;
    if (gameDir.empty()) return kEntityPoolDefaultMb;

    const std::filesystem::path path = gameDir / "d2rloader" / "config" / "d2rloader.toml";
    const auto ignore = [&](const std::string& why) {
        const std::u8string name = path.u8string();
        warnings.push_back(std::string(name.begin(), name.end()) + " " + why + "; ignoring it");
        return kEntityPoolDefaultMb;
    };
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(path, ec);
    if (status.type() == std::filesystem::file_type::not_found) return kEntityPoolDefaultMb;
    if (ec) return ignore("cannot be inspected (" + ec.message() + ")");
    if (!std::filesystem::is_regular_file(status)) return ignore("is not a regular file");
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) return ignore("cannot be sized (" + ec.message() + ")");
    if (size > kGlobalConfigMaxBytes) return ignore("is larger than 1 MiB");
    std::string text(static_cast<size_t>(size), '\0');
    std::ifstream in(path, std::ios::binary);
    if (!in || !in.read(text.data(), static_cast<std::streamsize>(text.size()))) return ignore("cannot be read");

    const GlobalEntityPoolConfig global = parseGlobalD2rLoaderEntityPool(text);
    warnings.insert(warnings.end(), global.warnings.begin(), global.warnings.end());
    return global.entityPoolMb.value_or(kEntityPoolDefaultMb);
}

EntityPoolResizeResult applyEntityPoolResize(const EntityPoolPatchSites& sites, uint32_t poolMb) {
    EntityPoolResizeResult result;
    if (poolMb <= kEntityPoolDefaultMb) {
        result.noOp = true;
        result.diagnostic = "stock 70 MiB (no-op)";
        return result;
    }
    const uint32_t mb = std::min(poolMb, kEntityPoolMaxMb);
    result.diagnostic = checkEntityPoolSites(sites);
    if (!result.diagnostic.empty()) return result;

#ifdef _WIN32
    DWORD original[4] = {};
    DWORD restoreError = ERROR_SUCCESS;
    // Reverse order, so sites sharing a page end with the protection it had before the first change.
    const auto restore = [&](size_t count) {
        while (count-- > 0) {
            DWORD previous = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(sites.imm[count]), sizeof(uint32_t), original[count],
                                &previous)) {
                restoreError = GetLastError();
            }
        }
    };
    for (size_t i = 0; i < std::size(sites.imm); ++i) {
        if (!VirtualProtect(reinterpret_cast<void*>(sites.imm[i]), sizeof(uint32_t), PAGE_EXECUTE_READWRITE,
                            &original[i])) {
            const DWORD error = GetLastError();
            restore(i);
            result.diagnostic = "imm[" + std::to_string(i) + "]: VirtualProtect failed (" + std::to_string(error) + ")";
            return result;
        }
    }
    const uint32_t bytes = mb << 20u;
    for (const uintptr_t imm : sites.imm) std::memcpy(reinterpret_cast<void*>(imm), &bytes, sizeof bytes);
    restore(std::size(sites.imm));
    for (const uintptr_t imm : sites.imm) {
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(imm), sizeof(uint32_t));
    }
    result.applied = true;
    result.effectiveMb = mb;
    result.diagnostic = "patched 4/4 sites";
    if (restoreError != ERROR_SUCCESS) {
        result.protectRestoreFailed = true;
        result.diagnostic += "; restoring page protection failed (" + std::to_string(restoreError) + ")";
    }
#else
    result.diagnostic = "entity pool patching needs Windows";
#endif
    return result;
}

}  // namespace olp::host
