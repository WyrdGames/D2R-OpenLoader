/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/arena.h"

#include <windows.h>

#include <cstring>

namespace ol::parity {

bool reserveArena() {
    void* want = reinterpret_cast<void*>(OLPAR_ARENA_BASE);
    void* got = VirtualAlloc(want, OLPAR_ARENA_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (got == want) {
        return true;
    }
    if (got != nullptr) {
        VirtualFree(got, 0, MEM_RELEASE);
    }
    return false;
}

uint64_t ArenaLayout::place(const void* data, size_t size, size_t align) {
    if (align == 0 || (align & (align - 1)) != 0) {
        return 0;
    }
    const uint64_t offset = (cursor_ + align - 1) & ~static_cast<uint64_t>(align - 1);
    if (offset > OLPAR_ARENA_SIZE || size > OLPAR_ARENA_SIZE - offset) {
        return 0;
    }
    const uint64_t address = OLPAR_ARENA_BASE + offset;
    void* dst = reinterpret_cast<void*>(address);
    if (data != nullptr) {
        std::memcpy(dst, data, size);
    } else {
        std::memset(dst, 0, size);
    }
    cursor_ = offset + size;
    return address;
}

void ArenaLayout::reset() { cursor_ = 0; }

} // namespace ol::parity
