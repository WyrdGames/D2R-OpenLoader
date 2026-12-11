/*
 * widestats_register.cpp — Registration entry point for Group 04 (103 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <cstring>

void ws_register_read(ol_cr_export_table_t*);
void ws_register_write(ol_cr_export_table_t*);
void ws_register_skills(ol_cr_export_table_t*);
void ws_register_effects(ol_cr_export_table_t*);
void ws_register_combat(ol_cr_export_table_t*);
void ws_register_charges(ol_cr_export_table_t*);
void ws_register_wire(ol_cr_export_table_t*);

/* An unbound function gets a fail-closed stub, and an unbound field gets
 * a sentinel offset (widestats_internal.hpp). Neither is ever a null call
 * or an access at offset zero. */
#define RESOLVE_FN(field, name)                                                    \
    ws::g_ws.field = reinterpret_cast<decltype(ws::g_ws.field)>(ol_cr_bindings_get_fn(b, name)); \
    if (!ws::g_ws.field)                                                           \
        ++g_unbound_fns, ws::g_ws.field = ws::unbound_fn<decltype(ws::g_ws.field), __COUNTER__>(name)
#define RESOLVE_FIELD(field, name)                                       \
    ws::g_ws.field = ol_cr_bindings_is_bound(b, name, OL_CR_BIND_FIELD)  \
        ? ol_cr_bindings_get_field(b, name)                              \
        : unbound_field_offset(name)
namespace {

int g_unbound_fns = 0;
const char* g_unbound_field_names[ws::kUnboundFieldSlots];
std::atomic<bool> g_unbound_field_logged[ws::kUnboundFieldSlots];
intptr_t g_unbound_field_count = 0;

intptr_t unbound_field_offset(const char* name) {
    for (intptr_t i = 0; i < g_unbound_field_count; ++i)
        if (std::strcmp(g_unbound_field_names[i], name) == 0)
            return ws::kUnboundFieldBase + i;
    intptr_t i = g_unbound_field_count < ws::kUnboundFieldSlots - 1
        ? g_unbound_field_count++ : ws::kUnboundFieldSlots - 1;
    g_unbound_field_names[i] = name;
    return ws::kUnboundFieldBase + i;
}

void log_error_line(const char* line) {
    if (ws::g_ws.logError) ws::g_ws.logError(line);
}

struct GateState {
    const char* feature;
    const char* blocker;
    std::atomic<bool> logged;
};

GateState g_gates[] = {
    {"Crushing blow", nullptr, {false}},
    {"Timed stat effects", nullptr, {false}},
    {"State stat send", nullptr, {false}},
};

GateState& gate_state(ws::Gate gate) { return g_gates[static_cast<size_t>(gate)]; }

} // namespace

namespace ws {

void note_unbound_field(intptr_t off) {
    intptr_t i = off - kUnboundFieldBase;
    if (i < 0 || i >= kUnboundFieldSlots) return;
    if (g_unbound_field_logged[i].exchange(true)) return;
    char line[256];
    std::snprintf(line, sizeof(line),
                  "Wide stats: %s is not bound. Reads of it give 0 and writes to it are dropped.",
                  g_unbound_field_names[i] ? g_unbound_field_names[i] : "a game field");
    log_error_line(line);
}

bool gate_closed(Gate gate) {
    GateState& g = gate_state(gate);
    if (!g.blocker) return false;
    if (!g.logged.exchange(true)) {
        char line[256];
        std::snprintf(line, sizeof(line),
                      "Wide stats: %s is disabled: %s is not bound. Calls to it do nothing and return 0.",
                      g.feature, g.blocker);
        log_error_line(line);
    }
    return true;
}

void report_unbound_call(const char* name, std::atomic<bool>& logged) {
    if (logged.exchange(true)) return;
    char line[256];
    std::snprintf(line, sizeof(line),
                  "Wide stats: %s is not bound. Calls to it do nothing and return 0.",
                  name ? name : "a game function");
    log_error_line(line);
}

} // namespace ws

#define RESOLVE_CONST(field, name) \
    ws::g_ws.field = static_cast<decltype(ws::g_ws.field)>(ol_cr_bindings_get_const(b, name))
#define RESOLVE_VAR(field, name) \
    ws::g_ws.field = static_cast<decltype(ws::g_ws.field)>(ol_cr_bindings_get_var(b, name))

