/*
 * frontend.h — Clean-room frontend character-launch exports (Group 09).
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

/* ── Cross-group result types ───────────────────────────────────────── */

typedef struct ol_cr_charenv_resolve_result {
    uint8_t  ref[OL_CR_FRONTEND_REF_MAX];
    void*    record;
    uint8_t  status;
} ol_cr_charenv_resolve_result_t;

typedef struct ol_cr_charenv_check_result {
    uint8_t  sidecar_status;
    uint32_t issues;
} ol_cr_charenv_check_result_t;

/* ── Launch context (process-wide slots) ────────────────────────────── */

typedef struct ol_cr_frontend_launch_ctx {
    uint8_t  ref[OL_CR_FRONTEND_REF_MAX];
    char     name[256];
    intptr_t tag;
    uint64_t arg;
    uint32_t launchArg;
    uint8_t  route;
} ol_cr_frontend_launch_ctx_t;

/* ── Public API ─────────────────────────────────────────────────────── */

void ol_cr_register_frontend(ol_cr_export_table_t* exports,
                             const ol_cr_bindings_t* bindings);

/* State accessors (testing). */
const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_pending(void);
const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_approved(void);
const ol_cr_frontend_launch_ctx_t* ol_cr_frontend_get_warning(void);
const char* ol_cr_frontend_get_remembered_name(void);
bool ol_cr_frontend_get_difficulty_panel_open(void);
bool ol_cr_frontend_get_refresh_requested(void);

/* UI message handlers (triggered by game message dispatch). */
void ol_cr_frontend_on_continue(void);
void ol_cr_frontend_on_cancel(void);

/* Reset all state (test isolation). */
void ol_cr_frontend_reset_state(void);

#ifdef __cplusplus
}
#endif

#endif /* OL_CR_FRONTEND_H */
