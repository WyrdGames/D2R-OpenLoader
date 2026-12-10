/*
 * saves_register.cpp -- Registration of the saves group (41 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

void ol_cr_register_saves(ol_cr_export_table_t* exports, const ol_cr_bindings_t* b) {
    if (!exports) return;
    resolve_bindings(b, exports);
    register_item_exports(exports);
    register_file_exports(exports);
    register_stat_exports(exports);
}

} // namespace ol::cr::saves
