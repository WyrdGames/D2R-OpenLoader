/* Vectors for the inline unit-state helpers. SPDX-License-Identifier: LGPL-3.0-or-later */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_unit_inline.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

namespace inl = ol::cr::unit_inline;

namespace {

template <typename T>
void put(void* base, intptr_t off, T v) {
    std::memcpy(static_cast<char*>(base) + off, &v, sizeof(T));
}

template <typename T>
T get(const void* base, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const char*>(base) + off, sizeof(T));
    return v;
}

int g_pos_calls = 0;
void* g_pos_unit = nullptr;

/* Writes exactly one pair through the single pointer; a second pointer in the call would not compile here. */
void fake_position(void* unit, int32_t* xy) {
    ++g_pos_calls;
    g_pos_unit = unit;
    xy[0] = 11;
    xy[1] = -22;
}

alignas(8) uint8_t g_lists_owner[32];
void* fake_unit_statlist(void*) { return g_lists_owner; }

void test_position() {
    ol::cr::Bindings empty;
    int32_t x = 5, y = 6;
    uint8_t unit[8]{};
    CR_CHECK(!inl::position(empty.get(), unit, &x, &y));
    CR_CHECK_EQ(x, 5);
    CR_CHECK_EQ(y, 6);

    ol::cr::Bindings b;
    b.set_fn("game.fn.unit_position_xy", reinterpret_cast<void (*)()>(&fake_position));
    g_pos_calls = 0;
    CR_CHECK(inl::position(b.get(), unit, &x, &y));
    CR_CHECK_EQ(x, 11);
    CR_CHECK_EQ(y, -22);
    CR_CHECK_EQ(g_pos_calls, 1);
    CR_CHECK(g_pos_unit == unit);
    CR_CHECK(!inl::position(b.get(), nullptr, &x, &y));
    CR_CHECK_EQ(g_pos_calls, 1);
}

void test_rng() {
    uint8_t unit[64]{};
    uint32_t out = 0;
    ol::cr::Bindings partial;
    partial.set_field("game.field.unit.seed", 16);
    CR_CHECK(!inl::rng_next(partial.get(), unit, &out));
    CR_CHECK_EQ(get<uint64_t>(unit, 16), 0ull);

    ol::cr::Bindings b;
    b.set_field("game.field.unit.seed", 16);
    b.set_const("game.const.seed_multiplier", 1000);
    put<uint64_t>(unit, 16, (7ull << 32) | 3ull);
    CR_CHECK(inl::rng_next(b.get(), unit, &out));
    const uint64_t expect = 3ull * 1000 + 7;
    CR_CHECK_EQ(static_cast<uint64_t>(out), expect);
    CR_CHECK_EQ(get<uint64_t>(unit, 16), expect);

    put<uint64_t>(unit, 16, 0xFFFFFFFFull);
    CR_CHECK(inl::rng_next(b.get(), unit, &out));
    CR_CHECK_EQ(get<uint64_t>(unit, 16), 0xFFFFFFFFull * 1000);
    CR_CHECK_EQ(out, static_cast<uint32_t>(0xFFFFFFFFull * 1000));
}

void test_mirror_clear() {
    uint8_t buf[24];
    std::memset(buf, 0xFF, sizeof buf);
    inl::mirror_result_clear(buf);
    for (int i = 0; i < 16; ++i) CR_CHECK_EQ(buf[i], 0);
    for (int i = 16; i < 24; ++i) CR_CHECK_EQ(buf[i], 0xFF);
    inl::mirror_result_clear(nullptr);
}

void test_flag2() {
    uint8_t unit[32]{};
    bool v = true;
    ol::cr::Bindings partial;
    partial.set_field("game.field.unit.flags2", 8);
    CR_CHECK(!inl::flag2(partial.get(), unit, "game.const.unit_flag_dead", &v));

    ol::cr::Bindings b;
    b.set_field("game.field.unit.flags2", 8);
    b.set_const("game.const.unit_flag_dead", 0x1000);
    put<uint32_t>(unit, 4, 0x1000);
    CR_CHECK(inl::flag2(b.get(), unit, "game.const.unit_flag_dead", &v));
    CR_CHECK(!v);
    put<uint32_t>(unit, 8, 0x1000);
    CR_CHECK(inl::flag2(b.get(), unit, "game.const.unit_flag_dead", &v));
    CR_CHECK(v);
}

void test_statlist() {
    ol::cr::Bindings b;
    b.set_fn("game.fn.unit_statlist", reinterpret_cast<void (*)()>(&fake_unit_statlist));
    b.set_field("game.field.unit_statlist.first_list", 8);
    b.set_field("game.field.statlist.state", 0);
    b.set_field("game.field.statlist.source_id", 4);
    b.set_field("game.field.statlist.source_class", 8);
    b.set_field("game.field.statlist.next", 16);
    alignas(8) uint8_t n1[24]{}, n2[24]{};
    put<int32_t>(n1, 0, 5);  put<uint32_t>(n1, 4, 100); put<int32_t>(n1, 8, 1); put<void*>(n1, 16, n2);
    put<int32_t>(n2, 0, 5);  put<uint32_t>(n2, 4, 200); put<int32_t>(n2, 8, 2); put<void*>(n2, 16, nullptr);
    std::memset(g_lists_owner, 0, sizeof g_lists_owner);
    put<void*>(g_lists_owner, 8, n1);
    uint8_t unit[8]{};
    CR_CHECK(inl::statlist_find_by_state_and_source(b.get(), unit, 5, 100, 1) == n1);
    CR_CHECK(inl::statlist_find_by_state_and_source(b.get(), unit, 5, 200, 2) == n2);
    CR_CHECK(inl::statlist_find_by_state_and_source(b.get(), unit, 5, 200, 1) == nullptr);
    CR_CHECK(inl::statlist_find_by_state_and_source(b.get(), unit, 6, 100, 1) == nullptr);

    CR_CHECK(inl::statlist_set_source(b.get(), n1, 321, 4));
    CR_CHECK_EQ(get<uint32_t>(n1, 4), 321u);
    CR_CHECK_EQ(get<int32_t>(n1, 8), 4);

    ol::cr::Bindings partial;
    partial.set_fn("game.fn.unit_statlist", reinterpret_cast<void (*)()>(&fake_unit_statlist));
    CR_CHECK(inl::statlist_find_by_state_and_source(partial.get(), unit, 5, 100, 1) == nullptr);
    CR_CHECK(!inl::statlist_set_source(partial.get(), n1, 1, 1));
}

