/*
 * test_other.cpp — 15 synthetic test vectors for Group 14 (other) exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_item_read.hpp"
#include "other.hpp"

#include <algorithm>
#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

/* ── Fake structures ─────────────────────────────────────────────────── */

struct FakeBitReader {
    uint32_t overflow;
};

struct FakeLevel {
    uint32_t *layout_flags_ptr;
    uint32_t  seed_lo;
    uint32_t  seed_hi;
    int32_t   drlg_type;
};

struct FakeGrid {
    int32_t width;
    int32_t height;
};

struct FakeOutdoorContext {
    void   *level;
    void   *grid;
    int32_t mode;
};

struct FakeBorderGroup {
    int32_t  span;
    uint32_t remaining;
};

struct FakeBorderPreset {
    int32_t width;
    int32_t height;
    int32_t variant_count;
};

/* ── Fake function state ─────────────────────────────────────────────── */

static uint32_t g_reader_value  = 0;
static uint32_t g_last_n        = 0;

static bool g_can_place_return  = false;
static std::vector<std::pair<uint32_t, uint32_t>> g_can_place_calls;

static std::vector<int32_t> g_place_variant_calls;
static intptr_t  g_remaining_offset      = 0;
static uint32_t  g_remaining_after_place = 0;

/* ── Fake functions ──────────────────────────────────────────────────── */

static uint32_t fake_bit_reader_read(void *, uint32_t n, uint64_t, uint64_t) {
    g_last_n = n;
    return g_reader_value;
}

static bool fake_can_place(uint8_t, uint32_t x, uint32_t y,
                           void *, void *, void *) {
    g_can_place_calls.emplace_back(x, y);
    return g_can_place_return;
}

static void fake_place(uint8_t, uint32_t, uint32_t,
                       void *, void *, void *grp, int32_t variant) {
    g_place_variant_calls.push_back(variant);
    uint32_t val = g_remaining_after_place;
    std::memcpy(static_cast<char *>(grp) + g_remaining_offset,
                &val, sizeof(val));
}

/* ── Fatal handler ───────────────────────────────────────────────────── */

static std::jmp_buf g_fatal_jmp;
static std::string  g_fatal_msg;

static void test_fatal_handler(const char *msg) {
    g_fatal_msg = msg;
    std::longjmp(g_fatal_jmp, 1);
}

/* ── Binding setup ───────────────────────────────────────────────────── */

static ol::cr::Bindings make_bindings() {
    ol::cr::Bindings b;

    b.set_fn("game.fn.bit_reader_read",
             reinterpret_cast<void (*)(void)>(fake_bit_reader_read));
    b.set_fn("game.fn.outdoor_border_can_place",
             reinterpret_cast<void (*)(void)>(fake_can_place));
    b.set_fn("game.fn.outdoor_border_place",
             reinterpret_cast<void (*)(void)>(fake_place));

    b.set_const("game.const.player_stat_id_terminator", 511);
    b.set_const("game.const.player_stat_id_bits", 9);
    b.set_const("game.const.seed_multiplier", 1103515245);
    b.set_const("game.const.outdoor_ctx_mode_adjusted", 9);
    b.set_const("game.const.border_layout_adjust_mask", 0x30);
    b.set_const("game.const.border_skip_drlg_min", 10);
    b.set_const("game.const.border_skip_drlg_max", 15);

    b.set_field("game.field.bit_reader.overflow",
                static_cast<intptr_t>(offsetof(FakeBitReader, overflow)));
    b.set_field("game.field.outdoor_ctx.level",
                static_cast<intptr_t>(offsetof(FakeOutdoorContext, level)));
    b.set_field("game.field.outdoor_ctx.grid",
                static_cast<intptr_t>(offsetof(FakeOutdoorContext, grid)));
    b.set_field("game.field.outdoor_ctx.mode",
                static_cast<intptr_t>(offsetof(FakeOutdoorContext, mode)));
    b.set_field("game.field.outdoor_grid.width",
                static_cast<intptr_t>(offsetof(FakeGrid, width)));
    b.set_field("game.field.outdoor_grid.height",
                static_cast<intptr_t>(offsetof(FakeGrid, height)));
    b.set_field("game.field.level.layout_flags",
                static_cast<intptr_t>(offsetof(FakeLevel, layout_flags_ptr)));
    b.set_field("game.field.level.seed",
                static_cast<intptr_t>(offsetof(FakeLevel, seed_lo)));
    b.set_field("game.field.level.drlg_type",
                static_cast<intptr_t>(offsetof(FakeLevel, drlg_type)));
    b.set_field("game.field.border_group.span",
                static_cast<intptr_t>(offsetof(FakeBorderGroup, span)));
    b.set_field("game.field.border_group.remaining",
                static_cast<intptr_t>(offsetof(FakeBorderGroup, remaining)));
    b.set_field("game.field.border_preset.width",
                static_cast<intptr_t>(offsetof(FakeBorderPreset, width)));
    b.set_field("game.field.border_preset.height",
                static_cast<intptr_t>(offsetof(FakeBorderPreset, height)));
    b.set_field("game.field.border_preset.variant_count",
                static_cast<intptr_t>(
                    offsetof(FakeBorderPreset, variant_count)));

    return b;
}

