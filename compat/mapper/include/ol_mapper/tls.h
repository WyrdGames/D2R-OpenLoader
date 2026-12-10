/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_TLS_H
#define OL_MAPPER_TLS_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ol::mapper {

struct TlsLayout {
    bool                  ok{true};
    bool                  present{false};
    std::string           diagnostic;
    uint32_t              rawDataRva{};
    uint32_t              rawDataSize{};
    uint32_t              sizeOfZeroFill{};
    uint32_t              indexRva{};
    std::vector<uint64_t> callbacks;
};

// `mapped` must already carry its base relocations for `actualBase`, so every TLS VA is relative to it.
TlsLayout resolveTlsLayout(const uint8_t* mapped, const ParsedImage& img,
                           uint64_t actualBase);

} // namespace ol::mapper

#endif
