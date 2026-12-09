/*
 * compose.cpp — Registers all fifteen clean-room export groups.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "openloader/compat/d2rcore_compose.h"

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
}

namespace {

void reg_saves(ol_cr_export_table_t *e, const ol_cr_bindings_t *b) {
    ol::cr::saves::ol_cr_register_saves(e, b);
}

void reg_network(ol_cr_export_table_t *e, const ol_cr_bindings_t *b) {
    (void)ol_cr_register_network(e, b);
}

const ol_cr_group_desc_t kGroups[OL_CR_GROUP_COUNT] = {
    {"handoff",   &ol_cr_register_handoff,   3},
    {"pluginsdk", &ol_cr_register_pluginsdk, 22},
    {"kernel32",  &ol_cr_register_kernel32,  271},
    {"widestats", &ol_cr_register_widestats, 103},
    {"saves",     &reg_saves,                40},
    {"tables",    &ol_cr_register_tables,    33},
    {"combat",    &ol_cr_register_combat,    28},
    {"items",     &ol_cr_register_items,     28},
    {"frontend",  &ol_cr_register_frontend,  3},
    {"network",   &reg_network,              34},
    {"ui",        &ol_cr_register_ui,        19},
    {"console",   &ol_cr_register_console,   8},
    {"world",     &ol_cr_register_world,     18},
    {"other",     &ol_cr_register_other,     2},
    {"noname",    &ol_cr_register_noname,    151},
};

} // namespace

extern "C" const ol_cr_group_desc_t *ol_cr_groups(size_t *out_count) {
    if (out_count) *out_count = OL_CR_GROUP_COUNT;
    return kGroups;
}

extern "C" size_t ol_cr_register_all(ol_cr_export_table_t *exports,
                                     const ol_cr_bindings_t *bindings) {
    if (!exports || !bindings) return 0;
    for (const auto &g : kGroups) g.reg(exports, bindings);
    return ol_cr_export_table_count(exports);
}
