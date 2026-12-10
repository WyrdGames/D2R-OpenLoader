/* Two-slot equip rules and item handedness, read from the game's own tables; every helper reports failure when a binding is unbound. SPDX-License-Identifier: LGPL-3.0-or-later */

#ifndef OPENLOADER_COMPAT_D2RCORE_EQUIP_PAIR_HPP
#define OPENLOADER_COMPAT_D2RCORE_EQUIP_PAIR_HPP

#include "d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ol::cr::equip_pair {

constexpr int32_t kOneHanded = 1;
constexpr int32_t kTwoHanded = 2;
constexpr int32_t kOneOrTwoHand = 3;
constexpr uint32_t kEnforceCharStatsOffHand = 1;

/* The names the rules read; the items group lists them as required. */
inline constexpr const char* kRequiredFns[] = {
    "game.fn.item_get_type_id", "game.fn.get_data_tables",    "game.fn.item_is_type",
    "game.fn.get_item_record",  "game.fn.get_monstats_record",
};
inline constexpr const char* kRequiredFields[] = {
    "game.field.unit.kind",
    "game.field.unit.class_id",
    "game.field.unit.game_version",
    "game.field.tables.item_types.rows",
    "game.field.tables.item_types.count",
    "game.field.itemtype_record_ammo_type",
    "game.field.itemtype_record_launcher_type",
    "game.field.item_record_two_handed",
    "game.field.item_record_one_or_two_handed",
    "game.field.monster_record_hand_itemtype_primary",
    "game.field.monster_record_hand_itemtype_secondary",
};
inline constexpr const char* kRequiredConsts[] = {
    "game.const.item_type_row_stride",
    "game.const.itemtype_weapon",
    "game.const.itemtype_charstats_offhand",
    "game.const.itemtype_dual_wield_same",
    "game.const.class_charstats_offhand",
    "game.const.class_dual_wield_any",
    "game.const.class_dual_wield_same_type",
    "game.const.class_one_or_two_hand",
    "game.const.body_locations_hands",
    "game.const.body_loc_right_hand",
    "game.const.body_loc_right_hand_alt",
    "game.const.unit_kind_player",
    "game.const.unit_kind_monster",
    "game.const.unit_kind_item",
};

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

template <typename Fn>
Fn* fn(const ol_cr_bindings_t* b, const char* name) {
    if (!ol_cr_bindings_is_bound(b, name, OL_CR_BIND_FN)) return nullptr;
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(b, name));
}

template <typename T>
T read(const void* base, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const char*>(base) + off, sizeof(T));
    return v;
}

/* Everything the rules read is bound; checked once so a partial table never half-decides. */
inline bool all_bound(const ol_cr_bindings_t* b) {
    for (const char* n : kRequiredFns)
        if (!ol_cr_bindings_is_bound(b, n, OL_CR_BIND_FN)) return false;
    for (const char* n : kRequiredFields)
        if (!ol_cr_bindings_is_bound(b, n, OL_CR_BIND_FIELD)) return false;
    for (const char* n : kRequiredConsts)
        if (!ol_cr_bindings_is_bound(b, n, OL_CR_BIND_CONST)) return false;
    return true;
}

/* The unit's kind and class are 32-bit values, its bank a byte. */
struct Unit {
    int32_t kind;
    int32_t class_id;
    uint8_t bank;
};

inline Unit unit_of(const ol_cr_bindings_t* b, const void* u) {
    return {read<int32_t>(u, ol_cr_bindings_get_field(b, "game.field.unit.kind")),
            read<int32_t>(u, ol_cr_bindings_get_field(b, "game.field.unit.class_id")),
            read<uint8_t>(u, ol_cr_bindings_get_field(b, "game.field.unit.game_version"))};
}

inline bool is_item(const ol_cr_bindings_t* b, const void* u) {
    return u && unit_of(b, u).kind == ol_cr_bindings_get_const(b, "game.const.unit_kind_item");
}

