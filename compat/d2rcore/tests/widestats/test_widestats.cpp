/*
 * test_widestats.cpp — Synthetic test vectors for group 04 (widestats).
 *
 * Every vector of docs/specs/d2rcore-compat/widestats.md is exercised
 * against the registered exports through a synthetic binding registry.
 * All game constants, field offsets and flag bits below are synthetic
 * test values supplied to the seam; none is a game value.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "widestats_types.hpp"
#include "widestats_internal.hpp"
#include "ws_fake_game.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_item_read.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ol::cr::saves {
void ol_cr_register_saves(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);
}

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings);

namespace {

using namespace ws;
using namespace wsfake;

/* Synthetic game-owned bit values for the effect callbacks (supplied through the seam). */
constexpr uint32_t kSeedMultiplier = 0x6ac690c5;
constexpr uint32_t kHitOnAttack = 0x100;
constexpr uint32_t kHitGetHit = 0x10;
constexpr uint32_t kHitKnockback = 0x2;
constexpr uint32_t kSkillTargetCasts = 0x8000;
constexpr uint32_t kUnitCasting = 0x400;
constexpr uint32_t kUnitClientFrozen = 0x1000;
constexpr uint32_t kUnitClientRefreshPending = 0x2000;
constexpr uint32_t kKnockbackLowFlag = 0x40;
constexpr uint32_t kKnockbackHighFlag = 0x80;

/* ── Fake object layouts ─────────────────────────────────────────────── */

struct FakeItemData {
    int32_t  quality;
    uint32_t flags;
    int32_t  affixes[6];
    int32_t  autoAffix;
    int32_t  fileIndex;
};

struct FakeAffixRow { uint8_t levelReq; uint8_t classLevelReq; uint8_t charClass; };
struct FakeLevelRow { int16_t levelReq; uint16_t pad; };
struct FakeInventory { int32_t tag; };
struct FakeClient { uint8_t dataCtx; };
struct FakeRenderOut { uint8_t head[8]; uint8_t done; uint8_t tail[3]; };

struct FakeSkill {
    int32_t  baseLevel;
    int32_t  quantity;
    void*    row;
    int32_t  bonusLevel = 0;
};

struct FakeSkillDescRow {
    int8_t pad[2];
    int8_t tab;
};

struct FakeSkillRow {
    int8_t  charClass;
    uint8_t elemental;
    int32_t costMult;
    int32_t costAdd;
    int16_t lvlMana;
    int16_t mana;
    uint8_t manaShift;
    int16_t serverFunc;
    int32_t calcA[2];
    int32_t calcB;
    int32_t lifeFloor;
    uint32_t flags = 0;
};

struct FakeItemsRow {
    uint8_t levelReq;
    uint8_t noDurability;
    uint8_t durability;
    int32_t maxStack;
    int16_t itemType;
    uint8_t minDamage;
    uint8_t maxDamage;
    uint8_t twoHandMinDamage;
    uint8_t twoHandMaxDamage;
    uint8_t missileMinDamage;
    uint8_t missileMaxDamage;
};

struct FakeItemTypesRow { uint8_t value; uint8_t repair; };

struct FakeStatesRow {
    uint8_t flags;
};

struct FakeClassMonRow { int32_t head; uint32_t flags; uint8_t componentCounts[16]; };
struct FakeDataTables {
    uint32_t layerShift;
    uint32_t layerMask;
    uint64_t iscCount = 512;
    uint64_t monStatsCount = 100;
    void*    itemStatCostNames = nullptr;
};
struct FakeLaunchParams { uint8_t pad[7]; uint8_t dataCtx; };
struct FakeHit { uint32_t flags; uint32_t eventFlags; };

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
    int32_t statBase[16];
};

struct FakeTimedStatEffect {
    void*   unit;
    void*   source;
    int32_t stateId;
    int32_t skillId;
    int32_t level;
    int32_t duration;
    int32_t statId;
    int32_t statValue;
    void*   expireCallback;
};

struct FakeBitStream {
    uint8_t* buffer;
    int32_t  bitLen;
    int32_t  byteCursor;
    int32_t  bitCursor;
    int32_t  error;
};

/* ── Global test state ───────────────────────────────────────────────── */

FakeStatesRow g_states_rows[256];
int32_t g_block_decrease_map[512];
int32_t g_block_decrease_owner;
bool g_stat_gain_called;
void* g_stat_gain_queue;
void* g_stat_gain_unit;
uint32_t g_stat_gain_stat;
int32_t g_stat_gain_delta;
std::vector<FakeStatList*> g_created_lists;
std::vector<std::string> g_ui_lines;
bool g_ui_filter_accept;
int32_t g_ui_filter_obj;
void* g_ui_filter_last_obj;
const char* g_isc_names[512];
int32_t g_free_skill_cost;
void* g_current_client;
int32_t g_send_to_client_called;
int32_t g_send_state_off_called;
int32_t g_last_state_off_id;
int32_t g_states_row_count = 256;
std::vector<uint8_t> g_last_sent_packet;
int32_t g_appearance_changed;
void* g_appearance_last_arg;
int32_t g_item_notify_called;
int32_t g_light_radius_value;
int32_t g_light_color_r, g_light_color_g;
int32_t g_remove_skill_called;
int32_t g_add_skill_called;
int32_t g_skill_sync_called;
int32_t g_set_state_id;
int32_t g_set_state_on;
bool g_recalc_skills_called;
bool g_recalc_bonuses_called;
int32_t g_state_begin_called;
int32_t g_client_refresh_called;
int32_t g_state_end_called;
std::map<int32_t, void*> g_state_lists;
void* g_find_flagged_result;
void* g_find_modifier_result;
ws::CooldownVec g_cooldown_vec{};
int32_t g_stack_refill_result;
void* g_stack_refill_last_arg;
int32_t g_effect_cb_called;
int32_t g_timed_notify_called;
std::map<int32_t, FakeSkillRow*> g_skill_rows;
FakeSkillDescRow g_skill_desc;
int32_t g_unit_player_class;
int32_t g_skill_id;
void* g_used_skill;
int32_t g_owner_item_id;
uint32_t g_skill_flags;
int64_t g_set_skill_flags;
std::vector<int32_t> g_states_on;
int32_t g_max_skill_level;
int32_t g_skill_mana_cost;
FakeItemsRow* g_items_row;
FakeItemTypesRow* g_item_types_row;
std::map<int32_t, FakeAffixRow*> g_affix_rows;
std::vector<int32_t> g_montype_layers;
std::vector<std::pair<void*, int32_t>> g_item_match;
std::vector<std::pair<int32_t, int32_t>> g_type_is;
std::vector<int32_t> g_passive_types;
void* g_hand_items[2];
void* g_find_unit;
void* g_find_client_unit;
void* g_find_server_unit;
void* g_unit_game;
uint32_t g_local_player_index;
void* g_local_player;
FakeLaunchParams g_launch_params;
bool g_launch_params_present;
void* g_item_owner;
std::map<int32_t, void*> g_equipped;
std::vector<void*> g_freed_lists;
uint32_t g_create_flags;
int32_t g_create_frame;
std::vector<uint64_t> g_visits;
std::vector<void*> g_visit_targets;
int32_t g_release_called;
int32_t g_set_expiry_value;
struct RepairCostCall {
    void* unit;
    void* item;
    int32_t arg;
    void* cbCtx;
    int32_t mode;
    int32_t kind;
};
std::vector<RepairCostCall> g_repair_cost_calls;

struct GameEffectCall {
    int32_t index;
    void* game;
    int32_t event;
    void* unit;
    void* target;
    void* hit;
    int32_t ownerParam;
    int32_t a, b;
    ParamBlock* params;
    ParamBlock paramsCopy;
};
std::vector<GameEffectCall> g_game_effect_calls;

template <int32_t N>
int32_t game_effect_entry(void* game, int32_t event, void* unit, void* target, void* hit,
                          int32_t ownerParam, int32_t a, int32_t b, ParamBlock* params) {
    g_game_effect_calls.push_back(
        {N, game, event, unit, target, hit, ownerParam, a, b, params, params ? *params : ParamBlock{0, 0}});
    return 1000 + N;
}

void* g_game_effect_table[41];

struct CastCall {
    bool atPos;
    void* caster;
    int32_t skillId, level;
    void* target;
    uint32_t x, y;
    int32_t flag;
    uint32_t flags2Seen;
};
std::vector<CastCall> g_cast_calls;
struct EffectApplyCall {
    void* game; void* unit; void* target;
    int32_t a, b, c;
    int32_t castIdSeen;
};
std::vector<EffectApplyCall> g_howl_calls, g_stupidity_calls;
FakeClassMonRow g_class_row;
bool g_class_row_present;
struct FakeMonsterData { void* monStatsRow; };
struct FakeMonStatsRow { int32_t pad; int32_t regen; };
int32_t g_regen_calc_calls;
int32_t g_regen_last_max_hp;
int32_t g_regen_last_regen;
std::vector<std::pair<uint8_t, int32_t>> g_class_row_lookups;
std::vector<uint32_t> g_type_flag_queries;
int32_t g_type_flags_result;
FakeDataTables g_data_tables;

template <std::size_t... I>
void fill_game_effect_table(std::index_sequence<I...>) {
    ((g_game_effect_table[I] =
          I == 0 ? nullptr : reinterpret_cast<void*>(&game_effect_entry<static_cast<int32_t>(I)>)), ...);
}
int32_t g_log_calls;
int32_t g_granted_args[6];
int32_t g_granted_calls;
std::vector<WideEntry> g_snapshot_src;
int32_t g_snapshot_ok;
int32_t g_pending_removal;
int32_t g_persist_on_death;
uint32_t g_seed_pair[2];
int32_t g_last_skill_req_id;
std::map<int32_t, int32_t> g_skill_req_levels;
FakeClient g_client{};
ol::cr::SaveCtx g_read_ctx;

void reset_test_state() {
    wsfake::reset();
    std::memset(g_states_rows, 0, sizeof(g_states_rows));
    std::memset(g_block_decrease_map, 0, sizeof(g_block_decrease_map));
    g_block_decrease_owner = -1;
    g_stat_gain_called = false;
    g_stat_gain_queue = nullptr;
    g_stat_gain_unit = nullptr;
    g_stat_gain_stat = 0;
    g_stat_gain_delta = 0;
    for (auto* l : g_created_lists) delete l;
    g_created_lists.clear();
    g_ui_lines.clear();
    g_ui_filter_accept = true;
    g_ui_filter_last_obj = nullptr;
    std::memset(g_isc_names, 0, sizeof(g_isc_names));
    g_free_skill_cost = 0;
    g_current_client = nullptr;
    g_send_to_client_called = 0;
    g_send_state_off_called = 0;
    g_last_state_off_id = -1;
    g_states_row_count = 256;
    g_last_sent_packet.clear();
    g_appearance_changed = 0;
    g_appearance_last_arg = nullptr;
    g_item_notify_called = 0;
    g_light_radius_value = 0;
    g_light_color_r = g_light_color_g = -1;
    g_remove_skill_called = 0;
    g_add_skill_called = 0;
    g_skill_sync_called = 0;
    g_set_state_id = -1;
    g_set_state_on = -1;
    g_recalc_skills_called = false;
    g_recalc_bonuses_called = false;
    g_state_begin_called = 0;
    g_client_refresh_called = 0;
    g_state_end_called = 0;
    g_state_lists.clear();
    g_find_flagged_result = nullptr;
    g_find_modifier_result = nullptr;
    ws::release_storage(g_cooldown_vec.data, g_cooldown_vec.count, g_cooldown_vec.capacity);
    g_stack_refill_result = 0;
    g_stack_refill_last_arg = nullptr;
    g_effect_cb_called = 0;
    g_timed_notify_called = 0;
    g_skill_rows.clear();
    g_skill_desc = {};
    g_unit_player_class = 8;
    g_skill_id = 0;
    g_used_skill = nullptr;
    g_owner_item_id = -1;
    g_skill_flags = 0;
    g_set_skill_flags = -1;
    g_states_on.clear();
    g_max_skill_level = 99;
    g_skill_mana_cost = 0;
    g_items_row = nullptr;
    g_item_types_row = nullptr;
    g_affix_rows.clear();
    g_montype_layers.clear();
    g_item_match.clear();
    g_type_is.clear();
    g_passive_types.clear();
    g_hand_items[0] = g_hand_items[1] = nullptr;
    g_find_unit = nullptr;
    g_find_client_unit = nullptr;
    g_find_server_unit = nullptr;
    g_unit_game = nullptr;
    g_local_player_index = 0;
    g_local_player = nullptr;
    g_launch_params = {};
    g_launch_params_present = false;
    g_item_owner = nullptr;
    g_equipped.clear();
    g_freed_lists.clear();
    g_create_flags = 0;
    g_create_frame = -1;
    g_visits.clear();
    g_visit_targets.clear();
    g_release_called = 0;
    g_set_expiry_value = -1;
    g_game_effect_calls.clear();
    g_cast_calls.clear();
    g_howl_calls.clear();
    g_stupidity_calls.clear();
    g_class_row = {};
    g_class_row_present = false;
    g_regen_calc_calls = 0;
    g_regen_last_max_hp = 0;
    g_regen_last_regen = 0;
    g_class_row_lookups.clear();
    g_type_flag_queries.clear();
    g_type_flags_result = 0;
    g_data_tables = {6, 63, 512, 100, g_isc_names};
    g_repair_cost_calls.clear();
    g_log_calls = 0;
    std::memset(g_granted_args, 0, sizeof(g_granted_args));
    g_granted_calls = 0;
    g_snapshot_src.clear();
    g_snapshot_ok = 1;
    g_pending_removal = 0;
    g_persist_on_death = 0;
    g_seed_pair[0] = 0;
    g_seed_pair[1] = 42;
    g_last_skill_req_id = -1;
    g_skill_req_levels.clear();
    g_read_ctx = {};
    ws::g_ws.debugLevel = 0;
    ol::cr::tl_item_read = {};
    ol::cr::tl_read_context = nullptr;
}

