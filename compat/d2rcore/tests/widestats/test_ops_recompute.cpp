/*
 * test_ops_recompute.cpp — Op engine: recompute of op targets, the keep rule and dependents.
 *
 * Stats fed by op inputs are compared with op_aggregate itself, so these
 * cases pin what recompute writes and not how an input term is computed.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "ws_fake_game.hpp"

#include <initializer_list>
#include <optional>

using namespace wsfake;

namespace {

// Synthetic stat ids.
constexpr uint16_t kSrc = 100, kTgt = 101, kTgt2 = 102, kDep = 103, kDep2 = 104, kBaseStat = 105,
                   kOtherBase = 106, kLeaf = 107;
constexpr uint16_t kEnergy = 1, kVitality = 3, kMaxHp = 7, kMaxMana = 9, kMaxStamina = 11, kLevel = 12,
                   kMinDamage = 21, kMaxDamage = 22, kArmor = 31, kArmorPercent = 200,
                   kDamagePercent = 201, kHpPerLevel = 202, kArmorPerLevel = 203;
constexpr uint16_t kNoRow = 600;

const ws::OpCtx kCtx{0};

FakeISCRow& source_row(uint16_t stat, uint8_t op, std::initializer_list<uint16_t> targets,
                       uint16_t opBase = kNoStat) {
    FakeISCRow& row = g_isc_rows[stat];
    row.hasOpSource = 1;
    row.op = op;
    for (auto& in : row.opInputs) in.opBase = kNoStat;
    int i = 0;
    for (uint16_t t : targets) {
        row.opStat[i] = t;
        row.opInputs[i].opBase = opBase;
        ++i;
    }
    return row;
}

void input_row(uint16_t stat, std::initializer_list<FakeOpInput> inputs) {
    FakeISCRow& row = g_isc_rows[stat];
    row.hasOpInputs = 1;
    int i = 0;
    for (const FakeOpInput& in : inputs) row.opInputs[i++] = in;
}

void dependents(uint16_t stat, std::initializer_list<uint16_t> list) {
    int j = 0;
    for (uint16_t d : list) g_isc_rows[stat].dependents[j++] = d;
}

int32_t recompute(FakeStatList& list, uint16_t stat, uint32_t layer = 0, void* source = nullptr) {
    return ws::op_recompute(kCtx, &list, ws::make_key(stat, layer), &g_isc_rows[stat], source);
}

int32_t aggregate(FakeStatList& list, uint16_t stat) {
    return ws::op_aggregate(kCtx, &list, ws::make_key(stat, 0));
}

void test_row_without_op_source() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 1, {kTgt});
    dependents(kSrc, {kDep});
    g_isc_rows[kSrc].hasOpSource = 0;
    add_base_entry(&list, kSrc, 5, 40);
    add_base_entry(&list, kTgt, 0, 7);
    add_base_entry(&list, kDep, 0, 8);

    CR_CHECK_EQ(recompute(list, kSrc, 5), 40);
    CR_CHECK_EQ(fullv(list, kSrc, 5), 40);
    CR_CHECK(!has_full(list, kTgt));
    CR_CHECK(!has_full(list, kDep));
}

void test_zero_aggregate() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 1, {kTgt});
    dependents(kSrc, {kDep});
    add_full_entry(&list, kSrc, 0, 999);
    add_base_entry(&list, kTgt, 0, 7);
    add_full_entry(&list, kTgt, 0, 1);
    add_base_entry(&list, kDep, 0, 8);

    CR_CHECK_EQ(recompute(list, kSrc), 0);
    CR_CHECK(!has_full(list, kSrc));
    CR_CHECK_EQ(fullv(list, kTgt), 7);
    CR_CHECK(!has_full(list, kDep));
}

void test_target_walk() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 0, {kTgt, kNoStat, kTgt2});
    add_base_entry(&list, kSrc, 0, 5);
    add_base_entry(&list, kTgt, 0, 7);
    add_base_entry(&list, kTgt2, 0, 9);
    recompute(list, kSrc);
    CR_CHECK_EQ(fullv(list, kTgt), 7);
    CR_CHECK(!has_full(list, kTgt2));

    reset();
    FakeStatList skipping(kExt, kPlayer, nullptr);
    source_row(kSrc, 1, {kNoRow, kTgt});
    add_base_entry(&skipping, kSrc, 0, 5);
    add_base_entry(&skipping, kTgt, 0, 7);
    recompute(skipping, kSrc);
    CR_CHECK_EQ(fullv(skipping, kTgt), 7);
    CR_CHECK(!has_full(skipping, kSrc));
}

// A non-zero source that is not kept leaves whatever full entry it had.
void test_unkept_source_leaves_old_entry() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 1, {kTgt});
    dependents(kSrc, {kDep});
    add_base_entry(&list, kSrc, 0, 5);
    add_full_entry(&list, kSrc, 0, 999);
    add_base_entry(&list, kTgt, 0, 7);
    add_base_entry(&list, kDep, 0, 8);

    CR_CHECK_EQ(recompute(list, kSrc), 5);
    CR_CHECK_EQ(fullv(list, kSrc), 999);
    CR_CHECK_EQ(fullv(list, kTgt), 7);
    CR_CHECK(!has_full(list, kDep));

    FakeStatList fresh(kExt, kPlayer, nullptr);
    add_base_entry(&fresh, kSrc, 0, 5);
    add_base_entry(&fresh, kTgt, 0, 7);
    recompute(fresh, kSrc);
    CR_CHECK(!has_full(fresh, kSrc));
}

// Source base 5, one target of base `target`; true when the source got a full entry.
bool kept(FakeStatList& list, uint8_t op, uint16_t opBase = kNoStat, int32_t target = 7) {
    source_row(kSrc, op, {kTgt}, opBase);
    add_base_entry(&list, kSrc, 0, 5);
    add_base_entry(&list, kTgt, 0, target);
    recompute(list, kSrc);
    return has_full(list, kSrc);
}

void test_keep_fixed_ops() {
    reset();
    for (int op : {0, 8, 9, 10, 11}) {
        FakeStatList list(kExt, kPlayer, nullptr);
        CR_CHECK(kept(list, static_cast<uint8_t>(op)));
    }
    for (int op : {1, 12, 14, 255}) {
        FakeStatList list(kExt, kPlayer, nullptr);
        CR_CHECK(!kept(list, static_cast<uint8_t>(op)));
        FakeStatList zeroTarget(kExt, kPlayer, nullptr);
        CR_CHECK(kept(zeroTarget, static_cast<uint8_t>(op), kNoStat, 0));
    }
}

void test_keep_by_list_base_value() {
    reset();
    for (int n : {2, 3}) {
        const auto op = static_cast<uint8_t>(n);
        for (int32_t owner : {kPlayer, kMonster}) {
            FakeStatList list(kExt, static_cast<uint32_t>(owner), nullptr);
            add_full_entry(&list, kBaseStat, 0, 10);
            CR_CHECK(!kept(list, op, kBaseStat));
        }
        FakeStatList item(kExt, kItem, nullptr);
        add_full_entry(&item, kBaseStat, 0, 10);
        CR_CHECK(kept(item, op, kBaseStat));

        FakeStatList absent(kExt, kPlayer, nullptr);
        CR_CHECK(kept(absent, op, kBaseStat));

        FakeStatList zero(kExt, kPlayer, nullptr);
        add_full_entry(&zero, kBaseStat, 0, 0);
        CR_CHECK(kept(zero, op, kBaseStat));

        FakeStatList noOpBase(kExt, kPlayer, nullptr);
        add_full_entry(&noOpBase, kBaseStat, 0, 10);
        CR_CHECK(kept(noOpBase, op, kNoStat));

        FakeStatList baseOnly(kExt, kPlayer, nullptr);
        add_base_entry(&baseOnly, kBaseStat, 0, 10);
        CR_CHECK(kept(baseOnly, op, kBaseStat));

        FakeStatList plain(0, kPlayer, nullptr);
        add_base_entry(&plain, kBaseStat, 0, 10);
        CR_CHECK(!kept(plain, op, kBaseStat));
    }
}

struct UnitCase {
    FakeStatList unitList{kExt, kPlayer, nullptr};
    FakeStatList list{kExt, kItem, nullptr};
    FakeUnit unit = make_unit(kPlayer, &unitList);
    UnitCase() {
        unitList.ownerUnit = &unit;
        list.unit = &unit;
    }
};

void test_keep_by_unit_base_value() {
    for (int n : {4, 5}) {
        const auto op = static_cast<uint8_t>(n);
        reset();
        {
            UnitCase c;
            add_full_entry(&c.unitList, kBaseStat, 0, 10);
            CR_CHECK(!kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            add_full_entry(&c.unitList, kBaseStat, 0, 10);
            c.list.unit = nullptr;
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            add_full_entry(&c.unitList, kBaseStat, 0, 10);
            c.unit.type = kItem;
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            c.unit.statList = nullptr;
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            add_full_entry(&c.list, kBaseStat, 0, 10);
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            add_full_entry(&c.unitList, kNoRow, 0, 10);
            CR_CHECK(kept(c.list, op, kNoRow));
        }
        {
            UnitCase c;
            add_full_entry(&c.unitList, kBaseStat, 0, 0);
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
        g_isc_rows[kBaseStat].flags = kIscFlagFMin;
        g_isc_rows[kBaseStat].minAccr = 1;
        {
            UnitCase c;
            add_full_entry(&c.unitList, kBaseStat, 0, 0);
            CR_CHECK(!kept(c.list, op, kBaseStat));
        }
        {
            UnitCase c;
            CR_CHECK(kept(c.list, op, kBaseStat));
        }
    }
}

void test_keep_by_owner_type() {
    reset();
    for (int op : {6, 7}) {
        for (int32_t owner : {kPlayer, kMonster, kObject, kMissile, kItem}) {
            FakeStatList list(kExt, static_cast<uint32_t>(owner), nullptr);
            CR_CHECK_EQ(kept(list, static_cast<uint8_t>(op)), owner > kMonster);
        }
    }
    for (int32_t owner : {kPlayer, kMonster, kObject, kMissile, kItem}) {
        FakeStatList list(kExt, static_cast<uint32_t>(owner), nullptr);
        CR_CHECK_EQ(kept(list, 13), owner != kItem);
    }
}

// Target i is judged by the op base of input record i of the source row.
void test_op_base_is_paired_by_target_index() {
    struct Case {
        uint16_t base0, base1;
        int32_t target0, target1;
        bool kept;
    };
    const Case cases[] = {
        {kOtherBase, kBaseStat, 7, 0, true},
        {kOtherBase, kBaseStat, 7, 3, false},
        {kBaseStat, kOtherBase, 0, 3, true},
        {kBaseStat, kOtherBase, 7, 3, false},
    };
    for (const Case& c : cases) {
        reset();
        FakeStatList list(kExt, kPlayer, nullptr);
        FakeISCRow& row = source_row(kSrc, 2, {kTgt, kTgt2});
        row.opInputs[0].opBase = c.base0;
        row.opInputs[1].opBase = c.base1;
        add_full_entry(&list, kBaseStat, 0, 10);
        add_base_entry(&list, kSrc, 0, 5);
        add_base_entry(&list, kTgt, 0, c.target0);
        add_base_entry(&list, kTgt2, 0, c.target1);
        recompute(list, kSrc);
        CR_CHECK_EQ(has_full(list, kSrc), c.kept);
    }
}

void test_dependents() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 0, {});
    dependents(kSrc, {kNoRow, kDep, kNoStat, kDep2});
    source_row(kDep, 0, {kLeaf});
    add_base_entry(&list, kSrc, 0, 5);
    add_base_entry(&list, kDep, 0, 8);
    add_base_entry(&list, kDep2, 0, 9);
    add_base_entry(&list, kLeaf, 0, 4);
    recompute(list, kSrc);
    CR_CHECK_EQ(fullv(list, kSrc), 5);
    CR_CHECK_EQ(fullv(list, kDep), 8);
    CR_CHECK_EQ(fullv(list, kLeaf), 4);
    CR_CHECK(!has_full(list, kDep2));

    reset();
    FakeStatList full(kExt, kPlayer, nullptr);
    source_row(kSrc, 0, {});
    for (auto& d : g_isc_rows[kSrc].dependents) d = kDep;
    g_isc_rows[kSrc].dependents[kFakeDependentsMax - 1] = kDep2;
    add_base_entry(&full, kSrc, 0, 5);
    add_base_entry(&full, kDep, 0, 8);
    add_base_entry(&full, kDep2, 0, 9);
    recompute(full, kSrc);
    CR_CHECK_EQ(fullv(full, kDep2), 9);
}

void test_two_level_targets() {
    reset();
    FakeStatList list(kExt, kPlayer, nullptr);
    source_row(kSrc, 1, {kTgt});
    source_row(kTgt, 1, {kTgt2});
    add_base_entry(&list, kSrc, 0, 5);
    add_full_entry(&list, kSrc, 0, 999);
    add_base_entry(&list, kTgt, 0, 7);
    add_full_entry(&list, kTgt, 0, 999);
    add_base_entry(&list, kTgt2, 0, 9);
    add_full_entry(&list, kTgt2, 0, 999);

    recompute(list, kSrc);
    CR_CHECK_EQ(fullv(list, kSrc), 999);
    // The caller writes a target even when the target's own recompute did not keep it.
    CR_CHECK_EQ(fullv(list, kTgt), 7);
    CR_CHECK_EQ(fullv(list, kTgt2), 9);
}

struct Change {
    void* owner;
    void* source;
    uint64_t key;
    int32_t value;
};
Change g_changes[8];
int g_changeCount = 0;

void on_change(void*, void* owner, void* source, uint64_t key, int32_t, int32_t value) {
    if (g_changeCount < 8) g_changes[g_changeCount] = {owner, source, key, value};
    ++g_changeCount;
}

void test_layer_and_source() {
    reset();
    g_changeCount = 0;
    int marker = 0;
    FakeUnit unit = make_unit(kPlayer, nullptr);
    FakeStatList list(kExt, kPlayer, &unit);
    list.statChangeCb = reinterpret_cast<void*>(&on_change);
    source_row(kSrc, 0, {kTgt}).flags = kIscFlagFCallback;
    g_isc_rows[kTgt].flags = kIscFlagFCallback;
    add_base_entry(&list, kSrc, 3, 5);
    add_base_entry(&list, kTgt, 0, 7);

    recompute(list, kSrc, 3, &marker);
    CR_CHECK_EQ(g_changeCount, 2);
    CR_CHECK_EQ(g_changes[0].key, ws::make_key(kTgt, 0));
    CR_CHECK_EQ(g_changes[1].key, ws::make_key(kSrc, 3));
    for (int i = 0; i < 2; ++i) {
        CR_CHECK(g_changes[i].source == &marker);
        CR_CHECK(g_changes[i].owner == &unit);
    }
}

// An item's percent defence feeds its own armour and is not itself carried on the item's full list.
void test_item_percent_defense() {
    reset();
    FakeStatList list;
    FakeUnit item = make_unit(kItem, &list);
    list.flags = kExt;
    list.ownerType = kItem;
    list.ownerUnit = &item;
    source_row(kArmorPercent, 13, {kArmor});
    input_row(kArmor, {{kNoStat, kArmorPercent, 13, 0}});
    add_base_entry(&list, kArmor, 0, 100);
    add_full_entry(&list, kArmor, 0, 100);
    add_base_entry(&list, kArmorPercent, 0, 50);

    CR_CHECK_EQ(recompute(list, kArmorPercent), 50);
    CR_CHECK(!has_full(list, kArmorPercent));
    CR_CHECK_EQ(fullv(list, kArmor), aggregate(list, kArmor));
}

// Life per level feeds maximum life, and a level change reaches it through the level row's dependents.
void test_life_per_level() {
    reset();
    FakeStatList list;
    FakeUnit player = make_unit(kPlayer, &list);
    list.flags = kExt;
    list.ownerType = kPlayer;
    list.ownerUnit = &player;
    list.unit = &player;
    source_row(kLevel, 0, {});
    dependents(kLevel, {kMaxHp});
    source_row(kHpPerLevel, 2, {kMaxHp}, kLevel);
    input_row(kMaxHp, {{kLevel, kHpPerLevel, 2, 3}});
    add_base_entry(&list, kLevel, 0, 10);
    add_full_entry(&list, kLevel, 0, 10);
    add_base_entry(&list, kMaxHp, 0, 100);
    add_full_entry(&list, kMaxHp, 0, 1);
    add_base_entry(&list, kHpPerLevel, 0, 24);

    CR_CHECK_EQ(recompute(list, kHpPerLevel), 24);
    CR_CHECK(!has_full(list, kHpPerLevel));
    CR_CHECK_EQ(fullv(list, kMaxHp), aggregate(list, kMaxHp));

    add_base_entry(&list, kLevel, 0, 11);
    add_full_entry(&list, kMaxHp, 0, 1);
    CR_CHECK_EQ(recompute(list, kLevel), 11);
    CR_CHECK_EQ(fullv(list, kLevel), 11);
    CR_CHECK_EQ(fullv(list, kMaxHp), aggregate(list, kMaxHp));
}

/* ── Row-table golden case ── */

