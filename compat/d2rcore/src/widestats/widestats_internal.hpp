/*
 * widestats_internal.hpp — Binding cache and helpers for the wide stat exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_WIDESTATS_INTERNAL_HPP
#define OPENLOADER_WIDESTATS_INTERNAL_HPP

#include "widestats_types.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <climits>
#include <cstring>
#include <type_traits>

namespace ws {

/* ── Unbound game fields ─────────────────────────────────────────────────
 * A field the bindings do not name gets an offset far below any real one:
 * the sentinel base plus its index in the unbound-name table. Nothing is
 * ever read or written through it. A read gives zero, a write lands in a
 * scratch value and is dropped, and the first touch of each name is logged
 * as an error. */
inline constexpr intptr_t kUnboundFieldBase = INTPTR_MIN;
inline constexpr intptr_t kUnboundFieldSlots = 4096;

inline bool field_unbound(intptr_t off) {
    return off < kUnboundFieldBase + kUnboundFieldSlots;
}

void note_unbound_field(intptr_t off);

template <typename T>
inline T& unbound_scratch() {
    thread_local T scratch{};
    scratch = T{};
    return scratch;
}

template <typename T>
inline T& fld(void* obj, intptr_t off) {
    if (field_unbound(off)) {
        note_unbound_field(off);
        return unbound_scratch<T>();
    }
    return *reinterpret_cast<T*>(reinterpret_cast<std::byte*>(obj) + static_cast<std::ptrdiff_t>(off));
}

template <typename T>
inline const T& cfld(const void* obj, intptr_t off) {
    if (field_unbound(off)) {
        note_unbound_field(off);
        return unbound_scratch<T>();
    }
    return *reinterpret_cast<const T*>(reinterpret_cast<const std::byte*>(obj) + static_cast<std::ptrdiff_t>(off));
}

/* The address of a field that is an array or an embedded block. Unbound,
 * it is null (logged once), so callers see an empty array instead of an
 * address built from the sentinel. */
template <typename T>
inline T* fld_ptr(void* obj, intptr_t off) {
    if (field_unbound(off)) {
        note_unbound_field(off);
        return nullptr;
    }
    return reinterpret_cast<T*>(reinterpret_cast<std::byte*>(obj) + static_cast<std::ptrdiff_t>(off));
}

template <typename T>
inline const T* cfld_ptr(const void* obj, intptr_t off) {
    if (field_unbound(off)) {
        note_unbound_field(off);
        return nullptr;
    }
    return reinterpret_cast<const T*>(reinterpret_cast<const std::byte*>(obj) + static_cast<std::ptrdiff_t>(off));
}

/* ── Unbound game functions ──────────────────────────────────────────────
 * A function the bindings do not name is replaced by a stub of the same
 * type that does nothing and returns a zero value. Each stub logs one
 * error, naming the function, the first time it is called. N tells the
 * stubs of identically typed functions apart. */
void report_unbound_call(const char* name, std::atomic<bool>& logged);

template <typename F, int N>
struct UnboundFn;

template <typename R, typename... A, int N>
struct UnboundFn<R (*)(A...), N> {
    static inline const char* name = nullptr;
    static inline std::atomic<bool> logged{false};
    static R call(A...) {
        report_unbound_call(name, logged);
        if constexpr (!std::is_void_v<R>) return R{};
    }
};

template <typename R, typename... A, int N>
struct UnboundFn<R (*)(A..., ...), N> {
    static inline const char* name = nullptr;
    static inline std::atomic<bool> logged{false};
    static R call(A..., ...) {
        report_unbound_call(name, logged);
        if constexpr (!std::is_void_v<R>) return R{};
    }
};

template <typename F, int N>
inline F unbound_fn(const char* name) {
    UnboundFn<F, N>::name = name;
    return &UnboundFn<F, N>::call;
}

// The game's stat-gain queue takes this by pointer.
struct StatGainRecord {
    void*    unit;
    uint32_t statId;
    int32_t  delta;
};

struct CooldownEntry {
    uint8_t bytes[16];
};
static_assert(sizeof(CooldownEntry) == 16);

struct CooldownVec {
    CooldownEntry* data;
    int64_t        count;
    int64_t        capacity;
};
static_assert(sizeof(CooldownVec) == 24);

