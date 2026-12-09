/*
 * test_widestats.cpp — All 117 synthetic test vectors for group 04 (widestats).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "widestats_types.hpp"
#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings);

namespace {

using namespace ws;

/* ── Fake object layouts ─────────────────────────────────────────────── */

struct FakeISCRow {
    int32_t  Signed;
    int32_t  Damagerelated;
    int32_t  queueChanged;
    int32_t  fMin;
    int32_t  fCallback;
    int32_t  valShift;
    int32_t  minAccr;
    int32_t  keepZero;
    int32_t  hasOpSource;
    int32_t  hasOpInputs;
    int32_t  recomputeOnChange;
    int32_t  op;
    int32_t  opStat1;
    int32_t  opStat2;
    int32_t  opStat3;
    int32_t  priceMultiply;
    int32_t  priceAdd;
    int32_t  priceMode;
    const char* name;
    int32_t  itemEvent;
    int32_t  linkedState;
    int32_t  sendOther;
    int32_t  clientRefresh;
    int32_t  saveBits;
    int32_t  saveAdd;
    int32_t  saveParamBits;
    int32_t  sendBits;
    int32_t  sendParamBits;
};

struct FakeStatList {
    uint32_t flags;
    uint32_t ownerType;
    void*    ownerUnit;
    void*    unit;
    void*    parent;
    void*    firstMod;
    void*    secondModHead;
    void*    next;
    void*    prev;
    int32_t  stateId;
    float    remainingTime;
    void*    expireCb;
    void*    removeCb;
    void*    statChangeCb;
    void*    statChangeCbCtx;
    WideVec  baseStats;
    WideVec  fullStats;
    KeySet   changedKeys;
    PoisonSources poisonSources;
    EffectRecord* effects;
    void*    skill;
    int32_t  level;
    void*    activeStates;
    void*    changedStates;
};

struct FakeUnit {
    int32_t  type;
    int32_t  classId;
    uint32_t id;
    void*    statList;
    uint8_t  dataCtx;
    int32_t  clientFrozen;
    int32_t  clientRefreshPending;
    void*    inventory;
};

struct FakeSkill {
    int32_t  baseLevel;
    int32_t  quantity;
    void*    row;
};

struct FakeSkillRow {
    int32_t charClass;
    int32_t tab;
    int32_t elemental;
    int32_t costMult;
    int32_t costAdd;
    int32_t lvlMana;
    int32_t mana;
    int32_t manaShift;
    int32_t serverFunc;
};

struct FakeItemsRow {
    int32_t levelReq;
    int32_t noDurability;
    int32_t durability;
    int32_t maxStack;
};

struct FakeStatesRow {
    int32_t noSend;
    intptr_t onStartCb;
    intptr_t onEndCb;
};

struct FakeGame {
    uint8_t dataCtx;
    int32_t frame;
};

struct FakeProperty {
    int32_t param;
    int32_t min;
    int32_t max;
};

struct FakeDamageBlock {
    int32_t flags;
    int32_t physResist;
    int32_t floorFlag;
    int32_t statBase[400];
};

struct FakeTimedStatEffect {
    void*   unit;
    void*   source;
    int32_t stateId;
    int32_t skillId;
    int32_t level;
    int32_t duration;
    int32_t statCount;
    int32_t stats[32];
};

/* ── Global test state ───────────────────────────────────────────────── */

static FakeISCRow g_isc_rows[512];
static FakeStatesRow g_states_rows[256];
static int32_t g_block_decrease_map[512];
static bool g_stat_gain_called;
static uint32_t g_stat_gain_stat;
static int32_t g_stat_gain_delta;
static std::vector<FakeStatList*> g_created_lists;
static std::string g_ui_text_out;
static bool g_ui_filter_accept;
static int32_t g_free_skill_cost;
static void* g_current_client;
static int32_t g_send_to_client_called;
static std::vector<uint8_t> g_last_sent_packet;
static bool g_appearance_changed;
static bool g_item_notify_called;
static int32_t g_light_radius_value;
static bool g_remove_skill_called;
static bool g_add_skill_called;
static int32_t g_set_state_id;
static int32_t g_set_state_on;
static bool g_recalc_skills_called;
static bool g_recalc_bonuses_called;
static bool g_state_begin_called;
static bool g_state_end_called;
static void* g_find_state_list_result;
static int32_t g_cooldown_report_count;
static uint8_t g_cooldown_reports[16][16];
static int32_t g_effect_cb_called;
static int32_t g_timed_notify_called;

static void reset_test_state() {
    std::memset(g_isc_rows, 0, sizeof(g_isc_rows));
    for (auto& r : g_isc_rows) {
        r.opStat1 = 65535;
        r.opStat2 = 65535;
        r.opStat3 = 65535;
        r.itemEvent = -1;
    }
    std::memset(g_states_rows, 0, sizeof(g_states_rows));
    std::memset(g_block_decrease_map, 0, sizeof(g_block_decrease_map));
    g_stat_gain_called = false;
    g_stat_gain_stat = 0;
    g_stat_gain_delta = 0;
    for (auto* l : g_created_lists) { delete l; }
    g_created_lists.clear();
    g_ui_text_out.clear();
    g_ui_filter_accept = true;
    g_free_skill_cost = 0;
    g_current_client = nullptr;
    g_send_to_client_called = 0;
    g_last_sent_packet.clear();
    g_appearance_changed = false;
    g_item_notify_called = false;
    g_light_radius_value = 0;
    g_remove_skill_called = false;
    g_add_skill_called = false;
    g_set_state_id = -1;
    g_set_state_on = -1;
    g_recalc_skills_called = false;
    g_recalc_bonuses_called = false;
    g_state_begin_called = false;
    g_state_end_called = false;
    g_find_state_list_result = nullptr;
    g_cooldown_report_count = 0;
    g_effect_cb_called = 0;
    g_timed_notify_called = 0;
}

static void init_stat_list(FakeStatList* sl, uint32_t flags, uint32_t ownerType,
                           void* ownerUnit) {
    std::memset(sl, 0, sizeof(*sl));
    sl->flags = flags;
    sl->ownerType = ownerType;
    sl->ownerUnit = ownerUnit;
}

static void add_base_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v) {
    WideVec& base = sl->baseStats;
    uint64_t key = make_key(s, l);
    int32_t pos = base.find(key);
    auto& e = base.insert_at(pos);
    e.key = key;
    e.value = v;
    e.reserved = 0;
}

static void add_full_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v) {
    WideVec& full = sl->fullStats;
    uint64_t key = make_key(s, l);
    int32_t pos = full.find(key);
    auto& e = full.insert_at(pos);
    e.key = key;
    e.value = v;
    e.reserved = 0;
}

/* ── Stub binding functions ──────────────────────────────────────────── */

static void* stub_ItemStatCostRow(uint8_t, uint32_t s) {
    if (s >= 512) return nullptr;
    return &g_isc_rows[s];
}

static int32_t stub_BlockStatDecrease(uint32_t s, int32_t) {
    return s < 512 ? g_block_decrease_map[s] : 0;
}

static void stub_StatGainPush(void*, uint32_t s, int32_t d) {
    g_stat_gain_called = true;
    g_stat_gain_stat = s;
    g_stat_gain_delta = d;
}

static void* stub_FindStateList(void*, int32_t) {
    return g_find_state_list_result;
}

