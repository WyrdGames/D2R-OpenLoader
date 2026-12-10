/* Unit-state and stat-list reads the game does inline, each false or null when a binding is unbound. SPDX-License-Identifier: LGPL-3.0-or-later */

#ifndef OPENLOADER_COMPAT_D2RCORE_UNIT_INLINE_HPP
#define OPENLOADER_COMPAT_D2RCORE_UNIT_INLINE_HPP

#include "d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ol::cr::unit_inline {

namespace detail {

inline bool field(const ol_cr_bindings_t* b, const char* name, intptr_t* out) {
    if (!ol_cr_bindings_is_bound(b, name, OL_CR_BIND_FIELD)) return false;
    *out = ol_cr_bindings_get_field(b, name);
    return true;
}

inline bool constant(const ol_cr_bindings_t* b, const char* name, intptr_t* out) {
    if (!ol_cr_bindings_is_bound(b, name, OL_CR_BIND_CONST)) return false;
    *out = ol_cr_bindings_get_const(b, name);
    return true;
}

template <typename T>
T read(const void* base, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const char*>(base) + off, sizeof(T));
    return v;
}

template <typename T>
void write(void* base, intptr_t off, T v) {
    std::memcpy(static_cast<char*>(base) + off, &v, sizeof(T));
}

} // namespace detail

/* game.fn.unit_position_xy fills one {x, y} pair of 32-bit integers through a single pointer. */
inline bool position(const ol_cr_bindings_t* b, void* unit, int32_t* x, int32_t* y) {
    auto fn = reinterpret_cast<void (*)(void*, int32_t*)>(ol_cr_bindings_get_fn(b, "game.fn.unit_position_xy"));
    if (!fn || !unit || !x || !y) return false;
    int32_t xy[2] = {0, 0};
    fn(unit, xy);
    *x = xy[0];
    *y = xy[1];
    return true;
}

/* Steps the unit's 64-bit seed (low word times the multiplier plus the high word) and returns the new low word. */
inline bool rng_next(const ol_cr_bindings_t* b, void* unit, uint32_t* out) {
    intptr_t seed_off = 0, mult = 0;
    if (!unit || !out || !detail::field(b, "game.field.unit.seed", &seed_off) ||
        !detail::constant(b, "game.const.seed_multiplier", &mult))
        return false;
    const uint64_t s = detail::read<uint64_t>(unit, seed_off);
    const uint64_t n = (s & 0xFFFFFFFFull) * static_cast<uint32_t>(mult) + (s >> 32);
    detail::write<uint64_t>(unit, seed_off, n);
    *out = static_cast<uint32_t>(n);
    return true;
}

/* A mirror result is two qwords. */
inline void mirror_result_clear(void* out) {
    if (out) std::memset(out, 0, 2 * sizeof(uint64_t));
}

/* True when the bit constant is set in the unit's second flags dword. */
inline bool flag2(const ol_cr_bindings_t* b, const void* unit, const char* flag_const, bool* out) {
    intptr_t off = 0, bit = 0;
    if (!unit || !out || !detail::field(b, "game.field.unit.flags2", &off) || !detail::constant(b, flag_const, &bit))
        return false;
    *out = (detail::read<uint32_t>(unit, off) & static_cast<uint32_t>(bit)) != 0;
    return true;
}

/* Walks the unit's stat lists for one with this state and this source (id, class). */
inline void* statlist_find_by_state_and_source(const ol_cr_bindings_t* b, void* unit, int32_t state,
                                               uint32_t source_id, int32_t source_class) {
    intptr_t first = 0, f_state = 0, f_id = 0, f_class = 0, f_next = 0;
    auto lists = reinterpret_cast<void* (*)(void*)>(ol_cr_bindings_get_fn(b, "game.fn.unit_statlist"));
    if (!unit || !lists || !detail::field(b, "game.field.unit_statlist.first_list", &first) ||
        !detail::field(b, "game.field.statlist.state", &f_state) ||
        !detail::field(b, "game.field.statlist.source_id", &f_id) ||
        !detail::field(b, "game.field.statlist.source_class", &f_class) ||
        !detail::field(b, "game.field.statlist.next", &f_next))
        return nullptr;
    void* owner = lists(unit);
    if (!owner) return nullptr;
    for (void* list = detail::read<void*>(owner, first); list; list = detail::read<void*>(list, f_next))
        if (detail::read<int32_t>(list, f_state) == state && detail::read<uint32_t>(list, f_id) == source_id &&
            detail::read<int32_t>(list, f_class) == source_class)
            return list;
    return nullptr;
}

