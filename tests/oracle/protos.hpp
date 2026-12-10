// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace oracle {

// Classes: 'p' pointer, 'q' 64-bit int, 'i' 32-bit int, 'b' 8-bit int, 'f' float, 'd' double, 'v' void (return only).
struct Proto {
    uint32_t ord;
    std::string_view args;
    char ret;
};

// The replay's prototype for ord, or null when the replay falls back to all-integer args and a 64-bit return.
const Proto *find_proto(uint32_t ord);

bool proto_table_valid(std::string_view *why);

struct Packed {
    std::array<uint64_t, kArgSlots> ints{};
    std::array<uint64_t, 8> floats{};
};

// Moves Win64 positional args (a[] integer slots, x[] for float args 0..3) into host-ABI class order.
Packed pack_args(const Proto *proto, const std::array<uint64_t, kArgSlots> &a, const std::array<uint64_t, 4> &x);

struct InvokeResult {
    uint64_t rax = 0;
    uint64_t x0 = 0;
};

// Calls fn through the host ABI with the packed args; ret selects which return register is read.
InvokeResult invoke(void *fn, const Packed &args, char ret);

} // namespace oracle
