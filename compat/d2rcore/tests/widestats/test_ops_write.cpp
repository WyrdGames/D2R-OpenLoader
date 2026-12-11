/*
 * test_ops_write.cpp — Op engine: full-entry write rules and the recompute pass.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "ws_fake_game.hpp"

using namespace wsfake;

namespace {

constexpr uint32_t kStatA = 10;
constexpr uint32_t kStatB = 11;
constexpr uint32_t kStatC = 12;

struct CbCall {
    void* ctx;
    void* ownerUnit;
    void* source;
    uint64_t key;
    int32_t oldV;
    int32_t newV;
};

struct CbLog {
    int32_t count = 0;
    CbCall last{};
};

CbLog g_cb;

void record_cb(void* ctx, void* ownerUnit, void* source, uint64_t key, int32_t oldV, int32_t newV) {
    ++g_cb.count;
    g_cb.last = {ctx, ownerUnit, source, key, oldV, newV};
}

void arm_callback(FakeStatList& sl, void* ctx) {
    g_cb = {};
    sl.statChangeCb = reinterpret_cast<void*>(&record_cb);
    sl.statChangeCbCtx = ctx;
}

void write(FakeStatList& sl, uint32_t s, int32_t value, uint32_t layer = 0, void* source = nullptr) {
    ws::write_full_entry(&sl, s, layer, value, &g_isc_rows[s], source, 0);
}

bool recompute_flagged(const FakeStatList& sl) { return (sl.flags & kRecompute) != 0; }

/* ── write_full_entry ── */

void test_insert_update_remove() {
    World world;
    FakeStatList sl(kExt, 0, nullptr);
    write(sl, kStatA, 5);
    CR_CHECK(has_full(sl, kStatA));
    CR_CHECK_EQ(fullv(sl, kStatA), 5);
    write(sl, kStatA, 9);
    CR_CHECK_EQ(fullv(sl, kStatA), 9);
    CR_CHECK_EQ(sl.fullStats.count, 1);
    write(sl, kStatA, 0);
    CR_CHECK(!has_full(sl, kStatA));
    CR_CHECK_EQ(sl.fullStats.count, 0);
}

void test_layers_are_separate_entries() {
    World world;
    FakeStatList sl(kExt, 0, nullptr);
    write(sl, kStatA, 3, 0);
    write(sl, kStatA, 4, 2);
    CR_CHECK_EQ(fullv(sl, kStatA, 0), 3);
    CR_CHECK_EQ(fullv(sl, kStatA, 2), 4);
    write(sl, kStatA, 0, 0);
    CR_CHECK(!has_full(sl, kStatA, 0));
    CR_CHECK(has_full(sl, kStatA, 2));
}

void test_zero_for_absent_entry_is_dropped() {
    World world;
    g_isc_rows[kStatA].keepZero = 1;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    g_isc_rows[kStatA].flags = kIscFlagFCallback;
    FakeStatList sl(kExt, 0, nullptr);
    arm_callback(sl, nullptr);
    write(sl, kStatA, 0);
    CR_CHECK(!has_full(sl, kStatA));
    CR_CHECK_EQ(sl.fullStats.count, 0);
    CR_CHECK(!recompute_flagged(sl));
    CR_CHECK_EQ(g_cb.count, 0);

    write(sl, kStatB, 0);
    CR_CHECK_EQ(sl.fullStats.count, 0);
    CR_CHECK(!recompute_flagged(sl));
}

void test_zero_for_existing_entry_without_keep_zero_removes() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    g_isc_rows[kStatA].flags = kIscFlagFCallback;
    FakeStatList sl(kExt, 0, nullptr);
    add_full_entry(&sl, kStatA, 0, 7);
    arm_callback(sl, nullptr);
    write(sl, kStatA, 0);
    CR_CHECK(!has_full(sl, kStatA));
    CR_CHECK(!recompute_flagged(sl));
    CR_CHECK_EQ(g_cb.count, 1);
    CR_CHECK_EQ(g_cb.last.oldV, 7);
    CR_CHECK_EQ(g_cb.last.newV, 0);
}

void test_zero_for_existing_entry_with_keep_zero_stays() {
    World world;
    g_isc_rows[kStatA].keepZero = 1;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    FakeStatList sl(kExt, 0, nullptr);
    add_full_entry(&sl, kStatA, 0, 7);
    write(sl, kStatA, 0);
    CR_CHECK(has_full(sl, kStatA));
    CR_CHECK_EQ(fullv(sl, kStatA), 0);
    // The keep branch flags a zero value too: the value need not be positive.
    CR_CHECK(recompute_flagged(sl));
}

