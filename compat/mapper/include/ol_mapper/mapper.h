/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_MAPPER_H
#define OL_MAPPER_MAPPER_H

#include "ol_mapper/pe_defs.h"
#include "ol_mapper/handoff.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ol::mapper {

inline constexpr int kExitOk                   = 0;
inline constexpr int kExitUsage                = 1;
inline constexpr int kExitProfile              = 2;
inline constexpr int kExitHashMismatch         = 10;
inline constexpr int kExitBuildMismatch        = 11;
inline constexpr int kExitManifestParse        = 12;
inline constexpr int kExitKeyMismatch          = 13;
inline constexpr int kExitGameData             = 14;  // --game-dir has no usable .build.info or CASC Data/
inline constexpr int kExitBuildMetadata        = 15;  // .build.info and Data/ describe different builds
inline constexpr int kExitDataBuildRefused     = 16;  // data build refused by the data policy
inline constexpr int kExitVirtualAlloc         = 20;
inline constexpr int kExitSectionMap           = 21;
inline constexpr int kExitRelocError           = 22;
inline constexpr int kExitImportDll            = 23;
inline constexpr int kExitImportFunc           = 24;
inline constexpr int kExitValidation           = 25;
inline constexpr int kExitStaticTls            = 26;
inline constexpr int kExitCoreLoad             = 30;
inline constexpr int kExitCoreMissing          = 31;
inline constexpr int kExitCoreAttach           = 32;
inline constexpr int kExitUnhandledException   = 99;

#ifdef _WIN32

struct MappedImage {
    void*    base{nullptr};
    uint32_t sizeOfImage{};
    bool     functionTableAdded{false};
    bool     tlsBound{false};
};

struct MapResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
    MappedImage image;
};

MapResult mapPe64(const std::vector<uint8_t>& fileData,
                  const ParsedImage& img,
                  const HandoffProfile* profile);

void freeMappedImage(MappedImage& mapped, const ParsedImage& img);

int launcherMain(int argc, const char* const* argv);

#endif // _WIN32

} // namespace ol::mapper

#endif