static void resolve_bindings(const ol_cr_bindings_t* b) {
    std::memset(&ws::g_ws, 0, sizeof(ws::g_ws));
    ws::g_ws.logError = reinterpret_cast<void (*)(const char*)>(
        ol_cr_bindings_get_fn(b, "core.log.error"));
    g_unbound_fns = 0;
    g_unbound_field_count = 0;
    for (auto& logged : g_unbound_field_logged) logged.store(false);
    for (auto& gate : g_gates) {
        gate.blocker = nullptr;
        gate.logged.store(false);
    }

    RESOLVE_FN(fn_ItemStatCostRow, "game.fn.ItemStatCostRow");
    RESOLVE_FN(fn_DataTables, "game.fn.get_data_tables");
    RESOLVE_FN(fn_StatRangeCollect, "game.fn.ItemPropertyRangeCollect");
    RESOLVE_FN(fn_LookupString, "game.fn.LookupStringByName");
    RESOLVE_FN(fn_StringAppend, "game.fn.StringAppendBounded");
    RESOLVE_FN(fn_PropertyAssignsStat, "game.fn.PropertyAssignsStat");
    RESOLVE_FN(fn_PropertyFunction, "game.fn.PropertyFunction");
    RESOLVE_FN(fn_FormatGroupedRange, "game.fn.FormatGroupedRangeLine");
    RESOLVE_FN(fn_FormatStatPair, "game.fn.FormatStatPairLine");
    RESOLVE_FN(fn_ScaleDisplayValue, "game.fn.ScaleStatDisplayValue");
    RESOLVE_FN(fn_StatGroupCheck, "game.fn.StatGroupCheck");
    RESOLVE_FN(fn_FormatStatLine, "game.fn.FormatStatLine");
    RESOLVE_FN(fn_StatesRow, "game.fn.StatesRow");
    RESOLVE_FN(fn_SkillRow, "game.fn.SkillRow");
    RESOLVE_FN(fn_SkillDescRow, "game.fn.SkillDescRow");
    RESOLVE_FN(fn_ItemsRow, "game.fn.ItemsRow");
    RESOLVE_FN(fn_ItemTypesRow, "game.fn.ItemTypesRow");
    RESOLVE_FN(fn_CharStatsRow, "game.fn.CharStatsRow");
    RESOLVE_FN(fn_TimeOfDay, "game.fn.TimeOfDay");
    RESOLVE_FN(fn_TimeBasedStatValue, "game.fn.TimeBasedStatValue");
    RESOLVE_FN(fn_UniqueRow, "game.fn.UniqueRow");
    RESOLVE_FN(fn_SetRow, "game.fn.SetRow");
    RESOLVE_FN(fn_AffixRow, "game.fn.AffixRow");
    RESOLVE_FN(fn_MaxSkillLevel, "game.fn.MaxSkillLevel");
    RESOLVE_FN(fn_MaxCharLevel, "game.fn.MaxCharLevel");
    RESOLVE_FN(fn_SkillReqLevel, "game.fn.SkillReqLevel");
    RESOLVE_FN(fn_SkillMaxLevel, "game.fn.SkillMaxLevel");
    RESOLVE_FN(fn_SkillManaCost, "game.fn.SkillManaCost");
    RESOLVE_FN(fn_UnitSkillLevel, "game.fn.UnitSkillLevel");
    RESOLVE_FN(fn_ChargeLayerShift, "game.fn.ChargeLayerShift");
    RESOLVE_FN(fn_ChargeLayerMask, "game.fn.ChargeLayerMask");
    RESOLVE_FN(fn_BlockStatDecrease, "game.fn.BlockStatDecrease");
    RESOLVE_FN(fn_EventHub, "game.fn.EventHub");
    RESOLVE_FN(fn_StatGainPush, "game.fn.StatGainQueue.push");
    RESOLVE_FN(fn_CreateStatList, "game.fn.CreateStatList");
    RESOLVE_FN(fn_FreeStatList, "game.fn.FreeStatList");
    RESOLVE_FN(fn_FindStateList, "game.fn.FindStateList");
    RESOLVE_FN(fn_FindStateListAlt, "game.fn.FindStateListAlt");
    RESOLVE_FN(fn_FindStateListFlagged, "game.fn.FindStateListFlagged");
    RESOLVE_FN(fn_FindModifierList, "game.fn.FindModifierList");
    RESOLVE_FN(fn_StateUsesAltList, "game.fn.StateUsesAltList");
    RESOLVE_FN(fn_SetStatListExpiry, "game.fn.SetStatListExpiry");
    RESOLVE_FN(fn_UnitHasState, "game.fn.UnitHasState");
    RESOLVE_FN(fn_SetUnitState, "game.fn.SetUnitState");
    RESOLVE_FN(fn_StatePersistsOnDeath, "game.fn.StatePersistsOnDeath");
    RESOLVE_FN(fn_UnitPendingRemoval, "game.fn.UnitPendingRemoval");
    RESOLVE_FN(fn_UnitUsedSkill, "game.fn.UnitUsedSkill");
    RESOLVE_FN(fn_SkillId, "game.fn.SkillId");
    RESOLVE_FN(fn_UnitPlayerClass, "game.fn.UnitPlayerClass");
    RESOLVE_FN(fn_SkillOwnerItemId, "game.fn.SkillOwnerItemId");
    RESOLVE_FN(fn_FindUnitSkill, "game.fn.FindUnitSkill");
    RESOLVE_FN(fn_AddUnitSkill, "game.fn.AddUnitSkill");
    RESOLVE_FN(fn_RemoveUnitSkill, "game.fn.RemoveUnitSkill");
    RESOLVE_FN(fn_ItemBodyLocation, "game.fn.ItemBodyLocation");
    RESOLVE_FN(fn_IsWeapon, "game.fn.IsWeapon");
    RESOLVE_FN(fn_ItemMatchesType, "game.fn.ItemMatchesType");
    RESOLVE_FN(fn_ItemTypeIs, "game.fn.ItemTypeIs");
    RESOLVE_FN(fn_ItemLevel, "game.fn.ItemLevel");
    RESOLVE_FN(fn_ItemOwner, "game.fn.ItemOwner");
    RESOLVE_FN(fn_ItemIsSelfRepairing, "game.fn.ItemIsSelfRepairing");
    RESOLVE_FN(fn_PassiveWeaponMatch, "game.fn.PassiveWeaponMatch");
    RESOLVE_FN(fn_MonsterCalcHpRegen, "game.fn.MonsterCalcHpRegen");
    RESOLVE_FN(fn_MonsterTypeIsA, "game.fn.MonsterTypeIsA");
    RESOLVE_FN(fn_EquippedItemAt, "game.fn.EquippedItemAt");
    RESOLVE_FN(fn_FindUnit, "game.fn.FindUnit");
    RESOLVE_FN(fn_FindClientUnit, "game.fn.FindClientUnit");
    RESOLVE_FN(fn_FindServerUnit, "game.fn.FindServerUnit");
    RESOLVE_FN(fn_UnitClient, "game.fn.UnitClient");
    RESOLVE_FN(fn_UnitGame, "game.fn.UnitGame");
    RESOLVE_FN(fn_LocalPlayerIndex, "game.fn.client_local_player_index");
    RESOLVE_FN(fn_PlayerByIndex, "game.fn.client_player_by_index");
    RESOLVE_FN(fn_LaunchParameters, "game.fn.get_launch_parameters");
    RESOLVE_FN(fn_SendToClient, "game.fn.send_to_client");
    RESOLVE_FN(fn_ItemAppearanceChanged, "game.fn.ItemAppearanceChanged");
    RESOLVE_FN(fn_ItemNotify, "game.fn.ItemNotify");
    RESOLVE_FN(fn_ClientSetLightRadius, "game.fn.ClientSetLightRadius");
    RESOLVE_FN(fn_ClientUnitLight, "game.fn.ClientUnitLight");
    RESOLVE_FN(fn_ClientSetLightColor, "game.fn.ClientSetLightColor");
    RESOLVE_FN(fn_ClientAlignmentChanged, "game.fn.ClientAlignmentChanged");
    RESOLVE_FN(fn_ClientRefreshUnit, "game.fn.ClientRefreshUnit");
    RESOLVE_FN(fn_ClientStateBegin, "game.fn.ClientStateBegin");
    RESOLVE_FN(fn_ClientStateEnd, "game.fn.ClientStateEnd");
    RESOLVE_FN(fn_SendStateOff, "game.fn.SendStateOff");
    RESOLVE_FN(fn_MonsterStatGate, "game.fn.MonsterStatGate");
    RESOLVE_FN(fn_SetClientMonsterValue, "game.fn.SetClientMonsterValue");
    RESOLVE_FN(fn_ConvertMonsterValue, "game.fn.ConvertMonsterValue");
    RESOLVE_FN(fn_SetItemGrantedSkill, "game.fn.SetItemGrantedSkill");
    RESOLVE_FN(fn_AdvanceUnitSeed, "game.fn.AdvanceUnitSeed");
    RESOLVE_FN(fn_AdvanceItemSeed, "game.fn.AdvanceItemSeed");
    RESOLVE_FN(fn_CombatTrace, "game.fn.CombatTrace");
    RESOLVE_FN(fn_EvalSkillCalc, "game.fn.EvalSkillCalc");
    RESOLVE_FN(fn_CostWaiverCheck, "game.fn.CostWaiverCheck");
    RESOLVE_FN(fn_UiTextOut, "game.fn.UiText");
    RESOLVE_FN(fn_UiTextFilter, "game.fn.UiTextFilter");
    RESOLVE_FN(fn_Log, "game.fn.Log");
    RESOLVE_FN(fn_VisitorVisit, "game.fn.VisitorVisit");
    RESOLVE_FN(fn_ReleaseVisitor, "game.fn.ReleaseVisitor");
    RESOLVE_FN(fn_SkillFlags, "game.fn.SkillFlags");
    RESOLVE_FN(fn_StatListSkill, "game.fn.StatListSkill");
    RESOLVE_FN(fn_RecalcUnitSkills, "game.fn.RecalcUnitSkills");
    RESOLVE_FN(fn_RecalcSkillBonuses, "game.fn.RecalcSkillBonuses");
    RESOLVE_FN(fn_NotifyTimedStatExpiry, "game.fn.NotifyTimedStatExpiry");
    RESOLVE_FN(fn_SendSkillSync, "game.fn.SendSkillSync");
    RESOLVE_FN(fn_PushCooldownReport, "game.fn.PushCooldownReport");
    RESOLVE_FN(fn_DecodePackedStatCoord, "game.fn.DecodePackedStatCoord");
    RESOLVE_FN(fn_ReadLegacyItemStatGroup, "game.fn.ReadLegacyItemStatGroup");
    RESOLVE_FN(fn_StatesRowCount, "game.fn.StatesRowCount");
    RESOLVE_FN(fn_UnitHandItem, "game.fn.UnitHandItem");
    RESOLVE_FN(fn_SetSkillFlags, "game.fn.SetSkillFlags");
    RESOLVE_FN(fn_InventoryFirstItem, "game.fn.InventoryFirstItem");
    RESOLVE_FN(fn_InventoryNextItem, "game.fn.InventoryNextItem");
    RESOLVE_FN(fn_StackRefillContext, "game.fn.StackRefillContext");
    RESOLVE_FN(fn_ItemRepairCost, "game.fn.ItemRepairCost");
    RESOLVE_FN(fn_GetSkillRecord, "game.fn.get_skill_record");
    RESOLVE_FN(fn_MonStats2RowOfClass, "game.fn.MonStats2RowOfClass");
    RESOLVE_FN(fn_MonsterHasTypeFlags, "game.fn.monster_has_type_flags");
    RESOLVE_FN(fn_CastSkillAtUnit, "game.fn.CastSkillAtUnit");
    RESOLVE_FN(fn_CastSkillAtPos, "game.fn.CastSkillAtPos");
    RESOLVE_FN(fn_UnitPosX, "game.fn.UnitPosX");
    RESOLVE_FN(fn_UnitPosY, "game.fn.UnitPosY");
    RESOLVE_FN(fn_ApplyItemHowl, "game.fn.ApplyItemHowl");
    RESOLVE_FN(fn_ApplyItemStupidity, "game.fn.ApplyItemStupidity");

    RESOLVE_FIELD(f_eventHub_statGain, "game.field.EventHub.statGain");
    RESOLVE_FIELD(f_isc_flags, "game.field.ItemStatCost.flags");
    RESOLVE_FIELD(f_isc_valShift, "game.field.ItemStatCost.valShift");
    RESOLVE_FIELD(f_isc_minAccr, "game.field.ItemStatCost.minAccr");
    RESOLVE_FIELD(f_isc_keepZero, "game.field.ItemStatCost.keepZero");
    RESOLVE_FIELD(f_isc_hasOpSource, "game.field.ItemStatCost.hasOpSource");
    RESOLVE_FIELD(f_isc_hasOpInputs, "game.field.ItemStatCost.hasOpInputs");
    RESOLVE_FIELD(f_isc_recomputeOnChange, "game.field.ItemStatCost.recomputeOnChange");
    RESOLVE_FIELD(f_isc_op, "game.field.ItemStatCost.op");
    RESOLVE_FIELD(f_isc_opStat, "game.field.ItemStatCost.opStat");
    RESOLVE_FIELD(f_isc_dependents, "game.field.ItemStatCost.dependents");
    RESOLVE_FIELD(f_isc_opInputs, "game.field.ItemStatCost.opInputs");
    RESOLVE_FIELD(f_isc_priceMultiply, "game.field.ItemStatCost.priceMultiply");
    RESOLVE_FIELD(f_isc_priceAdd, "game.field.ItemStatCost.priceAdd");
    RESOLVE_FIELD(f_isc_priceMode, "game.field.ItemStatCost.priceMode");
    RESOLVE_FIELD(f_isc_name, "game.field.ItemStatCost.name");
    RESOLVE_FIELD(f_isc_itemEvent, "game.field.ItemStatCost.itemEvent");
    RESOLVE_FIELD(f_isc_linkedState, "game.field.ItemStatCost.linkedState");
    RESOLVE_FIELD(f_isc_saveBits, "game.field.ItemStatCost.saveBits");
    RESOLVE_FIELD(f_isc_saveAdd, "game.field.ItemStatCost.saveAdd");
    RESOLVE_FIELD(f_isc_saveParamBits, "game.field.ItemStatCost.saveParamBits");
    RESOLVE_FIELD(f_isc_sendBits, "game.field.ItemStatCost.sendBits");
    RESOLVE_FIELD(f_isc_sendParamBits, "game.field.ItemStatCost.sendParamBits");

    RESOLVE_FIELD(f_sl_flags, "game.field.StatList.flags");
    RESOLVE_FIELD(f_sl_ownerType, "game.field.StatList.ownerType");
    RESOLVE_FIELD(f_sl_ownerUnit, "game.field.StatList.ownerUnit");
    RESOLVE_FIELD(f_sl_unit, "game.field.StatList.unit");
    RESOLVE_FIELD(f_sl_parent, "game.field.StatList.parent");
    RESOLVE_FIELD(f_sl_firstMod, "game.field.StatList.firstModifier");
    RESOLVE_FIELD(f_sl_secondModHead, "game.field.StatList.secondModifierHead");
    RESOLVE_FIELD(f_sl_next, "game.field.StatList.next");
    RESOLVE_FIELD(f_sl_prev, "game.field.StatList.prev");
    RESOLVE_FIELD(f_sl_stateId, "game.field.StatList.stateId");
    RESOLVE_FIELD(f_sl_remainingTime, "game.field.StatList.remainingTime");
    RESOLVE_FIELD(f_sl_expireCb, "game.field.StatList.expireCallback");
    RESOLVE_FIELD(f_sl_removeCb, "game.field.StatList.removeCallback");
    RESOLVE_FIELD(f_sl_statChangeCb, "game.field.StatList.statChangeCallback");
    RESOLVE_FIELD(f_sl_statChangeCbCtx, "game.field.StatList.statChangeCallbackCtx");
    RESOLVE_FIELD(f_sl_baseStats, "game.field.StatList.baseStats");
    RESOLVE_FIELD(f_sl_fullStats, "game.field.StatList.fullStats");
    RESOLVE_FIELD(f_sl_changedKeys, "game.field.StatList.changedKeys");
    RESOLVE_FIELD(f_sl_poisonSources, "game.field.StatList.poisonSources");
        RESOLVE_FIELD(f_sl_skill, "game.field.StatList.skill");
    RESOLVE_FIELD(f_sl_level, "game.field.StatList.level");
    RESOLVE_FIELD(f_sl_activeStates, "game.field.StatList.activeStates");

    RESOLVE_FIELD(f_unit_type, "game.field.Unit.type");
    RESOLVE_FIELD(f_unit_classId, "game.field.Unit.classId");
    RESOLVE_FIELD(f_unit_id, "game.field.Unit.id");
    RESOLVE_FIELD(f_unit_statList, "game.field.Unit.statList");
    RESOLVE_FIELD(f_unit_dataCtx, "game.field.Unit.dataCtx");
    RESOLVE_FIELD(f_unit_act, "game.field.Unit.act");
    RESOLVE_FIELD(f_unit_inventory, "game.field.Unit.inventory");
    RESOLVE_FIELD(f_unit_effects, "game.field.Unit.effects");
    RESOLVE_FIELD(f_unit_flags, "game.field.unit.flags");

    RESOLVE_FIELD(f_charstats_lifePerVit, "game.field.CharStatsRow.lifePerVit");
    RESOLVE_FIELD(f_charstats_staminaPerVit, "game.field.CharStatsRow.staminaPerVit");
    RESOLVE_FIELD(f_charstats_manaPerMagic, "game.field.CharStatsRow.manaPerMagic");

    RESOLVE_FIELD(f_skill_baseLevel, "game.field.Skill.baseLevel");
    RESOLVE_FIELD(f_skill_quantity, "game.field.Skill.quantity");
    RESOLVE_FIELD(f_skill_row, "game.field.Skill.row");
    RESOLVE_FIELD(f_skill_bonusLevel, "game.field.Skill.bonusLevel");
    RESOLVE_FIELD(f_skillrow_charClass, "game.field.SkillRow.charClass");
    RESOLVE_FIELD(f_skilldescrow_tab, "game.field.SkillDescRow.tab");
    RESOLVE_FIELD(f_skillrow_elemental, "game.field.SkillRow.elemental");
    RESOLVE_FIELD(f_skillrow_costMult, "game.field.SkillRow.costMult");
    RESOLVE_FIELD(f_skillrow_costAdd, "game.field.SkillRow.costAdd");
    RESOLVE_FIELD(f_skillrow_lvlMana, "game.field.SkillRow.lvlMana");
    RESOLVE_FIELD(f_skillrow_mana, "game.field.SkillRow.mana");
    RESOLVE_FIELD(f_skillrow_manaShift, "game.field.SkillRow.manaShift");
    RESOLVE_FIELD(f_skillrow_serverFunc, "game.field.SkillRow.serverFunc");
    RESOLVE_FIELD(f_skillrow_calcA, "game.field.SkillRow.calcA");
    RESOLVE_FIELD(f_skillrow_calcB, "game.field.SkillRow.calcB");
    RESOLVE_FIELD(f_skillrow_lifeFloor, "game.field.SkillRow.lifeFloor");

    RESOLVE_FIELD(f_dmg_flags, "game.field.DamageBlock.flags");
    RESOLVE_FIELD(f_dmg_physResist, "game.field.DamageBlock.physResist");
    RESOLVE_FIELD(f_dmg_floorFlag, "game.field.DamageBlock.floorFlag");
    RESOLVE_FIELD(f_dmg_stat_base, "game.field.DamageBlock.statBase");

    RESOLVE_FIELD(f_prop_param, "game.field.Property.param");
    RESOLVE_FIELD(f_prop_min, "game.field.Property.min");
    RESOLVE_FIELD(f_prop_max, "game.field.Property.max");

    RESOLVE_FIELD(f_tse_unit, "game.field.TimedStatEffect.unit");
    RESOLVE_FIELD(f_tse_source, "game.field.TimedStatEffect.source");
    RESOLVE_FIELD(f_tse_stateId, "game.field.TimedStatEffect.stateId");
    RESOLVE_FIELD(f_tse_skillId, "game.field.TimedStatEffect.skillId");
    RESOLVE_FIELD(f_tse_level, "game.field.TimedStatEffect.level");
    RESOLVE_FIELD(f_tse_duration, "game.field.TimedStatEffect.duration");
    RESOLVE_FIELD(f_tse_statCount, "game.field.TimedStatEffect.statCount");
    RESOLVE_FIELD(f_tse_stats, "game.field.TimedStatEffect.stats");

    RESOLVE_FIELD(f_game_dataCtx, "game.field.Game.dataCtx");
    RESOLVE_FIELD(f_game_frame, "game.field.Game.frame");
    RESOLVE_FIELD(f_itemsrow_levelReq, "game.field.ItemsRow.levelReq");
    RESOLVE_FIELD(f_itemsrow_noDurability, "game.field.ItemsRow.noDurability");
    RESOLVE_FIELD(f_itemsrow_durability, "game.field.ItemsRow.durability");
    RESOLVE_FIELD(f_itemsrow_maxStack, "game.field.ItemsRow.maxStack");
    RESOLVE_FIELD(f_itemsrow_minDamage, "game.field.ItemsRow.minDamage");
    RESOLVE_FIELD(f_itemsrow_maxDamage, "game.field.ItemsRow.maxDamage");
    RESOLVE_FIELD(f_itemsrow_twoHandMinDamage, "game.field.ItemsRow.twoHandMinDamage");
    RESOLVE_FIELD(f_itemsrow_twoHandMaxDamage, "game.field.ItemsRow.twoHandMaxDamage");
    RESOLVE_FIELD(f_itemsrow_missileMinDamage, "game.field.ItemsRow.missileMinDamage");
    RESOLVE_FIELD(f_itemsrow_missileMaxDamage, "game.field.ItemsRow.missileMaxDamage");
    RESOLVE_FIELD(f_itemsrow_itemType, "game.field.ItemsRow.itemType");
    RESOLVE_FIELD(f_itemtypesrow_value, "game.field.ItemTypesRow.value");
    RESOLVE_FIELD(f_itemtypesrow_repair, "game.field.ItemTypesRow.repair");

    RESOLVE_FIELD(f_unit_itemData, "game.field.Unit.itemData");
    RESOLVE_FIELD(f_idata_quality, "game.field.ItemData.quality");
    RESOLVE_FIELD(f_idata_flags, "game.field.ItemData.flags");
    RESOLVE_FIELD(f_idata_affixes, "game.field.ItemData.affixes");
    RESOLVE_FIELD(f_idata_autoAffix, "game.field.ItemData.autoAffix");
    RESOLVE_FIELD(f_idata_fileIndex, "game.field.ItemData.fileIndex");
    RESOLVE_FIELD(f_affixrow_levelReq, "game.field.AffixRow.levelReq");
    RESOLVE_FIELD(f_affixrow_classLevelReq, "game.field.AffixRow.classLevelReq");
    RESOLVE_FIELD(f_affixrow_charClass, "game.field.AffixRow.charClass");
    RESOLVE_FIELD(f_setrow_levelReq, "game.field.SetRow.levelReq");
    RESOLVE_FIELD(f_uniquerow_levelReq, "game.field.UniqueRow.levelReq");
    RESOLVE_FIELD(f_inventory_tag, "game.field.Inventory.tag");
    RESOLVE_FIELD(f_launch_dataCtx, "game.field.launch_params.data_ctx");

    RESOLVE_FIELD(f_monstats2row_componentCounts, "game.field.MonStats2Row.componentCounts");

    RESOLVE_FIELD(f_bs_buffer, "game.field.BitStream.buffer");
    RESOLVE_FIELD(f_bs_bitLen, "game.field.BitStream.bitLen");
    RESOLVE_FIELD(f_bs_byteCursor, "game.field.BitStream.byteCursor");
    RESOLVE_FIELD(f_bs_bitCursor, "game.field.BitStream.bitCursor");
    RESOLVE_FIELD(f_bs_error, "game.field.BitStream.error");

    RESOLVE_FIELD(f_statesrow_flags, "game.field.StatesRow.flags");
    RESOLVE_FIELD(f_statesrow_onStartCb, "game.field.StatesRow.onStartCallback");
    RESOLVE_FIELD(f_statesrow_onEndCb, "game.field.StatesRow.onEndCallback");
    RESOLVE_FIELD(f_statrenderout_done, "game.field.StatRenderOut.done");
    RESOLVE_FIELD(f_statrenderout_count, "game.field.StatRenderOut.count");
    RESOLVE_FIELD(f_dt_statOrder, "game.field.data_tables.stat_order");
    RESOLVE_FIELD(f_dt_statOrderCount, "game.field.data_tables.stat_order_count");
    RESOLVE_FIELD(f_monstats2row_flags, "game.field.MonStats2Row.flags");
    RESOLVE_FIELD(f_md_monStatsRow, "game.field.MonsterData.monStatsRow");
    RESOLVE_FIELD(f_monStats_regen, "game.field.MonStats.regen");
    RESOLVE_FIELD(f_unit_seed, "game.field.unit.seed");
    RESOLVE_FIELD(f_seed_lo, "game.field.seed_pair.lo");
    RESOLVE_FIELD(f_seed_hi, "game.field.seed_pair.hi");
    RESOLVE_FIELD(f_unit_flags2, "game.field.unit.flags2");
    RESOLVE_FIELD(f_unit_castId, "game.field.unit_cast_id");
    RESOLVE_FIELD(f_skillrow_flags, "game.field.SkillRow.flags");
    RESOLVE_FIELD(f_dmg_eventFlags, "game.field.DamageBlock.eventFlags");
    RESOLVE_FIELD(f_dt_itemStatCostCount, "game.field.data_tables.itemstatcost_count");
    RESOLVE_FIELD(f_dt_monStatsCount, "game.field.data_tables.monstats_count");
    RESOLVE_FIELD(f_dt_layerShiftWord, "game.field.data_tables.layer_shift_word");
    RESOLVE_FIELD(f_propertyrec_id, "game.field.StatPropertyRecord.id");
    RESOLVE_FIELD(f_propertyrec_match, "game.field.StatPropertyRecord.match");
    RESOLVE_FIELD(f_propertyrec_min, "game.field.StatPropertyRecord.min");
    RESOLVE_FIELD(f_propertyrec_max, "game.field.StatPropertyRecord.max");

    RESOLVE_CONST(c_UnitTypePlayer, "game.const.UnitTypePlayer");
    RESOLVE_CONST(c_UnitTypeMonster, "game.const.UnitTypeMonster");
    RESOLVE_CONST(c_UnitTypeObject, "game.const.UnitTypeObject");
    RESOLVE_CONST(c_UnitTypeMissile, "game.const.UnitTypeMissile");
    RESOLVE_CONST(c_UnitTypeItem, "game.const.UnitTypeItem");
    RESOLVE_CONST(c_UnitTypeMaxForStateSend, "game.const.UnitTypeMaxForStateSend");
    RESOLVE_CONST(c_InventoryTag, "game.const.InventoryTag");
    RESOLVE_CONST(c_ItemNotifyStackRefresh, "game.const.ItemNotifyStackRefresh");
    RESOLVE_CONST(c_DefaultLightColor, "game.const.DefaultLightColor");
    RESOLVE_CONST(c_ItemTypeWeapon, "game.const.ItemTypeWeapon");
    RESOLVE_CONST(c_ItemTypeThrowable, "game.const.ItemTypeThrowable");
    RESOLVE_CONST(c_StatListCreateCooldown, "game.const.StatListCreateCooldown");
    RESOLVE_CONST(c_StatListCreateMonsterSection, "game.const.StatListCreateMonsterSection");
    RESOLVE_CONST(c_StatesFlagNoSend, "game.const.states_flag_nosend");
    RESOLVE_CONST(c_StateBitsetMaxWords, "game.const.StateBitsetMaxWords");
    RESOLVE_CONST(c_StatListCreateTimed, "game.const.StatListCreateTimed");
    RESOLVE_CONST(c_MaxStackQuantity, "game.const.MaxStackQuantity");
    RESOLVE_CONST(c_CooldownFrameDivisor, "game.const.CooldownFrameDivisor");
    RESOLVE_CONST(c_AddSkillLine97, "game.const.AddSkillLine97");
    RESOLVE_CONST(c_RemoveSkillLine97, "game.const.RemoveSkillLine97");
    RESOLVE_CONST(c_WideStatSectionMaxBytes, "game.const.WideStatSectionMaxBytes");
    RESOLVE_CONST(c_WideStatSectionWriterMargin, "game.const.WideStatSectionWriterMargin");
    RESOLVE_CONST(c_StatListFlagMonsterSection, "game.const.StatListFlagMonsterSection");
    RESOLVE_CONST(c_MirroredBladesAltMode, "game.const.MirroredBladesAltMode");
    RESOLVE_CONST(c_ItemTypeSkipSkillPrice, "game.const.ItemTypeSkipSkillPrice");
    RESOLVE_CONST(c_CostWaiverFlag, "game.const.CostWaiverFlag");
    RESOLVE_CONST(c_ItemQualityMagic, "game.const.ItemQualityMagic");
    RESOLVE_CONST(c_ItemQualityRare, "game.const.ItemQualityRare");
    RESOLVE_CONST(c_ItemQualitySet, "game.const.ItemQualitySet");
    RESOLVE_CONST(c_ItemQualityUnique, "game.const.ItemQualityUnique");
    RESOLVE_CONST(c_ItemQualityCrafted, "game.const.ItemQualityCrafted");
    RESOLVE_CONST(c_PlayerClassCount, "game.const.PlayerClassCount");
    RESOLVE_CONST(c_UnitFlagPlayerClassMonster, "game.const.UnitFlagPlayerClassMonster");
    RESOLVE_CONST(c_EquippedBodyLocCount, "game.const.EquippedBodyLocCount");
    RESOLVE_CONST(c_RepairPriceKind, "game.const.RepairPriceKind");
    RESOLVE_CONST(c_EffectTypeImmediate, "game.const.EffectTypeImmediate");
    RESOLVE_CONST(c_CostWaiverSkillFunc, "game.const.CostWaiverSkillFunc");
    RESOLVE_CONST(c_StateLifeForMana, "game.const.StateLifeForMana");
    RESOLVE_CONST(c_SkillChargePending, "game.const.SkillChargePending");
    RESOLVE_CONST(c_CrushingBlowPlayerDivisor, "game.const.CrushingBlowPlayerDivisor");
    RESOLVE_CONST(c_CrushingBlowHireDivisor, "game.const.CrushingBlowHireDivisor");
    RESOLVE_CONST(c_CrushingBlowMonsterDivisor, "game.const.CrushingBlowMonsterDivisor");
    RESOLVE_CONST(c_WideStatSectionMaxBits, "game.const.WideStatSectionMaxBits");
    RESOLVE_CONST(c_WideStatSectionMaxRecords, "game.const.WideStatSectionMaxRecords");
    RESOLVE_CONST(c_MonsterSpawnPacketId, "game.const.MonsterSpawnPacketId");
    RESOLVE_CONST(c_MonsterSpawnMinLength, "game.const.MonsterSpawnMinLength");
    RESOLVE_CONST(c_MonsterSpawnMaxLength, "game.const.MonsterSpawnMaxLength");
    RESOLVE_CONST(c_MonsterSpawnClassOffset, "game.const.MonsterSpawnClassOffset");
    RESOLVE_CONST(c_MonsterSpawnClassWidth, "game.const.MonsterSpawnClassWidth");
    RESOLVE_CONST(c_MonsterSpawnLengthOffset, "game.const.MonsterSpawnLengthOffset");
    RESOLVE_CONST(c_MonsterSpawnHeaderStart, "game.const.MonsterSpawnHeaderStart");
    RESOLVE_CONST(c_MonsterStatKey, "game.const.MonsterStatKey");
    RESOLVE_CONST(c_DamageFlagMissile, "game.const.DamageFlagMissile");
    RESOLVE_CONST(c_DamageFlagCritical, "game.const.DamageFlagCritical");
    RESOLVE_CONST(c_IscFlagSigned, "game.const.isc_flag_signed");
    RESOLVE_CONST(c_IscFlagDamagerelated, "game.const.isc_flag_damagerelated");
    RESOLVE_CONST(c_IscFlagFMin, "game.const.isc_flag_fmin");
    RESOLVE_CONST(c_IscFlagFCallback, "game.const.isc_flag_fcallback");
    RESOLVE_CONST(c_IscFlagQueueChanged, "game.const.isc_flag_queue_changed");
    RESOLVE_CONST(c_IscFlagSendOther, "game.const.isc_flag_send_other");
    RESOLVE_CONST(c_IscFlagClientRefresh, "game.const.isc_flag_client_refresh");
    RESOLVE_CONST(c_IscDependentStride, "game.const.isc_dependent_stride");
    RESOLVE_CONST(c_IscDependentsMax, "game.const.isc_dependents_max");
    RESOLVE_CONST(c_IscOpInputStride, "game.const.isc_op_input_stride");
    RESOLVE_CONST(c_IscOpInputsMax, "game.const.isc_op_inputs_max");
    RESOLVE_CONST(c_IscOpInputOpBaseOffset, "game.const.isc_op_input_opBase_offset");
    RESOLVE_CONST(c_IscOpInputStatOffset, "game.const.isc_op_input_stat_offset");
    RESOLVE_CONST(c_IscOpInputOpOffset, "game.const.isc_op_input_op_offset");
    RESOLVE_CONST(c_IscOpInputParamOffset, "game.const.isc_op_input_param_offset");
    RESOLVE_CONST(c_LegacyItemVersionLimit, "game.const.LegacyItemVersionLimit");
    RESOLVE_CONST(c_ItemStatIdBits, "game.const.ItemStatIdBits");
    RESOLVE_CONST(c_ItemStatTerminator, "game.const.ItemStatTerminator");
    RESOLVE_CONST(c_BitStreamSize, "game.const.BitStreamSize");
    RESOLVE_CONST(c_StatRenderOutSize, "game.const.StatRenderOutSize");
    RESOLVE_CONST(c_StatRangeTableSize, "game.const.StatRangeTableSize");
    RESOLVE_CONST(c_StatPropertyRecordSize, "game.const.StatPropertyRecordSize");
    RESOLVE_CONST(c_ItemRepairClassFlag, "game.const.ItemRepairClassFlag");
    RESOLVE_CONST(c_ItemRepairExcludedFlag, "game.const.ItemRepairExcludedFlag");
    RESOLVE_CONST(c_ItemStackNotifyFlag, "game.const.ItemStackNotifyFlag");
    RESOLVE_CONST(c_SeedMultiplier, "game.const.seed_multiplier");
    RESOLVE_CONST(c_HitFlagOnAttackSkill, "game.const.HitFlagOnAttackSkill");
    RESOLVE_CONST(c_HitEventFlagGetHit, "game.const.HitEventFlagGetHit");
    RESOLVE_CONST(c_HitEventFlagKnockback, "game.const.HitEventFlagKnockback");
    RESOLVE_CONST(c_SkillFlagTargetCasts, "game.const.SkillFlagTargetCasts");
    RESOLVE_CONST(c_UnitFlagCastingEffect, "game.const.UnitFlagCastingEffect");
    RESOLVE_CONST(c_UnitFlagClientFrozen, "game.const.UnitFlagClientFrozen");
    RESOLVE_CONST(c_UnitFlagClientRefreshPending, "game.const.UnitFlagClientRefreshPending");
    RESOLVE_CONST(c_MonStats2FlagKnockbackLow, "game.const.MonStats2FlagKnockbackLow");
    RESOLVE_CONST(c_MonStats2FlagKnockbackHigh, "game.const.MonStats2FlagKnockbackHigh");

    /* Stat list flag bits (§2.3): game-owned, resolved from the registry. */
    RESOLVE_CONST(c_SlExtended, "game.const.StatListFlagExtended");
    RESOLVE_CONST(c_SlTracked, "game.const.StatListFlagTracked");
    RESOLVE_CONST(c_SlTrackedMarker, "game.const.StatListFlagTrackedMarker");
    RESOLVE_CONST(c_SlDisabledOrRemoved, "game.const.StatListFlagDisabledOrRemoved");
    RESOLVE_CONST(c_SlTimed, "game.const.StatListFlagTimed");
    RESOLVE_CONST(c_SlCallbackExpire, "game.const.StatListFlagCallbackExpire");
    RESOLVE_CONST(c_SlInactive, "game.const.StatListFlagInactive");
    RESOLVE_CONST(c_SlNeedsRecompute, "game.const.StatListFlagNeedsRecompute");
    RESOLVE_CONST(c_SlSkipDamageRelated, "game.const.StatListFlagSkipDamageRelated");
    RESOLVE_CONST(c_SlDeathKeep, "game.const.StatListFlagDeathKeep");
    RESOLVE_CONST(c_SlChargeHolder, "game.const.StatListFlagChargeHolder");
    RESOLVE_CONST(c_SlHasDamage, "game.const.StatListFlagHasDamage");
    RESOLVE_CONST(c_SlParentHasDamage, "game.const.StatListFlagParentHasDamage");

    RESOLVE_VAR(var_FreeSkillCost, "game.var.FreeSkillCost");
    RESOLVE_VAR(var_CurrentGame, "game.var.CurrentGame");
    RESOLVE_VAR(var_CurrentClient, "game.var.CurrentClient");
    RESOLVE_VAR(var_GameEffectTable, "game.var.EffectCallbackTable");

    ws::g_ws.has_monster_hp_regen =
        ol_cr_bindings_is_bound(b, "game.const.UnitTypeMonster", OL_CR_BIND_CONST) &&
        ol_cr_bindings_is_bound(b, "game.field.Unit.itemData", OL_CR_BIND_FIELD) &&
        ol_cr_bindings_is_bound(b, "game.field.MonsterData.monStatsRow", OL_CR_BIND_FIELD) &&
        ol_cr_bindings_is_bound(b, "game.field.MonStats.regen", OL_CR_BIND_FIELD) &&
        ol_cr_bindings_is_bound(b, "game.fn.MonsterCalcHpRegen", OL_CR_BIND_FN);

    ws::g_ws.coreSourceTag = "D2RLoader.WideStat";
}

