/*
 * ui_exports.h — Group 11 (UI) registration for D2RCore compatibility seam.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OL_CR_UI_EXPORTS_H
#define OL_CR_UI_EXPORTS_H

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

void ol_cr_register_ui(ol_cr_export_table_t *exports,
                       const ol_cr_bindings_t *bindings);

#ifdef __cplusplus
}
#endif

#endif
