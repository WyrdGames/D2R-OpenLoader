/* Vectors for the equip-pair rules and item handedness. SPDX-License-Identifier: LGPL-3.0-or-later */

#include "cr_harness.hpp"
#include "equip_pair_fixture.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_equip_pair.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace ep = ol::cr::equip_pair;
using namespace eqfx;

namespace {

/* Item records: 0 one-handed, 1 two-handed, 2 one-or-two-handed. */
void setup(ol::cr::Bindings& b) {
    g.reset();
    g.item_records[1].two_handed = 1;
    g.item_records[2].one_or_two = 1;
    bind(b);
}

bool pair(ol::cr::Bindings& b, const Obj* unit, Obj* first, Obj* second, int32_t loc, uint32_t flags = 0) {
    return ep::can_equip(b.get(), unit, first, second, loc, flags);
}

void test_handedness() {
    ol::cr::Bindings b;
    setup(b);
    Obj* one = g.item(0, 0, {});
    Obj* two = g.item(0, 1, {});
    Obj* either = g.item(0, 2, {});
    Obj* orphan = g.item(0, 7, {});
    orphan->class_id = 99;
    Obj* player = g.unit(kPlayer, 2);
    Obj* ranger = g.unit(kPlayer, 4);
    Obj* claw_user = g.unit(kPlayer, 7);
    Obj* beast = g.unit(kMonster, 4);

    CR_CHECK_EQ(ep::item_handedness(b.get(), nullptr, nullptr, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), player, g.unit(kMonster, 0), 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), nullptr, one, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), nullptr, two, 0), ep::kTwoHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), player, orphan, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), ranger, either, 0), ep::kOneOrTwoHand);
    CR_CHECK_EQ(ep::item_handedness(b.get(), ranger, one, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), player, either, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), beast, either, 0), ep::kOneHanded);

    Obj* two_claw = g.item(0, 1, {kClaw});
    Obj* one_claw = g.item(0, 0, {kClaw});
    CR_CHECK_EQ(ep::item_handedness(b.get(), claw_user, two_claw, 0), ep::kTwoHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), claw_user, two_claw, 1), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), claw_user, two, 0), ep::kTwoHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), claw_user, one_claw, 0), ep::kOneHanded);
    CR_CHECK_EQ(ep::item_handedness(b.get(), player, two_claw, 0), ep::kTwoHanded);
}

void test_null_and_launcher_rules() {
    ol::cr::Bindings b;
    setup(b);
    g.rows[0].ammo = 6;
    g.rows[1].launcher = 5;
    g.rows[2].launcher = 5;
    g.rows[5].launcher = 5;
    Obj* launcher = g.item(0, 0, {});
    Obj* arrow = g.item(1, 0, {6});
    Obj* wrong_ammo = g.item(2, 0, {9});
    Obj* blade = g.item(4, 0, {kWeapon});
    Obj* player = g.unit(kPlayer, 2);

    CR_CHECK(pair(b, player, nullptr, blade, kBody));
    CR_CHECK(pair(b, player, blade, nullptr, kBody));
    CR_CHECK(pair(b, player, launcher, arrow, kBody));
    CR_CHECK(pair(b, player, arrow, launcher, kBody));
    CR_CHECK(!pair(b, player, wrong_ammo, blade, kBody));
    CR_CHECK(!pair(b, player, blade, wrong_ammo, kBody));
    CR_CHECK(!pair(b, player, launcher, wrong_ammo, kBody));
    CR_CHECK(pair(b, player, launcher, blade, kBody));

    Obj* no_type = g.item(-1, 0, {});
    CR_CHECK(pair(b, player, no_type, blade, kBody));
    Obj* past_end = g.item(8, 0, {});
    CR_CHECK(pair(b, player, past_end, blade, kBody));
    g.tables.count = 0x100000002ull;
    Obj* far_row = g.item(5, 0, {});
    CR_CHECK(!pair(b, player, far_row, blade, kBody));
    g.tables.count = 2;
    CR_CHECK(pair(b, player, far_row, blade, kBody));
    g.tables.count = 8;
    g.tables.rows = nullptr;
    CR_CHECK(pair(b, player, far_row, blade, kBody));
}

void test_two_handed_and_hands() {
    ol::cr::Bindings b;
    setup(b);
    Obj* player = g.unit(kPlayer, 2);
    Obj* sword = g.item(0, 0, {kWeapon});
    Obj* sword2 = g.item(0, 0, {kWeapon});
    Obj* greatsword = g.item(0, 1, {kWeapon});
    Obj* shield = g.item(0, 0, {});
    Obj* shield2 = g.item(0, 0, {});

    CR_CHECK(!pair(b, player, greatsword, shield, kRightHand));
    CR_CHECK(!pair(b, player, shield, greatsword, kLeftHand));
    CR_CHECK(pair(b, player, sword, shield, kRightHand));
    CR_CHECK(!pair(b, player, shield, shield2, kRightHand));
    CR_CHECK(pair(b, player, sword, sword2, kBody));
    CR_CHECK(!pair(b, player, sword, sword2, kRightHand));
    CR_CHECK(!pair(b, nullptr, sword, sword2, kRightHand));
    CR_CHECK(!pair(b, nullptr, sword, sword2, kLeftAlt));
    CR_CHECK(pair(b, nullptr, sword, sword2, kBody));
    CR_CHECK(!pair(b, g.unit(kItem, 0), sword, sword2, kRightHand));
    CR_CHECK(pair(b, player, sword, sword2, -1));
    CR_CHECK(pair(b, player, sword, sword2, 32));
}

