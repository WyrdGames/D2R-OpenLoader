// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "openloader/compat/d2rcore_seam.h"

namespace oracle {

// Binds the replay's fake game (allocator, debug flags, command line, a bit reader) before the core registers.
void fake_game_install(ol_cr_bindings_t *bindings);

} // namespace oracle
