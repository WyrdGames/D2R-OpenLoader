/*
 * combat.cpp -- Group 07: Skills, missiles and combat (28/28 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "combat_core.hpp"
#include "stash_state.hpp"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include "openloader/compat/d2rcore_unit_inline.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* The unit-state and stat-list reads the group does inline; unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_combat_required[] = {
    {"game.fn.unit_position_xy", OL_CR_BIND_FN},
    {"game.fn.unit_statlist", OL_CR_BIND_FN},
    {"game.var.calc_function_table", OL_CR_BIND_VAR},
    {"game.field.unit.seed", OL_CR_BIND_FIELD},
    {"game.field.unit.flags2", OL_CR_BIND_FIELD},
    {"game.field.state_set.bits", OL_CR_BIND_FIELD},
    {"game.field.unit_statlist.first_list", OL_CR_BIND_FIELD},
    {"game.field.statlist.state", OL_CR_BIND_FIELD},
    {"game.field.statlist.source_id", OL_CR_BIND_FIELD},
    {"game.field.statlist.source_class", OL_CR_BIND_FIELD},
    {"game.field.statlist.next", OL_CR_BIND_FIELD},
    {"game.field.data_tables.itemstatcost_rows", OL_CR_BIND_FIELD},
    {"game.field.data_tables.itemstatcost_count", OL_CR_BIND_FIELD},
    {"game.const.seed_multiplier", OL_CR_BIND_CONST},
    {"game.const.unit_flag_has_owner", OL_CR_BIND_CONST},
    {"game.const.calc_function_last_id", OL_CR_BIND_CONST},
    {"game.const.itemstatcost_row_size", OL_CR_BIND_CONST},
    {"game.const.stats_fixed_point_low_first", OL_CR_BIND_CONST},
    {"game.const.stats_fixed_point_low_count", OL_CR_BIND_CONST},
    {"game.const.stats_fixed_point_high_first", OL_CR_BIND_CONST},
    {"game.const.stats_fixed_point_high_count", OL_CR_BIND_CONST},
    /* The game's original of every wrapper export: with one unbound, the host does not attach. */
    {"game.fn.orig_ApplyAuraEnchanted", OL_CR_BIND_FN},
    {"game.fn.orig_ApplyBindDemonBoundStats", OL_CR_BIND_FN},
    {"game.fn.orig_ApplyResistanceComponentWithPrimeEvilThreat", OL_CR_BIND_FN},
    {"game.fn.orig_ClientDoHerald", OL_CR_BIND_FN},
    {"game.fn.orig_ClientSkillStartBindDemon", OL_CR_BIND_FN},
    {"game.fn.orig_CreateMirroredUnitInstance", OL_CR_BIND_FN},
    {"game.fn.orig_FinalizeMissileLinkSpawn", OL_CR_BIND_FN},
    {"game.fn.orig_FormatItemDamageWithChronicleRanges", OL_CR_BIND_FN},
    {"game.fn.orig_PrepareBindDemonRules", OL_CR_BIND_FN},
    {"game.fn.orig_ProcessMonsterSpecialEndDeath", OL_CR_BIND_FN},
    {"game.fn.orig_ProgressClientLeapWithLandingRecovery", OL_CR_BIND_FN},
    {"game.fn.orig_ReconstructCreatedMissile", OL_CR_BIND_FN},
    {"game.fn.orig_ScoreAiThink4TargetWithPrimeEvilThreat", OL_CR_BIND_FN},
    {"game.fn.orig_ScoreBaalTargetWithPrimeEvilThreat", OL_CR_BIND_FN},
    {"game.fn.orig_SendDebugMissileUpdateToObservers", OL_CR_BIND_FN},
    {"game.fn.orig_ServerSkillDoHexBane", OL_CR_BIND_FN},
    {"game.fn.orig_ServerSkillDoSigilDeath", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

static const ol_cr_bindings_t* B = nullptr;
static CrCombatCore* Core = nullptr;
using SetWideUnitStatFn       = bool (*)(void*, uint32_t, int32_t, uint32_t);
using ReadWideListStatFn      = int32_t (*)(uint8_t, void*, uint32_t, uint32_t);
using ReadWideUnitBaseStatFn  = int32_t (*)(void*, uint32_t, uint32_t);
using ReadWideUnitStatFn      = int32_t (*)(void*, uint32_t, uint32_t);
using SetWideListStatFn       = bool (*)(uint8_t, void*, uint32_t, int32_t, uint32_t);
using ClearWideListStatsFn    = void (*)(uint8_t, void*);
using AttachWideStatListFn    = void (*)(void*, void*, int32_t);
using ReadWideUnitAlignmentFn = int32_t (*)(void*);

static SetWideUnitStatFn       WideSetUnitStat       = nullptr;
static ReadWideListStatFn      WideReadListStat      = nullptr;
static ReadWideUnitBaseStatFn  WideReadUnitBaseStat  = nullptr;
static ReadWideUnitStatFn      WideReadUnitStat      = nullptr;
static SetWideListStatFn       WideSetListStat       = nullptr;
static ClearWideListStatsFn    WideClearListStats    = nullptr;
static AttachWideStatListFn    WideAttachStatList    = nullptr;
static ReadWideUnitAlignmentFn WideReadUnitAlignment = nullptr;

/* core.combat services. The host may not provide the table (or one of its
 * entries); each call then takes the vanilla answer instead of calling
 * through a null pointer: no 32-aura or bind rules, mod debugging not
 * disabled, no pending herald, no encounter policy, no string, no log line. */
static bool core_aura_rules_32() { return Core && Core->aura_rules_32 && Core->aura_rules_32(); }
static bool core_bind_rules_32() { return Core && Core->bind_rules_32 && Core->bind_rules_32(); }
static bool core_mod_disabled_debug() {
    return Core && Core->mod_disabled_debug && Core->mod_disabled_debug();
}
static bool core_consume_pending_herald(void* game, void* missile) {
    return Core && Core->consume_pending_herald && Core->consume_pending_herald(game, missile);
}
static CrModifierPolicy* core_applied_policy(void* game, void* monster) {
    return Core && Core->applied_policy ? Core->applied_policy(game, monster) : nullptr;
}
static void core_log_info(const char* text) {
    if (Core && Core->log_info) Core->log_info(text);
}
static const char* core_strings_lookup(const char* key) {
    return Core && Core->strings_lookup ? Core->strings_lookup(key) : nullptr;
}

template<typename Fn>
static Fn* gfn(const char* n) {
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(B, n));
}
static intptr_t gf(const char* n) { return ol_cr_bindings_get_field(B, n); }
static intptr_t gc(const char* n) { return ol_cr_bindings_get_const(B, n); }
static void* gv(const char* n) { return ol_cr_bindings_get_var(B, n); }

namespace inl = ol::cr::unit_inline;

template<typename T>
static T rd(const void* o, intptr_t off) {
    T v{};
    if (o) std::memcpy(&v, static_cast<const char*>(o) + off, sizeof(T));
    return v;
}
template<typename T>
static void wr(void* o, intptr_t off, T v) {
    if (o) std::memcpy(static_cast<char*>(o) + off, &v, sizeof(T));
}

static bool read_unit_stat(void* unit, int32_t stat, int32_t layer, int32_t* out) {
    if (!WideReadUnitBaseStat || ol_cr_bindings_is_bound(B, "game.fn.get_unit_stat", OL_CR_BIND_FN)) {
        auto fn = gfn<int32_t(void*, int32_t, int32_t)>("game.fn.get_unit_stat");
        if (!fn) return false;
        *out = fn(unit, stat, layer);
        return true;
    }
    *out = WideReadUnitBaseStat(unit, static_cast<uint32_t>(stat), static_cast<uint32_t>(layer));
    return true;
}

static int32_t read_unit_stat_signed(void* unit, int32_t stat, int32_t layer) {
    if (!WideReadUnitStat || ol_cr_bindings_is_bound(B, "game.fn.get_unit_stat_signed", OL_CR_BIND_FN)) {
        auto fn = gfn<int32_t(void*, int32_t, int32_t)>("game.fn.get_unit_stat_signed");
        return fn ? fn(unit, stat, layer) : 0;
    }
    return WideReadUnitStat(unit, static_cast<uint32_t>(stat), static_cast<uint32_t>(layer));
}

static bool read_statlist_stat(uint8_t bank, void* list, int32_t stat, int32_t layer, int32_t* out) {
    if (!WideReadListStat || ol_cr_bindings_is_bound(B, "game.fn.statlist_get_stat", OL_CR_BIND_FN)) {
        auto fn = gfn<int32_t(uint8_t, void*, int32_t, int32_t)>("game.fn.statlist_get_stat");
        if (!fn) return false;
        *out = fn(bank, list, stat, layer);
        return true;
    }
    *out = WideReadListStat(bank, list, static_cast<uint32_t>(stat), static_cast<uint32_t>(layer));
    return true;
}

static bool write_statlist_stat(uint8_t bank, void* list, int32_t stat, int32_t value, int32_t layer) {
    if (!WideSetListStat || ol_cr_bindings_is_bound(B, "game.fn.statlist_set_stat", OL_CR_BIND_FN)) {
        auto fn = gfn<void(uint8_t, void*, int32_t, int32_t, int32_t)>("game.fn.statlist_set_stat");
        if (!fn) return false;
        fn(bank, list, stat, value, layer);
        return true;
    }
    WideSetListStat(bank, list, static_cast<uint32_t>(stat), value, static_cast<uint32_t>(layer));
    return true;
}

static void attach_statlist(void* parent, void* list, int32_t mode) {
    if (!WideAttachStatList || ol_cr_bindings_is_bound(B, "game.fn.statlist_attach", OL_CR_BIND_FN)) {
        auto fn = gfn<void(void*, void*, int32_t)>("game.fn.statlist_attach");
        if (fn) fn(parent, list, mode);
        return;
    }
    WideAttachStatList(parent, list, mode);
}

static void refresh_statlist(uint8_t bank, void* list) {
    if (!WideClearListStats || ol_cr_bindings_is_bound(B, "game.fn.statlist_refresh", OL_CR_BIND_FN)) {
        auto fn = gfn<void(uint8_t, void*)>("game.fn.statlist_refresh");
        if (fn) fn(bank, list);
        return;
    }
    WideClearListStats(bank, list);
}

static int32_t unit_is_dying(void* unit) {
    if (!WideReadUnitAlignment || ol_cr_bindings_is_bound(B, "game.fn.unit_is_dying", OL_CR_BIND_FN)) {
        auto fn = gfn<int32_t(void*)>("game.fn.unit_is_dying");
        return fn ? fn(unit) : 0;
    }
    return WideReadUnitAlignment(unit);
}

static void fill_missile_create_params(uint8_t (&params)[0x98], uint32_t flags, void* owner,
                                       void* target, int32_t missile_id, int32_t x, int32_t y,
                                       int32_t skill_id, int32_t skill_level,
                                       uint32_t client_owner_key) {
    std::memset(params, 0, sizeof(params));
    wr<uint32_t>(params, 0x00, flags);
    wr<void*>(params, 0x08, owner);
    wr<void*>(params, 0x10, target);
    wr<int32_t>(params, 0x20, missile_id);
    wr<int32_t>(params, 0x24, x);
    wr<int32_t>(params, 0x28, y);
    wr<int32_t>(params, 0x3c, skill_id);
    wr<int32_t>(params, 0x40, skill_level);
    wr<uint32_t>(params, 0x68, client_owner_key);
}

static bool is_monster(const void* u) {
    return u && rd<int32_t>(u, gf("game.field.unit.kind")) == gc("game.const.unit_kind_monster");
}
static bool is_player(const void* u) {
    return u && rd<int32_t>(u, gf("game.field.unit.kind")) == gc("game.const.unit_kind_player");
}
static bool is_missile(const void* u) {
    return u && rd<int32_t>(u, gf("game.field.unit.kind")) == gc("game.const.unit_kind_missile");
}
static void* udata(const void* u) {
    return u ? rd<void*>(u, gf("game.field.unit.data")) : nullptr;
}
static uint8_t ubank(const void* u) {
    return u ? rd<uint8_t>(u, gf("game.field.unit.game_version")) : 0;
}
static int16_t uclass(const void* u) {
    return u ? rd<int16_t>(u, gf("game.field.unit.class_id")) : -1;
}
static uint32_t uid(const void* u) {
    return u ? rd<uint32_t>(u, gf("game.field.unit.id")) : 0;
}

