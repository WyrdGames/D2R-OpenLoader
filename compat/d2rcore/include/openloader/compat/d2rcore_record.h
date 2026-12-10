// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_RECORD_H
#define OPENLOADER_COMPAT_D2RCORE_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

// Record mode: see docs/integration/compat-record-mode.md.
#define OL_CR_RECORD_ENV "OL_COMPAT_RECORD"

#define OL_CR_KIND_PLACEHOLDER "placeholder"
#define OL_CR_KIND_UNBOUND     "unbound"
#define OL_CR_KIND_REQUIRED    "required"
#define OL_CR_KIND_FATAL       "fatal"
#define OL_CR_KIND_ABORT       "abort"

// True while record mode is on; the first call reads OL_COMPAT_RECORD.
bool ol_cr_record_enabled(void);

// Turns record mode on, replacing path; false keeps the previous state.
bool ol_cr_record_open(const char *path);

// Writes the record file and turns record mode off.
void ol_cr_record_close(void);

void ol_cr_record_flush(void);

// Exports used to name the ordinal and game caller of a hit; must outlive record mode.
void ol_cr_record_attach(const ol_cr_export_table_t *exports);

// Counts one hit and returns true in record mode; ordinal 0 or a null caller are found from the stack.
bool ol_cr_record(uint32_t ordinal, const char *kind, const char *detail,
                  const void *caller);

// ol_cr_record for a hot call site: the stack walk runs once per site, kind and detail, and later hits only count.
bool ol_cr_record_at(uint32_t ordinal, const char *kind, const char *detail,
                     const void *caller, const void *site);

#ifdef __cplusplus
}
#endif

#endif