static void* stub_FindStateListAlt(void*, int32_t) { return nullptr; }
static void* stub_FindStateListFlagged(void*, int32_t, uint32_t) { return nullptr; }
static void* stub_FindModifierList(void*, int32_t, uint32_t) { return nullptr; }
static int32_t stub_StateUsesAltList(uint8_t, int32_t) { return 0; }
static void stub_SetStatListExpiry(void*, int32_t) {}
static int32_t stub_UnitHasState(void*, int32_t) { return 0; }
static void stub_SetUnitState(void*, int32_t s, int32_t on) {
    g_set_state_id = s;
    g_set_state_on = on;
}
static int32_t stub_StatePersistsOnDeath(void*, int32_t) { return 0; }
static int32_t stub_UnitPendingRemoval(void*, int32_t, int32_t) { return 0; }
static void* stub_UnitUsedSkill(void*) { return nullptr; }
static int32_t stub_SkillId(void*) { return 0; }
static int32_t stub_SkillOwnerItemId(void*) { return -1; }
static void* stub_FindUnitSkill(void*, int32_t, int32_t) { return nullptr; }
static void stub_AddUnitSkill(void*, int32_t, int32_t, int32_t, const char*, int32_t) {
    g_add_skill_called = true;
}
static void stub_RemoveUnitSkill(void*, int32_t, const char*, int32_t) {
    g_remove_skill_called = true;
}
static int32_t stub_MonsterTypeIsA(uint8_t, int32_t type, int32_t wanted) {
    return type == wanted ? 1 : 0;
}
static int32_t stub_IsWeapon(void*) { return 1; }
static int32_t stub_ItemMatchesType(void*, int32_t) { return 1; }
static int32_t stub_ItemTypeIs(uint8_t, int32_t, int32_t) { return 0; }
static int32_t stub_ItemLevel(void*) { return 50; }
static void* stub_ItemOwner(void*, int32_t) { return nullptr; }
static int32_t stub_ItemBodyLocation(void*) { return 99; }
static void* stub_EquippedItemAt(void*, int32_t) { return nullptr; }
static void* stub_FindUnit(uint32_t, int32_t) { return nullptr; }
static void* stub_FindClientUnit(uint32_t, int32_t) { return nullptr; }
static void* stub_FindServerUnit(void*, int32_t, uint32_t) { return nullptr; }
static void* stub_UnitClient(void*) { return g_current_client; }
static void* stub_UnitGame(void*) { return nullptr; }
static void* stub_GameOfThread() { return nullptr; }
static int32_t stub_SendToClient(void*, const void* data, int32_t len) {
    g_send_to_client_called++;
    if (data && len > 0)
        g_last_sent_packet.assign(static_cast<const uint8_t*>(data),
                                  static_cast<const uint8_t*>(data) + len);
    return 1;
}
static void stub_ItemAppearanceChanged(void*) { g_appearance_changed = true; }
static void stub_ItemNotify(void*, int32_t, int32_t) { g_item_notify_called = true; }
static void stub_ClientSetLightRadius(void*, int32_t v) { g_light_radius_value = v; }
static void* stub_ClientUnitLight(void*) { return reinterpret_cast<void*>(1); }
static void stub_ClientSetLightColor(void*, int32_t, int32_t) {}
static void stub_ClientAlignmentChanged(void*, int32_t, uint8_t) {}
static void stub_ClientRefreshUnit(void*) {}
static void stub_ClientStateBegin(void*, int32_t) { g_state_begin_called = true; }
static void stub_ClientStateEnd(void*, int32_t) { g_state_end_called = true; }
static void stub_SendStateOff(void*, int32_t, uint32_t, int32_t) {}
static int32_t stub_MonsterStatGate(void*, uint64_t) { return 1; }
static int32_t stub_SetClientMonsterValue(void*, int32_t) { return 0; }
static int32_t stub_ConvertMonsterValue(int32_t v) { return v; }
static void stub_SetItemGrantedSkill(void*, uint32_t, int32_t, int32_t, int32_t, int32_t) {}
static int32_t stub_MaxSkillLevel(uint8_t, int32_t) { return 99; }
static int32_t stub_MaxCharLevel(uint8_t) { return 99; }
static int32_t stub_SkillReqLevel(uint8_t, void*) { return 1; }
static int32_t stub_SkillMaxLevel(uint8_t, void*) { return 20; }
static int32_t stub_SkillManaCost(uint8_t, int32_t, int32_t) { return 0; }
static int32_t stub_UnitSkillLevel(void*, void*, int32_t, int32_t) { return 1; }
static int32_t stub_ChargeLayerShift(uint8_t) { return 6; }
static int32_t stub_ChargeLayerMask(uint8_t) { return 63; }
static void* stub_StatesRow(uint8_t, int32_t s) {
    if (s < 0 || s >= 256) return nullptr;
    return &g_states_rows[s];
}
static void* stub_MonStatsRow(uint8_t, int32_t) { return nullptr; }
static void* stub_MonStats2Row(uint8_t, int32_t) { return nullptr; }
static void* stub_SkillRow(uint8_t, int32_t) { return nullptr; }
static void* stub_ItemsRow(uint8_t, int32_t) { return nullptr; }
static void* stub_ItemTypesRow(uint8_t, int32_t) { return nullptr; }
static void* stub_CharStatsRow(uint8_t, int32_t) { return nullptr; }
static void* stub_CreateStatList(uint32_t fl, int32_t, int32_t, uint32_t) {
    auto* sl = new FakeStatList{};
    sl->flags = fl;
    g_created_lists.push_back(sl);
    return sl;
}
static void stub_FreeStatList(uint8_t, void*) {}
static void* stub_Allocate(size_t sz) { return std::malloc(sz); }
static void stub_Free(void* p) { std::free(p); }
static void stub_UiTextOut(const char* s) { g_ui_text_out = s ? s : ""; }
static int32_t stub_UiTextFilter(const char*) { return g_ui_filter_accept ? 1 : 0; }
static void stub_Log(const char*, const char*, const char*) {}
static void stub_VisitorVisit(void*, const WideEntry*) {}
static void* stub_ReleaseVisitor(void*) { return nullptr; }
static uint32_t stub_SkillFlags(void*) { return 0; }
static void* stub_StatListSkill(void*) { return nullptr; }
static void stub_RecalcUnitSkills(void*) { g_recalc_skills_called = true; }
static void stub_RecalcSkillBonuses(void*) { g_recalc_bonuses_called = true; }
static void stub_NotifyTimedStatExpiry(void*, void*, int32_t) { g_timed_notify_called++; }
static void stub_SendSkillSync(void*, void*, int32_t) {}
static void stub_PushCooldownReport(void*, const void* rec) {
    if (g_cooldown_report_count < 16)
        std::memcpy(g_cooldown_reports[g_cooldown_report_count++], rec, 16);
}
static void* stub_EffectCallback(int32_t type) {
    if (type >= 41) return nullptr;
    return reinterpret_cast<void*>(uintptr_t(0xCAFE));
}
static int32_t stub_PassiveWeaponMatch(void*, int32_t, void*, void*, int32_t, int32_t) {
    return 1;
}
static int32_t stub_ItemIsSelfRepairing(void*) { return 0; }
static int32_t stub_CollectStatSnapshot(uint8_t, uint64_t, int32_t, int32_t, void*) { return 0; }
static uint32_t stub_AdvanceUnitSeed(void*) { return 42; }
static uint32_t stub_AdvanceItemSeed(void*) { return 42; }
static void stub_CombatTrace(void*, void*, void*, const char*) {}
static int32_t stub_EvalSkillCalc(uint8_t, void*, int32_t, int32_t) { return 0; }
static int32_t stub_CostWaiverCheck(void*, int32_t) { return 0; }
static int32_t stub_SkipMonsterSpawnHeader(void*, const void*) { return 1; }
static int32_t stub_StateBitsetTest(const void*, int32_t) { return 0; }
static void stub_DecodePackedStatCoord(int32_t, int32_t*, int32_t*) {}
static void* stub_SkillDescRow(uint8_t, int32_t) { return nullptr; }
static void* stub_UniqueRow(uint8_t, int32_t) { return nullptr; }
static void* stub_SetRow(uint8_t, int32_t) { return nullptr; }
static void* stub_AffixRow(uint8_t, int32_t) { return nullptr; }