static bool has_modifier_id(const void* md, uint8_t id) {
    intptr_t off = gf("game.field.monster_data.modifier_ids");
    auto* ids = reinterpret_cast<const uint8_t*>(static_cast<const char*>(md) + off);
    for (int i = 0; i < 256; ++i) {
        if (ids[i] == 0) break;
        if (ids[i] == id) return true;
    }
    return false;
}

static uint32_t hash_val(uint32_t x) {
    uint32_t m = static_cast<uint32_t>(gc("game.const.seed_multiplier"));
    uint32_t i = static_cast<uint32_t>(gc("game.const.seed_increment"));
    return x * m + i;
}

static uint32_t unit_rng_mod(void* unit, uint32_t modulus, uint32_t unbound) {
    uint32_t r = 0;
    return inl::rng_next(B, unit, &r) ? r % modulus : unbound;
}

static int32_t clamp_level(int32_t x, int32_t mx) {
    if (x < 1) x = 1;
    if (x > mx) x = mx;
    return x;
}

/* ── MonPet row lookup (sec 1.1) ──────────────────────────────────── */

static CrMonPetRow* monpet_row_of(uint8_t bank, const void* unit) {
    if (!unit || !is_monster(unit) || !udata(unit)) return nullptr;
    if (!Core || !Core->monpet_table) return nullptr;
    CrMonPetTable* tbl = Core->monpet_table(bank);
    if (!tbl) return nullptr;

    void* md = udata(unit);
    int32_t link;
    uint32_t tf = rd<uint32_t>(md, gf("game.field.monster_data.type_flags"));
    if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_superunique"))) {
        uint32_t su_id = rd<uint32_t>(md, gf("game.field.monster_data.superunique_id"));
        auto get_su = gfn<void*(uint8_t, uint32_t)>("game.fn.get_superunique_record");
        if (!get_su) return nullptr;
        void* su = get_su(bank, su_id);
        if (!su) return nullptr;
        link = rd<int32_t>(su, gf("game.field.superunique_record.monpet_link"));
    } else {
        int16_t cid = uclass(unit);
        if (cid < 0) return nullptr;
        auto get_ms = gfn<void*(uint8_t, int32_t)>("game.fn.get_monstats_record");
        if (!get_ms) return nullptr;
        void* ms = get_ms(bank, cid);
        if (!ms) return nullptr;
        link = rd<int32_t>(ms, gf("game.field.monstats_record.monpet_link"));
    }
    if (link == gc("game.const.monpet_link_none")) return nullptr;
    if (link < 0 || link >= tbl->row_count) return nullptr;
    return &tbl->rows[link];
}

/* ── MonPet evaluation (sec 1.2) ──────────────────────────────────── */

struct EvalCtx {
    uint8_t bank;
    void* subject;
    void* other;
    CrMonPetTable* table;
    CrMonPetRow* subject_row;
    std::vector<uint32_t> visited;
};

static CrResolveResult eval_param_cb(void* raw, int32_t id);
static CrResolveResult eval_func_cb(void* raw, int32_t id,
                                     const int32_t* args, int32_t argc);

static int32_t eval_monpet(uint8_t bank, void* subject, void* other,
                           uint32_t offset) {
    if (!Core || !Core->monpet_table || !Core->monpet_evaluate) return 0;
    CrMonPetTable* tbl = Core->monpet_table(bank);
    if (!tbl || tbl->row_count <= 0) return 0;
    if (offset >= static_cast<uint32_t>(tbl->code_length)) return 0;

    EvalCtx ctx{};
    ctx.bank = bank;
    ctx.subject = subject;
    ctx.other = other;
    ctx.table = tbl;
    ctx.subject_row = nullptr;
    if (subject && is_monster(subject) && udata(subject))
        ctx.subject_row = monpet_row_of(bank, subject);
    ctx.visited.push_back(offset);

    CrResolvers resolvers{};
    resolvers.param = eval_param_cb;
    resolvers.func = eval_func_cb;
    resolvers.ctx = &ctx;

    int32_t value = 0;
    bool ok = Core->monpet_evaluate(bank, offset, &resolvers, &value);
    return ok ? value : 0;
}

static CrResolveResult eval_param_cb(void* raw, int32_t id) {
    auto* ctx = static_cast<EvalCtx*>(raw);
    if (id < 0 || id > 8) return {0, false};

    switch (id) {
    case 0: {
        if (!ctx->subject) return {0, true};
        int32_t life = 0, maxl = 0;
        if (!read_unit_stat(ctx->subject, static_cast<int32_t>(gc("game.const.stat_life")), 0, &life) ||
            !read_unit_stat(ctx->subject, static_cast<int32_t>(gc("game.const.stat_max_life")), 0, &maxl))
            return {0, true};
        int32_t l = life >> 8;
        int32_t m = maxl >> 8;
        if (m == 0) return {0, true};
        return {l * 100 / m, true};
    }
    case 1: {
        if (!ctx->subject || !is_monster(ctx->subject) || !udata(ctx->subject))
            return {0, true};
        void* md = udata(ctx->subject);
        uint8_t fixed = rd<uint8_t>(md, gf("game.field.monster_data.fixed_tier_set"));
        if (fixed) {
            int32_t ft = rd<int32_t>(md, gf("game.field.monster_data.fixed_tier"));
            return {(ft <= 2) ? ft + 1 : 0, true};
        }
        auto match = gfn<int32_t(uint8_t, int32_t, void*, int32_t, int32_t)>(
            "game.fn.monster_matches_tier");
        if (match) {
            int32_t tqk = static_cast<int32_t>(gc("game.const.tier_query_kind"));
            for (int k = 0; k < 3; ++k) {
                if (match(ctx->bank, tqk, const_cast<void*>(
                    static_cast<const void*>(ctx->subject)), 0, k))
                    return {k + 1, true};
            }
        }
        return {0, true};
    }
    case 2: {
        if (!ctx->subject) return {0, true};
        int32_t lv = 0;
        if (!read_unit_stat(ctx->subject, static_cast<int32_t>(gc("game.const.stat_level")), 0, &lv))
            return {0, true};
        return {lv, true};
    }
    case 3: {
        if (!ctx->subject || !is_monster(ctx->subject) || !udata(ctx->subject))
            return {0, true};
        void* md = udata(ctx->subject);
        uint32_t tf = rd<uint32_t>(md, gf("game.field.monster_data.type_flags"));
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_champion"))) return {2, true};
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_superunique"))) return {3, true};
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_minion"))) return {4, true};
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_rank_a"))) return {5, true};
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_rank_b"))) return {6, true};
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_unique"))) return {1, true};
        return {0, true};
    }
    case 4: case 5: case 6: case 7: case 8: {
        int slot = id - 4;
        if (!ctx->subject_row) return {0, true};
        int32_t off = ctx->subject_row->formula_slot[slot];
        if (off < 0) return {0, true};
        if (!ctx->table || off >= ctx->table->code_length) return {0, true};
        for (uint32_t v : ctx->visited)
            if (v == static_cast<uint32_t>(off)) return {0, true};
        if (ctx->visited.size() >= 32) return {0, true};
        ctx->visited.push_back(static_cast<uint32_t>(off));

        CrResolvers r{};
        r.param = eval_param_cb;
        r.func = eval_func_cb;
        r.ctx = ctx;
        int32_t val = 0;
        bool ok = Core->monpet_evaluate(ctx->bank, static_cast<uint32_t>(off), &r, &val);
        ctx->visited.pop_back();
        return {ok ? val : 0, true};
    }
    }
    return {0, false};
}

static CrResolveResult eval_func_cb(void* raw, int32_t id,
                                     const int32_t* args, int32_t argc) {
    auto* ctx = static_cast<EvalCtx*>(raw);
    if (id == 8 && argc >= 2 && args[0] == 8) {
        void* tested = ctx->subject;
        if (tested && (is_missile(tested) || rd<int32_t>(tested, gf("game.field.unit.kind")) ==
                       gc("game.const.unit_kind_item")))
            tested = ctx->other;
        if (!tested || !is_monster(tested) || !udata(tested))
            return {0, true};
        int32_t mid = args[1];
        if (mid < 1 || mid > 255) return {0, true};
        return {has_modifier_id(udata(tested), static_cast<uint8_t>(mid)) ? 1 : 0, true};
    }

    const inl::CalcEntry* e = inl::calc_entry(B, id);
    if (!e || !e->fn) return {0, false};
    if (e->arity >= 0 && e->arity != argc) return {0, false};

    int32_t a0 = argc > 0 ? args[0] : 0;
    int32_t a1 = argc > 1 ? args[1] : 0;
    int32_t a2 = argc > 2 ? args[2] : 0;
    auto cfn = reinterpret_cast<int32_t(*)(uint8_t, int32_t, int32_t, int32_t, void*)>(e->fn);
    return {cfn(ctx->bank, a0, a1, a2, nullptr), true};
}

/* ── ThreatBonus (sec 3, 1129/1130) ──────────────────────────────── */

static int64_t threat_bonus(void* game, void* boss, void* target) {
    if (!boss || !target) return 0;
    if (!is_player(target)) return 0;
    uint32_t tflags = rd<uint32_t>(target, gf("game.field.unit.flags"));
    if (tflags & static_cast<uint32_t>(gc("game.const.unit_flag_threat_excluded"))) return 0;
    int32_t mode = rd<int32_t>(target, gf("game.field.unit.mode"));
    if (mode == gc("game.const.player_mode_death") ||
        mode == gc("game.const.player_mode_dead")) return 0;

    uint32_t bid = uid(boss);
    int16_t bcls = uclass(boss);
    void* tlist = inl::statlist_find_by_state_and_source(
        B, target, static_cast<int32_t>(gc("game.const.state_prime_evil_threat")), bid, bcls);
    if (!tlist) return 0;
    uint8_t bank = game ? rd<uint8_t>(game, gf("game.field.game.game_version")) : 0;
    int32_t threat = 0;
    if (!read_statlist_stat(bank, tlist, static_cast<int32_t>(gc("game.const.stat_threat")), 0, &threat))
        return 0;
    if (threat == 0) return 0;
    if (!game) return 0;
    int32_t diff = rd<int32_t>(game, gf("game.field.game.difficulty"));
    if (diff >= 3) return 0;
    if (bcls < 0) return 0;
    auto get_ms = gfn<void*(uint8_t, int32_t)>("game.fn.get_monstats_record");
    if (!get_ms) return 0;
    void* ms = get_ms(bank, bcls);
    if (!ms) return 0;

    intptr_t tr_off = gf("game.field.monstats_record.threat_range");
    auto* ranges = reinterpret_cast<const int32_t*>(
        static_cast<const char*>(ms) + tr_off);
    int32_t range = ranges[diff];

    int32_t tx = 0, ty = 0;
    if (!inl::position(B, target, &tx, &ty)) return 0;
    auto dist_fn = gfn<int32_t(void*, int32_t, int32_t)>("game.fn.unit_distance_to");
    int32_t dist = dist_fn ? dist_fn(boss, tx, ty) : 0;

    int32_t f;
    if (range == 0) {
        f = 100;
    } else {
        int32_t p;
        if (dist > range) {
            p = 0;
        } else {
            int32_t d = dist > 0 ? dist : 0;
            p = (range - d) * 100 / range;
        }
        int32_t denom = 295 - 2 * p;
        if (denom <= 0) denom = 1;
        int32_t raw = p * 100 / denom;
        f = raw < 0 ? 0 : (raw > 100 ? 100 : raw);
    }
    return static_cast<int64_t>(f) * threat / 100;
}

/* ── BindExpired callback ─────────────────────────────────────────── */

