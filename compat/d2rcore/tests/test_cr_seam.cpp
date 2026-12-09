/*
 * test_cr_seam.cpp — CTest suite for the D2RCore compatibility seam.
 *
 * Verifies binding registration, missing-binding defaults, export
 * ordinal/name lookup, and C11 + C++20 header self-containment.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"

/* ── C11 self-containment check ──────────────────────────────────────── */

#ifdef __cplusplus
extern "C" {
#endif

static void c11_self_containment_check(void) {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    ol_cr_bindings_destroy(b);

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_destroy(t);
}

#ifdef __cplusplus
}
#endif

/* ── Binding registration tests ──────────────────────────────────────── */

static void test_bindings_create_destroy() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    CR_CHECK(b != nullptr);
    CR_CHECK_EQ(ol_cr_bindings_count(b), size_t{0});
    ol_cr_bindings_destroy(b);
}

static void test_bindings_null_safety() {
    CR_CHECK(!ol_cr_bindings_set_fn(nullptr, "x", &cr_test::stub_fn));
    CR_CHECK(!ol_cr_bindings_set_fn(nullptr, nullptr, &cr_test::stub_fn));
    CR_CHECK_EQ(ol_cr_bindings_get_fn(nullptr, "x"), nullptr);
    CR_CHECK_EQ(ol_cr_bindings_count(nullptr), size_t{0});

    ol_cr_bindings_t *b = ol_cr_bindings_create();
    CR_CHECK(!ol_cr_bindings_set_fn(b, nullptr, &cr_test::stub_fn));
    CR_CHECK_EQ(ol_cr_bindings_get_fn(b, nullptr), nullptr);
    ol_cr_bindings_destroy(b);
}

static void test_bindings_set_get_fn() {
    ol::cr::Bindings b;
    CR_CHECK(b);

    CR_CHECK(b.set_fn("game.fn.get_console", &cr_test::stub_fn));
    CR_CHECK_EQ(b.count(), size_t{1});

    auto *p = b.get_fn<void()>("game.fn.get_console");
    CR_CHECK(p != nullptr);
    CR_CHECK(reinterpret_cast<void (*)(void)>(p) == &cr_test::stub_fn);
}

static void test_bindings_set_get_var() {
    ol::cr::Bindings b;
    int dummy = 7;
    CR_CHECK(b.set_var("game.var.debug_disabled", &dummy));
    CR_CHECK_EQ(b.get_var("game.var.debug_disabled"), &dummy);
}

static void test_bindings_set_get_field() {
    ol::cr::Bindings b;
    CR_CHECK(b.set_field("game.field.unit_kind", 0x20));
    CR_CHECK_EQ(b.get_field("game.field.unit_kind"), intptr_t{0x20});
}

static void test_bindings_set_get_const() {
    ol::cr::Bindings b;
    CR_CHECK(b.set_const("game.const.unit_kind_player", 0));
    CR_CHECK_EQ(b.get_const("game.const.unit_kind_player"), intptr_t{0});
    CR_CHECK(b.set_const("game.const.unit_kind_monster", 1));
    CR_CHECK_EQ(b.get_const("game.const.unit_kind_monster"), intptr_t{1});
}

static void test_bindings_missing_returns_default() {
    ol::cr::Bindings b;
    CR_CHECK_EQ(b.get_fn<void()>("game.fn.nonexistent"), nullptr);
    CR_CHECK_EQ(b.get_var("game.var.nonexistent"), nullptr);
    CR_CHECK_EQ(b.get_field("game.field.nonexistent"), intptr_t{0});
    CR_CHECK_EQ(b.get_const("game.const.nonexistent"), intptr_t{0});

    auto entry = b.get("game.fn.nonexistent");
    CR_CHECK(!entry.has_value());
}

static void test_bindings_overwrite() {
    ol::cr::Bindings b;
    CR_CHECK(b.set_const("game.const.x", 10));
    CR_CHECK_EQ(b.get_const("game.const.x"), intptr_t{10});
    CR_CHECK(b.set_const("game.const.x", 20));
    CR_CHECK_EQ(b.get_const("game.const.x"), intptr_t{20});
    CR_CHECK_EQ(b.count(), size_t{1});
}

static void test_bindings_kind_mismatch() {
    ol::cr::Bindings b;
    CR_CHECK(b.set_const("game.const.x", 42));
    CR_CHECK_EQ(b.get_fn<void()>("game.const.x"), nullptr);
    CR_CHECK_EQ(b.get_var("game.const.x"), nullptr);
    CR_CHECK_EQ(b.get_field("game.const.x"), intptr_t{0});
    CR_CHECK_EQ(b.get_const("game.const.x"), intptr_t{42});
}

static void test_bindings_generic_get() {
    ol::cr::Bindings b;
    b.set_const("game.const.unit_kind_player", 0);

    auto entry = b.get("game.const.unit_kind_player");
    CR_CHECK(entry.has_value());
    CR_CHECK_EQ(entry->kind, OL_CR_BIND_CONST);
    CR_CHECK_EQ(entry->value.constant, intptr_t{0});
}

static void test_bindings_multiple_entries() {
    ol::cr::Bindings b;
    cr_test::populate_sample_bindings(b);
    CR_CHECK_EQ(b.count(), size_t{6});

    CR_CHECK(b.get_fn<void()>("game.fn.get_console") != nullptr);
    CR_CHECK(b.get_var("game.var.debug_disabled") != nullptr);
    CR_CHECK_EQ(b.get_field("game.field.unit_kind"), intptr_t{0x10});
    CR_CHECK_EQ(b.get_const("game.const.unit_kind_player"), intptr_t{0});
    CR_CHECK_EQ(b.get_const("game.const.unit_kind_monster"), intptr_t{1});
}