/* Bindings without which no wide array can be located or grown safely. */
static const char* first_missing_layout_binding(const ol_cr_bindings_t* b) {
    static const struct { const char* name; ol_cr_binding_kind_t kind; } kRequired[] = {
        {"game.fn.default_allocator", OL_CR_BIND_FN},
        {"game.field.StatList.baseStats", OL_CR_BIND_FIELD},
        {"game.field.StatList.fullStats", OL_CR_BIND_FIELD},
        {"game.field.StatList.changedKeys", OL_CR_BIND_FIELD},
        {"game.field.StatList.poisonSources", OL_CR_BIND_FIELD},
        {"game.field.StatList.flags", OL_CR_BIND_FIELD},
        {"game.field.Unit.statList", OL_CR_BIND_FIELD},
        {"game.field.Unit.dataCtx", OL_CR_BIND_FIELD},
    };
    for (const auto& r : kRequired)
        if (!ol_cr_bindings_is_bound(b, r.name, r.kind)) return r.name;
    return nullptr;
}

struct RequiredBinding {
    const char* name;
    ol_cr_binding_kind_t kind;
};

static const char* first_missing(const ol_cr_bindings_t* b, std::initializer_list<RequiredBinding> required) {
    for (const auto& r : required)
        if (!ol_cr_bindings_is_bound(b, r.name, r.kind)) return r.name;
    return nullptr;
}