struct WsBindings {
    /* ── game.fn ── */
    void*    (*fn_ItemStatCostRow)(uint8_t, uint32_t);
    void*    (*fn_StatesRow)(uint8_t, int32_t);
    void*    (*fn_SkillRow)(uint8_t, int32_t);
    void*    (*fn_SkillDescRow)(uint8_t, int32_t);
    void*    (*fn_ItemsRow)(uint8_t, int32_t);
    void*    (*fn_ItemTypesRow)(uint8_t, int32_t);
    void*    (*fn_CharStatsRow)(uint8_t, int32_t);
    void*    (*fn_UniqueRow)(uint8_t, int32_t);
    void*    (*fn_SetRow)(uint8_t, int32_t);
    void*    (*fn_AffixRow)(uint8_t, int32_t);
    int32_t  (*fn_MaxSkillLevel)(uint8_t, int32_t);
    int32_t  (*fn_MaxCharLevel)(uint8_t, int32_t);
    int32_t  (*fn_SkillReqLevel)(uint8_t, int32_t);
    int32_t  (*fn_SkillMaxLevel)(uint8_t, int32_t);
    int32_t  (*fn_SkillManaCost)(uint8_t, int32_t, int32_t);
    uint8_t  (*fn_BlockStatDecrease)(uint32_t, int32_t);
    int32_t  (*fn_TimeOfDay)(void*, int32_t*);
    int32_t  (*fn_TimeBasedStatValue)(uint32_t, int32_t, int32_t, uint32_t*, int32_t*, int32_t*);
    void*    (*fn_EventHub)();
    void     (*fn_StatGainPush)(void*, const StatGainRecord*);
    void*    (*fn_CreateStatList)(uint32_t, int32_t, int32_t, uint32_t);
    void     (*fn_FreeStatList)(uint8_t, void*);
    void*    (*fn_FindStateList)(void*, int32_t);
    void*    (*fn_FindStateListAlt)(void*, uint32_t);
    void*    (*fn_FindStateListFlagged)(void*, int32_t, uint32_t);
    void*    (*fn_FindModifierList)(void*, int32_t, uint32_t);
    int32_t  (*fn_StateUsesAltList)(uint8_t, int32_t);
    void     (*fn_SetStatListExpiry)(void*, int32_t);
    int32_t  (*fn_UnitHasState)(void*, int32_t);
    void     (*fn_SetUnitState)(void*, int32_t, int32_t);
    int32_t  (*fn_StatePersistsOnDeath)(void*, int32_t);
    int32_t  (*fn_UnitPendingRemoval)(void*, int32_t, int32_t);
    void*    (*fn_UnitUsedSkill)(void*);
    int32_t  (*fn_SkillId)(void*);
    int32_t  (*fn_SkillOwnerItemId)(void*);
    int32_t  (*fn_UnitPlayerClass)(void*);
    void*    (*fn_FindUnitSkill)(void*, int32_t, int32_t);
    void     (*fn_AddUnitSkill)(void*, int32_t, int32_t, int32_t, const char*, int32_t);
    void     (*fn_RemoveUnitSkill)(void*, int32_t, const char*, int32_t);
    int32_t  (*fn_ItemBodyLocation)(void*);
    int32_t  (*fn_IsWeapon)(void*);
    int32_t  (*fn_ItemMatchesType)(void*, int32_t);
    int32_t  (*fn_ItemTypeIs)(uint8_t, int32_t, int32_t);
    int32_t  (*fn_ItemLevel)(void*);
    void*    (*fn_ItemOwner)(void*, int32_t);
    int32_t  (*fn_ItemIsSelfRepairing)(void*);
    uint8_t  (*fn_PassiveWeaponMatch)(void*, int32_t, void*, void*, int32_t, int32_t);
    int32_t  (*fn_MonsterCalcHpRegen)(int32_t, int32_t);
    int32_t  (*fn_MonsterTypeIsA)(uint8_t, int32_t, int32_t);
    void*    (*fn_EquippedItemAt)(void*, int32_t);
    void*    (*fn_FindUnit)(uint32_t, int32_t);
    void*    (*fn_FindClientUnit)(uint32_t, int32_t);
    void*    (*fn_FindServerUnit)(void*, int32_t, uint32_t);
    void*    (*fn_UnitClient)(void*);
    void*    (*fn_UnitGame)(void*);
    uint32_t (*fn_LocalPlayerIndex)();
    void*    (*fn_PlayerByIndex)(uint32_t);
    void*    (*fn_LaunchParameters)();
    int32_t  (*fn_SendToClient)(void*, const void*, int32_t);
    void     (*fn_BitWriterInit)(void*, void*, int32_t);
    void     (*fn_BitWriterWrite)(void*, uint32_t, int32_t);
    int32_t  (*fn_BitWriterBitPos)(void*);
    int32_t  (*fn_BitWriterError)(void*);
    void     (*fn_BitReaderInit)(void*, const void*, int32_t);
    uint32_t (*fn_BitReaderRead)(void*, int32_t);
    int32_t  (*fn_BitReaderBitPos)(void*);
    int32_t  (*fn_BitReaderError)(void*);
    void     (*fn_ItemAppearanceChanged)(void*);
    void     (*fn_ItemNotify)(void*, int32_t, int32_t);
    void     (*fn_ClientSetLightRadius)(void*, int32_t);
    void*    (*fn_ClientUnitLight)(void*);
    void     (*fn_ClientSetLightColor)(void*, int32_t, int32_t);
    void     (*fn_ClientAlignmentChanged)(void*, int32_t, uint8_t);
    void     (*fn_ClientRefreshUnit)(void*);
    void     (*fn_ClientStateBegin)(void*, int32_t);
    void     (*fn_ClientStateEnd)(void*, int32_t);
    void     (*fn_SendStateOff)(void*, int32_t, uint32_t, int32_t);
    uint8_t  (*fn_MonsterStatGate)(void*, uint64_t);
    int32_t  (*fn_SetClientMonsterValue)(void*, int32_t);
    int32_t  (*fn_ConvertMonsterValue)(int32_t);
    void     (*fn_SetItemGrantedSkill)(void*, uint32_t, int32_t, int32_t, int32_t, int32_t);
    uint32_t* (*fn_AdvanceUnitSeed)(void*);
    uint32_t* (*fn_AdvanceItemSeed)(void*);
    void     (*fn_CombatTrace)(void*, void*, void*, const char*);
    int32_t  (*fn_EvalSkillCalc)(uint8_t bank, void* player, int32_t calc, uint32_t skillId, int32_t level);
    int32_t  (*fn_CostWaiverCheck)(void*, int32_t);
    void     (*fn_UiTextOut)(const char*);
    int32_t  (*fn_UiTextFilter)(void*, const char*);
    void     (*fn_Log)(const char*, int32_t, const char*, int32_t, const char*, ...);
    uint32_t (*fn_SkillFlags)(void*);
    int32_t  (*fn_StatListSkill)(void*);
    void     (*fn_RecalcUnitSkills)(void*);
    void     (*fn_RecalcSkillBonuses)(void*);
    void     (*fn_NotifyTimedStatExpiry)(void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t);
    int32_t  (*fn_DefaultTimedStatExpire)(void*, int32_t, void*);
    void     (*fn_SendSkillSync)(void*, void*, uint16_t, uint8_t, uint8_t);
    const char* (*fn_ItemStatCostNameLookup)(void*, int32_t, int32_t);
    int32_t  (*fn_StatesRowCount)(uint8_t);
    void*    (*fn_UnitHandItem)(void*, int32_t);
    void     (*fn_SetSkillFlags)(void*, uint32_t);
    void*    (*fn_InventoryFirstItem)(void*);
    void*    (*fn_InventoryNextItem)(void*);
    int32_t  (*fn_StackRefillContext)(void*);
    int32_t  (*fn_ItemRepairCost)(void*, void*, int32_t, void*, int32_t, int32_t);

