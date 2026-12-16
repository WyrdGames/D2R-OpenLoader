// PRIVATE. Two-stage fail-closed in-image .olovl runtime patch engine for d2r-91923-clean.exe.
#pragma once

#include "clean91923_table.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace olp::clean91923 {

struct ApplyStats {
    uint32_t compatExportsResolved = 0;
    uint32_t thunksEmitted = 0;
    uint32_t textPatchesApplied = 0;
    uint32_t dataBytePatchesApplied = 0;
    uint32_t rdataPtrSlotsWritten = 0;
    uint32_t dataPtrSlotsWritten = 0;
    uint32_t kernel32IatOverrides = 0;
    uint32_t caveRelocsApplied = 0;
    uint32_t textRelocsApplied = 0;
};

struct AppliedState {
    uint8_t*              imageBase = nullptr;
    size_t                imageSize = 0;
    std::vector<uint64_t> resolvedCompatExports;
    uint64_t              resolvedKernel32Exports[8] = {};
    uint64_t              savedKernel32Iat[8] = {};
    uint32_t              savedKernel32Count = 0;
    bool                  prepared = false;
    bool                  applied = false;
};

using OrdinalResolverFn = void* (*)(void* ctx, uint16_t ordinal);
using NameResolverFn    = void* (*)(void* ctx, const char* name);

// Stage 1 (read-only): validates PE headers/.olovl, resolves compat/KERNEL32 exports, and verifies clean bytes/slots.
bool preparePatches(uint8_t* imageBase, size_t imageSize, void* compatModule,
                    const PatchTable& table, AppliedState& state, std::string& err);

bool preparePatchesWithResolver(uint8_t* imageBase, size_t imageSize,
                                void* resolverCtx, OrdinalResolverFn resolveOrdinal, NameResolverFn resolveName,
                                const PatchTable& table, AppliedState& state, std::string& err);

// Stage 2 (atomic write): populates .olovl (IAT, 6-byte thunks, relocated cave), writes patches/relocs, and flushes icache.
bool commitPatches(const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err);

// Convenience wrappers for standalone tests (calls preparePatches* + commitPatches).
bool applyPatches(uint8_t* imageBase, size_t imageSize, void* compatModule,
                  const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err);

bool applyPatchesWithResolver(uint8_t* imageBase, size_t imageSize,
                              void* resolverCtx, OrdinalResolverFn resolveOrdinal, NameResolverFn resolveName,
                              const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err);

// Restores patched .text/.rdata/.data bytes/slots to clean values and clears .olovl; never call with live game threads.
bool unapplyPatches(const PatchTable& table, AppliedState& state, std::string& err) noexcept;

}  // namespace olp::clean91923
