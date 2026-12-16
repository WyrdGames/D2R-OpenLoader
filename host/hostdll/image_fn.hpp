// PRIVATE. Resolves one game function the host calls itself from the PV-BIND table.
#pragma once

#include "olp/bindings.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace olp::host {

// Null when `name` is missing or is not an in-image fn rva.
inline uint8_t* imageFn(const olp_bindings_t* table, uint8_t* base, size_t size, const char* name) noexcept {
    for (size_t i = 0; table && base && i < olp_bindings_count(table); ++i) {
        olp_binding_info_t b{};
        if (!olp_bindings_at(table, i, &b) || std::strcmp(b.name, name) != 0) continue;
        const bool inImage = b.kind == OL_CR_BIND_FN && b.source == OLP_SOURCE_RVA && b.number && b.number < size;
        return inImage ? base + b.number : nullptr;
    }
    return nullptr;
}

}  // namespace olp::host
