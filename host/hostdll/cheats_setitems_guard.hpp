// Cheats menu SetItems null-record crash guard for d2r-91923-clean.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace olp::host {

inline constexpr size_t kCheatsSite1Rva = 0x2951A0u;
inline constexpr size_t kCheatsSite2Rva = 0x2958F2u;
inline constexpr size_t kCheatsSite3Rva = 0x297D7Du;
inline constexpr size_t kCheatsSite4Rva = 0x293C7Cu;

inline constexpr size_t kCheatsSite1Size = 15u;
inline constexpr size_t kCheatsSite2Size = 16u;
inline constexpr size_t kCheatsSite3Size = 19u;
inline constexpr size_t kCheatsSite4Size = 16u;

inline constexpr size_t kCheatsItemDataLookupRva = 0x314180u;
inline constexpr size_t kCheatsSite1ResumeRva = 0x2951AFu;
inline constexpr size_t kCheatsSite1ResetEntryRva = 0x293630u;
inline constexpr size_t kCheatsSite1EpilogueRva = 0x29548Cu;
inline constexpr size_t kCheatsSite2ResumeRva = 0x295902u;
inline constexpr size_t kCheatsSite2LoopContinueRva = 0x295A9Au;
inline constexpr size_t kCheatsSite3SkipEmptyRva = 0x298378u;
inline constexpr size_t kCheatsSite3TreeEmptyRva = 0x297DD8u;
inline constexpr size_t kCheatsSite3LoopBodyRva = 0x297D90u;
inline constexpr size_t kCheatsSite4BuildSetCommandRva = 0x293710u;
inline constexpr size_t kCheatsSite4ResumeRva = 0x293C8Cu;
inline constexpr size_t kCheatsSite4EmptyResetRva = 0x293CA0u;

struct CheatsSetItemsGuardTargets {
    size_t site1Rva = kCheatsSite1Rva;
    size_t site2Rva = kCheatsSite2Rva;
    size_t site3Rva = kCheatsSite3Rva;
    size_t site4Rva = kCheatsSite4Rva;

    uint64_t itemDataLookup = 0;
    uint64_t site1Resume = 0;
    uint64_t site1ResetEntry = 0;
    uint64_t site1Epilogue = 0;
    uint64_t site2Resume = 0;
    uint64_t site2LoopContinue = 0;
    uint64_t site3SkipEmpty = 0;
    uint64_t site3TreeEmpty = 0;
    uint64_t site3LoopBody = 0;
    uint64_t site4BuildSetCommand = 0;
    uint64_t site4Resume = 0;
    uint64_t site4EmptyReset = 0;
};

CheatsSetItemsGuardTargets makeDefaultCheatsSetItemsGuardTargets(uint8_t* imageBase) noexcept;

// Verifies all four site byte sequences before mutating anything; customTargets nullptr uses imageBase + default RVAs.
bool installCheatsSetItemsGuard(uint8_t* imageBase, size_t imageSize,
                                const CheatsSetItemsGuardTargets* customTargets, std::string& diag);

// Pass skipRestoreOnExit=true during ExitProcess teardown so dying threads never race with restored bytes or a freed cave.
void uninstallCheatsSetItemsGuard(bool skipRestoreOnExit) noexcept;

}  // namespace olp::host
