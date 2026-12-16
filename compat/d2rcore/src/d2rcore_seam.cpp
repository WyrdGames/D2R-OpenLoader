/*
 * d2rcore_seam.cpp — Implementation of the D2RCore compatibility seam.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "openloader/compat/d2rcore_seam.h"
#include "openloader/compat/d2rcore_record.h"

#include <atomic>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

/* ── Binding table internals ─────────────────────────────────────────── */

struct ol_cr_bindings {
    struct Entry {
        ol_cr_binding_kind_t  kind;
        ol_cr_binding_value_t value;
    };
    std::unordered_map<std::string, Entry> map;
};

ol_cr_bindings_t *ol_cr_bindings_create(void) {
    return new (std::nothrow) ol_cr_bindings;
}

void ol_cr_bindings_destroy(ol_cr_bindings_t *b) { delete b; }

bool ol_cr_bindings_set(ol_cr_bindings_t *b, const char *name,
                        ol_cr_binding_kind_t kind,
                        ol_cr_binding_value_t value) {
    if (!b || !name) return false;
    b->map[name] = {kind, value};
    return true;
}

bool ol_cr_bindings_get(const ol_cr_bindings_t *b, const char *name,
                        ol_cr_binding_kind_t *out_kind,
                        ol_cr_binding_value_t *out_value) {
    if (!b || !name) return false;
    auto it = b->map.find(name);
    if (it == b->map.end()) return false;
    if (out_kind)  *out_kind  = it->second.kind;
    if (out_value) *out_value = it->second.value;
    return true;
}

bool ol_cr_bindings_is_bound(const ol_cr_bindings_t *b, const char *name,
                             ol_cr_binding_kind_t kind) {
    ol_cr_binding_kind_t  got{};
    ol_cr_binding_value_t value{};
    if (!ol_cr_bindings_get(b, name, &got, &value) || got != kind) return false;
    if (kind == OL_CR_BIND_FN) return value.fn != nullptr;
    return kind != OL_CR_BIND_VAR || value.var != nullptr;
}

bool ol_cr_bindings_set_fn(ol_cr_bindings_t *b, const char *name,
                           void (*fn)(void)) {
    ol_cr_binding_value_t v{};
    v.fn = fn;
    return ol_cr_bindings_set(b, name, OL_CR_BIND_FN, v);
}

bool ol_cr_bindings_set_var(ol_cr_bindings_t *b, const char *name,
                            void *var) {
    ol_cr_binding_value_t v{};
    v.var = var;
    return ol_cr_bindings_set(b, name, OL_CR_BIND_VAR, v);
}

bool ol_cr_bindings_set_field(ol_cr_bindings_t *b, const char *name,
                              intptr_t field) {
    ol_cr_binding_value_t v{};
    v.field = field;
    return ol_cr_bindings_set(b, name, OL_CR_BIND_FIELD, v);
}

bool ol_cr_bindings_set_const(ol_cr_bindings_t *b, const char *name,
                              intptr_t constant) {
    ol_cr_binding_value_t v{};
    v.constant = constant;
    return ol_cr_bindings_set(b, name, OL_CR_BIND_CONST, v);
}

namespace {

const ol_cr_bindings::Entry *find_typed(const ol_cr_bindings_t *b, const char *name,
                                        ol_cr_binding_kind_t kind) {
    if (!name) return nullptr;
    if (b) {
        auto it = b->map.find(name);
        if (it != b->map.end() && it->second.kind == kind) return &it->second;
    }
    (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, name, nullptr);
    return nullptr;
}

} // namespace

void *ol_cr_bindings_get_fn(const ol_cr_bindings_t *b, const char *name) {
    const auto *e = find_typed(b, name, OL_CR_BIND_FN);
    if (e && !e->value.fn) (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, name, nullptr);
    return e ? reinterpret_cast<void *>(e->value.fn) : nullptr;
}

void *ol_cr_bindings_get_var(const ol_cr_bindings_t *b, const char *name) {
    const auto *e = find_typed(b, name, OL_CR_BIND_VAR);
    return e ? e->value.var : nullptr;
}

