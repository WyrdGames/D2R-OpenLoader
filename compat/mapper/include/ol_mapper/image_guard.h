/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_IMAGE_GUARD_H
#define OL_MAPPER_IMAGE_GUARD_H

#include "ol_mapper/handoff.h"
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

// path is UTF-8: a schema-v2 section file, or a folder whose *.toml files are merged.
ManifestData parseManifest(const std::string& path, std::string& errOut);

// The key the host claims for its image: the profile's, or without a profile the manifest's own key, but only when
// the manifest pins [image] sha256, so the hash check in validateImageGuard still proves which image this is.
std::string hostImageKey(const ManifestData& manifest, const HandoffProfile* profile);

ImageGuardResult validateImageGuard(const uint8_t* data, size_t size,
                                    const ParsedImage& img,
                                    const ManifestData& manifest,
                                    const std::string& profileImageKey);

} // namespace ol::mapper

#endif
