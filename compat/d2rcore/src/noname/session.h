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

/* Per-frame 216 re-apply; driven by UpdateWidget (1002) on the panel manager. */
void ol_cr_session_ui_frame_restore(void);

/* Test accessors. */
bool ol_cr_session_reapply_armed(void);
bool ol_cr_session_has_stored_state(void);
bool ol_cr_session_stored_state(void);
void ol_cr_session_reset_state(void);

#ifdef __cplusplus
}
#endif

#endif /* OL_CR_SESSION_H */