bool contains(const std::vector<int32_t>& v, int32_t x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

/* Minimal LSB-first reader used to check encoded packets. */
struct TBits {
    const uint8_t* d;
    int32_t pos;
    uint32_t read(int32_t n) {
        uint32_t v = 0;
        for (int32_t i = 0; i < n; ++i, ++pos)
            if (d[pos / 8] & (1u << (pos % 8))) v |= 1u << i;
        return v;
    }
    uint32_t varuint() {
        if (read(1) == 0) return read(8);
        if (read(1) == 0) return read(16);
        return read(32);
    }
};

struct TWriter {
    uint8_t* d;
    int32_t pos;
    void write(uint32_t v, int32_t n) {
        for (int32_t i = 0; i < n; ++i, ++pos) {
            if (v & (1u << i)) d[pos / 8] = static_cast<uint8_t>(d[pos / 8] | (1u << (pos % 8)));
            else d[pos / 8] = static_cast<uint8_t>(d[pos / 8] & ~(1u << (pos % 8)));
        }
    }
};

/* ── Stub binding functions ──────────────────────────────────────────── */

int32_t stub_StatesRowCount(uint8_t) { return g_states_row_count; }
uint8_t stub_BlockStatDecrease(uint32_t s, int32_t ownerType) {
    g_block_decrease_owner = ownerType;
    return s < 512 ? static_cast<uint8_t>(g_block_decrease_map[s]) : 0;
}
struct FakeEventHub {
    uint8_t before[0x28];
    uint8_t statGain[0x20];
};
FakeEventHub g_event_hub;
void* stub_EventHub() { return &g_event_hub; }
void stub_StatGainPush(void* queue, const ws::StatGainRecord* gain) {
    g_stat_gain_called = true;
    g_stat_gain_queue = queue;
    g_stat_gain_unit = gain->unit;
    g_stat_gain_stat = gain->statId;
    g_stat_gain_delta = gain->delta;
}
void* stub_FindStateList(void*, int32_t st) {
    auto it = g_state_lists.find(st);
    return it == g_state_lists.end() ? nullptr : it->second;
}
void* stub_FindStateListAlt(void*, uint32_t) { return nullptr; }
void* stub_FindStateListFlagged(void*, int32_t, uint32_t) { return g_find_flagged_result; }
void* stub_FindModifierList(void*, int32_t, uint32_t) { return g_find_modifier_result; }
int32_t stub_StateUsesAltList(uint8_t, int32_t) { return 0; }
void stub_SetStatListExpiry(void*, int32_t e) { g_set_expiry_value = e; }
int32_t stub_UnitHasState(void*, int32_t s) { return contains(g_states_on, s) ? 1 : 0; }
void stub_SetUnitState(void*, int32_t s, int32_t on) { g_set_state_id = s; g_set_state_on = on; }
int32_t stub_StatePersistsOnDeath(void*, int32_t) { return g_persist_on_death; }
int32_t stub_UnitPendingRemoval(void*, int32_t, int32_t) { return g_pending_removal; }
void* stub_UnitUsedSkill(void*) { return g_used_skill; }
int32_t stub_SkillId(void*) { return g_skill_id; }
int32_t stub_SkillOwnerItemId(void*) { return g_owner_item_id; }
void* stub_FindUnitSkill(void*, int32_t, int32_t) { return nullptr; }
void stub_AddUnitSkill(void*, int32_t, int32_t, int32_t, const char*, int32_t) { ++g_add_skill_called; }
void stub_RemoveUnitSkill(void*, int32_t, const char*, int32_t) { ++g_remove_skill_called; }
int32_t g_montype_wanted = -1;
int32_t stub_MonsterTypeIsA(uint8_t, int32_t layer, int32_t wanted) {
    return wanted == g_montype_wanted && contains(g_montype_layers, layer) ? 1 : 0;
}
int32_t stub_IsWeapon(void*) { return 1; }
int32_t stub_ItemMatchesType(void* item, int32_t t) {
    for (auto& p : g_item_match) if (p.first == item && p.second == t) return 1;
    return 0;
}
int32_t stub_ItemTypeIs(uint8_t, int32_t t, int32_t parent) {
    for (auto& p : g_type_is) if (p.first == t && p.second == parent) return 1;
    return 0;
}
int32_t stub_ItemLevel(void*) { return 50; }
void* stub_ItemOwner(void*, int32_t) { return g_item_owner; }
int32_t g_item_body_loc = 99;
int32_t stub_ItemBodyLocation(void*) { return g_item_body_loc; }
void* stub_EquippedItemAt(void*, int32_t loc) {
    auto it = g_equipped.find(loc);
    return it == g_equipped.end() ? nullptr : it->second;
}
void* stub_FindUnit(uint32_t, int32_t) { return g_find_unit; }
void* stub_FindClientUnit(uint32_t, int32_t) { return g_find_client_unit; }
void* stub_FindServerUnit(void*, int32_t, uint32_t) { return g_find_server_unit; }
void* stub_UnitClient(void*) { return g_current_client; }
void* stub_UnitGame(void*) { return g_unit_game; }
uint32_t stub_LocalPlayerIndex() { return g_local_player_index; }
void* stub_PlayerByIndex(uint32_t i) { return i == g_local_player_index ? g_local_player : nullptr; }
void* stub_LaunchParameters() { return g_launch_params_present ? &g_launch_params : nullptr; }
int32_t stub_SendToClient(void*, const void* data, int32_t len) {
    g_send_to_client_called++;
    if (data && len > 0)
        g_last_sent_packet.assign(static_cast<const uint8_t*>(data),
                                  static_cast<const uint8_t*>(data) + len);
    return len;
}
void stub_ItemAppearanceChanged(void* u) {
    g_appearance_last_arg = u;
    ++g_appearance_changed;
}
void stub_ItemNotify(void*, int32_t, int32_t) { ++g_item_notify_called; }
void stub_ClientSetLightRadius(void*, int32_t v) { g_light_radius_value = v; }
int32_t g_light_object;
void* stub_ClientUnitLight(void*) { return &g_light_object; }
void stub_ClientSetLightColor(void*, int32_t r, int32_t g) { g_light_color_r = r; g_light_color_g = g; }
void stub_ClientAlignmentChanged(void*, int32_t, uint8_t) {}
void stub_ClientRefreshUnit(void*) { ++g_client_refresh_called; }
void stub_ClientStateBegin(void*, int32_t) { ++g_state_begin_called; }
void stub_ClientStateEnd(void*, int32_t) { ++g_state_end_called; }
void stub_SendStateOff(void*, int32_t, uint32_t, int32_t stateId) {
    g_send_state_off_called++;
    g_last_state_off_id = stateId;
}
uint8_t stub_MonsterStatGate(void*, uint64_t) { return 1; }
int32_t stub_SetClientMonsterValue(void*, int32_t) { return 0; }
int32_t stub_ConvertMonsterValue(int32_t v) { return v; }
void stub_SetItemGrantedSkill(void*, uint32_t id, int32_t sk, int32_t lv, int32_t ch, int32_t rm) {
    ++g_granted_calls;
    g_granted_args[0] = static_cast<int32_t>(id);
    g_granted_args[1] = sk;
    g_granted_args[2] = lv;
    g_granted_args[3] = ch;
    g_granted_args[4] = rm;
}
int32_t stub_MaxSkillLevel(uint8_t, int32_t) { return g_max_skill_level; }
int32_t stub_MaxCharLevel(uint8_t, int32_t) { return 99; }
int32_t stub_SkillReqLevel(uint8_t, int32_t skillId) {
    g_last_skill_req_id = skillId;
    auto it = g_skill_req_levels.find(skillId);
    return it == g_skill_req_levels.end() ? 1 : it->second;
}
int32_t stub_SkillMaxLevel(uint8_t, int32_t) { return 20; }
int32_t stub_SkillManaCost(uint8_t, int32_t, int32_t) { return g_skill_mana_cost; }
void* stub_StatesRow(uint8_t, int32_t s) { return (s < 0 || s >= 256) ? nullptr : &g_states_rows[s]; }
void* stub_SkillRow(uint8_t, int32_t id) {
    auto it = g_skill_rows.find(id);
    return it == g_skill_rows.end() ? nullptr : it->second;
}
void* stub_GetDataTables(uint8_t) { return &g_data_tables; }
int32_t stub_MonsterCalcHpRegen(int32_t maxHp, int32_t regen) {
    ++g_regen_calc_calls;
    g_regen_last_max_hp = maxHp;
    g_regen_last_regen = regen;
    return (maxHp >> 8) * regen;
}
void* stub_MonStats2RowOfClass(uint8_t ctx, int32_t classId) {
    g_class_row_lookups.emplace_back(ctx, classId);
    return g_class_row_present ? &g_class_row : nullptr;
}
int32_t stub_MonsterHasTypeFlags(void*, uint32_t flags) {
    g_type_flag_queries.push_back(flags);
    return g_type_flags_result;
}
void stub_CastSkillAtUnit(void* caster, int32_t skillId, int32_t level, void* target, int32_t flag) {
    g_cast_calls.push_back({false, caster, skillId, level, target, 0, 0, flag,
                            static_cast<FakeUnit*>(caster)->flags2});
}
void stub_CastSkillAtPos(void* caster, int32_t skillId, int32_t level, uint32_t x, uint32_t y,
                         int32_t flag) {
    g_cast_calls.push_back({true, caster, skillId, level, nullptr, x, y, flag,
                            static_cast<FakeUnit*>(caster)->flags2});
}
uint32_t stub_UnitPosX(void*) { return 111; }
uint32_t stub_UnitPosY(void*) { return 222; }
void stub_ApplyItemHowl(void* game, void* unit, void* target, int32_t a, int32_t b, int32_t c) {
    g_howl_calls.push_back({game, unit, target, a, b, c, 0});
}
void stub_ApplyItemStupidity(void* game, void* unit, void* target, int32_t arg) {
    g_stupidity_calls.push_back({game, unit, target, arg, 0, 0, static_cast<FakeUnit*>(unit)->castId});
}
void* stub_ItemsRow(uint8_t, int32_t) { return g_items_row; }
void* stub_ItemTypesRow(uint8_t, int32_t) { return g_item_types_row; }
void* stub_CreateStatList(uint32_t fl, int32_t frame, int32_t ownerType, uint32_t) {
    auto* sl = new FakeStatList(fl, static_cast<uint32_t>(ownerType), nullptr);
    sl->remainingTime = static_cast<float>(frame);
    g_create_flags = fl;
    g_create_frame = frame;
    g_created_lists.push_back(sl);
    return sl;
}
void stub_FreeStatList(uint8_t, void* l) { g_freed_lists.push_back(l); }
void stub_UiTextOut(const char* s) { g_ui_lines.emplace_back(s ? s : ""); }
int32_t stub_UiTextFilter(void* obj, const char*) {
    g_ui_filter_last_obj = obj;
    return g_ui_filter_accept ? 1 : 0;
}
void stub_Log(const char*, int32_t, const char*, int32_t, const char*, ...) { ++g_log_calls; }
int32_t stub_DefaultTimedStatExpire(void*, int32_t, void*) { return 1; }
const char* stub_ItemStatCostNameLookup(void* table, int32_t statId, int32_t) {
    if (!table || statId < 0 || statId >= 512) return nullptr;
    return static_cast<const char* const*>(table)[statId];
}
uint32_t stub_SkillFlags(void*) { return g_skill_flags; }
void stub_SetSkillFlags(void*, uint32_t f) { g_set_skill_flags = f; }
int32_t stub_StatListSkill(void*) { return -1; }
void stub_RecalcUnitSkills(void*) { g_recalc_skills_called = true; }
void stub_RecalcSkillBonuses(void*) { g_recalc_bonuses_called = true; }
void stub_NotifyTimedStatExpiry(void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t) {
    g_timed_notify_called++;
}
void stub_SendSkillSync(void*, void*, uint16_t, uint8_t, uint8_t) { ++g_skill_sync_called; }
uint8_t stub_PassiveWeaponMatch(void*, int32_t, void*, void*, int32_t, int32_t t) {
    return contains(g_passive_types, t) ? 1 : 0;
}
void* stub_UnitHandItem(void* inv, int32_t bodyLoc) {
    if (!inv) return nullptr;
    if (bodyLoc == 4) return g_hand_items[0];
    if (bodyLoc == 5) return g_hand_items[1];
    return nullptr;
}
int32_t stub_ItemIsSelfRepairing(void*) { return 0; }
int32_t stub_CollectStatSnapshot(uint8_t, uint64_t, int32_t, int32_t, void* tmp) {
    auto* v = static_cast<WideVec*>(tmp);
    for (auto& e : g_snapshot_src) v->insert_at(v->count) = e;
    return g_snapshot_ok;
}
uint32_t* stub_AdvanceUnitSeed(void*) { return g_seed_pair; }
uint32_t* stub_AdvanceItemSeed(void*) { return g_seed_pair; }
void stub_CombatTrace(void*, void*, void*, const char*) {}
int32_t stub_EvalSkillCalc(uint8_t, void*, int32_t, uint32_t, int32_t) { return 0; }
int32_t stub_CostWaiverCheck(void*, int32_t) { return 0; }
void* stub_SkillDescRow(uint8_t, int32_t) { return &g_skill_desc; }
int32_t stub_UnitPlayerClass(void*) { return g_unit_player_class; }
FakeLevelRow g_set_row{0, 0}, g_unique_row{0, 0};
void* stub_UniqueRow(uint8_t, int32_t) { return &g_unique_row; }
void* stub_SetRow(uint8_t, int32_t) { return &g_set_row; }
void* stub_AffixRow(uint8_t, int32_t id) {
    auto it = g_affix_rows.find(id);
    return it == g_affix_rows.end() ? nullptr : it->second;
}
void* stub_InventoryFirstItem(void*) { return nullptr; }
void* stub_InventoryNextItem(void*) { return nullptr; }
int32_t stub_StackRefillContext(void* item) {
    g_stack_refill_last_arg = item;
    return g_stack_refill_result;
}
int32_t stub_ItemRepairCost(void* u, void* item, int32_t arg, void* cbCtx, int32_t mode,
                            int32_t kind) {
    g_repair_cost_calls.push_back({u, item, arg, cbCtx, mode, kind});
    return kind == 1 ? 25 : -1000;
}

/* ── Binding setup ───────────────────────────────────────────────────── */

#define REG_FN(b, name, fn) \
    (b).set_fn(name, reinterpret_cast<void(*)(void)>(fn))
#define FIELD(b, name, T, m) (b).set_field(name, static_cast<intptr_t>(offsetof(T, m)))

void setup_bindings(ol::cr::Bindings& b) {
    fill_game_effect_table(std::make_index_sequence<41>{});
    wsfake::register_core_bindings(b);
    REG_FN(b, "game.fn.StatesRowCount", stub_StatesRowCount);
    REG_FN(b, "game.fn.BlockStatDecrease", stub_BlockStatDecrease);
    REG_FN(b, "game.fn.EventHub", stub_EventHub);
    b.set_field("game.field.EventHub.statGain",
                static_cast<intptr_t>(offsetof(FakeEventHub, statGain)));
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
    REG_FN(b, "game.fn.client_local_player_index", stub_LocalPlayerIndex);
    REG_FN(b, "game.fn.client_player_by_index", stub_PlayerByIndex);
    REG_FN(b, "game.fn.get_launch_parameters", stub_LaunchParameters);
    REG_FN(b, "game.fn.get_data_tables", stub_GetDataTables);
    REG_FN(b, "game.fn.send_to_client", stub_SendToClient);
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
    REG_FN(b, "game.fn.StatesRow", stub_StatesRow);
    REG_FN(b, "game.fn.SkillRow", stub_SkillRow);
    REG_FN(b, "game.fn.ItemsRow", stub_ItemsRow);
    REG_FN(b, "game.fn.ItemTypesRow", stub_ItemTypesRow);
    REG_FN(b, "game.fn.CreateStatList", stub_CreateStatList);
    REG_FN(b, "game.fn.FreeStatList", stub_FreeStatList);
    REG_FN(b, "game.fn.UiText", stub_UiTextOut);
    REG_FN(b, "game.fn.UiTextFilter", stub_UiTextFilter);
    REG_FN(b, "game.fn.Log", stub_Log);
    REG_FN(b, "game.fn.SkillFlags", stub_SkillFlags);
    REG_FN(b, "game.fn.SetSkillFlags", stub_SetSkillFlags);
    REG_FN(b, "game.fn.StatListSkill", stub_StatListSkill);
    REG_FN(b, "game.fn.RecalcUnitSkills", stub_RecalcUnitSkills);
    REG_FN(b, "game.fn.RecalcSkillBonuses", stub_RecalcSkillBonuses);
    REG_FN(b, "game.fn.NotifyTimedStatExpiry", stub_NotifyTimedStatExpiry);
    REG_FN(b, "game.fn.DefaultTimedStatExpire", stub_DefaultTimedStatExpire);
    REG_FN(b, "game.fn.SendSkillSync", stub_SendSkillSync);
    REG_FN(b, "game.fn.ItemStatCostNameLookup", stub_ItemStatCostNameLookup);
    REG_FN(b, "game.fn.PassiveWeaponMatch", stub_PassiveWeaponMatch);
    REG_FN(b, "game.fn.UnitHandItem", stub_UnitHandItem);
    REG_FN(b, "game.fn.ItemIsSelfRepairing", stub_ItemIsSelfRepairing);
    REG_FN(b, "game.fn.CollectStatSnapshot", stub_CollectStatSnapshot);
    REG_FN(b, "game.fn.AdvanceUnitSeed", stub_AdvanceUnitSeed);
    REG_FN(b, "game.fn.AdvanceItemSeed", stub_AdvanceItemSeed);
    REG_FN(b, "game.fn.CombatTrace", stub_CombatTrace);
    REG_FN(b, "game.fn.EvalSkillCalc", stub_EvalSkillCalc);
    REG_FN(b, "game.fn.CostWaiverCheck", stub_CostWaiverCheck);
    REG_FN(b, "game.fn.SkillDescRow", stub_SkillDescRow);
    REG_FN(b, "game.fn.UnitPlayerClass", stub_UnitPlayerClass);
    REG_FN(b, "game.fn.UniqueRow", stub_UniqueRow);
    REG_FN(b, "game.fn.SetRow", stub_SetRow);
    REG_FN(b, "game.fn.AffixRow", stub_AffixRow);
    REG_FN(b, "game.fn.InventoryFirstItem", stub_InventoryFirstItem);
    REG_FN(b, "game.fn.InventoryNextItem", stub_InventoryNextItem);
    REG_FN(b, "game.fn.StackRefillContext", stub_StackRefillContext);
    REG_FN(b, "game.fn.ItemRepairCost", stub_ItemRepairCost);
    REG_FN(b, "game.fn.get_skill_record", stub_SkillRow);
    REG_FN(b, "game.fn.MonsterCalcHpRegen", stub_MonsterCalcHpRegen);
    REG_FN(b, "game.fn.MonStats2RowOfClass", stub_MonStats2RowOfClass);
    REG_FN(b, "game.fn.monster_has_type_flags", stub_MonsterHasTypeFlags);
    REG_FN(b, "game.fn.CastSkillAtUnit", stub_CastSkillAtUnit);
    REG_FN(b, "game.fn.CastSkillAtPos", stub_CastSkillAtPos);
    REG_FN(b, "game.fn.UnitPosX", stub_UnitPosX);
    REG_FN(b, "game.fn.UnitPosY", stub_UnitPosY);
    REG_FN(b, "game.fn.ApplyItemHowl", stub_ApplyItemHowl);
    REG_FN(b, "game.fn.ApplyItemStupidity", stub_ApplyItemStupidity);

    FIELD(b, "game.field.ItemData.quality", FakeItemData, quality);
    FIELD(b, "game.field.ItemData.flags", FakeItemData, flags);
    FIELD(b, "game.field.ItemData.affixes", FakeItemData, affixes);
    FIELD(b, "game.field.ItemData.autoAffix", FakeItemData, autoAffix);
    FIELD(b, "game.field.ItemData.fileIndex", FakeItemData, fileIndex);
    FIELD(b, "game.field.AffixRow.levelReq", FakeAffixRow, levelReq);
    FIELD(b, "game.field.AffixRow.classLevelReq", FakeAffixRow, classLevelReq);
    FIELD(b, "game.field.AffixRow.charClass", FakeAffixRow, charClass);
    FIELD(b, "game.field.SetRow.levelReq", FakeLevelRow, levelReq);
    FIELD(b, "game.field.UniqueRow.levelReq", FakeLevelRow, levelReq);
    FIELD(b, "game.field.Inventory.tag", FakeInventory, tag);
    FIELD(b, "game.field.launch_params.data_ctx", FakeLaunchParams, dataCtx);
    FIELD(b, "game.field.data_tables.itemstatcost_count", FakeDataTables, iscCount);
    FIELD(b, "game.field.data_tables.itemstatcost_names", FakeDataTables, itemStatCostNames);
    FIELD(b, "game.field.data_tables.monstats_count", FakeDataTables, monStatsCount);
    FIELD(b, "game.field.data_tables.layer_shift_word", FakeDataTables, layerShift);
    FIELD(b, "game.field.data_tables.charge_layer_mask", FakeDataTables, layerMask);

    FIELD(b, "game.field.Skill.baseLevel", FakeSkill, baseLevel);
    FIELD(b, "game.field.Skill.quantity", FakeSkill, quantity);
    FIELD(b, "game.field.Skill.row", FakeSkill, row);
    FIELD(b, "game.field.SkillRow.charClass", FakeSkillRow, charClass);
    FIELD(b, "game.field.SkillDescRow.tab", FakeSkillDescRow, tab);
    FIELD(b, "game.field.Skill.bonusLevel", FakeSkill, bonusLevel);
    FIELD(b, "game.field.SkillRow.elemental", FakeSkillRow, elemental);
    FIELD(b, "game.field.SkillRow.costMult", FakeSkillRow, costMult);
    FIELD(b, "game.field.SkillRow.costAdd", FakeSkillRow, costAdd);
    FIELD(b, "game.field.SkillRow.lvlMana", FakeSkillRow, lvlMana);
    FIELD(b, "game.field.SkillRow.mana", FakeSkillRow, mana);
    FIELD(b, "game.field.SkillRow.manaShift", FakeSkillRow, manaShift);
    FIELD(b, "game.field.SkillRow.serverFunc", FakeSkillRow, serverFunc);
    FIELD(b, "game.field.SkillRow.calcA", FakeSkillRow, calcA);
    FIELD(b, "game.field.SkillRow.calcB", FakeSkillRow, calcB);
    FIELD(b, "game.field.SkillRow.lifeFloor", FakeSkillRow, lifeFloor);

    FIELD(b, "game.field.DamageBlock.flags", FakeDamageBlock, flags);
    FIELD(b, "game.field.DamageBlock.eventFlags", FakeHit, eventFlags);
    FIELD(b, "game.field.SkillRow.flags", FakeSkillRow, flags);
    FIELD(b, "game.field.MonStats2Row.flags", FakeClassMonRow, flags);
    FIELD(b, "game.field.MonsterData.monStatsRow", FakeMonsterData, monStatsRow);
    FIELD(b, "game.field.MonStats.regen", FakeMonStatsRow, regen);
    b.set_field("game.field.seed_pair.lo", 0);
    b.set_field("game.field.seed_pair.hi", 4);
    FIELD(b, "game.field.DamageBlock.statBase", FakeDamageBlock, statBase);

    FIELD(b, "game.field.Property.param", FakeProperty, param);
    FIELD(b, "game.field.Property.min", FakeProperty, min);
    FIELD(b, "game.field.Property.max", FakeProperty, max);

    FIELD(b, "game.field.TimedStatEffect.unit", FakeTimedStatEffect, unit);
    FIELD(b, "game.field.TimedStatEffect.source", FakeTimedStatEffect, source);
    FIELD(b, "game.field.TimedStatEffect.stateId", FakeTimedStatEffect, stateId);
    FIELD(b, "game.field.TimedStatEffect.skillId", FakeTimedStatEffect, skillId);
    FIELD(b, "game.field.TimedStatEffect.level", FakeTimedStatEffect, level);
    FIELD(b, "game.field.TimedStatEffect.duration", FakeTimedStatEffect, duration);
    FIELD(b, "game.field.TimedStatEffect.statId", FakeTimedStatEffect, statId);
    FIELD(b, "game.field.TimedStatEffect.statValue", FakeTimedStatEffect, statValue);
    FIELD(b, "game.field.TimedStatEffect.expireCallback", FakeTimedStatEffect, expireCallback);

    FIELD(b, "game.field.Game.dataCtx", FakeGame, dataCtx);
    FIELD(b, "game.field.Game.frame", FakeGame, frame);

    FIELD(b, "game.field.ItemsRow.levelReq", FakeItemsRow, levelReq);
    FIELD(b, "game.field.ItemsRow.noDurability", FakeItemsRow, noDurability);
    FIELD(b, "game.field.ItemsRow.durability", FakeItemsRow, durability);
    FIELD(b, "game.field.ItemsRow.maxStack", FakeItemsRow, maxStack);
    FIELD(b, "game.field.ItemsRow.itemType", FakeItemsRow, itemType);
    FIELD(b, "game.field.ItemsRow.minDamage", FakeItemsRow, minDamage);
    FIELD(b, "game.field.ItemsRow.maxDamage", FakeItemsRow, maxDamage);
    FIELD(b, "game.field.ItemsRow.twoHandMinDamage", FakeItemsRow, twoHandMinDamage);
    FIELD(b, "game.field.ItemsRow.twoHandMaxDamage", FakeItemsRow, twoHandMaxDamage);
    FIELD(b, "game.field.ItemsRow.missileMinDamage", FakeItemsRow, missileMinDamage);
    FIELD(b, "game.field.ItemsRow.missileMaxDamage", FakeItemsRow, missileMaxDamage);
    FIELD(b, "game.field.ItemTypesRow.value", FakeItemTypesRow, value);
    FIELD(b, "game.field.ItemTypesRow.repair", FakeItemTypesRow, repair);

    FIELD(b, "game.field.MonStats2Row.componentCounts", FakeClassMonRow, componentCounts);

    FIELD(b, "game.field.StatesRow.flags", FakeStatesRow, flags);
    FIELD(b, "game.field.StatRenderOut.done", FakeRenderOut, done);

    FIELD(b, "game.field.BitStream.buffer", FakeBitStream, buffer);
    FIELD(b, "game.field.BitStream.bitLen", FakeBitStream, bitLen);
    FIELD(b, "game.field.BitStream.byteCursor", FakeBitStream, byteCursor);
    FIELD(b, "game.field.BitStream.bitCursor", FakeBitStream, bitCursor);
    FIELD(b, "game.field.BitStream.error", FakeBitStream, error);

    b.set_const("game.const.UnitTypeMaxForStateSend", 3);
    b.set_const("game.const.InventoryTag", 1);
    b.set_const("game.const.ItemNotifyStackRefresh", 1);
    b.set_const("game.const.DefaultLightColor", 0xFFFFFF);
    b.set_const("game.const.ItemTypeWeapon", 1);
    b.set_const("game.const.ItemTypeThrowable", 2);
    b.set_const("game.const.StatListCreateCooldown", 0x10);
    b.set_const("game.const.StatListCreateMonsterSection", 0x20);
    b.set_const("game.const.states_flag_nosend", 1);
    b.set_const("game.const.StateBitsetMaxWords", 16);
    b.set_const("game.const.StatListCreateTimed", 0x30);
    b.set_const("game.const.MaxStackQuantity", 511);
    b.set_const("game.const.MonsterStatKey", 0x16F00000000LL);
    b.set_const("game.const.CooldownFrameDivisor", 40);
    b.set_const("game.const.AddSkillLine97", 97);
    b.set_const("game.const.RemoveSkillLine97", 98);
    b.set_const("game.const.WideStatSectionMaxBytes", 1024);
    b.set_const("game.const.WideStatSectionWriterMargin", 64);
    b.set_const("game.const.MirroredBladesAltMode", 1);
    b.set_const("game.const.ItemTypeSkipSkillPrice", 99);
    b.set_const("game.const.CostWaiverFlag", 1);
    b.set_const("game.const.ItemQualityMagic", 5);
    b.set_const("game.const.ItemQualityRare", 6);
    b.set_const("game.const.ItemQualitySet", 7);
    b.set_const("game.const.ItemQualityUnique", 8);
    b.set_const("game.const.ItemQualityCrafted", 9);
    b.set_const("game.const.PlayerClassCount", 7);
    b.set_const("game.const.UnitFlagPlayerClassMonster", 0x40);
    b.set_const("game.const.EquippedBodyLocCount", 13);
    b.set_const("game.const.RepairPriceKind", 1);
    b.set_const("game.const.EffectTypeImmediate", 14);
    b.set_const("game.const.CostWaiverSkillFunc", 99);
    b.set_const("game.const.StateLifeForMana", 200);
    b.set_const("game.const.SkillChargePending", 0x100);
    b.set_const("game.const.CrushingBlowPlayerDivisor", 4);
    b.set_const("game.const.CrushingBlowHireDivisor", 8);
    b.set_const("game.const.CrushingBlowMonsterDivisor", 4);
    b.set_const("game.const.WideStatSectionMaxBits", 8192);
    b.set_const("game.const.WideStatSectionMaxRecords", 256);
    b.set_const("game.const.MonsterSpawnPacketId", 0xAC);
    b.set_const("game.const.MonsterSpawnMinLength", 9);
    b.set_const("game.const.MonsterSpawnMaxLength", 200);
    b.set_const("game.const.MonsterSpawnClassOffset", 3);
    b.set_const("game.const.MonsterSpawnClassWidth", 2);
    b.set_const("game.const.MonsterSpawnLengthOffset", 1);
    b.set_const("game.const.MonsterSpawnHeaderStart", 8);
    b.set_const("game.const.LegacyItemVersionLimit", 50);
    b.set_const("game.const.ItemStatIdBits", 9);
    b.set_const("game.const.ItemStatTerminator", 511);
    b.set_const("game.const.BitStreamSize", static_cast<int64_t>(sizeof(FakeBitStream)));
    b.set_const("game.const.ItemRepairClassFlag", 0x1);
    b.set_const("game.const.ItemRepairExcludedFlag", 0x2);
    b.set_const("game.const.ItemStackNotifyFlag", 0x4);
    b.set_const("game.const.seed_multiplier", kSeedMultiplier);
    b.set_const("game.const.HitFlagOnAttackSkill", kHitOnAttack);
    b.set_const("game.const.HitEventFlagGetHit", kHitGetHit);
    b.set_const("game.const.HitEventFlagKnockback", kHitKnockback);
    b.set_const("game.const.SkillFlagTargetCasts", kSkillTargetCasts);
    b.set_const("game.const.UnitFlagCastingEffect", kUnitCasting);
    b.set_const("game.const.UnitFlagClientFrozen", kUnitClientFrozen);
    b.set_const("game.const.UnitFlagClientRefreshPending", kUnitClientRefreshPending);
    b.set_const("game.const.MonStats2FlagKnockbackLow", kKnockbackLowFlag);
    b.set_const("game.const.MonStats2FlagKnockbackHigh", kKnockbackHighFlag);

    b.set_var("game.var.FreeSkillCost", &g_free_skill_cost);
    b.set_var("game.var.CurrentGame", static_cast<void*>(nullptr));
    b.set_var("game.var.EffectCallbackTable", g_game_effect_table);
    b.set_var("game.var.UiTextFilterObj", &g_ui_filter_obj);
    b.set_var("game.var.CooldownReportVec", &g_cooldown_vec);
}

ol_cr_export_table_t* g_exports = nullptr;

template <typename F>
F ex(uint32_t ord) {
    return reinterpret_cast<F>(ol_cr_export_table_find_by_ordinal(g_exports, ord));
}

/* Typed export signatures. */
using ReadEffFn  = int32_t (*)(uint8_t, void*, uint32_t, uint32_t);
using UnitReadFn = int32_t (*)(void*, uint32_t, uint32_t);
using UnitFn     = void (*)(void*);
using SetListFn  = bool (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
using AttachFn   = void (*)(void*, void*, int32_t);
using StatCbFn   = void (*)(void*, void*, void*, uint64_t, int32_t, int32_t);
using RegFn      = int32_t (*)(void*, void*, uint8_t, uint64_t, int32_t, int32_t, void*,
                               int32_t, uint64_t, void*);
using RegSkillFn = int32_t (*)(void*, void*, int32_t, uint64_t, int32_t, int32_t, int32_t,
                               int32_t, uint64_t, void*);
using HasFn      = int32_t (*)(void*, void*, int32_t, uint64_t, uint64_t);
using UnregFn    = void (*)(void*, void*, int32_t, uint64_t);
using DispatchFn = int32_t (*)(void*, int32_t, void*, int64_t, void*, void*);
using EffectCbFn = int32_t (*)(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*);
using ReadPropsFn = bool (*)(void*, void*, void*, uint32_t);
using FreeFxFn   = void (*)(void*, void*);
using PropFn     = int32_t (*)(uint8_t, void*, void*, void*, const void*, int32_t, int16_t,
                               int32_t, int32_t, int32_t, uint32_t);
using FindChFn   = int32_t (*)(void*, uint32_t, uint32_t, uint32_t*, void**);
using SetChFn    = int32_t (*)(void*, uint32_t, uint32_t, int32_t);
using HasChFn    = int32_t (*)(void*, int32_t*);
using SendFn     = int32_t (*)(void*, void*, uint8_t, uint32_t, int32_t, uint32_t);
using RecvFn     = void (*)(const uint8_t*);
using StateSendFn = int32_t (*)(void*, void*);
using SectionFn  = int32_t (*)(void*, void*);
using ValidateFn = int32_t (*)(const uint8_t*);

uint64_t K(uint32_t s, uint32_t l) { return make_key(s, l); }

/* ── §3 Read family ──────────────────────────────────────────────────── */

void test_read_family() {
    /* R1 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 7, 0, 320);
        add_both(&sl, 7, 5, 1);
        add_both(&sl, 9, 0, 50);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto fn = ex<UnitReadFn>(1243);
        CR_CHECK(fn != nullptr);
        if (fn) CR_CHECK_EQ(fn(&u, 7, 5), 1);
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 7, 5), 1);
        /* 1281 takes three arguments and always reads layer 0, whatever r9 holds */
        CR_CHECK_EQ(ex<ReadEffFn>(1281)(0, &sl, 7, 5), 320);
    }
    /* R2 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 7, 0, 320);
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 8, 0), 0);
    }
    /* R3 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 32768, 0, 9);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 32768, 0), 0);
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 32768, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&u, 32768, 0), 0);
    }
    /* R4-R6: fMin */ {
        reset_test_state();
        g_isc_rows[39].flags |= kIscFlagFMin;
        g_isc_rows[39].minAccr = 2;
        g_isc_rows[39].valShift = 8;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit owner = make_unit(kPlayer, &sl);
        sl.ownerUnit = &owner;
        add_both(&sl, 39, 0, 1);
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&owner, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&owner, 39, 0), 512);
        CR_CHECK_EQ(ex<ReadEffFn>(1281)(0, &sl, 39, 0), 512);
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 39, 0), 512);
        add_both(&sl, 39, 0, 0);
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&owner, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&owner, 39, 0), 512);
        add_both(&sl, 39, 0, -5);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&owner, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&owner, 39, 0), 512);
        add_both(&sl, 39, 0, 1);
        owner.type = kMonster;
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 39, 0), 512);
        owner.type = kItem;
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 39, 0), 1);
        owner.type = kPlayer;
        sl.flags = 0;
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 39, 0), 1);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&owner, 39, 0), 1);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&owner, 39, 0), 1);
    }
    /* fMin does not apply when the key is absent from the searched array */ {
        reset_test_state();
        g_isc_rows[0].flags |= kIscFlagFMin;
        g_isc_rows[0].minAccr = 1;
        g_isc_rows[0].valShift = 0;
        g_isc_rows[39].flags |= kIscFlagFMin;
        g_isc_rows[39].minAccr = 2;
        g_isc_rows[39].valShift = 8;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        sl.ownerUnit = &u;
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 0, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&u, 0, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&u, 0, 0), 0);
        CR_CHECK_EQ(ex<ReadEffFn>(1281)(0, &sl, 0, 0), 0);
        CR_CHECK_EQ(ex<ReadEffFn>(1282)(0, &sl, 0, 0), 0);
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 39, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&u, 39, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&u, 39, 0), 0);
        add_full_entry(&sl, 39, 0, 1);
        CR_CHECK_EQ(ex<ReadEffFn>(1241)(0, &sl, 39, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1242)(&u, 39, 0), 0);
        CR_CHECK_EQ(ex<UnitReadFn>(1243)(&u, 39, 0), 512);
        CR_CHECK_EQ(ex<UnitReadFn>(1275)(&u, 39, 0), 512);
    }
    /* R7 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 204, 1, 100);
        add_full_entry(&sl, 204, 9, 200);
        WideEntry out[2]{};
        CR_CHECK_EQ((ex<int32_t (*)(void*, uint32_t, WideEntry*, int32_t)>(1273)(&sl, 204, out, 1)), 1);
        CR_CHECK_EQ(out[0].key, K(204, 1));
        CR_CHECK_EQ(out[0].value, 100);
    }
    /* R8-R9 */ {
        reset_test_state();
        PoisonBucket bucket{};
        bucket.sourceUnitId = 1;
        put(bucket.entries, 57, 0, 40);
        auto fn = ex<int32_t (*)(PoisonBucket*, uint32_t)>(1274);
        CR_CHECK_EQ(fn(&bucket, 57), 40);
        CR_CHECK_EQ(fn(&bucket, 58), -1);
        bucket.entries.free_mem();
    }
    /* R10: layers 3 and 5 both satisfy MonsterTypeIsA */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        add_full_entry(&sl, 188, 3, 10);
        add_full_entry(&sl, 188, 5, 7);
        add_full_entry(&sl, 188, 9, 99);
        g_montype_wanted = 42;
        g_montype_layers = {3, 5};
        CR_CHECK_EQ((ex<int32_t (*)(uint8_t, void*, uint32_t, int32_t)>(1314)(0, &u, 188, 42)), 17);
        g_montype_wanted = -1;
    }
    /* R11-R12 */ {
        reset_test_state();
        g_isc_rows[172].flags |= kIscFlagFMin;
        g_isc_rows[172].minAccr = 2;
        g_isc_rows[172].valShift = 0;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        sl.ownerUnit = &u;
        FakeStatList modList(kExt, kPlayer, &u);
        modList.stateId = 105;
        g_state_lists[105] = &modList;
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1276)(&u), 0);
        add_full_entry(&modList, 172, 0, 0);
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1276)(&u), 2);
        add_full_entry(&modList, 172, 0, 3);
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1276)(&u), 3);
        g_state_lists.clear();
        u.type = kObject;
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1276)(&u), 2);
    }
    /* R13 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 107, 5, 3);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto* e = ex<WideEntry* (*)(void*, uint32_t, uint32_t)>(1245)(&u, 107, 5);
        CR_CHECK(e != nullptr);
        CR_CHECK_EQ(e ? e->value : -1, 3);
    }
    /* R14-R15 */ {
        reset_test_state();
        g_isc_names[0] = "strength";
        auto fn = ex<void (*)(void*, const WideEntry*)>(1302);
        WideEntry e1{K(0, 0), 7, 0};
        fn(nullptr, &e1);
        CR_CHECK(g_ui_filter_last_obj == &g_ui_filter_obj);
        WideEntry e2{K(0, 5), 7, 0};
        fn(nullptr, &e2);
        CR_CHECK_EQ(g_ui_lines.size(), 2u);
        CR_CHECK(g_ui_lines.size() == 2 && g_ui_lines[0] == "strength 7");
        CR_CHECK(g_ui_lines.size() == 2 && g_ui_lines[1] == "strength (5) 7");
        g_ui_lines.clear();
        g_ui_filter_accept = false;
        fn(nullptr, &e1);
        CR_CHECK(g_ui_lines.empty());
        g_ui_filter_accept = true;
        WideEntry neg{K(0, 0), -7, 0};
        g_isc_rows[0].flags = ~kIscFlagSigned;
        fn(nullptr, &neg);
        g_isc_rows[0].flags = kIscFlagSigned;
        fn(nullptr, &neg);
        CR_CHECK(g_ui_lines.size() == 2 && g_ui_lines[0] == "strength 4294967289");
        CR_CHECK(g_ui_lines.size() == 2 && g_ui_lines[1] == "strength -7");
    }
    /* R16 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeStatList mod1(0, kPlayer, nullptr);
        mod1.stateId = 10;
        add_base_entry(&mod1, 31, 0, 5);
        FakeStatList mod2(0, kPlayer, nullptr);
        mod2.stateId = 20;
        add_base_entry(&mod2, 31, 0, 3);
        sl.firstMod = &mod1;
        mod1.next = &mod2;
        FakeUnit u = make_unit(kPlayer, &sl);
        struct CE { int32_t stateId; int32_t value; };
        std::vector<CE> out;
        ex<void (*)(void*, uint32_t, void*)>(1356)(&u, 31, &out);
        CR_CHECK_EQ(out.size(), 2u);
        CR_CHECK(out.size() == 2 && out[0].stateId == 10 && out[0].value == 5);
        CR_CHECK(out.size() == 2 && out[1].stateId == 20 && out[1].value == 3);
    }
}

/* ── §4 Write / list family ──────────────────────────────────────────── */

