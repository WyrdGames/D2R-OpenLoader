// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <istream>
#include <string>

namespace oracle {

// What a bindings file contributed. Only game.const.* and game.field.* values are ever read.
struct ValueBindingStats {
    size_t consts = 0;           // game.const.* values bound
    size_t fields = 0;           // game.field.* values bound
    size_t kept_fake = 0;        // names the fake game already binds (its synthetic value stays)
    size_t ignored = 0;          // entries of any other kind or name, and unparsable values
};

// Reads the `[[binding]]` tables of a bindings file (the `olp-bindings/1` layout) and binds each `game.const.*` and
// `game.field.*` entry that is not bound yet, from its `name`, `kind` and `value` keys. Every other key and table
// (function and variable addresses, evidence references, stubs) is skipped unread. A name the fake game already binds
// keeps the fake's value, because the fake's structs are laid out by the fake, not by the game. The public tree ships
// no such file: the path is the caller's.
bool apply_value_bindings(std::istream &in, ol_cr_bindings_t *bindings, ValueBindingStats *stats, std::string *error);

// Opens `path` and applies it. Refuses a path with an `evidence` component: that directory holds provenance, not values.
bool load_value_bindings(const std::string &path, ol_cr_bindings_t *bindings, ValueBindingStats *stats,
                         std::string *error);

} // namespace oracle