intptr_t ol_cr_bindings_get_field(const ol_cr_bindings_t *b,
                                  const char *name) {
    const auto *e = find_typed(b, name, OL_CR_BIND_FIELD);
    return e ? e->value.field : 0;
}

intptr_t ol_cr_bindings_get_const(const ol_cr_bindings_t *b,
                                  const char *name) {
    const auto *e = find_typed(b, name, OL_CR_BIND_CONST);
    return e ? e->value.constant : 0;
}

size_t ol_cr_bindings_count(const ol_cr_bindings_t *b) {
    return b ? b->map.size() : 0;
}

/* ── Export table internals ──────────────────────────────────────────── */

struct ol_cr_export_table {
    struct Entry {
        uint32_t    ordinal;
        std::string name;
        void      (*fn_ptr)(void);
    };
    std::unordered_map<uint32_t, size_t>    by_ordinal;
    std::unordered_map<std::string, size_t> by_name;
    std::vector<Entry> entries;
};

ol_cr_export_table_t *ol_cr_export_table_create(void) {
    return new (std::nothrow) ol_cr_export_table;
}

void ol_cr_export_table_destroy(ol_cr_export_table_t *t) { delete t; }

bool ol_cr_export_table_register(ol_cr_export_table_t *t, uint32_t ordinal,
                                 const char *name, void (*fn_ptr)(void)) {
    if (!t || !name || !fn_ptr) return false;
    if (t->by_ordinal.count(ordinal)) return false;
    size_t idx = t->entries.size();
    t->entries.push_back({ordinal, name, fn_ptr});
    t->by_ordinal[ordinal] = idx;
    t->by_name[name] = idx;
    return true;
}

void *ol_cr_export_table_find_by_ordinal(const ol_cr_export_table_t *t,
                                         uint32_t ordinal) {
    if (!t) return nullptr;
    auto it = t->by_ordinal.find(ordinal);
    if (it == t->by_ordinal.end()) return nullptr;
    return reinterpret_cast<void *>(t->entries[it->second].fn_ptr);
}

void *ol_cr_export_table_find_by_name(const ol_cr_export_table_t *t,
                                      const char *name) {
    if (!t || !name) return nullptr;
    auto it = t->by_name.find(name);
    if (it == t->by_name.end()) return nullptr;
    return reinterpret_cast<void *>(t->entries[it->second].fn_ptr);
}

size_t ol_cr_export_table_count(const ol_cr_export_table_t *t) {
    return t ? t->entries.size() : 0;
}

size_t ol_cr_export_table_name_count(const ol_cr_export_table_t *t) {
    return t ? t->by_name.size() : 0;
}

bool ol_cr_export_table_entry_at(const ol_cr_export_table_t *t, size_t idx,
                                 uint32_t *out_ordinal,
                                 const char **out_name) {
    if (!t || idx >= t->entries.size()) return false;
    const auto &e = t->entries[idx];
    if (out_ordinal) *out_ordinal = e.ordinal;
    if (out_name) *out_name = e.name.c_str();
    return true;
}

namespace {

std::atomic<bool> g_debug_mode_feature_allowed{true};
std::atomic<bool> g_debug_mode_mod_disabled{false};
std::atomic<bool (*)(void)> g_debug_mode_mod_disabled_probe{nullptr};

} // namespace

void ol_cr_debug_mode_set_feature_allowed(bool allowed) {
    g_debug_mode_feature_allowed.store(allowed, std::memory_order_release);
}

bool ol_cr_debug_mode_is_feature_allowed(void) {
    return g_debug_mode_feature_allowed.load(std::memory_order_acquire);
}

void ol_cr_debug_mode_set_mod_disabled(bool disabled) {
    g_debug_mode_mod_disabled.store(disabled, std::memory_order_release);
}

bool ol_cr_debug_mode_is_mod_disabled(void) {
    if (g_debug_mode_mod_disabled.load(std::memory_order_acquire)) return true;
    auto probe = g_debug_mode_mod_disabled_probe.load(std::memory_order_acquire);
    return probe != nullptr && probe();
}

void ol_cr_debug_mode_set_mod_disabled_probe(bool (*probe)(void)) {
    g_debug_mode_mod_disabled_probe.store(probe, std::memory_order_release);
}
