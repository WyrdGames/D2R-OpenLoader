// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <string>

namespace oracle {

// Binds the ItemStatCost row getters to a private table dump (manifest.jsonl in dir); *contexts counts the data contexts loaded.
bool bind_table_rows(const std::string &dir, ol_cr_bindings_t *bindings, size_t *contexts, std::string *error);

} // namespace oracle
