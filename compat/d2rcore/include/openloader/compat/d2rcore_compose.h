/*
 * d2rcore_compose.h — Composite initializer for every clean-room export group.
 *
 * ol_cr_register_all() registers the exports of all sixteen groups into one
 * export table.  The group list is exposed so callers and tests can register
 * a single group in isolation.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_COMPOSE_H
#define OPENLOADER_COMPAT_D2RCORE_COMPOSE_H

#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <stddef.h>
#include <stdint.h>

#include "openloader/compat/d2rcore_seam.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Number of export groups composed by ol_cr_register_all(). */
#define OL_CR_GROUP_COUNT 16u

/* Total exports the sixteen groups register together. */
#define OL_CR_EXPORT_TOTAL 763u

typedef void (*ol_cr_group_register_fn)(ol_cr_export_table_t *exports,
                                        const ol_cr_bindings_t *bindings);

typedef struct ol_cr_group_desc {
    const char             *name;      /* group name, e.g. "kernel32"     */
    ol_cr_group_register_fn reg;       /* registers the group's exports  */
    size_t                  expected;  /* exports the group registers    */
    const ol_cr_required_binding_t *required;  /* bindings the group needs, ended by a null name, or null */
} ol_cr_group_desc_t;

/* The sixteen groups in registration order; *out_count receives 16. */
const ol_cr_group_desc_t *ol_cr_groups(size_t *out_count);

/*
 * Name of the first required binding that bindings lacks (absent, bound
 * with another kind, or a null function or variable), or null when every required
 * binding is set.  A host
 * must refuse to attach while this returns a name.  A null bindings
 * reports the first required name.  In record mode it records each
 * unbound name and returns null.
 */
const char *ol_cr_first_unbound_required(const ol_cr_bindings_t *bindings);

/*
 * Register every group into exports.  Returns the number of exports the
 * table holds afterwards, or 0 when exports or bindings is null.
 */
size_t ol_cr_register_all(ol_cr_export_table_t *exports,
                          const ol_cr_bindings_t *bindings);

struct ol_plugin_string_source;

int32_t ol_cr_set_plugin_string_sources(const struct ol_plugin_string_source *sources,
                                        size_t count);

const char *ol_cr_string_lookup_by_key(const char *ns, const char *key, bool platform);
void ol_cr_sync_display_item_levels(void);
void ol_cr_items_tick_controller_legend(void);
void ol_cr_noname_set_overlay_tick(void (*tick)(void));
bool ol_cr_frontend_save_system_idle(void);
bool ol_cr_saves_has_inflight_writes(void);

#ifndef OL_CR_DEBUG_MODE_RESULT_DEFINED
#define OL_CR_DEBUG_MODE_RESULT_DEFINED
enum ol_cr_debug_mode_result {
    OL_CR_DEBUG_MODE_OK = 0,
    OL_CR_DEBUG_MODE_REFUSED_BY_MOD = 1,
    OL_CR_DEBUG_MODE_INVALID_ARGS = 2,
    OL_CR_DEBUG_MODE_UNBOUND = 3,
    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY = 4
};
#endif

bool ol_cr_session_is_debug_mode_allowed(void);
bool ol_cr_session_is_debug_mode_enabled(void);
int32_t ol_cr_session_set_debug_mode(bool enabled, char* out_message, size_t out_size);
int32_t ol_cr_session_toggle_debug_mode(char* out_message, size_t out_size);
int32_t ol_cr_session_handle_debug_mode_command(const char* args, char* out_message, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_COMPOSE_H */