void test_write_family() {
    /* W1-W4 */ {
        reset_test_state();
        FakeStatList sl(0, kPlayer, nullptr);
        auto setFn = ex<SetListFn>(1246);
        CR_CHECK_EQ(setFn(0, &sl, 0, 5, 0), 1);
        CR_CHECK_EQ(basev(sl, 0), 5);
        CR_CHECK_EQ(setFn(0, &sl, 0, 5, 0), 0);
        CR_CHECK_EQ(setFn(0, &sl, 0, 0, 0), 1);
        CR_CHECK_EQ(sl.baseStats.count, 0);
        CR_CHECK_EQ(setFn(0, &sl, 0, 0, 0), 0);
        CR_CHECK_EQ(sl.baseStats.count, 0);
    }
    /* W5 */ {
        reset_test_state();
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kPlayer, nullptr);
        add_base_entry(&child, 0, 0, 5);
        FakeUnit pu = make_unit(kPlayer, &parent);
        ex<AttachFn>(1254)(&pu, &child, 1);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        CR_CHECK(child.parent == &parent);
        ex<void (*)(uint8_t, void*)>(1255)(0, &child);
        CR_CHECK_EQ(fullv(parent, 0), 0);
        CR_CHECK(!has_full(parent, 0));
        CR_CHECK(parent.firstMod == nullptr);
    }
    /* W5b: 1257 detaches only an item in a weapon-swap slot */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        for (int32_t loc : {4, 0, 10, 13, 11, 12}) {
            reset_test_state();
            FakeStatList parent(kExt, kPlayer, nullptr);
            FakeStatList child(0, kItem, nullptr);
            add_base_entry(&child, 0, 0, 5);
            FakeUnit pu = make_unit(kPlayer, &parent);
            FakeUnit cu = make_unit(kItem, &child, 2);
            g_item_body_loc = 4;
            attach(&pu, &cu, 1);
            CR_CHECK(child.parent == &parent);
            CR_CHECK(child.unit == &pu);
            CR_CHECK_EQ(fullv(parent, 0), 5);
            g_item_body_loc = loc;
            attach(&pu, &cu, 1);
            const bool swap_slot = loc == 11 || loc == 12;
            CR_CHECK_EQ(child.parent == nullptr, swap_slot);
            CR_CHECK_EQ(fullv(parent, 0), swap_slot ? 0 : 5);
        }
        g_item_body_loc = 99;
    }
    /* W5c: 1257 re-attaches a list after a 1255 detach, which clears the list's unit */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kItem, &child, 2);
        g_item_body_loc = 4;
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == &parent);
        CR_CHECK(child.unit == &pu);
        ex<void (*)(uint8_t, void*)>(1255)(0, &child);
        CR_CHECK(child.parent == nullptr);
        CR_CHECK(child.unit == nullptr);
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == &parent);
        CR_CHECK(child.unit == &pu);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        attach(&pu, &cu, 0);
        CR_CHECK(child.parent == &parent);
        CR_CHECK(child.flags & kInactive);
        attach(&pu, &cu, 1);
        CR_CHECK(!(child.flags & kInactive));
        CR_CHECK_EQ(fullv(parent, 0), 5);
        g_item_body_loc = 99;
    }
    /* W5d: 1257 with active=0 on a detached list attaches it inactive; damage entries stay out */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        add_base_entry(&child, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kItem, &child, 2);
        g_item_body_loc = 4;
        attach(&pu, &cu, 1);
        ex<void (*)(uint8_t, void*)>(1255)(0, &child);
        CR_CHECK_EQ(fullv(parent, 0), 0);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        attach(&pu, &cu, 0);
        CR_CHECK(child.parent == &parent);
        CR_CHECK(child.unit == &pu);
        CR_CHECK(child.flags & kInactive);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        g_item_body_loc = 99;
    }
    /* W5e: 1257 on a list whose unit is the parent but which sits under another list toggles it in place */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList other(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        add_base_entry(&child, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kItem, &child, 2);
        g_item_body_loc = 4;
        ex<AttachFn>(1254)(&pu, &other, 1);
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == &parent);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        CR_CHECK_EQ(fullv(parent, 21), 10);
        child.parent = &other;
        attach(&pu, &cu, 0);
        CR_CHECK(child.parent == &other);
        CR_CHECK(child.unit == &pu);
        CR_CHECK(child.flags & kInactive);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == &other);
        CR_CHECK(!(child.flags & kInactive));
        CR_CHECK_EQ(fullv(parent, 21), 10);
        g_item_body_loc = 99;
    }
    /* W5e2: 1257 on a list already in the requested state moves nothing, and any nonzero active means active */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        add_base_entry(&child, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kItem, &child, 2);
        g_item_body_loc = 4;
        attach(&pu, &cu, 1);
        attach(&pu, &cu, 7);
        CR_CHECK(!(child.flags & kInactive));
        CR_CHECK_EQ(fullv(parent, 21), 10);
        attach(&pu, &cu, 0);
        attach(&pu, &cu, 0);
        CR_CHECK(child.flags & kInactive);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        attach(&pu, &cu, 3);
        attach(&pu, &cu, 1);
        CR_CHECK(!(child.flags & kInactive));
        CR_CHECK_EQ(fullv(parent, 21), 10);
        g_item_body_loc = 99;
    }
    /* W5e3: 1257 toggles an extended list's full array, not its base array */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(kExt, kItem, nullptr);
        add_base_entry(&child, 21, 0, 3);
        add_full_entry(&child, 21, 0, 10);
        add_full_entry(&parent, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kItem, &child, 2);
        child.unit = &pu;
        g_item_body_loc = 4;
        attach(&pu, &cu, 0);
        CR_CHECK(child.flags & kInactive);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        attach(&pu, &cu, 1);
        CR_CHECK_EQ(fullv(parent, 21), 10);
        g_item_body_loc = 99;
    }
    /* W5e4: 1257 detaches a swap-slot item without needing a parent list, and sets the unit of an unattached list anyway */ {
        using Attach1257 = void (*)(void*, void*, int32_t);
        auto attach = ex<Attach1257>(1257);
        reset_test_state();
        FakeStatList other(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        FakeUnit pu = make_unit(kPlayer, nullptr);
        FakeUnit cu = make_unit(kItem, &child, 2);
        child.parent = &other;
        other.firstMod = &child;
        g_item_body_loc = 11;
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == nullptr);
        CR_CHECK(other.firstMod == nullptr);

        g_item_body_loc = 4;
        attach(&pu, &cu, 1);
        CR_CHECK(child.parent == nullptr);
        CR_CHECK(child.unit == &pu);
        attach(&pu, &cu, 0);
        CR_CHECK(child.parent == nullptr);
        CR_CHECK(!(child.flags & kInactive));
        g_item_body_loc = 99;
    }
    /* W5f: detaching an inactive list removes only its non-damage entries */ {
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kPlayer, nullptr);
        add_base_entry(&child, 0, 0, 5);
        add_base_entry(&child, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kPlayer, &child);
        ex<AttachFn>(1254)(&pu, &child, 1);
        CR_CHECK_EQ(ex<bool (*)(void*, void*)>(1284)(&pu, &cu), 1);
        CR_CHECK_EQ(fullv(parent, 0), 5);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        ex<void (*)(uint8_t, void*)>(1255)(0, &child);
        CR_CHECK_EQ(fullv(parent, 0), 0);
        CR_CHECK_EQ(fullv(parent, 21), 0);
    }
    /* W6 */ {
        reset_test_state();
        g_block_decrease_map[31] = 1;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 31, 0, 100);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK_EQ((ex<bool (*)(void*, uint32_t, int32_t, uint32_t)>(1249)(&u, 31, 90, 0)), 0);
        CR_CHECK_EQ(basev(sl, 31), 100);
        CR_CHECK_EQ(fullv(sl, 31), 100);
    }
    /* W7 */ {
        reset_test_state();
        g_isc_rows[12].flags |= kIscFlagQueueChanged;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 1);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<void (*)(void*, uint32_t, int32_t, uint32_t)>(1250)(&u, 12, 1, 0);
        CR_CHECK(g_stat_gain_called);
        CR_CHECK_EQ(g_stat_gain_stat, 12u);
        CR_CHECK_EQ(g_stat_gain_delta, 1);
        CR_CHECK_EQ(basev(sl, 12), 2);
        CR_CHECK(sl.changedKeys.contains(K(12, 0)));
    }
    /* W8 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 6, 0, 500);
        add_both(&sl, 7, 0, 400);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<UnitFn>(1253)(&u);
        CR_CHECK_EQ(basev(sl, 6), 400);
        CR_CHECK_EQ(fullv(sl, 6), 400);
    }
    /* W9 */ {
        reset_test_state();
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kPlayer, nullptr);
        add_base_entry(&child, 21, 0, 10);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kPlayer, &child);
        ex<AttachFn>(1254)(&pu, &child, 1);
        CR_CHECK_EQ(fullv(parent, 21), 10);
        auto unpub = ex<bool (*)(void*, void*)>(1284);
        CR_CHECK_EQ(unpub(&pu, &cu), 1);
        CR_CHECK_EQ(fullv(parent, 21), 0);
        CR_CHECK(child.flags & kInactive);
        CR_CHECK_EQ(unpub(&pu, &cu), 0);
    }
    /* W9b: 1283 on a list whose unit is not the unit takes the 1257 path and returns false */ {
        reset_test_state();
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kPlayer, nullptr);
        add_base_entry(&child, 0, 0, 5);
        FakeUnit pu = make_unit(kPlayer, &parent);
        FakeUnit cu = make_unit(kPlayer, &child);
        CR_CHECK_EQ(ex<bool (*)(void*, void*)>(1283)(&pu, &cu), 0);
        CR_CHECK(child.parent == &parent);
        CR_CHECK(child.unit == &pu);
        CR_CHECK_EQ(fullv(parent, 0), 5);
    }
    /* W10 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList mod1(kTimed, kPlayer, nullptr);
        mod1.remainingTime = 0.5f;
        FakeStatList mod2(kTimed, kPlayer, nullptr);
        mod2.remainingTime = 2.0f;
        ex<AttachFn>(1254)(&u, &mod2, 1);
        ex<AttachFn>(1254)(&u, &mod1, 1);
        CR_CHECK(sl.firstMod == &mod1);
        ex<void (*)(void*, int32_t, float)>(1259)(&u, 0, 1.0f);
        CR_CHECK_EQ(g_freed_lists.size(), 1u);
        CR_CHECK(!g_freed_lists.empty() && g_freed_lists[0] == &mod1);
        CR_CHECK(mod1.flags & kDisabled);
        CR_CHECK(sl.firstMod == &mod2);
        CR_CHECK(mod2.remainingTime > 0.99f && mod2.remainingTime < 1.01f);
    }
    /* W11 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 6, 0, 300);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<UnitFn>(1253)(&u);
        CR_CHECK(sl.baseStats.lookup(K(6, 0)) == nullptr);
        CR_CHECK(!has_full(sl, 6));
    }
    /* W12 */ {
        reset_test_state();
        FakeStatList sl(kExt | kTracked, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList mod(kTrackedMark, kPlayer, nullptr);
        add_base_entry(&mod, 31, 0, 10);
        add_base_entry(&mod, 21, 0, 5);
        ex<AttachFn>(1254)(&u, &mod, 1);
        CR_CHECK_EQ(fullv(sl, 31), 10);
        CR_CHECK_EQ(fullv(sl, 21), 5);
        ex<UnitFn>(1252)(&u);
        CR_CHECK_EQ(mod.baseStats.count, 0);
        CR_CHECK(!has_full(sl, 31));
        CR_CHECK(!has_full(sl, 21));
        CR_CHECK_EQ(sl.flags & kTracked, 0u);
    }
    /* W13 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList mod(0, kPlayer, nullptr);
        mod.stateId = 50;
        add_base_entry(&mod, 31, 0, 7);
        ex<AttachFn>(1254)(&u, &mod, 1);
        g_state_lists[50] = &mod;
        CR_CHECK_EQ(fullv(sl, 31), 7);
        auto sup = ex<bool (*)(void*, int32_t, int32_t)>(1256);
        CR_CHECK_EQ(sup(&u, 50, 1), 1);
        CR_CHECK(mod.flags & kDisabled);
        CR_CHECK(sl.firstMod == nullptr);
        CR_CHECK(sl.secondModHead == &mod);
        CR_CHECK(mod.parent == &sl);
        CR_CHECK_EQ(fullv(sl, 31), 0);
        CR_CHECK_EQ(sup(&u, 50, 1), 0);
    }
    /* W14 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList m1(0, kItem, nullptr);
        FakeStatList m2(0x0200, kPlayer, nullptr);
        FakeStatList m3(kTimed, kPlayer, nullptr);
        add_base_entry(&m3, 31, 0, 4);
        ex<AttachFn>(1254)(&u, &m3, 1);
        ex<AttachFn>(1254)(&u, &m2, 1);
        ex<AttachFn>(1254)(&u, &m1, 1);
        CR_CHECK_EQ(fullv(sl, 31), 4);
        ex<UnitFn>(1258)(&u);
        CR_CHECK_EQ(g_freed_lists.size(), 1u);
        CR_CHECK(!g_freed_lists.empty() && g_freed_lists[0] == &m3);
        CR_CHECK(m3.parent == nullptr);
        CR_CHECK(m1.parent == &sl && m2.parent == &sl);
        CR_CHECK(sl.firstMod == &m1 && m1.next == &m2 && m2.next == nullptr);
        CR_CHECK_EQ(fullv(sl, 31), 0);
    }
    /* W15 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 8, 0, 50);
        add_full_entry(&sl, 6, 0, 100);
        add_full_entry(&sl, 7, 0, 200);
        FakeUnit u = make_unit(kPlayer, &sl);
        static void* lastReleaseObj = nullptr;
        static int32_t lastReleaseFlag = -1;
        auto vRelease = +[](void* self, int32_t flag) {
            lastReleaseObj = self;
            lastReleaseFlag = flag;
            ++g_release_called;
        };
        auto vVisit = +[](void* self, const WideEntry* e) {
            g_visit_targets.push_back(self);
            g_visits.push_back(e->key);
        };
        void* vtable[2] = {reinterpret_cast<void*>(vRelease), reinterpret_cast<void*>(vVisit)};
        struct alignas(8) FakeVisitor { void** vt; };
        FakeVisitor fv{vtable};
        auto visit = ex<void (*)(void*, void*)>(1260);
        visit(&u, &fv);
        CR_CHECK_EQ(g_visits.size(), 3u);
        CR_CHECK(g_visits == (std::vector<uint64_t>{K(6, 0), K(7, 0), K(8, 0)}));
        CR_CHECK(!g_visit_targets.empty() && g_visit_targets[0] == &fv);
        CR_CHECK_EQ(g_release_called, 1);
        CR_CHECK(lastReleaseObj == &fv && lastReleaseFlag == 0);

        g_visits.clear();
        g_visit_targets.clear();
        g_release_called = 0;
        lastReleaseObj = nullptr;
        uintptr_t tagged = reinterpret_cast<uintptr_t>(&fv) | 1u;
        visit(&u, &tagged);
        CR_CHECK_EQ(g_visits.size(), 3u);
        CR_CHECK(!g_visit_targets.empty() && g_visit_targets[0] == &fv);
        CR_CHECK_EQ(g_release_called, 1);
        CR_CHECK(lastReleaseObj == &fv && lastReleaseFlag == 0);

        g_visits.clear();
        g_release_called = 0;
        uintptr_t emptyHolder = 1u;
        visit(&u, &emptyHolder);
        CR_CHECK(g_visits.empty());
        CR_CHECK_EQ(g_release_called, 0);
    }
    /* W16: 1261 folds a plain list's recompute keys into its extended parent, leaving keys the parent already has */ {
        using RefreshFn = void (*)(void*, void*);
        auto refresh = ex<RefreshFn>(1261);
        // Linked without the attach delta, so the parent's full array starts without the child's stat.
        auto link = [](FakeStatList& parent, FakeStatList& child) {
            child.parent = &parent;
            parent.firstMod = &child;
        };
        auto op_row = [](uint32_t s) {
            g_isc_rows[s].recomputeOnChange = 1;
            g_isc_rows[s].hasOpSource = 1;
            g_isc_rows[s].opStat[0] = 31;
        };

        reset_test_state();
        op_row(0);
        FakeStatList parent(kExt, kPlayer, nullptr);
        FakeStatList child(0, kItem, nullptr);
        add_base_entry(&child, 0, 0, 5);
        link(parent, child);
        FakeUnit u = make_unit(kPlayer, &parent);
        refresh(&u, &child);
        CR_CHECK(has_full(parent, 0));
        CR_CHECK_EQ(fullv(parent, 0), 5);

        // a key the parent's full array holds is not rewritten
        reset_test_state();
        op_row(0);
        FakeStatList p2(kExt, kPlayer, nullptr);
        FakeStatList c2(0, kItem, nullptr);
        add_base_entry(&c2, 0, 0, 5);
        add_full_entry(&p2, 0, 0, 99);
        link(p2, c2);
        FakeUnit u2 = make_unit(kPlayer, &p2);
        refresh(&u2, &c2);
        CR_CHECK_EQ(fullv(p2, 0), 99);

        // the row must recompute on change, carry an op source or op inputs, and name an op target
        for (int variant = 0; variant < 4; ++variant) {
            reset_test_state();
            op_row(0);
            if (variant == 0) g_isc_rows[0].recomputeOnChange = 0;
            if (variant == 1) g_isc_rows[0].hasOpSource = 0;
            if (variant == 2) g_isc_rows[0].opStat[0] = kNoStat;
            if (variant == 3) { g_isc_rows[0].hasOpSource = 0; g_isc_rows[0].hasOpInputs = 1; }
            FakeStatList pv(kExt, kPlayer, nullptr);
            FakeStatList cv(0, kItem, nullptr);
            add_base_entry(&cv, 0, 0, 5);
            link(pv, cv);
            FakeUnit uv = make_unit(kPlayer, &pv);
            refresh(&uv, &cv);
            CR_CHECK_EQ(has_full(pv, 0), variant == 3);
        }

        // a null unit does nothing
        reset_test_state();
        op_row(0);
        FakeStatList p4(kExt, kPlayer, nullptr);
        FakeStatList c4(0, kItem, nullptr);
        add_base_entry(&c4, 0, 0, 5);
        link(p4, c4);
        refresh(nullptr, &c4);
        CR_CHECK(!has_full(p4, 0));

        // a plain list with no parent has no target
        reset_test_state();
        op_row(0);
        FakeStatList lone(0, kItem, nullptr);
        add_base_entry(&lone, 0, 0, 5);
        FakeUnit u5 = make_unit(kPlayer, &lone);
        refresh(&u5, &lone);
        CR_CHECK(!has_full(lone, 0));

        // a plain parent is not a target
        reset_test_state();
        op_row(0);
        FakeStatList p6(0, kPlayer, nullptr);
        FakeStatList c6(0, kItem, nullptr);
        add_base_entry(&c6, 0, 0, 5);
        link(p6, c6);
        FakeUnit u6 = make_unit(kPlayer, &p6);
        refresh(&u6, &c6);
        CR_CHECK(!has_full(p6, 0));

        // an extended list is its own target, so its own full keys are always present and never rewritten
        reset_test_state();
        op_row(0);
        FakeStatList ext(kExt, kPlayer, nullptr);
        add_base_entry(&ext, 0, 0, 5);
        add_full_entry(&ext, 0, 0, 8);
        FakeUnit u7 = make_unit(kPlayer, &ext);
        refresh(&u7, &ext);
        CR_CHECK_EQ(fullv(ext, 0), 8);

        // keys come from an extended list's full array, not its base array
        reset_test_state();
        op_row(0);
        FakeStatList ext2(kExt, kPlayer, nullptr);
        add_base_entry(&ext2, 0, 0, 5);
        FakeUnit u8 = make_unit(kPlayer, &ext2);
        refresh(&u8, &ext2);
        CR_CHECK(!has_full(ext2, 0));

        // a key written for one stat does not stop the next key being visited
        reset_test_state();
        op_row(0);
        op_row(1);
        FakeStatList p9(kExt, kPlayer, nullptr);
        FakeStatList c9(0, kItem, nullptr);
        add_base_entry(&c9, 0, 0, 5);
        add_base_entry(&c9, 1, 0, 6);
        link(p9, c9);
        FakeUnit u9 = make_unit(kPlayer, &p9);
        refresh(&u9, &c9);
        CR_CHECK_EQ(fullv(p9, 0), 5);
        CR_CHECK_EQ(fullv(p9, 1), 6);
    }
    /* W17: 1262 takes a unit as its second argument and refreshes the stats a by-time stat feeds */ {
        using RefreshFn = void (*)(void*, void*);
        auto refresh = ex<RefreshFn>(1262);
        auto time_row = [](uint32_t s, uint8_t op) {
            g_isc_rows[s].op = op;
            g_isc_rows[s].opStat[0] = 31;
            g_isc_rows[s].opStat[1] = 32;
        };

        reset_test_state();
        time_row(50, 6);
        FakeStatList ol(kExt, kPlayer, nullptr);
        add_base_entry(&ol, 31, 0, 7);
        add_base_entry(&ol, 32, 0, 9);
        FakeUnit owner = make_unit(kPlayer, &ol);
        FakeStatList srcl(kExt, kPlayer, nullptr);
        add_full_entry(&srcl, 50, 0, 1);
        FakeUnit src = make_unit(kPlayer, &srcl);
        CR_CHECK(!has_full(ol, 31));
        refresh(&owner, &src);
        CR_CHECK_EQ(fullv(ol, 31), 7);
        CR_CHECK_EQ(fullv(ol, 32), 9);

        // op 7 counts too; every other op does not
        for (int op = 5; op <= 8; ++op) {
            reset_test_state();
            time_row(50, static_cast<uint8_t>(op));
            FakeStatList ol2(kExt, kPlayer, nullptr);
            add_base_entry(&ol2, 31, 0, 7);
            FakeUnit owner2 = make_unit(kPlayer, &ol2);
            FakeStatList srcl2(kExt, kPlayer, nullptr);
            add_full_entry(&srcl2, 50, 0, 1);
            FakeUnit src2 = make_unit(kPlayer, &srcl2);
            refresh(&owner2, &src2);
            CR_CHECK_EQ(has_full(ol2, 31), op == 6 || op == 7);
        }

        // the target list stops at the first unused slot
        reset_test_state();
        g_isc_rows[50].op = 6;
        g_isc_rows[50].opStat[0] = 31;
        g_isc_rows[50].opStat[2] = 33;
        FakeStatList ol3(kExt, kPlayer, nullptr);
        add_base_entry(&ol3, 31, 0, 7);
        add_base_entry(&ol3, 33, 0, 3);
        FakeUnit owner3 = make_unit(kPlayer, &ol3);
        FakeStatList srcl3(kExt, kPlayer, nullptr);
        add_full_entry(&srcl3, 50, 0, 1);
        FakeUnit src3 = make_unit(kPlayer, &srcl3);
        refresh(&owner3, &src3);
        CR_CHECK_EQ(fullv(ol3, 31), 7);
        CR_CHECK(!has_full(ol3, 33));

        // the source's base array is not read, only its full array
        reset_test_state();
        time_row(50, 6);
        FakeStatList ol4(kExt, kPlayer, nullptr);
        add_base_entry(&ol4, 31, 0, 7);
        FakeUnit owner4 = make_unit(kPlayer, &ol4);
        FakeStatList srcl4(kExt, kPlayer, nullptr);
        add_base_entry(&srcl4, 50, 0, 1);
        FakeUnit src4 = make_unit(kPlayer, &srcl4);
        refresh(&owner4, &src4);
        CR_CHECK(!has_full(ol4, 31));

        // a source list that is not extended, or an owner past the monster type, does nothing
        reset_test_state();
        time_row(50, 6);
        FakeStatList ol5(kExt, kPlayer, nullptr);
        add_base_entry(&ol5, 31, 0, 7);
        FakeUnit owner5 = make_unit(kPlayer, &ol5);
        FakeStatList srcl5(0, kPlayer, nullptr);
        add_full_entry(&srcl5, 50, 0, 1);
        FakeUnit src5 = make_unit(kPlayer, &srcl5);
        refresh(&owner5, &src5);
        CR_CHECK(!has_full(ol5, 31));
        FakeStatList srcl5b(kExt, kPlayer, nullptr);
        add_full_entry(&srcl5b, 50, 0, 1);
        FakeUnit src5b = make_unit(kPlayer, &srcl5b);
        FakeUnit item5 = make_unit(kItem, &ol5);
        refresh(&item5, &src5b);
        CR_CHECK(!has_full(ol5, 31));
        FakeUnit mon5 = make_unit(1, &ol5);
        refresh(&mon5, &src5b);
        CR_CHECK(has_full(ol5, 31));

        // null arguments and a source unit without a list do nothing
        reset_test_state();
        time_row(50, 6);
        FakeStatList ol6(kExt, kPlayer, nullptr);
        add_base_entry(&ol6, 31, 0, 7);
        FakeUnit owner6 = make_unit(kPlayer, &ol6);
        FakeUnit nolist = make_unit(kPlayer, nullptr);
        refresh(&owner6, &nolist);
        refresh(&owner6, nullptr);
        refresh(nullptr, &nolist);
        CR_CHECK(!has_full(ol6, 31));

        // an owner without a list does nothing; a plain owner list still takes the entry
        reset_test_state();
        time_row(50, 6);
        FakeStatList srcl7(kExt, kPlayer, nullptr);
        add_full_entry(&srcl7, 50, 0, 1);
        FakeUnit src7 = make_unit(kPlayer, &srcl7);
        FakeUnit owner7 = make_unit(kPlayer, nullptr);
        refresh(&owner7, &src7);
        FakeStatList ol7(0, kPlayer, nullptr);
        add_base_entry(&ol7, 31, 0, 7);
        FakeUnit owner7b = make_unit(kPlayer, &ol7);
        refresh(&owner7b, &src7);
        CR_CHECK_EQ(fullv(ol7, 31), 7);

        // the write reports the owner as its source
        static void* cb_source;
        static int32_t cb_calls;
        cb_source = nullptr;
        cb_calls = 0;
        reset_test_state();
        time_row(50, 6);
        g_isc_rows[31].flags |= kIscFlagFCallback;
        FakeStatList ol8(kExt, kPlayer, nullptr);
        add_base_entry(&ol8, 31, 0, 7);
        ol8.statChangeCb = reinterpret_cast<void*>(+[](void*, void*, void* source, uint64_t, int32_t, int32_t) {
            cb_source = source;
            ++cb_calls;
        });
        FakeUnit owner8 = make_unit(kPlayer, &ol8);
        ol8.ownerUnit = &owner8;
        FakeStatList srcl8(kExt, kPlayer, nullptr);
        add_full_entry(&srcl8, 50, 0, 1);
        FakeUnit src8 = make_unit(kPlayer, &srcl8);
        refresh(&owner8, &src8);
        CR_CHECK_EQ(cb_calls, 1);
        CR_CHECK(cb_source == &owner8);
    }
}

/* ── §6 Effects ──────────────────────────────────────────────────────── */

bool g_fx_flag;
int32_t g_fx_a;

int32_t cb_count(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    return 7;
}
int32_t cb_unregister_self(void*, int32_t, void* u, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    ex<UnregFn>(1304)(nullptr, u, 5, 9);
    g_fx_flag = static_cast<FakeUnit*>(u)->effects != nullptr &&
                ex<HasFn>(1305)(nullptr, u, 5, 9, 0) == 0;
    return 1;
}
int32_t cb_free_all(void*, int32_t, void* u, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    ex<FreeFxFn>(1306)(nullptr, u);
    return 1;
}
int32_t cb_ret_a(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    g_fx_a += 1;
    return 11;
}
int32_t cb_ret_b(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    g_fx_a += 10;
    return 22;
}
int32_t cb_ret_c(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    g_fx_a += 100;
    return 33;
}

void* fnp(EffectCbFn f) { return reinterpret_cast<void*>(f); }

struct EffectArgs {
    int calls = 0;
    void* game = nullptr;
    int32_t event = 0;
    void* unit = nullptr;
    int64_t arg4 = 0;
    void* arg5 = nullptr;
    uint64_t ownerParam = 0;
    int32_t a = 0, b = 0;
    ParamBlock params{};
    EffectCbFn callback = nullptr;
    void* self = nullptr;
};
EffectArgs g_cb_args, g_hook_args;

int32_t cb_capture(void* game, int32_t event, void* unit, int64_t arg4, void* arg5, uint64_t ownerParam,
                   int32_t a, int32_t b, ParamBlock* params) {
    g_cb_args = EffectArgs{g_cb_args.calls + 1, game, event, unit, arg4, arg5, ownerParam, a, b,
                           params ? *params : ParamBlock{}, nullptr, nullptr};
    if (params) *params = ParamBlock{-1000, -2000};
    return 0x5A5A;
}

int32_t hook_destroy(void*) { return 0; }
int32_t hook_capture(void* self, void** game, int32_t* event, void** unit, int64_t* arg4, void** arg5,
                     uint64_t* ownerParam, int32_t* a, int32_t* b, ParamBlock* params, EffectCbFn* callback) {
    g_hook_args = EffectArgs{g_hook_args.calls + 1, *game, *event, *unit, *arg4, *arg5, *ownerParam, *a, *b,
                             *params, *callback, self};
    *params = ParamBlock{-3000, -4000};
    return 0x600D;
}

void test_set_unit_stat() {
    using SetUnit = bool (*)(void*, uint32_t, int32_t, uint32_t);
    /* the changed key is queued only for a row flagged for it */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 5, 0));
        CR_CHECK_EQ(sl.changedKeys.count, 0);
        g_isc_rows[12].flags |= kIscFlagQueueChanged;
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 6, 0));
        CR_CHECK(sl.changedKeys.contains(K(12, 0)));
    }
    /* stats 6, 8, 10, 13 and 14 are never queued */
    for (uint32_t s : {6u, 8u, 10u, 13u, 14u}) {
        reset_test_state();
        g_isc_rows[s].flags |= kIscFlagQueueChanged;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, s, 5, 0));
        CR_CHECK_EQ(sl.changedKeys.count, 0);
    }
    /* the unit's type decides, so a player's plain list is queued too */ {
        reset_test_state();
        g_isc_rows[12].flags |= kIscFlagQueueChanged;
        FakeStatList sl(0, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 5, 0));
        CR_CHECK(sl.changedKeys.contains(K(12, 0)));
    }
    /* a monster queues nothing and reports no gain */ {
        reset_test_state();
        g_isc_rows[12].flags |= kIscFlagQueueChanged;
        FakeStatList sl(kExt, kMonster, nullptr);
        FakeUnit u = make_unit(kMonster, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 5, 0));
        CR_CHECK_EQ(sl.changedKeys.count, 0);
        CR_CHECK(!g_stat_gain_called);
    }
    /* the gain record reaches the hub's stat-gain queue */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 3);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 10, 0));
        CR_CHECK(g_stat_gain_queue == g_event_hub.statGain);
        CR_CHECK(g_stat_gain_unit == &u);
        CR_CHECK_EQ(g_stat_gain_stat, 12u);
        CR_CHECK_EQ(g_stat_gain_delta, 7);
    }
    /* the old value is read with the minimum: a stored 1 reads as 2 << 8 */
    for (int32_t value : {200, 600}) {
        reset_test_state();
        g_isc_rows[12].flags |= kIscFlagFMin;
        g_isc_rows[12].minAccr = 2;
        g_isc_rows[12].valShift = 8;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 1);
        FakeUnit u = make_unit(kPlayer, &sl);
        sl.ownerUnit = &u;

        if (value < 512) {
            g_block_decrease_map[12] = 1;
            CR_CHECK(!ex<SetUnit>(1249)(&u, 12, value, 0));
            CR_CHECK_EQ(basev(sl, 12), 1);
            g_block_decrease_map[12] = 0;
        }
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, value, 0));
        CR_CHECK_EQ(g_stat_gain_called, value > 512);
        CR_CHECK_EQ(g_stat_gain_delta, value > 512 ? value - 512 : 0);
    }
    /* a stat with no entry reads 0, not the minimum */ {
        reset_test_state();
        g_isc_rows[12].flags |= kIscFlagFMin;
        g_isc_rows[12].minAccr = 2;
        g_isc_rows[12].valShift = 8;
        g_block_decrease_map[12] = 1;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        sl.ownerUnit = &u;
        CR_CHECK(ex<SetUnit>(1249)(&u, 12, 100, 0));
        CR_CHECK_EQ(g_stat_gain_delta, 100);
    }
}

constexpr uint32_t kRowlessStat = 600;

void test_add_unit_stat() {
    using AddUnit = void (*)(void*, uint32_t, int32_t, uint32_t);
    /* a plain list adds to the stored value */ {
        reset_test_state();
        FakeStatList sl(0, kPlayer, nullptr);
        add_base_entry(&sl, 12, 0, 5);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<AddUnit>(1250)(&u, 12, 3, 0);
        CR_CHECK_EQ(basev(sl, 12), 8);
        CR_CHECK_EQ(g_stat_gain_delta, 3);
        CR_CHECK(g_stat_gain_unit == &u);
        g_stat_gain_called = false;
        ex<AddUnit>(1250)(&u, 12, -8, 0);
        CR_CHECK_EQ(basev(sl, 12), 0);
        CR_CHECK_EQ(sl.baseStats.count, 0);
        CR_CHECK(!g_stat_gain_called);
    }
    /* the base value never takes in the modifiers' bonus */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 10);
        FakeStatList mod(0, kPlayer, nullptr);
        add_base_entry(&mod, 12, 0, 7);
        add_base_entry(&mod, 13, 0, 4);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<AttachFn>(1254)(&u, &mod, 1);
        CR_CHECK_EQ(fullv(sl, 12), 17);

        ex<AddUnit>(1250)(&u, 12, 3, 0);
        CR_CHECK_EQ(basev(sl, 12), 13);
        CR_CHECK_EQ(fullv(sl, 12), 20);
        ex<AddUnit>(1250)(&u, 12, 3, 0);
        CR_CHECK_EQ(basev(sl, 12), 16);
        CR_CHECK_EQ(fullv(sl, 12), 23);
        ex<AddUnit>(1250)(&u, 12, -6, 0);
        CR_CHECK_EQ(basev(sl, 12), 10);
        CR_CHECK_EQ(fullv(sl, 12), 17);
        ex<AddUnit>(1250)(&u, 13, 1, 0);
        CR_CHECK_EQ(basev(sl, 13), 1);
        CR_CHECK_EQ(fullv(sl, 13), 5);
        ex<void (*)(uint8_t, void*)>(1255)(0, &mod);
    }
    /* a decrease on an extended list is vetoed by the list's owner type */ {
        reset_test_state();
        g_block_decrease_map[12] = 1;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 10);
        FakeUnit u = make_unit(kMonster, &sl);
        ex<AddUnit>(1250)(&u, 12, -1, 0);
        CR_CHECK_EQ(g_block_decrease_owner, kPlayer);
        CR_CHECK_EQ(basev(sl, 12), 10);
        CR_CHECK_EQ(fullv(sl, 12), 10);
        CR_CHECK(!g_stat_gain_called);
    }
    /* a plain list is never asked */ {
        reset_test_state();
        g_block_decrease_map[12] = 1;
        FakeStatList sl(0, kPlayer, nullptr);
        add_base_entry(&sl, 12, 0, 10);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<AddUnit>(1250)(&u, 12, -1, 0);
        CR_CHECK_EQ(g_block_decrease_owner, -1);
        CR_CHECK_EQ(basev(sl, 12), 9);
    }
    /* an increase is never asked */ {
        reset_test_state();
        g_block_decrease_map[12] = 1;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 12, 0, 10);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<AddUnit>(1250)(&u, 12, 1, 0);
        CR_CHECK_EQ(g_block_decrease_owner, -1);
        CR_CHECK_EQ(basev(sl, 12), 11);
    }
    /* no ItemStatCost row: the base value is still written, nothing is handed to the full stats */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<AddUnit>(1250)(&u, kRowlessStat, 5, 0);
        ex<AddUnit>(1250)(&u, kRowlessStat, 2, 0);
        CR_CHECK_EQ(basev(sl, kRowlessStat), 7);
        CR_CHECK(!has_full(sl, kRowlessStat));
        CR_CHECK_EQ(g_stat_gain_stat, kRowlessStat);
        CR_CHECK_EQ(g_stat_gain_delta, 2);
    }
    /* a unit with no stat list still reports a gain, and only a gain */ {
        reset_test_state();
        FakeUnit u = make_unit(kMonster, nullptr);
        ex<AddUnit>(1250)(&u, 12, -5, 0);
        ex<AddUnit>(1250)(&u, 12, 0, 0);
        ex<AddUnit>(1250)(&u, 32768, 5, 0);
        ex<AddUnit>(1250)(nullptr, 12, 5, 0);
        CR_CHECK(!g_stat_gain_called);
        ex<AddUnit>(1250)(&u, 12, 5, 0);
        CR_CHECK(g_stat_gain_unit == &u);
        CR_CHECK_EQ(g_stat_gain_stat, 12u);
        CR_CHECK_EQ(g_stat_gain_delta, 5);
    }
}

void test_set_without_row() {
    using SetUnit = bool (*)(void*, uint32_t, int32_t, uint32_t);
    using SetList = bool (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
    using SetFrom = void (*)(uint8_t, void*, uint32_t, int32_t, uint32_t, void*);
    using AddList = void (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
    /* 1249 writes the base value and reads the old value as 0 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK(ex<SetUnit>(1249)(&u, kRowlessStat, 5, 0));
        CR_CHECK_EQ(basev(sl, kRowlessStat), 5);
        CR_CHECK(!has_full(sl, kRowlessStat));
        CR_CHECK_EQ(sl.changedKeys.count, 0);
        CR_CHECK_EQ(g_stat_gain_delta, 5);
        CR_CHECK(ex<SetUnit>(1249)(&u, kRowlessStat, 3, 0));
        CR_CHECK_EQ(basev(sl, kRowlessStat), 3);
        CR_CHECK_EQ(g_stat_gain_delta, 3);
        CR_CHECK(!ex<SetUnit>(1249)(&u, kRowlessStat, 3, 0));
        g_stat_gain_called = false;
        CR_CHECK(ex<SetUnit>(1249)(&u, kRowlessStat, 0, 0));
        CR_CHECK_EQ(sl.baseStats.count, 0);
        CR_CHECK(!g_stat_gain_called);
    }
    /* 1246, 1247 and 1248 write the base value too */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        CR_CHECK(ex<SetList>(1246)(0, &sl, kRowlessStat, 5, 0));
        CR_CHECK_EQ(basev(sl, kRowlessStat), 5);
        ex<SetFrom>(1247)(0, &sl, kRowlessStat, 9, 0, nullptr);
        CR_CHECK_EQ(basev(sl, kRowlessStat), 9);
        ex<AddList>(1248)(0, &sl, kRowlessStat, 2, 0);
        CR_CHECK_EQ(basev(sl, kRowlessStat), 11);
        CR_CHECK(!has_full(sl, kRowlessStat));
        CR_CHECK(!ex<SetList>(1246)(0, &sl, 32768, 5, 0));
        CR_CHECK_EQ(sl.baseStats.count, 1);
    }
}

void test_effect_dispatch_shape() {
    auto reg = ex<RegFn>(1303);
    auto dispatch = ex<DispatchFn>(1307);
    void* game = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1111222233334444ULL));
    void* arg5 = reinterpret_cast<void*>(static_cast<uintptr_t>(0x5555666677778888ULL));
    const int64_t arg4 = 0x7777666655554444LL;
    const uint64_t ownerParam = 0x99990000AAAABBBBULL;
    FakeUnit src = make_unit(41, nullptr, static_cast<uint32_t>(-42));

    reset_test_state();
    FakeStatList sl(kExt, kPlayer, nullptr);
    FakeUnit u = make_unit(kPlayer, &sl);
    reg(nullptr, &u, 12, ownerParam, 301, 302, fnp(cb_capture), 1, 7, &src);

    auto check_args = [&](const EffectArgs& got) {
        CR_CHECK_EQ(got.calls, 1);
        CR_CHECK(got.game == game);
        CR_CHECK_EQ(got.event, 12);
        CR_CHECK(got.unit == &u);
        CR_CHECK_EQ(got.arg4, arg4);
        CR_CHECK(got.arg5 == arg5);
        CR_CHECK(got.ownerParam == ownerParam);
        CR_CHECK(got.a == 301 && got.b == 302);
        CR_CHECK(got.params.first == 41 && got.params.third == -42);
    };

    /* E12: no holder, or a tagged holder with no object, calls the record's callback; the holder is not written. */
    uint64_t holder[4] = {1, 0, 0, 0};
    for (void* h : {static_cast<void*>(nullptr), static_cast<void*>(holder)}) {
        g_cb_args = {};
        CR_CHECK_EQ(dispatch(game, 12, &u, arg4, arg5, h), 0x5A5A);
        check_args(g_cb_args);
        CR_CHECK(holder[0] == 1 && holder[1] == 0 && holder[2] == 0 && holder[3] == 0);
        CR_CHECK(u.effects->paramBlock.first == 41 && u.effects->paramBlock.third == -42);
    }

    /* E13: a hook object, inline in the holder or behind a tagged pointer, replaces the direct call. */
    void* vtable[2] = {reinterpret_cast<void*>(hook_destroy), reinterpret_cast<void*>(hook_capture)};
    void* object[2] = {vtable, nullptr};
    uint64_t inlineHolder = reinterpret_cast<uintptr_t>(vtable);
    uint64_t taggedHolder = reinterpret_cast<uintptr_t>(object) | 1;
    const std::pair<uint64_t*, void*> hooks[] = {{&inlineHolder, &inlineHolder}, {&taggedHolder, object}};
    for (const auto& [h, self] : hooks) {
        const uint64_t before = *h;
        g_cb_args = {};
        g_hook_args = {};
        CR_CHECK_EQ(dispatch(game, 12, &u, arg4, arg5, h), 0x600D);
        check_args(g_hook_args);
        CR_CHECK(g_hook_args.self == self);
        CR_CHECK(g_hook_args.callback == &cb_capture);
        CR_CHECK_EQ(g_cb_args.calls, 0);
        CR_CHECK(*h == before);
        CR_CHECK(u.effects->paramBlock.first == 41 && u.effects->paramBlock.third == -42);
    }

    /* The event is compared at 32 bits: it must not match the record's type byte after truncation. */
    g_cb_args = {};
    CR_CHECK_EQ(dispatch(game, 0x10C, &u, arg4, arg5, nullptr), 0);
    CR_CHECK_EQ(g_cb_args.calls, 0);

    /* A null unit and a unit without records return 0. */
    CR_CHECK_EQ(dispatch(game, 12, nullptr, arg4, arg5, nullptr), 0);
    FakeStatList empty(kExt, kPlayer, nullptr);
    FakeUnit idle = make_unit(kPlayer, &empty);
    CR_CHECK_EQ(dispatch(game, 12, &idle, arg4, arg5, nullptr), 0);
}

int32_t cb_redispatch(void*, int32_t event, void* u, int64_t, void*, uint64_t, int32_t a, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    for (EffectRecord* r = static_cast<FakeUnit*>(u)->effects; r; r = r->next)
        if (r->a == a) g_fx_flag = (r->state & EFFECT_DISPATCHING) != 0;
    g_fx_a = ex<DispatchFn>(1307)(nullptr, event, u, 0, nullptr, nullptr);
    return 44;
}

int32_t cb_unregister_next(void*, int32_t, void* u, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    ex<UnregFn>(1304)(nullptr, u, 6, 6);
    return 1;
}

struct EffectThrow {};

int32_t cb_throw(void*, int32_t, void*, int64_t, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    ++g_effect_cb_called;
    throw EffectThrow{};
}

int32_t cb_unregister_self_throw(void*, int32_t, void* u, int64_t, void*, uint64_t, int32_t, int32_t,
                                 ParamBlock*) {
    ++g_effect_cb_called;
    ex<UnregFn>(1304)(nullptr, u, 5, 9);
    throw EffectThrow{};
}

int32_t hook_throw(void*, void**, int32_t*, void**, int64_t*, void**, uint64_t*, int32_t*, int32_t*,
                   ParamBlock*, EffectCbFn*) {
    ++g_effect_cb_called;
    throw EffectThrow{};
}

void test_effect_dispatch_throw() {
    auto reg = ex<RegFn>(1303);
    auto dispatch = ex<DispatchFn>(1307);
    auto freeFx = ex<FreeFxFn>(1306);

    void* vtable[2] = {reinterpret_cast<void*>(hook_destroy), reinterpret_cast<void*>(hook_throw)};
    uint64_t inlineHolder = reinterpret_cast<uintptr_t>(vtable);

    auto throws = [&](FakeUnit& u, void* holder) {
        try {
            dispatch(nullptr, 2, &u, 0, nullptr, holder);
        } catch (const EffectThrow&) {
            return true;
        }
        return false;
    };

    /* E16: the call throws, direct or through the hook */
    for (void* holder : {static_cast<void*>(nullptr), static_cast<void*>(&inlineHolder)}) {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(holder ? cb_count : cb_throw), 3, 4, nullptr);
        CR_CHECK(throws(u, holder));
        CR_CHECK(u.effects && !(u.effects->state & EFFECT_DISPATCHING));
        CR_CHECK(throws(u, holder));
        CR_CHECK_EQ(g_effect_cb_called, 2);
        freeFx(nullptr, &u);
        CR_CHECK(u.effects == nullptr);
    }
    /* E17: the record is pending-delete or one-shot when the call throws */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_unregister_self_throw), 5, 9, nullptr);
        CR_CHECK(throws(u, nullptr));
        CR_CHECK(u.effects == nullptr);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_throw), 0, 1, nullptr);
        CR_CHECK(throws(u, nullptr));
        CR_CHECK(u.effects == nullptr);
    }
}

