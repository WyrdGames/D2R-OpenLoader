/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_ARENA_H
#define OL_PARITY_ARENA_H

#include <cstddef>
#include <cstdint>

#include "ol_parity/protocol.h"

namespace ol::parity {

// VirtualAlloc(OLPAR_ARENA_BASE, OLPAR_ARENA_SIZE, RESERVE|COMMIT, RW); false if it lands anywhere else.
bool reserveArena();

// Bump allocator from the arena start, so equal case arguments get equal addresses in every worker.
class ArenaLayout {
public:
    // Copies size bytes (zeroes them when data is null) at the next align boundary; returns the address, 0 when full.
    uint64_t place(const void* data, size_t size, size_t align = 16);
    void reset();
    uint64_t used() const { return cursor_; }

private:
    uint64_t cursor_{0};
};

} // namespace ol::parity

#endif
