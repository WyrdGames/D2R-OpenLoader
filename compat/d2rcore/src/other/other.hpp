/*
 * other.hpp — Clean-room Group 14 (other) exports for D2RCore compatibility.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_OTHER_HPP
#define OPENLOADER_COMPAT_D2RCORE_OTHER_HPP

#include "openloader/compat/d2rcore_seam.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ol_cr_register_other(ol_cr_export_table_t *exports,
                          const ol_cr_bindings_t *bindings);

struct ol_cr_player_format {
    bool wide;
    bool failed;
};

void                        ol_cr_other_set_player_format(struct ol_cr_player_format *fmt);
struct ol_cr_player_format *ol_cr_other_get_player_format(void);
void                        ol_cr_other_set_player_stats_read_failed(bool v);
bool                        ol_cr_other_get_player_stats_read_failed(void);

typedef void (*ol_cr_fatal_handler_fn)(const char *message);
void ol_cr_other_set_fatal_handler(ol_cr_fatal_handler_fn fn);

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_OTHER_HPP */