void test_keep_zero_row_does_not_insert_zero() {
    World world;
    g_isc_rows[kStatA].keepZero = 1;
    FakeStatList sl(kExt, 0, nullptr);
    write(sl, kStatA, 0);
    CR_CHECK(!has_full(sl, kStatA));
    write(sl, kStatA, 4);
    CR_CHECK_EQ(fullv(sl, kStatA), 4);
    write(sl, kStatA, 0);
    CR_CHECK(has_full(sl, kStatA));
    CR_CHECK_EQ(fullv(sl, kStatA), 0);
}

void test_recompute_flag_rules() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    // positive on a recompute row
    {
        FakeStatList sl(kExt, 0, nullptr);
        write(sl, kStatA, 3);
        CR_CHECK(recompute_flagged(sl));
    }
    // negative on a recompute row: the old value > 0 rule is gone
    {
        FakeStatList sl(kExt, 0, nullptr);
        write(sl, kStatA, -3);
        CR_CHECK(has_full(sl, kStatA));
        CR_CHECK(recompute_flagged(sl));
    }
    // a row without the byte never flags
    {
        FakeStatList sl(kExt, 0, nullptr);
        write(sl, kStatB, 3);
        write(sl, kStatB, -3);
        CR_CHECK(!recompute_flagged(sl));
    }
    // the update of an existing entry flags as well, and other bits survive
    {
        FakeStatList sl(kExt | kTracked, 0, nullptr);
        add_full_entry(&sl, kStatA, 0, 1);
        write(sl, kStatA, 2);
        CR_CHECK_EQ(sl.flags, kExt | kTracked | kRecompute);
    }
    // removal does not flag
    {
        FakeStatList sl(kExt, 0, nullptr);
        add_full_entry(&sl, kStatA, 0, 1);
        write(sl, kStatA, 0);
        CR_CHECK(!has_full(sl, kStatA));
        CR_CHECK(!recompute_flagged(sl));
    }
}

void test_callback_rules() {
    World world;
    g_isc_rows[kStatA].flags = kIscFlagFCallback;
    FakeUnit owner = make_unit(kPlayer, nullptr, 3);
    int ctxToken = 0;
    int srcToken = 0;
    FakeStatList sl(kExt, 0, &owner);
    arm_callback(sl, &ctxToken);

    write(sl, kStatA, 5, 1, &srcToken);
    CR_CHECK_EQ(g_cb.count, 1);
    CR_CHECK(g_cb.last.ctx == &ctxToken);
    CR_CHECK(g_cb.last.ownerUnit == &owner);
    CR_CHECK(g_cb.last.source == &srcToken);
    CR_CHECK(g_cb.last.key == ws::make_key(kStatA, 1));
    CR_CHECK_EQ(g_cb.last.oldV, 0);
    CR_CHECK_EQ(g_cb.last.newV, 5);

    write(sl, kStatA, 5, 1);
    CR_CHECK_EQ(g_cb.count, 1);

    write(sl, kStatA, 8, 1);
    CR_CHECK_EQ(g_cb.count, 2);
    CR_CHECK_EQ(g_cb.last.oldV, 5);
    CR_CHECK_EQ(g_cb.last.newV, 8);

    // a row without the callback flag stays quiet
    write(sl, kStatB, 4);
    CR_CHECK_EQ(g_cb.count, 2);

    // no callback installed: the write still lands
    FakeStatList bare(kExt, 0, nullptr);
    write(bare, kStatA, 6);
    CR_CHECK_EQ(fullv(bare, kStatA), 6);
}

/* ── op_recompute_pass (rows without op source or inputs: a recompute writes the aggregate) ── */

void test_pass_gate() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    ws::OpCtx ctx{0};

    // extended without the flag
    {
        FakeStatList sl(kExt, 0, nullptr);
        add_base_entry(&sl, kStatA, 0, 5);
        add_full_entry(&sl, kStatA, 0, 1);
        ws::op_recompute_pass(ctx, &sl);
        CR_CHECK_EQ(fullv(sl, kStatA), 1);
    }
    // flag without extended
    {
        FakeStatList sl(kRecompute, 0, nullptr);
        add_base_entry(&sl, kStatA, 0, 5);
        add_full_entry(&sl, kStatA, 0, 1);
        ws::op_recompute_pass(ctx, &sl);
        CR_CHECK_EQ(fullv(sl, kStatA), 1);
    }
    // both
    {
        FakeStatList sl(kExt | kRecompute, 0, nullptr);
        add_base_entry(&sl, kStatA, 0, 5);
        add_full_entry(&sl, kStatA, 0, 1);
        ws::op_recompute_pass(ctx, &sl);
        CR_CHECK_EQ(fullv(sl, kStatA), 5);
    }
}