inline bool is_type(const ol_cr_bindings_t* b, void* item, int32_t type) {
    auto f = fn<int32_t(void*, int32_t)>(b, "game.fn.item_is_type");
    return f && f(item, type) != 0;
}

/* The item-type row of an item: null when it has none (not an item, no type, no table, past the end). */
inline const void* item_type_row(const ol_cr_bindings_t* b, void* item) {
    if (!is_item(b, item)) return nullptr;
    auto type_id = fn<int32_t(void*)>(b, "game.fn.item_get_type_id");
    auto tables_of = fn<void*(uint8_t)>(b, "game.fn.get_data_tables");
    if (!type_id || !tables_of) return nullptr;
    const int32_t id = type_id(item);
    if (id < 0) return nullptr;
    const void* tables = tables_of(unit_of(b, item).bank);
    if (!tables) return nullptr;
    const uint64_t count = read<uint64_t>(tables, ol_cr_bindings_get_field(b, "game.field.tables.item_types.count"));
    if (static_cast<uint64_t>(id) >= count) return nullptr;
    const char* rows = read<const char*>(tables, ol_cr_bindings_get_field(b, "game.field.tables.item_types.rows"));
    if (!rows) return nullptr;
    return rows + static_cast<uint64_t>(id) * static_cast<uint64_t>(ol_cr_bindings_get_const(b, "game.const.item_type_row_stride"));
}

/* A launcher names its ammunition type, ammunition names its launcher type, both as 16-bit words; zero is none. */
inline uint16_t type_word(const ol_cr_bindings_t* b, void* item, const char* field_name) {
    const void* row = item_type_row(b, item);
    return row ? read<uint16_t>(row, ol_cr_bindings_get_field(b, field_name)) : uint16_t{0};
}

inline bool is_hand_slot(const ol_cr_bindings_t* b, int32_t loc) {
    const intptr_t hands = ol_cr_bindings_get_const(b, "game.const.body_locations_hands");
    return loc >= 0 && loc < 32 && (hands & (intptr_t{1} << loc)) != 0;
}

/* A monster pairs two weapons when each is of the type its monster record names for that hand. */
inline bool monster_pair(const ol_cr_bindings_t* b, const void* unit, void* first, void* second, int32_t loc) {
    const Unit u = unit_of(b, unit);
    if (u.class_id < 0) return false;
    auto record_of = fn<void*(uint8_t, int32_t)>(b, "game.fn.get_monstats_record");
    const void* record = record_of ? record_of(u.bank, u.class_id) : nullptr;
    if (!record) return false;
    const bool primary = loc == ol_cr_bindings_get_const(b, "game.const.body_loc_right_hand") ||
                         loc == ol_cr_bindings_get_const(b, "game.const.body_loc_right_hand_alt");
    const uint16_t secondary_type = read<uint16_t>(record, ol_cr_bindings_get_field(b, "game.field.monster_record_hand_itemtype_secondary"));
    const uint16_t first_type =
        primary ? read<uint16_t>(record, ol_cr_bindings_get_field(b, "game.field.monster_record_hand_itemtype_primary"))
                : secondary_type;
    if (first_type == 0xFFFF || secondary_type == 0xFFFF) return false;
    return is_type(b, first, first_type) && is_type(b, second, secondary_type);
}

} // namespace detail