inline bool statlist_set_source(const ol_cr_bindings_t* b, void* list, uint32_t source_id, int32_t source_class) {
    intptr_t f_id = 0, f_class = 0;
    if (!list || !detail::field(b, "game.field.statlist.source_id", &f_id) ||
        !detail::field(b, "game.field.statlist.source_class", &f_class))
        return false;
    detail::write<uint32_t>(list, f_id, source_id);
    detail::write<int32_t>(list, f_class, source_class);
    return true;
}

/* An entry of the calc function table: a function and its argument count (negative: any). */
struct CalcEntry {
    void (*fn)(void);
    int64_t arity;
};
static_assert(sizeof(CalcEntry) == 16, "the calc table is an array of 16-byte entries");

/* The table is laid out inline at the variable's address. */
inline const CalcEntry* calc_entry(const ol_cr_bindings_t* b, int32_t id) {
    intptr_t last = 0;
    void* table = ol_cr_bindings_get_var(b, "game.var.calc_function_table");
    if (!table || !detail::constant(b, "game.const.calc_function_last_id", &last)) return nullptr;
    if (id < 0 || id > last) return nullptr;
    return static_cast<const CalcEntry*>(table) + id;
}

/* Row of the item stat cost table; the rows are an array behind a pointer in the data tables. */
inline void* itemstatcost_row(const ol_cr_bindings_t* b, const void* tables, uint64_t stat) {
    intptr_t rows_off = 0, count_off = 0, row_size = 0;
    if (!tables || !detail::field(b, "game.field.data_tables.itemstatcost_rows", &rows_off) ||
        !detail::field(b, "game.field.data_tables.itemstatcost_count", &count_off) ||
        !detail::constant(b, "game.const.itemstatcost_row_size", &row_size))
        return nullptr;
    if (stat >= detail::read<uint64_t>(tables, count_off)) return nullptr;
    void* rows = detail::read<void*>(tables, rows_off);
    return rows ? static_cast<char*>(rows) + stat * static_cast<uint64_t>(row_size) : nullptr;
}

/* Stats held in 8.8 fixed point are two id ranges. */
inline bool stat_is_fixed_point(const ol_cr_bindings_t* b, int32_t stat, bool* out) {
    intptr_t lo_first = 0, lo_count = 0, hi_first = 0, hi_count = 0;
    if (!out || !detail::constant(b, "game.const.stats_fixed_point_low_first", &lo_first) ||
        !detail::constant(b, "game.const.stats_fixed_point_low_count", &lo_count) ||
        !detail::constant(b, "game.const.stats_fixed_point_high_first", &hi_first) ||
        !detail::constant(b, "game.const.stats_fixed_point_high_count", &hi_count))
        return false;
    *out = (stat >= lo_first && stat - lo_first < lo_count) || (stat >= hi_first && stat - hi_first < hi_count);
    return true;
}

/* Bits set both in the unit's state set and in the data tables' RemHit state set, as ascending state ids. */
inline bool remhit_states_set_on(const ol_cr_bindings_t* b, const void* state_set, const void* remhit_bits,
                                 uint64_t state_count, std::vector<int32_t>* out) {
    intptr_t bits_off = 0;
    if (!state_set || !remhit_bits || !out || !detail::field(b, "game.field.state_set.bits", &bits_off)) return false;
    const size_t words = static_cast<size_t>((state_count + 31) / 32);
    std::vector<uint32_t> unit_bits(words);
    if (words) std::memcpy(unit_bits.data(), static_cast<const char*>(state_set) + bits_off, words * sizeof(uint32_t));
    out->clear();
    for (size_t w = 0; w < words; ++w) {
        uint32_t both = detail::read<uint32_t>(remhit_bits, static_cast<intptr_t>(w * sizeof(uint32_t))) & unit_bits[w];
        for (; both != 0; both &= both - 1) {
            uint32_t bit = 0;
            while (!((both >> bit) & 1u)) ++bit;
            out->push_back(static_cast<int32_t>(w * 32 + bit));
        }
    }
    return true;
}

} // namespace ol::cr::unit_inline

#endif
