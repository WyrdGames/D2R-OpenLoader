/*
 * test_ops_aggregate.cpp — Op engine: aggregate and percent-helper tests.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "ws_fake_game.hpp"

#include <climits>
#include <cstdint>

using namespace wsfake;

namespace {

constexpr uint32_t kTarget = 20;
constexpr uint32_t kBandTarget = 9;
constexpr uint32_t kSrc = 30;
constexpr uint32_t kSrc2 = 31;
constexpr uint32_t kBaseStat = 12;
constexpr uint16_t kNoBase = 0xffff;

const ws::OpCtx kCtx{0};

int32_t agg(FakeStatList& l, uint32_t s = kTarget) {
    return ws::op_aggregate(kCtx, &l, ws::make_key(s, 0));
}

// Sets record `idx` of `target`'s input list and marks the row as fed by inputs.
void input(uint32_t target, int idx, uint16_t opBase, uint32_t stat, uint8_t op, uint8_t param = 0) {
    FakeISCRow& r = g_isc_rows[target];
    r.hasOpInputs = 1;
    r.opInputs[idx] = {opBase, static_cast<uint16_t>(stat), op, param};
}

void test_base_and_modifiers() {
    World world;
    FakeStatList l;
    FakeStatList m1;
    FakeStatList m2(kExt, 0, nullptr);
    FakeStatList onSecond;
    add_base_entry(&l, kTarget, 0, 7);
    add_base_entry(&m1, kTarget, 0, 5);
    add_base_entry(&m2, kTarget, 0, 99);
    add_full_entry(&m2, kTarget, 0, 3);
    add_base_entry(&onSecond, kTarget, 0, 100);
    l.firstMod = &m1;
    m1.next = &m2;
    l.secondModHead = &onSecond;
    CR_CHECK_EQ(agg(l), 15);

    FakeStatList empty;
    CR_CHECK_EQ(agg(empty), 0);
    CR_CHECK_EQ(agg(l, 600), 0);
    add_base_entry(&l, 600, 0, 4);
    CR_CHECK_EQ(agg(l, 600), 0);

    // a disabled flag on the first chain does not skip a modifier
    m1.flags = kDisabled;
    CR_CHECK_EQ(agg(l), 15);

    // a layer-keyed entry is its own key
    add_base_entry(&l, kTarget, 3, 50);
    CR_CHECK_EQ(agg(l), 15);
    CR_CHECK_EQ(ws::op_aggregate(kCtx, &l, ws::make_key(kTarget, 3)), 50);
}

void test_modifier_sum_width() {
    World world;
    for (uint32_t s : {kBandTarget, kTarget}) {
        FakeStatList l;
        FakeStatList m;
        add_base_entry(&l, s, 0, INT32_MAX - 1);
        add_base_entry(&m, s, 0, 10);
        l.firstMod = &m;
        CR_CHECK_EQ(agg(l, s), INT32_MAX);

        FakeStatList n;
        FakeStatList nm;
        add_base_entry(&n, s, 0, INT32_MIN + 1);
        add_base_entry(&nm, s, 0, -10);
        n.firstMod = &nm;
        CR_CHECK_EQ(agg(n, s), INT32_MIN);

        // Intermediate 64-bit sum must not clamp per step.
        FakeStatList acc;
        FakeStatList m1;
        FakeStatList m2;
        add_base_entry(&acc, s, 0, 2000000000);
        add_base_entry(&m1, s, 0, 2000000000);
        add_base_entry(&m2, s, 0, -1500000000);
        FakeStatList m3;
        add_base_entry(&m3, s, 0, -1500000000);
        acc.firstMod = &m1;
        m1.next = &m2;
        m2.next = &m3;
        CR_CHECK_EQ(agg(acc, s), 1000000000);

        FakeStatList edge;
        FakeStatList em1;
        FakeStatList em2;
        add_base_entry(&edge, s, 0, INT32_MAX);
        add_base_entry(&em1, s, 0, 100);
        add_base_entry(&em2, s, 0, -100);
        edge.firstMod = &em1;
        em1.next = &em2;
        CR_CHECK_EQ(agg(edge, s), INT32_MAX);

        FakeStatList negAcc;
        FakeStatList nm1;
        FakeStatList nm2;
        FakeStatList nm3;
        add_base_entry(&negAcc, s, 0, -2000000000);
        add_base_entry(&nm1, s, 0, -2000000000);
        add_base_entry(&nm2, s, 0, 1500000000);
        add_base_entry(&nm3, s, 0, 1500000000);
        negAcc.firstMod = &nm1;
        nm1.next = &nm2;
        nm2.next = &nm3;
        CR_CHECK_EQ(agg(negAcc, s), -1000000000);
    }
}

void test_inactive_modifier() {
    World world;
    g_isc_rows[kTarget].flags = kIscFlagDamagerelated;
    FakeStatList l;
    FakeStatList active;
    FakeStatList inactive(kInactive, 0, nullptr);
    add_base_entry(&l, kTarget, 0, 1);
    add_base_entry(&active, kTarget, 0, 10);
    add_base_entry(&inactive, kTarget, 0, 100);
    l.firstMod = &inactive;
    inactive.next = &active;
    CR_CHECK_EQ(agg(l), 11);

    // the same modifier counts for a stat that is not damage related
    add_base_entry(&l, kSrc, 0, 1);
    add_base_entry(&active, kSrc, 0, 10);
    add_base_entry(&inactive, kSrc, 0, 100);
    CR_CHECK_EQ(agg(l, kSrc), 111);

    // an inactive modifier on a damage-related row is skipped in the saturating band too
    g_isc_rows[kBandTarget].flags = kIscFlagDamagerelated;
    add_base_entry(&inactive, kBandTarget, 0, 500);
    add_base_entry(&active, kBandTarget, 0, 5);
    CR_CHECK_EQ(agg(l, kBandTarget), 5);
}

void test_inputs_need_flag() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 50);
    g_isc_rows[kTarget].opInputs[0] = {kNoBase, kSrc, 1, 0};
    CR_CHECK_EQ(agg(l), 200);
    g_isc_rows[kTarget].hasOpInputs = 1;
    CR_CHECK_EQ(agg(l), 300);
}

void test_op1_player_owner() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 50);
    input(kTarget, 0, kNoBase, kSrc, 1);
    CR_CHECK_EQ(agg(l), 300);

    // the percentage base is the value with the modifiers, before the input
    FakeStatList m;
    add_base_entry(&m, kTarget, 0, 100);
    l.firstMod = &m;
    CR_CHECK_EQ(agg(l), 450);

    // no owner unit: no term
    FakeStatList orphan;
    add_base_entry(&orphan, kTarget, 0, 200);
    add_base_entry(&orphan, kSrc, 0, 50);
    CR_CHECK_EQ(agg(orphan), 200);
}

void test_item_branch(uint8_t op) {
    World world;
    FakeUnit iu = make_unit(kItem, nullptr);
    FakeStatList itemList;
    FakeStatList l(0, kItem, &iu);
    add_base_entry(&l, kTarget, 0, 5);
    add_base_entry(&l, kSrc, 0, 10);
    input(kTarget, 0, kNoBase, kSrc, op);

    // no stat list on the item
    CR_CHECK_EQ(agg(l), 5);
    iu.statList = &itemList;
    // the item's list has no entry for the target
    CR_CHECK_EQ(agg(l), 5);
    add_base_entry(&itemList, kTarget, 0, 0);
    CR_CHECK_EQ(agg(l), 5);

    // the percentage base is the item's own base of the target stat
    add_base_entry(&itemList, kTarget, 0, 1000);
    CR_CHECK_EQ(agg(l), 105);

    // the item's effective array is not consulted
    add_full_entry(&itemList, kTarget, 0, 4000);
    CR_CHECK_EQ(agg(l), 105);
}

void test_item_branch_fmin() {
    World world;
    FakeISCRow& row = g_isc_rows[kTarget];
    row.flags = kIscFlagFMin;
    row.minAccr = 100;
    row.valShift = 1;
    FakeUnit iu = make_unit(kItem, nullptr);
    FakeUnit holder = make_unit(kPlayer, nullptr);
    FakeStatList itemList(kExt, 0, &holder);
    iu.statList = &itemList;
    FakeStatList l(0, kItem, &iu);
    add_base_entry(&l, kTarget, 0, 5);
    add_base_entry(&l, kSrc, 0, 10);
    input(kTarget, 0, kNoBase, kSrc, 1);

    add_base_entry(&itemList, kTarget, 0, 50);
    CR_CHECK_EQ(agg(l), 25);
    add_base_entry(&itemList, kTarget, 0, 150);
    CR_CHECK_EQ(agg(l), 20);

    // an item list that is not extended is not raised
    FakeStatList plain(0, 0, &holder);
    add_base_entry(&plain, kTarget, 0, 50);
    iu.statList = &plain;
    CR_CHECK_EQ(agg(l), 10);
}

void test_op13_owner_kinds() {
    World world;
    input(kTarget, 0, kNoBase, kSrc, 13);
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList onPlayer(0, kPlayer, &pu);
    add_base_entry(&onPlayer, kTarget, 0, 200);
    add_base_entry(&onPlayer, kSrc, 0, 50);
    CR_CHECK_EQ(agg(onPlayer), 200);

    FakeStatList orphan;
    add_base_entry(&orphan, kTarget, 0, 200);
    add_base_entry(&orphan, kSrc, 0, 50);
    CR_CHECK_EQ(agg(orphan), 200);
}

void test_op11_owner_kinds() {
    World world;
    input(kTarget, 0, kNoBase, kSrc, 11);
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeUnit mu = make_unit(kMonster, nullptr);
    FakeUnit ou = make_unit(kObject, nullptr);
    FakeUnit iu = make_unit(kItem, nullptr);
    FakeStatList onPlayer(0, kPlayer, &pu);
    FakeStatList onMonster(0, kMonster, &mu);
    FakeStatList onObject(0, kObject, &ou);
    FakeStatList onItem(0, kItem, &iu);
    FakeStatList orphan;
    for (FakeStatList* l : {&onPlayer, &onMonster, &onObject, &onItem, &orphan}) {
        add_base_entry(l, kTarget, 0, 200);
        add_base_entry(l, kSrc, 0, 50);
    }
    CR_CHECK_EQ(agg(onPlayer), 300);
    CR_CHECK_EQ(agg(onMonster), 300);
    CR_CHECK_EQ(agg(onObject), 200);
    CR_CHECK_EQ(agg(onItem), 200);
    CR_CHECK_EQ(agg(orphan), 200);

    // op 11 on an item never takes the item's own base, even with one present
    FakeStatList itemList;
    add_base_entry(&itemList, kTarget, 0, 1000);
    iu.statList = &itemList;
    CR_CHECK_EQ(agg(onItem), 200);
}

void test_op2_op3() {
    World world;
    g_isc_rows[kBaseStat].valShift = 0;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kBaseStat, 0, 8);
    add_base_entry(&l, kSrc, 0, 16);
    input(kTarget, 0, kBaseStat, kSrc, 2, 3);
    CR_CHECK_EQ(agg(l), 216);

    // op 3 is a percentage of the snapshot taken before any input
    add_base_entry(&l, kSrc2, 0, 50);
    input(kTarget, 1, kBaseStat, kSrc2, 3, 0);
    CR_CHECK_EQ(agg(l), 200 + 16 + 400 * 200 / 100);

    // the base points come from the list's effective array
    g_isc_rows[kTarget].opInputs[1].op = 0;
    FakeStatList ext(kExt, kPlayer, &pu);
    add_base_entry(&ext, kTarget, 0, 200);
    add_base_entry(&ext, kBaseStat, 0, 1000);
    add_full_entry(&ext, kBaseStat, 0, 8);
    add_base_entry(&ext, kSrc, 0, 16);
    CR_CHECK_EQ(agg(ext), 216);
}

void test_op2_op3_owner_types() {
    World world;
    input(kTarget, 0, kBaseStat, kSrc, 2, 3);
    FakeUnit mu = make_unit(kMonster, nullptr);
    FakeStatList onMonster(0, kMonster, &mu);
    FakeStatList onObject(0, kObject, nullptr);
    FakeStatList onItem(0, kItem, nullptr);
    for (FakeStatList* l : {&onMonster, &onObject, &onItem}) {
        add_base_entry(l, kTarget, 0, 200);
        add_base_entry(l, kBaseStat, 0, 8);
        add_base_entry(l, kSrc, 0, 16);
    }
    CR_CHECK_EQ(agg(onMonster), 216);
    CR_CHECK_EQ(agg(onObject), 200);
    CR_CHECK_EQ(agg(onItem), 200);

    g_isc_rows[kTarget].opInputs[0].op = 3;
    CR_CHECK_EQ(agg(onObject), 200);
    CR_CHECK_EQ(agg(onItem), 200);
}

void test_op2_skips() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 16);

    input(kTarget, 0, kNoBase, kSrc, 2, 3);
    CR_CHECK_EQ(agg(l), 200);

    // a base stat without a row
    input(kTarget, 0, 600, kSrc, 2, 3);
    add_base_entry(&l, 600, 0, 8);
    CR_CHECK_EQ(agg(l), 200);

    // m <= 0 after the shift
    g_isc_rows[kBaseStat].valShift = 2;
    input(kTarget, 0, kBaseStat, kSrc, 2, 3);
    add_base_entry(&l, kBaseStat, 0, 3);
    CR_CHECK_EQ(agg(l), 200);
    g_isc_rows[kBaseStat].valShift = 0;
    add_base_entry(&l, kBaseStat, 0, 0);
    CR_CHECK_EQ(agg(l), 200);
    add_base_entry(&l, kBaseStat, 0, -8);
    CR_CHECK_EQ(agg(l), 200);

    // m = bv >> shift
    g_isc_rows[kBaseStat].valShift = 1;
    add_base_entry(&l, kBaseStat, 0, 16);
    CR_CHECK_EQ(agg(l), 216);
}

void test_op2_widths() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList unitList;
    add_base_entry(&unitList, kBaseStat, 0, 8);
    pu.statList = &unitList;

    for (uint32_t s : {kBandTarget, kTarget}) {
        FakeStatList l(0, kPlayer, &pu);
        l.unit = &pu;
        add_base_entry(&l, kBaseStat, 0, 8);
        add_base_entry(&l, kSrc, 0, INT32_MAX);
        input(s, 0, kBaseStat, kSrc, 2, 0);
        CR_CHECK_EQ(agg(l, s), INT32_MAX);

        input(s, 0, kBaseStat, kSrc, 2, 3);
        CR_CHECK_EQ(agg(l, s), INT32_MAX);

        add_base_entry(&l, kSrc, 0, INT32_MIN);
        input(s, 0, kBaseStat, kSrc, 2, 0);
        CR_CHECK_EQ(agg(l, s), INT32_MIN);

        // Saturating addition for ops 2 and 4.
        FakeStatList addList(0, kPlayer, &pu);
        addList.unit = &pu;
        add_base_entry(&addList, kBaseStat, 0, 8);
        add_base_entry(&addList, kSrc, 0, 16);
        add_base_entry(&addList, s, 0, INT32_MAX - 1);
        input(s, 0, kBaseStat, kSrc, 2, 3);
        CR_CHECK_EQ(agg(addList, s), INT32_MAX);
        input(s, 0, kBaseStat, kSrc, 4, 3);
        CR_CHECK_EQ(agg(addList, s), INT32_MAX);

        add_base_entry(&addList, kSrc, 0, -16);
        add_base_entry(&addList, s, 0, INT32_MIN + 1);
        input(s, 0, kBaseStat, kSrc, 2, 3);
        CR_CHECK_EQ(agg(addList, s), INT32_MIN);
        input(s, 0, kBaseStat, kSrc, 4, 3);
        CR_CHECK_EQ(agg(addList, s), INT32_MIN);

        // Saturating percentage scaling for ops 3 and 5.
        FakeStatList pctList(0, kPlayer, &pu);
        pctList.unit = &pu;
        add_base_entry(&pctList, kBaseStat, 0, 8);
        add_base_entry(&pctList, s, 0, 1000);
        add_base_entry(&pctList, kSrc, 0, INT32_MAX);
        input(s, 0, kBaseStat, kSrc, 3, 0);
        CR_CHECK_EQ(agg(pctList, s), INT32_MAX);
        input(s, 0, kBaseStat, kSrc, 5, 0);
        CR_CHECK_EQ(agg(pctList, s), INT32_MAX);

        add_base_entry(&pctList, kSrc, 0, INT32_MIN);
        input(s, 0, kBaseStat, kSrc, 3, 0);
        CR_CHECK_EQ(agg(pctList, s), INT32_MIN);
        input(s, 0, kBaseStat, kSrc, 5, 0);
        CR_CHECK_EQ(agg(pctList, s), INT32_MIN);
    }

    // Arithmetic right shift preserves sign.
    FakeStatList n(0, kPlayer, &pu);
    add_base_entry(&n, kBaseStat, 0, 8);
    add_base_entry(&n, kSrc, 0, -16);
    input(kTarget, 0, kBaseStat, kSrc, 2, 3);
    input(kBandTarget, 0, kBaseStat, kSrc, 2, 3);
    CR_CHECK_EQ(agg(n, kTarget), -16);
    CR_CHECK_EQ(agg(n, kBandTarget), -16);
}

void test_op4_op5() {
    World world;
    g_isc_rows[kBaseStat].valShift = 0;
    FakeStatList unitList;
    add_base_entry(&unitList, kBaseStat, 0, 8);
    FakeUnit pu = make_unit(kPlayer, &unitList);
    FakeStatList l(0, kObject, nullptr);
    l.unit = &pu;
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kBaseStat, 0, 1000);
    add_base_entry(&l, kSrc, 0, 16);
    input(kTarget, 0, kBaseStat, kSrc, 4, 3);

    // the base points come from the unit's list, and the list's owner type does not matter
    CR_CHECK_EQ(agg(l), 216);

    // op 5 is a percentage of the snapshot
    add_base_entry(&l, kSrc2, 0, 50);
    input(kTarget, 1, kBaseStat, kSrc2, 5, 0);
    CR_CHECK_EQ(agg(l), 200 + 16 + 400 * 200 / 100);

    FakeUnit monster = make_unit(kMonster, &unitList);
    l.unit = &monster;
    CR_CHECK_EQ(agg(l), 200 + 16 + 400 * 200 / 100);
}

void test_op4_op5_skips() {
    World world;
    g_isc_rows[kBaseStat].valShift = 0;
    FakeStatList unitList;
    add_base_entry(&unitList, kBaseStat, 0, 8);
    FakeUnit pu = make_unit(kPlayer, &unitList);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kBaseStat, 0, 8);
    add_base_entry(&l, kSrc, 0, 16);
    input(kTarget, 0, kBaseStat, kSrc, 4, 3);
    input(kTarget, 1, kBaseStat, kSrc, 5, 3);

    // no unit
    CR_CHECK_EQ(agg(l), 200);
    // a unit that is neither player nor monster
    FakeUnit ou = make_unit(kObject, &unitList);
    l.unit = &ou;
    CR_CHECK_EQ(agg(l), 200);
    FakeUnit iu = make_unit(kItem, &unitList);
    l.unit = &iu;
    CR_CHECK_EQ(agg(l), 200);

    // a unit without a stat list, and an unbound base stat
    FakeUnit bare = make_unit(kPlayer, nullptr);
    l.unit = &bare;
    CR_CHECK_EQ(agg(l), 200);
    l.unit = &pu;
    input(kTarget, 0, kNoBase, kSrc, 4, 3);
    input(kTarget, 1, 0, kSrc, 0, 0);
    CR_CHECK_EQ(agg(l), 200);
}

void test_op4_fmin() {
    World world;
    FakeISCRow& base = g_isc_rows[kBaseStat];
    base.flags = kIscFlagFMin;
    base.minAccr = 10;
    base.valShift = 0;
    FakeUnit holder = make_unit(kPlayer, nullptr);
    FakeStatList unitList(kExt, 0, &holder);
    holder.statList = &unitList;
    FakeStatList l(0, kPlayer, &holder);
    l.unit = &holder;
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 16);
    input(kTarget, 0, kBaseStat, kSrc, 4, 3);

    // a missing entry reads 0 without the minimum
    CR_CHECK_EQ(agg(l), 200);
    // a found entry below the minimum is raised to it: 16 * 10 >> 3
    add_full_entry(&unitList, kBaseStat, 0, 3);
    CR_CHECK_EQ(agg(l), 220);
    add_full_entry(&unitList, kBaseStat, 0, 12);
    CR_CHECK_EQ(agg(l), 200 + 16 * 12 / 8);
}

// The minimum applies only when the unit's list is extended.
void test_op4_unit_list_not_extended() {
    World world;
    FakeUnit holder = make_unit(kPlayer, nullptr);
    FakeStatList unitList(0, 0, &holder);
    holder.statList = &unitList;
    FakeISCRow& base = g_isc_rows[kBaseStat];
    base.flags = kIscFlagFMin;
    base.minAccr = 10;
    FakeStatList l(0, kPlayer, &holder);
    l.unit = &holder;
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 16);
    add_base_entry(&unitList, kBaseStat, 0, 3);
    input(kTarget, 0, kBaseStat, kSrc, 4, 3);
    CR_CHECK_EQ(agg(l), 200 + 16 * 3 / 8);
}

void test_percent_bands() {
    World world;
    CR_CHECK_EQ(ws::add_percent(1, 3, 0x100001, kTarget), 1 + static_cast<int32_t>(3LL * 0x100001 / 100));
    CR_CHECK_EQ(ws::add_percent(7, 0x10000, 0x100000, kTarget), 7 + static_cast<int32_t>(0x10000LL * 0x100000 / 100));
    CR_CHECK_EQ(ws::add_percent(0, 0x10001, 0x100000, kTarget), static_cast<int32_t>(0x10001LL * 0x100000 / 100));
    CR_CHECK_EQ(ws::add_percent(0, 0x10000, 100, kTarget), 0x10000);
    CR_CHECK_EQ(ws::add_percent(0, 0x10001, 100, kTarget), 0x10001);
    CR_CHECK_EQ(ws::add_percent(0, -50, 200, kTarget), -100);
    CR_CHECK_EQ(ws::add_percent(10, 50, 200, kTarget), 110);

    CR_CHECK_EQ(ws::add_percent_of(1, 3, 0x100001, kTarget), 1 + static_cast<int32_t>(3LL * 0x100001 / 100));
    CR_CHECK_EQ(ws::add_percent_of(7, 0x10000, 0x100000, kTarget), 7 + static_cast<int32_t>(0x10000LL * 0x100000 / 100));
    CR_CHECK_EQ(ws::add_percent_of(0, 0x10001, 0x100000, kTarget), static_cast<int32_t>(0x10001LL * 0x100000 / 100));
    CR_CHECK_EQ(ws::add_percent_of(0, 0x10000, 100, kTarget), 0x10000);
    CR_CHECK_EQ(ws::add_percent_of(0, 0x10001, 100, kTarget), 0x10001);
    CR_CHECK_EQ(ws::add_percent_of(10, 400, 200, kTarget), 810);
}

void test_percent_band_edges_by_stat() {
    World world;
    for (uint32_t s : {5u, 6u, 11u, 12u, kTarget}) {
        CR_CHECK_EQ(ws::add_percent(0, 0x10001, 100, s), 0x10001);
        CR_CHECK_EQ(ws::add_percent_of(0, 0x10001, 100, s), 0x10001);
    }
}

void test_percent_saturation() {
    World world;
    for (uint32_t s : {5u, 6u, 9u, 11u, 12u, kTarget}) {
        CR_CHECK_EQ(ws::add_percent(1, INT32_MAX, 200, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent(-1, INT32_MIN, 200, s), INT32_MIN);
        CR_CHECK_EQ(ws::add_percent(0, INT32_MIN, 200, s), INT32_MIN);
        CR_CHECK_EQ(ws::add_percent(INT32_MAX, 50, 100, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent(INT32_MAX, 100, 1, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent(INT32_MIN, 100, -1, s), INT32_MIN);
        CR_CHECK_EQ(ws::add_percent(5, -1, 50, s), 5);
        CR_CHECK_EQ(ws::add_percent_of(1, INT32_MAX, 200, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent_of(-1, INT32_MIN, 200, s), INT32_MIN);
        CR_CHECK_EQ(ws::add_percent_of(INT32_MAX, 50, 100, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent_of(INT32_MAX, 100, 1, s), INT32_MAX);
        CR_CHECK_EQ(ws::add_percent_of(INT32_MIN, 100, -1, s), INT32_MIN);
        CR_CHECK_EQ(ws::add_percent_of(5, -1, 50, s), 5);
    }

    // End-to-end ops 1, 11, 13 saturation outside 6-11.
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList pl(0, kPlayer, &pu);
    add_base_entry(&pl, kTarget, 0, 1000);
    add_base_entry(&pl, kSrc, 0, INT32_MAX);
    for (uint8_t op : {uint8_t{1}, uint8_t{11}}) {
        input(kTarget, 0, kNoBase, kSrc, op);
        CR_CHECK_EQ(agg(pl, kTarget), INT32_MAX);
    }
    add_base_entry(&pl, kSrc, 0, INT32_MIN);
    for (uint8_t op : {uint8_t{1}, uint8_t{11}}) {
        input(kTarget, 0, kNoBase, kSrc, op);
        CR_CHECK_EQ(agg(pl, kTarget), INT32_MIN);
    }

    FakeUnit iu = make_unit(kItem, nullptr);
    FakeStatList itemList;
    add_base_entry(&itemList, kTarget, 0, 1000);
    iu.statList = &itemList;
    FakeStatList il(0, kItem, &iu);
    add_base_entry(&il, kTarget, 0, 5);
    add_base_entry(&il, kSrc, 0, INT32_MAX);
    input(kTarget, 0, kNoBase, kSrc, 13);
    CR_CHECK_EQ(agg(il, kTarget), INT32_MAX);
    add_base_entry(&il, kSrc, 0, INT32_MIN);
    CR_CHECK_EQ(agg(il, kTarget), INT32_MIN);
}

void test_op6_op7() {
    World world;
    int actToken = 0;
    g_time.timeOfDay = 3;
    g_time.timeOut = 77;
    g_time.statValue = 50;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    pu.act = &actToken;
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 0x1234);
    input(kTarget, 0, kNoBase, kSrc, 6);

    CR_CHECK_EQ(agg(l), 250);
    CR_CHECK_EQ(g_time.todCalls, 1);
    CR_CHECK_EQ(g_time.valueCalls, 1);
    CR_CHECK(g_time.lastAct == &actToken);
    CR_CHECK_EQ(g_time.lastPacked, 0x1234u);
    CR_CHECK_EQ(g_time.lastDay, 3);
    CR_CHECK_EQ(g_time.lastTime, 77);

    // op 7 is a percentage of the running value
    input(kTarget, 0, kNoBase, kSrc, 7);
    CR_CHECK_EQ(agg(l), 300);
    FakeStatList two(0, kPlayer, &pu);
    add_base_entry(&two, kTarget, 0, 200);
    add_base_entry(&two, kSrc, 0, 0x1234);
    add_base_entry(&two, kSrc2, 0, 1);
    input(kTarget, 0, kNoBase, kSrc2, 1);
    input(kTarget, 1, kNoBase, kSrc, 7);
    // op 1 first (200 * 1 / 100 = 2), then op 7 on the running value 202
    CR_CHECK_EQ(agg(two), 202 + 50 * 202 / 100);
}

void test_op6_op7_skips() {
    World world;
    int actToken = 0;
    g_time.timeOfDay = 3;
    g_time.timeOut = 77;
    g_time.statValue = 50;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 0x1234);
    input(kTarget, 0, kNoBase, kSrc, 6);
    input(kTarget, 1, kNoBase, kSrc, 7);

    // a null act gives no term
    CR_CHECK_EQ(agg(l), 200);
    CR_CHECK_EQ(g_time.todCalls, 0);
    CR_CHECK_EQ(g_time.valueCalls, 0);

    pu.act = &actToken;
    // an input of 0 gives no term
    FakeStatList zero(0, kPlayer, &pu);
    add_base_entry(&zero, kTarget, 0, 200);
    CR_CHECK_EQ(agg(zero), 200);
    CR_CHECK_EQ(g_time.todCalls, 0);

    // no owner unit
    FakeStatList orphan;
    add_base_entry(&orphan, kTarget, 0, 200);
    add_base_entry(&orphan, kSrc, 0, 0x1234);
    CR_CHECK_EQ(agg(orphan), 200);
    CR_CHECK_EQ(g_time.todCalls, 0);

    // an unbound game function gives no term
    ws::g_ws.fn_TimeOfDay = nullptr;
    CR_CHECK_EQ(agg(l), 200);
    CR_CHECK_EQ(g_time.valueCalls, 0);
}

void test_op6_op7_widths() {
    World world;
    int actToken = 0;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    pu.act = &actToken;

    for (uint32_t s : {kBandTarget, kTarget}) {
        g_time.statValue = 50;
        FakeStatList pos(0, kPlayer, &pu);
        add_base_entry(&pos, s, 0, INT32_MAX - 1);
        add_base_entry(&pos, kSrc, 0, 1);
        input(s, 0, kNoBase, kSrc, 6);
        CR_CHECK_EQ(agg(pos, s), INT32_MAX);

        g_time.statValue = -50;
        FakeStatList neg(0, kPlayer, &pu);
        add_base_entry(&neg, s, 0, INT32_MIN + 1);
        add_base_entry(&neg, kSrc, 0, 1);
        CR_CHECK_EQ(agg(neg, s), INT32_MIN);

        g_time.statValue = INT32_MAX;
        FakeStatList pct(0, kPlayer, &pu);
        add_base_entry(&pct, s, 0, 1000);
        add_base_entry(&pct, kSrc, 0, 1);
        input(s, 0, kNoBase, kSrc, 7);
        CR_CHECK_EQ(agg(pct, s), INT32_MAX);

        g_time.statValue = INT32_MIN;
        CR_CHECK_EQ(agg(pct, s), INT32_MIN);
    }
}

struct CharStatsEnv {
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l{0, kPlayer, nullptr};
    FakeStatList mod;
    CharStatsEnv() {
        pu.classId = 1;
        l.ownerUnit = &pu;
        g_char_stats[1] = {4, 3, 2};
        add_base_entry(&l, kSrc, 0, 10);
        add_base_entry(&mod, kSrc, 0, 5);
        l.firstMod = &mod;
    }
};

void test_op8_op9() {
    World world;
    CharStatsEnv env;
    add_base_entry(&env.l, kBandTarget, 0, 100);
    add_base_entry(&env.l, 11, 0, 100);
    add_base_entry(&env.l, 40, 0, 100);

    // the base points (10) are excluded: only the 5 above them count
    input(kBandTarget, 0, kNoBase, kSrc, 8);
    CR_CHECK_EQ(agg(env.l, kBandTarget), 100 + 2 * 5 * 64);
    input(kBandTarget, 0, kNoBase, kSrc, 9);
    CR_CHECK_EQ(agg(env.l, kBandTarget), 100 + 4 * 5 * 64);

    // target 11 takes the stamina rate for op 9 and the mana rate for op 8
    input(11, 0, kNoBase, kSrc, 9);
    CR_CHECK_EQ(agg(env.l, 11), 100 + 3 * 5 * 64);
    input(11, 0, kNoBase, kSrc, 8);
    CR_CHECK_EQ(agg(env.l, 11), 100 + 2 * 5 * 64);

    // outside the band the same terms apply, 9 always with the life rate
    input(40, 0, kNoBase, kSrc, 8);
    CR_CHECK_EQ(agg(env.l, 40), 100 + 2 * 5 * 64);
    input(40, 0, kNoBase, kSrc, 9);
    CR_CHECK_EQ(agg(env.l, 40), 100 + 4 * 5 * 64);

    // points removed give a negative term
    add_base_entry(&env.mod, kSrc, 0, -2);
    CR_CHECK_EQ(agg(env.l, 40), 100 + 4 * (8 - 10) * 64);
}

void test_op8_op9_skips() {
    World world;
    CharStatsEnv env;
    add_base_entry(&env.l, kTarget, 0, 100);
    input(kTarget, 0, kNoBase, kSrc, 8);
    input(kTarget, 1, kNoBase, kSrc, 9);
    CR_CHECK_EQ(agg(env.l), 100 + 2 * 5 * 64 + 4 * 5 * 64);

    env.pu.type = kMonster;
    CR_CHECK_EQ(agg(env.l), 100);
    env.pu.type = kPlayer;

    env.pu.classId = 5;
    CR_CHECK_EQ(agg(env.l), 100);
    env.pu.classId = 1;

    FakeStatList orphan;
    add_base_entry(&orphan, kTarget, 0, 100);
    add_base_entry(&orphan, kSrc, 0, 10);
    CR_CHECK_EQ(agg(orphan), 100);

    ws::g_ws.fn_CharStatsRow = nullptr;
    CR_CHECK_EQ(agg(env.l), 100);
}

void test_op8_op9_widths() {
    World world;
    CharStatsEnv env;
    g_char_stats[1] = {255, 255, 255};
    for (uint32_t s : {kBandTarget, kTarget}) {
        add_base_entry(&env.l, s, 0, 0);
        for (uint8_t op : {uint8_t{8}, uint8_t{9}}) {
            input(s, 0, kNoBase, kSrc, op);
            add_base_entry(&env.mod, kSrc, 0, 1000000);
            CR_CHECK_EQ(agg(env.l, s), INT32_MAX);
            add_base_entry(&env.mod, kSrc, 0, -1000000);
            CR_CHECK_EQ(agg(env.l, s), INT32_MIN);
        }
        add_base_entry(&env.l, s, 0, INT32_MAX - 1);
        add_base_entry(&env.mod, kSrc, 0, 1);
        input(s, 0, kNoBase, kSrc, 8);
        CR_CHECK_EQ(agg(env.l, s), INT32_MAX);
        add_base_entry(&env.l, s, 0, INT32_MIN + 1);
        add_base_entry(&env.mod, kSrc, 0, -1);
        CR_CHECK_EQ(agg(env.l, s), INT32_MIN);
    }
}

void test_ops_without_term() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 50);

    // ops 10 and 12 add nothing, and ops above 13 are skipped without ending the list
    input(kTarget, 0, kNoBase, kSrc, 10);
    input(kTarget, 1, kNoBase, kSrc, 12);
    input(kTarget, 2, kNoBase, kSrc, 14);
    input(kTarget, 3, kNoBase, kSrc, 255);
    CR_CHECK_EQ(agg(l), 200);
    input(kTarget, 4, kNoBase, kSrc, 1);
    CR_CHECK_EQ(agg(l), 300);

    // op 0 ends the list
    input(kTarget, 2, kNoBase, kSrc, 0);
    input(kTarget, 4, kNoBase, kSrc, 1);
    CR_CHECK_EQ(agg(l), 200);

    // the last of the sixteen records is read
    FakeStatList last(0, kPlayer, &pu);
    add_base_entry(&last, kTarget, 0, 200);
    add_base_entry(&last, kSrc, 0, 50);
    FakeISCRow& r = g_isc_rows[kTarget];
    for (int i = 0; i < 15; ++i) r.opInputs[i] = {kNoBase, kSrc, 10, 0};
    r.opInputs[15] = {kNoBase, kSrc, 1, 0};
    CR_CHECK_EQ(agg(last), 300);
}

void test_nested_inputs() {
    World world;
    FakeUnit pu = make_unit(kPlayer, nullptr);
    FakeStatList l(0, kPlayer, &pu);
    add_base_entry(&l, kTarget, 0, 200);
    add_base_entry(&l, kSrc, 0, 50);
    add_base_entry(&l, kSrc2, 0, 100);
    input(kTarget, 0, kNoBase, kSrc, 1);
    input(kSrc, 0, kNoBase, kSrc2, 1);
    // the input is itself an aggregate: 50 + 100 * 50 / 100 = 100
    CR_CHECK_EQ(agg(l, kSrc), 100);
    CR_CHECK_EQ(agg(l), 200 + 100 * 200 / 100);
}

} // namespace

int main() {
    test_base_and_modifiers();
    test_modifier_sum_width();
    test_inactive_modifier();
    test_inputs_need_flag();
    test_op1_player_owner();
    test_item_branch(1);
    test_item_branch(13);
    test_item_branch_fmin();
    test_op13_owner_kinds();
    test_op11_owner_kinds();
    test_op2_op3();
    test_op2_op3_owner_types();
    test_op2_skips();
    test_op2_widths();
    test_op4_op5();
    test_op4_op5_skips();
    test_op4_fmin();
    test_op4_unit_list_not_extended();
    test_percent_bands();
    test_percent_band_edges_by_stat();
    test_percent_saturation();
    test_op6_op7();
    test_op6_op7_skips();
    test_op6_op7_widths();
    test_op8_op9();
    test_op8_op9_skips();
    test_op8_op9_widths();
    test_ops_without_term();
    test_nested_inputs();
    return finish("Op aggregate tests");
}
