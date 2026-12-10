// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace oracle::hook {

// Where misses of the running call go: names joined by ", ", deduplicated; lives in memory shared with the checkpoint.
struct Sink {
    volatile int in_call;
    volatile uint32_t len;
    char names[2048];
};

// Reserves the guard region that stands in for unbound game.var.* and core.var.* bindings; call before the core registers.
bool install();

// Makes the guard region fault, so a read through an unbound game.var.* is caught; call in each worker.
void arm();

void set_sink(Sink *sink);

// The unbound game.var.* binding whose stand-in holds addr, or null.
const char *var_for_address(uint64_t addr);

// Async-signal-safe append of name to the sink, skipping a name already there.
void note(const char *name);

// True when the link redirects the binding getters here (ol_oracle_replay links with --wrap).
bool active();

} // namespace oracle::hook