static void bind_expired(void* unit, int32_t state, void* list) {
    auto set_state = gfn<void(void*, int32_t, int32_t)>("game.fn.set_unit_state");
    if (set_state) set_state(unit, state, 0);

    auto ugame = gfn<void*(void*)>("game.fn.unit_game");
    void* game = ugame ? ugame(unit) : nullptr;
    if (!game || !list) return;

    uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
    int32_t tkind = 0, tid = 0;
    if (!read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_tether_kind")), 0, &tkind) ||
        !read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_tether_id")), 0, &tid))
        return;

    if (tkind != gc("game.const.unit_kind_missile")) return;
    if (tid == 0 || tid == static_cast<int32_t>(0xFFFFFFFF)) return;

    auto find = gfn<void*(void*, int32_t, int32_t)>("game.fn.find_unit");
    if (!find) return;
    void* tether = find(game, tkind, tid);
    if (!tether || !udata(tether)) return;
    wr<int32_t>(udata(tether), gf("game.field.missile_data.life_value"), 40);
}

/* forward declarations */
static void Export_ApplyAuraEnchanted(void* monster, uint32_t modifierId, int32_t apply);

/* ═══════════════════════════════════════════════════════════════════ */
/* Exports                                                            */
/* ═══════════════════════════════════════════════════════════════════ */

/* 1027 CreateMirroredUnitInstance */
static void* Export_CreateMirroredUnitInstance(
    void* a1, void* out, void* a3, void* a4, uint32_t a5, void* source)
{
    try {
        if (source) {
            auto has = gfn<int32_t(void*, int32_t)>("game.fn.unit_has_state");
            if (has && has(source, static_cast<int32_t>(gc("game.const.state_shared_stash")))) {
                ol::cr::stash::note_tab_body(uid(source));
                ol::cr::stash::detach_entity(rd<void*>(source, gf("game.field.unit.instance_key")));
                inl::mirror_result_clear(out);
                return out;
            }
        }
        auto orig = gfn<void*(void*, void*, void*, void*, uint32_t, void*)>(
            "game.fn.orig_CreateMirroredUnitInstance");
        return orig ? orig(a1, out, a3, a4, a5, source) : nullptr;
    } catch (...) { return nullptr; }
}

/* 1069 SendDebugMissileUpdateToObservers */
static int64_t Export_SendDebugMissileUpdateToObservers(
    int64_t a1, int64_t a2, int64_t a3, int64_t a4)
{
    try {
        bool mod_dis = core_mod_disabled_debug();
        auto* dvar = static_cast<const uint8_t*>(gv("game.var.debug_disabled"));
        if (!mod_dis && dvar && *dvar == 0) {
            auto orig = gfn<int64_t(int64_t, int64_t, int64_t, int64_t)>(
                "game.fn.orig_SendDebugMissileUpdateToObservers");
            return orig ? orig(a1, a2, a3, a4) : 0;
        }
        return 0;
    } catch (...) { return 0; }
}

/* 1074 EvaluateMonPetCalc */
static int32_t Export_EvaluateMonPetCalc(
    uint8_t bank, void* subject, void* other, uint32_t offset)
{
    try { return eval_monpet(bank, subject, other, offset); }
    catch (...) { return 0; }
}

/* 1076 ValidateBindDemonTarget */
static bool Export_ValidateBindDemonTarget(
    uint8_t bank, void* caster, void* target, void* skill, uint8_t requireCheck)
{
    try {
        if (!caster || !target || !skill) return false;
        auto gdt = gfn<void*(uint8_t)>("game.fn.get_data_tables");
        if (!gdt || !gdt(bank)) return false;

        int32_t state_id = rd<int32_t>(skill, gf("game.field.skill_record.state_id"));
        void* tables = gdt(bank);
        int32_t scount = rd<int32_t>(tables, gf("game.field.data_tables.state_count"));
        if (state_id < 0 || state_id >= scount) return false;

        if (!is_monster(target)) return false;
        if (unit_is_dying(target) != 0) return false;
        auto htf = gfn<int32_t(void*, uint32_t)>("game.fn.monster_has_type_flags");
        if (htf && htf(target, static_cast<uint32_t>(gc("game.const.monster_flags_unbindable"))))
            return false;

        CrMonPetRow* row = monpet_row_of(bank, target);
        if (!row || row->bindable == -1) return false;

        auto immune = gfn<int32_t(void*)>("game.fn.monster_is_bind_immune");
        if (immune && immune(target) != 0) return false;

        auto cantar = gfn<int32_t(void*, int32_t, int32_t, int32_t, int32_t)>(
            "game.fn.unit_can_be_targeted");
        int32_t r = cantar ? cantar(target, 1, 0, 0, 0) : 0;
        if (requireCheck == 0) return r != 0;
        if (r == 0) return false;

        if (row->formula_slot[1] != -1)
            return eval_monpet(bank, target, caster, static_cast<uint32_t>(row->formula_slot[1])) != 0;
        return true;
    } catch (...) { return false; }
}

/* 1077 ServerSkillStartBindDemon */
static int64_t Export_ServerSkillStartBindDemon(
    void* game, void* caster, int32_t skillId, int32_t skillLevel)
{
    try {
        if (!game || !caster || !is_player(caster)) return 0;
        uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
        auto get_skill = gfn<void*(uint8_t, int32_t)>("game.fn.get_skill_record");
        if (!get_skill) return 0;
        void* skill = get_skill(bank, skillId);
        auto get_target = gfn<void*(void*, void*)>("game.fn.server_skill_target");
        if (!get_target) return 0;
        void* target = get_target(game, caster);
        if (!skill || !target) return 0;
        if (!Export_ValidateBindDemonTarget(bank, caster, target, skill, 1)) return 0;

        int32_t state_bd = static_cast<int32_t>(gc("game.const.state_bind_demon"));
        auto find_state = gfn<void*(void*, int32_t)>("game.fn.statlist_find_by_state");
        void* list = find_state ? find_state(caster, state_bd) : nullptr;

        uint32_t target_id = uid(target);
        int32_t frame = rd<int32_t>(game, gf("game.field.game.frame"));

        auto list_expiry = gfn<void(void*, int32_t)>("game.fn.statlist_set_expiry");
        auto sched = gfn<void(void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t)>(
            "game.fn.schedule_unit_event");

        if (!list) {
            /* start a new bind */
            auto create = gfn<void*(int32_t, int32_t, int32_t, uint32_t)>(
                "game.fn.statlist_create");
            if (!create) return 0;
            int32_t expiry = frame + 20;
            void* nl = create(static_cast<int32_t>(gc("game.const.statlist_kind_timed")),
                              expiry,
                              rd<int32_t>(caster, gf("game.field.unit.kind")),
                              uid(caster));
            if (!nl) return 0;
            attach_statlist(caster, nl, static_cast<int32_t>(gc("game.const.statlist_attach_mode")));

            auto set_st = gfn<void(void*, int32_t)>("game.fn.statlist_set_state");
            if (set_st) set_st(nl, state_bd);
            auto set_cb = gfn<void(void*, void(*)(void*, int32_t, void*))>(
                "game.fn.statlist_set_expire_callback");
            if (set_cb) set_cb(nl, bind_expired);

            if (write_statlist_stat(bank, nl, static_cast<int32_t>(gc("game.const.stat_bound_skill")),
                                    skillId, 0)) {
                write_statlist_stat(bank, nl, static_cast<int32_t>(gc("game.const.stat_bind_refreshes")),
                                    1, 0);
                write_statlist_stat(bank, nl, static_cast<int32_t>(gc("game.const.stat_bound_target")),
                                    static_cast<int32_t>(target_id), 0);
            }

            if (sched) sched(game, caster,
                static_cast<int32_t>(gc("game.const.event_statlist_expire")),
                expiry, 0, 0, 0);
            auto set_state = gfn<void(void*, int32_t, int32_t)>("game.fn.set_unit_state");
            if (set_state) set_state(caster, state_bd, 1);

            /* tether missile */
            int32_t srv_missile = rd<int32_t>(skill, gf("game.field.skill_record.server_missile"));
            int32_t tx = 0, ty = 0;
            if (srv_missile >= 0 && inl::position(B, target, &tx, &ty)) {
                auto cm = gfn<void*(void*, const void*)>("game.fn.create_server_missile");
                void* tether = nullptr;
                if (cm) {
                    alignas(16) uint8_t params[0x98]{};
                    fill_missile_create_params(
                        params,
                        static_cast<uint32_t>(gc("game.const.missile_create_default")),
                        caster, target, srv_missile, tx, ty, skillId, skillLevel, 0);
                    tether = cm(game, params);
                }
                if (tether &&
                    write_statlist_stat(bank, nl, static_cast<int32_t>(gc("game.const.stat_tether_kind")),
                                        static_cast<int32_t>(gc("game.const.unit_kind_missile")), 0)) {
                    write_statlist_stat(bank, nl, static_cast<int32_t>(gc("game.const.stat_tether_id")),
                                        static_cast<int32_t>(uid(tether)), 0);
                    if (udata(tether)) {
                        void* td = udata(tether);
                        uint32_t mf = rd<uint32_t>(td, gf("game.field.missile_data.flags"));
                        mf |= static_cast<uint32_t>(gc("game.const.missile_flag_has_link"));
                        wr<uint32_t>(td, gf("game.field.missile_data.flags"), mf);
                        wr<int32_t>(td, gf("game.field.missile_data.link_kind"),
                                    rd<int32_t>(target, gf("game.field.unit.kind")));
                        wr<uint32_t>(td, gf("game.field.missile_data.link_id"),
                                     uid(target));
                    }
                }
            }
            return 1;
        }

        /* existing list */
        int32_t bound_target = -1;
        read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_bound_target")), 0,
                           &bound_target);
        if (static_cast<uint32_t>(bound_target) != target_id) {
            auto set_state = gfn<void(void*, int32_t, int32_t)>("game.fn.set_unit_state");
            if (set_state) set_state(caster, state_bd, 0);
            return 0;
        }

        /* refresh */
        int32_t new_expiry = frame + 7;
        if (list_expiry) list_expiry(list, new_expiry);
        if (sched) sched(game, caster,
            static_cast<int32_t>(gc("game.const.event_statlist_expire")),
            new_expiry, 0, 0, 0);
        auto set_af = gfn<void(void*, int32_t)>("game.fn.unit_set_action_flag");
        if (set_af) set_af(caster, static_cast<int32_t>(gc("game.const.action_flag_channel")));
        auto upf = gfn<void(void*, void*, int32_t, int32_t)>("game.fn.unit_update_flags");
        if (upf) upf(game, caster,
            static_cast<int32_t>(gc("game.const.unit_flag_channel_refresh")), 0);

        int32_t refreshes = 0;
        read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_bind_refreshes")), 0,
                           &refreshes);
        write_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_bind_refreshes")),
                            refreshes + 1, 0);

        /* extend tether */
        int32_t tkind = 0, tid = 0;
        read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_tether_kind")), 0, &tkind);
        read_statlist_stat(bank, list, static_cast<int32_t>(gc("game.const.stat_tether_id")), 0, &tid);
        if (tkind == gc("game.const.unit_kind_missile") && tid != 0 &&
            tid != static_cast<int32_t>(0xFFFFFFFF)) {
            auto find = gfn<void*(void*, int32_t, int32_t)>("game.fn.find_unit");
            void* tether = find ? find(game, tkind, tid) : nullptr;
            if (tether && udata(tether)) {
                void* td = udata(tether);
                int32_t lv = rd<int32_t>(td, gf("game.field.missile_data.life_value"));
                int32_t lt = rd<int32_t>(td, gf("game.field.missile_data.life_total"));
                int32_t t = (lv + 39) / 40;
                if (t < lt - t + 7)
                    wr<int32_t>(td, gf("game.field.missile_data.life_value"), (t + 7) * 40);
            }
        }
        return 1;
    } catch (...) { return 0; }
}

