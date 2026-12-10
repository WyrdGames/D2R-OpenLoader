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
    uint32_t              alignment{};
    uint32_t              callbacksRva{};
    std::vector<uint64_t> callbacks;
};

// `mapped` must already carry its base relocations for `actualBase`, so every TLS VA is relative to it.
TlsLayout resolveTlsLayout(const uint8_t* mapped, const ParsedImage& img,
                           uint64_t actualBase);

// Empty when the template plus zero fill fits `capacity` bytes and needs at most `maxAlignment`; else why not.
std::string checkStaticTlsFit(const TlsLayout& tls, uint32_t capacity,
                              uint32_t maxAlignment);

// Fills `dst[0, capacity)` with the image's TLS template followed by zeros; the caller has checked the fit.
void composeStaticTlsTemplate(const uint8_t* mapped, const TlsLayout& tls,
                              uint8_t* dst, uint32_t capacity);

} // namespace ol::mapper

#endif
