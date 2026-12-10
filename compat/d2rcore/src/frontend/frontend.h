/*
 * frontend.h — Clean-room character-launch exports 1103, 1066 and 1067 (group 09).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OL_CR_FRONTEND_H
#define OL_CR_FRONTEND_H

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OL_CR_FRONTEND_REF_MAX 64

/* Character refresh results; the numbers are the spec's result codes. */
typedef enum ol_cr_refresh_result {
    OL_CR_REFRESH_RELOADED                   = 0,
    OL_CR_REFRESH_ADDED                      = 1,
    OL_CR_REFRESH_ONLINE                     = 2,
    OL_CR_REFRESH_INVALID_CHARACTER          = 3,
    OL_CR_REFRESH_CHARACTER_CHANGED          = 4,
    OL_CR_REFRESH_DISK_READ_FAILED           = 5,
    OL_CR_REFRESH_CACHE_FILE_NOT_FOUND       = 6,
    OL_CR_REFRESH_SAVE_CONTAINER_UNAVAILABLE = 7,
    OL_CR_REFRESH_RECORD_ADD_FAILED          = 8,
} ol_cr_refresh_result_t;

/* Bindings the pre-launch re-read and its cancel paths touch, ended by a null name; optional for attach. */
extern const ol_cr_required_binding_t ol_cr_frontend_launch_required[];

void ol_cr_register_frontend(ol_cr_export_table_t* exports,
                             const ol_cr_bindings_t* bindings);

/* Main-menu tick; UpdateWidget (1002) runs it for the game's main-menu panel, once per frame. */
void ol_cr_frontend_tick(void* main_menu);

/* Test accessors. */
bool ol_cr_frontend_has_pending(void);
const char* ol_cr_frontend_pending_name(void);
const char* ol_cr_frontend_reselect_name(void);
bool ol_cr_frontend_difficulty_modal_open(void);
bool ol_cr_frontend_load_failed(void);
void ol_cr_frontend_reset_state(void);

#ifdef __cplusplus
}
#endif

#endif /* OL_CR_FRONTEND_H */