    /* Effect callbacks (§2.6). */
    void*    (*fn_GetSkillRecord)(uint8_t, int32_t);
    void*    (*fn_MonStats2RowOfClass)(uint8_t, int32_t);
    int32_t  (*fn_MonsterHasTypeFlags)(void*, uint32_t);
    void     (*fn_CastSkillAtUnit)(void*, int32_t, int32_t, void*, int32_t);
    void     (*fn_CastSkillAtPos)(void*, int32_t, int32_t, uint32_t, uint32_t, int32_t);
    uint32_t (*fn_UnitPosX)(void*);
    uint32_t (*fn_UnitPosY)(void*);
    void     (*fn_ApplyItemHowl)(void*, void*, void*, int32_t, int32_t, int32_t);
    void     (*fn_ApplyItemStupidity)(void*, void*, void*, int32_t);

    /* Item stat line renderer (1341). */
    void*    (*fn_DataTables)(uint8_t);
    void     (*fn_StatRangeCollect)(void*, void*, void*, const void*, void*);
    const char* (*fn_LookupString)(const NameView*);
    uint64_t (*fn_StringAppend)(char*, uint64_t, const char*);
    uint8_t  (*fn_PropertyAssignsStat)(uint8_t, uint32_t, uint32_t);
    int32_t  (*fn_PropertyFunction)(uint8_t, uint32_t);
    int32_t  (*fn_FormatGroupedRange)(void*, uint32_t, char*, uint64_t, uint8_t);
    int32_t  (*fn_FormatStatPair)(void*, void*, uint32_t, uint32_t, int32_t, int32_t,
                                  char*, int32_t);
    int32_t  (*fn_ScaleDisplayValue)(void*, uint32_t, int32_t, void*, void*, uint8_t);
    int32_t  (*fn_StatGroupCheck)(void*, void*, uint32_t, int32_t, void*, int32_t*);
    uint8_t  (*fn_FormatStatLine)(void*, void*, int32_t, uint32_t, uint8_t, char*, int32_t);

    /* ── game.field (offsets) ── */
    intptr_t f_eventHub_statGain;
    intptr_t f_isc_flags;
    intptr_t f_isc_valShift;
    intptr_t f_isc_minAccr;
    intptr_t f_isc_keepZero;
    intptr_t f_isc_hasOpSource;
    intptr_t f_isc_hasOpInputs;
    intptr_t f_isc_recomputeOnChange;
    intptr_t f_isc_op;
    intptr_t f_isc_opStat;
    intptr_t f_isc_dependents;
    intptr_t f_isc_opInputs;
    intptr_t f_isc_priceMultiply;
    intptr_t f_isc_priceAdd;
    intptr_t f_isc_priceMode;
    intptr_t f_isc_itemEvent;
    intptr_t f_isc_saveBits;
    intptr_t f_isc_saveAdd;
    intptr_t f_isc_saveParamBits;
    intptr_t f_isc_sendBits;
    intptr_t f_isc_sendParamBits;

    intptr_t f_sl_flags;
    intptr_t f_sl_ownerType;
    intptr_t f_sl_ownerUnit;
    intptr_t f_sl_unit;
    intptr_t f_sl_parent;
    intptr_t f_sl_firstMod;
    intptr_t f_sl_secondModHead;
    intptr_t f_sl_next;
    intptr_t f_sl_prev;
    intptr_t f_sl_stateId;
    intptr_t f_sl_remainingTime;
    intptr_t f_sl_expireCb;
    intptr_t f_sl_removeCb;
    intptr_t f_sl_statChangeCb;
    intptr_t f_sl_statChangeCbCtx;
    intptr_t f_sl_baseStats;
    intptr_t f_sl_fullStats;
    intptr_t f_sl_changedKeys;
    intptr_t f_sl_poisonSources;
    intptr_t f_sl_skill;
    intptr_t f_sl_level;
    intptr_t f_sl_activeStates;

    intptr_t f_unit_type;
    intptr_t f_unit_classId;
    intptr_t f_unit_id;
    intptr_t f_unit_statList;
    intptr_t f_unit_dataCtx;
    intptr_t f_unit_act;
    intptr_t f_unit_inventory;
    intptr_t f_unit_effects;

    intptr_t f_charstats_lifePerVit;
    intptr_t f_charstats_staminaPerVit;
    intptr_t f_charstats_manaPerMagic;

    intptr_t f_skill_baseLevel;
    intptr_t f_skill_quantity;
    intptr_t f_skill_row;
    intptr_t f_skill_bonusLevel;

    intptr_t f_skillrow_charClass;
    intptr_t f_skilldescrow_tab;
    intptr_t f_skillrow_elemental;
    intptr_t f_skillrow_calcA;
    intptr_t f_skillrow_calcB;
    intptr_t f_skillrow_lifeFloor;
    intptr_t f_skillrow_lvlMana;
    intptr_t f_skillrow_mana;
    intptr_t f_skillrow_manaShift;
    intptr_t f_skillrow_serverFunc;
    intptr_t f_skillrow_costMult;
    intptr_t f_skillrow_costAdd;

