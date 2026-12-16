/*
 * d2rcore_seam.h — Clean-room D2RCore compatibility seam (C11 public interface).
 *
 * Provides the neutral binding registry, opaque handle types and
 * cross-group export table used by all compat/d2rcore/ groups.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_SEAM_H
#define OPENLOADER_COMPAT_D2RCORE_SEAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Opaque handle types ─────────────────────────────────────────────── */

typedef struct ol_cr_game       ol_cr_game_t;
typedef struct ol_cr_unit       ol_cr_unit_t;
typedef struct ol_cr_item       ol_cr_item_t;
typedef struct ol_cr_skill      ol_cr_skill_t;
typedef struct ol_cr_table      ol_cr_table_t;
typedef struct ol_cr_statlist   ol_cr_statlist_t;
typedef struct ol_cr_monpet_row ol_cr_monpet_row_t;

/* ── Binding kinds ───────────────────────────────────────────────────── */

typedef enum ol_cr_binding_kind {
    OL_CR_BIND_FN    = 0,   /* game.fn.<name>    — function pointer     */
    OL_CR_BIND_VAR   = 1,   /* game.var.<name>   — pointer to global    */
    OL_CR_BIND_FIELD = 2,   /* game.field.<name> — field accessor       */
    OL_CR_BIND_CONST = 3,   /* game.const.<name> — constant value       */
} ol_cr_binding_kind_t;

/* ── Binding value ───────────────────────────────────────────────────── */

typedef union ol_cr_binding_value {
    void     (*fn)(void);   /* generic function pointer (cast at use)    */
    void      *var;         /* pointer to a game variable                */
    intptr_t   field;       /* field accessor / offset descriptor        */
    intptr_t   constant;    /* constant value                            */
} ol_cr_binding_value_t;

/* ── Binding table ───────────────────────────────────────────────────── */

typedef struct ol_cr_bindings ol_cr_bindings_t;

ol_cr_bindings_t *ol_cr_bindings_create(void);
void              ol_cr_bindings_destroy(ol_cr_bindings_t *b);

/* Register a binding.  Returns false on null name or null bindings. */
bool ol_cr_bindings_set(ol_cr_bindings_t *b, const char *name,
                        ol_cr_binding_kind_t kind,
                        ol_cr_binding_value_t value);

/* Look up a binding.  Returns false when not found. */
bool ol_cr_bindings_get(const ol_cr_bindings_t *b, const char *name,
                        ol_cr_binding_kind_t *out_kind,
                        ol_cr_binding_value_t *out_value);

/* True when name is bound with exactly this kind (and, for a function or variable, non-null). */
bool ol_cr_bindings_is_bound(const ol_cr_bindings_t *b, const char *name,
                             ol_cr_binding_kind_t kind);

/* A binding a group cannot run without: its name and expected kind. */
typedef struct ol_cr_required_binding {
    const char          *name;
    ol_cr_binding_kind_t kind;
} ol_cr_required_binding_t;

/* Typed setters (convenience).  Each returns false on failure. */
bool ol_cr_bindings_set_fn(ol_cr_bindings_t *b, const char *name,
                           void (*fn)(void));
bool ol_cr_bindings_set_var(ol_cr_bindings_t *b, const char *name,
                            void *var);
bool ol_cr_bindings_set_field(ol_cr_bindings_t *b, const char *name,
                              intptr_t field);
bool ol_cr_bindings_set_const(ol_cr_bindings_t *b, const char *name,
                              intptr_t constant);

/* Typed getters.  Each returns null/0 when the binding is absent. */
void    *ol_cr_bindings_get_fn(const ol_cr_bindings_t *b, const char *name);
void    *ol_cr_bindings_get_var(const ol_cr_bindings_t *b, const char *name);
intptr_t ol_cr_bindings_get_field(const ol_cr_bindings_t *b,
                                  const char *name);
intptr_t ol_cr_bindings_get_const(const ol_cr_bindings_t *b,
                                  const char *name);

/* Number of registered bindings. */
size_t ol_cr_bindings_count(const ol_cr_bindings_t *b);

/* ── Game allocator contract ─────────────────────────────────────────── */

/* Largest alignment any compat caller passes to game.fn.mem_alloc. */
#define OL_CR_MEM_ALIGN_MAX 16

/*
 * game.fn.mem_alloc: returns at least size bytes aligned to align (a power
 * of two, 1..OL_CR_MEM_ALIGN_MAX), or null.  Every compat caller passes
 * both arguments.  Blocks come from the same heap the game frees its own
 * containers on, so either side may release or regrow them.
 */
typedef void *(*ol_cr_mem_alloc_fn)(size_t size, size_t align);

/* game.fn.mem_free: releases a block from game.fn.mem_alloc; null is a no-op. */
typedef void (*ol_cr_mem_free_fn)(void *p);

/* ── Export table ────────────────────────────────────────────────────── */

typedef struct ol_cr_export_table ol_cr_export_table_t;

ol_cr_export_table_t *ol_cr_export_table_create(void);
void                  ol_cr_export_table_destroy(ol_cr_export_table_t *t);

/*
 * Register an export.  Returns false when t, name or fn_ptr is null,
 * or when the ordinal is already taken.
 */
bool ol_cr_export_table_register(ol_cr_export_table_t *t, uint32_t ordinal,
                                 const char *name, void (*fn_ptr)(void));

/* Look up an export by ordinal.  Returns null when absent. */
void *ol_cr_export_table_find_by_ordinal(const ol_cr_export_table_t *t,
                                         uint32_t ordinal);

/* Look up an export by name.  Returns null when absent. */
void *ol_cr_export_table_find_by_name(const ol_cr_export_table_t *t,
                                      const char *name);

/* Number of registered exports. */
size_t ol_cr_export_table_count(const ol_cr_export_table_t *t);

/* Number of distinct export names (equals the count when no name repeats). */
size_t ol_cr_export_table_name_count(const ol_cr_export_table_t *t);

/*
 * Read the entry at registration index idx (0 <= idx < count).  Either
 * output may be null.  Returns false when t is null or idx is out of range.
 * The name pointer stays valid until the table is destroyed.
 */
bool ol_cr_export_table_entry_at(const ol_cr_export_table_t *t, size_t idx,
                                 uint32_t *out_ordinal,
                                 const char **out_name);

void ol_cr_debug_mode_set_feature_allowed(bool allowed);
bool ol_cr_debug_mode_is_feature_allowed(void);
void ol_cr_debug_mode_set_mod_disabled(bool disabled);
bool ol_cr_debug_mode_is_mod_disabled(void);
void ol_cr_debug_mode_set_mod_disabled_probe(bool (*probe)(void));

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_SEAM_H */
