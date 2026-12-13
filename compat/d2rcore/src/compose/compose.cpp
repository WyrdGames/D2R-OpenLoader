/*
 * compose.cpp — Registers all sixteen clean-room export groups.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_record.h"

namespace ol::cr::saves {
void ol_cr_register_saves(ol_cr_export_table_t *exports,
                          const ol_cr_bindings_t *bindings);
}

extern "C" {
void ol_cr_register_handoff(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_pluginsdk(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_kernel32(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_widestats(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_tables(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_combat(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_items(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_frontend(ol_cr_export_table_t *, const ol_cr_bindings_t *);
bool ol_cr_register_network(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_ui(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_console(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_world(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_other(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_noname(ol_cr_export_table_t *, const ol_cr_bindings_t *);
void ol_cr_register_stash(ol_cr_export_table_t *, const ol_cr_bindings_t *);
extern const ol_cr_required_binding_t ol_cr_items_required[];
extern const ol_cr_required_binding_t ol_cr_noname_required[];
extern const ol_cr_required_binding_t ol_cr_combat_required[];
extern const ol_cr_required_binding_t ol_cr_network_required[];
extern const ol_cr_required_binding_t ol_cr_world_required[];
extern const ol_cr_required_binding_t ol_cr_frontend_required[];
extern const ol_cr_required_binding_t ol_cr_ui_required[];
extern const ol_cr_required_binding_t ol_cr_console_required[];
extern const ol_cr_required_binding_t ol_cr_stash_required[];
}

namespace {

void reg_saves(ol_cr_export_table_t *e, const ol_cr_bindings_t *b) {
    ol::cr::saves::ol_cr_register_saves(e, b);
}

void reg_network(ol_cr_export_table_t *e, const ol_cr_bindings_t *b) {
    (void)ol_cr_register_network(e, b);
}

// The groups with no wrapper export still list the fault bindings, so every group needs the same host.
const ol_cr_required_binding_t kFaultOnlyRequired[] = {
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

const ol_cr_group_desc_t kGroups[OL_CR_GROUP_COUNT] = {
    {"handoff",   &ol_cr_register_handoff,   3, kFaultOnlyRequired},
    {"pluginsdk", &ol_cr_register_pluginsdk, 22, kFaultOnlyRequired},
    {"kernel32",  &ol_cr_register_kernel32,  271, kFaultOnlyRequired},
    {"widestats", &ol_cr_register_widestats, 103, kFaultOnlyRequired},
    {"saves",     &reg_saves,                42, kFaultOnlyRequired},
    {"tables",    &ol_cr_register_tables,    33, kFaultOnlyRequired},
    {"combat",    &ol_cr_register_combat,    28, ol_cr_combat_required},
    {"items",     &ol_cr_register_items,     28, ol_cr_items_required},
    {"frontend",  &ol_cr_register_frontend,  3, ol_cr_frontend_required},
    {"network",   &reg_network,              34, ol_cr_network_required},
    {"ui",        &ol_cr_register_ui,        19, ol_cr_ui_required},
    {"console",   &ol_cr_register_console,   8, ol_cr_console_required},
    {"world",     &ol_cr_register_world,     18, ol_cr_world_required},
    {"other",     &ol_cr_register_other,     2, kFaultOnlyRequired},
    {"noname",    &ol_cr_register_noname,    141, ol_cr_noname_required},
    {"stash",     &ol_cr_register_stash,     8, ol_cr_stash_required},
};

} // namespace

extern "C" const ol_cr_group_desc_t *ol_cr_groups(size_t *out_count) {
    if (out_count) *out_count = OL_CR_GROUP_COUNT;
    return kGroups;
}

extern "C" const char *ol_cr_first_unbound_required(const ol_cr_bindings_t *bindings) {
    for (const auto &g : kGroups) {
        if (!g.required) continue;
        for (const ol_cr_required_binding_t *r = g.required; r->name; ++r)
            if (!ol_cr_bindings_is_bound(bindings, r->name, r->kind) &&
                !ol_cr_record(0, OL_CR_KIND_REQUIRED, r->name, nullptr))
                return r->name;
    }
    return nullptr;
}

extern "C" size_t ol_cr_register_all(ol_cr_export_table_t *exports,
                                     const ol_cr_bindings_t *bindings) {
    if (!exports || !bindings) return 0;
    ol::cr::fallback::attach(bindings);
    for (const auto &g : kGroups) g.reg(exports, bindings);
    ol_cr_noname_set_overlay_tick(&ol_cr_items_tick_controller_legend);
    if (ol_cr_record_enabled()) ol_cr_record_attach(exports);
    return ol_cr_export_table_count(exports);
}
