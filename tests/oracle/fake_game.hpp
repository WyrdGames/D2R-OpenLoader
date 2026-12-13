// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "trace.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace oracle {

// Binds the replay's fake game (infrastructure, tagged fake data, passthrough stand-ins) before the core registers.
void fake_game_install(ol_cr_bindings_t *bindings);

// What the core handed to a passthrough slot during the running call; args are host values (local pointers).
// classes lists the slot's args in order: 'q'/'i'/'h'/'b' 64/32/16/8-bit int, 'f' float (floats holds its bits).
struct Forwarded {
    const char *slot = nullptr;
    const char *classes = "";
    std::array<uint64_t, kArgSlots> args{};
    std::array<uint64_t, 4> floats{};
    int count = 0;
};

// Clears the per-call records and sets what every passthrough slot returns during the next call.
void fake_game_begin_call(uint64_t slot_ret);

const Forwarded &fake_game_forwarded();

// The fake-data bindings the running call used, joined by ", "; empty when it used none.
const std::string &fake_game_fake_data();

// The message the core passed to game.fn.fatal_error during the running call, or empty.
const std::string &fake_game_fatal();

// True when addr is a live block the fake game's allocator handed to the core.
bool fake_game_allocated(uint64_t addr);

// True when addr lies inside a live block allocated during the running call.
bool fake_game_allocated_this_call(uint64_t addr);

// Returns and clears every owned [base, len) block freed by fake_mem_free since the last drain.
std::vector<std::pair<uint64_t, size_t>> fake_game_take_freed();

// Marks whether --bindings loaded real BitStream layout offsets so fake_bit_reader_read tags calls as fake data.
void fake_game_set_real_bitstream(bool active);

// Called by the binding hook for every bound lookup; marks a fake-data variable as used.
void fake_game_note_lookup(const char *name);

// A recorded TimeOfDay result for an act; `borrowed` when another call's record supplies it.
struct TimeAnswer {
    uint64_t act = 0;
    int32_t ret = 0;
    int32_t time = 0;
    bool borrowed = false;
};

using StatCallbackFn = void (*)(void *ctx, void *owner, void *source, uint64_t key, int32_t old_value, int32_t new_value);

// What a stat-list graph replay answers from its recording; outside one these game functions are needs_game.
struct GraphStandins {
    bool block_decrease = false;
    std::vector<TimeAnswer> time_of_day;
    // By ctx stand-in: the compat export a recorded statChangeCallback wraps; the fake records the call, then runs it.
    std::map<uint64_t, StatCallbackFn> stat_callback_forwards;
};

// The record the core pushes to the stat-gain queue; `unit` is the host pointer it was given.
struct StatGain {
    uint64_t unit = 0;
    uint32_t stat = 0;
    int32_t delta = 0;
};

// Applies to the call fake_game_begin_call started.
void fake_game_begin_graph_call(GraphStandins standins);

struct StatCallback {
    uint64_t ctx = 0;
    uint64_t owner = 0;
    uint64_t source = 0;
    uint64_t key = 0;
};

// The stat gains the running graph call pushed, in order; the recording holds none to compare them with.
const std::vector<StatGain> &fake_game_stat_gains();

// The statChangeCallback invocations of the running call.
const std::vector<StatCallback> &fake_game_stat_callbacks();
// How often the running call ran a stand-in remove or expire callback, which the recording does not hold.
size_t fake_game_remove_callbacks();
uint64_t fake_game_stat_callback_address();
uint64_t fake_game_remove_callback_address();

// Blocks of the fake game's allocator; freeing any other pointer does nothing.
void *fake_game_alloc(size_t size);
void fake_game_free(void *p);

} // namespace oracle