static void install_gates(const ol_cr_bindings_t* b) {
    gate_state(ws::Gate::CrushingBlow).blocker = first_missing(b, {
        {"game.const.UnitTypePlayer", OL_CR_BIND_CONST},
        {"game.const.UnitTypeMonster", OL_CR_BIND_CONST},
        {"game.const.CrushingBlowPlayerDivisor", OL_CR_BIND_CONST},
        {"game.const.CrushingBlowMonsterDivisor", OL_CR_BIND_CONST}});
    gate_state(ws::Gate::TimedStat).blocker = first_missing(b, {
        {"game.const.StatListCreateTimed", OL_CR_BIND_CONST}});
    gate_state(ws::Gate::StateSend).blocker = first_missing(b, {
        {"game.field.StatesRow.flags", OL_CR_BIND_FIELD},
        {"game.const.states_flag_nosend", OL_CR_BIND_CONST},
        {"game.const.StateBitsetMaxWords", OL_CR_BIND_CONST}});
}

/* Bindings the item stat line renderer (1341) needs on top of the layout. */
static const char* first_missing_render_binding(const ol_cr_bindings_t* b) {
    static const struct { const char* name; ol_cr_binding_kind_t kind; } kRequired[] = {
        {"game.fn.get_data_tables", OL_CR_BIND_FN},
        {"game.fn.ItemStatCostRow", OL_CR_BIND_FN},
        {"game.fn.ItemPropertyRangeCollect", OL_CR_BIND_FN},
        {"game.fn.LookupStringByName", OL_CR_BIND_FN},
        {"game.fn.StringAppendBounded", OL_CR_BIND_FN},
        {"game.fn.PropertyAssignsStat", OL_CR_BIND_FN},
        {"game.fn.PropertyFunction", OL_CR_BIND_FN},
        {"game.fn.FormatGroupedRangeLine", OL_CR_BIND_FN},
        {"game.fn.FormatStatPairLine", OL_CR_BIND_FN},
        {"game.fn.ScaleStatDisplayValue", OL_CR_BIND_FN},
        {"game.fn.StatGroupCheck", OL_CR_BIND_FN},
        {"game.fn.FormatStatLine", OL_CR_BIND_FN},
        {"game.field.StatRenderOut.count", OL_CR_BIND_FIELD},
        {"game.field.StatRenderOut.done", OL_CR_BIND_FIELD},
        {"game.field.data_tables.stat_order", OL_CR_BIND_FIELD},
        {"game.field.data_tables.stat_order_count", OL_CR_BIND_FIELD},
        {"game.field.data_tables.itemstatcost_count", OL_CR_BIND_FIELD},
        {"game.field.data_tables.layer_shift_word", OL_CR_BIND_FIELD},
        {"game.field.StatPropertyRecord.id", OL_CR_BIND_FIELD},
        {"game.field.StatPropertyRecord.match", OL_CR_BIND_FIELD},
        {"game.field.StatPropertyRecord.min", OL_CR_BIND_FIELD},
        {"game.field.StatPropertyRecord.max", OL_CR_BIND_FIELD},
        {"game.const.StatRenderOutSize", OL_CR_BIND_CONST},
        {"game.const.StatRangeTableSize", OL_CR_BIND_CONST},
        {"game.const.StatPropertyRecordSize", OL_CR_BIND_CONST},
        {"game.const.StatListFlagExtended", OL_CR_BIND_CONST},
    };
    for (const auto& r : kRequired)
        if (!ol_cr_bindings_is_bound(b, r.name, r.kind)) return r.name;
    return nullptr;
}

