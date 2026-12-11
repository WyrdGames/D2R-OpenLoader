// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "trace.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <cstdint>
#include <string>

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

// Called by the binding hook for every bound lookup; marks a fake-data variable as used.
void fake_game_note_lookup(const char *name);

} // namespace oracle