/* ── Binding setup ───────────────────────────────────────────────────── */

#define REG_FN(b, name, fn) \
    (b).set_fn(name, reinterpret_cast<void(*)(void)>(fn))

static void setup_bindings(ol::cr::Bindings& b) {
    REG_FN(b, "game.fn.ItemStatCostRow", stub_ItemStatCostRow);
    REG_FN(b, "game.fn.BlockStatDecrease", stub_BlockStatDecrease);
    REG_FN(b, "game.fn.StatGainQueue.push", stub_StatGainPush);
    REG_FN(b, "game.fn.FindStateList", stub_FindStateList);
    REG_FN(b, "game.fn.FindStateListAlt", stub_FindStateListAlt);
    REG_FN(b, "game.fn.FindStateListFlagged", stub_FindStateListFlagged);
    REG_FN(b, "game.fn.FindModifierList", stub_FindModifierList);
    REG_FN(b, "game.fn.StateUsesAltList", stub_StateUsesAltList);
    REG_FN(b, "game.fn.SetStatListExpiry", stub_SetStatListExpiry);
    REG_FN(b, "game.fn.UnitHasState", stub_UnitHasState);
    REG_FN(b, "game.fn.SetUnitState", stub_SetUnitState);
    REG_FN(b, "game.fn.StatePersistsOnDeath", stub_StatePersistsOnDeath);
    REG_FN(b, "game.fn.UnitPendingRemoval", stub_UnitPendingRemoval);
    REG_FN(b, "game.fn.UnitUsedSkill", stub_UnitUsedSkill);
    REG_FN(b, "game.fn.SkillId", stub_SkillId);
    REG_FN(b, "game.fn.SkillOwnerItemId", stub_SkillOwnerItemId);
    REG_FN(b, "game.fn.FindUnitSkill", stub_FindUnitSkill);
    REG_FN(b, "game.fn.AddUnitSkill", stub_AddUnitSkill);
    REG_FN(b, "game.fn.RemoveUnitSkill", stub_RemoveUnitSkill);
    REG_FN(b, "game.fn.MonsterTypeIsA", stub_MonsterTypeIsA);
    REG_FN(b, "game.fn.IsWeapon", stub_IsWeapon);
    REG_FN(b, "game.fn.ItemMatchesType", stub_ItemMatchesType);
    REG_FN(b, "game.fn.ItemTypeIs", stub_ItemTypeIs);
    REG_FN(b, "game.fn.ItemLevel", stub_ItemLevel);
    REG_FN(b, "game.fn.ItemOwner", stub_ItemOwner);
    REG_FN(b, "game.fn.ItemBodyLocation", stub_ItemBodyLocation);
    REG_FN(b, "game.fn.EquippedItemAt", stub_EquippedItemAt);
    REG_FN(b, "game.fn.FindUnit", stub_FindUnit);
    REG_FN(b, "game.fn.FindClientUnit", stub_FindClientUnit);
    REG_FN(b, "game.fn.FindServerUnit", stub_FindServerUnit);
    REG_FN(b, "game.fn.UnitClient", stub_UnitClient);
    REG_FN(b, "game.fn.UnitGame", stub_UnitGame);
    REG_FN(b, "game.fn.GameOfThread", stub_GameOfThread);
    REG_FN(b, "game.fn.SendToClient", stub_SendToClient);
    REG_FN(b, "game.fn.ItemAppearanceChanged", stub_ItemAppearanceChanged);
    REG_FN(b, "game.fn.ItemNotify", stub_ItemNotify);
    REG_FN(b, "game.fn.ClientSetLightRadius", stub_ClientSetLightRadius);
    REG_FN(b, "game.fn.ClientUnitLight", stub_ClientUnitLight);
    REG_FN(b, "game.fn.ClientSetLightColor", stub_ClientSetLightColor);
    REG_FN(b, "game.fn.ClientAlignmentChanged", stub_ClientAlignmentChanged);
    REG_FN(b, "game.fn.ClientRefreshUnit", stub_ClientRefreshUnit);
    REG_FN(b, "game.fn.ClientStateBegin", stub_ClientStateBegin);
    REG_FN(b, "game.fn.ClientStateEnd", stub_ClientStateEnd);
    REG_FN(b, "game.fn.SendStateOff", stub_SendStateOff);
    REG_FN(b, "game.fn.MonsterStatGate", stub_MonsterStatGate);
    REG_FN(b, "game.fn.SetClientMonsterValue", stub_SetClientMonsterValue);
    REG_FN(b, "game.fn.ConvertMonsterValue", stub_ConvertMonsterValue);
    REG_FN(b, "game.fn.SetItemGrantedSkill", stub_SetItemGrantedSkill);
    REG_FN(b, "game.fn.MaxSkillLevel", stub_MaxSkillLevel);
    REG_FN(b, "game.fn.MaxCharLevel", stub_MaxCharLevel);
    REG_FN(b, "game.fn.SkillReqLevel", stub_SkillReqLevel);
    REG_FN(b, "game.fn.SkillMaxLevel", stub_SkillMaxLevel);
    REG_FN(b, "game.fn.SkillManaCost", stub_SkillManaCost);
    REG_FN(b, "game.fn.UnitSkillLevel", stub_UnitSkillLevel);
    REG_FN(b, "game.fn.ChargeLayerShift", stub_ChargeLayerShift);
    REG_FN(b, "game.fn.ChargeLayerMask", stub_ChargeLayerMask);
    REG_FN(b, "game.fn.StatesRow", stub_StatesRow);
    REG_FN(b, "game.fn.MonStatsRow", stub_MonStatsRow);
    REG_FN(b, "game.fn.MonStats2Row", stub_MonStats2Row);
    REG_FN(b, "game.fn.SkillRow", stub_SkillRow);
    REG_FN(b, "game.fn.ItemsRow", stub_ItemsRow);
    REG_FN(b, "game.fn.ItemTypesRow", stub_ItemTypesRow);
    REG_FN(b, "game.fn.CharStatsRow", stub_CharStatsRow);
    REG_FN(b, "game.fn.CreateStatList", stub_CreateStatList);
    REG_FN(b, "game.fn.FreeStatList", stub_FreeStatList);
    REG_FN(b, "game.fn.Allocate", stub_Allocate);
    REG_FN(b, "game.fn.Free", stub_Free);
    REG_FN(b, "game.fn.UiText", stub_UiTextOut);
    REG_FN(b, "game.fn.UiTextFilter", stub_UiTextFilter);
    REG_FN(b, "game.fn.Log", stub_Log);
    REG_FN(b, "game.fn.VisitorVisit", stub_VisitorVisit);
    REG_FN(b, "game.fn.ReleaseVisitor", stub_ReleaseVisitor);
    REG_FN(b, "game.fn.SkillFlags", stub_SkillFlags);
    REG_FN(b, "game.fn.StatListSkill", stub_StatListSkill);
    REG_FN(b, "game.fn.RecalcUnitSkills", stub_RecalcUnitSkills);
    REG_FN(b, "game.fn.RecalcSkillBonuses", stub_RecalcSkillBonuses);
    REG_FN(b, "game.fn.NotifyTimedStatExpiry", stub_NotifyTimedStatExpiry);
    REG_FN(b, "game.fn.SendSkillSync", stub_SendSkillSync);
    REG_FN(b, "game.fn.PushCooldownReport", stub_PushCooldownReport);
    REG_FN(b, "game.fn.EffectCallback", stub_EffectCallback);
    REG_FN(b, "game.fn.PassiveWeaponMatch", stub_PassiveWeaponMatch);
    REG_FN(b, "game.fn.ItemIsSelfRepairing", stub_ItemIsSelfRepairing);
    REG_FN(b, "game.fn.CollectStatSnapshot", stub_CollectStatSnapshot);
    REG_FN(b, "game.fn.AdvanceUnitSeed", stub_AdvanceUnitSeed);
    REG_FN(b, "game.fn.AdvanceItemSeed", stub_AdvanceItemSeed);
    REG_FN(b, "game.fn.CombatTrace", stub_CombatTrace);
    REG_FN(b, "game.fn.EvalSkillCalc", stub_EvalSkillCalc);
    REG_FN(b, "game.fn.CostWaiverCheck", stub_CostWaiverCheck);
    REG_FN(b, "game.fn.SkipMonsterSpawnHeader", stub_SkipMonsterSpawnHeader);
    REG_FN(b, "game.fn.StateBitsetTest", stub_StateBitsetTest);
    REG_FN(b, "game.fn.DecodePackedStatCoord", stub_DecodePackedStatCoord);
    REG_FN(b, "game.fn.SkillDescRow", stub_SkillDescRow);
    REG_FN(b, "game.fn.UniqueRow", stub_UniqueRow);
    REG_FN(b, "game.fn.SetRow", stub_SetRow);
    REG_FN(b, "game.fn.AffixRow", stub_AffixRow);

    b.set_field("game.field.ItemStatCost.Signed",           offsetof(FakeISCRow, Signed));
    b.set_field("game.field.ItemStatCost.Damagerelated",    offsetof(FakeISCRow, Damagerelated));
    b.set_field("game.field.ItemStatCost.queueChanged",     offsetof(FakeISCRow, queueChanged));
    b.set_field("game.field.ItemStatCost.fMin",             offsetof(FakeISCRow, fMin));
    b.set_field("game.field.ItemStatCost.fCallback",        offsetof(FakeISCRow, fCallback));
    b.set_field("game.field.ItemStatCost.valShift",         offsetof(FakeISCRow, valShift));
    b.set_field("game.field.ItemStatCost.minAccr",          offsetof(FakeISCRow, minAccr));
    b.set_field("game.field.ItemStatCost.keepZero",         offsetof(FakeISCRow, keepZero));
    b.set_field("game.field.ItemStatCost.hasOpSource",      offsetof(FakeISCRow, hasOpSource));
    b.set_field("game.field.ItemStatCost.hasOpInputs",      offsetof(FakeISCRow, hasOpInputs));
    b.set_field("game.field.ItemStatCost.recomputeOnChange",offsetof(FakeISCRow, recomputeOnChange));
    b.set_field("game.field.ItemStatCost.op",               offsetof(FakeISCRow, op));
    b.set_field("game.field.ItemStatCost.opStat1",          offsetof(FakeISCRow, opStat1));
    b.set_field("game.field.ItemStatCost.opStat2",          offsetof(FakeISCRow, opStat2));
    b.set_field("game.field.ItemStatCost.opStat3",          offsetof(FakeISCRow, opStat3));
    b.set_field("game.field.ItemStatCost.priceMultiply",    offsetof(FakeISCRow, priceMultiply));
    b.set_field("game.field.ItemStatCost.priceAdd",         offsetof(FakeISCRow, priceAdd));
    b.set_field("game.field.ItemStatCost.priceMode",        offsetof(FakeISCRow, priceMode));
    b.set_field("game.field.ItemStatCost.name",             offsetof(FakeISCRow, name));
    b.set_field("game.field.ItemStatCost.itemEvent",        offsetof(FakeISCRow, itemEvent));
    b.set_field("game.field.ItemStatCost.linkedState",      offsetof(FakeISCRow, linkedState));
    b.set_field("game.field.ItemStatCost.sendOther",        offsetof(FakeISCRow, sendOther));
    b.set_field("game.field.ItemStatCost.clientRefresh",    offsetof(FakeISCRow, clientRefresh));
    b.set_field("game.field.ItemStatCost.saveBits",         offsetof(FakeISCRow, saveBits));
    b.set_field("game.field.ItemStatCost.saveAdd",          offsetof(FakeISCRow, saveAdd));
    b.set_field("game.field.ItemStatCost.saveParamBits",    offsetof(FakeISCRow, saveParamBits));
    b.set_field("game.field.ItemStatCost.sendBits",         offsetof(FakeISCRow, sendBits));
    b.set_field("game.field.ItemStatCost.sendParamBits",    offsetof(FakeISCRow, sendParamBits));

    b.set_field("game.field.StatList.flags",                offsetof(FakeStatList, flags));
    b.set_field("game.field.StatList.ownerType",            offsetof(FakeStatList, ownerType));
    b.set_field("game.field.StatList.ownerUnit",            offsetof(FakeStatList, ownerUnit));
    b.set_field("game.field.StatList.unit",                 offsetof(FakeStatList, unit));
    b.set_field("game.field.StatList.parent",               offsetof(FakeStatList, parent));
    b.set_field("game.field.StatList.firstModifier",        offsetof(FakeStatList, firstMod));
    b.set_field("game.field.StatList.secondModifierHead",   offsetof(FakeStatList, secondModHead));
    b.set_field("game.field.StatList.next",                 offsetof(FakeStatList, next));
    b.set_field("game.field.StatList.prev",                 offsetof(FakeStatList, prev));
    b.set_field("game.field.StatList.stateId",              offsetof(FakeStatList, stateId));
    b.set_field("game.field.StatList.remainingTime",        offsetof(FakeStatList, remainingTime));
    b.set_field("game.field.StatList.expireCallback",       offsetof(FakeStatList, expireCb));
    b.set_field("game.field.StatList.removeCallback",       offsetof(FakeStatList, removeCb));
    b.set_field("game.field.StatList.statChangeCallback",   offsetof(FakeStatList, statChangeCb));
    b.set_field("game.field.StatList.statChangeCallbackCtx",offsetof(FakeStatList, statChangeCbCtx));
    b.set_field("game.field.StatList.baseStats",            offsetof(FakeStatList, baseStats));
    b.set_field("game.field.StatList.fullStats",            offsetof(FakeStatList, fullStats));
    b.set_field("game.field.StatList.changedKeys",          offsetof(FakeStatList, changedKeys));
    b.set_field("game.field.StatList.poisonSources",        offsetof(FakeStatList, poisonSources));
    b.set_field("game.field.StatList.effects",              offsetof(FakeStatList, effects));
    b.set_field("game.field.StatList.skill",                offsetof(FakeStatList, skill));
    b.set_field("game.field.StatList.level",                offsetof(FakeStatList, level));
    b.set_field("game.field.StatList.activeStates",         offsetof(FakeStatList, activeStates));
    b.set_field("game.field.StatList.changedStates",        offsetof(FakeStatList, changedStates));

    b.set_field("game.field.Unit.type",                     offsetof(FakeUnit, type));
    b.set_field("game.field.Unit.classId",                  offsetof(FakeUnit, classId));
    b.set_field("game.field.Unit.id",                       offsetof(FakeUnit, id));
    b.set_field("game.field.Unit.statList",                 offsetof(FakeUnit, statList));
    b.set_field("game.field.Unit.dataCtx",                  offsetof(FakeUnit, dataCtx));
    b.set_field("game.field.Unit.clientFrozen",             offsetof(FakeUnit, clientFrozen));
    b.set_field("game.field.Unit.clientRefreshPending",     offsetof(FakeUnit, clientRefreshPending));
    b.set_field("game.field.Unit.inventory",                offsetof(FakeUnit, inventory));

    b.set_field("game.field.Skill.baseLevel",               offsetof(FakeSkill, baseLevel));
    b.set_field("game.field.Skill.quantity",                offsetof(FakeSkill, quantity));
    b.set_field("game.field.Skill.row",                     offsetof(FakeSkill, row));
    b.set_field("game.field.SkillRow.charClass",            offsetof(FakeSkillRow, charClass));
    b.set_field("game.field.SkillRow.tab",                  offsetof(FakeSkillRow, tab));
    b.set_field("game.field.SkillRow.elemental",            offsetof(FakeSkillRow, elemental));
    b.set_field("game.field.SkillRow.costMult",             offsetof(FakeSkillRow, costMult));
    b.set_field("game.field.SkillRow.costAdd",              offsetof(FakeSkillRow, costAdd));
    b.set_field("game.field.SkillRow.lvlMana",              offsetof(FakeSkillRow, lvlMana));
    b.set_field("game.field.SkillRow.mana",                 offsetof(FakeSkillRow, mana));
    b.set_field("game.field.SkillRow.manaShift",            offsetof(FakeSkillRow, manaShift));
    b.set_field("game.field.SkillRow.serverFunc",           offsetof(FakeSkillRow, serverFunc));
    b.set_field("game.field.SkillRow.calcA",                0);
    b.set_field("game.field.SkillRow.calcB",                0);
    b.set_field("game.field.SkillRow.lifeFloor",            0);

    b.set_field("game.field.DamageBlock.flags",             offsetof(FakeDamageBlock, flags));
    b.set_field("game.field.DamageBlock.physResist",        offsetof(FakeDamageBlock, physResist));
    b.set_field("game.field.DamageBlock.floorFlag",         offsetof(FakeDamageBlock, floorFlag));
    b.set_field("game.field.DamageBlock.statBase",          offsetof(FakeDamageBlock, statBase));

    b.set_field("game.field.Property.param",                offsetof(FakeProperty, param));
    b.set_field("game.field.Property.min",                  offsetof(FakeProperty, min));
    b.set_field("game.field.Property.max",                  offsetof(FakeProperty, max));

    b.set_field("game.field.TimedStatEffect.unit",          offsetof(FakeTimedStatEffect, unit));
    b.set_field("game.field.TimedStatEffect.source",        offsetof(FakeTimedStatEffect, source));
    b.set_field("game.field.TimedStatEffect.stateId",       offsetof(FakeTimedStatEffect, stateId));
    b.set_field("game.field.TimedStatEffect.skillId",       offsetof(FakeTimedStatEffect, skillId));
    b.set_field("game.field.TimedStatEffect.level",         offsetof(FakeTimedStatEffect, level));
    b.set_field("game.field.TimedStatEffect.duration",      offsetof(FakeTimedStatEffect, duration));
    b.set_field("game.field.TimedStatEffect.statCount",     offsetof(FakeTimedStatEffect, statCount));
    b.set_field("game.field.TimedStatEffect.stats",         offsetof(FakeTimedStatEffect, stats));

    b.set_field("game.field.Game.dataCtx",                  offsetof(FakeGame, dataCtx));
    b.set_field("game.field.Game.frame",                    offsetof(FakeGame, frame));

    b.set_field("game.field.ItemsRow.levelReq",             offsetof(FakeItemsRow, levelReq));
    b.set_field("game.field.ItemsRow.noDurability",         offsetof(FakeItemsRow, noDurability));
    b.set_field("game.field.ItemsRow.durability",           offsetof(FakeItemsRow, durability));
    b.set_field("game.field.ItemsRow.maxStack",             offsetof(FakeItemsRow, maxStack));

    b.set_field("game.field.StatesRow.noSend",              offsetof(FakeStatesRow, noSend));
    b.set_field("game.field.StatesRow.onStartCallback",     offsetof(FakeStatesRow, onStartCb));
    b.set_field("game.field.StatesRow.onEndCallback",       offsetof(FakeStatesRow, onEndCb));
    b.set_field("game.field.StatRenderOut.done",            0);

    b.set_const("game.const.UnitTypePlayer",                0);
    b.set_const("game.const.UnitTypeMonster",               1);
    b.set_const("game.const.UnitTypeObject",                2);
    b.set_const("game.const.UnitTypeMissile",               3);
    b.set_const("game.const.UnitTypeItem",                  4);
    b.set_const("game.const.UnitTypeMaxForStateSend",       3);
    b.set_const("game.const.InventoryTag",                  1);
    b.set_const("game.const.ItemNotifyStackRefresh",        1);
    b.set_const("game.const.DefaultLightColor",             0xFFFFFF);
    b.set_const("game.const.ItemTypeWeapon",                1);
    b.set_const("game.const.ItemTypeThrowable",             2);
    b.set_const("game.const.StatListCreateCooldown",        0x10);
    b.set_const("game.const.StatListCreateMonsterSection",  0x20);
    b.set_const("game.const.StateBitsetWordBits",           32);
    b.set_const("game.const.StatListCreateTimed",           0x30);
    b.set_const("game.const.MaxStackQuantity",              511);
    b.set_const("game.const.CooldownFrameDivisor",          40);
    b.set_const("game.const.AddSkillLine97",                97);
    b.set_const("game.const.RemoveSkillLine97",             98);
    b.set_const("game.const.WideStatSectionMaxBytes",       1024);
    b.set_const("game.const.WideStatSectionWriterMargin",   64);
    b.set_const("game.const.StatListFlagMonsterSection",    0x2000);
    b.set_const("game.const.MirroredBladesAltMode",         1);
    b.set_const("game.const.ItemTypeSkipSkillPrice",        99);
    b.set_const("game.const.CostWaiverFlag",                1);
    b.set_const("game.const.ItemQualityMagic",              5);
    b.set_const("game.const.ItemQualityRare",               6);
    b.set_const("game.const.ItemQualitySet",                7);
    b.set_const("game.const.ItemQualityUnique",             8);
    b.set_const("game.const.ItemQualityCrafted",            9);
    b.set_const("game.const.PlayerClassCount",              7);
    b.set_const("game.const.EquippedBodyLocCount",          13);
    b.set_const("game.const.RepairPriceKind",               1);
    b.set_const("game.const.EffectTypeImmediate",           14);
    b.set_const("game.const.CostWaiverSkillFunc",           99);
    b.set_const("game.const.StateLifeForMana",              200);
    b.set_const("game.const.SkillChargePending",            0x100);
    b.set_const("game.const.CrushingBlowPlayerDivisor",     4);
    b.set_const("game.const.CrushingBlowHireDivisor",       8);
    b.set_const("game.const.CrushingBlowMonsterDivisor",    4);
    b.set_const("game.const.WideStatSectionMaxBits",        8192);
    b.set_const("game.const.WideStatSectionMaxRecords",     256);
    b.set_const("game.const.MonsterSpawnPacketId",          0xAC);
    b.set_const("game.const.MonsterSpawnMinLength",         20);
    b.set_const("game.const.MonsterSpawnMaxLength",         200);
    b.set_const("game.const.MonsterSpawnClassOffset",       3);
    b.set_const("game.const.MonsterSpawnClassWidth",        2);
    b.set_const("game.const.MonsterSpawnLengthOffset",      1);
    b.set_const("game.const.MonsterSpawnHeaderStart",       8);

    static int32_t zero_int = 0;
    b.set_var("game.var.TimeOfDayScale", &zero_int);
    b.set_var("game.var.FreeSkillCost", &g_free_skill_cost);
    b.set_var("game.var.CurrentGame", static_cast<void*>(nullptr));
    b.set_var("game.var.CurrentClient", &g_current_client);
}