void test_effects_family() {
    auto reg = ex<RegFn>(1303);
    auto has = ex<HasFn>(1305);
    auto dispatch = ex<DispatchFn>(1307);
    /* E1-E2 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, nullptr), 1);
        CR_CHECK_EQ(has(nullptr, &u, 3, 7, 0), 1);
        CR_CHECK(u.effects && u.effects->paramBlock.first == 6 && u.effects->paramBlock.third == -1);
        ex<UnregFn>(1304)(nullptr, &u, 3, 7);
        CR_CHECK_EQ(has(nullptr, &u, 3, 7, 0), 0);
        CR_CHECK(u.effects == nullptr);
    }
    /* E3: kind-0 record runs once and is freed */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_count), 0, 7, nullptr);
        CR_CHECK_EQ(dispatch(nullptr, 2, &u, 0, nullptr, nullptr), 7);
        CR_CHECK_EQ(g_effect_cb_called, 1);
        CR_CHECK(u.effects == nullptr);
        CR_CHECK_EQ(dispatch(nullptr, 2, &u, 0, nullptr, nullptr), 0);
        CR_CHECK_EQ(g_effect_cb_called, 1);
    }
    /* E4: unregister from inside its own callback */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_fx_flag = false;
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_unregister_self), 5, 9, nullptr);
        dispatch(nullptr, 2, &u, 0, nullptr, nullptr);
        CR_CHECK(g_fx_flag);
        CR_CHECK_EQ(g_effect_cb_called, 1);
        CR_CHECK(u.effects == nullptr);
    }
    /* E5: FreeWideEffects during a dispatch is a no-op */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_free_all), 3, 4, nullptr);
        dispatch(nullptr, 2, &u, 0, nullptr, nullptr);
        CR_CHECK_EQ(g_effect_cb_called, 1);
        CR_CHECK(u.effects != nullptr);
        CR_CHECK_EQ(has(nullptr, &u, 3, 4, 0), 1);
        ex<FreeFxFn>(1306)(nullptr, &u);
        CR_CHECK(u.effects == nullptr);
    }
    /* E6: immediate effect type runs the table entry with the game's argument list */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeUnit src = make_unit(kMonster, nullptr, 77);
        src.classId = 5;
        auto rse = ex<RegSkillFn>(1308);
        int ctx = 0;
        CR_CHECK_EQ(rse(&ctx, &u, 14, 0x11223344ull, 5, 2, 3, 9, 7, &src), 1003);
        CR_CHECK_EQ(g_game_effect_calls.size(), 1u);
        if (g_game_effect_calls.size() == 1) {
            const GameEffectCall& c = g_game_effect_calls[0];
            CR_CHECK_EQ(c.index, 3);
            CR_CHECK(c.game == &ctx);
            CR_CHECK_EQ(c.event, 14);
            CR_CHECK(c.unit == &u);
            CR_CHECK(c.target == &src);
            CR_CHECK(c.hit == nullptr);
            CR_CHECK_EQ(c.ownerParam, 0x11223344);
            CR_CHECK_EQ(c.a, 5);
            CR_CHECK_EQ(c.b, 2);
            CR_CHECK(c.params != nullptr);
            CR_CHECK_EQ(c.paramsCopy.first, kMonster);
            CR_CHECK_EQ(c.paramsCopy.third, 77);
        }
        CR_CHECK(u.effects == nullptr);
        /* no source unit: the default pair */
        g_game_effect_calls.clear();
        CR_CHECK_EQ(rse(&ctx, &u, 14, 0, 0, 0, 3, 0, 0, nullptr), 1003);
        CR_CHECK_EQ(g_game_effect_calls.size(), 1u);
        if (g_game_effect_calls.size() == 1) {
            CR_CHECK_EQ(g_game_effect_calls[0].paramsCopy.first, 6);
            CR_CHECK_EQ(g_game_effect_calls[0].paramsCopy.third, -1);
            CR_CHECK(g_game_effect_calls[0].target == nullptr);
        }
    }
    /* E7: the callback index is bounded at 0x28 and read from argument 7, not the type */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto rse = ex<RegSkillFn>(1308);
        CR_CHECK_EQ(rse(nullptr, &u, 2, 0, 0, 0, 0x29, 3, 7, nullptr), 0);
        CR_CHECK_EQ(rse(nullptr, &u, 2, 0, 0, 0, -1, 3, 7, nullptr), 0);
        CR_CHECK_EQ(rse(nullptr, &u, 2, 0, 0, 0, 0, 3, 7, nullptr), 0);
        CR_CHECK(u.effects == nullptr);
        CR_CHECK_EQ(rse(nullptr, &u, 200, 0, 0, 0, 0x28, 3, 7, nullptr), 1);
        CR_CHECK(u.effects != nullptr && u.effects->type == 200);
        CR_CHECK(u.effects && u.effects->callback == reinterpret_cast<void*>(ws::effect_callback(0x28)));
        CR_CHECK_EQ(rse(nullptr, &u, 2, 0, 0, 0, 4, 3, 8, nullptr), 1);
        CR_CHECK(u.effects->callback == reinterpret_cast<void*>(ws::effect_callback(4)));
        CR_CHECK(g_game_effect_calls.empty());
    }
    /* E7b: a registered skill effect keeps every argument at its own width and slot */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeUnit src = make_unit(kObject, nullptr, 0x8000abcd);
        src.classId = 12;
        auto rse = ex<RegSkillFn>(1308);
        CR_CHECK_EQ(rse(nullptr, &u, 3, 0xAABBCCDD11223344ull, -5, 6, 9, 2, 0x55667788AABBCCDDull,
                        &src), 1);
        EffectRecord* r = u.effects;
        CR_CHECK(r != nullptr);
        if (r) {
            CR_CHECK_EQ(r->type, 3);
            CR_CHECK_EQ(r->kind, 2);
            CR_CHECK_EQ(r->ownerParam, 0xAABBCCDD11223344ull);
            CR_CHECK_EQ(r->ownerKey, 0x55667788AABBCCDDull);
            CR_CHECK_EQ(r->a, -5);
            CR_CHECK_EQ(r->b, 6);
            CR_CHECK_EQ(r->paramBlock.first, kObject);
            CR_CHECK_EQ(static_cast<uint32_t>(r->paramBlock.third), 0x8000abcdu);
            CR_CHECK(r->callback == reinterpret_cast<void*>(ws::effect_callback(9)));
        }
        CR_CHECK_EQ(ex<HasFn>(1305)(nullptr, &u, 2, 0x55667788AABBCCDDull, 0xAABBCCDD11223344ull), 1);
        CR_CHECK_EQ(rse(nullptr, nullptr, 3, 0, 0, 0, 9, 2, 1, nullptr), 0);
    }
    /* E7c: registering from a source unit takes its type and id, not its class */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeUnit src = make_unit(kMonster, nullptr, 31);
        src.classId = 900;
        CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, &src), 1);
        CR_CHECK(u.effects != nullptr);
        if (u.effects) {
            CR_CHECK_EQ(u.effects->paramBlock.first, kMonster);
            CR_CHECK_EQ(u.effects->paramBlock.third, 31);
        }
    }
    /* E8-E10: timed stat effects */ {
        auto apply = ex<int64_t (*)(void*)>(1311);
        reset_test_state();
        FakeGame game{0, 50};
        g_unit_game = &game;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl, 9);
        FakeUnit src = make_unit(kPlayer, nullptr, 10);
        FakeStatList existing(kTimed, kPlayer, nullptr);
        existing.stateId = 30;
        existing.level = 5;
        add_base_entry(&existing, 31, 0, 3);
        ex<AttachFn>(1254)(&u, &existing, 1);
        g_state_lists[30] = &existing;
        FakeTimedStatEffect e{};
        e.unit = &u;
        e.source = &src;
        e.stateId = 30;
        e.statId = 31;
        e.statValue = 9;
        e.expireCallback = nullptr;

        /* E9: lower level → 0, existing unchanged */
        e.level = 3;
        e.duration = 100;
        CR_CHECK_EQ(apply(&e), 0);
        CR_CHECK_EQ(existing.level, 5);
        CR_CHECK(existing.parent == &sl);
        CR_CHECK(g_freed_lists.empty());

        /* E10: same level → expiry updated, same list */
        e.level = 5;
        e.duration = 200;
        CR_CHECK_EQ(apply(&e), reinterpret_cast<int64_t>(&existing));
        CR_CHECK_EQ(g_set_expiry_value, 250);
        CR_CHECK(g_created_lists.empty());

        /* E8: higher level → old freed, new list at level 7 with default expire callback */
        e.level = 7;
        e.duration = 100;
        int64_t r = apply(&e);
        CR_CHECK(r != 0 && r != reinterpret_cast<int64_t>(&existing));
        CR_CHECK_EQ(g_freed_lists.size(), 1u);
        CR_CHECK(!g_freed_lists.empty() && g_freed_lists[0] == &existing);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        CR_CHECK_EQ(g_create_frame, 150);
        if (!g_created_lists.empty()) {
            FakeStatList* nl = g_created_lists[0];
            CR_CHECK(r == reinterpret_cast<int64_t>(nl));
            CR_CHECK_EQ(nl->level, 7);
            CR_CHECK_EQ(nl->stateId, 30);
            CR_CHECK(nl->expireCb == reinterpret_cast<void*>(stub_DefaultTimedStatExpire));
            CR_CHECK_EQ(basev(*nl, 31), 9);
            CR_CHECK(nl->parent == &sl);
        }
        CR_CHECK_EQ(fullv(sl, 31), 9);
        CR_CHECK_EQ(g_set_state_id, 30);
        CR_CHECK_EQ(g_set_state_on, 1);
        CR_CHECK_EQ(g_timed_notify_called, 2);

        /* E8b: custom expireCallback and statId == -1 skips stat write */
        int customCbMarker = 0;
        FakeTimedStatEffect e2{};
        e2.unit = &u;
        e2.source = &src;
        e2.stateId = 31;
        e2.level = 2;
        e2.duration = 50;
        e2.statId = -1;
        e2.statValue = 99;
        e2.expireCallback = &customCbMarker;
        int64_t r2 = apply(&e2);
        CR_CHECK(r2 != 0);
        if (g_created_lists.size() >= 2) {
            FakeStatList* nl2 = g_created_lists[1];
            CR_CHECK(nl2->expireCb == &customCbMarker);
            CR_CHECK_EQ(nl2->baseStats.count, 0);
        }
    }
    /* E11 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_fx_a = 0;
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_ret_b), 0, 1, nullptr);  /* B, one-shot */
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_ret_a), 1, 2, nullptr);  /* A */
        reg(nullptr, &u, 3, 0, 0, 0, fnp(cb_ret_c), 1, 3, nullptr);  /* C */
        CR_CHECK_EQ(dispatch(nullptr, 2, &u, 0, nullptr, nullptr), 22);
        CR_CHECK_EQ(g_fx_a, 11);
        CR_CHECK_EQ(has(nullptr, &u, 0, 1, 0), 0);
        CR_CHECK_EQ(has(nullptr, &u, 1, 2, 0), 1);
        CR_CHECK_EQ(has(nullptr, &u, 1, 3, 0), 1);
    }
    /* E14: a callback unregisters the record after its own */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_fx_a = 0;
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_ret_a), 1, 1, nullptr);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_ret_b), 6, 6, nullptr);
        reg(nullptr, &u, 2, 0, 0, 0, fnp(cb_unregister_next), 1, 2, nullptr);
        CR_CHECK_EQ(dispatch(nullptr, 2, &u, 0, nullptr, nullptr), 11);
        CR_CHECK_EQ(g_fx_a, 1);
    }
    /* E15: a record is busy during its call, and a nested dispatch skips it */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_fx_flag = false;
        reg(nullptr, &u, 2, 0, 5, 0, fnp(cb_redispatch), 1, 1, nullptr);
        CR_CHECK_EQ(dispatch(nullptr, 2, &u, 0, nullptr, nullptr), 44);
        CR_CHECK_EQ(g_effect_cb_called, 1);
        CR_CHECK_EQ(g_fx_a, 0);
        CR_CHECK(g_fx_flag);
        CR_CHECK(u.effects && !(u.effects->state & EFFECT_DISPATCHING));
    }
}

/* The skill bonus shared by 1285 and 1286. Flags are passed with junk above the bits the export may read. */
struct SkillBonusFixture {
    FakeSkillRow row{};
    FakeStatList sl{kExt, kPlayer, nullptr};
    FakeUnit u;
    FakeSkill sk{5, 0, &row};

    SkillBonusFixture() {
        reset_test_state();
        row.charClass = 1;
        g_skill_rows[20] = &row;
        g_skill_id = 20;
        g_skill_desc.tab = 2;
        u = make_unit(kPlayer, &sl);
        u.classId = 1;
    }
    int32_t bonus(uint32_t storedOnly = 0xAAAAAA00u) {
        return ex<int32_t (*)(void*, void*, uint32_t)>(1286)(&u, &sk, storedOnly);
    }
    int32_t level(uint64_t withBonus = 1, uint32_t storedOnly = 0xAAAAAA00u) {
        return ex<int32_t (*)(void*, void*, uint64_t, uint32_t)>(1285)(&u, &sk, withBonus, storedOnly);
    }
};

void test_attach_propagation() {
    using Set = bool (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
    using Attach = void (*)(void*, void*, int32_t);
    using Detach = void (*)(uint8_t, void*);
    /* an extended child hands up its full stats, and later deltas reach every list above it */ {
        reset_test_state();
        auto set = ex<Set>(1246);
        auto attach = ex<Attach>(1254);
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt, kItem, nullptr);
        FakeStatList gem(0, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        set(0, &item, 0, 5, 0);
        set(0, &gem, 0, 3, 0);
        attach(&iu, &gem, 1);
        attach(&pu, &item, 1);
        CR_CHECK_EQ(fullv(top, 0), 8);
        set(0, &gem, 0, 7, 0);
        CR_CHECK_EQ(fullv(item, 0), 12);
        CR_CHECK_EQ(fullv(top, 0), 12);
        ex<Detach>(1255)(0, &item);
        CR_CHECK_EQ(fullv(top, 0), 0);
        CR_CHECK_EQ(fullv(item, 0), 12);
        ex<Detach>(1255)(0, &gem);
    }
    /* attaching to a list that is already attached reaches the list above */ {
        reset_test_state();
        auto set = ex<Set>(1246);
        auto attach = ex<Attach>(1254);
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt, kItem, nullptr);
        FakeStatList gem(0, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        set(0, &gem, 0, 3, 0);
        attach(&pu, &item, 1);
        attach(&iu, &gem, 1);
        CR_CHECK_EQ(fullv(top, 0), 3);
        ex<Detach>(1255)(0, &gem);
        CR_CHECK_EQ(fullv(top, 0), 0);
        ex<Detach>(1255)(0, &item);
    }
    /* an inactive list keeps a damage stat for itself and passes none above */ {
        reset_test_state();
        auto set = ex<Set>(1246);
        auto attach = ex<Attach>(1254);
        g_isc_rows[21].flags |= kIscFlagDamagerelated;
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt, kItem, nullptr);
        FakeStatList gem(0, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        attach(&pu, &item, 0);
        attach(&iu, &gem, 1);
        set(0, &gem, 21, 10, 0);
        CR_CHECK_EQ(fullv(item, 21), 10);
        CR_CHECK_EQ(fullv(top, 21), 0);
        ex<Detach>(1255)(0, &gem);
        ex<Detach>(1255)(0, &item);
    }
    /* a plain list takes no attachments */ {
        reset_test_state();
        FakeStatList plain(0, kItem, nullptr);
        FakeStatList child(0, kItem, nullptr);
        FakeUnit iu = make_unit(kItem, &plain, 2);
        ex<Attach>(1254)(&iu, &child, 1);
        CR_CHECK(child.parent == nullptr);
        CR_CHECK(plain.firstMod == nullptr);
    }
    /* an op row takes the op engine on hand-up and hand-down, with the child's owner as the source */ {
        reset_test_state();
        auto set = ex<Set>(1246);
        g_isc_rows[40].hasOpInputs = 1;
        g_isc_rows[40].flags |= kIscFlagFCallback;
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        top.ownerUnit = &pu;
        item.ownerUnit = &iu;
        set(0, &item, 40, 7, 0);

        static std::vector<std::pair<void*, int32_t>> calls;
        calls.clear();
        auto changed = +[](void*, void*, void* source, uint64_t, int32_t, int32_t now) {
            calls.push_back({source, now});
        };
        top.statChangeCb = reinterpret_cast<void*>(changed);

        ex<Attach>(1254)(&pu, &item, 1);
        CR_CHECK_EQ(fullv(top, 40), 7);
        CR_CHECK_EQ(calls.size(), size_t{1});
        CR_CHECK(calls.back().first == &iu);
        ex<Detach>(1255)(0, &item);
        CR_CHECK(!has_full(top, 40));
        CR_CHECK_EQ(calls.size(), size_t{2});
        CR_CHECK(calls.back().first == &iu);
        CR_CHECK_EQ(calls.back().second, 0);
    }
    /* a list with no parent still leaves its sibling chain */ {
        reset_test_state();
        FakeStatList before(0, kItem, nullptr);
        FakeStatList list(0, kItem, nullptr);
        FakeStatList after(0, kItem, nullptr);
        before.next = &list;
        list.prev = &before;
        list.next = &after;
        after.prev = &list;
        ex<Detach>(1255)(0, &list);
        CR_CHECK(before.next == &after);
        CR_CHECK(after.prev == &before);
        CR_CHECK(list.next == nullptr);
        CR_CHECK(list.prev == nullptr);
    }
    /* a list with a unit but no parent drops the unit and runs the remove callback unless disabled */ {
        reset_test_state();
        static std::vector<void*> removed;
        removed.clear();
        auto onRemove = +[](uint8_t, void* unit, int32_t, void*) { removed.push_back(unit); };
        FakeStatList list(0, kItem, nullptr);
        FakeStatList off(kDisabled, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, nullptr);
        for (FakeStatList* l : {&list, &off}) {
            l->unit = &pu;
            l->removeCb = reinterpret_cast<void*>(onRemove);
            ex<Detach>(1255)(0, l);
            CR_CHECK(l->unit == nullptr);
        }
        CR_CHECK(removed == std::vector<void*>{&pu});
    }
    /* detach clears whichever of the parent's two chains holds the list */ {
        reset_test_state();
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(0, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        ex<Attach>(1254)(&pu, &item, 1);
        item.flags |= kDisabled;
        ex<Detach>(1255)(0, &item);
        CR_CHECK(top.firstMod == nullptr);
        CR_CHECK(top.secondModHead == nullptr);
        CR_CHECK(item.parent == nullptr);
    }
    auto percentDefenseRows = [] {
        g_isc_rows[16].hasOpSource = 1;
        g_isc_rows[16].op = 13;
        g_isc_rows[16].opStat[0] = 31;
        g_isc_rows[31].hasOpInputs = 1;
        g_isc_rows[31].recomputeOnChange = 1;
        g_isc_rows[31].opInputs[0] = {kNoStat, 16, 13, 0};
    };
    /* an item's percent defense raises its own armor, and only the armor is handed up and back */ {
        reset_test_state();
        percentDefenseRows();
        auto set = ex<Set>(1246);
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        top.ownerUnit = &pu;
        item.ownerUnit = &iu;
        set(0, &item, 31, 100, 0);
        set(0, &item, 16, 20, 0);
        CR_CHECK_EQ(fullv(item, 31), 120);
        CR_CHECK(!has_full(item, 16));
        ex<Attach>(1254)(&pu, &item, 1);
        CR_CHECK_EQ(fullv(top, 31), 120);
        CR_CHECK(!has_full(top, 16));
        ex<Detach>(1255)(0, &item);
        CR_CHECK(!has_full(top, 31));
        CR_CHECK_EQ(fullv(item, 31), 120);
    }
    /* attach and detach recompute a flagged child before its stats move */ {
        reset_test_state();
        percentDefenseRows();
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt | kRecompute, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        top.ownerUnit = &pu;
        item.ownerUnit = &iu;
        add_base_entry(&item, 31, 0, 100);
        add_base_entry(&item, 16, 0, 20);
        add_full_entry(&item, 31, 0, 100);
        ex<Attach>(1254)(&pu, &item, 1);
        CR_CHECK_EQ(fullv(item, 31), 120);
        CR_CHECK_EQ(fullv(top, 31), 120);
        item.baseStats.lookup(make_key(31, 0))->value = 200;
        ex<Detach>(1255)(0, &item);
        CR_CHECK_EQ(fullv(item, 31), 240);
        CR_CHECK(!has_full(top, 31));
    }
    /* a disabled child is not recomputed */ {
        reset_test_state();
        percentDefenseRows();
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList item(kExt | kRecompute | kDisabled, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &item, 2);
        item.ownerUnit = &iu;
        add_base_entry(&item, 31, 0, 100);
        add_full_entry(&item, 31, 0, 7);
        ex<Attach>(1254)(&pu, &item, 1);
        ex<Detach>(1255)(0, &item);
        CR_CHECK_EQ(fullv(item, 31), 7);
    }
    /* a child with damage stats marks its parent, a child without does not, and detach keeps the mark */ {
        reset_test_state();
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList plain(kExt, kItem, nullptr);
        FakeStatList dmg(kExt | kHasDamage, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit iu = make_unit(kItem, &plain, 2);
        FakeUnit du = make_unit(kItem, &dmg, 2);
        plain.ownerUnit = &iu;
        dmg.ownerUnit = &du;
        ex<Attach>(1254)(&pu, &plain, 1);
        CR_CHECK_EQ(top.flags & kParentHasDamage, 0u);
        ex<Attach>(1254)(&pu, &dmg, 1);
        CR_CHECK_EQ(top.flags & kParentHasDamage, kParentHasDamage);
        CR_CHECK_EQ(dmg.flags & kParentHasDamage, 0u);
        ex<Detach>(1255)(0, &dmg);
        CR_CHECK_EQ(top.flags & kParentHasDamage, kParentHasDamage);
    }
    /* the mark is set for a disabled or inactive child too, and other parent bits stay */ {
        reset_test_state();
        FakeStatList top(kExt | kTimed, kPlayer, nullptr);
        FakeStatList off(kExt | kHasDamage | kDisabled, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit ou = make_unit(kItem, &off, 2);
        off.ownerUnit = &ou;
        ex<Attach>(1254)(&pu, &off, 1);
        CR_CHECK_EQ(top.flags, kExt | kTimed | kParentHasDamage);

        FakeStatList top2(kExt, kPlayer, nullptr);
        FakeStatList idle(kExt | kHasDamage, kItem, nullptr);
        FakeUnit pu2 = make_unit(kPlayer, &top2);
        FakeUnit iu2 = make_unit(kItem, &idle, 2);
        idle.ownerUnit = &iu2;
        ex<Attach>(1254)(&pu2, &idle, 0);
        CR_CHECK_EQ(top2.flags & kParentHasDamage, kParentHasDamage);
    }
    /* a plain parent and a refused attach are not marked */ {
        reset_test_state();
        FakeStatList flat(0, kPlayer, nullptr);
        FakeStatList dmg(kExt | kHasDamage, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &flat);
        FakeUnit du = make_unit(kItem, &dmg, 2);
        dmg.ownerUnit = &du;
        ex<Attach>(1254)(&pu, &dmg, 1);
        CR_CHECK_EQ(flat.flags, 0u);

        FakeStatList top(kExt, kPlayer, nullptr);
        FakeUnit tu = make_unit(kPlayer, &top);
        ex<Attach>(1254)(&tu, &top, 1);
        CR_CHECK_EQ(top.flags, kExt);
    }
    /* with either flag constant unbound the parent is left alone */ {
        reset_test_state();
        ws::g_ws.c_SlParentHasDamage = 0;
        FakeStatList top(kExt, kPlayer, nullptr);
        FakeStatList dmg(kExt | kHasDamage, kItem, nullptr);
        FakeUnit pu = make_unit(kPlayer, &top);
        FakeUnit du = make_unit(kItem, &dmg, 2);
        dmg.ownerUnit = &du;
        ex<Attach>(1254)(&pu, &dmg, 1);
        CR_CHECK_EQ(top.flags, kExt);
    }
}

void test_skill_bonus() {
    /* every bonus stat is read with the row's minimum, as ReadWideUnitStat reads it */ {
        SkillBonusFixture f;
        FakeUnit owner = make_unit(kPlayer, &f.sl);
        f.sl.ownerUnit = &owner;
        g_isc_rows[127].flags |= kIscFlagFMin;
        g_isc_rows[127].minAccr = 3;
        add_full_entry(&f.sl, 127, 0, 1);
        CR_CHECK_EQ(f.bonus(), 3);
    }
    /* gate: only a skill no item owns takes the bonus; the charge count is irrelevant */ {
        SkillBonusFixture f;
        add_full_entry(&f.sl, 127, 0, 2);
        g_owner_item_id = 77;
        f.sk.quantity = -1;
        CR_CHECK_EQ(f.level(), 5);
        g_owner_item_id = -1;
        f.sk.quantity = 3;
        CR_CHECK_EQ(f.level(), 7);
        CR_CHECK_EQ(f.level(0xAAAAAAAA00000000ull), 5);
    }
    /* the sum starts from the stored bonus, and the flag returns it alone */ {
        SkillBonusFixture f;
        f.sk.bonusLevel = 4;
        add_full_entry(&f.sl, 127, 0, 2);
        g_states_on = {134};
        CR_CHECK_EQ(f.bonus(), 8);
        CR_CHECK_EQ(f.bonus(0x100u), 8);
        CR_CHECK_EQ(f.bonus(0xAAAAAA01u), 4);
        CR_CHECK_EQ(f.level(), 13);
        CR_CHECK_EQ(f.level(1, 0x100u), 13);
        CR_CHECK_EQ(f.level(1, 0xAAAAAA01u), 9);
        f.u.statList = nullptr;
        CR_CHECK_EQ(f.bonus(), 6);
        g_max_skill_level = 8;
        CR_CHECK_EQ(f.level(1, 1u), 8);
        f.sk.bonusLevel = -9;
        CR_CHECK_EQ(f.level(1, 1u), 0);
    }
    /* stat 97: own class is capped at 3, another class's player is not */ {
        SkillBonusFixture f;
        add_full_entry(&f.sl, 97, 20, 5);
        CR_CHECK_EQ(f.bonus(), 3);
        f.u.classId = 2;
        CR_CHECK_EQ(f.bonus(), 5);
    }
    /* stat 97: a unit without a player class is capped only when it has the skill itself */ {
        SkillBonusFixture f;
        add_full_entry(&f.sl, 97, 20, 5);
        f.u.type = kMonster;
        CR_CHECK_EQ(f.bonus(), 3);
        f.sk.baseLevel = 0;
        CR_CHECK_EQ(f.bonus(), 5);
    }
    /* stat 126 is read for the row's element */ {
        SkillBonusFixture f;
        add_full_entry(&f.sl, 126, 0, 7);
        add_full_entry(&f.sl, 126, 2, 1);
        CR_CHECK_EQ(f.bonus(), 0);
        f.row.elemental = 2;
        CR_CHECK_EQ(f.bonus(), 1);
    }
    /* a flagged monster takes its class from the lookup and gets the class and tab terms */ {
        SkillBonusFixture f;
        add_full_entry(&f.sl, 83, 1, 2);
        add_full_entry(&f.sl, 188, 9, 1);
        add_full_entry(&f.sl, 97, 20, 5);
        f.u.type = kMonster;
        f.u.classId = 400;
        f.u.flags = 0x40;
        g_unit_player_class = 1;
        CR_CHECK_EQ(f.bonus(), 6);
        g_unit_player_class = 2;
        CR_CHECK_EQ(f.bonus(), 5);
        g_unit_player_class = 8;
        CR_CHECK_EQ(f.bonus(), 3);
        g_unit_player_class = 1;
        f.u.flags = 0;
        CR_CHECK_EQ(f.bonus(), 3);
        f.u.type = kPlayer;
        f.u.classId = 2;
        f.u.flags = 0x40;
        CR_CHECK_EQ(f.bonus(), 5);
    }
    /* null unit or skill */ {
        SkillBonusFixture f;
        auto level = ex<int32_t (*)(void*, void*, int32_t, bool)>(1285);
        CR_CHECK_EQ(level(nullptr, &f.sk, 0, false), 0);
        CR_CHECK_EQ(level(nullptr, &f.sk, 1, true), 0);
        CR_CHECK_EQ(level(&f.u, nullptr, 1, false), 0);
        CR_CHECK_EQ((ex<int32_t (*)(void*, void*, bool)>(1286)(nullptr, &f.sk, true)), 0);
    }
}

/* ── §5 Skills, cooldowns, masteries, requirements, prices ───────────── */

void test_skills_family() {
    /* S1-S2 */ {
        reset_test_state();
        FakeSkillRow row{};
        row.charClass = 1;
        g_skill_desc.tab = 2;
        g_skill_rows[20] = &row;
        g_skill_id = 20;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 127, 0, 1);
        add_full_entry(&sl, 83, 1, 2);
        add_full_entry(&sl, 188, 9, 1);
        add_full_entry(&sl, 107, 20, 1);
        FakeUnit u = make_unit(kPlayer, &sl);
        u.classId = 1;
        FakeSkill sk{5, 0, &row};
        CR_CHECK_EQ((ex<int32_t (*)(void*, void*, bool)>(1286)(&u, &sk, false)), 5);
        auto lvl = ex<int32_t (*)(void*, void*, int32_t, bool)>(1285);
        CR_CHECK_EQ(lvl(&u, &sk, 1, false), 10);
        CR_CHECK_EQ(lvl(&u, &sk, 0, false), 5);
        g_max_skill_level = 20;
        sk.baseLevel = 18;
        CR_CHECK_EQ(lvl(&u, &sk, 1, false), 20);
    }
    /* S3, S3b, S3c */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto cdFn = ex<int32_t (*)(void*, int32_t, int32_t, void*)>(1287);
        CR_CHECK_EQ(cdFn(&u, 500, 9, nullptr), 2);
        CR_CHECK_EQ(g_set_state_id, 185);
        CR_CHECK_EQ(g_set_state_on, 1);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        CR_CHECK_EQ(g_create_flags, 0x10u);
        if (!g_created_lists.empty()) {
            FakeStatList* cd = g_created_lists[0];
            CR_CHECK_EQ(cd->stateId, 185);
            CR_CHECK_EQ(basev(*cd, 359, 9), 500);
            CR_CHECK(cd->parent == &sl);
            g_state_lists[185] = cd;
            CR_CHECK_EQ(cdFn(&u, 400, 12, nullptr), 1);
            CR_CHECK_EQ(basev(*cd, 359, 12), 400);
            CR_CHECK_EQ(cdFn(&u, 600, 13, nullptr), 0);
            CR_CHECK_EQ(basev(*cd, 359, 13), 600);
        }
        g_state_lists.clear();
        FakeUnit mu = make_unit(kMonster, &sl);
        CR_CHECK_EQ(cdFn(&mu, 500, 9, nullptr), 0);
        CR_CHECK_EQ(cdFn(&u, 0, 9, nullptr), 0);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
    }
    /* S4-S5 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList cd(0, kPlayer, nullptr);
        add_base_entry(&cd, 359, 9, 500);
        add_base_entry(&cd, 359, 12, 900);
        auto expire = ex<int32_t (*)(void*, void*, int32_t)>(1288);
        CR_CHECK_EQ(expire(&u, &cd, 600), 900);
        CR_CHECK(cd.baseStats.lookup(K(359, 9)) == nullptr);
        CR_CHECK_EQ(basev(cd, 359, 12), 900);
        CR_CHECK_EQ(g_set_state_id, -1);
        CR_CHECK_EQ(expire(&u, &cd, 1000), -1);
        CR_CHECK_EQ(cd.baseStats.count, 0);
        CR_CHECK_EQ(g_set_state_id, 185);
        CR_CHECK_EQ(g_set_state_on, 0);
    }
    /* S6 and N6: cooldown reports */ {
        reset_test_state();
        FakeGame game{0, 100};
        g_unit_game = &game;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeStatList cd(0, kPlayer, nullptr);
        add_base_entry(&cd, 359, 9, 500);
        g_state_lists[185] = &cd;
        ex<void (*)(uint8_t, void*)>(1317)(0, &u);
        CR_CHECK_EQ(g_cooldown_vec.count, 1);
        uint8_t expect[16] = {1, 0, 0, 0, 9, 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 0};
        CR_CHECK(g_cooldown_vec.count == 1 && std::memcmp(g_cooldown_vec.data[0].bytes, expect, 16) == 0);
        ex<void (*)(uint8_t, void*, int32_t)>(1318)(0, &u, 100);
        CR_CHECK_EQ(g_cooldown_vec.count, 2);
        uint8_t expectN6[16] = {1, 0, 0, 0, 9, 0, 0, 0, 0x90, 0x01, 0, 0, 0, 0, 0, 0};
        CR_CHECK(g_cooldown_vec.count == 2 && std::memcmp(g_cooldown_vec.data[1].bytes, expectN6, 16) == 0);
    }
    /* S7 */ {
        reset_test_state();
        FakeSkillRow row{};
        row.costMult = 1024;
        g_skill_rows[5] = &row;
        FakeStatList sl(kExt, kItem, nullptr);
        add_both(&sl, 204, (5u << 6) | 3u, (20 << 8) | 10);
        FakeUnit item = make_unit(kItem, &sl);
        CR_CHECK_EQ((ex<int32_t (*)(void*, int32_t)>(1325)(&item, 1)), 3);
    }
    /* S8 */ {
        reset_test_state();
        FakeAffixRow a1{12, 0, 0xff}, a2{30, 0, 0xff};
        g_affix_rows[1] = &a1;
        g_affix_rows[2] = &a2;
        FakeItemsRow irow{};
        irow.levelReq = 5;
        g_items_row = &irow;
        FakeItemData idata{};
        idata.quality = 5;
        idata.affixes[0] = 1;
        idata.affixes[1] = 2;
        FakeStatList sl(kExt, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &sl);
        item.itemData = &idata;
        auto req = ex<int32_t (*)(void*, void*)>(1295);
        CR_CHECK_EQ(req(&item, nullptr), 30);
        add_both(&sl, 92, 0, 4);
        CR_CHECK_EQ(req(&item, nullptr), 34);
    }
    /* S9-S11 */ {
        reset_test_state();
        FakeSkillRow row{};
        row.mana = 10;
        row.lvlMana = 2;
        FakeSkill sk{5, 1, &row};
        g_used_skill = &sk;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 8, 0, 100);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto afford = ex<int32_t (*)(void*)>(1373);
        CR_CHECK_EQ(afford(&u), 1);
        add_both(&sl, 8, 0, 17);
        CR_CHECK_EQ(afford(&u), 0);
        add_both(&sl, 8, 0, 18);
        CR_CHECK_EQ(afford(&u), 1);
        /* S10 */
        g_owner_item_id = 77;
        sk.quantity = 0;
        CR_CHECK_EQ(afford(&u), 0);
        sk.quantity = 2;
        CR_CHECK_EQ(afford(&u), 1);
        /* S11 */
        g_owner_item_id = -1;
        add_both(&sl, 6, 0, 500);
        add_both(&sl, 8, 0, 0);
        CR_CHECK_EQ(afford(&u), 0);
        g_states_on = {200};
        CR_CHECK_EQ(afford(&u), 1);
    }
    /* S12-S13 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 347, 10, 15);
        add_full_entry(&sl, 347, 11, 20);
        add_full_entry(&sl, 209, 12, 8);
        add_full_entry(&sl, 209, 13, 30);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeUnit item = make_unit(kItem, nullptr);
        g_item_match = {{&item, 10}, {&item, 12}, {&item, 13}};
        g_type_is = {{12, 2}};
        CR_CHECK_EQ((ex<int32_t (*)(void*, void*, void*, int32_t)>(1289)(&u, &item, nullptr, 2)), 15);
        int32_t matched = 0;
        CR_CHECK_EQ((ex<int32_t (*)(void*, void*, void*, int32_t, int32_t*)>(1290)(
            &u, &item, nullptr, 7, &matched)), 8);
        CR_CHECK_EQ(matched, 1);
    }
    /* S14 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 345, 1, 10);
        add_full_entry(&sl, 345, 2, 7);
        add_full_entry(&sl, 345, 3, 50);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_passive_types = {1, 2};
        CR_CHECK_EQ((ex<int32_t (*)(void*, uint32_t)>(1291)(&u, 345)), 17);
    }
    /* S15 */ {
        reset_test_state();
        auto propPrices = ex<void (*)(void*, int32_t*, int32_t*, int32_t*, uint32_t)>(1297);
        g_isc_rows[50].priceMultiply = 1024;
        g_isc_rows[52].priceMultiply = 4096;
        g_isc_rows[52].priceAdd = 500;
        FakeStatList sl(kExt, kItem, nullptr);
        add_base_entry(&sl, 50, 0, 3);
        add_full_entry(&sl, 50, 0, 13);
        add_both(&sl, 52, 0, 7);
        add_full_entry(&sl, 600, 0, 9);
        add_full_entry(&sl, 32768, 0, 9);
        FakeUnit item = make_unit(kItem, &sl, 0x12345678u);
        item.classId = 0x24681357;
        int32_t a = 100, b = 200, c = 300;
        propPrices(&item, &a, &b, &c, 1);
        CR_CHECK_EQ(item.type, kItem);
        CR_CHECK_EQ(item.classId, 0x24681357);
        CR_CHECK_EQ(item.id, 0x12345678u);
        CR_CHECK(item.statList == &sl);
        CR_CHECK_EQ(a, 1100);
        CR_CHECK_EQ(b, 2200);
        CR_CHECK_EQ(c, 3300);

        int32_t a0 = 100, b0 = 200, c0 = 300;
        propPrices(&item, &a0, &b0, &c0, 0);
        propPrices(nullptr, &a0, &b0, &c0, 1);
        propPrices(&item, nullptr, &b0, &c0, 1);
        propPrices(&item, &a0, nullptr, &c0, 1);
        propPrices(&item, &a0, &b0, nullptr, 1);
        FakeUnit noListItem = make_unit(kItem, nullptr, 99u);
        propPrices(&noListItem, &a0, &b0, &c0, 1);
        FakeStatList slPlain(0, kItem, nullptr);
        add_base_entry(&slPlain, 50, 0, 10);
        FakeUnit plainItem = make_unit(kItem, &slPlain, 100u);
        propPrices(&plainItem, &a0, &b0, &c0, 1);
        CR_CHECK(a0 == 100 && b0 == 200 && c0 == 300);
        CR_CHECK_EQ(item.type, kItem);
        CR_CHECK_EQ(item.classId, 0x24681357);
        CR_CHECK_EQ(item.id, 0x12345678u);

        g_isc_rows[55].priceMultiply = 100;
        g_isc_rows[55].priceAdd = 100;
        FakeStatList slNeg(kExt, kItem, nullptr);
        add_full_entry(&slNeg, 55, 0, -5);
        FakeUnit itemNeg = make_unit(kItem, &slNeg);
        int32_t an = 100, bn = 100, cn = 100;
        propPrices(&itemNeg, &an, &bn, &cn, 1);
        CR_CHECK_EQ(an, 152);
        CR_CHECK_EQ(bn, 152);
        CR_CHECK_EQ(cn, 152);

        g_isc_rows[58].priceMultiply = 1024;
        g_isc_rows[58].priceAdd = 50;
        g_isc_rows[58].valShift = 8;
        FakeStatList slSh(kExt, kItem, nullptr);
        add_full_entry(&slSh, 58, 0, 2560);
        FakeUnit itemSh = make_unit(kItem, &slSh);
        int32_t aSh = 100, bSh = 200, cSh = 300;
        propPrices(&itemSh, &aSh, &bSh, &cSh, 2);
        CR_CHECK_EQ(aSh, 625);
        CR_CHECK_EQ(bSh, 1225);
        CR_CHECK_EQ(cSh, 1825);
    }
    /* S15b */ {
        reset_test_state();
        auto propPrices = ex<void (*)(void*, int32_t*, int32_t*, int32_t*, uint32_t)>(1297);
        g_isc_rows[51].priceMode = 4;
        g_isc_rows[51].priceMultiply = 1024;
        g_time.minOut = 6;
        g_time.maxOut = 14;
        FakeStatList sl4(kExt, kItem, nullptr);
        add_full_entry(&sl4, 51, 0, 0x1234);
        FakeUnit item4 = make_unit(kItem, &sl4, 0x55AA55AAu);
        item4.classId = 77;
        int32_t a4 = 100, b4 = 200, c4 = 300;
        propPrices(&item4, &a4, &b4, &c4, 1);
        CR_CHECK_EQ(g_time.valueCalls, 1);
        CR_CHECK_EQ(g_time.lastPacked, 0x1234u);
        CR_CHECK_EQ(a4, 1100);
        CR_CHECK_EQ(b4, 2200);
        CR_CHECK_EQ(c4, 3300);
        CR_CHECK_EQ(item4.type, kItem);
        CR_CHECK_EQ(item4.classId, 77);
        CR_CHECK_EQ(item4.id, 0x55AA55AAu);

        g_isc_rows[51].priceAdd = 500;
        g_time.minOut = -5;
        g_time.maxOut = 2;
        int32_t an4 = 100, bn4 = 100, cn4 = 100;
        propPrices(&item4, &an4, &bn4, &cn4, 1);
        CR_CHECK_EQ(an4, 500);
        CR_CHECK_EQ(bn4, 500);
        CR_CHECK_EQ(cn4, 500);
    }
    /* S15c */ {
        reset_test_state();
        auto propPrices = ex<void (*)(void*, int32_t*, int32_t*, int32_t*, uint32_t)>(1297);
        FakeSkillRow sr1{};
        sr1.costMult = 2048;
        sr1.costAdd = 40;
        g_skill_rows[5] = &sr1;
        g_isc_rows[53].priceMode = 1;
        FakeStatList sl1(kExt, kItem, nullptr);
        add_full_entry(&sl1, 53, 5, 4);
        add_full_entry(&sl1, 53, 999, 4);
        add_full_entry(&sl1, 53, 32768, 4);
        FakeUnit item1 = make_unit(kItem, &sl1);
        int32_t a1 = 100, b1 = 100, c1 = 100;
        propPrices(&item1, &a1, &b1, &c1, 1);
        CR_CHECK_EQ(a1, 940);
        CR_CHECK_EQ(b1, 340);
        CR_CHECK_EQ(c1, 940);

        FakeSkillRow sr2{};
        sr2.costMult = 2048;
        sr2.costAdd = 20;
        g_skill_rows[7] = &sr2;
        uint32_t chargeLayer = (7u << 6) | 4u;
        for (uint8_t m : {uint8_t{2}, uint8_t{3}}) {
            g_isc_rows[54].priceMode = m;
            FakeStatList sl2(kExt, kItem, nullptr);
            add_full_entry(&sl2, 54, chargeLayer, 999);
            FakeUnit item2 = make_unit(kItem, &sl2);
            int32_t a2 = 100, b2 = 200, c2 = 300;
            propPrices(&item2, &a2, &b2, &c2, 2);
            CR_CHECK_EQ(a2, 510);
            CR_CHECK_EQ(b2, 410);
            CR_CHECK_EQ(c2, 1510);
            g_data_tables.layerShift = 0;
            int32_t aBad = 100, bBad = 200, cBad = 300;
            propPrices(&item2, &aBad, &bBad, &cBad, 2);
            CR_CHECK(aBad == 100 && bBad == 200 && cBad == 300);
            g_data_tables.layerShift = 6;
        }

        g_isc_rows[56].priceMode = 0;
        g_isc_rows[56].priceMultiply = 1024;
        g_isc_rows[56].priceAdd = 10;
        FakeStatList slOv(kExt, kItem, nullptr);
        add_full_entry(&slOv, 56, 0, 1);
        FakeUnit itemOv = make_unit(kItem, &slOv);
        int32_t aOv = 70000, bOv = 500, cOv = 1000;
        propPrices(&itemOv, &aOv, &bOv, &cOv, 1);
        CR_CHECK_EQ(aOv, 139642);
        CR_CHECK_EQ(bOv, 510);
        CR_CHECK_EQ(cOv, 1010);

        int32_t aBd = 65535, bBd = 500, cBd = 1000;
        propPrices(&itemOv, &aBd, &bBd, &cBd, 1);
        CR_CHECK_EQ(aBd, 131080);
        CR_CHECK_EQ(bBd, 1010);
        CR_CHECK_EQ(cBd, 2010);

        FakeSkillRow srOv{};
        srOv.costMult = 1024;
        srOv.costAdd = 0;
        g_skill_rows[8] = &srOv;
        g_isc_rows[57].priceMode = 1;
        FakeStatList slOv1(kExt, kItem, nullptr);
        add_full_entry(&slOv1, 57, 8, 1);
        FakeUnit itemOv1 = make_unit(kItem, &slOv1);
        int32_t aOv1 = 70000, bOv1 = 5000, cOv1 = 1000;
        propPrices(&itemOv1, &aOv1, &bOv1, &cOv1, 1);
        CR_CHECK_EQ(aOv1, 139632);
        CR_CHECK_EQ(bOv1, 6024);
        CR_CHECK_EQ(cOv1, 1000);
    }
    /* S16-S17 */ {
        reset_test_state();
        FakeSkillRow row{};
        row.costMult = 512;
        row.costAdd = 10;
        g_skill_rows[5] = &row;
        FakeItemsRow irow{};
        irow.itemType = 7;
        g_items_row = &irow;
        FakeItemTypesRow trow{99, 0};
        g_item_types_row = &trow;
        FakeStatList sl(kExt, kItem, nullptr);
        add_full_entry(&sl, 107, 5, 2);
        FakeUnit item = make_unit(kItem, &sl);
        auto prices = ex<void (*)(void*, int32_t*, int32_t*, int32_t*, int32_t)>(1296);
        int32_t a = 100, b = 0, c = 0;
        prices(&item, &a, &b, &c, 2);
        CR_CHECK(a == 100 && b == 0 && c == 0);
        trow.value = 0;
        prices(&item, &a, &b, &c, 2);
        CR_CHECK_EQ(a, 190);
    }
    /* S18 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_full_entry(&sl, 348, 0, 5);
        add_full_entry(&sl, 348, 1, 10);
        add_full_entry(&sl, 348, 2, 3);
        FakeUnit u = make_unit(kPlayer, &sl);
        FakeInventory inv{0};
        u.inventory = &inv;
        FakeUnit left = make_unit(kItem, nullptr), right = make_unit(kItem, nullptr);
        g_hand_items[0] = &left;
        g_hand_items[1] = &right;
        g_item_match = {{&left, 1}, {&right, 2}};
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1292)(&u), 10);
    }
    /* S19 */ {
        reset_test_state();
        FakeItemsRow irow{};
        irow.durability = 10;
        g_items_row = &irow;
        FakeItemData idata{};
        idata.flags = 0x1;
        FakeStatList isl(kExt, kItem, nullptr);
        add_both(&isl, 73, 0, 100);
        add_both(&isl, 72, 0, 50);
        FakeUnit item = make_unit(kItem, &isl);
        item.itemData = &idata;
        FakeInventory inv{0};
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &psl);
        u.inventory = &inv;
        g_equipped[3] = &item;
        using RepairFn = int32_t (*)(void*, void*, int16_t, int32_t, void*, void (*)(void*, void*, void*));
        auto fn = ex<RepairFn>(1340);
        CR_CHECK_EQ(fn(nullptr, &u, 0, 0, nullptr, nullptr), 25);
        CR_CHECK_EQ(g_repair_cost_calls.size(), 1u);
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1293)(&item), 0);
        FakeItemTypesRow trow{0, 1};
        g_item_types_row = &trow;
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1293)(&item), 1);
        CR_CHECK_EQ(ex<int32_t (*)(void*)>(1294)(&item), 1);
        add_both(&isl, 72, 0, 100);
        CR_CHECK_EQ(fn(nullptr, &u, 0, 0, nullptr, nullptr), 0);
        CR_CHECK_EQ(g_repair_cost_calls.size(), 1u);
        /* Stack refill passes item (not player u) to StackRefillContext */
        irow.maxStack = 20;
        add_both(&isl, 70, 0, 5);
        g_stack_refill_result = 1;
        CR_CHECK_EQ(fn(nullptr, &u, 0, 0, nullptr, nullptr), 25);
        CR_CHECK(g_stack_refill_last_arg == &item);
        CR_CHECK_EQ(g_repair_cost_calls.size(), 2u);
    }
    /* S19b: the export takes six arguments; the seventh stack slot is never called */ {
        reset_test_state();
        FakeItemsRow irow{};
        irow.durability = 10;
        g_items_row = &irow;
        FakeItemData idata{};
        idata.flags = 0x1;
        FakeItemTypesRow trow{0, 1};
        g_item_types_row = &trow;
        FakeStatList isl(kExt, kItem, nullptr);
        add_both(&isl, 73, 0, 100);
        add_both(&isl, 72, 0, 50);
        FakeUnit item = make_unit(kItem, &isl);
        item.itemData = &idata;
        FakeInventory inv{0};
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &psl);
        u.inventory = &inv;
        g_equipped[3] = &item;
        static int32_t poisonCalls;
        poisonCalls = 0;
        auto poison = +[](void*, void*, int32_t, void*, int16_t, int32_t) -> int32_t {
            ++poisonCalls;
            return 1000000;
        };
        static std::vector<std::array<void*, 3>> afterCalls;
        afterCalls.clear();
        auto after = +[](void* priceCtx, void* it, void* unit) {
            afterCalls.push_back({priceCtx, it, unit});
        };
        using SevenFn = int32_t (*)(void*, void*, int16_t, int32_t, void*, void (*)(void*, void*, void*),
                                    int32_t (*)(void*, void*, int32_t, void*, int16_t, int32_t));
        auto fn7 = ex<SevenFn>(1340);
        int priceCtx = 0, cbCtx = 0;
        CR_CHECK_EQ(fn7(&priceCtx, &u, -3, 77, &cbCtx, after, poison), 25);
        CR_CHECK_EQ(poisonCalls, 0);
        CR_CHECK_EQ(g_repair_cost_calls.size(), 1u);
        if (!g_repair_cost_calls.empty()) {
            const RepairCostCall& c = g_repair_cost_calls[0];
            CR_CHECK(c.unit == &u);
            CR_CHECK(c.item == &item);
            CR_CHECK_EQ(c.arg, 77);
            CR_CHECK(c.cbCtx == &cbCtx);
            CR_CHECK_EQ(c.mode, -3);
            CR_CHECK_EQ(c.kind, 1);
        }
        CR_CHECK_EQ(afterCalls.size(), 1u);
        if (!afterCalls.empty()) {
            CR_CHECK(afterCalls[0][0] == &priceCtx);
            CR_CHECK(afterCalls[0][1] == &item);
            CR_CHECK(afterCalls[0][2] == &u);
        }
        CR_CHECK_EQ(fn7(&priceCtx, nullptr, 0, 0, nullptr, after, poison), 0);
        u.inventory = nullptr;
        CR_CHECK_EQ(fn7(&priceCtx, &u, 0, 0, nullptr, after, poison), 0);
        CR_CHECK_EQ(poisonCalls, 0);
    }
}