void test_unit_classes() {
    ol::cr::Bindings b;
    setup(b);
    Obj* sword = g.item(0, 0, {kWeapon});
    Obj* sword2 = g.item(0, 0, {kWeapon});
    Obj* claw = g.item(0, 0, {kWeapon, kDualSame});
    Obj* claw2 = g.item(0, 0, {kWeapon, kDualSame});

    Obj* ranger = g.unit(kPlayer, 4);
    Obj* thief = g.unit(kPlayer, 6);
    Obj* claw_user = g.unit(kPlayer, 7);
    CR_CHECK(pair(b, ranger, sword, sword2, kRightHand));
    CR_CHECK(pair(b, thief, claw, claw2, kRightAlt));
    CR_CHECK(!pair(b, thief, claw, sword, kRightHand));
    CR_CHECK(!pair(b, thief, sword, claw, kRightHand));
    CR_CHECK(!pair(b, claw_user, sword, sword2, kRightHand));

    CR_CHECK(!pair(b, claw_user, sword, sword2, kBody, ep::kEnforceCharStatsOffHand));
    CR_CHECK(pair(b, claw_user, sword, sword2, kBody, 0));
    CR_CHECK(pair(b, g.unit(kPlayer, 2), sword, sword2, kBody, ep::kEnforceCharStatsOffHand));
    Obj* shield = g.item(0, 0, {});
    CR_CHECK(pair(b, claw_user, sword, shield, kRightHand, ep::kEnforceCharStatsOffHand));
    CR_CHECK(pair(b, claw_user, shield, sword, kLeftHand, ep::kEnforceCharStatsOffHand));
    Obj* greatsword = g.item(0, 1, {kWeapon, kClaw});
    CR_CHECK(pair(b, claw_user, greatsword, shield, kRightHand, ep::kEnforceCharStatsOffHand));
    CR_CHECK(!pair(b, g.unit(kPlayer, 2), g.item(0, 1, {kWeapon, kClaw}), shield, kRightHand));
}

void test_monster_hands() {
    ol::cr::Bindings b;
    setup(b);
    g.mon_records[1].primary = 10;
    g.mon_records[1].secondary = 11;
    g.mon_records[2].primary = 0xFFFF;
    g.mon_records[2].secondary = 11;
    g.mon_records[3].primary = 10;
    g.mon_records[3].secondary = 0xFFFF;
    Obj* a = g.item(0, 0, {kWeapon, 10});
    Obj* c = g.item(0, 0, {kWeapon, 11});
    Obj* d = g.item(0, 0, {kWeapon, 11});
    Obj* beast = g.unit(kMonster, 1);

    CR_CHECK(pair(b, beast, a, c, kRightHand));
    CR_CHECK(pair(b, beast, a, c, kRightAlt));
    CR_CHECK(!pair(b, beast, c, a, kRightHand));
    CR_CHECK(pair(b, beast, c, d, kLeftHand));
    CR_CHECK(pair(b, beast, c, d, kLeftAlt));
    CR_CHECK(!pair(b, beast, a, c, kLeftHand));
    CR_CHECK(!pair(b, g.unit(kMonster, 2), a, c, kRightHand));
    CR_CHECK(!pair(b, g.unit(kMonster, 3), a, c, kRightHand));
    CR_CHECK(!pair(b, g.unit(kMonster, -1), a, c, kRightHand));
    CR_CHECK(!pair(b, g.unit(kMonster, 9), a, c, kRightHand));
    CR_CHECK(pair(b, beast, a, c, kBody));
}

void test_unbound_fails_closed() {
    std::vector<std::string> names;
    for (const char* n : ep::kRequiredFns) names.push_back(n);
    for (const char* n : ep::kRequiredFields) names.push_back(n);
    for (const char* n : ep::kRequiredConsts) names.push_back(n);
    CR_CHECK(names.size() > 20);
    for (const std::string& skip : names) {
        g.reset();
        ol::cr::Bindings b;
        bind(b, skip.c_str());
        Obj* sword = g.item(0, 0, {kWeapon});
        Obj* shield = g.item(0, 0, {});
        CR_CHECK(!ep::can_equip(b.get(), nullptr, sword, shield, kBody, 0));
        CR_CHECK(!ep::can_equip(b.get(), nullptr, nullptr, shield, kBody, 0));
        CR_CHECK_EQ(ep::item_handedness(b.get(), nullptr, sword, 0), 0);
        CR_CHECK_EQ(g.type_id_calls, 0);
    }
    ol::cr::Bindings empty;
    CR_CHECK(!ep::can_equip(empty.get(), nullptr, nullptr, nullptr, 0, 0));
}

} // namespace

int main() {
    test_handedness();
    test_null_and_launcher_rules();
    test_two_handed_and_hands();
    test_unit_classes();
    test_monster_hands();
    test_unbound_fails_closed();
    std::printf("equip_pair: %d/%d tests passed\n", cr_test::g_tests_run - cr_test::g_tests_failed, cr_test::g_tests_run);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
