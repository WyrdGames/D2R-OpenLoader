/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_IMAGE_GUARD_H
#define OL_MAPPER_IMAGE_GUARD_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <string>

namespace ol::mapper {

struct ManifestData {
    std::string imageKey;
    std::string sha256;
    uint32_t    timeDateStamp{};
    bool        hasTimeDateStamp{false};
    uint32_t    sizeOfImage{};
    bool        hasSizeOfImage{false};
};

struct ImageGuardResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
    std::string computedHash;
};

ManifestData parseManifest(const std::string& path, std::string& errOut);

ImageGuardResult validateImageGuard(const uint8_t* data, size_t size,
                                    const ParsedImage& img,
                                    const ManifestData& manifest,
                                    const std::string& profileImageKey);

} // namespace ol::mapper

#endif