/* ── Export table tests ──────────────────────────────────────────────── */

static void test_exports_create_destroy() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    CR_CHECK(t != nullptr);
    CR_CHECK_EQ(ol_cr_export_table_count(t), size_t{0});
    ol_cr_export_table_destroy(t);
}

static void test_exports_null_safety() {
    CR_CHECK(!ol_cr_export_table_register(nullptr, 1, "x", &cr_test::stub_fn));
    CR_CHECK_EQ(ol_cr_export_table_find_by_ordinal(nullptr, 1), nullptr);
    CR_CHECK_EQ(ol_cr_export_table_find_by_name(nullptr, "x"), nullptr);
    CR_CHECK_EQ(ol_cr_export_table_count(nullptr), size_t{0});

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    CR_CHECK(!ol_cr_export_table_register(t, 1, nullptr, &cr_test::stub_fn));
    CR_CHECK(!ol_cr_export_table_register(t, 1, "x", nullptr));
    CR_CHECK_EQ(ol_cr_export_table_find_by_name(t, nullptr), nullptr);
    ol_cr_export_table_destroy(t);
}

static void test_exports_register_and_lookup() {
    ol::cr::ExportTable t;
    CR_CHECK(t);

    CR_CHECK(t.register_export(1, "Version", &cr_test::stub_fn));
    CR_CHECK_EQ(t.count(), size_t{1});

    auto *p = t.find_by_ordinal<void()>(1);
    CR_CHECK(reinterpret_cast<void (*)(void)>(p) == &cr_test::stub_fn);

    auto *q = t.find_by_name<void()>("Version");
    CR_CHECK(reinterpret_cast<void (*)(void)>(q) == &cr_test::stub_fn);
}

static void test_exports_duplicate_ordinal_rejected() {
    ol::cr::ExportTable t;
    CR_CHECK(t.register_export(1, "Version", &cr_test::stub_fn));
    CR_CHECK(!t.register_export(1, "Duplicate", &cr_test::stub_fn2));
    CR_CHECK_EQ(t.count(), size_t{1});
}

static void test_exports_missing_returns_null() {
    ol::cr::ExportTable t;
    CR_CHECK_EQ(t.find_by_ordinal<void()>(999), nullptr);
    CR_CHECK_EQ(t.find_by_name<void()>("Nonexistent"), nullptr);
}

static void test_exports_multiple_entries() {
    ol::cr::ExportTable t;
    cr_test::populate_sample_exports(t);
    CR_CHECK_EQ(t.count(), size_t{2});

    auto *v = t.find_by_ordinal<void()>(1);
    CR_CHECK(reinterpret_cast<void (*)(void)>(v) == &cr_test::stub_fn);

    auto *h = t.find_by_ordinal<void()>(2);
    CR_CHECK(reinterpret_cast<void (*)(void)>(h) == &cr_test::stub_fn2);

    CR_CHECK(t.find_by_name<void()>("Version") != nullptr);
    CR_CHECK(t.find_by_name<void()>("HasActiveMod") != nullptr);
}

static void test_exports_name_lookup() {
    ol::cr::ExportTable t;
    t.register_export(2000, "GetLevelIdFromUnit", &cr_test::stub_fn);
    t.register_export(2001, "GetLevelIdFromRoomContext", &cr_test::stub_fn2);

    CR_CHECK(t.find_by_name<void()>("GetLevelIdFromUnit") != nullptr);
    CR_CHECK(t.find_by_name<void()>("GetLevelIdFromRoomContext") != nullptr);
    CR_CHECK_EQ(t.find_by_name<void()>("nonexistent"), nullptr);
}

/* ── Move semantics (C++20 wrapper) ──────────────────────────────────── */

static void test_bindings_move() {
    ol::cr::Bindings a;
    a.set_const("game.const.x", 99);
    CR_CHECK_EQ(a.count(), size_t{1});

    ol::cr::Bindings b{std::move(a)};
    CR_CHECK(!a);  // NOLINT: testing moved-from state
    CR_CHECK(b);
    CR_CHECK_EQ(b.get_const("game.const.x"), intptr_t{99});
}

static void test_exports_move() {
    ol::cr::ExportTable a;
    a.register_export(1, "V", &cr_test::stub_fn);

    ol::cr::ExportTable b{std::move(a)};
    CR_CHECK(!a);  // NOLINT: testing moved-from state
    CR_CHECK(b);
    CR_CHECK(b.find_by_name<void()>("V") != nullptr);
}

/* ── Harness populate helpers ────────────────────────────────────────── */

static void test_harness_populate() {
    ol::cr::Bindings b;
    cr_test::populate_sample_bindings(b);
    CR_CHECK(b.count() > 0);

    ol::cr::ExportTable t;
    cr_test::populate_sample_exports(t);
    CR_CHECK(t.count() > 0);
}

/* ── Entry point ─────────────────────────────────────────────────────── */

int main() {
    c11_self_containment_check();

    test_bindings_create_destroy();
    test_bindings_null_safety();
    test_bindings_set_get_fn();
    test_bindings_set_get_var();
    test_bindings_set_get_field();
    test_bindings_set_get_const();
    test_bindings_missing_returns_default();
    test_bindings_overwrite();
    test_bindings_kind_mismatch();
    test_bindings_generic_get();
    test_bindings_multiple_entries();

    test_exports_create_destroy();
    test_exports_null_safety();
    test_exports_register_and_lookup();
    test_exports_duplicate_ordinal_rejected();
    test_exports_missing_returns_null();
    test_exports_multiple_entries();
    test_exports_name_lookup();

    test_bindings_move();
    test_exports_move();

    test_harness_populate();

    std::printf("cr_seam: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