    intptr_t f_dmg_flags;
    intptr_t f_dmg_copyPoisonSources;
    intptr_t f_dmg_blockOverride;
    intptr_t f_dmg_thorns;
    intptr_t f_dmg_lifeSteal;
    intptr_t f_dmg_knockback;
    intptr_t f_dmg_level;
    intptr_t f_dmg_minDmg;
    intptr_t f_dmg_maxDmg;
    intptr_t f_dmg_stat_base;

    intptr_t f_prop_param;
    intptr_t f_prop_min;
    intptr_t f_prop_max;

    intptr_t f_tse_unit;
    intptr_t f_tse_source;
    intptr_t f_tse_stateId;
    intptr_t f_tse_skillId;
    intptr_t f_tse_level;
    intptr_t f_tse_duration;
    intptr_t f_tse_statId;
    intptr_t f_tse_statValue;
    intptr_t f_tse_expireCb;

    intptr_t f_game_dataCtx;
    intptr_t f_game_frame;

    intptr_t f_itemsrow_levelReq;
    intptr_t f_itemsrow_noDurability;
    intptr_t f_itemsrow_durability;
    intptr_t f_itemsrow_maxStack;
    intptr_t f_itemsrow_minDamage;
    intptr_t f_itemsrow_maxDamage;
    intptr_t f_itemsrow_twoHandMinDamage;
    intptr_t f_itemsrow_twoHandMaxDamage;
    intptr_t f_itemsrow_missileMinDamage;
    intptr_t f_itemsrow_missileMaxDamage;

    intptr_t f_itemsrow_itemType;
    intptr_t f_itemtypesrow_value;
    intptr_t f_itemtypesrow_repair;

    intptr_t f_unit_itemData;
    intptr_t f_unit_flags;
    intptr_t f_idata_quality;
    intptr_t f_idata_flags;
    intptr_t f_idata_affixes;
    intptr_t f_idata_autoAffix;
    intptr_t f_idata_fileIndex;
    intptr_t f_affixrow_levelReq;
    intptr_t f_affixrow_classLevelReq;
    intptr_t f_affixrow_charClass;
    intptr_t f_setrow_levelReq;
    intptr_t f_uniquerow_levelReq;
    intptr_t f_inventory_tag;
    intptr_t f_launch_dataCtx;

    intptr_t f_bs_buffer;
    intptr_t f_bs_bitLen;
    intptr_t f_bs_byteCursor;
    intptr_t f_bs_bitCursor;
    intptr_t f_bs_error;


    intptr_t f_statesrow_flags;

    intptr_t f_statrenderout_done;
    intptr_t f_statrenderout_count;
    intptr_t f_dt_statOrder;
    intptr_t f_dt_statOrderCount;
    intptr_t f_dt_itemStatCostCount;
    intptr_t f_dt_itemStatCostNames;
    intptr_t f_dt_monStatsCount;
    intptr_t f_dt_layerShiftWord;
    intptr_t f_dt_chargeLayerMask;
    intptr_t f_propertyrec_id;
    intptr_t f_propertyrec_match;
    intptr_t f_propertyrec_min;
    intptr_t f_propertyrec_max;

    intptr_t f_monstats2row_componentCounts;
    intptr_t f_monstats2row_flags;
    intptr_t f_md_monStatsRow;
    intptr_t f_monStats_regen;

    intptr_t f_unit_seed;
    intptr_t f_seed_lo;
    intptr_t f_seed_hi;
    intptr_t f_unit_flags2;
    intptr_t f_unit_castId;
    intptr_t f_skillrow_flags;
    intptr_t f_dmg_eventFlags;