void golden_rows() {
    source_row(kLevel, 0, {});
    dependents(kLevel, {kMaxHp, kArmor});
    source_row(kEnergy, 8, {kMaxMana});
    source_row(kVitality, 9, {kMaxHp, kMaxStamina});
    source_row(kArmorPercent, 13, {kArmor});
    source_row(kDamagePercent, 13, {kMinDamage, kMaxDamage});
    source_row(kHpPerLevel, 2, {kMaxHp}, kLevel);
    source_row(kArmorPerLevel, 4, {kArmor}, kLevel);
    input_row(kMaxMana, {{kNoStat, kEnergy, 8, 0}});
    input_row(kMaxStamina, {{kNoStat, kVitality, 9, 0}});
    input_row(kMaxHp, {{kNoStat, kVitality, 9, 0}, {kLevel, kHpPerLevel, 2, 3}});
    input_row(kArmor, {{kNoStat, kArmorPercent, 13, 0}, {kLevel, kArmorPerLevel, 4, 3}});
    input_row(kMinDamage, {{kNoStat, kDamagePercent, 13, 0}});
    input_row(kMaxDamage, {{kNoStat, kDamagePercent, 13, 0}});
}

struct Golden {
    uint16_t stat;
    std::optional<int32_t> value;  // empty: the stat's aggregate
};

