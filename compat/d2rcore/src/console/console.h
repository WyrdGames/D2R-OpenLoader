/*
 * console.h — Group 12 (console, logging, debug) registration and test API.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_CONSOLE_H
#define OPENLOADER_COMPAT_D2RCORE_CONSOLE_H

#include "openloader/compat/d2rcore_seam.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ol_cr_local_time {
    uint16_t hour;
    uint16_t minute;
    uint16_t second;
    uint16_t milliseconds;
} ol_cr_local_time_t;

void ol_cr_register_console(ol_cr_export_table_t *exports,
                            const ol_cr_bindings_t *bindings);

void ol_cr_console_reset(void);

typedef struct ol_cr_console_echo_info {
    bool pending;
    size_t index;
    size_t len;
} ol_cr_console_echo_info_t;

void ol_cr_console_get_echo(ol_cr_console_echo_info_t *out);

typedef struct ol_cr_console_assert_info {
    bool active;
    size_t start;
    size_t count;
    uint32_t repeat;
    size_t len;
} ol_cr_console_assert_info_t;

void ol_cr_console_get_assert(ol_cr_console_assert_info_t *out);

size_t ol_cr_console_combat_queue_count(void);
uint32_t ol_cr_console_combat_queue_dropped(void);
bool ol_cr_console_combat_queue_pop(char *buf, size_t bufsize);

size_t ol_cr_console_game_queue_count(void);
bool ol_cr_console_game_queue_pop(char *buf, size_t bufsize);

typedef struct ol_cr_console_capture_info {
    size_t count;
    size_t omitted;
    bool armed;
} ol_cr_console_capture_info_t;

void ol_cr_console_get_capture(ol_cr_console_capture_info_t *out);
void ol_cr_console_capture_arm(void);
bool ol_cr_console_capture_slot(size_t index, char *buf, size_t bufsize);

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_CONSOLE_H */