    /* ── game.const ── */
    int32_t  c_UnitTypePlayer;
    int32_t  c_UnitTypeMonster;
    int32_t  c_UnitTypeObject;
    int32_t  c_UnitTypeMissile;
    int32_t  c_UnitTypeItem;
    int32_t  c_UnitTypeMaxForStateSend;
    int32_t  c_InventoryTag;
    int32_t  c_ItemNotifyStackRefresh;
    int32_t  c_DefaultLightColor;
    int32_t  c_ItemTypeWeapon;
    int32_t  c_ItemTypeThrowable;
    uint32_t c_StatListCreateCooldown;
    uint32_t c_StatListCreateMonsterSection;
    uint8_t  c_StatesFlagNoSend;
    int32_t  c_StateBitsetMaxWords;
    uint32_t c_StatListCreateTimed;
    int32_t  c_MaxStackQuantity;
    uint64_t c_MonsterStatKey;
    int32_t  c_CooldownFrameDivisor;
    uint32_t c_DamageFlagMissile;
    uint32_t c_DamageFlagCritical;
    uint32_t c_IscFlagSigned;
    uint32_t c_IscFlagDamagerelated;
    uint32_t c_IscFlagFMin;
    uint32_t c_IscFlagFCallback;
    uint32_t c_IscFlagQueueChanged;
    uint32_t c_IscFlagSendOther;
    uint32_t c_IscFlagClientRefresh;
    int32_t  c_IscDependentStride;
    int32_t  c_IscDependentsMax;
    int32_t  c_IscOpInputStride;
    int32_t  c_IscOpInputsMax;
    int32_t  c_IscOpInputOpBaseOffset;
    int32_t  c_IscOpInputStatOffset;
    int32_t  c_IscOpInputOpOffset;
    int32_t  c_IscOpInputParamOffset;
    int32_t  c_AddSkillLine97;
    int32_t  c_RemoveSkillLine97;
    int32_t  c_WideStatSectionMaxBytes;
    int32_t  c_WideStatSectionWriterMargin;
    uint32_t c_StatListFlagMonsterSection;
    int32_t  c_MirroredBladesAltMode;
    int32_t  c_ItemTypeSkipSkillPrice;
    int32_t  c_CostWaiverFlag;
    int32_t  c_ItemQualityMagic;
    int32_t  c_ItemQualityRare;
    int32_t  c_ItemQualitySet;
    int32_t  c_ItemQualityUnique;
    int32_t  c_ItemQualityCrafted;
    int32_t  c_PlayerClassCount;
    uint32_t c_UnitFlagPlayerClassMonster;
    int32_t  c_EquippedBodyLocCount;
    int32_t  c_RepairPriceKind;
    int32_t  c_EffectTypeImmediate;
    int32_t  c_CostWaiverSkillFunc;
    int32_t  c_StateLifeForMana;
    uint32_t c_SkillChargePending;
    int32_t  c_CrushingBlowPlayerDivisor;
    int32_t  c_CrushingBlowHireDivisor;
    int32_t  c_CrushingBlowMonsterDivisor;
    int32_t  c_LegacyItemVersionLimit;
    int32_t  c_ItemStatIdBits;
    int32_t  c_ItemStatTerminator;
    int32_t  c_WideStatSectionMaxBits;
    int32_t  c_WideStatSectionMaxRecords;
    int32_t  c_MonsterSpawnPacketId;
    int32_t  c_MonsterSpawnMinLength;
    int32_t  c_MonsterSpawnMaxLength;
    int32_t  c_MonsterSpawnClassOffset;
    int32_t  c_MonsterSpawnClassWidth;
    int32_t  c_MonsterSpawnLengthOffset;
    int32_t  c_MonsterSpawnHeaderStart;
    int32_t  c_BitStreamSize;
    int32_t  c_StatRenderOutSize;
    int32_t  c_StatRangeTableSize;
    int32_t  c_StatPropertyRecordSize;
    uint32_t c_ItemRepairClassFlag;
    uint32_t c_ItemRepairExcludedFlag;
    uint32_t c_ItemStackNotifyFlag;
    uint32_t c_SeedMultiplier;
    uint32_t c_HitFlagOnAttackSkill;
    uint32_t c_HitEventFlagGetHit;
    uint32_t c_HitEventFlagKnockback;
    uint32_t c_SkillFlagTargetCasts;
    uint32_t c_UnitFlagCastingEffect;
    uint32_t c_UnitFlagClientFrozen;
    uint32_t c_UnitFlagClientRefreshPending;
    uint32_t c_MonStats2FlagKnockbackLow;
    uint32_t c_MonStats2FlagKnockbackHigh;

    uint32_t c_SlExtended;
    uint32_t c_SlTracked;
    uint32_t c_SlTrackedMarker;
    uint32_t c_SlDisabledOrRemoved;
    uint32_t c_SlTimed;
    uint32_t c_SlCallbackExpire;
    uint32_t c_SlInactive;
    uint32_t c_SlNeedsRecompute;
    uint32_t c_SlSkipDamageRelated;
    uint32_t c_SlDeathKeep;
    uint32_t c_SlChargeHolder;
    uint32_t c_SlHasDamage;
    uint32_t c_SlParentHasDamage;

    /* ── game.var (pointers) ── */
    int32_t*     var_FreeSkillCost;
    void**       var_CurrentGame;
    void* const* var_GameEffectTable;
    void*        var_UiTextFilterObj;
    CooldownVec* var_CooldownReportVec;

    /* ── D2RLoader state ── */
    const char* coreSourceTag;
    int32_t  debugLevel;

    /* First required layout binding that is missing, or null. While it is
     * set, no wide array is read from or written into a game stat list. */
    const char* layoutBlocker;
    /* First binding the item stat line renderer (1341) needs that is
     * missing, or null. While it is set the renderer draws nothing. */
    const char* renderBlocker;
    void (*logError)(const char*);

    /* First binding each wide effect callback needs that is missing, or
     * null. While one is set, that callback does nothing and returns 0. */
    struct EffectBlockers {
        const char* skillOnEvent;
        const char* knockback;
        const char* howl;
        const char* stupidity;
    } effectBlockers;

    char ringBuf[128][1024];
    int32_t ringPos;

    void* crushingBlowCb;
    bool has_monster_hp_regen;
};

extern WsBindings g_ws;

using EffectCallbackFn = int32_t (*)(void* game, int32_t event, void* unit, void* target, void* hit,
                                     uint64_t ownerParam, int32_t a, int32_t b, ParamBlock* params);

/* The compat effect-callback table (§2.6); null for index 0, an index above 0x28 and nothing else. */
EffectCallbackFn effect_callback(int32_t index);
void resolve_effect_blockers(const ol_cr_bindings_t* bindings);

/* Stat list flag bits (§2.3) are game-owned: every bit value is resolved
 * from the seam registry (game.const.StatListFlag*) into g_ws.c_Sl*. */

/* ── Helpers ── */

inline void* sl_parent(void* list) { return fld<void*>(list, g_ws.f_sl_parent); }
/* While the layout is blocked, the list flags and the unit's list and data
 * context read as empty and are never written, whether or not their own
 * offsets are bound. */
inline uint32_t sl_flags(void* list) {
    if (g_ws.layoutBlocker) return 0;
    return fld<uint32_t>(list, g_ws.f_sl_flags);
}
inline void sl_set_flags(void* list, uint32_t f) {
    if (g_ws.layoutBlocker) return;
    fld<uint32_t>(list, g_ws.f_sl_flags) = f;
}
inline uint32_t sl_ownerType(void* list) { return fld<uint32_t>(list, g_ws.f_sl_ownerType); }
inline void* sl_ownerUnit(void* list) { return fld<void*>(list, g_ws.f_sl_ownerUnit); }
inline void* sl_unit(void* list) { return fld<void*>(list, g_ws.f_sl_unit); }
/* The wide arrays inside a stat list. With a layout binding missing, the
 * offsets mean nothing, so every caller gets an empty scratch array of the
 * right type instead: reads find nothing and writes are dropped. The
 * scratch keeps its block between uses, so a write that grows it does not
 * leak, and a reference taken earlier never dangles. */