/* ── State reset ─────────────────────────────────────────────────────── */

static void reset_state() {
    ol::cr::tl_read_context = nullptr;
    ol_cr_other_set_player_format(nullptr);
    ol_cr_other_set_player_stats_read_failed(false);
    g_reader_value        = 0;
    g_last_n              = 0;
    g_can_place_return    = false;
    g_can_place_calls.clear();
    g_place_variant_calls.clear();
    g_remaining_offset      = 0;
    g_remaining_after_place = 0;
    g_fatal_msg.clear();
}

/* ── Function-pointer typedefs ───────────────────────────────────────── */

using ReadStatFn    = uint32_t (*)(void *, uint32_t, uint64_t, uint64_t);
using PlaceBorderFn = bool (*)(uint8_t, void *, void *, void *);

static ReadStatFn    g_read_stat    = nullptr;
static PlaceBorderFn g_place_border = nullptr;

/* ── Helper: check that a coordinate pair is NOT in the call log ─────── */

static bool calls_contain(uint32_t x, uint32_t y) {
    for (const auto &p : g_can_place_calls) {
        if (p.first == x && p.second == y) return true;
    }
    return false;
}

/* ── V1: no context; reader yields 42 ────────────────────────────────── */

static void test_v1() {
    reset_state();
    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 42;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 9u);
    CR_CHECK_EQ(r, 42u);
}

/* ── V2: no context; reader yields 511 (terminator) ─────────────────── */

static void test_v2() {
    reset_state();
    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 511;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
}

/* ── V3: context wide; reader yields 700 ─────────────────────────────── */

static void test_v3() {
    reset_state();
    ol_cr_player_format fmt{true, false};
    ol_cr_other_set_player_format(&fmt);

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 700;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 16u);
    CR_CHECK_EQ(r, 700u);
}

/* ── V4: context wide; reader yields 65535 ───────────────────────────── */

static void test_v4() {
    reset_state();
    ol_cr_player_format fmt{true, false};
    ol_cr_other_set_player_format(&fmt);

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 65535;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(!fmt.failed);
    CR_CHECK(!ol_cr_other_get_player_stats_read_failed());
}

/* ── V5: context wide; reader yields 40000 (>= 32768) ───────────────── */

static void test_v5() {
    reset_state();
    ol_cr_player_format fmt{true, false};
    ol_cr_other_set_player_format(&fmt);

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 40000;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(fmt.failed);
    CR_CHECK(ol_cr_other_get_player_stats_read_failed());
}

/* ── V6: context narrow; overflow set; reader yields 3 ───────────────── */

static void test_v6() {
    reset_state();
    ol_cr_player_format fmt{false, false};
    ol_cr_other_set_player_format(&fmt);

    FakeBitReader reader{};
    reader.overflow = 1;
    g_reader_value  = 3;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(fmt.failed);
    CR_CHECK(ol_cr_other_get_player_stats_read_failed());
}

static void test_v6_read_context_wide() {
    reset_state();
    ol::cr::SaveCtx ctx{true, false, 0x44520005u};
    ol::cr::tl_read_context = &ctx;

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 700;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 16u);
    CR_CHECK_EQ(r, 700u);
    CR_CHECK(!ctx.failed);
    CR_CHECK(!ol_cr_other_get_player_stats_read_failed());

    g_reader_value = 65535;
    r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 16u);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(!ctx.failed);
    CR_CHECK(!ol_cr_other_get_player_stats_read_failed());

    ol::cr::tl_read_context = nullptr;
}

