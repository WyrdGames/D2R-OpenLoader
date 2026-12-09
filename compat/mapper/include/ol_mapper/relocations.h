/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_RELOCATIONS_H
#define OL_MAPPER_RELOCATIONS_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ol::mapper {

struct RelocEntry {
    uint32_t rva;
    uint16_t type;
};

struct RelocParseResult {
    bool                    ok{true};
    std::string             diagnostic;
    std::vector<RelocEntry> entries;
};

RelocParseResult parseRelocations(const uint8_t* imageBase,
                                  const ParsedImage& img);

void applyRelocationInMemory(uint8_t* mapped, uint32_t rva,
                             uint16_t type, int64_t delta);

} // namespace ol::mapper

#endif