template <typename T>
inline T& wide_field(void* list, intptr_t off) {
    if (g_ws.layoutBlocker) {
        thread_local T scratch{};
        scratch.clear();
        return scratch;
    }
    return fld<T>(list, off);
}
inline WideVec& sl_base(void* list) { return wide_field<WideVec>(list, g_ws.f_sl_baseStats); }
inline WideVec& sl_full(void* list) { return wide_field<WideVec>(list, g_ws.f_sl_fullStats); }
inline KeySet& sl_changed(void* list) { return wide_field<KeySet>(list, g_ws.f_sl_changedKeys); }
inline PoisonSources& sl_poison(void* list) { return wide_field<PoisonSources>(list, g_ws.f_sl_poisonSources); }
inline void*& sl_firstMod(void* list) { return fld<void*>(list, g_ws.f_sl_firstMod); }
inline void*& sl_secondMod(void* list) { return fld<void*>(list, g_ws.f_sl_secondModHead); }
inline void*& sl_next(void* list) { return fld<void*>(list, g_ws.f_sl_next); }
inline void*& sl_prev(void* list) { return fld<void*>(list, g_ws.f_sl_prev); }
inline int32_t sl_stateId(void* list) { return fld<int32_t>(list, g_ws.f_sl_stateId); }
inline float& sl_remainTime(void* list) { return fld<float>(list, g_ws.f_sl_remainingTime); }

inline EffectRecord*& unit_effects(void* u) { return fld<EffectRecord*>(u, g_ws.f_unit_effects); }
/* False while the layout is blocked or the unit's effect list head is unbound (logged once). */
inline bool effects_ready() {
    if (g_ws.layoutBlocker) return false;
    if (field_unbound(g_ws.f_unit_effects)) {
        note_unbound_field(g_ws.f_unit_effects);
        return false;
    }
    return true;
}
/* Unlinks an effect record from the unit's list and frees it. */
void release_effect(void* unit, EffectRecord* rec);

/* Features whose constants must all be bound; a closed gate logs once and its calls return 0. */
enum class Gate { CrushingBlow, TimedStat, StateSend };
bool gate_closed(Gate gate);

inline int32_t unit_type(void* u) { return fld<int32_t>(u, g_ws.f_unit_type); }
inline int32_t unit_classId(void* u) { return fld<int32_t>(u, g_ws.f_unit_classId); }
inline uint32_t unit_id(void* u) { return fld<uint32_t>(u, g_ws.f_unit_id); }
inline bool unit_has_flag2(const void* unit, uint32_t mask) {
    return mask != 0 && (cfld<uint32_t>(unit, g_ws.f_unit_flags2) & mask) != 0;
}
inline void unit_set_flag2(void* unit, uint32_t mask) {
    if (mask != 0) fld<uint32_t>(unit, g_ws.f_unit_flags2) |= mask;
}

/* An effect record keeps its source unit as {type, id}, or {6, -1} for none. */
inline ParamBlock source_param_block(void* srcUnit) {
    if (!srcUnit) return default_param_block();
    return {unit_type(srcUnit), static_cast<int32_t>(unit_id(srcUnit))};
}
inline void* unit_statList(void* u) {
    if (g_ws.layoutBlocker) return nullptr;
    return fld<void*>(u, g_ws.f_unit_statList);
}
inline void* unit_inventory(void* u) { return fld<void*>(u, g_ws.f_unit_inventory); }
inline uint8_t unit_dataCtx(void* u) {
    if (g_ws.layoutBlocker) return 0;
    return fld<uint8_t>(u, g_ws.f_unit_dataCtx);
}
inline int32_t table_row_count(uint8_t dc, intptr_t countField) {
    const void* tables = g_ws.fn_DataTables(dc);
    if (!tables) return 0;
    const uint64_t n = cfld<uint64_t>(tables, countField);
    return n > static_cast<uint64_t>(INT32_MAX) ? INT32_MAX : static_cast<int32_t>(n);
}
inline int32_t isc_row_count(uint8_t dc) { return table_row_count(dc, g_ws.f_dt_itemStatCostCount); }
inline const char* isc_stat_name(uint8_t dc, uint32_t statId) {
    const void* tables = g_ws.fn_DataTables(dc);
    if (!tables) return nullptr;
    void* nameTable = cfld<void*>(tables, g_ws.f_dt_itemStatCostNames);
    if (!nameTable) return nullptr;
    return g_ws.fn_ItemStatCostNameLookup(nameTable, static_cast<int32_t>(statId), 0);
}
// A signed byte in the game's row; negative means no class.
inline int32_t skillrow_charClass(const void* row) { return cfld<int8_t>(row, g_ws.f_skillrow_charClass); }

inline bool is_extended(void* list) { return (sl_flags(list) & g_ws.c_SlExtended) != 0; }

/* ── ItemStatCost row (typed reads): bits test the flags word, an unbound field reads 0, an unbound array reads empty ── */
inline bool isc_flag(const void* row, uint32_t bit) {
    return (cfld<uint32_t>(row, g_ws.f_isc_flags) & bit) != 0;
}
inline uint8_t isc_u8(const void* row, intptr_t off) { return cfld<uint8_t>(row, off); }
inline uint16_t isc_u16(const void* row, intptr_t off) { return cfld<uint16_t>(row, off); }