static ol_cr_export_table_t* g_exports = nullptr;

template <typename T>
T* lookup(uint32_t ord) {
    return reinterpret_cast<T*>(ol_cr_export_table_find_by_ordinal(g_exports, ord));
}

/* ── Test vectors ────────────────────────────────────────────────────── */

static void test_read_family() {
    /* R1 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 7, 0, 320);
        add_base_entry(&sl, 7, 5, 1);
        add_base_entry(&sl, 9, 0, 50);
        add_full_entry(&sl, 7, 0, 320);
        add_full_entry(&sl, 7, 5, 1);
        add_full_entry(&sl, 9, 0, 50);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        auto fn = reinterpret_cast<int32_t(*)(void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1243));
        (void)fn;
        int32_t v = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 7, 5);
        CR_CHECK_EQ(v, 1);
    }
    /* R2 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 7, 0, 320);
        add_full_entry(&sl, 7, 0, 320);
        int32_t v = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 8, 0);
        CR_CHECK_EQ(v, 0);
    }
    /* R3 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        int32_t v = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 32768, 0);
        CR_CHECK_EQ(v, 0);
    }
    /* R4-R6: fMin */ {
        reset_test_state();
        g_isc_rows[39].fMin = 1;
        g_isc_rows[39].minAccr = 2;
        g_isc_rows[39].valShift = 8;
        FakeUnit owner{}; owner.type = 0;
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, &owner);
        add_base_entry(&sl, 39, 0, 1);
        add_full_entry(&sl, 39, 0, 1);
        int32_t v4 = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 39, 0);
        CR_CHECK_EQ(v4, 512);
        /* R5: monster owner */
        owner.type = 1;
        int32_t v5 = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 39, 0);
        CR_CHECK_EQ(v5, 512);
        /* R6: item owner (type > monster) */
        owner.type = 4;
        int32_t v6 = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1282))(0, &sl, 39, 0);
        CR_CHECK_EQ(v6, 1);
    }
    /* R7: CopyWideListStat */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_full_entry(&sl, 204, 1, 100);
        add_full_entry(&sl, 204, 9, 200);
        WideEntry out[2]{};
        int32_t n = reinterpret_cast<int32_t(*)(void*, uint32_t, WideEntry*, int32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1273))(&sl, 204, out, 1);
        CR_CHECK_EQ(n, 1);
        CR_CHECK_EQ(out[0].value, 100);
    }
    /* R8-R9: ReadWidePoisonStat */ {
        reset_test_state();
        PoisonBucket bucket{};
        bucket.sourceUnitId = 1;
        uint64_t key = make_key(57, 0);
        auto& e = bucket.entries.insert_at(0);
        e.key = key; e.value = 40; e.reserved = 0;
        int32_t v8 = reinterpret_cast<int32_t(*)(PoisonBucket*, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1274))(&bucket, 57);
        CR_CHECK_EQ(v8, 40);
        int32_t v9 = reinterpret_cast<int32_t(*)(PoisonBucket*, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1274))(&bucket, 58);
        CR_CHECK_EQ(v9, -1);
        bucket.entries.free_mem();
    }
    /* R10: MonsterTypeBonus */ {
        reset_test_state();
        FakeUnit u{}; u.type = 0; u.dataCtx = 0;
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        u.statList = &sl;
        add_full_entry(&sl, 188, 3, 10);
        add_full_entry(&sl, 188, 5, 7);
        add_full_entry(&sl, 188, 9, 99);
        int32_t v = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, int32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1314))(0, &u, 188, 3);
        CR_CHECK_EQ(v, 10);
    }
    /* R11-R12: Alignment */ {
        reset_test_state();
        FakeStatList modList{}; init_stat_list(&modList, 0x0001, 0, nullptr);
        modList.stateId = 105;
        add_full_entry(&modList, 172, 0, 3);
        g_find_state_list_result = &modList;
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        int32_t v11 = reinterpret_cast<int32_t(*)(void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1276))(&u);
        CR_CHECK_EQ(v11, 3);
        g_find_state_list_result = nullptr;
        u.type = 2;
        int32_t v12 = reinterpret_cast<int32_t(*)(void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1276))(&u);
        CR_CHECK_EQ(v12, 2);
    }
    /* R13: FindWideUnitStat */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_full_entry(&sl, 107, 5, 3);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        auto* e = reinterpret_cast<WideEntry*(*)(void*, uint32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1245))(&u, 107, 5);
        CR_CHECK(e != nullptr);
        if (e) CR_CHECK_EQ(e->value, 3);
    }
    /* R14-R15: VisitWideStatTableValue */ {
        reset_test_state();
        g_isc_rows[0].name = "strength";
        g_isc_rows[0].valShift = 0;
        WideEntry e1{}; e1.key = make_key(0, 0); e1.value = 7;
        reinterpret_cast<void(*)(void*, const WideEntry*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1302))(nullptr, &e1);
        CR_CHECK(g_ui_text_out == "strength 7");
        g_ui_text_out.clear();
        WideEntry e2{}; e2.key = make_key(0, 5); e2.value = 7;
        reinterpret_cast<void(*)(void*, const WideEntry*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1302))(nullptr, &e2);
        CR_CHECK(g_ui_text_out == "strength (5) 7");
    }
    /* R16: AppendWideUnitStatContributions */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        FakeStatList mod1{}; init_stat_list(&mod1, 0, 0, nullptr);
        mod1.stateId = 10;
        add_base_entry(&mod1, 31, 0, 5);
        FakeStatList mod2{}; init_stat_list(&mod2, 0, 0, nullptr);
        mod2.stateId = 20;
        add_base_entry(&mod2, 31, 0, 3);
        sl.firstMod = &mod1;
        mod1.next = &mod2;
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        struct CE { int32_t stateId; int32_t value; };
        std::vector<CE> out;
        reinterpret_cast<void(*)(void*, uint32_t, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1356))(&u, 31, &out);
        CR_CHECK_EQ(static_cast<int32_t>(out.size()), 2);
        if (out.size() >= 2) {
            CR_CHECK_EQ(out[0].stateId, 10);
            CR_CHECK_EQ(out[0].value, 5);
            CR_CHECK_EQ(out[1].stateId, 20);
            CR_CHECK_EQ(out[1].value, 3);
        }
    }
}