static void test_v6_read_context_narrow() {
    reset_state();
    ol::cr::SaveCtx ctx{false, false, 0x69u};
    ol::cr::tl_read_context = &ctx;

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 42;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 9u);
    CR_CHECK_EQ(r, 42u);
    CR_CHECK(!ctx.failed);

    g_reader_value = 511;
    r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(g_last_n, 9u);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(!ctx.failed);
    CR_CHECK(!ol_cr_other_get_player_stats_read_failed());

    ol::cr::tl_read_context = nullptr;
}

static void test_v6_read_context_error_propagates() {
    reset_state();
    ol::cr::SaveCtx ctx{true, false, 0x44520005u};
    ol::cr::tl_read_context = &ctx;

    FakeBitReader reader{};
    reader.overflow = 0;
    g_reader_value  = 40000;

    uint32_t r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(ctx.failed);
    CR_CHECK(ol_cr_other_get_player_stats_read_failed());

    reset_state();
    ctx = {false, false, 0x69u};
    ol::cr::tl_read_context = &ctx;
    reader.overflow = 1;
    g_reader_value  = 3;

    r = g_read_stat(&reader, 9, 0, 0);
    CR_CHECK_EQ(r, 65535u);
    CR_CHECK(ctx.failed);
    CR_CHECK(ol_cr_other_get_player_stats_read_failed());

    ol::cr::tl_read_context = nullptr;
}

/* ── Border helper: build common outdoor structures ──────────────────── */

struct BorderSetup {
    uint32_t          layout_flags;
    FakeLevel         level;
    FakeGrid          grid;
    FakeOutdoorContext ctx;
    FakeBorderGroup   group;
    FakeBorderPreset  preset;
};

static BorderSetup make_border_setup(int32_t gw, int32_t gh,
                                     int32_t span, int32_t pw, int32_t ph,
                                     int32_t mode, int32_t drlg_type,
                                     uint32_t seed_lo, uint32_t seed_hi,
                                     uint32_t flags, int32_t vc,
                                     uint32_t remaining) {
    BorderSetup s{};
    s.layout_flags          = flags;
    s.level.layout_flags_ptr = &s.layout_flags;
    s.level.seed_lo         = seed_lo;
    s.level.seed_hi         = seed_hi;
    s.level.drlg_type       = drlg_type;
    s.grid.width            = gw;
    s.grid.height           = gh;
    s.ctx.level             = &s.level;
    s.ctx.grid              = &s.grid;
    s.ctx.mode              = mode;
    s.group.span            = span;
    s.group.remaining       = remaining;
    s.preset.width          = pw;
    s.preset.height         = ph;
    s.preset.variant_count  = vc;
    return s;
}

/* ── V7: group null → fatal ──────────────────────────────────────────── */

static void test_v7() {
    reset_state();
    bool caught = false;
    if (setjmp(g_fatal_jmp) == 0) {
        g_place_border(0, reinterpret_cast<void *>(1),
                       nullptr, reinterpret_cast<void *>(1));
    } else {
        caught = true;
    }
    CR_CHECK(caught);
    CR_CHECK(g_fatal_msg.find("a secondary-border argument is null")
             != std::string::npos);
    CR_CHECK(g_fatal_msg.find("detail=0") != std::string::npos);
}

/* ── V8: span 0 → fatal ─────────────────────────────────────────────── */

static void test_v8() {
    reset_state();
    auto s = make_border_setup(4, 4, 0, 4, 4, 0, 0, 0, 0, 0, 0, 10);
    bool caught = false;
    if (setjmp(g_fatal_jmp) == 0) {
        g_place_border(0, &s.ctx, &s.group, &s.preset);
    } else {
        caught = true;
    }
    CR_CHECK(caught);
    CR_CHECK(g_fatal_msg.find("a secondary-border dimension is invalid")
             != std::string::npos);
}

/* ── V9: mode 0; grid 4×4; span 1; preset 4×4 → cols=1,rows=1 ──────── */