// The game image keeps "Signed" as a flags bit, not the field the spec names.
inline bool is_signed_stat(const void* row) { return isc_flag(row, g_ws.c_IscFlagSigned); }
inline bool is_damage_related(const void* row) { return isc_flag(row, g_ws.c_IscFlagDamagerelated); }
inline bool isc_fmin(const void* row) { return isc_flag(row, g_ws.c_IscFlagFMin); }
inline bool isc_fcallback(const void* row) { return isc_flag(row, g_ws.c_IscFlagFCallback); }
inline bool isc_queue_changed(const void* row) { return isc_flag(row, g_ws.c_IscFlagQueueChanged); }
inline bool isc_send_other(const void* row) { return isc_flag(row, g_ws.c_IscFlagSendOther); }
inline bool isc_client_refresh(const void* row) { return isc_flag(row, g_ws.c_IscFlagClientRefresh); }

inline bool isc_keep_zero(const void* row) { return isc_u8(row, g_ws.f_isc_keepZero) != 0; }
inline bool isc_has_op_source(const void* row) { return isc_u8(row, g_ws.f_isc_hasOpSource) != 0; }
inline bool isc_has_op_inputs(const void* row) { return isc_u8(row, g_ws.f_isc_hasOpInputs) != 0; }
inline bool isc_recompute_on_change(const void* row) { return isc_u8(row, g_ws.f_isc_recomputeOnChange) != 0; }
inline uint8_t isc_op(const void* row) { return isc_u8(row, g_ws.f_isc_op); }

inline constexpr int32_t kIscOpStatCount = 3;
// The "no stat" marker of opStat, dependents and the opInputs words.
inline constexpr uint16_t kIscNoStat = 0xffff;

// opStat[i] for i in [0, 3); kIscNoStat past the end or when unbound.
inline uint16_t isc_op_stat(const void* row, int32_t i) {
    if (i < 0 || i >= kIscOpStatCount) return kIscNoStat;
    const uint16_t* base = cfld_ptr<uint16_t>(row, g_ws.f_isc_opStat);
    return base ? base[i] : kIscNoStat;
}

// dependents[j]; kIscNoStat past the count or when unbound.
inline uint16_t isc_dependent(const void* row, int32_t j) {
    if (j < 0 || j >= g_ws.c_IscDependentsMax) return kIscNoStat;
    const uint8_t* base = cfld_ptr<uint8_t>(row, g_ws.f_isc_dependents);
    if (!base) return kIscNoStat;
    uint16_t v;
    std::memcpy(&v, base + static_cast<intptr_t>(j) * g_ws.c_IscDependentStride, sizeof(v));
    return v;
}

// One record of opInputs; op == 0 ends the list.
struct OpInput {
    uint16_t opBase;
    uint16_t stat;
    uint8_t  op;
    uint8_t  param;
};

// opInputs[i]; {kIscNoStat, kIscNoStat, 0, 0} past the count or when unbound.
inline OpInput isc_op_input(const void* row, int32_t i) {
    OpInput r{kIscNoStat, kIscNoStat, 0, 0};
    if (i < 0 || i >= g_ws.c_IscOpInputsMax) return r;
    const uint8_t* base = cfld_ptr<uint8_t>(row, g_ws.f_isc_opInputs);
    if (!base) return r;
    const uint8_t* rec = base + static_cast<intptr_t>(i) * g_ws.c_IscOpInputStride;
    std::memcpy(&r.opBase, rec + g_ws.c_IscOpInputOpBaseOffset, sizeof(r.opBase));
    std::memcpy(&r.stat, rec + g_ws.c_IscOpInputStatOffset, sizeof(r.stat));
    r.op = rec[g_ws.c_IscOpInputOpOffset];
    r.param = rec[g_ws.c_IscOpInputParamOffset];
    return r;
}

int32_t base_read(void* list, uint32_t s, uint32_t l);
int32_t eff_read(void* list, uint32_t s, uint32_t l);
int32_t apply_fmin(void* list, uint32_t s, int32_t value, uint8_t dataCtx);
// apply_fmin for a row already in hand; `list` is the list the value was read from.
int32_t fmin_adjust(const void* row, void* list, int32_t value);
int32_t read_with_fmin(void* list, uint32_t s, uint32_t l, uint8_t dataCtx, bool useEff);

bool list_set(uint8_t dataCtx, void* list, uint32_t s, uint32_t l,
              int32_t value, void* source);
bool unit_set(void* unit, uint32_t s, uint32_t l, int32_t value);
void unit_add(void* unit, uint32_t s, uint32_t l, int32_t delta);
void attach_list(void* list, void* parent, void* unit, bool active, uint8_t dataCtx);
void detach_list(uint8_t dataCtx, void* list);

void write_full_entry(void* list, uint32_t s, uint32_t l, int32_t value,
                      void* row, void* source, uint8_t dataCtx);
enum class EntryScope { All, DamageOnly, NonDamageOnly };
void propagate_delta(void* list, uint64_t key, int32_t delta, void* source,
                     void* poisonFrom, uint8_t dataCtx);
void propagate_entries(void* list, void* parent, int32_t sign,
                       uint8_t dataCtx, EntryScope scope);

/* ── Op engine (widestats_ops_*.cpp) ── */
struct OpCtx {
    uint8_t dataCtx;
};

// A list's data context is its owner unit's when it has one, else the caller's.
inline uint8_t list_dc(const OpCtx& ctx, void* list) {
    void* owner = sl_ownerUnit(list);
    return owner ? unit_dataCtx(owner) : ctx.dataCtx;
}