/* 1078 ApplyBindDemonBoundStats */
static void Export_ApplyBindDemonBoundStats(void* owner, void* monster) {
    try {
        if (!owner || !monster) return;

        if (is_monster(monster) && udata(monster) &&
            (core_aura_rules_32() || core_bind_rules_32())) {
            void* md = udata(monster);
            uint32_t tf = rd<uint32_t>(md, gf("game.field.monster_data.type_flags"));
            tf |= static_cast<uint32_t>(gc("game.const.monster_flag_bind_rules"));
            wr<uint32_t>(md, gf("game.field.monster_data.type_flags"), tf);
        }

        auto orig = gfn<void(void*, void*)>("game.fn.orig_ApplyBindDemonBoundStats");
        if (orig) orig(owner, monster);

        uint8_t bank = ubank(monster);
        CrMonPetRow* row = monpet_row_of(bank, monster);
        if (!row) goto check_aura;
        {
            auto ul = gfn<void*(void*)>("game.fn.unit_statlist");
            if (!ul || !ul(monster)) goto check_aura;
            auto ugame = gfn<void*(void*)>("game.fn.unit_game");
            void* game = ugame ? ugame(monster) : nullptr;
            if (!game) goto check_aura;
            auto gdt = gfn<void*(uint8_t)>("game.fn.get_data_tables");
            void* tables = gdt ? gdt(bank) : nullptr;
            if (!tables) goto check_aura;
            auto set_base =
                (!WideSetUnitStat ||
                 ol_cr_bindings_is_bound(B, "game.fn.set_unit_base_stat", OL_CR_BIND_FN))
                    ? gfn<void(void*, int32_t, int32_t, int32_t)>("game.fn.set_unit_base_stat")
                    : nullptr;
            auto bcast = gfn<void(void*, void*, int32_t, int32_t, int32_t, const void*, const void*, int32_t)>(
                "game.fn.broadcast_stat_change");
            auto token = gfn<int32_t(void*)>("game.fn.stat_update_token");
            const bool can_bcast = bcast && token &&
                ol_cr_bindings_is_bound(B, "game.field.itemstatcost.item_event", OL_CR_BIND_FIELD) &&
                ol_cr_bindings_is_bound(B, "game.field.itemstatcost.item_event_func", OL_CR_BIND_FIELD) &&
                ol_cr_bindings_is_bound(B, "game.const.stat_change_kind", OL_CR_BIND_CONST) &&
                ol_cr_bindings_is_bound(B, "game.const.stat_change_mode", OL_CR_BIND_CONST);

            for (int k = 0; k < 5; ++k) {
                int32_t stat = row->bound_stat[k];
                void* isc_r = stat < 0 ? nullptr : inl::itemstatcost_row(B, tables, static_cast<uint64_t>(stat));
                if (!isc_r) continue;
                int32_t val = eval_monpet(bank, monster, owner,
                    static_cast<uint32_t>(row->bound_stat_formula[k]));
                bool fixed_point = false;
                if (inl::stat_is_fixed_point(B, stat, &fixed_point) && fixed_point) val <<= 8;
                if (set_base) {
                    set_base(monster, stat, val, 0);
                } else if (WideSetUnitStat) {
                    WideSetUnitStat(monster, static_cast<uint32_t>(stat), val, 0);
                }
                if (can_bcast) {
                    const void* item_events =
                        static_cast<const char*>(isc_r) + gf("game.field.itemstatcost.item_event");
                    const void* item_event_funcs =
                        static_cast<const char*>(isc_r) + gf("game.field.itemstatcost.item_event_func");
                    bcast(game, monster, stat,
                          static_cast<int32_t>(gc("game.const.stat_change_kind")),
                          token(monster), item_events, item_event_funcs,
                          static_cast<int32_t>(gc("game.const.stat_change_mode")));
                }
            }
        }
check_aura:
        if (core_aura_rules_32() && is_monster(monster) && udata(monster)) {
            uint8_t ae = static_cast<uint8_t>(gc("game.const.monumod_aura_enchanted"));
            if (has_modifier_id(udata(monster), ae))
                Export_ApplyAuraEnchanted(monster,
                    static_cast<uint32_t>(gc("game.const.monumod_aura_enchanted")), 1);
        }
    } catch (...) {}
}

/* 1079 ClientSkillStartBindDemon */
static int64_t Export_ClientSkillStartBindDemon(
    void* caster, int32_t skillId, int32_t arg3)
{
    try {
        if (!caster) return 0;
        uint8_t bank = ubank(caster);
        auto gsk = gfn<void*(uint8_t, int32_t)>("game.fn.get_skill_record");
        if (!gsk) return 0;
        void* skill = gsk(bank, skillId);
        if (!skill) return 0;
        auto cst = gfn<void*(void*)>("game.fn.client_skill_target");
        void* target = cst ? cst(caster) : nullptr;
        if (target && Export_ValidateBindDemonTarget(bank, caster, target, skill, 1)) {
            auto orig = gfn<int64_t(void*, int32_t, int32_t)>(
                "game.fn.orig_ClientSkillStartBindDemon");
            return orig ? orig(caster, skillId, arg3) : 0;
        }
        if (!is_monster(caster)) {
            auto fail = gfn<void(void*, int32_t)>("game.fn.client_skill_fail");
            if (fail) fail(caster, static_cast<int32_t>(gc("game.const.skill_fail_reason_bind")));
        }
        return 0;
    } catch (...) { return 0; }
}

/* 1083 FinalizeMissileLinkSpawn */
static uint64_t Export_FinalizeMissileLinkSpawn(
    void* ctx, void** spawned, int64_t a3, int64_t a4)
{
    try {
        auto orig = gfn<uint64_t(void*, void**, int64_t, int64_t)>(
            "game.fn.orig_FinalizeMissileLinkSpawn");
        uint64_t r = orig ? orig(ctx, spawned, a3, a4) : 0;

        if (!ctx || !spawned || !*spawned) return r;
        void* missile = rd<void*>(ctx, gf("game.field.link_spawn.missile"));
        void* owner = rd<void*>(ctx, gf("game.field.link_spawn.owner"));
        if (!missile || !owner) return r;
        auto ugame = gfn<void*(void*)>("game.fn.unit_game");
        void* game = ugame ? ugame(owner) : nullptr;
        if (!game) return r;

        uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
        int16_t mcls = uclass(missile);
        auto get_mr = gfn<void*(uint8_t, int32_t)>("game.fn.get_missile_record");
        void* rec = (get_mr && mcls >= 0) ? get_mr(bank, mcls) : nullptr;
        if (!rec) return r;
        int32_t lc = rd<int32_t>(rec, gf("game.field.missile_record.link_calc"));
        if (lc == 0) return r;

        auto emc = gfn<int32_t(uint8_t, void*, void*, int32_t, int32_t, int32_t)>(
            "game.fn.eval_missile_calc");
        auto ml = gfn<int32_t(void*)>("game.fn.missile_level");
        if (!emc || !ml) return r;
        int32_t v = emc(bank, missile, owner, lc, mcls, ml(missile));
        if (v <= 0) return r;

        int32_t frame = rd<int32_t>(game, gf("game.field.game.frame"));
        auto mlt = gfn<int32_t(void*)>("game.fn.missile_lifetime");
        int32_t lt = mlt ? mlt(*spawned) : 0;
        auto attach = gfn<int32_t(void*, void*, int32_t, int32_t, int32_t, int32_t,
                                    void*, void*)>(
            "game.fn.attach_missile_link");
        auto cb = ol_cr_bindings_get_fn(B, "game.fn.missile_link_callback");
        auto closure_fn = gv("game.var.missile_link_closure_fn");

        if (!attach || !cb || !closure_fn) return r;
        struct Closure { void* fn; void** game_ptr; } closure{closure_fn, &game};
        int32_t res = attach(owner, *spawned, v,
                             static_cast<int32_t>(gc("game.const.missile_link_kind")),
                             frame, frame + lt, cb, &closure);
        return res ? 1u : 0u;
    } catch (...) { return 0; }
}

/* 1084 HitSpawnHerald */
static int64_t Export_HitSpawnHerald(void* game, void* missile) {
    try {
        if (core_consume_pending_herald(game, missile)) return 1;
        if (!game) return 1;
        if (!missile || !is_missile(missile)) return 1;
        void* path = rd<void*>(missile, gf("game.field.unit.path"));
        if (!path) return 1;
        int16_t cls = uclass(missile);
        if (cls < 0) return 1;
        uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
        auto get_mr = gfn<void*(uint8_t, int32_t)>("game.fn.get_missile_record");
        void* rec = get_mr ? get_mr(bank, cls) : nullptr;
        if (!rec) return 1;
        int32_t hc = rd<int32_t>(rec, gf("game.field.missile_record.herald_calc"));
        if (hc == 0) return 1;

        auto mo = gfn<void*(void*, void*)>("game.fn.missile_owner");
        void* owner = mo ? mo(game, missile) : nullptr;
        auto emc = gfn<int32_t(uint8_t, void*, void*, int32_t, int32_t, int32_t)>(
            "game.fn.eval_missile_calc");
        auto ml = gfn<int32_t(void*)>("game.fn.missile_level");
        if (!emc || !ml) return 1;
        int32_t v = emc(bank, missile, owner, hc, cls, ml(missile));
        if (v < 1 || v > 32767) return 1;

        auto uroom = gfn<void*(void*)>("game.fn.unit_room");
        void* room = uroom ? uroom(missile) : nullptr;
        if (!room) return 1;

        auto px = gfn<int32_t(void*)>("game.fn.path_x");
        auto py = gfn<int32_t(void*)>("game.fn.path_y");
        int32_t x = px ? px(path) : 0;
        int32_t y = py ? py(path) : 0;

        int32_t ht_override = rd<int32_t>(rec, gf("game.field.missile_record.herald_tier_override"));
        intptr_t ht_off = gf("game.field.game.herald_tier");
        int32_t prev_tier = rd<int32_t>(game, ht_off);
        if (ht_override > 0) wr<int32_t>(game, ht_off, ht_override);
        auto spawn = gfn<void(void*, int32_t, int32_t, int32_t, void*)>(
            "game.fn.spawn_herald_at");
        if (spawn) spawn(game, x, y, v, room);
        wr<int32_t>(game, ht_off, prev_tier);
        return 1;
    } catch (...) { return 1; }
}

/* 1085 ClientDoHerald */
static bool should_spawn_trail(void* missile, int32_t frame, uint8_t bank,
                                int16_t cls, int32_t level, void* ctx) {
    auto emc = gfn<int32_t(uint8_t, void*, void*, int32_t, int32_t, int32_t)>(
        "game.fn.eval_missile_calc");
    if (!emc) return false;
    void* rec_check = nullptr;
    auto get_mr = gfn<void*(uint8_t, int32_t)>("game.fn.get_missile_record");
    if (get_mr) rec_check = get_mr(bank, cls);
    if (!rec_check) return false;
    int32_t tc = rd<int32_t>(rec_check, gf("game.field.missile_record.trail_calc"));
    int32_t n = emc(bank, missile, ctx, tc, cls, level);
    if (n >= 1) return frame % n == 0;

    int32_t trail_count = rd<int32_t>(rec_check, gf("game.field.missile_record.trail_count"));
    void* md = udata(missile);
    if (!md) return false;
    int32_t trail_mul = rd<int32_t>(md, gf("game.field.missile_data.trail_multiplier"));
    int32_t total = rd<int32_t>(md, gf("game.field.missile_data.life_total"));
    int64_t count = static_cast<int64_t>(trail_count) * trail_mul;
    if (count <= 0 || count >= (1LL << 31)) return false;
    if (frame <= 0 || total <= 0 || frame >= total) return false;
    double step = static_cast<double>(total) / (count + 1);
    int64_t k = static_cast<int64_t>(std::round(static_cast<double>(frame) / step));
    if (k < 1 || k > count) return false;
    return frame == static_cast<int32_t>(std::round(step * static_cast<double>(k)));
}

