/*
 * kernel32.h — KERNEL32 compatibility group (Group 03).
 *
 * 267 pure PE forwarder descriptors + 2 command-line overrides + 2 module-path overrides.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_KERNEL32_H
#define OPENLOADER_COMPAT_D2RCORE_KERNEL32_H

#include "openloader/compat/d2rcore_seam.h"

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ol_cr_k32_fwd {
    uint32_t    ordinal;
    const char *name;
    const char *target;
} ol_cr_k32_fwd_t;

size_t                 ol_cr_kernel32_fwd_count(void);
const ol_cr_k32_fwd_t *ol_cr_kernel32_fwd_table(void);

void ol_cr_register_kernel32(ol_cr_export_table_t *exports,
                             const ol_cr_bindings_t *bindings);

wchar_t *ol_cr_k32_GetCommandLineW(void);
char    *ol_cr_k32_GetCommandLineA(void);

uint32_t ol_cr_k32_GetModuleFileNameW(void *module, wchar_t *buf, uint32_t size);
uint32_t ol_cr_k32_GetModuleFileNameA(void *module, char *buf, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_KERNEL32_H */