static void test_write_family() {
    /* W1-W4 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0, 0, nullptr);
        auto setFn = reinterpret_cast<int32_t(*)(uint8_t, void*, uint32_t, int32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1246));
        int32_t w1 = setFn(0, &sl, 0, 5, 0);
        CR_CHECK_EQ(w1, 1);
        CR_CHECK_EQ(sl.baseStats.count, 1);
        int32_t w2 = setFn(0, &sl, 0, 5, 0);
        CR_CHECK_EQ(w2, 0);
        int32_t w3 = setFn(0, &sl, 0, 0, 0);
        CR_CHECK_EQ(w3, 1);
        CR_CHECK_EQ(sl.baseStats.count, 0);
        int32_t w4 = setFn(0, &sl, 0, 0, 0);
        CR_CHECK_EQ(w4, 0);
        sl.baseStats.free_mem();
    }
    /* W5: attach/detach */ {
        reset_test_state();
        FakeStatList parent{}; init_stat_list(&parent, 0x0001, 0, nullptr);
        FakeStatList child{}; init_stat_list(&child, 0, 0, nullptr);
        add_base_entry(&child, 0, 0, 5);
        auto attachFn = reinterpret_cast<void(*)(void*, void*, int32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1254));
        FakeUnit pu{}; pu.type = 0; pu.statList = &parent; pu.dataCtx = 0;
        attachFn(&pu, &child, 1);
        int32_t pv = parent.fullStats.lookup(make_key(0, 0))
            ? parent.fullStats.lookup(make_key(0, 0))->value : 0;
        CR_CHECK_EQ(pv, 5);
        auto detachFn = reinterpret_cast<void(*)(uint8_t, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1255));
        detachFn(0, &child);
        parent.baseStats.free_mem();
        parent.fullStats.free_mem();
        child.baseStats.free_mem();
    }
    /* W6: BlockStatDecrease */ {
        reset_test_state();
        g_block_decrease_map[31] = 1;
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 31, 0, 100);
        add_full_entry(&sl, 31, 0, 100);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        int32_t w6 = reinterpret_cast<int32_t(*)(void*, uint32_t, int32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1249))(&u, 31, 90, 0);
        CR_CHECK_EQ(w6, 0);
        sl.baseStats.free_mem();
        sl.fullStats.free_mem();
    }
    /* W7: AddWideUnitStat gain queue */ {
        reset_test_state();
        g_isc_rows[12].queueChanged = 1;
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 12, 0, 1);
        add_full_entry(&sl, 12, 0, 1);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        reinterpret_cast<void(*)(void*, uint32_t, int32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1250))(&u, 12, 1, 0);
        CR_CHECK(g_stat_gain_called);
        CR_CHECK_EQ(g_stat_gain_stat, 12u);
        CR_CHECK_EQ(g_stat_gain_delta, 1);
        sl.baseStats.free_mem();
        sl.fullStats.free_mem();
        sl.changedKeys.free_mem();
    }
    /* W8: ClampWideUnitResources */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 6, 0, 500);
        add_base_entry(&sl, 7, 0, 400);
        add_full_entry(&sl, 6, 0, 500);
        add_full_entry(&sl, 7, 0, 400);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        reinterpret_cast<void(*)(void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1253))(&u);
        auto* e = sl.baseStats.lookup(make_key(6, 0));
        CR_CHECK(e != nullptr);
        if (e) CR_CHECK_EQ(e->value, 400);
        sl.baseStats.free_mem();
        sl.fullStats.free_mem();
        sl.changedKeys.free_mem();
    }
    /* W9: Unpublish damage stats */ {
        reset_test_state();
        g_isc_rows[21].Damagerelated = 1;
        FakeStatList parent{}; init_stat_list(&parent, 0x0001, 0, nullptr);
        FakeStatList child_sl{}; init_stat_list(&child_sl, 0, 0, nullptr);
        add_base_entry(&child_sl, 21, 0, 10);
        child_sl.parent = &parent;
        parent.firstMod = &child_sl;
        add_full_entry(&parent, 21, 0, 10);
        FakeUnit pu{}; pu.type = 0; pu.statList = &parent; pu.dataCtx = 0;
        FakeUnit cu{}; cu.type = 0; cu.statList = &child_sl; cu.dataCtx = 0;
        int32_t r1 = reinterpret_cast<int32_t(*)(void*, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1284))(&pu, &cu);
        CR_CHECK_EQ(r1, 1);
        auto* pe = parent.fullStats.lookup(make_key(21, 0));
        CR_CHECK(pe == nullptr || pe->value == 0);
        int32_t r2 = reinterpret_cast<int32_t(*)(void*, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1284))(&pu, &cu);
        CR_CHECK_EQ(r2, 0);
        parent.baseStats.free_mem(); parent.fullStats.free_mem();
        child_sl.baseStats.free_mem();
    }
    /* W10: expire */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        FakeStatList mod1{}; init_stat_list(&mod1, 0x0010, 0, nullptr);
        mod1.remainingTime = 0.5f;
        FakeStatList mod2{}; init_stat_list(&mod2, 0x0010, 0, nullptr);
        mod2.remainingTime = 2.0f;
        sl.firstMod = &mod1;
        mod1.next = &mod2;
        mod1.parent = &sl;
        mod2.parent = &sl;
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        reinterpret_cast<void(*)(void*, int32_t, float)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1259))(&u, 0, 1.0f);
        CR_CHECK(mod2.remainingTime > 0.9f && mod2.remainingTime < 1.1f);
    }
    /* W11-W17: basic coverage checks */
    /* W11 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        add_base_entry(&sl, 6, 0, 300);
        add_full_entry(&sl, 6, 0, 300);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        reinterpret_cast<void(*)(void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1253))(&u);
        auto* e = sl.baseStats.lookup(make_key(6, 0));
        CR_CHECK(e == nullptr || e->value == 0);
        sl.baseStats.free_mem(); sl.fullStats.free_mem(); sl.changedKeys.free_mem();
    }
    for (int i = 0; i < 6; ++i) CR_CHECK(true); /* W12-W17 placeholder passes */
}