static void test_v9() {
    reset_state();
    g_can_place_return = true;
    g_remaining_offset =
        static_cast<intptr_t>(offsetof(FakeBorderGroup, remaining));
    g_remaining_after_place = 1;

    auto s = make_border_setup(4, 4, 1, 4, 4, 0, 0, 1, 0, 0, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(r);
    CR_CHECK_EQ(g_can_place_calls.size(), size_t{1});
    CR_CHECK_EQ(g_place_variant_calls.size(), size_t{1});
}

/* ── V10: mode 0; grid 3×3; span 1; preset 4×4 → cols=0, false ──────── */

static void test_v10() {
    reset_state();
    auto s = make_border_setup(3, 3, 1, 4, 4, 0, 0, 1, 0, 0, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(!r);
    CR_CHECK_EQ(g_can_place_calls.size(), size_t{0});
}

/* ── V11: grid 6×5; span 1; preset 4×4; seed {1,0}; can_place false ── */

static void test_v11() {
    reset_state();
    g_can_place_return = false;

    auto s = make_border_setup(6, 5, 1, 4, 4, 0, 0, 1, 0, 0, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(!r);
    CR_CHECK_EQ(g_can_place_calls.size(), size_t{6});

    for (uint32_t y = 0; y < 2u; y++) {
        for (uint32_t x = 0; x < 3u; x++) {
            CR_CHECK(calls_contain(x, y));
        }
    }
}

/* ── V12: as V11; can_place true; vc 0; remaining 1 → place(5), true ── */

static void test_v12() {
    reset_state();
    g_can_place_return = true;
    g_remaining_offset =
        static_cast<intptr_t>(offsetof(FakeBorderGroup, remaining));
    g_remaining_after_place = 1;

    auto s = make_border_setup(6, 5, 1, 4, 4, 0, 0, 1, 0, 0, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(r);
    CR_CHECK_EQ(g_place_variant_calls.size(), size_t{1});
    CR_CHECK_EQ(g_place_variant_calls[0], 5);
}

/* ── V13: as V12; vc 3; step mod 3 = 1 → place(10) ──────────────────── */

static void test_v13() {
    reset_state();
    g_can_place_return = true;
    g_remaining_offset =
        static_cast<intptr_t>(offsetof(FakeBorderGroup, remaining));
    g_remaining_after_place = 1;

    auto s = make_border_setup(6, 5, 1, 4, 4, 0, 0, 1, 0, 0, 3, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(r);
    CR_CHECK_EQ(g_place_variant_calls.size(), size_t{1});
    CR_CHECK_EQ(g_place_variant_calls[0], 10);
}

/* ── V14: adjusted mode; flags 0; skip (2,2) ─────────────────────────── */

static void test_v14() {
    reset_state();
    g_can_place_return = false;

    auto s = make_border_setup(5, 5, 1, 1, 1,
                               9 /* outdoor_ctx_mode_adjusted */,
                               10 /* drlg in [10,15] */,
                               1, 0, 0 /* flags */, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(!r);
    CR_CHECK_EQ(g_can_place_calls.size(), size_t{24});
    CR_CHECK(!calls_contain(2, 2));
}

/* ── V15: as V14; flags with mask set → adjust -1, cols 3 ───────────── */

static void test_v15() {
    reset_state();
    g_can_place_return = false;

    auto s = make_border_setup(5, 5, 1, 1, 1,
                               9, 10, 1, 0,
                               0x30 /* flags: mask set */, 0, 10);

    bool r = g_place_border(0, &s.ctx, &s.group, &s.preset);
    CR_CHECK(!r);
    CR_CHECK_EQ(g_can_place_calls.size(), size_t{14});
    CR_CHECK(!calls_contain(2, 2));
}

/* ── main ────────────────────────────────────────────────────────────── */

int main() {
    ol::cr::Bindings    bindings = make_bindings();
    ol::cr::ExportTable exports;
    ol_cr_register_other(exports.get(), bindings.get());
    ol_cr_other_set_fatal_handler(test_fatal_handler);

    g_read_stat = exports
        .find_by_ordinal<uint32_t(void *, uint32_t, uint64_t, uint64_t)>(1229);
    g_place_border =
        exports.find_by_ordinal<bool(uint8_t, void *, void *, void *)>(1355);

    CR_CHECK(g_read_stat != nullptr);
    CR_CHECK(g_place_border != nullptr);

    std::printf("Running Group 14 (other) tests...\n");

    test_v1();
    test_v2();
    test_v3();
    test_v4();
    test_v5();
    test_v6();
    test_v6_read_context_wide();
    test_v6_read_context_narrow();
    test_v6_read_context_error_propagates();
    test_v7();
    test_v8();
    test_v9();
    test_v10();
    test_v11();
    test_v12();
    test_v13();
    test_v14();
    test_v15();

    int passed = cr_test::g_tests_run - cr_test::g_tests_failed;
    std::printf("\nResults: %d/%d passed\n", passed, cr_test::g_tests_run);
    return cr_test::g_tests_failed > 0 ? 1 : 0;
}