static int64_t Export_ClientDoHerald(void* missile, float arg2) {
    try {
        if (!missile) return 0;
        if (!is_missile(missile) || !udata(missile) ||
            !rd<void*>(missile, gf("game.field.unit.path")) || uclass(missile) < 0) {
            auto orig = gfn<int64_t(void*, float)>("game.fn.orig_ClientDoHerald");
            return orig ? orig(missile, arg2) : 0;
        }

        uint8_t bank = ubank(missile);
        int16_t cls = uclass(missile);
        auto get_mr = gfn<void*(uint8_t, int32_t)>("game.fn.get_missile_record");
        void* rec = get_mr ? get_mr(bank, cls) : nullptr;
        if (!rec) return 0;

        void* md = udata(missile);
        int32_t level = rd<int32_t>(md, gf("game.field.missile_data.level"));
        void* path = rd<void*>(missile, gf("game.field.unit.path"));

        auto mframe = gfn<int32_t(void*)>("game.fn.missile_frame");
        int32_t frame = mframe ? mframe(missile) : 0;

        if (frame == 0) {
            auto psf = gfn<void(void*, int32_t)>("game.fn.path_set_flags");
            if (psf) psf(path, static_cast<int32_t>(gc("game.const.path_flag_client_herald")));
        }

        auto cmc = gfn<void*(void*)>("game.fn.client_missile_context");
        void* ctx = cmc ? cmc(missile) : nullptr;
        auto px = gfn<int32_t(void*)>("game.fn.path_x");
        auto py = gfn<int32_t(void*)>("game.fn.path_y");
        int32_t x = px ? px(path) : 0;
        int32_t y = py ? py(path) : 0;

        /* burst */
        int32_t burst_missile = rd<int32_t>(rec, gf("game.field.missile_record.burst_missile"));
        int32_t burst_frame = rd<int32_t>(rec, gf("game.field.missile_record.burst_frame"));
        if (burst_missile >= 0 && frame == burst_frame) {
            int32_t skill_id = rd<int32_t>(md, gf("game.field.missile_data.skill_id"));
            uint32_t cok = rd<uint32_t>(missile, gf("game.field.unit.client_owner_key"));
            auto ccm = gfn<void*(const void*, int32_t)>("game.fn.create_client_missile");
            if (ccm) {
                alignas(16) uint8_t params[0x98]{};
                fill_missile_create_params(
                    params,
                    static_cast<uint32_t>(gc("game.const.missile_create_default")),
                    ctx, nullptr, burst_missile, x, y, skill_id, level, cok);
                ccm(params, 0);
            }
            auto orig = gfn<int64_t(void*, float)>("game.fn.orig_ClientDoHerald");
            return orig ? orig(missile, arg2) : 0;
        }

        /* trail check */
        int32_t trail_missile = rd<int32_t>(rec, gf("game.field.missile_record.trail_missile"));
        if (trail_missile < 0 ||
            !should_spawn_trail(missile, frame, bank, cls, level, ctx)) {
            auto orig = gfn<int64_t(void*, float)>("game.fn.orig_ClientDoHerald");
            return orig ? orig(missile, arg2) : 0;
        }

        /* trail spawn with collision check */
        auto uroom = gfn<void*(void*)>("game.fn.unit_room");
        auto rcc = gfn<int32_t(void*, int32_t, int32_t, int32_t)>(
            "game.fn.room_check_collision");

        int32_t nx = x, ny = y;
        for (int attempt = 0; attempt < 3; ++attempt) {
            nx = x + 3 - static_cast<int32_t>(unit_rng_mod(missile, 6, 0));
            ny = y + 3 - static_cast<int32_t>(unit_rng_mod(missile, 6, 0));
            void* room = uroom ? uroom(missile) : nullptr;
            if (room && rcc && rcc(room, nx, ny,
                static_cast<int32_t>(gc("game.const.collision_mask_trail"))) == 0)
                break;
        }

        int32_t skill_id = rd<int32_t>(md, gf("game.field.missile_data.skill_id"));
        uint32_t cok = rd<uint32_t>(missile, gf("game.field.unit.client_owner_key"));
        auto ccm = gfn<void*(const void*, int32_t)>("game.fn.create_client_missile");
        void* trail = nullptr;
        if (ccm) {
            alignas(16) uint8_t params[0x98]{};
            fill_missile_create_params(
                params,
                static_cast<uint32_t>(gc("game.const.missile_create_trail")),
                ctx, nullptr, trail_missile, nx, ny, skill_id, level, cok);
            trail = ccm(params, 0);
        }
        if (trail) {
            auto cmi = gfn<void(void*)>("game.fn.client_missile_init");
            if (cmi) cmi(trail);
        }
        auto orig = gfn<int64_t(void*, float)>("game.fn.orig_ClientDoHerald");
        return orig ? orig(missile, arg2) : 0;
    } catch (...) { return 0; }
}

/* 1086 DamageSoaringStrike */
static int64_t Export_DamageSoaringStrike(
    void* game, void* missile, void* target, void* damage)
{
    try {
        if (!game || !missile || !damage) return 0;
        if (!is_missile(missile)) return 0;
        int16_t cls = uclass(missile);
        if (cls < 0) return 0;
        uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
        auto get_mr = gfn<void*(uint8_t, int32_t)>("game.fn.get_missile_record");
        void* rec = get_mr ? get_mr(bank, cls) : nullptr;
        if (!rec) return 0;

        bool has_owner = false;
        void* owner = nullptr;
        if (inl::flag2(B, missile, "game.const.unit_flag_has_owner", &has_owner) && has_owner) {
            auto find = gfn<void*(void*, int32_t, int32_t)>("game.fn.find_unit");
            if (find) owner = find(game,
                rd<int32_t>(missile, gf("game.field.unit.owner_kind")),
                static_cast<int32_t>(rd<uint32_t>(missile, gf("game.field.unit.owner_id"))));
        }

        uint32_t df = rd<uint32_t>(rec, gf("game.field.missile_record.damage_flags"));
        uint32_t df2 = rd<uint32_t>(rec, gf("game.field.missile_record.damage_flags2"));
        intptr_t di_f = gf("game.field.damage_info.flags");
        intptr_t di_f2 = gf("game.field.damage_info.flags2");
        wr<uint32_t>(damage, di_f, rd<uint32_t>(damage, di_f) | df);
        wr<uint32_t>(damage, di_f2, rd<uint32_t>(damage, di_f2) | df2);

        void* md = udata(missile);
        if (!md) return 1;

        /* first hit */
        uint32_t mdf = rd<uint32_t>(md, gf("game.field.missile_data.flags"));
        if (!(mdf & static_cast<uint32_t>(gc("game.const.missile_flag_first_hit_done")))) {
            if (owner) {
                auto rsh = gfn<void(void*, int32_t, void*, void*, void*)>(
                    "game.fn.run_skill_hit_event");
                if (rsh) rsh(game, static_cast<int32_t>(gc("game.const.skill_event_hit")),
                             owner, target, damage);
            }
            mdf |= static_cast<uint32_t>(gc("game.const.missile_flag_first_hit_done"));
            wr<uint32_t>(md, gf("game.field.missile_data.flags"), mdf);
        }

        /* owner follow-up */
        int32_t ofu = rd<int32_t>(rec, gf("game.field.missile_record.owner_follow_up"));
        if (ofu != 0 &&
            !(mdf & static_cast<uint32_t>(gc("game.const.missile_flag_follow_up_done"))) &&
            owner && is_player(owner)) {
            uint32_t sf = rd<uint32_t>(md, gf("game.field.missile_data.state_flags"));
            if (!(sf & static_cast<uint32_t>(gc("game.const.missile_state_follow_up_blocked")))) {
                auto ofn = gfn<void*(void*)>("game.fn.owner_follow_up");
                void* x = ofn ? ofn(owner) : nullptr;
                if (x) {
                    auto afu = gfn<void(void*, void*, void*)>("game.fn.apply_owner_follow_up");
                    if (afu) afu(game, owner, x);
                    mdf |= static_cast<uint32_t>(gc("game.const.missile_flag_follow_up_done"));
                    wr<uint32_t>(md, gf("game.field.missile_data.flags"), mdf);
                }
            }
        }

        /* bonus roll */
        uint32_t mdf2 = rd<uint32_t>(md, gf("game.field.missile_data.flags2"));
        int32_t bc = rd<int32_t>(rec, gf("game.field.missile_record.bonus_calc"));
        if ((mdf2 & static_cast<uint32_t>(gc("game.const.missile_flag_bonus_enabled"))) && bc != 0) {
            auto emc = gfn<int32_t(uint8_t, void*, void*, int32_t, int32_t, int32_t)>(
                "game.fn.eval_missile_calc");
            int32_t lv = rd<int32_t>(md, gf("game.field.missile_data.level"));
            int32_t c = emc ? emc(bank, missile, owner, bc, cls, lv) : 0;
            if (c >= 1) {
                if (static_cast<int32_t>(unit_rng_mod(missile, 100, 100)) < c) {
                    uint32_t f2 = rd<uint32_t>(damage, di_f2);
                    f2 |= static_cast<uint32_t>(gc("game.const.damage_flag_bonus_hit"));
                    wr<uint32_t>(damage, di_f2, f2);
                }
            }
        }
        return 1;
    } catch (...) { return 0; }
}

/* 1087 GetMonPetRecordForUnit */
static void* Export_GetMonPetRecordForUnit(void* unit) {
    try {
        if (!unit) return nullptr;
        return monpet_row_of(ubank(unit), unit);
    } catch (...) { return nullptr; }
}

/* 1088 GetMonPetRecordForClass */
static void* Export_GetMonPetRecordForClass(uint8_t bank, int16_t classId) {
    try {
        if (classId < 0) return nullptr;
        if (!Core || !Core->monpet_table) return nullptr;
        auto get_ms = gfn<void*(uint8_t, int32_t)>("game.fn.get_monstats_record");
        if (!get_ms) return nullptr;
        void* ms = get_ms(bank, classId);
        if (!ms) return nullptr;
        int32_t link = rd<int32_t>(ms, gf("game.field.monstats_record.monpet_link"));
        if (link == gc("game.const.monpet_link_none")) return nullptr;
        CrMonPetTable* tbl = Core->monpet_table(bank);
        if (!tbl || link < 0 || link >= tbl->row_count) return nullptr;
        return &tbl->rows[link];
    } catch (...) { return nullptr; }
}

/* 1089 GetMonPetRecordForSuperUnique */
static void* Export_GetMonPetRecordForSuperUnique(uint8_t bank, uint32_t superUniqueId) {
    try {
        if (static_cast<int32_t>(superUniqueId) < 0) return nullptr;
        if (!Core || !Core->monpet_table) return nullptr;
        auto get_su = gfn<void*(uint8_t, uint32_t)>("game.fn.get_superunique_record");
        if (!get_su) return nullptr;
        void* su = get_su(bank, superUniqueId);
        if (!su) return nullptr;
        int32_t link = rd<int32_t>(su, gf("game.field.superunique_record.monpet_link"));
        if (link == gc("game.const.monpet_link_none")) return nullptr;
        CrMonPetTable* tbl = Core->monpet_table(bank);
        if (!tbl || link < 0 || link >= tbl->row_count) return nullptr;
        return &tbl->rows[link];
    } catch (...) { return nullptr; }
}

/* 1090 ValidateBindDemonTargetRuntime */
static bool Export_ValidateBindDemonTargetRuntime(
    void* caster, void* target, void* skill)
{
    try {
        if (!caster) return false;
        return Export_ValidateBindDemonTarget(ubank(caster), caster, target, skill, 0);
    } catch (...) { return false; }
}

/* 1091 ApplyAuraEnchanted */

struct AuraEntry { int32_t skill; int32_t div; int32_t alt_skill; int32_t alt_div; bool has_alt; };

static const int32_t AURA_SKILL_IDS[] = {98, 368, 108, 365, 123, 122, 369, 113, 115, 428};
static const int32_t AURA_DIV[]       = { 6,   6,   5,   7,   8,   8,   8,   6,   6,  10};

static const AuraEntry PRIMARY_TABLE[] = {
    {98,  6, 113, 6, true},
    {368, 6, 115, 6, true},
    {108, 5, 103, 10, true},
    {365, 7,   0,  0, false},
    {123, 8, 122, 8, true},
    {122, 8,   0,  0, false},
    {369, 8, 115, 6, true},
};

struct SecEntry { int32_t skill; int32_t div; };
static const SecEntry SECONDARY_TABLE[] = {
    {113, 6}, {115, 6}, {428, 10},
};

static int popcount32(uint32_t v) {
    int c = 0;
    while (v) { c += v & 1; v >>= 1; }
    return c;
}

static int nth_set_bit(uint32_t mask, int n) {
    for (int b = 0; b < 32; ++b) {
        if (mask & (1u << b)) {
            if (n == 0) return b;
            --n;
        }
    }
    return -1;
}