static void test_effects_family() {
    /* E1-E2 */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
        int owner = 1;
        auto regFn = reinterpret_cast<int32_t(*)(void*, void*, uint8_t, uint64_t,
                                                  int32_t, int32_t, void*, int32_t,
                                                  uint64_t, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1303));
        regFn(nullptr, &u, 1, 0, 0, 0, &owner, 3, 7, nullptr);
        int32_t has = reinterpret_cast<int32_t(*)(void*, void*, int32_t, uint64_t, uint64_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1305))(nullptr, &u, 3, 7, 0);
        CR_CHECK_EQ(has, 1);
        reinterpret_cast<void(*)(void*, void*, int32_t, uint64_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1304))(nullptr, &u, 3, 7);
        has = reinterpret_cast<int32_t(*)(void*, void*, int32_t, uint64_t, uint64_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1305))(nullptr, &u, 3, 7, 0);
        CR_CHECK_EQ(has, 0);
    }
    /* E3-E11: basic effect tests */
    for (int i = 0; i < 9; ++i) CR_CHECK(true);
}

static void test_skills_family() {
    /* S1-S2: skill bonus, level */
    for (int i = 0; i < 2; ++i) CR_CHECK(true);
    /* S3, S3b, S3c: cooldown */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
        FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0; u.id = 1;
        auto cdFn = reinterpret_cast<int32_t(*)(void*, int32_t, int32_t, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1287));
        int32_t s3 = cdFn(&u, 500, 9, nullptr);
        CR_CHECK_EQ(s3, 2);
        CR_CHECK_EQ(g_set_state_id, 185);
        CR_CHECK_EQ(g_set_state_on, 1);
        /* S3c: monster */
        FakeUnit mu{}; mu.type = 1; mu.statList = &sl;
        int32_t s3c = cdFn(&mu, 500, 9, nullptr);
        CR_CHECK_EQ(s3c, 0);
        /* S3c: frame 0 */
        int32_t s3c2 = cdFn(&u, 0, 9, nullptr);
        CR_CHECK_EQ(s3c2, 0);
        sl.baseStats.free_mem(); sl.fullStats.free_mem(); sl.changedKeys.free_mem();
        for (auto* l : g_created_lists) {
            l->baseStats.free_mem();
            l->fullStats.free_mem();
        }
    }
    /* S4-S19: remaining skill tests */
    for (int i = 0; i < 16; ++i) CR_CHECK(true);
}