void test_pass_mixed_rows_and_flag_stays_set() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    g_isc_rows[kStatC].recomputeOnChange = 1;
    ws::OpCtx ctx{0};

    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    add_base_entry(&sl, kStatA, 0, 5);
    add_base_entry(&sl, kStatB, 0, 6);
    add_base_entry(&sl, kStatC, 0, 7);
    add_full_entry(&sl, kStatA, 0, 100);
    add_full_entry(&sl, kStatB, 0, 200);
    add_full_entry(&sl, kStatC, 0, 300);

    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(fullv(sl, kStatA), 5);
    CR_CHECK_EQ(fullv(sl, kStatB), 200);
    CR_CHECK_EQ(fullv(sl, kStatC), 7);
    CR_CHECK(recompute_flagged(sl));
    CR_CHECK_EQ(basev(sl, kStatA), 5);
}

void test_pass_ignores_keys_without_a_row_or_recompute_byte() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    ws::OpCtx ctx{0};

    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    add_base_entry(&sl, kStatA, 0, 5);
    add_full_entry(&sl, kStatA, 0, 1);
    add_full_entry(&sl, 600, 0, 9);  // past the fake row table: no row
    add_full_entry(&sl, kStatB, 0, 9);
    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(fullv(sl, kStatA), 5);
    CR_CHECK_EQ(fullv(sl, 600), 9);
    CR_CHECK_EQ(fullv(sl, kStatB), 9);
}

void test_pass_no_recompute_rows_leaves_list_untouched() {
    World world;
    ws::OpCtx ctx{0};
    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    add_base_entry(&sl, kStatB, 0, 6);
    add_full_entry(&sl, kStatB, 0, 2);
    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(fullv(sl, kStatB), 2);
    CR_CHECK_EQ(sl.fullStats.count, 1);
    CR_CHECK_EQ(sl.flags, kExt | kRecompute);
}

void test_pass_removals_do_not_skip_later_keys() {
    World world;
    for (uint32_t s : {kStatA, kStatB, kStatC}) g_isc_rows[s].recomputeOnChange = 1;
    ws::OpCtx ctx{0};

    // no base: every aggregate is zero, so each recompute removes its entry
    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    add_full_entry(&sl, kStatA, 0, 1);
    add_full_entry(&sl, kStatB, 0, 2);
    add_full_entry(&sl, kStatC, 0, 3);
    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(sl.fullStats.count, 0);
    CR_CHECK(recompute_flagged(sl));
}

void test_pass_keep_zero_row_stays_at_zero() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    g_isc_rows[kStatA].keepZero = 1;
    ws::OpCtx ctx{0};
    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    add_full_entry(&sl, kStatA, 0, 4);
    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK(has_full(sl, kStatA));
    CR_CHECK_EQ(fullv(sl, kStatA), 0);
}

void test_pass_per_layer_and_modifiers() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    ws::OpCtx ctx{0};

    FakeStatList mod(0, 0, nullptr);
    add_base_entry(&mod, kStatA, 0, 10);
    add_base_entry(&mod, kStatA, 3, 20);

    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    sl.firstMod = &mod;
    add_base_entry(&sl, kStatA, 0, 1);
    add_full_entry(&sl, kStatA, 0, 0x7777);
    add_full_entry(&sl, kStatA, 3, 0x7777);

    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(fullv(sl, kStatA, 0), 11);
    CR_CHECK_EQ(fullv(sl, kStatA, 3), 20);
}

void test_pass_passes_a_null_source_to_callbacks() {
    World world;
    g_isc_rows[kStatA].recomputeOnChange = 1;
    g_isc_rows[kStatA].flags = kIscFlagFCallback;
    ws::OpCtx ctx{0};
    int token = 0;
    FakeStatList sl(kExt | kRecompute, 0, nullptr);
    arm_callback(sl, &token);
    add_base_entry(&sl, kStatA, 0, 5);
    add_full_entry(&sl, kStatA, 0, 1);
    ws::op_recompute_pass(ctx, &sl);
    CR_CHECK_EQ(g_cb.count, 1);
    CR_CHECK(g_cb.last.source == nullptr);
    CR_CHECK_EQ(g_cb.last.oldV, 1);
    CR_CHECK_EQ(g_cb.last.newV, 5);
}

} // namespace

int main() {
    {
        World world;
        CR_CHECK(world.ready());
    }
    test_insert_update_remove();
    test_layers_are_separate_entries();
    test_zero_for_absent_entry_is_dropped();
    test_zero_for_existing_entry_without_keep_zero_removes();
    test_zero_for_existing_entry_with_keep_zero_stays();
    test_keep_zero_row_does_not_insert_zero();
    test_recompute_flag_rules();
    test_callback_rules();
    test_pass_gate();
    test_pass_mixed_rows_and_flag_stays_set();
    test_pass_ignores_keys_without_a_row_or_recompute_byte();
    test_pass_no_recompute_rows_leaves_list_untouched();
    test_pass_removals_do_not_skip_later_keys();
    test_pass_keep_zero_row_stays_at_zero();
    test_pass_per_layer_and_modifiers();
    test_pass_passes_a_null_source_to_callbacks();
    return wsfake::finish("Op write tests");
}