void test_calc_entry() {
    ol::cr::Bindings partial;
    CR_CHECK(inl::calc_entry(partial.get(), 0) == nullptr);

    inl::CalcEntry table[9]{};
    for (int i = 0; i < 9; ++i) table[i].arity = i - 1;
    ol::cr::Bindings b;
    b.set_var("game.var.calc_function_table", table);
    CR_CHECK(inl::calc_entry(b.get(), 0) == nullptr);
    b.set_const("game.const.calc_function_last_id", 8);
    CR_CHECK(inl::calc_entry(b.get(), 0) == &table[0]);
    CR_CHECK(inl::calc_entry(b.get(), 8) == &table[8]);
    CR_CHECK(inl::calc_entry(b.get(), 9) == nullptr);
    CR_CHECK(inl::calc_entry(b.get(), -1) == nullptr);
}

void test_itemstatcost_row() {
    uint8_t rows[5 * 24]{};
    alignas(8) uint8_t tables[64]{};
    put<void*>(tables, 8, rows);
    put<uint64_t>(tables, 16, 5);
    ol::cr::Bindings partial;
    partial.set_field("game.field.data_tables.itemstatcost_rows", 8);
    partial.set_field("game.field.data_tables.itemstatcost_count", 16);
    CR_CHECK(inl::itemstatcost_row(partial.get(), tables, 0) == nullptr);

    ol::cr::Bindings b;
    b.set_field("game.field.data_tables.itemstatcost_rows", 8);
    b.set_field("game.field.data_tables.itemstatcost_count", 16);
    b.set_const("game.const.itemstatcost_row_size", 24);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 0) == rows);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 4) == rows + 4 * 24);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 5) == nullptr);
    put<uint64_t>(tables, 16, 0x100000000ull + 2);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 2) == rows + 2 * 24);
    CR_CHECK(reinterpret_cast<uintptr_t>(inl::itemstatcost_row(b.get(), tables, 0x100000000ull)) ==
             reinterpret_cast<uintptr_t>(rows) + 0x100000000ull * 24);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 0x100000002ull) == nullptr);
    put<void*>(tables, 8, nullptr);
    CR_CHECK(inl::itemstatcost_row(b.get(), tables, 1) == nullptr);
    CR_CHECK(inl::itemstatcost_row(b.get(), nullptr, 1) == nullptr);
}

void test_fixed_point() {
    bool fp = false;
    ol::cr::Bindings partial;
    partial.set_const("game.const.stats_fixed_point_low_first", 6);
    CR_CHECK(!inl::stat_is_fixed_point(partial.get(), 6, &fp));

    ol::cr::Bindings b;
    b.set_const("game.const.stats_fixed_point_low_first", 6);
    b.set_const("game.const.stats_fixed_point_low_count", 6);
    b.set_const("game.const.stats_fixed_point_high_first", 200);
    b.set_const("game.const.stats_fixed_point_high_count", 2);
    const int32_t yes[] = {6, 7, 11, 200, 201};
    const int32_t no[] = {0, 5, 12, 199, 202, -1};
    for (int32_t s : yes) { fp = false; CR_CHECK(inl::stat_is_fixed_point(b.get(), s, &fp)); CR_CHECK(fp); }
    for (int32_t s : no)  { fp = true;  CR_CHECK(inl::stat_is_fixed_point(b.get(), s, &fp)); CR_CHECK(!fp); }
}

void test_remhit() {
    ol::cr::Bindings partial;
    std::vector<int32_t> out;
    alignas(8) uint8_t set[64]{};
    uint32_t remhit[3]{};
    CR_CHECK(!inl::remhit_states_set_on(partial.get(), set, remhit, 70, &out));

    ol::cr::Bindings b;
    b.set_field("game.field.state_set.bits", 16);
    uint32_t unit_bits[3] = {0x0000000F, 0x80000001, 0x00000020};
    std::memcpy(set + 16, unit_bits, sizeof unit_bits);
    remhit[0] = 0x00000005; remhit[1] = 0x80000000; remhit[2] = 0xFFFFFFFF;
    CR_CHECK(inl::remhit_states_set_on(b.get(), set, remhit, 70, &out));
    const std::vector<int32_t> expect = {0, 2, 63, 69};
    CR_CHECK(out == expect);

    CR_CHECK(inl::remhit_states_set_on(b.get(), set, remhit, 0, &out));
    CR_CHECK(out.empty());
    CR_CHECK(inl::remhit_states_set_on(b.get(), set, remhit, 32, &out));
    const std::vector<int32_t> low = {0, 2};
    CR_CHECK(out == low);
}

} // namespace

int main() {
    test_position();
    test_rng();
    test_mirror_clear();
    test_flag2();
    test_statlist();
    test_calc_entry();
    test_itemstatcost_row();
    test_fixed_point();
    test_remhit();
    std::printf("unit_inline: %d/%d tests passed\n", cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