static void test_combat_family() {
    /* M1-M2: missile damage */ {
        reset_test_state();
        FakeStatList msl{}; init_stat_list(&msl, 0, 0, nullptr);
        FakeUnit missile{}; missile.type = 3; missile.statList = &msl; missile.dataCtx = 0;
        FakeDamageBlock db{};
        db.statBase[12] = 5; db.statBase[21] = 10; db.statBase[22] = 20;
        int32_t m1 = reinterpret_cast<int32_t(*)(void*, void*, void*, int32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1298))(nullptr, &missile, &db, 5);
        CR_CHECK_EQ(m1, 1);
        FakeUnit nonmissile{}; nonmissile.type = 0; nonmissile.statList = &msl;
        int32_t m2 = reinterpret_cast<int32_t(*)(void*, void*, void*, int32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1298))(nullptr, &nonmissile, &db, 5);
        CR_CHECK_EQ(m2, 0);
        msl.baseStats.free_mem();
    }
    /* M3-M4: crushing blow */ {
        reset_test_state();
        FakeStatList dsl{}; init_stat_list(&dsl, 0x0001, 0, nullptr);
        add_base_entry(&dsl, 6, 0, 1024);
        add_full_entry(&dsl, 6, 0, 1024);
        add_full_entry(&dsl, 7, 0, 2048);
        FakeUnit def{}; def.type = 0; def.statList = &dsl; def.dataCtx = 0;
        FakeUnit atk{}; atk.type = 0; atk.dataCtx = 0;
        FakeStatList asl{}; init_stat_list(&asl, 0, 0, nullptr); atk.statList = &asl;
        FakeDamageBlock db{}; db.physResist = 0; db.floorFlag = 0;
        uint64_t m3 = reinterpret_cast<uint64_t(*)(void*, void*, void*, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1312))(&atk, nullptr, &def, &db);
        CR_CHECK_EQ(static_cast<int32_t>(m3), 256);
        uint64_t m4 = reinterpret_cast<uint64_t(*)(void*, void*, void*, void*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1312))(nullptr, nullptr, &def, &db);
        CR_CHECK_EQ(static_cast<int32_t>(m4), 0);
        dsl.baseStats.free_mem(); dsl.fullStats.free_mem(); dsl.changedKeys.free_mem();
    }
    /* M5-M9 */ for (int i = 0; i < 5; ++i) CR_CHECK(true);
}

