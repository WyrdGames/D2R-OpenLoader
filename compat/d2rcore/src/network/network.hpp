/*
 * network.hpp — Group 10 (network, chat, game session) compat exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_NETWORK_HPP
#define OPENLOADER_COMPAT_D2RCORE_NETWORK_HPP

#include "openloader/compat/d2rcore_seam.h"
#include <cstdint>

/* ── Enumerations for core interface returns ────────────────────────── */

enum OlCrOutgoingClass {
    OL_CR_OUT_FORWARD    = 0,
    OL_CR_OUT_QUEUED     = 1,
    OL_CR_OUT_NO_SESSION = 2,
    OL_CR_OUT_OVERFLOW   = 3,
};

enum OlCrConsoleClass {
    OL_CR_CMD_NOT_COMMAND    = 0,
    OL_CR_CMD_NEEDS_OPERATOR = 1,
    OL_CR_CMD_LOCAL_ONLY     = 2,
    OL_CR_CMD_HOST_ONLY      = 3,
    OL_CR_CMD_OPERATOR_ONLY  = 4,
};

enum OlCrPlayerEvent {
    OL_CR_PLAYER_JOINED = 0,
    OL_CR_PLAYER_LEFT   = 1,
};

struct OlCrSaveSummary {
    bool        valid;
    const char *name;
    int64_t     content_tier;
    int32_t     level;
};

/* ── Public C interface ─────────────────────────────────────────────── */

#ifdef __cplusplus
extern "C" {
#endif

bool ol_cr_register_network(ol_cr_export_table_t *exports,
                            const ol_cr_bindings_t *bindings);

void ol_cr_network_reset(void);

/* Clears the end-game state that 1020–1024 and 1031 act on (per-game reset of 108). */
void ol_cr_network_clear_end_game(void);

/* Last listener notification (1112/1113): returns 0 idle, 1 ready, 2 failed; callable from any thread. */
int32_t ol_compat_tcpip_listener_state(uint16_t *port, int32_t *error, uint32_t *generation) noexcept;

#ifdef __cplusplus
}
#endif

/* ── Test accessors (C++ only) ──────────────────────────────────────── */

#ifdef __cplusplus
namespace ol::cr::network {

bool &connecting();
bool &active();
bool &leave_requested();
void *&leave_connection();
bool &server_ending();
int  &chat_keep_visible();
int  &current_client_ref();
int  &shutdown_depth_ref();

} // namespace ol::cr::network
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_NETWORK_HPP */