/* ── §7 Combat and missile ───────────────────────────────────────────── */

void test_combat_family() {
    /* M1-M2 */ {
        reset_test_state();
        FakeStatList msl(0, kMissile, nullptr);
        FakeUnit missile = make_unit(kMissile, &msl);
        FakeDamageBlock db{};
        db.statBase[0] = 10;
        db.statBase[1] = 20;
        db.statBase[4] = 35;
        db.statBase[5] = 40;
        db.statBase[15] = 1;
        auto fn = ex<int32_t (*)(void*, void*, void*, int32_t)>(1298);
        CR_CHECK_EQ(fn(nullptr, &missile, &db, 5), 1);
        CR_CHECK_EQ(basev(msl, 12), 5);
        CR_CHECK_EQ(basev(msl, 21), 10);
        CR_CHECK_EQ(basev(msl, 22), 20);
        CR_CHECK_EQ(basev(msl, 315), 35);
        CR_CHECK_EQ(basev(msl, 50), 40);
        CR_CHECK_EQ(basev(msl, 326), 1);
        FakeStatList nsl(0, kPlayer, nullptr);
        FakeUnit nonmissile = make_unit(kPlayer, &nsl);
        CR_CHECK_EQ(fn(nullptr, &nonmissile, &db, 5), 0);
        CR_CHECK_EQ(nsl.baseStats.count, 0);
    }
    /* M3-M4 */ {
        reset_test_state();
        FakeStatList dsl(kExt, kPlayer, nullptr);
        add_both(&dsl, 6, 0, 1024);
        add_both(&dsl, 7, 0, 2048);
        FakeUnit def = make_unit(kPlayer, &dsl);
        FakeStatList asl(0, kPlayer, nullptr);
        FakeUnit atk = make_unit(kPlayer, &asl);
        FakeDamageBlock db{};
        auto fn = ex<uint64_t (*)(void*, void*, void*, void*)>(1312);
        CR_CHECK_EQ(fn(&atk, nullptr, &def, &db), 256u);
        CR_CHECK_EQ(basev(dsl, 6), 768);
        CR_CHECK_EQ(fullv(dsl, 6), 768);
        CR_CHECK_EQ(fn(nullptr, nullptr, &def, &db), 0u);
        CR_CHECK_EQ(basev(dsl, 6), 768);

        /* Stat 36 physical resistance: 50% halves CB, >100% caps at 100%, negative ignored */
        add_both(&dsl, 6, 0, 1000);
        add_both(&dsl, 36, 0, 50);
        CR_CHECK_EQ(fn(&atk, nullptr, &def, &db), 125u);
        CR_CHECK_EQ(basev(dsl, 6), 875);

        add_both(&dsl, 6, 0, 1000);
        add_both(&dsl, 36, 0, 150);
        CR_CHECK_EQ(fn(&atk, nullptr, &def, &db), 0u);
        CR_CHECK_EQ(basev(dsl, 6), 1000);

        add_both(&dsl, 6, 0, 1000);
        add_both(&dsl, 36, 0, -50);
        CR_CHECK_EQ(fn(&atk, nullptr, &def, &db), 250u);
        CR_CHECK_EQ(basev(dsl, 6), 750);
    }
    /* M5-M6: crushing-blow log gating */ {
        reset_test_state();
        auto logFn = ex<void (*)(void*, void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t)>(1313);
        FakeStatList asl(0, kMonster, nullptr), dsl(0, kMonster, nullptr);
        FakeUnit atk = make_unit(kMonster, &asl), def = make_unit(kMonster, &dsl);
        ws::g_ws.debugLevel = 0;
        logFn(nullptr, &atk, &def, 4, 256, 0, 256, 1);
        CR_CHECK_EQ(g_log_calls, 0);
        ws::g_ws.debugLevel = 2;
        logFn(nullptr, &atk, &def, 4, 256, 0, 256, 1);
        CR_CHECK_EQ(g_log_calls, 0);
        ws::g_ws.debugLevel = 1;
        logFn(nullptr, &atk, &def, 4, 256, 0, 256, 1);
        CR_CHECK_EQ(g_log_calls, 2);
        ws::g_ws.debugLevel = 0;
    }
    /* M7-M9: snapshot. The game's serialiser object is not bound yet, so
     * 1315 records nothing and leaves the object untouched, and 1316 says it
     * cannot read a snapshot. */ {
        reset_test_state();
        FakeGame game{0, 10};
        auto cap = ex<int32_t (*)(void*, void*, uint64_t)>(1315);
        g_snapshot_src = {{K(7, 0), 200, 0}, {K(6, 0), 100, 0}};
        unsigned char writer[64];
        std::memset(writer, 0xA5, sizeof(writer));
        unsigned char writerBefore[sizeof(writer)];
        std::memcpy(writerBefore, writer, sizeof(writer));
        /* M7 */
        CR_CHECK_EQ(cap(&game, writer, 0), 0);
        CR_CHECK(std::memcmp(writer, writerBefore, sizeof(writer)) == 0);
        /* M8 */
        auto draw = ex<void (*)(void*, void*, void*)>(1316);
        g_ui_lines.clear();
        draw(nullptr, writer, writer);
        CR_CHECK(g_ui_lines.size() == 1 && g_ui_lines[0] == "Unable to read stat snapshot.");
        CR_CHECK(std::memcmp(writer, writerBefore, sizeof(writer)) == 0);
        g_ui_lines.clear();
        /* M9 */
        CR_CHECK_EQ(cap(nullptr, writer, 0), 0);
    }
}

/* ── §9 Charges and item properties ──────────────────────────────────── */

struct ChargeFixture {
    FakeSkillRow srow{};
    FakeItemData idata{};
    FakeStatList itemList{kExt, static_cast<uint32_t>(kItem), nullptr};
    FakeStatList holder{kChargeHolder, static_cast<uint32_t>(kItem), nullptr};
    FakeUnit item{};
    FakeGame game{0, 0};
    ChargeFixture(int32_t value) {
        g_skill_rows[54] = &srow;
        item = make_unit(kItem, &itemList, 33);
        item.itemData = &idata;
        itemList.ownerUnit = &item;
        holder.ownerUnit = &item;
        add_base_entry(&holder, 204, 3465, value);
        ex<AttachFn>(1254)(&item, &holder, 1);
    }
};

bool decode_item_pkt(const std::vector<uint8_t>& p, uint32_t* id, uint32_t* flag,
                     uint32_t* stat, uint32_t* value, uint32_t* layer) {
    if (p.size() < 2 || p[0] != 62 || p[1] != p.size()) return false;
    TBits b{p.data() + 2, 0};
    *id = b.varuint();
    *flag = b.read(1);
    *stat = b.read(16);
    *value = b.varuint();
    *layer = b.read(32);
    return true;
}

void test_charges_family() {
    /* C1-C3 */ {
        reset_test_state();
        ChargeFixture f((15 << 8) | 3);
        CR_CHECK_EQ(fullv(f.itemList, 204, 3465), (15 << 8) | 3);
        auto hasCh = ex<HasChFn>(1326);
        int32_t allFull = -1;
        CR_CHECK_EQ(hasCh(&f.item, &allFull), 1);
        CR_CHECK_EQ(allFull, 0);
        /* C2 */
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit player = make_unit(kPlayer, &psl);
        g_current_client = &g_client;
        auto refill = ex<int32_t (*)(void*, void*, void*)>(1332);
        CR_CHECK_EQ(refill(&f.game, &player, &f.item), 1);
        CR_CHECK_EQ(basev(f.holder, 204, 3465), (15 << 8) | 15);
        CR_CHECK_EQ(fullv(f.itemList, 204, 3465), (15 << 8) | 15);
        CR_CHECK_EQ(g_send_to_client_called, 1);
        /* C3 */
        CR_CHECK_EQ(hasCh(&f.item, &allFull), 1);
        CR_CHECK_EQ(allFull, 1);
        CR_CHECK_EQ(refill(&f.game, &player, &f.item), 0);
    }
    /* C4: invalid split */ {
        reset_test_state();
        ChargeFixture f((15 << 8) | 3);
        g_data_tables.layerShift = 9;
        g_data_tables.layerMask = 511;
        uint32_t cur = 7;
        void* l = &cur;
        CR_CHECK_EQ(ex<FindChFn>(1324)(&f.item, 54, 9, &cur, &l), 0);
        CR_CHECK(cur == 0 && l == nullptr);
        CR_CHECK_EQ(ex<SetChFn>(1323)(&f.item, 54, 9, 10), 0);
        CR_CHECK_EQ((ex<int32_t (*)(void*, int32_t)>(1325)(&f.item, 1)), 0);
        CR_CHECK_EQ((ex<int32_t (*)(void*, void*, void*)>(1332)(&f.game, nullptr, &f.item)), 0);
        CR_CHECK_EQ(basev(f.holder, 204, 3465), (15 << 8) | 3);
    }
    /* C5-C7 */ {
        reset_test_state();
        ChargeFixture f((15 << 8) | 3);
        auto find = ex<FindChFn>(1324);
        uint32_t cur = 0;
        void* l = nullptr;
        CR_CHECK_EQ(find(&f.item, 54, 9, &cur, &l), 1);
        CR_CHECK_EQ(cur, 3u);
        CR_CHECK(l == &f.holder);
        /* C6 */
        cur = 99;
        l = &cur;
        CR_CHECK_EQ(find(&f.item, 54, 0, &cur, &l), 0);
        CR_CHECK(cur == 0 && l == nullptr);
        cur = 99;
        l = &cur;
        CR_CHECK_EQ(find(&f.item, 54, 64, &cur, &l), 0);
        CR_CHECK(cur == 0 && l == nullptr);
        /* C7 */
        CR_CHECK_EQ(ex<SetChFn>(1323)(&f.item, 54, 9, 40), 1);
        CR_CHECK_EQ(basev(f.holder, 204, 3465), (15 << 8) | 15);
    }
    /* C8-C9: consume a charge */ {
        reset_test_state();
        ChargeFixture f((15 << 8) | 3);
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit player = make_unit(kPlayer, &psl);
        FakeSkill sk{9, 3, &f.srow};
        g_used_skill = &sk;
        g_skill_id = 54;
        g_owner_item_id = 33;
        g_find_server_unit = &f.item;
        g_current_client = &g_client;
        auto consume = ex<int32_t (*)(void*, void*, int32_t, int32_t)>(1328);
        CR_CHECK_EQ(consume(&f.game, &player, 54, 9), 1);
        CR_CHECK_EQ(basev(f.holder, 204, 3465), (15 << 8) | 2);
        CR_CHECK_EQ(g_send_to_client_called, 1);
        uint32_t id = 0, flag = 0, stat = 0, value = 0, layer = 0;
        CR_CHECK(decode_item_pkt(g_last_sent_packet, &id, &flag, &stat, &value, &layer));
        CR_CHECK(id == 33 && flag == 1 && stat == 204);
        CR_CHECK(value == static_cast<uint32_t>((15 << 8) | 2) && layer == 3465);
        /* C9 */
        add_base_entry(&f.holder, 204, 3465, (15 << 8) | 0);
        g_send_to_client_called = 0;
        CR_CHECK_EQ(consume(&f.game, &player, 54, 9), 0);
        CR_CHECK_EQ(g_send_to_client_called, 0);
        CR_CHECK_EQ(basev(f.holder, 204, 3465), 15 << 8);
    }
    /* C10: mana path */ {
        reset_test_state();
        FakeGame game{0, 0};
        FakeStatList psl(kExt, kPlayer, nullptr);
        add_both(&psl, 8, 0, 25);
        FakeUnit player = make_unit(kPlayer, &psl);
        g_skill_mana_cost = 10;
        auto consume = ex<int32_t (*)(void*, void*, int32_t, int32_t)>(1328);
        CR_CHECK_EQ(consume(&game, &player, 3, 1), 1);
        CR_CHECK_EQ(basev(psl, 8), 15);
        CR_CHECK_EQ(fullv(psl, 8), 15);
        add_both(&psl, 8, 0, 5);
        CR_CHECK_EQ(consume(&game, &player, 3, 1), 0);
        CR_CHECK_EQ(basev(psl, 8), 5);
    }
    /* C11-C12: charged property */ {
        reset_test_state();
        FakeSkillRow srow{};
        g_skill_rows[54] = &srow;
        FakeItemData idata{};
        FakeStatList isl(kExt, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &isl, 33);
        item.itemData = &idata;
        auto assign = ex<PropFn>(1321);
        FakeProperty p{54, 0, 9};
        CR_CHECK_EQ(assign(0, nullptr, nullptr, &item, &p, 0, 204, 0, 0, 0, kChargeHolder), 5);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        if (!g_created_lists.empty()) {
            CR_CHECK_EQ(basev(*g_created_lists[0], 204, 3465), 1283);
            CR_CHECK(g_created_lists[0]->parent == &isl);
        }
        CR_CHECK_EQ(fullv(isl, 204, 3465), 1283);
        /* C12 */
        FakeProperty p12{54, -8, 4};
        CR_CHECK_EQ(assign(0, nullptr, nullptr, &item, &p12, 0, 204, 0, 0, 0, kChargeHolder), 12);
        auto direct = ex<int32_t (*)(uint8_t, void*, void*, void*, const void*, int32_t, int32_t,
                                     int32_t, uint32_t)>(1322);
        CR_CHECK_EQ(direct(0, nullptr, nullptr, &item, &p12, 204, 0, 0, kChargeHolder), 1);
    }
    /* C13-C14: wide property stream */ {
        reset_test_state();
        g_isc_rows[204].saveBits = 16;
        g_isc_rows[204].saveParamBits = 1;
        FakeItemData idata{};
        FakeStatList isl(kExt, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &isl);
        item.itemData = &idata;
        FakeStatList target(0, kItem, nullptr);
        uint8_t buf[16] = {};
        TWriter w{buf, 0};
        w.write(204, 16);
        w.write(3465, 32);
        w.write(777, 16);
        w.write(65535, 16);
        FakeBitStream r{buf, 80, 0, 0, 0};
        ol::cr::tl_item_read.wide = true;
        auto readProps = ex<ReadPropsFn>(1320);
        CR_CHECK(readProps(&item, &target, &r, 100));
        CR_CHECK_EQ(basev(target, 204, 3465), 777);
        CR_CHECK(r.byteCursor == 10 && r.bitCursor == 0 && r.error == 0);
        CR_CHECK(!ol::cr::tl_item_read.failed);
        /* C14: no terminator */
        FakeStatList target2(0, kItem, nullptr);
        FakeBitStream r2{buf, 64, 0, 0, 0};
        ol::cr::tl_read_context = &g_read_ctx;
        CR_CHECK(!readProps(&item, &target2, &r2, 100));
        CR_CHECK_EQ(target2.baseStats.count, 0);
        CR_CHECK_EQ(r2.error, 1);
        CR_CHECK(r2.byteCursor == 0 && r2.bitCursor == 0);
        CR_CHECK(ol::cr::tl_item_read.failed);
        CR_CHECK(g_read_ctx.failed);
        CR_CHECK(!readProps(nullptr, &target2, &r2, 100));
        CR_CHECK(!readProps(&item, nullptr, &r2, 100));
        CR_CHECK(!readProps(&item, &target2, nullptr, 100));
        FakeUnit player = make_unit(kPlayer, &isl);
        CR_CHECK(!readProps(&player, &target2, &r2, 100));
        ol::cr::tl_item_read = {};
        ol::cr::tl_read_context = nullptr;
    }
    /* C15 */ {
        reset_test_state();
        FakeRenderOut out;
        std::memset(&out, 0xEE, sizeof(out));
        ex<void (*)(uint8_t, char*, int32_t, void*, void*, int32_t, int32_t*, const void*,
                    void*, uint8_t)>(1341)(0, nullptr, 0, nullptr, nullptr, 0, nullptr, nullptr,
                                           &out, 0);
        CR_CHECK_EQ(out.done, 0);
        for (uint8_t byte : out.head) CR_CHECK_EQ(byte, 0xEE);
        for (uint8_t byte : out.tail) CR_CHECK_EQ(byte, 0xEE);
    }
    /* C16 */ {
        reset_test_state();
        ChargeFixture f(15 << 8);
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit player = make_unit(kPlayer, &psl);
        FakeSkill sk{9, 0, &f.srow};
        g_used_skill = &sk;
        g_skill_id = 54;
        g_owner_item_id = 33;
        g_skill_flags = 0x100 | 0x1;
        g_find_server_unit = &f.item;
        g_unit_game = &f.game;
        ex<UnitFn>(1329)(&player);
        CR_CHECK_EQ(g_set_skill_flags, 0x1);
        CR_CHECK_EQ(g_granted_calls, 1);
        CR_CHECK(g_granted_args[0] == 33 && g_granted_args[1] == 54 && g_granted_args[2] == 9);
        CR_CHECK(g_granted_args[3] == 0 && g_granted_args[4] == 1);
    }
    /* C17: triggered property */ {
        reset_test_state();
        FakeSkillRow srow{};
        g_skill_rows[10] = &srow;
        g_isc_rows[100].valShift = 3;
        FakeItemData idata{};
        FakeStatList isl(kExt, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &isl, 33);
        item.itemData = &idata;
        FakeProperty p{10, 5, 0};
        CR_CHECK_EQ(ex<PropFn>(1327)(0, nullptr, nullptr, &item, &p, 0, 100, 0, 0, 0, kChargeHolder), 5);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        if (!g_created_lists.empty())
            CR_CHECK_EQ(basev(*g_created_lists[0], 100, (10u << 6) | 13u), 40);
    }
    /* C18-C19: item stat report */ {
        reset_test_state();
        g_isc_names[0] = "str";
        g_isc_names[1] = "life";
        FakeStatList isl(0, kItem, nullptr);
        add_base_entry(&isl, 0, 0, 10);
        add_base_entry(&isl, 1, 0, 50);
        FakeUnit item = make_unit(kItem, &isl);
        auto report = ex<int32_t (*)(void*, void*, char*, size_t)>(1319);
        char buf[30];
        std::memset(buf, 'x', sizeof(buf));
        std::memcpy(buf, "prefix\0padding", 15);
        CR_CHECK_EQ(report(nullptr, &item, buf, sizeof(buf)), 1);
        CR_CHECK(std::strcmp(buf, "prefixstr 10\nlife 50") == 0);
        char small[10] = "ab";
        CR_CHECK_EQ(report(nullptr, &item, small, sizeof(small)), 0);
        CR_CHECK(std::strcmp(small, "abstr 10\n") == 0);
        /* C19 */
        CR_CHECK_EQ(report(nullptr, &item, nullptr, 30), 0);
        char noNul[4] = {'a', 'b', 'c', 'd'};
        CR_CHECK_EQ(report(nullptr, &item, noNul, sizeof(noNul)), 0);
    }
}