static void Export_ApplyAuraEnchanted(void* monster, uint32_t /*modifierId*/, int32_t apply) {
    try {
        bool ar32 = core_aura_rules_32();

        if (!monster) {
            if (ar32) return;
            auto orig = gfn<void(void*, uint32_t, int32_t)>(
                "game.fn.orig_ApplyAuraEnchanted");
            if (orig) orig(nullptr, 0, apply);
            return;
        }

        bool is_mon_data = is_monster(monster) && udata(monster);

        /* encounter path */
        if (is_mon_data && apply != 0) {
            auto ugame = gfn<void*(void*)>("game.fn.unit_game");
            void* game = ugame ? ugame(monster) : nullptr;
            CrModifierPolicy* pol = core_applied_policy(game, monster);
            if (pol) {
                if (!game) return;
                int32_t L = read_unit_stat_signed(monster, static_cast<int32_t>(gc("game.const.stat_level")), 0);
                int32_t Lc = L > 1 ? L : 1;

                uint32_t mask = pol->allowedAuraMask;
                if (L < 20) mask &= ~(1u << 6);
                int32_t maxLevel = pol->maxAuraLevel > 0 ? pol->maxAuraLevel : 99;

                uint32_t seed_m = static_cast<uint32_t>(gc("game.const.seed_multiplier"));
                uint32_t seed_i = static_cast<uint32_t>(gc("game.const.seed_increment"));
                uint32_t init_seed = rd<uint32_t>(game, gf("game.field.game.init_seed"));
                uint32_t unit_id = uid(monster);
                uint64_t s = static_cast<uint64_t>(init_seed ^ unit_id) * seed_m + seed_i;

                int32_t range = pol->maxAuras - pol->minAuras + 1;
                int32_t count = pol->minAuras;
                if (range > 0) count += static_cast<int32_t>((s & 0xFFFFFFFF) % static_cast<uint32_t>(range));
                int32_t pc = popcount32(mask);
                if (count > pc) count = pc;

                int32_t primary_skill = -1, primary_level = 0;
                int32_t secondary_skill = -1, secondary_level = 0;

                for (int pick = 0; pick < count && mask != 0; ++pick) {
                    uint64_t sn = (s & 0xFFFFFFFF) * seed_m + (s >> 32);
                    s = sn;
                    uint32_t draw = static_cast<uint32_t>(sn & 0xFFFFFFFF);
                    int32_t pc2 = popcount32(mask);
                    if (pc2 <= 0) break;
                    int32_t idx = static_cast<int32_t>(draw % static_cast<uint32_t>(pc2));
                    int b = nth_set_bit(mask, idx);
                    if (b < 0 || b >= 10) break;
                    int32_t skill = AURA_SKILL_IDS[b];
                    int32_t lv = clamp_level(Lc / AURA_DIV[b], maxLevel);
                    mask &= ~(1u << b);

                    if (pick == 0) {
                        primary_skill = skill;
                        primary_level = lv;
                        auto add = gfn<void(void*, int32_t, int32_t, int32_t)>(
                            "game.fn.add_unit_skill");
                        auto setact = gfn<void(void*, int32_t, int32_t, int32_t)>(
                            "game.fn.set_active_skill");
                        if (add) add(monster, skill, lv, 1);
                        if (setact) setact(monster, 0, skill, -1);
                    } else if (pick == 1) {
                        secondary_skill = skill;
                        secondary_level = lv;
                        /* aura list (sec 1.3) */
                        auto find_flag = gfn<void*(void*, int32_t)>(
                            "game.fn.statlist_find_by_flag");
                        uint8_t bank = ubank(monster);
                        void* al = find_flag ? find_flag(monster,
                            static_cast<int32_t>(gc("game.const.statlist_flag_aura"))) : nullptr;
                        if (!al) {
                            auto create = gfn<void*(int32_t, int32_t, int32_t, uint32_t)>(
                                "game.fn.statlist_create");
                            al = create ? create(
                                static_cast<int32_t>(gc("game.const.statlist_kind_plain")),
                                0, rd<int32_t>(monster, gf("game.field.unit.kind")),
                                uid(monster)) : nullptr;
                            if (al) attach_statlist(monster, al,
                                static_cast<int32_t>(gc("game.const.statlist_attach_mode")));
                        } else {
                            refresh_statlist(bank, al);
                        }
                        if (al)
                            write_statlist_stat(bank, al,
                                static_cast<int32_t>(gc("game.const.stat_aura")), lv, skill);
                    }
                }

                char buf[256];
                std::snprintf(buf, sizeof(buf),
                    "Encounter auras: unit %u, class %d, primary %d level %d, secondary %d level %d.",
                    uid(monster), static_cast<int>(uclass(monster)),
                    primary_skill, primary_level, secondary_skill, secondary_level);
                core_log_info(buf);
                return;
            }
        }

        /* non-AuraRules32: forward to original */
        if (!ar32) {
            auto orig = gfn<void(void*, uint32_t, int32_t)>(
                "game.fn.orig_ApplyAuraEnchanted");
            if (orig) orig(monster, 0, apply);
            return;
        }

        /* 3.2 native path */
        if (!is_mon_data || apply == 0) return;
        uint8_t bank = ubank(monster);
        int16_t cls = uclass(monster);

        if (cls == 704) {
            auto add = gfn<void(void*, int32_t, int32_t, int32_t)>("game.fn.add_unit_skill");
            auto setact = gfn<void(void*, int32_t, int32_t, int32_t)>("game.fn.set_active_skill");
            if (add) add(monster, 123, 20, 1);
            if (setact) setact(monster, 0, 123, -1);
            return;
        }

        int32_t L = read_unit_stat_signed(monster, static_cast<int32_t>(gc("game.const.stat_level")), 0);
        int32_t Lc = L > 1 ? L : 1;
        auto aura_seed = gfn<uint32_t(void*)>("game.fn.monster_aura_seed");
        uint32_t h = aura_seed ? aura_seed(monster) : 0;
        auto base_id = gfn<int32_t(void*)>("game.fn.monster_base_id");
        int32_t base = base_id ? base_id(monster) : 0;

        int entry_idx;
        if (base == 37) {
            entry_idx = 5;
        } else {
            uint32_t hv = hash_val(h);
            int32_t mod = (L >= 20) ? 7 : 6;
            entry_idx = static_cast<int>(hv % static_cast<uint32_t>(mod));
        }
        const AuraEntry& e = PRIMARY_TABLE[entry_idx];

        void* md = udata(monster);
        uint32_t tf = rd<uint32_t>(md, gf("game.field.monster_data.type_flags"));
        bool bind_rules = (tf & static_cast<uint32_t>(gc("game.const.monster_flag_bind_rules"))) != 0;

        int32_t skill, div;
        if (bind_rules && e.has_alt) {
            skill = e.alt_skill;
            div = e.alt_div;
        } else {
            skill = e.skill;
            div = e.div;
        }
        int32_t level = clamp_level(Lc / div, 99);
        auto add = gfn<void(void*, int32_t, int32_t, int32_t)>("game.fn.add_unit_skill");
        auto setact = gfn<void(void*, int32_t, int32_t, int32_t)>("game.fn.set_active_skill");
        if (add) add(monster, skill, level, 1);
        if (setact) setact(monster, 0, skill, -1);

        /* secondary if rank_a */
        if (tf & static_cast<uint32_t>(gc("game.const.monster_flag_rank_a"))) {
            uint32_t hv = hash_val(h);
            int sec_idx = static_cast<int>(hv % 3);
            const SecEntry& se = SECONDARY_TABLE[sec_idx];
            int32_t slv = clamp_level(Lc / se.div, 99);

            auto find_flag = gfn<void*(void*, int32_t)>("game.fn.statlist_find_by_flag");
            void* al = find_flag ? find_flag(monster,
                static_cast<int32_t>(gc("game.const.statlist_flag_aura"))) : nullptr;
            if (!al) {
                auto create = gfn<void*(int32_t, int32_t, int32_t, uint32_t)>(
                    "game.fn.statlist_create");
                al = create ? create(
                    static_cast<int32_t>(gc("game.const.statlist_kind_plain")),
                    0, rd<int32_t>(monster, gf("game.field.unit.kind")),
                    uid(monster)) : nullptr;
                if (al) attach_statlist(monster, al,
                    static_cast<int32_t>(gc("game.const.statlist_attach_mode")));
            } else {
                refresh_statlist(bank, al);
            }
            if (al)
                write_statlist_stat(bank, al,
                    static_cast<int32_t>(gc("game.const.stat_aura")), slv, se.skill);
        }
    } catch (...) {}
}

/* 1092 PrepareBindDemonRules */
static void Export_PrepareBindDemonRules(void* unit, uint16_t value) {
    try {
        if (!unit) return;
        auto orig = gfn<void(void*, uint16_t)>("game.fn.orig_PrepareBindDemonRules");
        if (orig) orig(unit, value);
        if (is_monster(unit) && udata(unit) &&
            (core_aura_rules_32() || core_bind_rules_32())) {
            void* md = udata(unit);
            uint32_t tf = rd<uint32_t>(md, gf("game.field.monster_data.type_flags"));
            tf |= static_cast<uint32_t>(gc("game.const.monster_flag_bind_rules"));
            wr<uint32_t>(md, gf("game.field.monster_data.type_flags"), tf);
        }
    } catch (...) {}
}

/* 1093 ReconstructCreatedMissile */
static void* Export_ReconstructCreatedMissile(
    void* a1, void* a2, void* a3, void* params, uint32_t a5)
{
    try {
        auto orig = gfn<void*(void*, void*, void*, void*, uint32_t)>(
            "game.fn.orig_ReconstructCreatedMissile");
        void* m = orig ? orig(a1, a2, a3, params, a5) : nullptr;
        if (params && m && is_missile(m) && udata(m)) {
            void* md = udata(m);
            wr<int32_t>(md, gf("game.field.missile_data.carried_a"),
                        rd<int32_t>(params, gf("game.field.missile_create_params.carried_a")));
            wr<int32_t>(md, gf("game.field.missile_data.carried_b"),
                        rd<int32_t>(params, gf("game.field.missile_create_params.carried_b")));
        }
        return m;
    } catch (...) { return nullptr; }
}

/* 1095 ServerSkillDoHexBane */
static int64_t Export_ServerSkillDoHexBane(
    void* game, void* caster, int32_t skillId, int32_t skillLevel)
{
    try {
        auto orig = gfn<int64_t(void*, void*, int32_t, int32_t)>(
            "game.fn.orig_ServerSkillDoHexBane");
        int64_t r = orig ? orig(game, caster, skillId, skillLevel) : 0;
        if (game && caster && r > 0) {
            uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
            auto gsk = gfn<void*(uint8_t, int32_t)>("game.fn.get_skill_record");
            void* skill = gsk ? gsk(bank, skillId) : nullptr;
            if (skill) {
                int32_t sid = rd<int32_t>(skill, gf("game.field.skill_record.state_id"));
                auto ss = gfn<void(void*, int32_t, int32_t)>("game.fn.set_unit_state_synced");
                if (ss) ss(caster, sid, 1);
            }
        }
        return r;
    } catch (...) { return 0; }
}

/* 1096 ProcessMonsterSpecialEndDeath */
static void Export_ProcessMonsterSpecialEndDeath(void* game, void* monster) {
    try {
        bool kind3 = false;
        if (game && monster) {
            int16_t cls = uclass(monster);
            if (cls >= 0) {
                uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
                auto gms = gfn<void*(uint8_t, int32_t)>("game.fn.get_monstats_record");
                void* ms = gms ? gms(bank, cls) : nullptr;
                if (ms) {
                    int32_t sed = rd<int32_t>(ms, gf("game.field.monstats_record.special_end_death"));
                    kind3 = (sed == gc("game.const.special_end_death_kind3"));
                }
            }
        }
        auto orig = gfn<void(void*, void*)>("game.fn.orig_ProcessMonsterSpecialEndDeath");
        if (orig) orig(game, monster);
        if (kind3) {
            auto uroom = gfn<void*(void*)>("game.fn.unit_room");
            void* room = uroom ? uroom(monster) : nullptr;
            auto rc = gfn<void(void*, int32_t, uint32_t)>("game.fn.end_death_room_cleanup");
            if (rc) rc(room, rd<int32_t>(monster, gf("game.field.unit.kind")), uid(monster));
            auto uc = gfn<void(void*, void*)>("game.fn.end_death_unit_cleanup");
            if (uc) uc(game, monster);
        }
    } catch (...) {}
}

