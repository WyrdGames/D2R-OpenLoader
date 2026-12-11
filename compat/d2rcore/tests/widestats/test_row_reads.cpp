/*
 * test_row_reads.cpp — Typed ItemStatCost row reads and the op-engine seam.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "ws_fake_game.hpp"

#include <cstring>

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings);

using namespace wsfake;

namespace {

/* A row whose bytes are all 0xA5, so a read at the wrong width or offset shows up. */
FakeISCRow& garbage_row(uint32_t stat) {
    std::memset(&g_isc_rows[stat], 0xA5, sizeof(FakeISCRow));
    return g_isc_rows[stat];
}

void test_flags_and_bytes() {
    World world;
    FakeISCRow& r = garbage_row(5);
    r.flags = kIscFlagDamagerelated | kIscFlagQueueChanged;
    r.keepZero = 0;
    r.hasOpSource = 1;
    r.hasOpInputs = 0;
    r.recomputeOnChange = 1;
    r.op = 13;
    CR_CHECK(ws::is_damage_related(&r));
    CR_CHECK(ws::isc_queue_changed(&r));
    CR_CHECK(!ws::isc_fmin(&r));
    CR_CHECK(!ws::isc_fcallback(&r));
    CR_CHECK(!ws::is_signed_stat(&r));
    CR_CHECK(!ws::isc_keep_zero(&r));
    CR_CHECK(ws::isc_has_op_source(&r));
    CR_CHECK(!ws::isc_has_op_inputs(&r));
    CR_CHECK(ws::isc_recompute_on_change(&r));
    CR_CHECK_EQ(ws::isc_op(&r), 13);
    r.flags = kIscFlagFMin | kIscFlagFCallback | kIscFlagSigned;
    CR_CHECK(!ws::is_damage_related(&r));
    CR_CHECK(ws::isc_fmin(&r));
    CR_CHECK(ws::isc_fcallback(&r));
    CR_CHECK(ws::is_signed_stat(&r));
}

void test_arrays() {
    World world;
    FakeISCRow& r = g_isc_rows[7];
    r.opStat[0] = 11;
    r.opStat[1] = 22;
    CR_CHECK_EQ(ws::isc_op_stat(&r, 0), 11);
    CR_CHECK_EQ(ws::isc_op_stat(&r, 1), 22);
    CR_CHECK_EQ(ws::isc_op_stat(&r, 2), ws::kIscNoStat);
    CR_CHECK_EQ(ws::isc_op_stat(&r, 3), ws::kIscNoStat);
    CR_CHECK_EQ(ws::isc_op_stat(&r, -1), ws::kIscNoStat);

    r.dependents[0] = 40;
    r.dependents[1] = 41;
    r.dependents[kFakeDependentsMax - 1] = 99;
    CR_CHECK_EQ(ws::isc_dependent(&r, 0), 40);
    CR_CHECK_EQ(ws::isc_dependent(&r, 1), 41);
    CR_CHECK_EQ(ws::isc_dependent(&r, 2), ws::kIscNoStat);
    CR_CHECK_EQ(ws::isc_dependent(&r, kFakeDependentsMax - 1), 99);
    CR_CHECK_EQ(ws::isc_dependent(&r, kFakeDependentsMax), ws::kIscNoStat);

    r.opInputs[0] = {300, 12, 13, 7};
    r.opInputs[2] = {0xfffe, 65, 5, 255};
    r.opInputs[kFakeOpInputsMax - 1] = {1, 2, 3, 4};
    ws::OpInput a = ws::isc_op_input(&r, 0);
    CR_CHECK_EQ(a.opBase, 300);
    CR_CHECK_EQ(a.stat, 12);
    CR_CHECK_EQ(a.op, 13);
    CR_CHECK_EQ(a.param, 7);
    CR_CHECK_EQ(ws::isc_op_input(&r, 1).op, 0);
    ws::OpInput c = ws::isc_op_input(&r, 2);
    CR_CHECK_EQ(c.opBase, 0xfffe);
    CR_CHECK_EQ(c.stat, 65);
    CR_CHECK_EQ(c.op, 5);
    CR_CHECK_EQ(c.param, 255);
    CR_CHECK_EQ(ws::isc_op_input(&r, kFakeOpInputsMax - 1).stat, 2);
    ws::OpInput past = ws::isc_op_input(&r, kFakeOpInputsMax);
    CR_CHECK_EQ(past.op, 0);
    CR_CHECK_EQ(past.stat, ws::kIscNoStat);
}

void test_unbound_reads_empty() {
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    reset();
    register_core_bindings(bindings);
    for (const char* name : {"game.field.ItemStatCost.hasOpSource", "game.field.ItemStatCost.opStat",
                             "game.field.ItemStatCost.dependents", "game.field.ItemStatCost.opInputs"})
        bindings.set_fn(name, nullptr);
    for (const char* name : {"game.const.isc_flag_damagerelated", "game.const.isc_op_inputs_max"})
        bindings.set_const(name, 0);
    ol_cr_register_widestats(exports.get(), bindings.get());

    FakeISCRow& r = garbage_row(9);
    CR_CHECK(!ws::isc_has_op_source(&r));
    CR_CHECK(!ws::is_damage_related(&r));
    CR_CHECK_EQ(ws::isc_op_stat(&r, 0), ws::kIscNoStat);
    CR_CHECK_EQ(ws::isc_dependent(&r, 0), ws::kIscNoStat);
    CR_CHECK_EQ(ws::isc_op_input(&r, 0).op, 0);
    CR_CHECK(ws::g_ws.layoutBlocker == nullptr);
}

void test_list_dc() {
    World world;
    FakeUnit owner{};
    owner.dataCtx = 9;
    FakeStatList owned(kExt, kPlayer, &owner);
    FakeStatList bare(kExt, kPlayer, nullptr);
    CR_CHECK_EQ(ws::list_dc(ws::OpCtx{3}, &owned), 9);
    CR_CHECK_EQ(ws::list_dc(ws::OpCtx{3}, &bare), 3);
}

void test_fmin_adjust() {
    World world;
    g_isc_rows[39].flags |= kIscFlagFMin;
    g_isc_rows[39].minAccr = 2;
    g_isc_rows[39].valShift = 8;
    FakeUnit owner{};
    owner.type = kPlayer;
    FakeStatList sl(kExt, kPlayer, &owner);
    CR_CHECK_EQ(ws::fmin_adjust(&g_isc_rows[39], &sl, 1), 512);
    CR_CHECK_EQ(ws::fmin_adjust(&g_isc_rows[39], &sl, 600), 600);
    owner.type = kItem;
    CR_CHECK_EQ(ws::fmin_adjust(&g_isc_rows[39], &sl, 1), 1);
    owner.type = kMonster;
    sl.flags = 0;
    CR_CHECK_EQ(ws::fmin_adjust(&g_isc_rows[39], &sl, 1), 1);
    sl.flags = kExt;
    g_isc_rows[39].flags = 0;
    CR_CHECK_EQ(ws::fmin_adjust(&g_isc_rows[39], &sl, 1), 1);
}

} // namespace

int main() {
    test_flags_and_bytes();
    test_arrays();
    test_unbound_reads_empty();
    test_list_dc();
    test_fmin_adjust();
    return wsfake::finish("Row read tests");
}