/* ── §10 Wire formats and §8 notifications ───────────────────────────── */

std::vector<uint8_t> encode_p1(uint32_t unitId, uint32_t stat, int32_t value) {
    reset_test_state();
    FakeStatList sl(0, kItem, nullptr);
    FakeUnit item = make_unit(kItem, &sl, unitId);
    ex<SendFn>(1330)(&g_client, &item, 1, stat, value, 0);
    return g_last_sent_packet;
}

void test_wire_family() {
    auto send = ex<SendFn>(1330);
    auto recv = ex<RecvFn>(1333);
    /* P1 */ {
        reset_test_state();
        FakeStatList sl(0, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &sl, 5);
        CR_CHECK_EQ(send(&g_client, &item, 1, 72, 40, 0), 11);
        CR_CHECK_EQ(g_send_to_client_called, 1);
        CR_CHECK_EQ(g_last_sent_packet.size(), 11u);
        CR_CHECK(g_last_sent_packet.size() == 11 && g_last_sent_packet[0] == 62 &&
                 g_last_sent_packet[1] == 11);
        uint32_t id = 0, flag = 0, stat = 0, value = 0, layer = 0;
        CR_CHECK(decode_item_pkt(g_last_sent_packet, &id, &flag, &stat, &value, &layer));
        CR_CHECK(id == 5 && flag == 1 && stat == 72 && value == 40 && layer == 0);
        CR_CHECK(g_last_sent_packet.size() == 11 && (g_last_sent_packet[10] & 0xF8) == 0);
    }
    /* P2 */ {
        auto p = encode_p1(70000, 72, 40);
        CR_CHECK(p.size() >= 7);
        TBits b{p.data() + 2, 0};
        CR_CHECK_EQ(b.read(1), 1u);
        CR_CHECK_EQ(b.read(1), 1u);
        CR_CHECK_EQ(b.read(32), 70000u);
    }
    /* P3-P6: receive */ {
        auto pkt = encode_p1(5, 72, 0);
        reset_test_state();
        FakeStatList sl(kExt, kItem, nullptr);
        add_both(&sl, 72, 0, 5);
        FakeUnit item = make_unit(kItem, &sl, 5);
        FakeUnit player = make_unit(kPlayer, nullptr, 99);
        g_find_unit = &item;
        g_local_player = &player;
        /* P3: last padding bit set */
        std::vector<uint8_t> p3 = pkt;
        p3.back() = static_cast<uint8_t>(p3.back() | 0x80);
        recv(p3.data());
        CR_CHECK_EQ(basev(sl, 72), 5);
        CR_CHECK_EQ(g_appearance_changed, 0);
        /* P4: byte 1 = 12 while the packet is 11 bytes (one zero byte of slack
         * keeps the read inside the allocation) */
        std::vector<uint8_t> p4 = pkt;
        p4.push_back(0);
        p4[1] = 12;
        recv(p4.data());
        CR_CHECK_EQ(basev(sl, 72), 5);
        CR_CHECK_EQ(g_appearance_changed, 0);
        /* P6: valid packet, durability 5 → 0, broken state changes; passes client (local player) */
        recv(pkt.data());
        CR_CHECK(sl.baseStats.lookup(K(72, 0)) == nullptr);
        CR_CHECK_EQ(fullv(sl, 72), 0);
        CR_CHECK_EQ(g_appearance_changed, 1);
        CR_CHECK(g_appearance_last_arg == &player);
    }
    /* P5 */ {
        reset_test_state();
        FakeStatList sl(0, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &sl, 5);
        CR_CHECK_EQ(send(&g_client, &item, 1, 32768, 1, 0), 0);
        CR_CHECK_EQ(g_send_to_client_called, 0);
    }
    /* P7-P9: state-stat send / receive */ {
        reset_test_state();
        g_isc_rows[0].sendBits = 8;
        g_isc_rows[0].afterSendWidths = 0xFF;
        FakeStatList sl(kExt, kMonster, nullptr);
        sl.stateBits[0] = 1u << 9;
        FakeUnit u = make_unit(kMonster, &sl, 7);
        FakeStatList mod(0, kMonster, nullptr);
        mod.stateId = 9;
        add_base_entry(&mod, 0, 0, 5);
        g_state_lists[9] = &mod;
        auto sendAll = ex<StateSendFn>(1334);
        CR_CHECK_EQ(sendAll(&u, &g_client), 1);
        const std::vector<uint8_t> p7 = {0xA8, 0x01, 0x0E, 0x09, 0x00, 0x07, 0x00, 0x00,
                                         0x00, 0x00, 0x00, 0x05, 0xFF, 0xFF};
        CR_CHECK_EQ(g_send_to_client_called, 1);
        CR_CHECK(g_last_sent_packet == p7);
        /* P8, first with every flag bit but Signed set: unsigned clamp to 0 */
        g_isc_rows[0].flags = ~kIscFlagSigned;
        g_isc_rows[0].sendBits = 4;
        add_base_entry(&mod, 0, 0, -20);
        CR_CHECK_EQ(sendAll(&u, &g_client), 1);
        CR_CHECK(g_last_sent_packet.size() >= 12);
        {
            TBits ub{g_last_sent_packet.data() + 9, 0};
            CR_CHECK_EQ(ub.read(16), 0u);
            CR_CHECK_EQ(ub.read(4), 0u);
        }
        g_isc_rows[0].flags = kIscFlagSigned;
        CR_CHECK_EQ(sendAll(&u, &g_client), 1);
        CR_CHECK(g_last_sent_packet.size() >= 12);
        TBits b{g_last_sent_packet.data() + 9, 0};
        CR_CHECK_EQ(b.read(16), 0u);
        uint32_t raw = b.read(4);
        int32_t v = (raw & 8u) ? static_cast<int32_t>(raw | ~0xFu) : static_cast<int32_t>(raw);
        CR_CHECK_EQ(v, -8);
        CR_CHECK_EQ(b.read(16), 0xFFFFu);
        /* P9: receive P7 on a unit with no state-9 list */
        g_isc_rows[0].flags = 0;
        g_isc_rows[0].sendBits = 8;
        g_state_lists.clear();
        FakeStatList rsl(kExt, kMonster, nullptr);
        FakeUnit ru = make_unit(kMonster, &rsl, 7);
        g_find_client_unit = &ru;
        ex<RecvFn>(1336)(p7.data());
        CR_CHECK_EQ(g_state_begin_called, 1);
        CR_CHECK_EQ(g_state_end_called, 1);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        if (!g_created_lists.empty()) {
            CR_CHECK_EQ(g_created_lists[0]->stateId, 9);
            CR_CHECK_EQ(basev(*g_created_lists[0], 0, 0), 5);
            CR_CHECK(g_created_lists[0]->parent == &rsl);
        }
        CR_CHECK_EQ(fullv(rsl, 0), 5);
        CR_CHECK_EQ(g_client_refresh_called, 0);
        g_isc_rows[0].flags = kIscFlagClientRefresh;
        ex<RecvFn>(1336)(p7.data());
        CR_CHECK_EQ(g_client_refresh_called, 1);
    }
    /* P10: nonzero padding bit after the run */ {
        reset_test_state();
        g_isc_rows[0].sendBits = 7;
        FakeStatList rsl(kExt, kMonster, nullptr);
        FakeUnit ru = make_unit(kMonster, &rsl, 7);
        g_find_client_unit = &ru;
        uint8_t pkt[14] = {0xA8, 0x01, 0x0E, 0x09, 0x00, 0x07, 0x00, 0x00, 0x00};
        TWriter w{pkt + 9, 0};
        w.write(0, 16);
        w.write(5, 7);
        w.write(0xFFFF, 16);
        CR_CHECK_EQ(w.pos, 39);
        uint8_t bad[14];
        std::memcpy(bad, pkt, 14);
        bad[13] = static_cast<uint8_t>(bad[13] | 0x80);
        ex<RecvFn>(1336)(bad);
        CR_CHECK_EQ(g_state_begin_called, 0);
        CR_CHECK_EQ(g_state_end_called, 0);
        CR_CHECK(g_created_lists.empty());
        ex<RecvFn>(1336)(pkt);
        CR_CHECK_EQ(g_state_begin_called, 1);
    }
    /* P11-P13: monster stat section */ {
        reset_test_state();
        FakeStatList sl(kExt, kMonster, nullptr);
        FakeUnit u = make_unit(kMonster, &sl, 3);
        auto append = ex<SectionFn>(1338);
        auto readSec = ex<SectionFn>(1339);
        uint8_t wbuf[64] = {};
        FakeBitStream w{wbuf, 512, 0, 0, 0};
        CR_CHECK_EQ(append(&u, &w), 1);
        CR_CHECK(w.byteCursor == 0 && w.bitCursor == 1);
        CR_CHECK_EQ(wbuf[0] & 1, 0);
        /* P12 */
        g_isc_rows[40].flags |= kIscFlagSendOther;
        g_isc_rows[40].sendBits = 8;
        FakeStatList mon(kMonSection, kMonster, nullptr);
        add_base_entry(&mon, 40, 3, 9);
        g_find_modifier_result = &mon;
        uint8_t fbuf[64];
        std::memset(fbuf, 0xFF, sizeof(fbuf));
        FakeBitStream w2{fbuf, 512, 0, 0, 0};
        CR_CHECK_EQ(append(&u, &w2), 0);
        CR_CHECK(w2.byteCursor == 0 && w2.bitCursor == 0);
        CR_CHECK_EQ(fbuf[0], 0xFF);
        g_find_modifier_result = nullptr;
        /* P13 */
        FakeBitStream r{wbuf, 8, 0, 0, 0};
        CR_CHECK_EQ(readSec(&u, &r), 1);
        CR_CHECK(g_created_lists.empty());
        CR_CHECK(r.byteCursor == 1 && r.bitCursor == 0);
        /* Round trip with one included entry. */
        FakeStatList mon2(kMonSection, kMonster, nullptr);
        add_base_entry(&mon2, 40, 0, 9);
        g_find_modifier_result = &mon2;
        uint8_t rbuf[8] = {};
        FakeBitStream w3{rbuf, 64, 0, 0, 0};
        CR_CHECK_EQ(append(&u, &w3), 1);
        CR_CHECK_EQ(w3.byteCursor * 8 + w3.bitCursor, 1 + 16 + 8 + 16);
        g_find_modifier_result = nullptr;
        FakeBitStream r3{rbuf, 48, 0, 0, 0};
        CR_CHECK_EQ(readSec(&u, &r3), 1);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        if (!g_created_lists.empty()) {
            CR_CHECK_EQ(basev(*g_created_lists[0], 40, 0), 9);
            CR_CHECK(g_created_lists[0]->parent == &sl);
        }
    }
    /* P14-P16: monster spawn validation */ {
        constexpr int32_t kHeaderStart = 8;
        auto validate = ex<ValidateFn>(1337);
        FakeUnit player = make_unit(kPlayer, nullptr, 1);
        player.dataCtx = 3;
        auto bitlen = [](uint32_t v) { int32_t n = 0; for (; v; v >>= 1) ++n; return n; };
        struct Spec {
            uint8_t counts[16] = {};
            int32_t classId = 7;
            bool aSet = false, bSet = false, dSet = false, eSet = false, fSet = false, gSet = false;
            int32_t listLen = 0;
        };
        // Builds the packet the way the game reads it: header, an empty section, then padding.
        auto build = [&](const Spec& sp, uint8_t* pkt) {
            std::memset(pkt, 0, 64);
            pkt[0] = 0xAC;
            pkt[3] = static_cast<uint8_t>(sp.classId & 0xFF);
            pkt[4] = static_cast<uint8_t>((sp.classId >> 8) & 0xFF);
            TWriter w{pkt + kHeaderStart, 0};
            w.write(0xA, 4);
            w.write(sp.aSet, 1);
            if (sp.aSet)
                for (int32_t i = 0; i < 16; ++i)
                    w.write(0x1, sp.counts[i] > 2 ? bitlen(sp.counts[i] - 1u) : 1);
            w.write(sp.bSet, 1);
            if (sp.bSet) {
                w.write(0, 2);
                w.write(sp.dSet, 1);
                w.write(0, 4);
                if (sp.dSet) w.write(0xBEEF, 16);
                for (int32_t i = 0; i < sp.listLen; ++i) w.write(0x11, 8);
                if (sp.listLen < 10) w.write(0, 8);
                w.write(0x1234, 16);
                w.write(sp.eSet, 1);
                if (sp.eSet) w.write(0xCAFEF00D, 32);
            }
            w.write(sp.fSet, 1);
            if (sp.fSet) { w.write(1, 2); w.write(2, 2); w.write(5, 4); w.write(1, 1); }
            w.write(sp.gSet, 1);
            if (sp.gSet) w.write(0x12345678, 31);
            w.write(0, 1);
            const int32_t bytes = (w.pos + 7) / 8;
            pkt[1] = static_cast<uint8_t>(kHeaderStart + bytes);
            return kHeaderStart + bytes;
        };
        uint8_t pkt[64];
        Spec simple;

        reset_test_state();
        g_local_player = &player;
        g_class_row_present = true;
        build(simple, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        CR_CHECK_EQ(g_class_row_lookups.size(), 1u);
        if (g_class_row_lookups.size() == 1) {
            CR_CHECK_EQ(g_class_row_lookups[0].first, 3);
            CR_CHECK_EQ(g_class_row_lookups[0].second, 7);
        }
        /* the data context comes from the launch parameters when there is no local player */
        g_local_player = nullptr;
        CR_CHECK_EQ(validate(pkt), 0);
        g_launch_params_present = true;
        g_launch_params.dataCtx = 5;
        g_class_row_lookups.clear();
        CR_CHECK_EQ(validate(pkt), 1);
        if (g_class_row_lookups.size() == 1) CR_CHECK_EQ(g_class_row_lookups[0].first, 5);
        g_local_player = &player;
        /* P15: wrong packet id and bad lengths */
        uint8_t p15[64];
        std::memcpy(p15, pkt, sizeof(p15));
        p15[0] = 0x00;
        CR_CHECK_EQ(validate(p15), 0);
        std::memcpy(p15, pkt, sizeof(p15));
        p15[1] = 8;
        CR_CHECK_EQ(validate(p15), 0);
        p15[1] = 201;
        CR_CHECK_EQ(validate(p15), 0);
        /* a dirty padding bit, and a header cut short */
        std::memcpy(p15, pkt, sizeof(p15));
        p15[pkt[1] - 1] |= 0x80;
        CR_CHECK_EQ(validate(p15), 0);
        std::memcpy(p15, pkt, sizeof(p15));
        p15[1] = pkt[1] - 1;
        CR_CHECK_EQ(validate(p15), 0);
        /* P16: the class must be below the MonStats count and not negative */
        Spec cls = simple;
        cls.classId = 99;
        build(cls, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        cls.classId = 100;
        build(cls, pkt);
        CR_CHECK_EQ(validate(pkt), 0);
        cls.classId = 0xFFFF;
        build(cls, pkt);
        CR_CHECK_EQ(validate(pkt), 0);
        g_data_tables.monStatsCount = 0;
        cls.classId = 0;
        build(cls, pkt);
        CR_CHECK_EQ(validate(pkt), 0);
        g_data_tables.monStatsCount = 100;
        /* the component counts set the width of sixteen fields */
        Spec counts;
        counts.aSet = true;
        const uint8_t widths[16] = {0, 1, 2, 3, 4, 5, 8, 9, 16, 17, 100, 255, 3, 3, 2, 7};
        std::memcpy(counts.counts, widths, 16);
        std::memcpy(g_class_row.componentCounts, widths, 16);
        build(counts, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        std::memcpy(p15, pkt, sizeof(p15));
        p15[1] = pkt[1] - 1;
        CR_CHECK_EQ(validate(p15), 0);
        g_class_row_present = false;
        CR_CHECK_EQ(validate(pkt), 0);
        g_class_row_present = true;
        CR_CHECK_EQ(validate(pkt), 1);
        g_class_row.componentCounts[0] = 255;
        CR_CHECK_EQ(validate(pkt), 0);
        g_class_row.componentCounts[0] = widths[0];
        /* the optional blocks */
        Spec b = simple;
        b.bSet = true;
        build(b, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        b.dSet = b.eSet = true;
        b.listLen = 3;
        build(b, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        b.listLen = 10;
        build(b, pkt);
        CR_CHECK_EQ(validate(pkt), 0);
        b.listLen = 9;
        build(b, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        Spec fg = simple;
        fg.fSet = fg.gSet = true;
        build(fg, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
        std::memcpy(p15, pkt, sizeof(p15));
        p15[1] = pkt[1] - 1;
        CR_CHECK_EQ(validate(p15), 0);
        /* the whole header at once */
        Spec all = counts;
        all.bSet = all.dSet = all.eSet = all.fSet = all.gSet = true;
        all.listLen = 4;
        build(all, pkt);
        CR_CHECK_EQ(validate(pkt), 1);
    }
    /* P17: changed-state send */ {
        reset_test_state();
        g_isc_rows[31].sendBits = 8;
        FakeStatList sl(kExt, kPlayer, nullptr);
        sl.stateBits[0] = 1u << 9;
        sl.stateBits[8] = (1u << 9) | (1u << 10) | (1u << 11);
        g_states_rows[10].flags = 1;
        FakeUnit u = make_unit(kPlayer, &sl, 7);
        FakeStatList mod(0, kPlayer, nullptr);
        mod.stateId = 9;
        add_base_entry(&mod, 31, 0, 50);
        g_state_lists[9] = &mod;
        CR_CHECK_EQ(ex<StateSendFn>(1335)(&u, &g_client), 1);
        const std::vector<uint8_t> p17 = {0xA8, 0x00, 0x0E, 0x09, 0x00, 0x07, 0x00, 0x00,
                                          0x00, 0x1F, 0x00, 0x32, 0xFF, 0xFF};
        CR_CHECK_EQ(g_send_to_client_called, 1);
        CR_CHECK(g_last_sent_packet == p17);
        CR_CHECK_EQ(g_send_state_off_called, 1);
        CR_CHECK_EQ(g_last_state_off_id, 11);
        CR_CHECK_EQ(sl.stateBits[8], (1u << 9) | (1u << 10) | (1u << 11));
        CR_CHECK_EQ(sl.stateBits[0], 1u << 9);

        g_states_row_count = 513;
        g_send_to_client_called = 0;
        g_send_state_off_called = 0;
        CR_CHECK_EQ(ex<StateSendFn>(1335)(&u, &g_client), 0);
        CR_CHECK_EQ(g_send_to_client_called, 0);
        CR_CHECK_EQ(g_send_state_off_called, 0);
    }
    /* P18 */ {
        reset_test_state();
        FakeStatList sl(kExt, kItem, nullptr);
        add_both(&sl, 72, 0, 50);
        FakeUnit item = make_unit(kItem, &sl, 5);
        auto assignSend = ex<int32_t (*)(void*, void*, int32_t, uint32_t, int32_t, uint32_t)>(1331);
        CR_CHECK(assignSend(&item, &g_client, 1, 72, 100, 0) != 0);
        CR_CHECK_EQ(basev(sl, 72), 100);
        CR_CHECK_EQ(g_send_to_client_called, 1);
        uint32_t id = 0, flag = 0, stat = 0, value = 0, layer = 0;
        CR_CHECK(decode_item_pkt(g_last_sent_packet, &id, &flag, &stat, &value, &layer));
        CR_CHECK(id == 5 && flag == 1 && stat == 72 && value == 100 && layer == 0);
    }
    /* N1-N2: client notifications */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto client = ex<StatCbFn>(1299);
        client(nullptr, &u, nullptr, K(89, 0), 0, 50);
        CR_CHECK_EQ(g_light_radius_value, 50);
        client(nullptr, &u, nullptr, K(90, 0), 5, 0);
        CR_CHECK_EQ(g_light_color_r, 0xFFFFFF >> 16);
        CR_CHECK_EQ(g_light_color_g, 0xFFFFFF >> 8);
        /* Case 204: splits charge layer via data_tables.layer_shift_word / charge_layer_mask */
        FakeSkillRow srow204{};
        g_skill_rows[54] = &srow204;
        FakeStatList isl(kExt, kItem, nullptr);
        uint32_t chargeLayer = (54u << 6) | 9u;
        add_both(&isl, 204, chargeLayer, (15 << 8) | 5);
        FakeUnit srcItem = make_unit(kItem, &isl, 77);
        g_item_owner = &u;
        client(nullptr, &u, &srcItem, K(204, chargeLayer), 0, (15 << 8) | 5);
        CR_CHECK_EQ(g_granted_calls, 1);
        CR_CHECK_EQ(g_granted_args[0], 77);
        CR_CHECK_EQ(g_granted_args[1], 54);
        CR_CHECK_EQ(g_granted_args[2], 9);
        CR_CHECK_EQ(g_granted_args[3], 5);
        CR_CHECK_EQ(g_granted_args[4], 0);
    }
    /* N3-N5: server notifications */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        g_current_client = &g_client;
        FakeSkillRow srow{};
        srow.charClass = 99;
        g_skill_rows[5] = &srow;
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(97, 5), 1, 0);
        CR_CHECK_EQ(g_remove_skill_called, 1);
        CR_CHECK_EQ(g_skill_sync_called, 1);
        server(nullptr, &u, nullptr, K(98, 42), 0, 3);
        CR_CHECK_EQ(g_set_state_id, 42);
        CR_CHECK_EQ(g_set_state_on, 1);
        server(nullptr, &u, nullptr, K(98, 42), 3, 0);
        CR_CHECK_EQ(g_set_state_id, 42);
        CR_CHECK_EQ(g_set_state_on, 0);
        server(nullptr, &u, nullptr, K(83, 0), 0, 1);
        CR_CHECK(g_recalc_skills_called);
    }
    /* N7: a max vital change rescales the current value through the base-set path */ {
        reset_test_state();
        g_isc_rows[6].flags |= kIscFlagQueueChanged;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 6, 0, 1000 << 8);
        add_both(&sl, 8, 0, 100);
        add_both(&sl, 10, 0, 50 << 8);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(7, 0), 1000 << 8, 1030 << 8);
        CR_CHECK_EQ(basev(sl, 6), 1030 << 8);
        CR_CHECK(!sl.changedKeys.contains(K(6, 0)));
        CR_CHECK(g_stat_gain_called);
        CR_CHECK_EQ(g_stat_gain_delta, 30 << 8);
        server(nullptr, &u, nullptr, K(9, 0), 100, 200);
        CR_CHECK_EQ(basev(sl, 8), 78);
        server(nullptr, &u, nullptr, K(11, 0), 40 << 8, 45 << 8);
        CR_CHECK_EQ(basev(sl, 10), 45 << 8);
        server(nullptr, &u, nullptr, K(11, 0), 45 << 8, 45 << 8);
        CR_CHECK_EQ(basev(sl, 10), 45 << 8);
        server(nullptr, &u, nullptr, K(7, 0), 0, 500 << 8);
        CR_CHECK_EQ(basev(sl, 6), 1030 << 8);
    }
    /* N8: current 0 stays 0; a scaled value below 2 becomes 1 */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 10, 0, 3);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(7, 0), 1000 << 8, 2000 << 8);
        CR_CHECK_EQ(basev(sl, 6), 0);
        server(nullptr, &u, nullptr, K(11, 0), 1000, 100);
        CR_CHECK_EQ(basev(sl, 10), 1);
    }
    /* N9: a decrease of current is vetoed like any base set */ {
        reset_test_state();
        g_block_decrease_map[6] = 1;
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 6, 0, 800 << 8);
        FakeUnit u = make_unit(kPlayer, &sl);
        ex<StatCbFn>(1301)(nullptr, &u, nullptr, K(7, 0), 1000 << 8, 500 << 8);
        CR_CHECK_EQ(basev(sl, 6), 800 << 8);
    }
    /* N10: a scaled value of 2^31 or more becomes 1, then is capped at new */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        add_both(&sl, 6, 0, 1 << 30);
        add_both(&sl, 8, 0, 1 << 30);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(7, 0), 256, 1024);
        CR_CHECK_EQ(basev(sl, 6), 1);
        server(nullptr, &u, nullptr, K(9, 0), 1, 0x7FFFFFFF);
        CR_CHECK_EQ(basev(sl, 8), 1);
    }
    /* N11: stat 98 toggles state from positive layer only; other stats and non-positive layers do not */ {
        reset_test_state();
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(98, 0), 0, 1);
        CR_CHECK_EQ(g_set_state_id, -1);
        server(nullptr, &u, nullptr, K(98, 0xFFFFFFFFu), 0, 1);
        CR_CHECK_EQ(g_set_state_id, -1);
        server(nullptr, &u, nullptr, K(200, 42), 0, 3);
        CR_CHECK_EQ(g_set_state_id, -1);
        server(nullptr, &u, nullptr, K(7, 42), 100 << 8, 200 << 8);
        CR_CHECK_EQ(g_set_state_id, -1);
        server(nullptr, &u, nullptr, K(98, 55), 0, -2);
        CR_CHECK_EQ(g_set_state_id, 55);
        CR_CHECK_EQ(g_set_state_on, 1);
        server(nullptr, &u, nullptr, K(98, 55), -2, 0);
        CR_CHECK_EQ(g_set_state_id, 55);
        CR_CHECK_EQ(g_set_state_on, 0);
    }
    /* N12: monster max life change updates stat 74 via MonsterCalcHpRegen (monStatsRow at offset 0) */ {
        reset_test_state();
        static_assert(offsetof(FakeMonsterData, monStatsRow) == 0);
        FakeMonStatsRow msRow{0, 5};
        FakeMonsterData md{&msRow};
        FakeStatList sl(kExt, kMonster, nullptr);
        FakeUnit u = make_unit(kMonster, &sl);
        u.itemData = &md;
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &u, nullptr, K(7, 0), 0, 120 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 1);
        CR_CHECK_EQ(g_regen_last_max_hp, 120 << 8);
        CR_CHECK_EQ(g_regen_last_regen, 5);
        CR_CHECK_EQ(basev(sl, 74), 600);
    }
    /* N13: non-monster or non-stat-7 or null MonsterData/MonStats row does not update stat 74 */ {
        reset_test_state();
        FakeMonStatsRow msRow{0, 5};
        FakeMonsterData md{&msRow};
        FakeStatList psl(kExt, kPlayer, nullptr);
        FakeUnit player = make_unit(kPlayer, &psl);
        player.itemData = &md;
        auto server = ex<StatCbFn>(1301);
        server(nullptr, &player, nullptr, K(7, 0), 0, 100 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 0);
        CR_CHECK_EQ(basev(psl, 74), 0);

        FakeStatList msl(kExt, kMonster, nullptr);
        FakeUnit mon = make_unit(kMonster, &msl);
        mon.itemData = &md;
        server(nullptr, &mon, nullptr, K(9, 0), 0, 100 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 0);
        CR_CHECK_EQ(basev(msl, 74), 0);

        mon.itemData = nullptr;
        server(nullptr, &mon, nullptr, K(7, 0), 0, 100 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 0);
        CR_CHECK_EQ(basev(msl, 74), 0);

        FakeMonsterData mdNull{nullptr};
        mon.itemData = &mdNull;
        server(nullptr, &mon, nullptr, K(7, 0), 0, 100 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 0);
        CR_CHECK_EQ(basev(msl, 74), 0);
    }
}

/* ── 1211 (saves) → game decoder → 1320 ──────────────────────────────── */

void* g_nested_item = nullptr;
void* g_nested_list = nullptr;
FakeBitStream* g_nested_stream = nullptr;

uint32_t nested_decode_item(void*, const uint8_t*, int64_t, int32_t, void**, uint32_t, int32_t*) {
    ex<ReadPropsFn>(1320)(g_nested_item, g_nested_list, g_nested_stream, 100);
    return 10;
}

void test_decode_item_shares_wide_state() {
    reset_test_state();
    ol::cr::Bindings saves_bindings;
    saves_bindings.set_fn("game.fn.DecodeItem.original",
                          reinterpret_cast<void (*)(void)>(&nested_decode_item));
    ol::cr::ExportTable saves_exports;
    ol::cr::saves::ol_cr_register_saves(saves_exports.get(), saves_bindings.get());
    using DecodeFn = uint32_t (*)(void*, const uint8_t*, int64_t, int32_t, void**, uint32_t, int32_t*);
    auto decode = reinterpret_cast<DecodeFn>(ol_cr_export_table_find_by_ordinal(saves_exports.get(), 1211));
    CR_CHECK(decode != nullptr);
    if (!decode) return;

    g_isc_rows[204].saveBits = 16;
    g_isc_rows[204].saveParamBits = 1;
    FakeItemData idata{};
    FakeStatList isl(kExt, kItem, nullptr);
    FakeUnit item = make_unit(kItem, &isl);
    item.itemData = &idata;
    uint8_t stream[16] = {};
    TWriter w{stream, 0};
    w.write(204, 16);
    w.write(3465, 32);
    w.write(777, 16);
    w.write(65535, 16);
    const uint8_t wide_item[12] = {0x10, 0x00, 0x88, 0x00, 0x05};

    FakeStatList target(0, kItem, nullptr);
    FakeBitStream r{stream, 80, 0, 0, 0};
    g_nested_item = &item;
    g_nested_list = &target;
    g_nested_stream = &r;
    int32_t error = 0;
    void* out = nullptr;
    CR_CHECK_EQ(decode(nullptr, wide_item, 12, 0, &out, 105, &error), 10u);
    CR_CHECK_EQ(error, 0);
    CR_CHECK_EQ(basev(target, 204, 3465), 777);
    CR_CHECK(!ol::cr::tl_item_read.wide);

    /* A property stream 1320 rejects fails the whole decode. */
    FakeStatList target2(0, kItem, nullptr);
    FakeBitStream truncated{stream, 64, 0, 0, 0};
    g_nested_list = &target2;
    g_nested_stream = &truncated;
    ol::cr::tl_read_context = &g_read_ctx;
    CR_CHECK_EQ(decode(nullptr, wide_item, 12, 0, &out, 105, &error), 0u);
    CR_CHECK_EQ(error, 1);
    CR_CHECK(g_read_ctx.failed);
    reset_test_state();
}


/* ── Wide array layout and the game allocator (V-WL-*) ──────────────── */

std::vector<std::string> g_error_lines;
void stub_LogError(const char* line) { g_error_lines.emplace_back(line); }

uint64_t entry_key(const WideVec& v, int64_t i) { return v.data[i].key; }

