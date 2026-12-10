/* A small fake game for the equip-pair rules: units, item records, item-type rows and monster records at exact widths. SPDX-License-Identifier: LGPL-3.0-or-later */

#ifndef OPENLOADER_COMPAT_D2RCORE_TESTS_EQUIP_PAIR_FIXTURE_HPP
#define OPENLOADER_COMPAT_D2RCORE_TESTS_EQUIP_PAIR_FIXTURE_HPP

#include "openloader/compat/d2rcore_bindings.hpp"

#include <cstdint>
#include <cstring>
#include <deque>
#include <initializer_list>

namespace eqfx {

enum : int32_t { kPlayer = 0, kMonster = 1, kItem = 4 };
enum : int32_t { kWeapon = 0x2d, kClaw = 0x2e, kDualSame = 0x44 };
enum : int32_t { kRightHand = 4, kLeftHand = 5, kRightAlt = 11, kLeftAlt = 12, kBody = 3 };

/* kind and class_id are adjacent dwords, so a read of kind at 8 bytes would swallow class_id. */
struct Obj {
    int32_t kind;
    int32_t class_id;
    uint8_t bank;
    uint8_t pad[3];
    int32_t type_id;
    int32_t types[4];
    int32_t type_count;
};
constexpr intptr_t kOffKind = 0, kOffClass = 4, kOffBank = 8, kOffTypeId = 12;

/* Neighbouring words hold 0xFFFF so a 4- or 8-byte read of a 16-bit word gives the wrong value. */
struct TypeRow {
    uint16_t before;
    uint16_t ammo;
    uint16_t launcher;
    uint16_t after;
    uint8_t rest[8];
};
constexpr intptr_t kOffAmmo = 2, kOffLauncher = 4, kRowStride = sizeof(TypeRow);

struct ItemRecord {
    uint8_t two_handed;
    uint8_t one_or_two;
    uint8_t junk[6];
};
constexpr intptr_t kOffTwo = 0, kOffOneOrTwo = 1;

struct MonRecord {
    uint16_t primary;
    uint16_t secondary;
    uint16_t junk[2];
};
constexpr intptr_t kOffPrimary = 0, kOffSecondary = 2;

struct Tables {
    uint8_t head[8];
    const void* rows;
    uint64_t count;
};
constexpr intptr_t kOffRows = 8, kOffCount = 16;

struct World {
    std::deque<Obj> objs;
    TypeRow rows[8];
    ItemRecord item_records[8];
    MonRecord mon_records[4];
    Tables tables;
    int type_id_calls = 0;

    void reset() {
        objs.clear();
        std::memset(rows, 0xFF, sizeof rows);
        std::memset(item_records, 0xA5, sizeof item_records);
        std::memset(mon_records, 0xFF, sizeof mon_records);
        for (auto& r : rows) { r.ammo = 0; r.launcher = 0; }
        for (auto& r : item_records) { r.two_handed = 0; r.one_or_two = 0; }
        for (auto& r : mon_records) { r.primary = 0xFFFF; r.secondary = 0xFFFF; }
        tables = {};
        tables.rows = rows;
        tables.count = 8;
        type_id_calls = 0;
    }

    /* An item of the given item-type row, item record and item-is-type set. */
    Obj* item(int type_row, int record, std::initializer_list<int32_t> types) {
        objs.push_back({});
        Obj& o = objs.back();
        o.kind = kItem;
        o.class_id = record;
        o.type_id = type_row;
        for (int32_t t : types) o.types[o.type_count++] = t;
        return &o;
    }

