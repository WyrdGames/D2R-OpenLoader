// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace oracle::hook {

// Where misses of the running call go: names joined by ", ", deduplicated; lives in memory shared with the checkpoint.
struct Sink {
    volatile int in_call;
    volatile uint32_t len;
    char names[2048];
};

// Reserves the guard region that stands in for unbound game.var.* and core.var.* bindings; call before the core registers.
bool install();

// Zeroes the guard region and makes it fault, so a read through an unbound game.var.* is caught; call in each worker
// and before each call.
void arm();

// Makes the slot holding addr readable and writable (async-signal-safe), so the faulting access can be retried and
// reads the slot's zeros. False when addr is outside the guard region.
bool unguard(uint64_t addr);

void set_sink(Sink *sink);

// The unbound game.var.* binding whose stand-in holds addr, or null.
const char *var_for_address(uint64_t addr);

// Async-signal-safe append of name to the sink, skipping a name already there.
void note(const char *name);

// Starts collecting the unbound game.field.* and game.const.* names looked up from now on; the core caches those at registration.
void begin_registration();

// Stops collecting and returns the names joined by ", ".
std::string end_registration();

// Records an unbound game.field.* or game.const.* lookup: in the running call's sink, and in the registration list while one is collected.
void note_value_miss(const char *name);

// True when the link redirects the binding getters here (ol_oracle_replay links with --wrap).
bool active();

} // namespace oracle::hook