/* 1127 ResolveMiasmaChainCollisionTarget */
static int64_t Export_ResolveMiasmaChainCollisionTarget(void* ctx, void* missile) {
    try {
        if (!ctx || !missile) return 0;
        void* game = rd<void*>(ctx, gf("game.field.collision_ctx.game"));
        if (!game) return 0;
        int32_t key = 0;
        if (udata(missile))
            key = rd<int32_t>(udata(missile), gf("game.field.missile_data.chain_key"));
        auto fct = gfn<void*(void*, void*, int32_t, void*, int32_t)>(
            "game.fn.find_collision_target");
        void* t = fct ? fct(game, missile, key, missile, 0) : nullptr;
        if (t) {
            auto mst = gfn<void(void*, void*)>("game.fn.missile_set_target");
            auto mmh = gfn<void(void*, void*)>("game.fn.missile_mark_hit");
            if (mst) mst(missile, t);
            if (mmh) mmh(missile, t);
            return 1;
        }
        return 0;
    } catch (...) { return 0; }
}

/* 1128 ApplyResistanceComponentWithPrimeEvilThreat */
static int32_t Export_ApplyResistanceComponentWithPrimeEvilThreat(void* dc, void* comp, int32_t flag) {
    try {
        auto orig = gfn<int32_t(void*, void*, int32_t)>(
            "game.fn.orig_ApplyResistanceComponentWithPrimeEvilThreat");
        int32_t r = orig ? orig(dc, comp, flag) : 0;

        if (!dc || !comp) return r;
        void* comp_val = rd<void*>(comp, gf("game.field.resist_component.value"));
        if (!comp_val) return r;
        void* game = rd<void*>(dc, gf("game.field.damage_ctx.game"));
        void* defender = rd<void*>(dc, gf("game.field.damage_ctx.defender"));
        if (!game || !defender) return r;
        if (!is_monster(defender)) return r;
        int16_t dcls = uclass(defender);
        if (dcls < 0) return r;
        uint8_t bank = rd<uint8_t>(game, gf("game.field.game.game_version"));
        auto gms = gfn<void*(uint8_t, int32_t)>("game.fn.get_monstats_record");
        void* ms = gms ? gms(bank, dcls) : nullptr;
        if (!ms) return r;
        uint32_t msf = rd<uint32_t>(ms, gf("game.field.monstats_record.monstats_flags"));
        if (!(msf & static_cast<uint32_t>(gc("game.const.monstats_flag_prime_evil")))) return r;

        void* attacker = rd<void*>(dc, gf("game.field.damage_ctx.attacker"));
        void* holder = nullptr;
        if (attacker && is_player(attacker)) {
            holder = attacker;
        } else if (attacker && is_missile(attacker)) {
            auto mo = gfn<void*(void*, void*)>("game.fn.missile_owner");
            void* owner = mo ? mo(game, attacker) : nullptr;
            if (owner && is_player(owner)) holder = owner;
        }
        if (!holder) return r;

        int32_t dmg = rd<int32_t>(comp_val, 0);
        int32_t state_pe = static_cast<int32_t>(gc("game.const.state_prime_evil_threat"));
        uint32_t boss_id = uid(defender);
        int32_t boss_cls = dcls;

        void* tlist = inl::statlist_find_by_state_and_source(B, holder, state_pe, boss_id, boss_cls);

        int32_t frame = rd<int32_t>(game, gf("game.field.game.frame"));
        int32_t end = frame + 250;

        auto list_expiry = gfn<void(void*, int32_t)>("game.fn.statlist_set_expiry");
        auto sched = gfn<void(void*, void*, int32_t, int32_t, int32_t, int32_t, int32_t)>(
            "game.fn.schedule_unit_event");
        int32_t ev_kind = static_cast<int32_t>(gc("game.const.event_statlist_expire"));

        if (!tlist) {
            auto create = gfn<void*(int32_t, int32_t, int32_t, uint32_t)>(
                "game.fn.statlist_create");
            tlist = create ? create(
                static_cast<int32_t>(gc("game.const.statlist_kind_timed")),
                end,
                rd<int32_t>(defender, gf("game.field.unit.kind")),
                boss_id) : nullptr;
            if (!tlist) return r;
            attach_statlist(holder, tlist,
                static_cast<int32_t>(gc("game.const.statlist_attach_mode")));
            auto set_st = gfn<void(void*, int32_t)>("game.fn.statlist_set_state");
            if (set_st) set_st(tlist, state_pe);
            inl::statlist_set_source(B, tlist, boss_id, boss_cls);
            write_statlist_stat(bank, tlist,
                static_cast<int32_t>(gc("game.const.stat_threat")), 1, 0);
            auto set_cb = gfn<void(void*, void(*)(void*, int32_t, void*))>(
                "game.fn.statlist_set_expire_callback");
            if (set_cb) set_cb(tlist, nullptr);
        } else {
            /* cancel existing event */
            void* ev = rd<void*>(holder, gf("game.field.unit.events"));
            while (ev) {
                void* next = rd<void*>(ev, gf("game.field.event.next"));
                int32_t ek = rd<int32_t>(ev, gf("game.field.event.kind"));
                int32_t es = rd<int32_t>(ev, gf("game.field.event.state"));
                uint32_t esi = rd<uint32_t>(ev, gf("game.field.event.source_id"));
                int16_t esc = rd<int16_t>(ev, gf("game.field.event.source_class"));
                if (ek == ev_kind && es == state_pe &&
                    esi == boss_id && esc == boss_cls) {
                    auto cancel = gfn<void(void*, void*)>("game.fn.cancel_event");
                    if (cancel) cancel(game, ev);
                    break;
                }
                ev = next;
            }
            if (list_expiry) list_expiry(tlist, end);
        }

        if (sched) sched(game, holder, ev_kind, end, state_pe,
                         static_cast<int32_t>(boss_id), static_cast<int32_t>(boss_cls));

        int32_t threat = 0;
        read_statlist_stat(bank, tlist, static_cast<int32_t>(gc("game.const.stat_threat")), 0, &threat);
        int32_t add = dmg / 256;
        int64_t new_threat = static_cast<int64_t>(threat) + add;
        if (new_threat > 2147483647) new_threat = 2147483647;
        write_statlist_stat(bank, tlist, static_cast<int32_t>(gc("game.const.stat_threat")),
                            static_cast<int32_t>(new_threat), 0);

        return r;
    } catch (...) { return 0; }
}

/* 1129 ScoreBaalTargetWithPrimeEvilThreat */
static int64_t Export_ScoreBaalTargetWithPrimeEvilThreat(
    void* boss, void* target, int64_t a3, int64_t a4)
{
    try {
        auto orig = gfn<int64_t(void*, void*, int64_t, int64_t)>(
            "game.fn.orig_ScoreBaalTargetWithPrimeEvilThreat");
        int64_t r = orig ? orig(boss, target, a3, a4) : 0;
        if (boss) {
            auto ugame = gfn<void*(void*)>("game.fn.unit_game");
            r += threat_bonus(ugame ? ugame(boss) : nullptr, boss, target);
        }
        return r;
    } catch (...) { return 0; }
}

/* 1130 ScoreAiThink4TargetWithPrimeEvilThreat */
static int64_t Export_ScoreAiThink4TargetWithPrimeEvilThreat(
    void* game, void* boss, void* target, void* targetInfo)
{
    try {
        auto orig = gfn<int64_t(void*, void*, void*, void*)>(
            "game.fn.orig_ScoreAiThink4TargetWithPrimeEvilThreat");
        int64_t r = orig ? orig(game, boss, target, targetInfo) : 0;
        return r + threat_bonus(game, boss, target);
    } catch (...) { return 0; }
}

/* 1131 ServerSkillDoSigilDeath */
static int64_t Export_ServerSkillDoSigilDeath(
    void* game, void* caster, int32_t skillId, int32_t skillLevel)
{
    try {
        if (!game || !caster) return 0;
        auto stp = gfn<void(void*, void*, int32_t*, int32_t*)>(
            "game.fn.server_skill_target_point");
        int32_t x = 0, y = 0;
        if (stp) stp(game, caster, &x, &y);
        int32_t cx = 0, cy = 0;
        if (x != 0 && y != 0 && inl::position(B, caster, &cx, &cy)) {
            int32_t dx = x > cx ? x - cx : cx - x;
            int32_t dy = y > cy ? y - cy : cy - y;
            int32_t mn = dx < dy ? dx : dy;
            int32_t mx = dx > dy ? dx : dy;
            int32_t d = mx + mn / 2;
            if (d <= 100) {
                auto orig = gfn<int64_t(void*, void*, int32_t, int32_t)>(
                    "game.fn.orig_ServerSkillDoSigilDeath");
                return orig ? orig(game, caster, skillId, skillLevel) : 0;
            }
        }
        uint32_t fl = rd<uint32_t>(caster, gf("game.field.unit.flags"));
        fl |= static_cast<uint32_t>(gc("game.const.unit_flag_skill_aborted"));
        wr<uint32_t>(caster, gf("game.field.unit.flags"), fl);
        return 0;
    } catch (...) { return 0; }
}

/* 1132 ProgressClientLeapWithLandingRecovery */
static int32_t Export_ProgressClientLeapWithLandingRecovery(
    void* unit, void* leap, int32_t arg3)
{
    try {
        auto orig = gfn<int32_t(void*, void*, int32_t)>(
            "game.fn.orig_ProgressClientLeapWithLandingRecovery");
        if (!leap) return orig ? orig(unit, leap, arg3) : 0;
        intptr_t landed_off = gf("game.field.leap.landed");
        intptr_t armed_off = gf("game.field.leap.recovery_armed");
        if (unit && rd<uint8_t>(leap, landed_off) && rd<uint8_t>(leap, armed_off)) {
            auto ccl = gfn<void(void*, int32_t)>("game.fn.client_complete_landing");
            if (ccl) ccl(unit, 1);
            wr<uint8_t>(leap, armed_off, 0);
        }
        int32_t r = orig ? orig(unit, leap, arg3) : 0;
        wr<uint8_t>(leap, armed_off, r == 0 ? 1 : 0);
        return r;
    } catch (...) { return 0; }
}

/* 1133 FormatItemDamageWithChronicleRanges */

struct NumSpan { int32_t value; int start; int len; };

static std::vector<NumSpan> parse_numbers(const char* s, int slen) {
    std::vector<NumSpan> out;
    int i = 0;
    while (i < slen) {
        if (i + 2 <= slen && (static_cast<uint8_t>(s[i]) == 0xFF ||
            static_cast<uint8_t>(s[i]) == 0xC3)) {
            i += 2;
            continue;
        }
        bool neg = false;
        bool has_sign = false;
        int start = i;
        if ((s[i] == '+' || s[i] == '-') && i + 1 < slen &&
            s[i + 1] >= '0' && s[i + 1] <= '9') {
            neg = (s[i] == '-');
            has_sign = true;
            ++i;
        }
        if (i < slen && s[i] >= '0' && s[i] <= '9') {
            int64_t val = 0;
            int dstart = i;
            while (i < slen && s[i] >= '0' && s[i] <= '9') {
                val = val * 10 + (s[i] - '0');
                ++i;
                if (val > 2147483647LL + (neg ? 1LL : 0LL)) { val = -1; break; }
            }
            if (val >= 0) {
                int32_t v = static_cast<int32_t>(neg ? -val : val);
                out.push_back({v, start, i - start});
            }
            (void)dstart;
            (void)has_sign;
        } else {
            if (has_sign) i = start + 1;
            else ++i;
        }
    }
    return out;
}

