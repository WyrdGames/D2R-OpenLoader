/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_IMPORTS_H
#define OL_MAPPER_IMPORTS_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ol::mapper {

struct ImportEntry {
    std::string dllName;
    std::string funcName;
    uint16_t    ordinal{};
    bool        byOrdinal{false};
    uint32_t    iatRva{};
};

struct ImportParseResult {
    bool                      ok{true};
    std::string               diagnostic;
    std::vector<ImportEntry>  entries;
};

ImportParseResult parseImports(const uint8_t* imageBase,
                               const ParsedImage& img);

ImportParseResult parseDelayImports(const uint8_t* imageBase,
                                    const ParsedImage& img);

} // namespace ol::mapper

#endif
