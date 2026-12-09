/*
 * d2rcore_bindings.hpp — C++20 typed helpers for the D2RCore compatibility seam.
 *
 * RAII wrappers and typed accessors over the C11 binding registry
 * and export table defined in d2rcore_seam.h.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_BINDINGS_HPP
#define OPENLOADER_COMPAT_D2RCORE_BINDINGS_HPP

#include "d2rcore_seam.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace ol::cr {

/* ── Binding entry returned by typed lookup ──────────────────────────── */

struct BindingEntry {
    ol_cr_binding_kind_t  kind{};
    ol_cr_binding_value_t value{};
};

/* ── RAII wrapper for ol_cr_bindings_t ───────────────────────────────── */

class Bindings {
public:
    Bindings() : handle_(ol_cr_bindings_create()) {}

    ~Bindings() {
        if (handle_) ol_cr_bindings_destroy(handle_);
    }

    Bindings(const Bindings &) = delete;
    Bindings &operator=(const Bindings &) = delete;

    Bindings(Bindings &&other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    Bindings &operator=(Bindings &&other) noexcept {
        if (this != &other) {
            if (handle_) ol_cr_bindings_destroy(handle_);
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return handle_ != nullptr;
    }

    [[nodiscard]] ol_cr_bindings_t *get() noexcept { return handle_; }
    [[nodiscard]] const ol_cr_bindings_t *get() const noexcept {
        return handle_;
    }

    /* ── Generic set / get ───────────────────────────────────────────── */

    bool set(const char *name, ol_cr_binding_kind_t kind,
             ol_cr_binding_value_t value) {
        return ol_cr_bindings_set(handle_, name, kind, value);
    }

    [[nodiscard]] std::optional<BindingEntry> get(const char *name) const {
        BindingEntry e{};
        if (!ol_cr_bindings_get(handle_, name, &e.kind, &e.value))
            return std::nullopt;
        return e;
    }

    /* ── Typed setters ───────────────────────────────────────────────── */

    bool set_fn(const char *name, void (*fn)(void)) {
        return ol_cr_bindings_set_fn(handle_, name, fn);
    }

    bool set_var(const char *name, void *var) {
        return ol_cr_bindings_set_var(handle_, name, var);
    }

    bool set_field(const char *name, intptr_t field) {
        return ol_cr_bindings_set_field(handle_, name, field);
    }

    bool set_const(const char *name, intptr_t constant) {
        return ol_cr_bindings_set_const(handle_, name, constant);
    }

    /* ── Typed getters ───────────────────────────────────────────────── */

    template <typename Fn>
    [[nodiscard]] Fn *get_fn(const char *name) const {
        return reinterpret_cast<Fn *>(
            ol_cr_bindings_get_fn(handle_, name));
    }

    [[nodiscard]] void *get_var(const char *name) const {
        return ol_cr_bindings_get_var(handle_, name);
    }

    [[nodiscard]] intptr_t get_field(const char *name) const {
        return ol_cr_bindings_get_field(handle_, name);
    }

    [[nodiscard]] intptr_t get_const(const char *name) const {
        return ol_cr_bindings_get_const(handle_, name);
    }

    [[nodiscard]] size_t count() const noexcept {
        return ol_cr_bindings_count(handle_);
    }

private:
    ol_cr_bindings_t *handle_;
};

/* ── RAII wrapper for ol_cr_export_table_t ───────────────────────────── */

class ExportTable {
public:
    ExportTable() : handle_(ol_cr_export_table_create()) {}

    ~ExportTable() {
        if (handle_) ol_cr_export_table_destroy(handle_);
    }

    ExportTable(const ExportTable &) = delete;
    ExportTable &operator=(const ExportTable &) = delete;

    ExportTable(ExportTable &&other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    ExportTable &operator=(ExportTable &&other) noexcept {
        if (this != &other) {
            if (handle_) ol_cr_export_table_destroy(handle_);
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return handle_ != nullptr;
    }

    [[nodiscard]] ol_cr_export_table_t *get() noexcept { return handle_; }
    [[nodiscard]] const ol_cr_export_table_t *get() const noexcept {
        return handle_;
    }

    bool register_export(uint32_t ordinal, const char *name,
                         void (*fn_ptr)(void)) {
        return ol_cr_export_table_register(handle_, ordinal, name, fn_ptr);
    }

    template <typename Fn>
    [[nodiscard]] Fn *find_by_ordinal(uint32_t ordinal) const {
        return reinterpret_cast<Fn *>(
            ol_cr_export_table_find_by_ordinal(handle_, ordinal));
    }

    template <typename Fn>
    [[nodiscard]] Fn *find_by_name(const char *name) const {
        return reinterpret_cast<Fn *>(
            ol_cr_export_table_find_by_name(handle_, name));
    }

    [[nodiscard]] size_t count() const noexcept {
        return ol_cr_export_table_count(handle_);
    }

private:
    ol_cr_export_table_t *handle_;
};

} // namespace ol::cr

#endif /* OPENLOADER_COMPAT_D2RCORE_BINDINGS_HPP */