static size_t Export_FormatItemDamageWithChronicleRanges(
    uint8_t bank, void* item, char* text, int64_t a4)
{
    try {
        auto orig = gfn<size_t(uint8_t, void*, char*, int64_t)>(
            "game.fn.orig_FormatItemDamageWithChronicleRanges");
        size_t n = orig ? orig(bank, item, text, a4) : 0;

        if (!item || !text) return n;
        void* idata = udata(item);
        if (!idata) return n;
        uint32_t iflags = rd<uint32_t>(idata, gf("game.field.item_data.flags"));
        if (!(iflags & static_cast<uint32_t>(gc("game.const.item_flag_chronicle_preview")))) return n;
        if (iflags & static_cast<uint32_t>(gc("game.const.item_flag_chronicle_excluded"))) return n;

        int32_t quality = rd<int32_t>(idata, gf("game.field.item_data.quality"));
        int32_t q_set = static_cast<int32_t>(gc("game.const.item_quality_set"));
        int32_t q_uniq = static_cast<int32_t>(gc("game.const.item_quality_unique"));
        if (quality != q_set && quality != q_uniq) return n;
        int32_t fidx = rd<int32_t>(idata, gf("game.field.item_data.file_index"));
        if (fidx < 0) return n;

        int32_t cap = static_cast<int32_t>(gc("game.const.damage_text_capacity"));

        auto build_pv = gfn<int32_t(void*, int32_t, int16_t, int32_t, int32_t, int32_t, int32_t)>(
            "game.fn.chronicle_build_preview");
        if (!build_pv) return n;

        uint8_t pv_buf[256] = {};
        int32_t ilevel = rd<int32_t>(idata, gf("game.field.item_data.item_level"));
        int32_t pv_ok = build_pv(pv_buf, quality, uclass(item), fidx, 1, ilevel, 0);
        if (!pv_ok) return n;

        void* pv_item = reinterpret_cast<void*>(pv_buf);
        void* pv_data = udata(pv_item);
        if (!pv_data) {
            auto rel = gfn<void(void*)>("game.fn.chronicle_release_preview");
            if (rel) rel(pv_buf);
            return n;
        }
        uint32_t pvf = rd<uint32_t>(pv_data, gf("game.field.item_data.flags"));
        pvf |= static_cast<uint32_t>(gc("game.const.item_flag_range_variant"));
        wr<uint32_t>(pv_data, gf("game.field.item_data.flags"), pvf);

        auto refresh = gfn<void(void*)>("game.fn.item_refresh_preview_stats");
        auto ctx_cur = gfn<void*()>("game.fn.context_current");
        auto ctx_der = gfn<void*(void*)>("game.fn.context_derive");
        if (refresh && ctx_cur && ctx_der) {
            void* derived = ctx_der(ctx_cur());
            (void)derived;
            refresh(derived);
        }

        char alt[2048] = {};
        if (orig) orig(bank, pv_item, alt, a4);

        auto rel = gfn<void(void*)>("game.fn.chronicle_release_preview");
        if (rel) rel(pv_buf);

        const char* labels[] = {"ItemStats1l", "ItemStats1m", "strItemStatThrowDamageRange"};
        const char* fmt_str = core_strings_lookup("ChronicleModifierRange");
        if (!fmt_str || !fmt_str[0]) return n;
        const char* nl_str = core_strings_lookup("newline");

        std::string result(text, n);
        for (const char* lkey : labels) {
            const char* raw_label = core_strings_lookup(lkey);
            if (!raw_label) continue;
            std::string label(raw_label);
            auto pct = label.find('%');
            if (pct != std::string::npos) label = label.substr(0, pct);
            if (label.empty()) continue;

            auto find_line = [&](const char* buf, int blen, int& line_start, int& line_end) -> bool {
                const char* p = nullptr;
                for (int i = 0; i <= blen - static_cast<int>(label.size()); ++i) {
                    if (std::memcmp(buf + i, label.c_str(), label.size()) == 0) {
                        p = buf + i;
                        line_start = i + static_cast<int>(label.size());
                        break;
                    }
                }
                if (!p) return false;
                line_end = blen;
                if (nl_str && nl_str[0]) {
                    int nlen = static_cast<int>(std::strlen(nl_str));
                    for (int i = line_start; i <= blen - nlen; ++i) {
                        if (std::memcmp(buf + i, nl_str, static_cast<size_t>(nlen)) == 0) {
                            line_end = i;
                            break;
                        }
                    }
                } else {
                    for (int i = line_start; i < blen; ++i) {
                        if (buf[i] == '\n') { line_end = i; break; }
                    }
                }
                return true;
            };

            int ts = 0, te = 0, as = 0, ae = 0;
            if (!find_line(text, static_cast<int>(n), ts, te)) continue;
            if (!find_line(alt, static_cast<int>(std::strlen(alt)), as, ae)) continue;

            auto tnums = parse_numbers(text + ts, te - ts);
            auto anums = parse_numbers(alt + as, ae - as);
            if (tnums.size() != 2 || anums.size() != 2) continue;

            std::string line(text + ts, static_cast<size_t>(te - ts));
            int offset_adj = 0;
            for (int j = 0; j < 2; ++j) {
                if (tnums[static_cast<size_t>(j)].value >= anums[static_cast<size_t>(j)].value) continue;
                std::string tsp(text + ts + tnums[static_cast<size_t>(j)].start,
                                static_cast<size_t>(tnums[static_cast<size_t>(j)].len));
                std::string asp(alt + as + anums[static_cast<size_t>(j)].start,
                                static_cast<size_t>(anums[static_cast<size_t>(j)].len));
                char rep[128];
                std::snprintf(rep, sizeof(rep), fmt_str, tsp.c_str(), asp.c_str());
                int pos = tnums[static_cast<size_t>(j)].start + offset_adj;
                line.replace(static_cast<size_t>(pos),
                             static_cast<size_t>(tnums[static_cast<size_t>(j)].len), rep);
                offset_adj += static_cast<int>(std::strlen(rep)) -
                              tnums[static_cast<size_t>(j)].len;
            }

            int label_start = ts - static_cast<int>(label.size());
            result.replace(static_cast<size_t>(label_start),
                           static_cast<size_t>(te - label_start),
                           label + line);
        }

        if (static_cast<int>(result.size()) >= cap)
            result.resize(static_cast<size_t>(cap - 1));
        std::memcpy(text, result.c_str(), result.size() + 1);
        return result.size();
    } catch (...) { return 0; }
}

/* 1153 RemoveRemHitStates */
static void Export_RemoveRemHitStates(void* unit) {
    try {
        if (!unit) return;
        auto udc = gfn<void*(void*)>("game.fn.unit_data_context");
        void* context = udc ? udc(unit) : nullptr;
        auto gdt = gfn<void*(void*)>("game.fn.context_data_tables");
        void* tables = (gdt && context) ? gdt(context) : nullptr;
        if (!tables) return;
        void* state_set = rd<void*>(unit, gf("game.field.unit.state_set"));
        if (!state_set) return;
        const uint64_t scount = rd<uint64_t>(tables, gf("game.field.data_tables.state_count"));
        if (scount > static_cast<uint64_t>(gc("game.const.max_state_count"))) return;
        void* remhit = rd<void*>(tables, gf("game.field.data_tables.remhit_states"));
        if (!remhit) return;

        std::vector<int32_t> states;
        if (!inl::remhit_states_set_on(B, state_set, remhit, scount, &states)) return;

        auto find_state = gfn<void*(void*, int32_t)>("game.fn.statlist_find_by_state");
        auto detach = gfn<void(void*, void*)>("game.fn.statlist_detach");
        auto free_fn = gfn<void(void*, void*)>("game.fn.statlist_free");
        auto set_state = gfn<void(void*, int32_t, int32_t)>("game.fn.set_unit_state");

        for (int32_t st : states) {
            void* list = find_state ? find_state(unit, st) : nullptr;
            if (list) {
                if (detach) detach(unit, list);
                if (free_fn) free_fn(context, list);
            }
            if (set_state) set_state(unit, st, 0);
        }
    } catch (...) {}
}

/* ═══════════════════════════════════════════════════════════════════ */
/* Registration                                                       */
/* ═══════════════════════════════════════════════════════════════════ */

extern "C" void ol_cr_register_combat(
    ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings)
{
    B = bindings;
    WideSetUnitStat = reinterpret_cast<SetWideUnitStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1249));
    WideReadListStat = reinterpret_cast<ReadWideListStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1241));
    WideReadUnitBaseStat = reinterpret_cast<ReadWideUnitBaseStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1242));
    WideReadUnitStat = reinterpret_cast<ReadWideUnitStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1243));
    WideSetListStat = reinterpret_cast<SetWideListStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1246));
    WideClearListStats = reinterpret_cast<ClearWideListStatsFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1251));
    WideAttachStatList = reinterpret_cast<AttachWideStatListFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1254));
    WideReadUnitAlignment = reinterpret_cast<ReadWideUnitAlignmentFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1276));
    Core = static_cast<CrCombatCore*>(ol_cr_bindings_get_var(bindings, "core.combat"));
    if (!Core) {
        auto log_error = reinterpret_cast<void (*)(const char*)>(
            ol_cr_bindings_get_fn(bindings, "core.log.error"));
        if (log_error)
            log_error("Combat: core.combat is not bound. Aura and bind rules, herald, encounter "
                      "policy and chronicle range strings use the vanilla behaviour.");
    }

#define REG(ord, name, fn) \
    ol_cr_export_table_register(exports, (ord), (name), \
        reinterpret_cast<void(*)(void)>(fn))

    REG(1027, "CreateMirroredUnitInstance",           &Export_CreateMirroredUnitInstance);
    REG(1069, "SendDebugMissileUpdateToObservers",    &Export_SendDebugMissileUpdateToObservers);
    REG(1074, "EvaluateMonPetCalc",                   &Export_EvaluateMonPetCalc);
    REG(1076, "ValidateBindDemonTarget",              &Export_ValidateBindDemonTarget);
    REG(1077, "ServerSkillStartBindDemon",            &Export_ServerSkillStartBindDemon);
    REG(1078, "ApplyBindDemonBoundStats",             &Export_ApplyBindDemonBoundStats);
    REG(1079, "ClientSkillStartBindDemon",            &Export_ClientSkillStartBindDemon);
    REG(1083, "FinalizeMissileLinkSpawn",             &Export_FinalizeMissileLinkSpawn);
    REG(1084, "HitSpawnHerald",                       &Export_HitSpawnHerald);
    REG(1085, "ClientDoHerald",                       &Export_ClientDoHerald);
    REG(1086, "DamageSoaringStrike",                  &Export_DamageSoaringStrike);
    REG(1087, "GetMonPetRecordForUnit",               &Export_GetMonPetRecordForUnit);
    REG(1088, "GetMonPetRecordForClass",              &Export_GetMonPetRecordForClass);
    REG(1089, "GetMonPetRecordForSuperUnique",        &Export_GetMonPetRecordForSuperUnique);
    REG(1090, "ValidateBindDemonTargetRuntime",       &Export_ValidateBindDemonTargetRuntime);
    REG(1091, "ApplyAuraEnchanted",                   &Export_ApplyAuraEnchanted);
    REG(1092, "PrepareBindDemonRules",                &Export_PrepareBindDemonRules);
    REG(1093, "ReconstructCreatedMissile",            &Export_ReconstructCreatedMissile);
    REG(1095, "ServerSkillDoHexBane",                 &Export_ServerSkillDoHexBane);
    REG(1096, "ProcessMonsterSpecialEndDeath",        &Export_ProcessMonsterSpecialEndDeath);
    REG(1127, "ResolveMiasmaChainCollisionTarget",    &Export_ResolveMiasmaChainCollisionTarget);
    REG(1128, "ApplyResistanceComponentWithPrimeEvilThreat",
         &Export_ApplyResistanceComponentWithPrimeEvilThreat);
    REG(1129, "ScoreBaalTargetWithPrimeEvilThreat",   &Export_ScoreBaalTargetWithPrimeEvilThreat);
    REG(1130, "ScoreAiThink4TargetWithPrimeEvilThreat",
         &Export_ScoreAiThink4TargetWithPrimeEvilThreat);
    REG(1131, "ServerSkillDoSigilDeath",              &Export_ServerSkillDoSigilDeath);
    REG(1132, "ProgressClientLeapWithLandingRecovery",
         &Export_ProgressClientLeapWithLandingRecovery);
    REG(1133, "FormatItemDamageWithChronicleRanges",  &Export_FormatItemDamageWithChronicleRanges);
    REG(1153, "RemoveRemHitStates",                   &Export_RemoveRemHitStates);

#undef REG
}