static void install_layout(const ol_cr_bindings_t* b) {
    ws::allocator_source() = reinterpret_cast<ws::AllocatorSource>(
        ol_cr_bindings_get_fn(b, "game.fn.default_allocator"));
    ws::g_ws.layoutBlocker = first_missing_layout_binding(b);
    ws::g_ws.renderBlocker = first_missing_render_binding(b);
    char line[256];
    if (ws::g_ws.renderBlocker) {
        std::snprintf(line, sizeof(line),
                      "Item stat lines are not drawn: %s is not bound.", ws::g_ws.renderBlocker);
        log_error_line(line);
    }
    if (g_unbound_field_count > 0 || g_unbound_fns > 0) {
        std::snprintf(line, sizeof(line),
                      "Wide stats: %d game fields and %d game functions are not bound. "
                      "Each one is logged when first used, and does nothing.",
                      static_cast<int>(g_unbound_field_count), g_unbound_fns);
        log_error_line(line);
    }
    if (!ws::g_ws.layoutBlocker) return;
    std::snprintf(line, sizeof(line),
                  "Wide stats are disabled: %s is not bound. Stat values will not be stored or read.",
                  ws::g_ws.layoutBlocker);
    log_error_line(line);
}

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings) {
    if (!exports || !bindings) return;
    resolve_bindings(bindings);
    install_layout(bindings);
    install_gates(bindings);
    ws::resolve_effect_blockers(bindings);
    ws_register_read(exports);
    ws_register_write(exports);
    ws_register_skills(exports);
    ws_register_effects(exports);
    ws_register_combat(exports);
    ws_register_charges(exports);
    ws_register_wire(exports);
}
