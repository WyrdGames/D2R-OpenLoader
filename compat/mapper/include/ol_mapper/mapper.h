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
inline constexpr int kExitImageMap             = 20;
inline constexpr int kExitSectionMap           = 21;
inline constexpr int kExitRelocError           = 22;
inline constexpr int kExitImportDll            = 23;
inline constexpr int kExitImportFunc           = 24;
inline constexpr int kExitValidation           = 25;
inline constexpr int kExitStaticTls            = 26;
inline constexpr int kExitImageVerify          = 27;
inline constexpr int kExitIdentity             = 28;
inline constexpr int kExitCoreLoad             = 30;
inline constexpr int kExitCoreMissing          = 31;
inline constexpr int kExitCoreAttach           = 32;
inline constexpr int kExitUnhandledException   = 99;

#ifdef _WIN32

// Move-only; `bytes` are read through `handle`, which denies writers while it is open.
struct ImageFile {
    void*                handle{nullptr};
    std::wstring         widePath;
    std::vector<uint8_t> bytes;

    ImageFile() = default;
    ImageFile(ImageFile&& other) noexcept;
    ImageFile& operator=(ImageFile&& other) noexcept;
    ImageFile(const ImageFile&) = delete;
    ImageFile& operator=(const ImageFile&) = delete;
    ~ImageFile();
};

struct ImageFileResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
    ImageFile   file;
};

ImageFileResult openImageFile(const std::string& utf8Path);

struct MappedImage {
    void*    base{nullptr};
    uint32_t sizeOfImage{};
    bool     functionTableAdded{false};
    bool     tlsBound{false};
    void*    file{nullptr};
    bool     identityAligned{false};
    void*    identityPrevious{nullptr};
    int64_t  kernelDelta{0};
    int64_t  appliedDelta{0};
};

struct MapResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
    MappedImage image;
};

// On success `file.handle` moves into the returned image; `file.bytes` stays with the caller.
MapResult mapImageFile(ImageFile& file,
                       const ParsedImage& img,
                       const HandoffProfile* profile);

void freeMappedImage(MappedImage& mapped, const ParsedImage& img);

// args[0] is the program name; every argument is UTF-8.
int runLauncher(const std::vector<std::string>& args);

#endif // _WIN32

} // namespace ol::mapper

#endif
