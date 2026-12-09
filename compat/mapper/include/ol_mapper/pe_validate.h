/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_PE_VALIDATE_H
#define OL_MAPPER_PE_VALIDATE_H

#include "ol_mapper/pe_defs.h"
#include <string>
#include <vector>

namespace ol::mapper {

struct ValidationResult {
    bool        ok{false};
    std::string diagnostic;
};

ValidationResult validatePe64(const uint8_t* data, size_t size, ParsedImage& out);

} // namespace ol::mapper

#endif
