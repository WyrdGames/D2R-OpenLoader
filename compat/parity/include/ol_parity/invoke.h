/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_INVOKE_H
#define OL_PARITY_INVOKE_H

#include <cstddef>
#include <cstdint>

extern "C" void olpar_invoke(void* fn, const uint64_t ints[12], const uint64_t dbl[4], uint64_t* rax, uint64_t* xmm0);

namespace ol::parity {

inline constexpr size_t kMaxArgs = 12;
inline constexpr size_t kFloatRegArgs = 4;

// Win64 positions: ints[i] is argument i (rcx, rdx, r8, r9, then stack); dbl[i] is xmm i for float arguments 0-3.
struct PackedArgs {
    uint64_t ints[kMaxArgs]{};
    uint64_t dbl[kFloatRegArgs]{};
};

struct CallOutcome {
    bool exception{false};
    uint32_t code{0};
    uint64_t address{0};
    uint64_t rax{0};
    uint64_t xmm0{0};
};

// Calls fn through olpar_invoke under SEH on the calling thread.
CallOutcome guardedInvoke(void* fn, const PackedArgs& args);

} // namespace ol::parity

#endif