    Obj* unit(int32_t kind, int32_t cls) {
        objs.push_back({});
        Obj& o = objs.back();
        o.kind = kind;
        o.class_id = cls;
        o.type_id = -1;
        return &o;
    }
};

inline World g;

inline int32_t fake_type_id(void* item) {
    ++g.type_id_calls;
    return static_cast<Obj*>(item)->type_id;
}
inline void* fake_tables(uint8_t) { return &g.tables; }
inline int32_t fake_is_type(void* item, int32_t type) {
    const Obj* o = static_cast<Obj*>(item);
    for (int i = 0; i < o->type_count; ++i)
        if (o->types[i] == type) return 1;
    return 0;
}
inline void* fake_item_record(uint8_t, int32_t cls) { return cls >= 0 && cls < 8 ? &g.item_records[cls] : nullptr; }
inline void* fake_mon_record(uint8_t, int32_t cls) { return cls >= 0 && cls < 4 ? &g.mon_records[cls] : nullptr; }

/* Binds every name the rules read; the name list is the header's own, so a name it adds must be bound here too. */
inline void bind(ol::cr::Bindings& b, const char* skip = nullptr) {
    auto keep = [skip](const char* n) { return !skip || std::strcmp(skip, n) != 0; };
    if (keep("game.fn.item_get_type_id")) b.set_fn("game.fn.item_get_type_id", reinterpret_cast<void (*)()>(&fake_type_id));
    if (keep("game.fn.get_data_tables")) b.set_fn("game.fn.get_data_tables", reinterpret_cast<void (*)()>(&fake_tables));
    if (keep("game.fn.item_is_type")) b.set_fn("game.fn.item_is_type", reinterpret_cast<void (*)()>(&fake_is_type));
    if (keep("game.fn.get_item_record")) b.set_fn("game.fn.get_item_record", reinterpret_cast<void (*)()>(&fake_item_record));
    if (keep("game.fn.get_monstats_record")) b.set_fn("game.fn.get_monstats_record", reinterpret_cast<void (*)()>(&fake_mon_record));
    if (keep("game.field.unit.kind")) b.set_field("game.field.unit.kind", kOffKind);
    if (keep("game.field.unit.class_id")) b.set_field("game.field.unit.class_id", kOffClass);
    if (keep("game.field.unit.game_version")) b.set_field("game.field.unit.game_version", kOffBank);
    if (keep("game.field.tables.item_types.rows")) b.set_field("game.field.tables.item_types.rows", kOffRows);
    if (keep("game.field.tables.item_types.count")) b.set_field("game.field.tables.item_types.count", kOffCount);
    if (keep("game.field.itemtype_record_ammo_type")) b.set_field("game.field.itemtype_record_ammo_type", kOffAmmo);
    if (keep("game.field.itemtype_record_launcher_type")) b.set_field("game.field.itemtype_record_launcher_type", kOffLauncher);
    if (keep("game.field.item_record_two_handed")) b.set_field("game.field.item_record_two_handed", kOffTwo);
    if (keep("game.field.item_record_one_or_two_handed")) b.set_field("game.field.item_record_one_or_two_handed", kOffOneOrTwo);
    if (keep("game.field.monster_record_hand_itemtype_primary")) b.set_field("game.field.monster_record_hand_itemtype_primary", kOffPrimary);
    if (keep("game.field.monster_record_hand_itemtype_secondary")) b.set_field("game.field.monster_record_hand_itemtype_secondary", kOffSecondary);
    if (keep("game.const.item_type_row_stride")) b.set_const("game.const.item_type_row_stride", kRowStride);
    if (keep("game.const.itemtype_weapon")) b.set_const("game.const.itemtype_weapon", kWeapon);
    if (keep("game.const.itemtype_charstats_offhand")) b.set_const("game.const.itemtype_charstats_offhand", kClaw);
    if (keep("game.const.itemtype_dual_wield_same")) b.set_const("game.const.itemtype_dual_wield_same", kDualSame);
    if (keep("game.const.class_charstats_offhand")) b.set_const("game.const.class_charstats_offhand", 7);
    if (keep("game.const.class_dual_wield_any")) b.set_const("game.const.class_dual_wield_any", 4);
    if (keep("game.const.class_dual_wield_same_type")) b.set_const("game.const.class_dual_wield_same_type", 6);
    if (keep("game.const.class_one_or_two_hand")) b.set_const("game.const.class_one_or_two_hand", 4);
    if (keep("game.const.body_locations_hands")) b.set_const("game.const.body_locations_hands", (1 << 4) | (1 << 5) | (1 << 11) | (1 << 12));
    if (keep("game.const.body_loc_right_hand")) b.set_const("game.const.body_loc_right_hand", kRightHand);
    if (keep("game.const.body_loc_right_hand_alt")) b.set_const("game.const.body_loc_right_hand_alt", kRightAlt);
    if (keep("game.const.unit_kind_player")) b.set_const("game.const.unit_kind_player", kPlayer);
    if (keep("game.const.unit_kind_monster")) b.set_const("game.const.unit_kind_monster", kMonster);
    if (keep("game.const.unit_kind_item")) b.set_const("game.const.unit_kind_item", kItem);
}

} // namespace eqfx

#endif