void test_layout_family() {
    /* V-WL-1: the layout is {data, count, capacity} in 24 bytes, and a
     * poison bucket is 160 bytes with eight inline entries. */
    CR_CHECK_EQ(static_cast<int>(sizeof(WideVec)), 24);
    CR_CHECK_EQ(static_cast<int>(offsetof(WideVec, count)), 8);
    CR_CHECK_EQ(static_cast<int>(offsetof(WideVec, capacity)), 16);
    CR_CHECK_EQ(static_cast<int>(sizeof(KeySet)), 24);
    CR_CHECK_EQ(static_cast<int>(sizeof(PoisonSources)), 24);
    CR_CHECK_EQ(static_cast<int>(sizeof(PoisonBucket)), 0xa0);

    /* V-WL-2: a base array in storage it does not own (negative capacity)
     * fills in place, then moves to a block from the game allocator. The
     * inline storage is never freed; an owned block is freed on the next
     * growth. Growth is 1.5x, and never less than one more element. */
    {
        reset_test_state();
        FakeStatList sl(0, kPlayer, nullptr);
        WideEntry inlineBuf[2]{};
        sl.baseStats.data = inlineBuf;
        sl.baseStats.count = 0;
        sl.baseStats.capacity = kCapacityNotOwned | 2;
        auto setFn = ex<SetListFn>(1246);
        const int64_t allocs = g_alloc.allocs, frees = g_alloc.frees;

        CR_CHECK_EQ(setFn(0, &sl, 5, 50, 0), 1);
        CR_CHECK_EQ(setFn(0, &sl, 1, 10, 0), 1);
        CR_CHECK(sl.baseStats.data == inlineBuf);
        CR_CHECK_EQ(g_alloc.allocs, allocs);
        CR_CHECK_EQ(inlineBuf[0].value, 10);
        CR_CHECK_EQ(inlineBuf[1].value, 50);

        CR_CHECK_EQ(setFn(0, &sl, 3, 30, 0), 1);
        CR_CHECK(sl.baseStats.data != inlineBuf);
        CR_CHECK_EQ(g_alloc.allocs, allocs + 1);
        CR_CHECK_EQ(static_cast<int64_t>(g_alloc.lastBytes), 3 * 16);
        CR_CHECK_EQ(static_cast<int64_t>(g_alloc.lastAlign), 16);
        CR_CHECK_EQ(g_alloc.frees, frees);
        CR_CHECK_EQ(sl.baseStats.count, 3);
        CR_CHECK_EQ(sl.baseStats.capacity, 3);
        CR_CHECK(entry_key(sl.baseStats, 0) == make_key(1, 0));
        CR_CHECK(entry_key(sl.baseStats, 1) == make_key(3, 0));
        CR_CHECK(entry_key(sl.baseStats, 2) == make_key(5, 0));
        CR_CHECK_EQ(basev(sl, 3), 30);

        CR_CHECK_EQ(setFn(0, &sl, 7, 70, 0), 1);
        CR_CHECK_EQ(g_alloc.allocs, allocs + 2);
        CR_CHECK_EQ(static_cast<int64_t>(g_alloc.lastBytes), 4 * 16);
        CR_CHECK_EQ(g_alloc.frees, frees + 1);
        CR_CHECK_EQ(sl.baseStats.capacity, 4);

        CR_CHECK_EQ(setFn(0, &sl, 9, 90, 0), 1);
        CR_CHECK_EQ(sl.baseStats.capacity, 6);
        CR_CHECK_EQ(basev(sl, 1), 10);
        CR_CHECK_EQ(basev(sl, 9), 90);
    }

    /* V-WL-3: lookups search the whole 64-bit count. */
    {
        reset_test_state();
        FakeStatList sl(0, kPlayer, nullptr);
        for (uint32_t s = 0; s < 40; ++s) add_base_entry(&sl, s, 0, static_cast<int32_t>(s) + 100);
        CR_CHECK_EQ(sl.baseStats.count, 40);
        CR_CHECK_EQ(basev(sl, 0), 100);
        CR_CHECK_EQ(basev(sl, 39), 139);
        CR_CHECK(sl.baseStats.lookup(make_key(40, 0)) == nullptr);
    }

    /* V-WL-4: the changed-key set grows through the game allocator and
     * stays sorted. */
    {
        KeySet ks{};
        const int64_t allocs = g_alloc.allocs, frees = g_alloc.frees;
        ks.insert(make_key(9, 0));
        ks.insert(make_key(2, 0));
        ks.insert(make_key(5, 1));
        ks.insert(make_key(2, 0));
        CR_CHECK_EQ(ks.count, 3);
        CR_CHECK(ks.keys[0] == make_key(2, 0));
        CR_CHECK(ks.keys[1] == make_key(5, 1));
        CR_CHECK(ks.keys[2] == make_key(9, 0));
        CR_CHECK_EQ(g_alloc.allocs, allocs + 3);
        CR_CHECK_EQ(g_alloc.frees, frees + 2);
        ks.free_mem();
        CR_CHECK_EQ(g_alloc.frees, frees + 3);
    }

    /* V-WL-5: growing the bucket array keeps each bucket's inline entries
     * in that bucket's own buffer, and moves an owned block by pointer. */
    {
        PoisonSources ps{};
        PoisonBucket& first = ps.ensure_bucket(11);
        CR_CHECK(first.entries.data == first.inlineEntries);
        CR_CHECK(first.entries.capacity == (kCapacityNotOwned | kPoisonInline));
        first.entries.insert_at(0) = WideEntry{make_key(3, 0), 33, 0};
        PoisonBucket& second = ps.ensure_bucket(12);
        for (int64_t i = 0; i < kPoisonInline + 1; ++i)
            second.entries.insert_at(i) = WideEntry{make_key(static_cast<uint32_t>(i), 0), static_cast<int32_t>(i), 0};
        CR_CHECK(second.entries.data != second.inlineEntries);
        WideEntry* secondBlock = second.entries.data;
        for (int32_t id = 13; id < 20; ++id) ps.ensure_bucket(id);
        PoisonBucket* moved1 = ps.find_bucket(11);
        PoisonBucket* moved2 = ps.find_bucket(12);
        CR_CHECK(moved1 != nullptr && moved2 != nullptr);
        CR_CHECK(moved1->entries.data == moved1->inlineEntries);
        CR_CHECK_EQ(moved1->entries.count, 1);
        CR_CHECK_EQ(moved1->entries.data[0].value, 33);
        CR_CHECK(moved2->entries.data == secondBlock);
        CR_CHECK_EQ(moved2->entries.count, kPoisonInline + 1);
        CR_CHECK_EQ(ps.count, 9);
        ps.free_mem();
        CR_CHECK_EQ(ps.count, 0);
    }
    reset_test_state();
}

/* V-WL-6: with a required layout binding missing, registration logs it
 * once and every list write is refused without touching the list. */
void test_layout_fail_closed() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.field.StatList.baseStats", nullptr);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    bool namedBlocker = false;
    for (const auto& line : g_error_lines)
        if (line.find("Wide stats are disabled: game.field.StatList.baseStats") != std::string::npos)
            namedBlocker = true;
    CR_CHECK(namedBlocker);

    FakeStatList sl(0, kPlayer, nullptr);
    unsigned char before[sizeof(FakeStatList)];
    std::memcpy(before, static_cast<void*>(&sl), sizeof(before));
    auto setFn = reinterpret_cast<SetListFn>(ol_cr_export_table_find_by_ordinal(exports.get(), 1246));
    CR_CHECK(setFn != nullptr);
    if (setFn) CR_CHECK_EQ(setFn(0, &sl, 5, 50, 0), 0);
    CR_CHECK(std::memcmp(before, static_cast<void*>(&sl), sizeof(before)) == 0);
    std::vector<std::string>().swap(g_error_lines);
}

static int count_lines_with(const char* needle) {
    int n = 0;
    for (const auto& line : g_error_lines)
        if (line.find(needle) != std::string::npos) ++n;
    return n;
}

/* V-WL-7: an unbound field never touches the object. Reads give zero,
 * writes are dropped, and the first touch logs the name once. */
void test_unbound_field() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.field.ItemStatCost.keepZero", nullptr);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    intptr_t off = ws::g_ws.f_isc_keepZero;
    CR_CHECK(ws::field_unbound(off));
    CR_CHECK_EQ(count_lines_with("game.field.ItemStatCost.keepZero"), 0);

    unsigned char obj[32];
    std::memset(obj, 0x5A, sizeof(obj));
    unsigned char objBefore[sizeof(obj)];
    std::memcpy(objBefore, obj, sizeof(obj));
    CR_CHECK_EQ(ws::cfld<int32_t>(obj, off), 0);
    ws::fld<int32_t>(obj, off) = 7;
    CR_CHECK_EQ(ws::fld<int32_t>(obj, off), 0);
    CR_CHECK_EQ(ws::cfld<void*>(obj, off), static_cast<void*>(nullptr));
    CR_CHECK(std::memcmp(obj, objBefore, sizeof(obj)) == 0);
    CR_CHECK_EQ(count_lines_with("game.field.ItemStatCost.keepZero"), 1);
    std::vector<std::string>().swap(g_error_lines);
}

/* V-WL-8: an unbound function is a stub, never a null pointer. It does
 * nothing, returns zero, and logs its name once. */
void test_unbound_fn() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.fn.UiText", nullptr);
    bindings.set_fn("game.fn.ItemStatCostRow", nullptr);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    CR_CHECK(ws::g_ws.fn_UiTextOut != nullptr);
    CR_CHECK(ws::g_ws.fn_ItemStatCostRow != nullptr);
    CR_CHECK(count_lines_with("game functions are not bound") == 1);

    g_ui_lines.clear();
    auto draw = reinterpret_cast<void (*)(void*, void*, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1316));
    CR_CHECK(draw != nullptr);
    if (draw) { draw(nullptr, nullptr, nullptr); draw(nullptr, nullptr, nullptr); }
    CR_CHECK(g_ui_lines.empty());
    CR_CHECK_EQ(count_lines_with("game.fn.UiText is not bound"), 1);

    CR_CHECK(ws::g_ws.fn_ItemStatCostRow(0, 5) == nullptr);
    FakeStatList sl(0, kPlayer, nullptr);
    auto setFn = reinterpret_cast<SetListFn>(ol_cr_export_table_find_by_ordinal(exports.get(), 1246));
    if (setFn) CR_CHECK(setFn(0, &sl, 5, 50, 0));
    CR_CHECK_EQ(basev(sl, 5), 50);
    CR_CHECK_EQ(count_lines_with("Wide stats: game.fn.ItemStatCostRow is not bound"), 1);
    std::vector<std::string>().swap(g_error_lines);
}

/* §2.6: the compat effect-callback table. */
void test_effect_callback_table() {
    static const int32_t kForward[] = {1, 2, 3, 4, 5, 22, 23, 24, 25, 26, 27, 29,
                                       32, 33, 34, 35, 36, 37, 38, 39, 40};
    static const int32_t kWide[] = {6, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 28, 31};
    static const int32_t kDone[] = {7, 8, 9, 20, 21, 30};
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());

    /* every index from 1 to 0x28 has an entry; 0 and anything above 0x28 has none */
    CR_CHECK(ws::effect_callback(0) == nullptr);
    CR_CHECK(ws::effect_callback(0x29) == nullptr);
    CR_CHECK(ws::effect_callback(-1) == nullptr);
    for (int32_t i = 1; i <= 0x28; ++i) CR_CHECK(ws::effect_callback(i) != nullptr);
    CR_CHECK_EQ(std::size(kForward) + std::size(kWide) + std::size(kDone), 40u);

    int game = 0;
    FakeUnit unit = make_unit(kPlayer, nullptr, 5);
    FakeUnit target = make_unit(kMonster, nullptr, 6);
    int hit = 0;
    ParamBlock pb{kMonster, 6};

    /* a wide owner parameter in a forwarding entry: nothing reaches the game */
    for (int32_t i : kForward) {
        g_game_effect_calls.clear();
        auto fn = ws::effect_callback(i);
        CR_CHECK_EQ(fn(&game, 7, &unit, &target, &hit, 0x100000000ull, 1, 2, &pb), 0);
        CR_CHECK_EQ(fn(&game, 7, &unit, &target, &hit, 0xFFFFFFFF00000001ull, 1, 2, &pb), 0);
        CR_CHECK(g_game_effect_calls.empty());
    }

    /* a value that fits 32 bits goes to the game entry of the same index with every argument */
    for (int32_t i : kForward) {
        g_game_effect_calls.clear();
        auto fn = ws::effect_callback(i);
        CR_CHECK_EQ(fn(&game, 7, &unit, &target, &hit, 0xFFFFFFFFull, -3, 12, &pb), 1000 + i);
        CR_CHECK_EQ(g_game_effect_calls.size(), 1u);
        if (g_game_effect_calls.size() != 1) continue;
        const GameEffectCall& c = g_game_effect_calls[0];
        CR_CHECK_EQ(c.index, i);
        CR_CHECK(c.game == &game);
        CR_CHECK_EQ(c.event, 7);
        CR_CHECK(c.unit == &unit);
        CR_CHECK(c.target == &target);
        CR_CHECK(c.hit == &hit);
        CR_CHECK_EQ(c.ownerParam, -1);
        CR_CHECK_EQ(c.a, -3);
        CR_CHECK_EQ(c.b, 12);
        CR_CHECK(c.params == &pb);
    }

    /* a game table without that entry gives 0 */
    g_game_effect_calls.clear();
    void* saved = g_game_effect_table[5];
    g_game_effect_table[5] = nullptr;
    CR_CHECK_EQ(ws::effect_callback(5)(&game, 7, &unit, &target, &hit, 1, 0, 0, &pb), 0);
    g_game_effect_table[5] = saved;
    CR_CHECK(g_game_effect_calls.empty());

    /* the wide entries without an implementation yet: they return 0, log once, and never reach the game */
    CR_CHECK_EQ(count_lines_with("effect callback 31 has no wide implementation"), 0);
    for (int i = 0; i < 2; ++i)
        CR_CHECK_EQ(ws::effect_callback(31)(&game, 7, &unit, &target, &hit, 1, 0, 0, &pb), 0);
    CR_CHECK_EQ(count_lines_with("effect callback 31 has no wide implementation"), 1);
    for (int32_t i : kWide) {
        CR_CHECK_EQ(ws::effect_callback(i)(&game, 7, &unit, &target, &hit, 1, 0, 0, &pb), 0);
        CR_CHECK_EQ(ws::effect_callback(i)(&game, 7, &unit, &target, &hit, 0x1000000000ull, 0, 0, &pb), 0);
        CR_CHECK_EQ(count_lines_with(("effect callback " + std::to_string(i) + " has no wide").c_str()), 1);
    }
    CR_CHECK(g_game_effect_calls.empty());

    /* with the game table unbound a forwarding entry gives 0 and logs once */
    ol::cr::Bindings unbound;
    ol::cr::ExportTable unboundExports;
    setup_bindings(unbound);
    REG_FN(unbound, "core.log.error", stub_LogError);
    unbound.set_var("game.var.EffectCallbackTable", nullptr);
    ol_cr_register_widestats(unboundExports.get(), unbound.get());
    for (int i = 0; i < 2; ++i)
        CR_CHECK_EQ(ws::effect_callback(3)(&game, 7, &unit, &target, &hit, 1, 0, 0, &pb), 0);
    CR_CHECK_EQ(count_lines_with("game.var.EffectCallbackTable is not bound"), 1);
    CR_CHECK(g_game_effect_calls.empty());
    std::vector<std::string>().swap(g_error_lines);
}


/* ── Effect callbacks 7, 8, 9, 20, 21, 30 ─────────────────────────────── */

uint64_t seed_step(uint64_t seed) {
    return (seed & 0xFFFFFFFFull) * kSeedMultiplier + (seed >> 32);
}

template <typename Pred>
uint64_t find_seed(Pred pred) {
    for (uint64_t s = 1;; ++s)
        if (pred(static_cast<uint32_t>(seed_step(s)))) return s;
}

/* Kept out of setup_bindings: binding the data tables changes which binding the stat line renderer reports missing. */
void bind_effect_tables(ol::cr::Bindings& b) {
    FIELD(b, "game.field.data_tables.layer_shift_word", FakeDataTables, layerShift);
}

struct EffectFixture {
    FakeStatList list{0, kPlayer, nullptr};
    FakeStatList targetList{0, kMonster, nullptr};
    FakeUnit unit = make_unit(kPlayer, &list, 5);
    FakeUnit target = make_unit(kMonster, &targetList, 6);
    FakeGame game{};
    FakeHit hit{};
    FakeSkillRow skillRow{};
    ParamBlock pb{kMonster, 6};
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;

    EffectFixture() {
        reset_test_state();
        setup_bindings(bindings);
        bind_effect_tables(bindings);
        REG_FN(bindings, "core.log.error", stub_LogError);
        g_error_lines.clear();
        ol_cr_register_widestats(exports.get(), bindings.get());
        target.classId = 77;
        g_skill_rows[37] = &skillRow;
    }
    ~EffectFixture() { std::vector<std::string>().swap(g_error_lines); }

    int32_t call(int32_t index, uint64_t owner, int32_t event = 0, int32_t b = 0) {
        return ws::effect_callback(index)(&game, event, &unit, &target, &hit, owner, 0, b, &pb);
    }
};

constexpr uint32_t kProcStat = 200;
constexpr uint64_t owner_for(uint32_t layer) { return (static_cast<uint64_t>(kProcStat) << 32) | layer; }
constexpr uint32_t kSkillLayer = (37u << 6) | 9u;

void test_effect_skill_on_event() {
    EffectFixture f;
    const uint64_t owner = owner_for(kSkillLayer);
    add_base_entry(&f.list, kProcStat, kSkillLayer, 50);
    const uint64_t passSeed = find_seed([](uint32_t r) { return r % 100 < 50; });
    const uint64_t failSeed = find_seed([](uint32_t r) { return r % 100 >= 50; });

    /* on attack: casts at the target with flag 1, and marks the caster while it casts */
    f.unit.seed = passSeed;
    f.hit.flags = kHitOnAttack;
    CR_CHECK_EQ(f.call(20, owner), 1);
    CR_CHECK_EQ(f.unit.seed, seed_step(passSeed));
    CR_CHECK_EQ(g_cast_calls.size(), 1u);
    if (g_cast_calls.size() == 1) {
        const CastCall& c = g_cast_calls[0];
        CR_CHECK(!c.atPos && c.caster == &f.unit && c.target == &f.target);
        CR_CHECK_EQ(c.skillId, 37);
        CR_CHECK_EQ(c.level, 9);
        CR_CHECK_EQ(c.flag, 1);
        CR_CHECK_EQ(c.flags2Seen, kUnitCasting);
    }
    CR_CHECK_EQ(f.unit.flags2, 0u);

    /* the wide stat id comes from bits 32..47 only */
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    CR_CHECK_EQ(f.call(20, owner | 0xFFFF000000000000ull), 1);
    CR_CHECK_EQ(g_cast_calls.size(), 1u);

    /* a hit without the attack flag is refused before the seed moves; no hit block skips the gate */
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    f.hit.flags = 0;
    CR_CHECK_EQ(f.call(20, owner), 0);
    CR_CHECK_EQ(f.unit.seed, passSeed);
    CR_CHECK(g_cast_calls.empty());
    CR_CHECK_EQ(ws::effect_callback(20)(&f.game, 0, &f.unit, &f.target, nullptr, owner, 0, 0, &f.pb), 1);

    /* a failed roll moves the seed and casts nothing; a zero chance does neither */
    g_cast_calls.clear();
    f.hit.flags = kHitOnAttack;
    f.unit.seed = failSeed;
    CR_CHECK_EQ(f.call(20, owner), 0);
    CR_CHECK_EQ(f.unit.seed, seed_step(failSeed));
    CR_CHECK(g_cast_calls.empty());
    f.unit.seed = passSeed;
    CR_CHECK_EQ(f.call(20, owner_for(kSkillLayer + 1)), 0);
    CR_CHECK_EQ(f.unit.seed, passSeed);

    /* "target casts" skills run from the struck unit at itself; with no target nothing casts */
    f.skillRow.flags = kSkillTargetCasts;
    CR_CHECK_EQ(f.call(20, owner), 1);
    CR_CHECK_EQ(g_cast_calls.size(), 1u);
    if (g_cast_calls.size() == 1) {
        const CastCall& c = g_cast_calls[0];
        CR_CHECK(c.caster == &f.target && c.target == &f.target && c.flag == 0);
        CR_CHECK_EQ(c.flags2Seen, kUnitCasting);
    }
    CR_CHECK_EQ(f.target.flags2, 0u);
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    CR_CHECK_EQ(ws::effect_callback(20)(&f.game, 0, &f.unit, nullptr, &f.hit, owner, 0, 0, &f.pb), 1);
    CR_CHECK(g_cast_calls.empty());
    CR_CHECK_EQ(f.unit.seed, seed_step(passSeed));

    /* no target and an ordinary skill: cast at the unit's own position with flag 1 */
    f.skillRow.flags = 0;
    f.unit.seed = passSeed;
    CR_CHECK_EQ(ws::effect_callback(20)(&f.game, 0, &f.unit, nullptr, &f.hit, owner, 0, 0, &f.pb), 1);
    CR_CHECK_EQ(g_cast_calls.size(), 1u);
    if (g_cast_calls.size() == 1) {
        const CastCall& c = g_cast_calls[0];
        CR_CHECK(c.atPos && c.caster == &f.unit);
        CR_CHECK_EQ(c.x, 111u);
        CR_CHECK_EQ(c.y, 222u);
        CR_CHECK_EQ(c.flag, 1);
    }

    /* get hit needs the get-hit bit; death needs no hit block; neither passes flag 1 */
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    f.hit.eventFlags = 0;
    CR_CHECK_EQ(f.call(21, owner), 0);
    CR_CHECK_EQ(ws::effect_callback(21)(&f.game, 0, &f.unit, &f.target, nullptr, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(f.unit.seed, passSeed);
    f.hit.eventFlags = kHitGetHit;
    f.skillRow.flags = kSkillTargetCasts;
    CR_CHECK_EQ(f.call(21, owner), 1);
    CR_CHECK_EQ(g_cast_calls.size(), 1u);
    if (g_cast_calls.size() == 1)
        CR_CHECK(g_cast_calls[0].caster == &f.unit && g_cast_calls[0].target == &f.target && g_cast_calls[0].flag == 0);
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    CR_CHECK_EQ(ws::effect_callback(30)(&f.game, 0, &f.unit, nullptr, nullptr, owner, 0, 0, &f.pb), 1);
    CR_CHECK_EQ(g_cast_calls.size(), 1u);
    if (g_cast_calls.size() == 1) CR_CHECK(g_cast_calls[0].atPos && g_cast_calls[0].flag == 0);

    /* an unknown skill row, an id above the limit, and a bad layer split all cast nothing */
    g_cast_calls.clear();
    f.unit.seed = passSeed;
    g_skill_rows.clear();
    add_base_entry(&f.list, kProcStat, kSkillLayer, 50);
    CR_CHECK_EQ(f.call(30, owner), 0);
    g_skill_rows[37] = &f.skillRow;
    const uint32_t hugeLayer = 0x40000000u;
    add_base_entry(&f.list, kProcStat, hugeLayer, 50);
    CR_CHECK_EQ(f.call(30, owner_for(hugeLayer)), 0);
    g_data_tables = {6, 31};
    CR_CHECK_EQ(f.call(30, owner), 0);
    g_data_tables = {0, 0};
    CR_CHECK_EQ(f.call(30, owner), 0);
    g_data_tables = {9, 511};
    CR_CHECK_EQ(f.call(30, owner), 0);
    CR_CHECK(g_cast_calls.empty());
    CR_CHECK_EQ(ws::effect_callback(30)(&f.game, 0, nullptr, nullptr, nullptr, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(ws::effect_callback(30)(nullptr, 0, &f.unit, nullptr, nullptr, owner, 0, 0, &f.pb), 0);
}

void test_effect_knockback() {
    EffectFixture f;
    const uint64_t owner = owner_for(0);
    add_base_entry(&f.list, kProcStat, 0, 5);
    const uint64_t lowSeed = find_seed([](uint32_t r) { return (r & 0x7f) < 0x20; });
    const uint64_t midSeed = find_seed([](uint32_t r) { return (r & 0x7f) >= 0x20 && (r & 0x7f) < 0x40; });
    const uint64_t highSeed = find_seed([](uint32_t r) { return (r & 0x7f) >= 0x40; });

    /* no class row: threshold 0x40; the chance stat is not compared */
    f.hit.eventFlags = 0x1;
    f.unit.seed = midSeed;
    CR_CHECK_EQ(f.call(7, owner), 1);
    CR_CHECK_EQ(f.hit.eventFlags, 0x1u | kHitKnockback);
    CR_CHECK_EQ(f.unit.seed, seed_step(midSeed));
    CR_CHECK_EQ(g_class_row_lookups.size(), 1u);
    if (g_class_row_lookups.size() == 1) CR_CHECK_EQ(g_class_row_lookups[0].second, 77);
    f.hit.eventFlags = 0;
    f.unit.seed = highSeed;
    CR_CHECK_EQ(f.call(7, owner), 0);
    CR_CHECK_EQ(f.hit.eventFlags, 0u);

    /* the low flag cuts the threshold to 0x20, the high flag lifts it so every roll passes */
    g_class_row_present = true;
    g_class_row.flags = kKnockbackLowFlag;
    f.unit.seed = midSeed;
    CR_CHECK_EQ(f.call(7, owner), 0);
    f.unit.seed = lowSeed;
    CR_CHECK_EQ(f.call(7, owner), 1);
    g_class_row.flags = kKnockbackHighFlag;
    f.hit.eventFlags = 0;
    f.unit.seed = highSeed;
    CR_CHECK_EQ(f.call(7, owner), 1);
    CR_CHECK_EQ(f.hit.eventFlags, kHitKnockback);

    /* a player target is never looked up; missing arguments and a zero stat leave the seed alone */
    g_class_row_lookups.clear();
    f.target.type = kPlayer;
    f.unit.seed = midSeed;
    CR_CHECK_EQ(f.call(7, owner), 1);
    CR_CHECK(g_class_row_lookups.empty());
    f.target.type = kMonster;
    f.unit.seed = midSeed;
    CR_CHECK_EQ(ws::effect_callback(7)(&f.game, 0, &f.unit, &f.target, nullptr, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(ws::effect_callback(7)(&f.game, 0, &f.unit, nullptr, &f.hit, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(f.call(7, owner_for(1)), 0);
    CR_CHECK_EQ(f.unit.seed, midSeed);
}

void test_effect_howl() {
    EffectFixture f;
    const uint64_t owner = owner_for(0);
    add_base_entry(&f.list, kProcStat, 0, 50);
    const uint64_t passSeed = find_seed([](uint32_t r) { return (r & 0x7f) < 50; });
    const uint64_t failSeed = find_seed([](uint32_t r) { return (r & 0x7f) >= 50; });

    f.unit.seed = passSeed;
    CR_CHECK_EQ(f.call(8, owner), 1);
    CR_CHECK_EQ(g_howl_calls.size(), 1u);
    if (g_howl_calls.size() == 1) {
        const EffectApplyCall& c = g_howl_calls[0];
        CR_CHECK(c.game == &f.game && c.unit == &f.unit && c.target == &f.target);
        CR_CHECK_EQ(c.a, 0x82);
        CR_CHECK_EQ(c.b, 0x14);
        CR_CHECK_EQ(c.c, 0x14);
    }
    CR_CHECK_EQ(g_type_flag_queries.size(), 1u);
    if (g_type_flag_queries.size() == 1) CR_CHECK_EQ(g_type_flag_queries[0], 0xcu);
    CR_CHECK_EQ(f.unit.seed, seed_step(passSeed));

    g_howl_calls.clear();
    f.unit.seed = failSeed;
    CR_CHECK_EQ(f.call(8, owner), 0);
    CR_CHECK(g_howl_calls.empty());
    CR_CHECK_EQ(f.unit.seed, seed_step(failSeed));

    /* a flagged monster, a player target, a zero chance and a missing target stop before the seed moves */
    f.unit.seed = passSeed;
    g_type_flags_result = 1;
    CR_CHECK_EQ(f.call(8, owner), 0);
    g_type_flags_result = 0;
    f.target.type = kPlayer;
    CR_CHECK_EQ(f.call(8, owner), 0);
    f.target.type = kMonster;
    CR_CHECK_EQ(f.call(8, owner_for(1)), 0);
    CR_CHECK_EQ(ws::effect_callback(8)(&f.game, 0, &f.unit, nullptr, &f.hit, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(f.unit.seed, passSeed);
    CR_CHECK(g_howl_calls.size() == 0u);
}

void test_effect_stupidity() {
    EffectFixture f;
    const uint64_t owner = owner_for(0);
    add_base_entry(&f.list, kProcStat, 0, 2);
    add_base_entry(&f.list, 12, 0, 30);
    add_base_entry(&f.targetList, 12, 0, 20);
    const uint64_t anySeed = find_seed([](uint32_t r) { return r % 100 < 90; });
    const auto expectedChance = [&](bool third) {
        int32_t x = ((30 + 2 * 4) - 20) * 5 + 30;
        if (third && x > 0) x /= 3;
        return x < 2 ? 1 : (x < 99 ? x : 99);
    };

    /* the chance is capped at 99; the event with a third of the chance divides before the cap */
    for (int32_t event : {0, 6}) {
        const int32_t chance = expectedChance(event == 6);
        f.unit.seed = anySeed;
        const uint32_t roll = static_cast<uint32_t>(seed_step(anySeed)) % 100;
        g_stupidity_calls.clear();
        f.unit.castId = 3;
        const int32_t r = f.call(9, owner, event, 11);
        CR_CHECK_EQ(r, static_cast<int32_t>(roll < static_cast<uint32_t>(chance)));
        CR_CHECK_EQ(f.unit.seed, seed_step(anySeed));
        CR_CHECK_EQ(f.unit.castId, 3);
        if (r == 1 && g_stupidity_calls.size() == 1) {
            const uint32_t margin = static_cast<uint32_t>(chance) - roll;
            CR_CHECK_EQ(g_stupidity_calls[0].a, static_cast<int32_t>((((margin * 205) & 0xffff) >> 10) + 1));
            CR_CHECK_EQ(g_stupidity_calls[0].castIdSeen, 11);
        }
        if (event == 6) CR_CHECK_EQ(chance, 40);
    }

    /* a high-level target drops the chance to one in a hundred (roll zero only) */
    add_base_entry(&f.targetList, 12, 0, 90);
    const uint64_t zeroSeed = find_seed([](uint32_t r) { return r % 100 == 0; });
    g_stupidity_calls.clear();
    f.unit.seed = zeroSeed;
    CR_CHECK_EQ(f.call(9, owner, 6), 1);
    CR_CHECK_EQ(g_stupidity_calls.size(), 1u);
    if (g_stupidity_calls.size() == 1) CR_CHECK_EQ(g_stupidity_calls[0].a, 1);
    g_stupidity_calls.clear();
    f.unit.seed = anySeed;
    CR_CHECK_EQ(f.call(9, owner), static_cast<int32_t>(static_cast<uint32_t>(seed_step(anySeed)) % 100 == 0));

    /* a negative stat still counts; zero, a player target and a missing argument stop first */
    g_stupidity_calls.clear();
    f.unit.seed = zeroSeed;
    add_base_entry(&f.list, kProcStat, 0, 0);
    CR_CHECK_EQ(f.call(9, owner), 0);
    add_base_entry(&f.list, kProcStat, 0, -1);
    CR_CHECK_EQ(f.call(9, owner), 1);
    add_base_entry(&f.list, kProcStat, 0, 2);
    f.unit.seed = zeroSeed;
    f.target.type = kPlayer;
    CR_CHECK_EQ(f.call(9, owner), 0);
    CR_CHECK_EQ(ws::effect_callback(9)(&f.game, 0, &f.unit, nullptr, &f.hit, owner, 0, 0, &f.pb), 0);
    CR_CHECK_EQ(f.unit.seed, zeroSeed);
}

/* A wide effect callback with a binding missing does nothing, and says which binding once. */
void test_effect_blockers() {
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    reset_test_state();
    setup_bindings(bindings);
    bind_effect_tables(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.fn.CastSkillAtPos", nullptr);
    bindings.set_const("game.const.MonStats2FlagKnockbackLow", 0);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    CR_CHECK(ws::g_ws.effectBlockers.skillOnEvent != nullptr);
    CR_CHECK(ws::g_ws.effectBlockers.howl == nullptr);
    CR_CHECK(ws::g_ws.effectBlockers.stupidity == nullptr);

    FakeStatList list(0, kPlayer, nullptr);
    FakeUnit unit = make_unit(kPlayer, &list, 5);
    FakeGame game{};
    FakeHit hit{};
    ParamBlock pb{kMonster, 6};
    unit.seed = 9;
    add_base_entry(&list, kProcStat, kSkillLayer, 100);
    for (int i = 0; i < 2; ++i)
        CR_CHECK_EQ(ws::effect_callback(30)(&game, 0, &unit, nullptr, &hit, owner_for(kSkillLayer), 0, 0, &pb), 0);
    CR_CHECK_EQ(unit.seed, 9u);
    CR_CHECK(g_cast_calls.empty());
    CR_CHECK_EQ(count_lines_with("effect callback 30 is disabled: game.fn.CastSkillAtPos is not bound"), 1);
    CR_CHECK_EQ(ws::effect_callback(21)(&game, 0, &unit, nullptr, &hit, owner_for(kSkillLayer), 0, 0, &pb), 0);
    CR_CHECK_EQ(count_lines_with("effect callback 21 is disabled"), 1);
    std::vector<std::string>().swap(g_error_lines);
}

/* The effect list head is Unit.effects, records come from the game allocator, and a missing
 * binding turns the feature off with one log line instead of a silent wrong answer. */
void test_effects_unit_head_and_gates() {
    RegFn reg = nullptr;

    struct Registered {
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        ol_cr_export_table_t* prevExports = g_exports;
        explicit Registered(const char* unbind = nullptr) {
            reset_test_state();
            setup_bindings(bindings);
            REG_FN(bindings, "core.log.error", stub_LogError);
            if (unbind) bindings.set_fn(unbind, nullptr);
            g_error_lines.clear();
            ol_cr_register_widestats(exports.get(), bindings.get());
            g_exports = exports.get();
        }
        ~Registered() {
            g_exports = prevExports;
            std::vector<std::string>().swap(g_error_lines);
        }
    };

    /* A unit with no stat list can hold effects. */ {
        Registered r;
        FakeUnit u = make_unit(kPlayer, nullptr);
        reg = ex<RegFn>(1303);
        CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, nullptr), 1);
        CR_CHECK(u.effects != nullptr);
        CR_CHECK_EQ(ex<HasFn>(1305)(nullptr, &u, 3, 7, 0), 1);
        ex<UnregFn>(1304)(nullptr, &u, 3, 7);
        CR_CHECK(u.effects == nullptr);
    }
    /* The record is one 0x40-byte, 16-aligned block from the game allocator, freed through it. */ {
        Registered r;
        FakeUnit u = make_unit(kPlayer, nullptr);
        reg = ex<RegFn>(1303);
        const int64_t allocs = g_alloc.allocs, frees = g_alloc.frees;
        CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, nullptr), 1);
        CR_CHECK_EQ(g_alloc.allocs, allocs + 1);
        CR_CHECK_EQ(static_cast<int64_t>(g_alloc.lastBytes), 0x40);
        CR_CHECK_EQ(static_cast<int64_t>(g_alloc.lastAlign), 16);
        CR_CHECK_EQ(g_alloc.frees, frees);
        ex<UnregFn>(1304)(nullptr, &u, 3, 7);
        CR_CHECK_EQ(g_alloc.frees, frees + 1);
    }
    /* An allocation failure returns 0 and leaves the list alone. */ {
        Registered r;
        FakeUnit u = make_unit(kPlayer, nullptr);
        reg = ex<RegFn>(1303);
        g_alloc_fails = true;
        CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, nullptr), 0);
        g_alloc_fails = false;
        CR_CHECK(u.effects == nullptr);
    }
    /* With Unit.effects unbound the effect exports do nothing and log one line. */ {
        Registered r("game.field.Unit.effects");
        FakeUnit u = make_unit(kPlayer, nullptr);
        reg = ex<RegFn>(1303);
        const int64_t allocs = g_alloc.allocs;
        for (int i = 0; i < 2; ++i) {
            CR_CHECK_EQ(reg(nullptr, &u, 1, 0, 0, 0, fnp(cb_count), 3, 7, nullptr), 0);
            CR_CHECK_EQ(ex<HasFn>(1305)(nullptr, &u, 3, 7, 0), 0);
            CR_CHECK_EQ(ex<DispatchFn>(1307)(nullptr, 1, &u, 0, nullptr, nullptr), 0);
            ex<UnregFn>(1304)(nullptr, &u, 3, 7);
            ex<FreeFxFn>(1306)(nullptr, &u);
        }
        CR_CHECK_EQ(g_alloc.allocs, allocs);
        CR_CHECK(u.effects == nullptr);
        CR_CHECK_EQ(g_effect_cb_called, 0);
        CR_CHECK_EQ(count_lines_with("Unit.effects"), 1);
        CR_CHECK_EQ(count_lines_with("game.field.Unit.effects is not bound"), 1);
    }
    /* With a crushing blow constant unbound, 1312 returns 0, changes nothing and logs once. */
    for (const char* missing : {"game.const.CrushingBlowPlayerDivisor", "game.const.CrushingBlowMonsterDivisor",
                                "game.const.UnitTypePlayer", "game.const.UnitTypeMonster"}) {
        Registered r(missing);
        FakeStatList dsl(kExt, kPlayer, nullptr);
        add_both(&dsl, 6, 0, 1024);
        FakeUnit def = make_unit(kPlayer, &dsl);
        FakeStatList asl(0, kPlayer, nullptr);
        FakeUnit atk = make_unit(kPlayer, &asl);
        FakeDamageBlock db{};
        auto fn = ex<uint64_t (*)(void*, void*, void*, void*)>(1312);
        for (int i = 0; i < 2; ++i) CR_CHECK_EQ(fn(&atk, nullptr, &def, &db), 0u);
        CR_CHECK_EQ(basev(dsl, 6), 1024);
        CR_CHECK_EQ(count_lines_with("Crushing blow is disabled"), 1);
        CR_CHECK_EQ(count_lines_with(missing), 1);
    }
    for (const char* missing : {"game.field.StatesRow.flags", "game.const.states_flag_nosend",
                                "game.const.StateBitsetMaxWords"}) {
        Registered r(missing);
        FakeStatList sl(kExt, kPlayer, nullptr);
        sl.stateBits[0] = 1u << 9;
        sl.stateBits[8] = 1u << 9;
        g_states_rows[9].flags = 1;
        FakeUnit u = make_unit(kPlayer, &sl, 7);
        for (int i = 0; i < 2; ++i) {
            CR_CHECK_EQ(ex<StateSendFn>(1334)(&u, &g_client), 0);
            CR_CHECK_EQ(ex<StateSendFn>(1335)(&u, &g_client), 0);
        }
        CR_CHECK_EQ(g_send_to_client_called, 0);
        CR_CHECK_EQ(g_send_state_off_called, 0);
        CR_CHECK_EQ(count_lines_with("State stat send is disabled"), 1);
        CR_CHECK_EQ(count_lines_with(missing), 1);
    }
    /* With StatListCreateTimed unbound, 1311 creates no list and logs once. */ {
        Registered r("game.const.StatListCreateTimed");
        FakeGame game{0, 50};
        g_unit_game = &game;
        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl, 9);
        FakeUnit src = make_unit(kPlayer, nullptr, 10);
        FakeTimedStatEffect e{};
        e.unit = &u;
        e.source = &src;
        e.stateId = 30;
        e.level = 3;
        e.duration = 100;
        auto apply = ex<int64_t (*)(void*)>(1311);
        for (int i = 0; i < 2; ++i) CR_CHECK_EQ(apply(&e), 0);
        CR_CHECK(g_created_lists.empty());
        CR_CHECK_EQ(g_timed_notify_called, 0);
        CR_CHECK_EQ(count_lines_with("Timed stat effects is disabled: game.const.StatListCreateTimed is not bound"), 1);
    }
    reset_test_state();
}

/* V-WL-9: with the layout blocked, exports other than 1246 leave the list
 * alone too, and the scratch arrays they write into do not leak. */
void test_layout_blocked_everywhere() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    bindings.set_fn("game.field.StatList.changedKeys", nullptr);
    ol_cr_register_widestats(exports.get(), bindings.get());
    CR_CHECK(ws::g_ws.layoutBlocker != nullptr);

    FakeStatList sl(kExt, kPlayer, nullptr);
    unsigned char before[sizeof(FakeStatList)];
    std::memcpy(before, static_cast<void*>(&sl), sizeof(before));
    using AddListFn = void (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
    auto addFn = reinterpret_cast<AddListFn>(ol_cr_export_table_find_by_ordinal(exports.get(), 1248));
    auto clearFn = reinterpret_cast<void (*)(uint8_t, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1251));
    CR_CHECK(addFn != nullptr && clearFn != nullptr);
    for (int i = 0; i < 64; ++i) {
        if (addFn) addFn(0, &sl, 5, 3, static_cast<uint32_t>(i));
        if (clearFn) clearFn(0, &sl);
    }
    CR_CHECK(std::memcmp(before, static_cast<void*>(&sl), sizeof(before)) == 0);
    ws::KeySet& changed = ws::sl_changed(&sl);
    changed.insert(K(5, 1));
    CR_CHECK_EQ(ws::sl_changed(&sl).count, 0);
    CR_CHECK(&ws::sl_changed(&sl) == &changed);
}

/* V-WL-10: growth saturates instead of overflowing, and a request past
 * the largest block throws instead of wrapping to a small allocation. */
void test_growth_limits() {
    const int64_t lim = ws::max_elements<ws::WideEntry>();
    CR_CHECK(lim > 0);
    CR_CHECK(static_cast<uint64_t>(lim) <= SIZE_MAX / sizeof(ws::WideEntry));
    CR_CHECK_EQ(ws::grown_capacity(lim - 2, lim - 1, lim), lim);
    CR_CHECK_EQ(ws::grown_capacity(INT64_MAX, 10, lim), lim);
    CR_CHECK_EQ(ws::grown_capacity(0, 1, lim, 1), int64_t{1});
    CR_CHECK_EQ(ws::grown_capacity(4, 5, lim), int64_t{6});
    bool threw = false;
    try { (void)ws::grown_capacity(0, lim + 1 > lim ? lim + 1 : lim, lim); }
    catch (const std::bad_alloc&) { threw = true; }
    CR_CHECK(threw || lim == INT64_MAX);
    /* find() keeps 64-bit positions. */
    ws::WideVec v{};
    CR_CHECK((std::is_same_v<decltype(v.find(0)), int64_t>));
    ws::KeySet ks{};
    CR_CHECK((std::is_same_v<decltype(ks.find(0)), int64_t>));
}

/* V-WL-11: with StatList.flags or Unit.statList unbound, the unit-level,
 * attach, detach and tracked-stat exports touch neither the unit nor any
 * list. */
void test_layout_blocked_unit_paths() {
    for (const char* missing : {"game.field.StatList.flags", "game.field.Unit.statList"}) {
        reset_test_state();
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        bindings.set_fn(missing, nullptr);
        ol_cr_register_widestats(exports.get(), bindings.get());
        CR_CHECK(ws::g_ws.layoutBlocker != nullptr);

        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeStatList mod(kExt, kPlayer, nullptr);
        FakeUnit u{};
        u.type = kPlayer;
        u.statList = &sl;
        unsigned char slBefore[sizeof(FakeStatList)], modBefore[sizeof(FakeStatList)];
        unsigned char uBefore[sizeof(FakeUnit)];
        std::memcpy(slBefore, static_cast<void*>(&sl), sizeof(slBefore));
        std::memcpy(modBefore, static_cast<void*>(&mod), sizeof(modBefore));
        std::memcpy(uBefore, static_cast<void*>(&u), sizeof(uBefore));

        auto find = [&](uint32_t ord) { return ol_cr_export_table_find_by_ordinal(exports.get(), ord); };
        auto setUnit = reinterpret_cast<bool (*)(void*, uint32_t, int32_t, uint32_t)>(find(1249));
        auto addUnit = reinterpret_cast<void (*)(void*, uint32_t, int32_t, uint32_t)>(find(1250));
        auto clearTracked = reinterpret_cast<void (*)(void*)>(find(1252));
        auto attach = reinterpret_cast<void (*)(void*, void*, int32_t)>(find(1254));
        auto detach = reinterpret_cast<void (*)(uint8_t, void*)>(find(1255));
        CR_CHECK(setUnit && addUnit && clearTracked && attach && detach);
        if (setUnit) CR_CHECK(!setUnit(&u, 5, 50, 0));
        if (addUnit) addUnit(&u, 5, 7, 0);
        CR_CHECK(!g_stat_gain_called);
        if (clearTracked) clearTracked(&u);
        if (attach) attach(&u, &mod, 1);
        if (detach) detach(0, &mod);
        CR_CHECK(std::memcmp(slBefore, static_cast<void*>(&sl), sizeof(slBefore)) == 0);
        CR_CHECK(std::memcmp(modBefore, static_cast<void*>(&mod), sizeof(modBefore)) == 0);
        CR_CHECK(std::memcmp(uBefore, static_cast<void*>(&u), sizeof(uBefore)) == 0);
        CR_CHECK_EQ(ws::sl_flags(&sl), 0u);
        CR_CHECK(ws::unit_statList(&u) == nullptr);
    }
}

/* V-WL-12: growing from a negative count is refused. */
void test_growth_negative_count() {
    ws::WideVec v{};
    v.count = -1;
    bool threw = false;
    try { v.grow(); } catch (const std::bad_alloc&) { threw = true; }
    CR_CHECK(threw);
    CR_CHECK(v.data == nullptr);
}

/* V-WL-13: 1295 on a magic item with ItemData.affixes unbound sees no
 * affixes: it returns the base item's requirement, leaves the item data
 * alone, and logs the field once. */
void test_unbound_affixes() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.field.ItemData.affixes", nullptr);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    CR_CHECK(ws::g_ws.layoutBlocker == nullptr);

    FakeAffixRow a1{12, 0, 0xff}, a2{30, 0, 0xff};
    g_affix_rows[1] = &a1;
    g_affix_rows[2] = &a2;
    FakeItemsRow irow{};
    irow.levelReq = 5;
    g_items_row = &irow;
    FakeItemData idata{};
    idata.quality = 5;
    idata.affixes[0] = 1;
    idata.affixes[1] = 2;
    unsigned char idataBefore[sizeof(FakeItemData)];
    std::memcpy(idataBefore, static_cast<void*>(&idata), sizeof(idataBefore));
    FakeStatList sl(kExt, kItem, nullptr);
    FakeUnit item = make_unit(kItem, &sl);
    item.itemData = &idata;
    auto req = reinterpret_cast<int32_t (*)(void*, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1295));
    CR_CHECK(req != nullptr);
    if (req) {
        CR_CHECK_EQ(req(&item, nullptr), 5);
        CR_CHECK_EQ(req(&item, nullptr), 5);
    }
    CR_CHECK(std::memcmp(idataBefore, static_cast<void*>(&idata), sizeof(idataBefore)) == 0);
    CR_CHECK_EQ(count_lines_with("game.field.ItemData.affixes is not bound"), 1);
    std::vector<std::string>().swap(g_error_lines);
}

void test_unbound_stat_gain_queue() {
    for (const char* missing : {"game.fn.EventHub", "game.field.EventHub.statGain"}) {
        reset_test_state();
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        REG_FN(bindings, "core.log.error", stub_LogError);
        bindings.set_fn(missing, nullptr);
        g_error_lines.clear();
        ol_cr_register_widestats(exports.get(), bindings.get());

        FakeStatList sl(kExt, kPlayer, nullptr);
        FakeUnit u = make_unit(kPlayer, &sl);
        auto set = reinterpret_cast<bool (*)(void*, uint32_t, int32_t, uint32_t)>(
            ol_cr_export_table_find_by_ordinal(exports.get(), 1249));
        CR_CHECK(set != nullptr);
        if (set) CR_CHECK(set(&u, 12, 5, 0));
        CR_CHECK_EQ(basev(sl, 12), 5);
        CR_CHECK(!g_stat_gain_called);
        CR_CHECK_EQ(count_lines_with(missing), 1);
        std::vector<std::string>().swap(g_error_lines);
    }
}

} // anonymous namespace

