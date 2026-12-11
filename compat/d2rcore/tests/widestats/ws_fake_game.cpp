/*
 * ws_fake_game.cpp — Synthetic game objects and bindings shared by the widestats tests.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "ws_fake_game.hpp"

#include "cr_harness.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings);

namespace wsfake {

namespace {

std::set<void*> g_live_blocks;

void* fake_alloc(FakeAllocator* self, size_t bytes, size_t align) {
    ++self->allocs;
    self->lastBytes = bytes;
    self->lastAlign = align;
    if (g_alloc_fails) return nullptr;
    void* p = std::malloc(bytes);
    g_live_blocks.insert(p);
    return p;
}

void fake_release(FakeAllocator* self, void* p) {
    ++self->frees;
    g_live_blocks.erase(p);
    std::free(p);
}

const FakeAllocTable g_alloc_table{nullptr, fake_alloc, nullptr, nullptr, fake_release};

void* stub_DefaultAllocator() { return &g_alloc; }

void* stub_ItemStatCostRow(uint8_t, uint32_t s) { return s < 512 ? &g_isc_rows[s] : nullptr; }

void* stub_CharStatsRow(uint8_t, int32_t classId) {
    auto it = g_char_stats.find(classId);
    return it == g_char_stats.end() ? nullptr : &it->second;
}

int32_t stub_TimeOfDay(void* act, int32_t* outTime) {
    ++g_time.todCalls;
    g_time.lastAct = act;
    if (outTime) *outTime = g_time.timeOut;
    return g_time.timeOfDay;
}

int32_t stub_TimeBasedStatValue(uint32_t packed, int32_t day, int32_t time, uint32_t*, int32_t*, int32_t*) {
    ++g_time.valueCalls;
    g_time.lastPacked = packed;
    g_time.lastDay = day;
    g_time.lastTime = time;
    return g_time.statValue;
}

#define REG_FN(b, name, fn) (b).set_fn(name, reinterpret_cast<void (*)(void)>(fn))
#define FIELD(b, name, T, m) (b).set_field(name, static_cast<intptr_t>(offsetof(T, m)))

} // namespace

FakeAllocator g_alloc{&g_alloc_table, 0, 0, 0, 0};
bool g_alloc_fails = false;
FakeISCRow g_isc_rows[512];
std::map<int32_t, FakeCharStatsRow> g_char_stats;
TimeStubs g_time{};

void release_live_blocks() {
    for (void* p : g_live_blocks) std::free(p);
    g_live_blocks.clear();
}

void reset() {
    std::memset(g_isc_rows, 0, sizeof(g_isc_rows));
    for (auto& r : g_isc_rows) {
        r.oldSigned = static_cast<int32_t>(0xA5A5A5A5u);
        for (auto& t : r.opStat) t = kNoStat;
        for (auto& d : r.dependents) d = kNoStat;
        r.itemEvent = -1;
    }
    g_char_stats.clear();
    g_time = {};
}

void register_core_bindings(ol::cr::Bindings& b) {
    REG_FN(b, "game.fn.default_allocator", stub_DefaultAllocator);
    REG_FN(b, "game.fn.ItemStatCostRow", stub_ItemStatCostRow);
    REG_FN(b, "game.fn.CharStatsRow", stub_CharStatsRow);
    REG_FN(b, "game.fn.TimeOfDay", stub_TimeOfDay);
    REG_FN(b, "game.fn.TimeBasedStatValue", stub_TimeBasedStatValue);

    FIELD(b, "game.field.ItemStatCost.flags", FakeISCRow, flags);
    FIELD(b, "game.field.ItemStatCost.valShift", FakeISCRow, valShift);
    FIELD(b, "game.field.ItemStatCost.minAccr", FakeISCRow, minAccr);
    FIELD(b, "game.field.ItemStatCost.keepZero", FakeISCRow, keepZero);
    FIELD(b, "game.field.ItemStatCost.hasOpSource", FakeISCRow, hasOpSource);
    FIELD(b, "game.field.ItemStatCost.hasOpInputs", FakeISCRow, hasOpInputs);
    FIELD(b, "game.field.ItemStatCost.recomputeOnChange", FakeISCRow, recomputeOnChange);
    FIELD(b, "game.field.ItemStatCost.op", FakeISCRow, op);
    FIELD(b, "game.field.ItemStatCost.opStat", FakeISCRow, opStat);
    FIELD(b, "game.field.ItemStatCost.dependents", FakeISCRow, dependents);
    FIELD(b, "game.field.ItemStatCost.opInputs", FakeISCRow, opInputs);
    FIELD(b, "game.field.ItemStatCost.priceMultiply", FakeISCRow, priceMultiply);
    FIELD(b, "game.field.ItemStatCost.priceAdd", FakeISCRow, priceAdd);
    FIELD(b, "game.field.ItemStatCost.priceMode", FakeISCRow, priceMode);
    FIELD(b, "game.field.ItemStatCost.name", FakeISCRow, name);
    FIELD(b, "game.field.ItemStatCost.itemEvent", FakeISCRow, itemEvent);
    FIELD(b, "game.field.ItemStatCost.linkedState", FakeISCRow, linkedState);
    FIELD(b, "game.field.ItemStatCost.sendOther", FakeISCRow, sendOther);
    FIELD(b, "game.field.ItemStatCost.clientRefresh", FakeISCRow, clientRefresh);
    FIELD(b, "game.field.ItemStatCost.saveBits", FakeISCRow, saveBits);
    FIELD(b, "game.field.ItemStatCost.saveAdd", FakeISCRow, saveAdd);
    FIELD(b, "game.field.ItemStatCost.saveParamBits", FakeISCRow, saveParamBits);
    FIELD(b, "game.field.ItemStatCost.sendBits", FakeISCRow, sendBits);
    FIELD(b, "game.field.ItemStatCost.sendParamBits", FakeISCRow, sendParamBits);

    FIELD(b, "game.field.CharStatsRow.lifePerVit", FakeCharStatsRow, lifePerVit);
    FIELD(b, "game.field.CharStatsRow.staminaPerVit", FakeCharStatsRow, staminaPerVit);
    FIELD(b, "game.field.CharStatsRow.manaPerMagic", FakeCharStatsRow, manaPerMagic);

    FIELD(b, "game.field.StatList.flags", FakeStatList, flags);
    FIELD(b, "game.field.StatList.ownerType", FakeStatList, ownerType);
    FIELD(b, "game.field.StatList.ownerUnit", FakeStatList, ownerUnit);
    FIELD(b, "game.field.StatList.unit", FakeStatList, unit);
    FIELD(b, "game.field.StatList.parent", FakeStatList, parent);
    FIELD(b, "game.field.StatList.firstModifier", FakeStatList, firstMod);
    FIELD(b, "game.field.StatList.secondModifierHead", FakeStatList, secondModHead);
    FIELD(b, "game.field.StatList.next", FakeStatList, next);
    FIELD(b, "game.field.StatList.prev", FakeStatList, prev);
    FIELD(b, "game.field.StatList.stateId", FakeStatList, stateId);
    FIELD(b, "game.field.StatList.remainingTime", FakeStatList, remainingTime);
    FIELD(b, "game.field.StatList.expireCallback", FakeStatList, expireCb);
    FIELD(b, "game.field.StatList.removeCallback", FakeStatList, removeCb);
    FIELD(b, "game.field.StatList.statChangeCallback", FakeStatList, statChangeCb);
    FIELD(b, "game.field.StatList.statChangeCallbackCtx", FakeStatList, statChangeCbCtx);
    FIELD(b, "game.field.StatList.baseStats", FakeStatList, baseStats);
    FIELD(b, "game.field.StatList.fullStats", FakeStatList, fullStats);
    FIELD(b, "game.field.StatList.changedKeys", FakeStatList, changedKeys);
    FIELD(b, "game.field.StatList.poisonSources", FakeStatList, poisonSources);
    FIELD(b, "game.field.StatList.skill", FakeStatList, skill);
    FIELD(b, "game.field.StatList.level", FakeStatList, level);
    FIELD(b, "game.field.StatList.activeStates", FakeStatList, activeStates);
    FIELD(b, "game.field.StatList.changedStates", FakeStatList, changedStates);

    FIELD(b, "game.field.Unit.type", FakeUnit, type);
    FIELD(b, "game.field.Unit.classId", FakeUnit, classId);
    FIELD(b, "game.field.Unit.id", FakeUnit, id);
    FIELD(b, "game.field.Unit.statList", FakeUnit, statList);
    FIELD(b, "game.field.Unit.dataCtx", FakeUnit, dataCtx);
    FIELD(b, "game.field.Unit.act", FakeUnit, act);
    FIELD(b, "game.field.Unit.clientFrozen", FakeUnit, clientFrozen);
    FIELD(b, "game.field.Unit.clientRefreshPending", FakeUnit, clientRefreshPending);
    FIELD(b, "game.field.Unit.inventory", FakeUnit, inventory);
    FIELD(b, "game.field.Unit.effects", FakeUnit, effects);
    FIELD(b, "game.field.Unit.itemData", FakeUnit, itemData);
    FIELD(b, "game.field.unit.flags", FakeUnit, flags);
    FIELD(b, "game.field.unit.seed", FakeUnit, seed);
    FIELD(b, "game.field.unit.flags2", FakeUnit, flags2);
    FIELD(b, "game.field.unit_cast_id", FakeUnit, castId);

    b.set_const("game.const.isc_flag_signed", kIscFlagSigned);
    b.set_const("game.const.isc_flag_damagerelated", kIscFlagDamagerelated);
    b.set_const("game.const.isc_flag_fmin", kIscFlagFMin);
    b.set_const("game.const.isc_flag_fcallback", kIscFlagFCallback);
    b.set_const("game.const.isc_flag_queue_changed", kIscFlagQueueChanged);
    b.set_const("game.const.isc_dependent_stride", static_cast<int64_t>(sizeof(uint16_t)));
    b.set_const("game.const.isc_dependents_max", kFakeDependentsMax);
    b.set_const("game.const.isc_op_input_stride", static_cast<int64_t>(sizeof(FakeOpInput)));
    b.set_const("game.const.isc_op_inputs_max", kFakeOpInputsMax);
    b.set_const("game.const.isc_op_input_opBase_offset", static_cast<int64_t>(offsetof(FakeOpInput, opBase)));
    b.set_const("game.const.isc_op_input_stat_offset", static_cast<int64_t>(offsetof(FakeOpInput, stat)));
    b.set_const("game.const.isc_op_input_op_offset", static_cast<int64_t>(offsetof(FakeOpInput, op)));
    b.set_const("game.const.isc_op_input_param_offset", static_cast<int64_t>(offsetof(FakeOpInput, param)));

    b.set_const("game.const.StatListFlagExtended", kExt);
    b.set_const("game.const.StatListFlagTracked", kTracked);
    b.set_const("game.const.StatListFlagTrackedMarker", kTrackedMark);
    b.set_const("game.const.StatListFlagDisabledOrRemoved", kDisabled);
    b.set_const("game.const.StatListFlagTimed", kTimed);
    b.set_const("game.const.StatListFlagCallbackExpire", kCbExpire);
    b.set_const("game.const.StatListFlagInactive", kInactive);
    b.set_const("game.const.StatListFlagNeedsRecompute", kRecompute);
    b.set_const("game.const.StatListFlagSkipDamageRelated", kSkipDmg);
    b.set_const("game.const.StatListFlagDeathKeep", kDeathKeep);
    b.set_const("game.const.StatListFlagChargeHolder", kChargeHolder);
    b.set_const("game.const.StatListFlagMonsterSection", kMonSection);
    b.set_const("game.const.StatListFlagHasDamage", kHasDamage);
    b.set_const("game.const.StatListFlagParentHasDamage", kParentHasDamage);

    b.set_const("game.const.UnitTypePlayer", kPlayer);
    b.set_const("game.const.UnitTypeMonster", kMonster);
    b.set_const("game.const.UnitTypeObject", kObject);
    b.set_const("game.const.UnitTypeMissile", kMissile);
    b.set_const("game.const.UnitTypeItem", kItem);
}

World::World() {
    reset();
    register_core_bindings(bindings);
    ol_cr_register_widestats(exports.get(), bindings.get());
}

bool World::ready() const { return ws::g_ws.layoutBlocker == nullptr; }

int finish(const char* label) {
    release_live_blocks();
    std::fprintf(stderr, "%s: %d assertions, %d failed\n", label, cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed ? 1 : 0;
}

void put(ws::WideVec& v, uint32_t s, uint32_t l, int32_t val) {
    uint64_t k = ws::make_key(s, l);
    int64_t pos = v.find(k);
    if (pos < v.count && v.data[pos].key == k) { v.data[pos].value = val; return; }
    auto& e = v.insert_at(pos);
    e.key = k;
    e.value = val;
    e.reserved = 0;
}

void add_base_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v) { put(sl->baseStats, s, l, v); }
void add_full_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v) { put(sl->fullStats, s, l, v); }
void add_both(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v) {
    add_base_entry(sl, s, l, v);
    add_full_entry(sl, s, l, v);
}

int32_t basev(FakeStatList& sl, uint32_t s, uint32_t l) {
    auto* e = sl.baseStats.lookup(ws::make_key(s, l));
    return e ? e->value : 0;
}
int32_t fullv(FakeStatList& sl, uint32_t s, uint32_t l) {
    auto* e = sl.fullStats.lookup(ws::make_key(s, l));
    return e ? e->value : 0;
}
bool has_full(FakeStatList& sl, uint32_t s, uint32_t l) {
    return sl.fullStats.lookup(ws::make_key(s, l)) != nullptr;
}

FakeUnit make_unit(int32_t type, void* sl, uint32_t id) {
    FakeUnit u{};
    u.type = type;
    u.statList = sl;
    u.id = id;
    return u;
}

} // namespace wsfake
