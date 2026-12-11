// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace oracle {

inline constexpr std::array<std::string_view, 8> kPhases = {
    "boot", "title", "charselect", "create", "ingame", "act1walk", "save", "exit"};

inline constexpr int kArgSlots = 20;

struct Dump {
    uint64_t p = 0;
    std::vector<uint8_t> bytes;
};

struct Call {
    uint64_t seq = 0;
    uint32_t ord = 0;
    uint64_t tid = 0;
    int depth = 0;
    int64_t t = 0;
    std::array<uint64_t, kArgSlots> a{};
    size_t recorded_args = kArgSlots;
    std::array<uint64_t, 4> x{};
    std::map<int, Dump> in;
    std::map<std::string, Dump> hidden;
    std::vector<Dump> sub;
    bool has_ret = false;
    uint64_t rax = 0;
    uint64_t x0 = 0;
    std::string ret_error;
    std::map<int, Dump> out;
    std::map<std::string, Dump> hidden_out;
    std::vector<Dump> sub_out;
    std::string unwind;
    std::string_view phase = kPhases[0];
    std::optional<uint64_t> parent_seq;
};

struct Mark {
    int64_t t = 0;
    std::string_view phase;
};

struct Trace {
    std::vector<Call> calls;
    std::set<std::string, std::less<>> phase_names;
    std::set<uint32_t> called_ords;
    std::set<uint32_t> data_ords;
    std::vector<Mark> marks;
    uint64_t dropped_calls = 0;
    uint64_t skipped_records = 0;
};

struct TracePaths {
    std::string trace;
    std::string marks;
    std::string run_dir;
};

// Resolves a run directory or a trace.jsonl path; fails on a compressed trace.
bool resolve_paths(const std::string &arg, TracePaths *out, std::string *error);

// Reads trace and marks, pairs rets with calls, orders by seq and assigns phases.
bool load_trace(const TracePaths &paths, Trace *out, std::string *error);

// Known phases first in kPhases order, then others in order of first appearance; true when a comes before b.
bool phase_before(std::string_view a, std::string_view b, const std::vector<std::string_view> &seen);

} // namespace oracle