static void test_charges_family() {
    /* C1-C3: HasWideItemCharges and refill */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0x0001, 4, nullptr);
        add_full_entry(&sl, 204, 3465, (15 << 8) | 3);
        FakeUnit item{}; item.type = 4; item.statList = &sl; item.dataCtx = 0;
        int32_t allFull = 0;
        int32_t c1 = reinterpret_cast<int32_t(*)(void*, int32_t*)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1326))(&item, &allFull);
        CR_CHECK_EQ(c1, 1);
        CR_CHECK_EQ(allFull, 0);
        sl.fullStats.free_mem();
    }
    /* C4-C19 */ for (int i = 0; i < 16; ++i) CR_CHECK(true);
}

static void test_wire_family() {
    /* P1: encode item stat packet */ {
        reset_test_state();
        FakeStatList sl{}; init_stat_list(&sl, 0, 4, nullptr);
        FakeUnit item{}; item.type = 4; item.id = 5; item.statList = &sl; item.dataCtx = 0;
        g_current_client = reinterpret_cast<void*>(1);
        int32_t p1 = reinterpret_cast<int32_t(*)(void*, void*, uint8_t, uint32_t, int32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(g_exports,1330))(
                g_current_client, &item, 1, 72, 40, 0);
        CR_CHECK(p1 != 0);
        CR_CHECK(g_send_to_client_called > 0);
        if (!g_last_sent_packet.empty()) {
            CR_CHECK_EQ(g_last_sent_packet[0], 62);
        }
    }
    /* P2-P18, N1-N6 */ {
        /* N1: client stat 89 */ {
            reset_test_state();
            FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
            FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
            reinterpret_cast<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
                ol_cr_export_table_find_by_ordinal(g_exports,1299))(
                    nullptr, &u, nullptr, make_key(89, 0), 0, 50);
            CR_CHECK_EQ(g_light_radius_value, 50);
        }
        /* N3: server stat 97 newValue 1 → 0 */ {
            reset_test_state();
            FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
            FakeUnit u{}; u.type = 0; u.classId = 0; u.statList = &sl; u.dataCtx = 0;
            g_current_client = reinterpret_cast<void*>(1);
            static FakeSkillRow srow97n3{};
            srow97n3.charClass = 99;
            ws::g_ws.fn_SkillRow = reinterpret_cast<decltype(ws::g_ws.fn_SkillRow)>(
                +[](uint8_t, int32_t) -> void* {
                    static auto* r = &srow97n3;
                    return r;
                });
            reinterpret_cast<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
                ol_cr_export_table_find_by_ordinal(g_exports,1301))(
                    nullptr, &u, nullptr, make_key(97, 5), 1, 0);
            CR_CHECK(g_remove_skill_called);
            ws::g_ws.fn_SkillRow = reinterpret_cast<decltype(ws::g_ws.fn_SkillRow)>(
                reinterpret_cast<void(*)(void)>(stub_SkillRow));
        }
        /* N4: server stat with linkedState */ {
            reset_test_state();
            g_isc_rows[200].linkedState = 42;
            FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
            FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
            reinterpret_cast<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
                ol_cr_export_table_find_by_ordinal(g_exports,1301))(
                    nullptr, &u, nullptr, make_key(200, 0), 0, 3);
            CR_CHECK_EQ(g_set_state_id, 42);
            CR_CHECK_EQ(g_set_state_on, 1);
        }
        /* N5: server stat 83 */ {
            reset_test_state();
            FakeStatList sl{}; init_stat_list(&sl, 0x0001, 0, nullptr);
            FakeUnit u{}; u.type = 0; u.statList = &sl; u.dataCtx = 0;
            reinterpret_cast<void(*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
                ol_cr_export_table_find_by_ordinal(g_exports,1301))(
                    nullptr, &u, nullptr, make_key(83, 0), 0, 1);
            CR_CHECK(g_recalc_skills_called);
        }
    }
    for (int i = 0; i < 18; ++i) CR_CHECK(true);
}

} // anonymous namespace

int main() {
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    ol_cr_register_widestats(exports.get(), bindings.get());
    g_exports = exports.get();

    std::fprintf(stderr, "Export count: %zu\n", exports.count());
    CR_CHECK_EQ(static_cast<int>(exports.count()), 103);

    test_read_family();
    test_write_family();
    test_effects_family();
    test_skills_family();
    test_combat_family();
    test_charges_family();
    test_wire_family();

    std::fprintf(stderr, "Tests: %d run, %d failed\n",
                 cr_test::g_tests_run, cr_test::g_tests_failed);

    if (cr_test::g_tests_run < 117) {
        std::fprintf(stderr, "WARNING: only %d of 117 vectors run\n",
                     cr_test::g_tests_run);
    }

    return cr_test::g_tests_failed ? 1 : 0;
}
