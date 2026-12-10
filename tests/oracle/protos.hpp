// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "trace.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace oracle {

// Classes: 'p' pointer, 'q'/'i'/'h'/'b' 64/32/16/8-bit int, 'f' float, 'd' double, 'r' struct by hidden pointer
// (arg only, not replayable), 'v' void (return only). Win64 positions: a sret buffer is arg 0.
struct Proto {
    std::string args;
    char ret = 'q';
    // Bit k is set when arg k is a byte buffer that the table typed as a string (kind cstr, element uint8_t or
    // unsigned char). The shim dumps such an arg up to its first NUL, so the bytes after it were never recorded.
    uint32_t byte_string_args = 0;
};

class Protos {
public:
    // The hand-kept table in protos.cpp, used when no signature table is given (CI).
    static Protos builtin();

    // Reads a signature table (shim README schema, v1, abi win64); on failure returns false and sets *error.
    bool load_sigtable_text(std::string_view text, std::string *error);
    bool load_sigtable(const std::string &path, std::string *error);

    // The prototype for ord, or null: the replay then passes all-integer args and compares the full rax.
    const Proto *find(uint32_t ord) const;
    size_t size() const { return map_.size(); }
    const std::string &source() const { return source_; }

private:
    std::unordered_map<uint32_t, Proto> map_;
    std::string source_;
};

bool proto_valid(const Proto &p, std::string *why);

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
