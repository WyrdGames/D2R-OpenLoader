/* PRIVATE. olp_bindings: loads the PV-BIND binding table and fills the compat core's ol_cr_bindings_t. */

#ifndef OLP_BINDINGS_H
#define OLP_BINDINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct olp_bindings olp_bindings_t;

typedef enum olp_source {
    OLP_SOURCE_RVA   = 0, /* image_base + number */
    OLP_SOURCE_VALUE = 1, /* number as is (field offset or constant) */
    OLP_SOURCE_HOST  = 2, /* a function this module provides, named by host */
} olp_source_t;

typedef struct olp_image_info {
    const char *key;
    uint32_t    time_date_stamp;
    uint32_t    size_of_image;
    uint64_t    image_base;
    const char *olpatch_sha256; /* optional 64-hex SHA-256 of external .olpatch, or NULL */
} olp_image_info_t;

typedef struct olp_binding_info {
    const char          *name;
    ol_cr_binding_kind_t kind;
    olp_source_t         source;
    uint64_t             number;   /* rva or value (two's-complement signed intptr_t for FIELD); 0 for host */
    const char          *host;     /* host symbol, or NULL */
    const char          *groups;   /* comma-separated export groups, "" for host-only entries */
    const char          *evidence;
} olp_binding_info_t;

typedef struct olp_stub_info {
    const char *name;
    const char *policy;
    const char *groups;
    const char *reason;
} olp_stub_info_t;

typedef enum olp_bind_state {
    OLP_STATE_UNAPPLIED     = 0,
    OLP_STATE_APPLIED       = 1, /* filled, run_binders not called yet */
    OLP_STATE_CONFIRMED     = 2, /* run_binders saw the base the table was applied at */
    OLP_STATE_BASE_MISMATCH = 3, /* run_binders saw another base; every image-relative binding is now null */
} olp_bind_state_t;

/* Parse and validate a table. On failure return NULL and write a message to err. */
olp_bindings_t *olp_bindings_parse(const char *text, size_t len, char *err, size_t err_len);
olp_bindings_t *olp_bindings_load(const char *path, char *err, size_t err_len);
void            olp_bindings_free(olp_bindings_t *b);

const olp_image_info_t *olp_bindings_image(const olp_bindings_t *b);
size_t olp_bindings_count(const olp_bindings_t *b);
bool   olp_bindings_at(const olp_bindings_t *b, size_t idx, olp_binding_info_t *out);
size_t olp_bindings_stub_count(const olp_bindings_t *b);
bool   olp_bindings_stub_at(const olp_bindings_t *b, size_t idx, olp_stub_info_t *out);

/* Fill out for image_base and arm olp_run_binders; returns entries set (stubs never), 0 with err on failure. */
size_t olp_bindings_apply(const olp_bindings_t *b, uintptr_t image_base, ol_cr_bindings_t *out,
                          char *err, size_t err_len);

/* The function bound to game.fn.run_binders (handoff PrepareGame calls it with the game base). */
void             olp_run_binders(void *game_base);
olp_bind_state_t olp_bindings_state(void);

#ifdef __cplusplus
}
#endif

#endif /* OLP_BINDINGS_H */
