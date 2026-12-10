/*
 * session.h — Session ordinals 108, 109, 110, 210 and 216 (group 15).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OL_CR_SESSION_H
#define OL_CR_SESSION_H

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

void ol_cr_session_register(ol_cr_export_table_t* exports,
                            const ol_cr_bindings_t* bindings);

/* Per-frame automap re-apply armed by 108, and the item-names re-apply once 209 arms it; driven by UpdateWidget (1002) on the panel manager. */
void ol_cr_session_ui_frame_restore(void);

/* The stash-tab hooks register their tracking reset here; 108 runs it on every game creation. */
void ol_cr_session_set_stash_tab_reset(void (*reset)(void));

/* Test accessors. */
bool ol_cr_session_automap_armed(void);
bool ol_cr_session_automap_stored(void);
bool ol_cr_session_item_names_armed(void);
void ol_cr_session_arm_item_names(void);
void ol_cr_session_reset_state(void);

#ifdef __cplusplus
}
#endif

#endif /* OL_CR_SESSION_H */