void recompute_base(FakeStatList& list, std::initializer_list<Golden> base) {
    for (const Golden& b : base) add_base_entry(&list, b.stat, 0, *b.value);
    for (const Golden& b : base) recompute(list, b.stat);
}

void check_full(FakeStatList& list, std::initializer_list<Golden> want) {
    CR_CHECK_EQ(list.fullStats.count, static_cast<int64_t>(want.size()));
    for (const Golden& w : want) {
        CR_CHECK(has_full(list, w.stat));
        CR_CHECK_EQ(fullv(list, w.stat), w.value ? *w.value : aggregate(list, w.stat));
    }
}

void test_golden_rows() {
    reset();
    golden_rows();

    FakeStatList sheet;
    FakeUnit player = make_unit(kPlayer, &sheet);
    sheet.flags = kExt;
    sheet.ownerType = kPlayer;
    sheet.ownerUnit = &player;
    sheet.unit = &player;
    recompute_base(sheet, {{kLevel, 10}, {kEnergy, 20}, {kVitality, 30}, {kMaxHp, 100}, {kMaxMana, 40},
                           {kMaxStamina, 80}, {kArmor, 15}, {kArmorPercent, 50}, {kHpPerLevel, 24},
                           {kArmorPerLevel, 16}});
    check_full(sheet, {{kEnergy, 20}, {kVitality, 30}, {kMaxHp, {}}, {kMaxMana, {}}, {kMaxStamina, {}},
                       {kLevel, 10}, {kArmor, {}}, {kArmorPercent, 50}});

    FakeStatList itemList;
    FakeUnit item = make_unit(kItem, &itemList, 2);
    itemList.flags = kExt;
    itemList.ownerType = kItem;
    itemList.ownerUnit = &item;
    recompute_base(itemList, {{kMinDamage, 5}, {kMaxDamage, 10}, {kArmor, 100}, {kArmorPercent, 50},
                              {kDamagePercent, 200}, {kHpPerLevel, 24}});
    check_full(itemList, {{kMinDamage, {}}, {kMaxDamage, {}}, {kArmor, {}}, {kHpPerLevel, 24}});
}

} // namespace

int main() {
    {
        World world;
        CR_CHECK(world.ready());
        test_row_without_op_source();
        test_zero_aggregate();
        test_target_walk();
        test_unkept_source_leaves_old_entry();
        test_keep_fixed_ops();
        test_keep_by_list_base_value();
        test_keep_by_unit_base_value();
        test_keep_by_owner_type();
        test_op_base_is_paired_by_target_index();
        test_dependents();
        test_two_level_targets();
        test_layer_and_source();
        test_item_percent_defense();
        test_life_per_level();
        test_golden_rows();
    }
    return finish("Op recompute tests");
}