// Own base + enabled modifiers' effective values + op-input terms for one key.
int32_t op_aggregate(const OpCtx& ctx, void* list, uint64_t key);
// Aggregate, apply the row's op to its targets, write the full entry, walk dependents; returns the aggregate.
int32_t op_recompute(const OpCtx& ctx, void* list, uint64_t key, void* row, void* source);
// Recomputes every full key of an extended list flagged for it whose row has recompute-on-change.
void op_recompute_pass(const OpCtx& ctx, void* list);
// op 1/11/13 form: the input `sv` is a percentage of `base`.
int32_t add_percent(int32_t v, int32_t sv, int32_t base, uint32_t stat);
// op 3/5/7 form: `p` is a percentage of `base`.
int32_t add_percent_of(int32_t v, int32_t p, int32_t base, uint32_t stat);

/* ── Bit cursor over a game BitReader/BitWriter (§10 "Bit cursors") ──
 * The stream object is game-owned; its byte pointer, bit length, byte/bit
 * cursors and error flag are reached through game.field.BitStream.*
 * bindings. The game advances the byte pointer together with byteCursor, so
 * it points at the byte under the cursor and the stream starts at
 * pointer − byteCursor. Bits are least-significant-first. */
struct BitCur {
    uint8_t* buf;
    int32_t  bitLen;
    int32_t  pos;
    bool     err;
};

inline BitCur bitcur_load(void* s) {
    BitCur c{};
    uint8_t* cur = fld<uint8_t*>(s, g_ws.f_bs_buffer);
    const int32_t byteCur = fld<int32_t>(s, g_ws.f_bs_byteCursor);
    c.buf = cur ? cur - byteCur : nullptr;
    c.bitLen = fld<int32_t>(s, g_ws.f_bs_bitLen);
    c.pos = byteCur * 8 + fld<int32_t>(s, g_ws.f_bs_bitCursor);
    c.err = fld<int32_t>(s, g_ws.f_bs_error) != 0;
    return c;
}

inline void bitcur_commit(void* s, const BitCur& c) {
    fld<int32_t>(s, g_ws.f_bs_byteCursor) = c.pos / 8;
    fld<int32_t>(s, g_ws.f_bs_bitCursor) = c.pos % 8;
    if (c.buf) fld<uint8_t*>(s, g_ws.f_bs_buffer) = c.buf + c.pos / 8;
}

inline uint32_t bitcur_read(BitCur& c, int32_t bits) {
    if (c.err || !c.buf || c.pos < 0 || c.bitLen < 0 || bits < 0 || bits > 32 ||
        bits > c.bitLen - c.pos) {
        c.err = true;
        return 0;
    }
    uint32_t v = 0;
    for (int32_t i = 0; i < bits; ++i) {
        int32_t p = c.pos + i;
        if (c.buf[p / 8] & (1u << (p % 8))) v |= (1u << i);
    }
    c.pos += bits;
    return v;
}

inline void bitcur_write(BitCur& c, uint32_t v, int32_t bits) {
    if (c.err || !c.buf || c.pos < 0 || c.bitLen < 0 || bits < 0 || bits > 32 ||
        bits > c.bitLen - c.pos) {
        c.err = true;
        return;
    }
    for (int32_t i = 0; i < bits; ++i) {
        int32_t p = c.pos + i;
        uint8_t m = static_cast<uint8_t>(1u << (p % 8));
        if (v & (1u << i)) c.buf[p / 8] = static_cast<uint8_t>(c.buf[p / 8] | m);
        else c.buf[p / 8] = static_cast<uint8_t>(c.buf[p / 8] & ~m);
    }
    c.pos += bits;
}

/* ── Charge split (§9 shared rules) ── */
inline bool charge_split(uint8_t dc, int32_t* outShift, int32_t* outMask) {
    const void* tables = g_ws.fn_DataTables(dc);
    if (!tables) return false;
    int32_t shift = static_cast<int32_t>(cfld<uint32_t>(tables, g_ws.f_dt_layerShiftWord));
    if (shift < 1 || shift > 8) return false;
    int32_t mask = !field_unbound(g_ws.f_dt_chargeLayerMask)
        ? static_cast<int32_t>(cfld<uint32_t>(tables, g_ws.f_dt_chargeLayerMask))
        : ((1 << shift) - 1);
    if (mask != ((1 << shift) - 1)) return false;
    if (outShift) *outShift = shift;
    if (outMask) *outMask = mask;
    return true;
}

/* Cross-file helpers. */
bool set_item_charges(void* item, uint32_t skillId, uint32_t level, int32_t current);
int32_t send_item_stat(void* client, void* item, uint8_t flag, uint32_t statId,
                       int32_t value, uint32_t layer);
bool item_uses_durability(void* item);
int32_t mastery_scan(void* u, void* item, uint32_t statId, bool throwing,
                     int32_t* outMatched);

inline int64_t saturate32(int64_t v) {
    if (v > INT32_MAX) return INT32_MAX;
    if (v < INT32_MIN) return INT32_MIN;
    return v;
}

inline bool is_poison_stat(uint32_t s) {
    return s == 57 || s == 58 || s == 59 || s == 326;
}

inline bool stat_in_6_11(uint32_t s) {
    return s >= 6 && s <= 11;
}

inline bool stat_blocked_from_changed(uint32_t s) {
    return s == 6 || s == 8 || s == 10 || s == 13 || s == 14;
}

/* ── Item stat line renderer (1341) ── */
struct StatRenderRequest {
    uint8_t     dataCtx;
    char*       text;
    int32_t     capacity;
    void*       unit;
    void*       statList;
    bool        lineMode;
    int32_t*    emitted;
    const void* props;
    void*       out;
    bool        bullet;
};

void render_item_stat_list(const StatRenderRequest& req);

} // namespace ws

#endif
