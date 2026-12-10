// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <cstdint>

namespace oracle {

// Binds the replay's fake game before the core registers: an allocator, debug flags, a command line, a bit reader,
// synthetic data for the bindings the core computes with (fonts, strings, level records, client session, log sinks)
// and recording stand-ins for the passthrough slots the core only forwards to.
void fake_game_install(ol_cr_bindings_t *bindings);

// What the core handed to a passthrough slot during the running call; args are host values (local pointers).
struct Forwarded {
    const char *slot = nullptr;
    int argc = 0;
    std::array<uint64_t, 4> args{};
    int count = 0;
};

// Clears the record and sets what every passthrough slot returns during the next call.
void fake_game_begin_call(uint64_t slot_ret);

const Forwarded &fake_game_forwarded();

} // namespace oracle