/* 1 one-handed, 2 two-handed, 3 one or two hands; 0 only when a binding is unbound. */
inline int32_t item_handedness(const ol_cr_bindings_t* b, const void* unit, void* item, uint8_t second_hand) {
    if (!detail::all_bound(b)) return 0;
    if (!detail::is_item(b, item)) return kOneHanded;
    const detail::Unit it = detail::unit_of(b, item);
    auto record_of = detail::fn<void*(uint8_t, int32_t)>(b, "game.fn.get_item_record");
    const void* record = record_of ? record_of(it.bank, it.class_id) : nullptr;
    if (!record) return kOneHanded;
    const bool two = detail::read<uint8_t>(record, ol_cr_bindings_get_field(b, "game.field.item_record_two_handed")) != 0;
    if (unit) {
        const detail::Unit u = detail::unit_of(b, unit);
        if (u.kind == ol_cr_bindings_get_const(b, "game.const.unit_kind_player")) {
            if (u.class_id == ol_cr_bindings_get_const(b, "game.const.class_charstats_offhand")) {
                if (two && detail::is_type(b, item, static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.itemtype_charstats_offhand"))))
                    return second_hand == 0 ? kTwoHanded : kOneHanded;
            } else if (u.class_id == ol_cr_bindings_get_const(b, "game.const.class_one_or_two_hand") &&
                       detail::read<uint8_t>(record, ol_cr_bindings_get_field(b, "game.field.item_record_one_or_two_handed")) != 0) {
                return kOneOrTwoHand;
            }
        }
    }
    return two ? kTwoHanded : kOneHanded;
}

/* Whether the two items may be worn together in the slot; false when a binding is unbound. */
inline bool can_equip(const ol_cr_bindings_t* b, const void* unit, void* first, void* second, int32_t loc, uint32_t flags) {
    if (!detail::all_bound(b)) return false;
    if (!first || !second) return true;

    /* A launcher is allowed with the ammunition its type row names. */
    const uint16_t first_ammo = detail::type_word(b, first, "game.field.itemtype_record_ammo_type");
    if (first_ammo != 0 && detail::is_type(b, second, first_ammo)) return true;
    const uint16_t second_ammo = detail::type_word(b, second, "game.field.itemtype_record_ammo_type");
    if (second_ammo != 0 && detail::is_type(b, first, second_ammo)) return true;

    /* An item naming a launcher type is ammunition and cannot be paired without its launcher. */
    if (detail::type_word(b, first, "game.field.itemtype_record_launcher_type") != 0) return false;
    if (detail::type_word(b, second, "game.field.itemtype_record_launcher_type") != 0) return false;

    if (item_handedness(b, unit, first, 1) == kTwoHanded || item_handedness(b, unit, second, 1) == kTwoHanded) return false;

    const int32_t weapon = static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.itemtype_weapon"));
    const bool first_weapon = detail::is_type(b, first, weapon);
    const bool second_weapon = detail::is_type(b, second, weapon);

    /* The off-hand class refuses two weapons; its off-hand item type, a mod's extra CharStats column, is absent here. */
    if (unit && (flags & kEnforceCharStatsOffHand)) {
        const detail::Unit u = detail::unit_of(b, unit);
        if (u.kind == ol_cr_bindings_get_const(b, "game.const.unit_kind_player") &&
            u.class_id == ol_cr_bindings_get_const(b, "game.const.class_charstats_offhand") && first_weapon && second_weapon)
            return false;
    }

    if (!first_weapon || !detail::is_hand_slot(b, loc) || !second_weapon) return first_weapon || second_weapon;
    if (!unit) return false;

    const detail::Unit u = detail::unit_of(b, unit);
    if (u.kind == ol_cr_bindings_get_const(b, "game.const.unit_kind_player")) {
        if (u.class_id == ol_cr_bindings_get_const(b, "game.const.class_dual_wield_any")) return true;
        if (u.class_id == ol_cr_bindings_get_const(b, "game.const.class_dual_wield_same_type")) {
            const int32_t same = static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.itemtype_dual_wield_same"));
            return detail::is_type(b, first, same) && detail::is_type(b, second, same);
        }
        return false;
    }
    if (u.kind == ol_cr_bindings_get_const(b, "game.const.unit_kind_monster")) return detail::monster_pair(b, unit, first, second, loc);
    return false;
}

} // namespace ol::cr::equip_pair

#endif
