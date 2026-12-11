// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <string>

namespace oracle {

// The data contexts loaded per table.
struct TableContexts {
    size_t item_stat_cost = 0;
    size_t char_stats = 0;
};

// Binds the ItemStatCost and, when the dump has it, CharStats row getters to a private table dump (manifest.jsonl in dir).
bool bind_table_rows(const std::string &dir, ol_cr_bindings_t *bindings, TableContexts *contexts, std::string *error);

} // namespace oracle