/* ── Streams whose cursor is not at the first byte (§10 "Bit cursors") ──
 * The game keeps the stream's byte pointer on the byte under the cursor.
 * Save files hand 1320 a reader deep inside the file, so a cursor that
 * indexed from the byte pointer read the wrong bits. */
void test_bitstream_current_byte() {
    /* 1320 reads a property run that starts three bytes into the stream. */
    {
        reset_test_state();
        g_isc_rows[204].saveBits = 16;
        g_isc_rows[204].saveParamBits = 1;
        FakeItemData idata{};
        FakeStatList isl(kExt, kItem, nullptr);
        FakeUnit item = make_unit(kItem, &isl);
        item.itemData = &idata;
        FakeStatList target(0, kItem, nullptr);
        uint8_t buf[16];
        std::memset(buf, 0xAB, sizeof(buf));
        TWriter w{buf, 24};
        w.write(204, 16);
        w.write(3465, 32);
        w.write(777, 16);
        w.write(65535, 16);
        FakeBitStream r{buf + 3, 104, 3, 0, 0};
        ol::cr::tl_item_read.wide = true;
        CR_CHECK(ex<ReadPropsFn>(1320)(&item, &target, &r, 100));
        CR_CHECK_EQ(basev(target, 204, 3465), 777);
        CR_CHECK(r.byteCursor == 13 && r.bitCursor == 0 && r.error == 0);
        CR_CHECK(r.buffer == buf + 13);
        CR_CHECK(!ol::cr::tl_item_read.failed);
    }
    /* 1338 then 1339 on a section that starts two bytes in. */
    {
        reset_test_state();
        FakeStatList sl(kExt, kMonster, nullptr);
        FakeUnit u = make_unit(kMonster, &sl, 3);
        g_isc_rows[40].flags |= kIscFlagSendOther;
        g_isc_rows[40].sendBits = 8;
        FakeStatList mon(kMonSection, kMonster, nullptr);
        add_base_entry(&mon, 40, 0, 9);
        g_find_modifier_result = &mon;
        uint8_t buf[10] = {0xCC, 0xCC};
        FakeBitStream w{buf + 2, 80, 2, 0, 0};
        /* a stat past the data tables' ItemStatCost count is refused */
        g_data_tables.iscCount = 40;
        FakeBitStream tooFew{buf + 2, 80, 2, 0, 0};
        CR_CHECK_EQ(ex<SectionFn>(1338)(&u, &tooFew), 0);
        g_data_tables.iscCount = 41;
        FakeBitStream justEnough{buf + 2, 80, 2, 0, 0};
        CR_CHECK_EQ(ex<SectionFn>(1338)(&u, &justEnough), 1);
        std::memset(buf, 0xCC, 2);
        std::memset(buf + 2, 0, sizeof(buf) - 2);
        g_data_tables.iscCount = 512;
        CR_CHECK_EQ(ex<SectionFn>(1338)(&u, &w), 1);
        CR_CHECK_EQ(w.byteCursor * 8 + w.bitCursor, 16 + 1 + 16 + 8 + 16);
        CR_CHECK(w.buffer == buf + w.byteCursor);
        CR_CHECK(buf[0] == 0xCC && buf[1] == 0xCC);
        CR_CHECK_EQ(buf[2] & 1, 1);
        g_find_modifier_result = nullptr;
        FakeBitStream r{buf + 2, 64, 2, 0, 0};
        CR_CHECK_EQ(ex<SectionFn>(1339)(&u, &r), 1);
        CR_CHECK(r.byteCursor == 8 && r.bitCursor == 0);
        CR_CHECK(r.buffer == buf + r.byteCursor);
        CR_CHECK_EQ(g_created_lists.size(), 1u);
        if (!g_created_lists.empty()) CR_CHECK_EQ(basev(*g_created_lists[0], 40, 0), 9);
    }
    reset_test_state();
}

void test_unbound_item_event_keeps_effects() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.field.ItemStatCost.itemEvent", nullptr);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());

    FakeStatList sl(kExt, kPlayer, nullptr);
    FakeUnit u = make_unit(kPlayer, &sl);
    FakeUnit src = make_unit(kItem, nullptr, 99);
    auto regEff = reinterpret_cast<int32_t (*)(void*, void*, uint8_t, uint64_t, int32_t, int32_t,
                                               void*, int32_t, uint64_t, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1303));
    auto hasEff = reinterpret_cast<int32_t (*)(void*, void*, int32_t, uint64_t, uint64_t)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1305));
    auto freeEff = reinterpret_cast<void (*)(void*, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1306));
    auto onChanged = reinterpret_cast<void (*)(void*, void*, void*, uint64_t, int32_t, int32_t)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1301));
    CR_CHECK(regEff && hasEff && freeEff && onChanged);
    if (regEff && hasEff && freeEff && onChanged) {
        const uint64_t ownerKey = reinterpret_cast<uint64_t>(&src);
        CR_CHECK_EQ(regEff(nullptr, &u, 1, 7, 0, 0, reinterpret_cast<void*>(0x1234), 2, ownerKey, nullptr), 1);
        onChanged(nullptr, &u, &src, make_key(50, 0), 5, 0);
        CR_CHECK_EQ(hasEff(nullptr, &u, 2, ownerKey, 7), 1);
        CR_CHECK_EQ(count_lines_with("game.field.ItemStatCost.itemEvent is not bound"), 1);
        freeEff(nullptr, &u);
    }
    std::vector<std::string>().swap(g_error_lines);
}

void test_attach_list_null_parent_safe() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    ol_cr_register_widestats(exports.get(), bindings.get());

    FakeSkillRow srow{};
    g_skill_rows[54] = &srow;
    FakeItemData idata{};
    FakeUnit item = make_unit(kItem, nullptr, 33);
    item.itemData = &idata;
    FakeProperty p{54, 0, 9};
    auto assign = reinterpret_cast<PropFn>(ol_cr_export_table_find_by_ordinal(exports.get(), 1321));
    CR_CHECK(assign != nullptr);
    if (assign) CR_CHECK_EQ(assign(0, nullptr, nullptr, &item, &p, 0, 204, 0, 0, 0, kChargeHolder), 5);

    FakeUnit player = make_unit(kPlayer, nullptr, 44);
    auto setCd = reinterpret_cast<int32_t (*)(void*, int32_t, int32_t, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1287));
    CR_CHECK(setCd != nullptr);
    if (setCd) CR_CHECK_EQ(setCd(&player, 100, 5, nullptr), 2);

    FakeStatList mod(0, kPlayer, nullptr);
    g_state_lists[10] = &mod;
    auto suppress = reinterpret_cast<bool (*)(void*, int32_t, int32_t)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1256));
    CR_CHECK(suppress != nullptr);
    if (suppress) {
        CR_CHECK(suppress(&player, 10, 1));
        CR_CHECK(mod.parent == nullptr);
    }
}

void test_client_cooldowns_zero_divisor() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    bindings.set_const("game.const.CooldownFrameDivisor", 0);
    ol_cr_register_widestats(exports.get(), bindings.get());

    FakeStatList cdList(0, kPlayer, nullptr);
    add_base_entry(&cdList, 359, 9, 500);
    g_state_lists[185] = &cdList;
    FakeGame game{0, 100};
    g_unit_game = &game;
    FakeUnit u = make_unit(kPlayer, nullptr);
    auto appendCd = reinterpret_cast<void (*)(uint8_t, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1317));
    CR_CHECK(appendCd != nullptr);
    if (appendCd) appendCd(0, &u);
    CR_CHECK_EQ(g_cooldown_vec.count, 0);
}

void test_read_props_null_buffer() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    ol_cr_register_widestats(exports.get(), bindings.get());

    FakeItemData idata{};
    FakeStatList isl(kExt, kItem, nullptr);
    FakeUnit item = make_unit(kItem, &isl);
    item.itemData = &idata;
    FakeStatList target(0, kItem, nullptr);
    FakeBitStream r{nullptr, 64, 0, 0, 0};
    ol::cr::tl_item_read.wide = true;
    ol::cr::tl_item_read.failed = false;
    auto readProps = reinterpret_cast<ReadPropsFn>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1320));
    CR_CHECK(readProps != nullptr);
    if (readProps) CR_CHECK(!readProps(&item, &target, &r, 100));
    CR_CHECK_EQ(r.error, 1);
    CR_CHECK(ol::cr::tl_item_read.failed);
}

void test_level_req_unique_unbound_and_narrow_widths() {
    reset_test_state();
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_fn("game.field.ItemData.affixes", nullptr);
    bindings.set_fn("game.field.Inventory.tag", nullptr);
    bindings.set_const("game.const.InventoryTag", 0);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());

    // Adjacent bytes are non-zero to catch 32-bit reads on 8-bit/16-bit columns.
    g_unique_row.levelReq = 42;
    g_unique_row.pad = 0xBEEFu;
    FakeItemsRow irow{};
    irow.levelReq = 25;
    irow.noDurability = 0xAA;
    irow.durability = 0xBB;
    g_items_row = &irow;

    FakeSkillRow srow{};
    g_skill_rows[77] = &srow;
    g_skill_req_levels[77] = 55;

    FakeItemData idata{};
    idata.quality = 8;
    idata.fileIndex = 1;
    FakeInventory inv{0};
    FakeStatList sl(kExt, kItem, nullptr);
    add_both(&sl, 107, 77, 1);
    FakeUnit item = make_unit(kItem, &sl);
    item.itemData = &idata;
    item.inventory = &inv;

    auto req = reinterpret_cast<int32_t (*)(void*, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1295));
    CR_CHECK(req != nullptr);
    if (req) {
        CR_CHECK_EQ(req(&item, nullptr), 55);
        CR_CHECK_EQ(g_last_skill_req_id, 77);
        g_skill_req_levels[77] = INT32_MAX;
        CR_CHECK_EQ(req(&item, nullptr), 42);
    }
    CR_CHECK_EQ(count_lines_with("game.field.ItemData.affixes is not bound"), 0);
    std::vector<std::string>().swap(g_error_lines);
}

void test_monster_hp_regen_fail_closed() {
    for (const char* missing : {"game.field.MonsterData.monStatsRow",
                                "game.field.MonStats.regen",
                                "game.fn.MonsterCalcHpRegen"}) {
        reset_test_state();
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        bindings.set_fn(missing, nullptr);
        ol_cr_register_widestats(exports.get(), bindings.get());
        auto server = reinterpret_cast<StatCbFn>(
            ol_cr_export_table_find_by_ordinal(exports.get(), 1301));
        CR_CHECK(server != nullptr);
        FakeMonStatsRow msRow{0, 5};
        FakeMonsterData md{&msRow};
        FakeStatList sl(kExt, kMonster, nullptr);
        FakeUnit mon = make_unit(kMonster, &sl);
        mon.itemData = &md;
        if (server) server(nullptr, &mon, nullptr, K(7, 0), 0, 120 << 8);
        CR_CHECK_EQ(g_regen_calc_calls, 0);
        CR_CHECK_EQ(basev(sl, 74), 0);
    }
}

void test_client_stat_changed_refresh_flags() {
    {
        reset_test_state();
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        ol_cr_register_widestats(exports.get(), bindings.get());
        auto client = reinterpret_cast<StatCbFn>(
            ol_cr_export_table_find_by_ordinal(exports.get(), 1299));
        CR_CHECK(client != nullptr);
        if (client) {
            constexpr uint32_t kUnrelated = 0x0005u;
            for (uint32_t stat : {203u, 209u}) {
                FakeStatList sl(kExt, kPlayer, nullptr);
                FakeUnit u = make_unit(kPlayer, &sl);
                u.flags2 = kUnrelated;
                client(nullptr, &u, nullptr, K(stat, 0), 0, 1);
                CR_CHECK_EQ(u.flags2, kUnrelated | kUnitClientRefreshPending);

                u.flags2 = kUnrelated | kUnitClientFrozen;
                client(nullptr, &u, nullptr, K(stat, 0), 0, 1);
                CR_CHECK_EQ(u.flags2, kUnrelated | kUnitClientFrozen);
            }
        }
    }
    for (const char* missing : {"game.const.UnitFlagClientFrozen",
                                "game.const.UnitFlagClientRefreshPending"}) {
        reset_test_state();
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        bindings.set_const(missing, 0);
        ol_cr_register_widestats(exports.get(), bindings.get());
        auto client = reinterpret_cast<StatCbFn>(
            ol_cr_export_table_find_by_ordinal(exports.get(), 1299));
        CR_CHECK(client != nullptr);
        if (client) {
            constexpr uint32_t kUnrelated = 0x0005u;
            for (uint32_t stat : {203u, 209u}) {
                FakeStatList sl(kExt, kPlayer, nullptr);
                FakeUnit u = make_unit(kPlayer, &sl);
                u.flags2 = kUnrelated;
                client(nullptr, &u, nullptr, K(stat, 0), 0, 1);
                CR_CHECK_EQ(u.flags2, kUnrelated);
            }
        }
    }
}

void test_signed_field_offsets() {
    CR_CHECK(!ws::field_unbound(0));
    CR_CHECK(!ws::field_unbound(-24));
    CR_CHECK(!ws::field_unbound(-28));
    CR_CHECK(ws::field_unbound(ws::kUnboundFieldBase));
    CR_CHECK(ws::field_unbound(ws::kUnboundFieldBase + ws::kUnboundFieldSlots - 1));
    CR_CHECK(!ws::field_unbound(ws::kUnboundFieldBase + ws::kUnboundFieldSlots));

    struct PrefixedBlock {
        int32_t autoVal;
        int32_t prefixArr[6];
        struct Sub {
            int32_t body;
        } sub;
    };
    const intptr_t subOff = static_cast<intptr_t>(offsetof(PrefixedBlock, sub));
    const intptr_t arrOff = static_cast<intptr_t>(offsetof(PrefixedBlock, prefixArr)) - subOff;
    const intptr_t autoOff = static_cast<intptr_t>(offsetof(PrefixedBlock, autoVal)) - subOff;
    CR_CHECK_EQ(arrOff, static_cast<intptr_t>(-24));
    CR_CHECK_EQ(autoOff, static_cast<intptr_t>(-28));

    PrefixedBlock blk{77, {11, 22, 33, 44, 55, 66}, {99}};
    void* subPtr = &blk.sub;
    const void* csubPtr = &blk.sub;
    CR_CHECK_EQ(ws::cfld<int32_t>(csubPtr, autoOff), 77);
    ws::fld<int32_t>(subPtr, autoOff) = 88;
    CR_CHECK_EQ(blk.autoVal, 88);
    const int32_t* cp = ws::cfld_ptr<int32_t>(csubPtr, arrOff);
    CR_CHECK(cp == blk.prefixArr);
    CR_CHECK_EQ(cp[0], 11);
    CR_CHECK_EQ(cp[5], 66);
    int32_t* mp = ws::fld_ptr<int32_t>(subPtr, arrOff);
    CR_CHECK(mp == blk.prefixArr);
    mp[2] = 333;
    CR_CHECK_EQ(blk.prefixArr[2], 333);
    CR_CHECK_EQ(blk.sub.body, 99);

    reset_test_state();
    struct PrefixedItemData {
        int32_t autoAffix;
        int32_t affixes[6];
        FakeItemData body;
    };
    const intptr_t bodyOff = static_cast<intptr_t>(offsetof(PrefixedItemData, body));
    const intptr_t affixesOff = static_cast<intptr_t>(offsetof(PrefixedItemData, affixes)) - bodyOff;
    const intptr_t autoAffixOff = static_cast<intptr_t>(offsetof(PrefixedItemData, autoAffix)) - bodyOff;
    CR_CHECK(affixesOff < 0);
    CR_CHECK(autoAffixOff < 0);

    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    REG_FN(bindings, "core.log.error", stub_LogError);
    bindings.set_field("game.field.ItemData.affixes", affixesOff);
    bindings.set_field("game.field.ItemData.autoAffix", autoAffixOff);
    g_error_lines.clear();
    ol_cr_register_widestats(exports.get(), bindings.get());
    CR_CHECK(ws::g_ws.layoutBlocker == nullptr);
    CR_CHECK(!ws::field_unbound(ws::g_ws.f_idata_affixes));
    CR_CHECK(!ws::field_unbound(ws::g_ws.f_idata_autoAffix));
    CR_CHECK_EQ(ws::g_ws.f_idata_affixes, affixesOff);
    CR_CHECK_EQ(ws::g_ws.f_idata_autoAffix, autoAffixOff);

    FakeAffixRow a1{18, 0, 0xff}, a2{34, 0, 0xff}, aAuto{41, 0, 0xff}, a6{52, 0, 0xff}, aWrong{90, 0, 0xff};
    g_affix_rows[1] = &a1;
    g_affix_rows[2] = &a2;
    g_affix_rows[3] = &aAuto;
    g_affix_rows[4] = &a6;
    g_affix_rows[9] = &aWrong;
    FakeItemsRow irow{};
    irow.levelReq = 5;
    g_items_row = &irow;

    PrefixedItemData pid{};
    pid.body.quality = 5;
    pid.body.affixes[0] = 9;
    pid.body.autoAffix = 9;
    pid.affixes[0] = 1;
    pid.affixes[1] = 2;
    pid.autoAffix = 0;
    FakeStatList sl(kExt, kItem, nullptr);
    FakeUnit item = make_unit(kItem, &sl);
    item.itemData = &pid.body;

    auto req = reinterpret_cast<int32_t (*)(void*, void*)>(
        ol_cr_export_table_find_by_ordinal(exports.get(), 1295));
    CR_CHECK(req != nullptr);
    if (req) {
        CR_CHECK_EQ(req(&item, nullptr), 34);
        pid.autoAffix = 3;
        CR_CHECK_EQ(req(&item, nullptr), 41);
        pid.body.quality = 6;
        pid.autoAffix = 0;
        pid.affixes[5] = 4;
        CR_CHECK_EQ(req(&item, nullptr), 52);
    }
    CR_CHECK_EQ(count_lines_with("game.field.ItemData.affixes is not bound"), 0);
    CR_CHECK_EQ(count_lines_with("game.field.ItemData.autoAffix is not bound"), 0);
    std::vector<std::string>().swap(g_error_lines);
}

int main() {
    int rc = 0;
    {
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        ol_cr_register_widestats(exports.get(), bindings.get());
        g_exports = exports.get();

        std::fprintf(stderr, "Export count: %zu\n", exports.count());
        CR_CHECK_EQ(static_cast<int>(exports.count()), 103);

        test_read_family();
        test_write_family();
        test_set_unit_stat();
        test_add_unit_stat();
        test_set_without_row();
        test_effects_family();
        test_effect_dispatch_shape();
        test_effect_dispatch_throw();
        test_skills_family();
        test_attach_propagation();
        test_skill_bonus();
        test_combat_family();
        test_charges_family();
        test_wire_family();
        test_decode_item_shares_wide_state();
        test_layout_family();
        reset_test_state();
        test_layout_fail_closed();
        reset_test_state();
        test_unbound_field();
        reset_test_state();
        test_unbound_fn();
        reset_test_state();
        test_effect_callback_table();
        reset_test_state();
        test_effect_skill_on_event();
        test_effect_knockback();
        test_effect_howl();
        test_effect_stupidity();
        test_effect_blockers();
        test_effects_unit_head_and_gates();
        reset_test_state();
        test_layout_blocked_everywhere();
        reset_test_state();
        test_growth_limits();
        reset_test_state();
        test_layout_blocked_unit_paths();
        reset_test_state();
        test_growth_negative_count();
        reset_test_state();
        test_unbound_affixes();
        reset_test_state();
        test_unbound_stat_gain_queue();
        reset_test_state();
        test_bitstream_current_byte();
        reset_test_state();
        test_unbound_item_event_keeps_effects();
        reset_test_state();
        test_attach_list_null_parent_safe();
        reset_test_state();
        test_client_cooldowns_zero_divisor();
        reset_test_state();
        test_read_props_null_buffer();
        reset_test_state();
        test_level_req_unique_unbound_and_narrow_widths();
        reset_test_state();
        test_monster_hp_regen_fail_closed();
        reset_test_state();
        test_client_stat_changed_refresh_flags();
        reset_test_state();
        test_signed_field_offsets();

        std::fprintf(stderr, "Tests: %d assertions, %d failed\n",
                     cr_test::g_tests_run, cr_test::g_tests_failed);
        rc = cr_test::g_tests_failed ? 1 : 0;
    }
    /* Release container capacity so LSan sees a clean heap at exit. */
    release_live_blocks();
    std::vector<FakeStatList*>().swap(g_created_lists);
    std::vector<std::string>().swap(g_ui_lines);
    std::vector<uint8_t>().swap(g_last_sent_packet);
    std::vector<WideEntry>().swap(g_snapshot_src);
    return rc;
}
