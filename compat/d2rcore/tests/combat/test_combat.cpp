/*
 * test_combat.cpp -- Synthetic tests for combat group (98 vectors).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "stash_state.hpp"
#include "combat_core.hpp"
#include "openloader/compat/d2rcore_record.h"
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern "C" void ol_cr_register_combat(
    ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

/* ── Write helper ─────────────────────────────────────────────────── */
template<typename T>
static void W(void* buf, intptr_t off, T v) {
    std::memcpy(static_cast<char*>(buf) + off, &v, sizeof(T));
}
template<typename T>
static T R(const void* buf, intptr_t off) {
    T v{}; std::memcpy(&v, static_cast<const char*>(buf) + off, sizeof(T)); return v;
}

/* ── Fake-object field offsets ────────────────────────────────────── */
namespace o {
    /* Unit */
    constexpr intptr_t U_KIND=0, U_ID=4, U_CLS=8, U_BANK=10, U_DATA=16,
        U_PATH=24, U_FLAGS=32, U_MODE=36, U_OKIND=40, U_OID=44,
        U_SSET=48, U_EV=56, U_IKEY=64, U_COK=72, U_FLAGS2=80, U_SEED=88;
    /* State set: the bitset sits behind a header */
    constexpr intptr_t SS_BITS=16;
    /* Unit stat lists and a stat list node */
    constexpr intptr_t UL_FIRST=8, SLN_STATE=0, SLN_ID=8, SLN_CLS=12, SLN_NEXT=16;
    /* MonsterData */
    constexpr intptr_t MD_TF=0, MD_SUID=4, MD_MODS=8, MD_FTSET=264, MD_FT=268;
    /* Game */
    constexpr intptr_t G_BANK=0, G_FRAME=4, G_ISEED=8, G_HTIER=12, G_DIFF=16;
    /* SkillRecord */
    constexpr intptr_t SK_STATE=0, SK_SMISS=4;
    /* MonStatsRecord */
    constexpr intptr_t MS_MPL=0, MS_SED=4, MS_TRANGE=8, MS_MSF=20;
    /* SuperUniqueRecord */
    constexpr intptr_t SU_MPL=0;
    /* DataTables */
    constexpr intptr_t DT_SCOUNT=0, DT_REMHIT=8, DT_ISC=16, DT_ISCROWS=24;
    constexpr intptr_t ISC_ROW_SIZE=24, ISC_IE=8, ISC_IEF=16;
    /* MissileRecord */
    constexpr intptr_t MR_DF=0, MR_DF2=4, MR_OFU=8, MR_BC=12, MR_LC=16,
        MR_HC=20, MR_HTO=24, MR_BM=28, MR_BF=32, MR_TM=36, MR_TC=40, MR_TCNT=44;
    /* MissileData */
    constexpr intptr_t MD2_F=0, MD2_F2=4, MD2_SF=8, MD2_LV=12, MD2_SK=16,
        MD2_LIF=20, MD2_LIT=24, MD2_TMUL=28, MD2_LK=32, MD2_LI=36,
        MD2_CA=40, MD2_CB=44, MD2_CK=48;
    /* Leap */
    constexpr intptr_t LP_LAND=0, LP_ARM=1;
    /* LinkSpawn */
    constexpr intptr_t LS_M=0, LS_O=8;
    /* CollisionCtx */
    constexpr intptr_t CC_G=0;
    /* DamageCtx */
    constexpr intptr_t DC_G=0, DC_A=8, DC_D=16;
    /* ResistComponent */
    constexpr intptr_t RC_V=0;
    /* DamageInfo */
    constexpr intptr_t DI_F=0, DI_F2=4;
    /* MissileCreateParams */
    constexpr intptr_t MCP_A=0, MCP_B=4;
    /* ItemData */
    constexpr intptr_t ID_F=0, ID_Q=4, ID_FI=8, ID_IL=12;
    /* Event */
    constexpr intptr_t EV_NX=0, EV_K=8, EV_S=12, EV_SI=16, EV_SC=20;
}
/* ── Constant values ──────────────────────────────────────────────── */
namespace K {
    constexpr intptr_t PLAYER=0, MONSTER=1, MISSILE=2, ITEM=3;
    constexpr intptr_t F_CHAMP=0x1, F_SU=0x2, F_MINION=0x4, F_UNIQUE=0x8,
        F_RANKA=0x10, F_RANKB=0x20, F_BINDR=0x40;
    constexpr intptr_t UNBINDABLE=0x80;
    constexpr intptr_t HAS_OWNER=0x400, SKILL_ABORT=0x200, THREAT_EXCL=0x400,
        CHAN_REFRESH=0x800;
    constexpr intptr_t PM_DEATH=10, PM_DEAD=11;
    constexpr intptr_t S_LIFE=1, S_MAXLIFE=2, S_LEVEL=3, S_THREAT=4, S_AURA=5,
        S_BSKILL=6, S_BTARGET=7, S_TKIND=8, S_TID=9, S_BREFRESH=10;
    constexpr intptr_t STATE_SHARED_STASH=1, STATE_BIND=2, STATE_PE_THREAT=3;
    constexpr intptr_t SLK_TIMED=1, SLK_PLAIN=2, SL_AMODE=1, SLF_AURA=1;
    constexpr intptr_t SEED_M=5, SEED_I=7;
    constexpr intptr_t EV_SL_EXP=1;
    constexpr intptr_t MF_FHD=1, MF_FUD=2, MF_BEN=4, MF_HLINK=8;
    constexpr intptr_t MSF_FUBL=1;
    constexpr intptr_t DF_BONUS=1;
    constexpr intptr_t MC_DEF=1, MC_TRAIL=0x2003, ML_KIND=1;
    constexpr intptr_t PF_CH=1, CM_TRAIL=1, SE_HIT=1, SF_BIND=1, AF_CHAN=1;
    constexpr intptr_t MPL_NONE=-1, TQK=0, SED_K3=3;
    constexpr intptr_t MSFLAG_PE=0x100;
    constexpr intptr_t IF_CPREV=1, IF_CEXCL=2, IF_RVAR=4;
    constexpr intptr_t IQ_SET=5, IQ_UNIQ=7;
    constexpr intptr_t DTC=2048, MSC=256;
    constexpr intptr_t MONUMOD_AE=100;
    constexpr intptr_t SC_KIND=1, SC_MODE=1;
}

/* ── Mock state ───────────────────────────────────────────────────── */
static struct MockS {
    uint8_t ms_buf[256], su_buf[64], dt_buf[256], sk_buf[64], mr_buf[256];
    bool ms_ok=false, su_ok=false, dt_ok=false, sk_ok=false, mr_ok=false;
    int orig_calls=0; int64_t orig_ret=0;
    void* orig_arg[8]{};
    int32_t stat_values[32]{}; // indexed by stat id
    bool dying=false, immune=false;
    int32_t can_target=1;
    int32_t has_state_id=-1; bool has_state_val=false;
    void* target_unit=nullptr;
    void* game_ptr=nullptr;
    void* found_unit=nullptr;
    // statlist
    void* sl_find_state_ret=nullptr;
    void* sl_find_flag_ret=nullptr;
    void* sl_created=nullptr;
    int sl_set_calls=0;
    int32_t sl_set_stat[16]{}, sl_set_val[16]{}, sl_set_layer[16]{};
    int32_t sl_get_stat_map[32]{};
    int state_set_calls=0;
    int32_t state_set_last_st=0, state_set_last_v=0;
    int sched_calls=0;
    int32_t sched_expiry=0;
    int cancel_calls=0;
    // missile
    int32_t eval_mc_ret=0;
    int32_t missile_level_ret=0;
    int32_t missile_lifetime_ret=0;
    int32_t missile_frame_ret=0;
    void* missile_owner_ret=nullptr;
    void* room_ptr=nullptr;
    int32_t room_collision=0;
    int spawn_herald_calls=0;
    int32_t spawn_herald_val=0;
    void* cmc_ret=nullptr;
    void* ccm_ret=nullptr; int ccm_calls=0;
    int32_t ccm_arg2=-1;
    uint8_t ccm_params[0x98]{};
    void* csm_ret=nullptr; int csm_calls=0;
    void* csm_game=nullptr;
    uint8_t csm_params[0x98]{};
    int cmi_calls=0;
    // aura
    int add_skill_calls=0; int32_t add_skill_id=0, add_skill_lv=0;
    int set_active_calls=0; int32_t set_active_id=0;
    uint32_t aura_seed_val=0;
    int32_t base_id_val=0;
    // 1096
    int edr_calls=0, edu_calls=0;
    // 1127
    void* fct_ret=nullptr;
    int mst_calls=0, mmh_calls=0;
    // 1128
    int rsh_calls=0;
    int32_t resist_flag=0;
    void* sl_find_src_ret=nullptr;
    int sl_set_src_calls=0;
    // 1132
    int ccl_calls=0;
    // 1133
    int format_call=0;
    const char* format_texts[4]{};
    // 1153
    uint32_t remhit_bits[16]{};
    int detach_calls=0, free_calls=0;
    int32_t cleared_states[16]{}; int cleared_count=0;
    // 1085
    void* path_ptr=nullptr;
    int32_t path_x_val=0, path_y_val=0;
    int32_t unit_x=0, unit_y=0;
    int32_t unit_pos_calls=0;
    int32_t unit_pos_canary=0;
    int psf_calls=0;
    // action
    int action_flag_calls=0, update_flags_calls=0;
    int client_fail_calls=0;
    // shared
    int set_base_calls=0;
    int wide_set_calls=0;
    int wide_read_list_calls=0;
    int wide_read_unit_base_calls=0;
    int wide_read_unit_stat_calls=0;
    int wide_set_list_calls=0;
    int wide_clear_list_calls=0;
    int wide_attach_list_calls=0;
    int wide_unit_align_calls=0;
    int bcast_calls=0;
    int32_t bcast_stats[8]{};
    int32_t bcast_kinds[8]{};
    const void* bcast_events[8]{};
    const void* bcast_event_funcs[8]{};
    int32_t bcast_modes[8]{};
    int attach_link_calls=0;
    void* attach_link_cb=nullptr;
    void* attach_link_closure_fn=nullptr;
    void* attach_link_closure_game=nullptr;
    // 1078
    uint8_t isc_rows[8 * 24]{};
    int32_t stat_token_ret=0;
    void* unit_statlist_ret=nullptr;

    void reset() { *this = MockS{}; }
} M;

/* ── Mock functions ───────────────────────────────────────────────── */
static void* mock_get_ms(uint8_t, int32_t) { return M.ms_ok ? M.ms_buf : nullptr; }
static void* mock_get_su(uint8_t, uint32_t) { return M.su_ok ? M.su_buf : nullptr; }
static void* mock_get_dt(uint8_t) { return M.dt_ok ? M.dt_buf : nullptr; }
static void* mock_get_sk(uint8_t, int32_t) { return M.sk_ok ? M.sk_buf : nullptr; }
static void* mock_get_mr(uint8_t, int32_t) { return M.mr_ok ? M.mr_buf : nullptr; }
static int32_t mock_get_stat(void*, int32_t stat, int32_t) {
    if (stat >= 0 && stat < 32) return M.stat_values[stat];
    return 0;
}
static int32_t mock_get_stat_signed(void*, int32_t stat, int32_t) {
    if (stat >= 0 && stat < 32) return M.stat_values[stat];
    return 0;
}
static int32_t mock_dying(void*) { return M.dying ? 1 : 0; }
static int32_t mock_immune(void*) { return M.immune ? 1 : 0; }
static int32_t mock_htf(void* u, uint32_t flags) {
    uint32_t tf = R<uint32_t>(R<void*>(u, o::U_DATA), o::MD_TF);
    return (tf & flags) ? 1 : 0;
}
static int32_t mock_can_target(void*, int32_t, int32_t, int32_t, int32_t) {
    return M.can_target;
}
static int32_t mock_has_state(void*, int32_t st) {
    return (st == M.has_state_id) ? (M.has_state_val ? 1 : 0) : 0;
}
static void* mock_unit_game(void*) { return M.game_ptr; }
static void* mock_unit_room(void*) { return M.room_ptr; }
/* The game fills one pair of 32-bit integers through a single pointer. */
static void mock_unit_pos(void*, int32_t* xy) {
    ++M.unit_pos_calls;
    xy[0] = M.unit_x; xy[1] = M.unit_y;
}
static void* mock_find_unit(void*, int32_t, int32_t) { return M.found_unit; }
static void mock_set_state(void*, int32_t st, int32_t v) {
    ++M.state_set_calls; M.state_set_last_st = st; M.state_set_last_v = v;
}
static void mock_set_state_synced(void*, int32_t st, int32_t v) {
    ++M.state_set_calls; M.state_set_last_st = st; M.state_set_last_v = v;
}
static void mock_sched(void*, void*, int32_t, int32_t exp, int32_t, int32_t, int32_t) {
    ++M.sched_calls; M.sched_expiry = exp;
}
static void mock_cancel_event(void*, void*) { ++M.cancel_calls; }
static void* mock_sl_find_state(void*, int32_t) { return M.sl_find_state_ret; }
static void* mock_sl_find_flag(void*, int32_t) { return M.sl_find_flag_ret; }
static void* mock_sl_create(int32_t, int32_t, int32_t, uint32_t) { return M.sl_created; }
static void mock_sl_attach(void*, void*, int32_t) {}
static void mock_sl_set_state(void*, int32_t) {}
static void mock_sl_set_cb(void*, void(*)(void*,int32_t,void*)) {}
static void mock_sl_refresh(uint8_t, void*) {}
static void mock_sl_set_expiry(void*, int32_t) {}
static void mock_sl_set(uint8_t, void*, int32_t stat, int32_t val, int32_t layer) {
    int i = M.sl_set_calls++;
    if (i < 16) { M.sl_set_stat[i] = stat; M.sl_set_val[i] = val; M.sl_set_layer[i] = layer; }
}
static int32_t mock_sl_get(uint8_t, void*, int32_t stat, int32_t) {
    if (stat >= 0 && stat < 32) return M.sl_get_stat_map[stat];
    return 0;
}
static void* mock_server_target(void*, void*) { return M.target_unit; }
static void* mock_client_target(void*) { return M.target_unit; }
static void mock_client_fail(void*, int32_t) { ++M.client_fail_calls; }
static void mock_set_af(void*, int32_t) { ++M.action_flag_calls; }
static void mock_upf(void*, void*, int32_t, int32_t) { ++M.update_flags_calls; }
static int32_t mock_eval_mc(uint8_t, void*, void*, int32_t, int32_t, int32_t) {
    return M.eval_mc_ret;
}
static int32_t mock_mlevel(void*) { return M.missile_level_ret; }
static int32_t mock_mlifetime(void*) { return M.missile_lifetime_ret; }
static int32_t mock_mframe(void*) { return M.missile_frame_ret; }
static void* mock_mowner(void*, void*) { return M.missile_owner_ret; }
static int32_t mock_path_x(void*) { return M.path_x_val; }
static int32_t mock_path_y(void*) { return M.path_y_val; }
static void mock_psf(void*, int32_t) { ++M.psf_calls; }
static int32_t mock_room_collision(void*, int32_t, int32_t, int32_t) {
    return M.room_collision;
}
static void mock_spawn_herald(void*, int32_t, int32_t, int32_t v, void*) {
    ++M.spawn_herald_calls; M.spawn_herald_val = v;
}
static void mock_add_skill(void*, int32_t id, int32_t lv, int32_t) {
    ++M.add_skill_calls; M.add_skill_id = id; M.add_skill_lv = lv;
}
static void mock_set_active(void*, int32_t, int32_t id, int32_t) {
    ++M.set_active_calls; M.set_active_id = id;
}
static uint32_t mock_aura_seed(void*) { return M.aura_seed_val; }
static int32_t mock_base_id(void*) { return M.base_id_val; }
static void mock_edr(void*, int32_t, uint32_t) { ++M.edr_calls; }
static void mock_edu(void*, void*) { ++M.edu_calls; }
static void* mock_fct(void*, void*, int32_t, void*, int32_t) { return M.fct_ret; }
static void mock_mst(void*, void*) { ++M.mst_calls; }
static void mock_mmh(void*, void*) { ++M.mmh_calls; }
static void mock_ccl(void*, int32_t) { ++M.ccl_calls; }
static void* mock_cmc(void*) { return M.cmc_ret; }
static void* mock_ccm(const void* params, int32_t arg2) {
    ++M.ccm_calls;
    M.ccm_arg2 = arg2;
    if (params) std::memcpy(M.ccm_params, params, sizeof(M.ccm_params));
    return M.ccm_ret;
}
static void mock_cmi(void*) { ++M.cmi_calls; }
static void mock_rsh(void*, int32_t, void*, void*, void*) { ++M.rsh_calls; }
static void* mock_ofu(void*) { return nullptr; }
static void mock_afu(void*, void*, void*) {}
static int32_t mock_match_tier(uint8_t, int32_t, void*, int32_t, int32_t) { return 0; }
static void* mock_csm(void* game, const void* params) {
    ++M.csm_calls;
    M.csm_game = game;
    if (params) std::memcpy(M.csm_params, params, sizeof(M.csm_params));
    return M.csm_ret;
}
static void mock_link_cb() {}
static int g_link_closure_fn = 0;
static int32_t mock_attach_link(void*, void*, int32_t, int32_t, int32_t, int32_t,
                                void* cb, void* closure) {
    ++M.attach_link_calls;
    M.attach_link_cb = cb;
    if (closure) {
        struct Closure { void* fn; void** game_ptr; };
        auto* c = static_cast<Closure*>(closure);
        M.attach_link_closure_fn = c->fn;
        M.attach_link_closure_game = c->game_ptr ? *c->game_ptr : nullptr;
    }
    return 1;
}
static void* mock_udc(void*) { return reinterpret_cast<void*>(1); }
static void* mock_ctx_dt(void*) { return M.dt_ok ? M.dt_buf : nullptr; }
static void mock_detach(void*, void*) { ++M.detach_calls; }
static void mock_free(void*, void*) { ++M.free_calls; }
static void mock_set_base(void*, int32_t, int32_t, int32_t) { ++M.set_base_calls; }
static bool mock_wide_set_unit_stat(void*, uint32_t, int32_t, uint32_t) {
    ++M.wide_set_calls;
    return true;
}
static int32_t mock_wide_read_list_stat(uint8_t, void*, uint32_t stat, uint32_t) {
    ++M.wide_read_list_calls;
    return stat < 32 ? M.sl_get_stat_map[stat] : 0;
}
static int32_t mock_wide_read_unit_base_stat(void*, uint32_t stat, uint32_t) {
    ++M.wide_read_unit_base_calls;
    return stat < 32 ? M.stat_values[stat] : 0;
}
static int32_t mock_wide_read_unit_stat(void*, uint32_t stat, uint32_t) {
    ++M.wide_read_unit_stat_calls;
    return stat < 32 ? M.stat_values[stat] : 0;
}
static bool mock_wide_set_list_stat(uint8_t, void*, uint32_t stat, int32_t val, uint32_t layer) {
    ++M.wide_set_list_calls;
    int i = M.sl_set_calls++;
    if (i < 16) {
        M.sl_set_stat[i] = static_cast<int32_t>(stat);
        M.sl_set_val[i] = val;
        M.sl_set_layer[i] = static_cast<int32_t>(layer);
    }
    return true;
}
static void mock_wide_clear_list_stats(uint8_t, void*) { ++M.wide_clear_list_calls; }
static void mock_wide_attach_stat_list(void*, void*, int32_t) { ++M.wide_attach_list_calls; }
static int32_t mock_wide_read_unit_alignment(void*) {
    ++M.wide_unit_align_calls;
    return M.dying ? 1 : 0;
}
static void mock_bcast(void*, void*, int32_t stat, int32_t kind, int32_t,
                       const void* item_events, const void* item_event_funcs, int32_t mode) {
    if (M.bcast_calls < 8) {
        M.bcast_stats[M.bcast_calls] = stat;
        M.bcast_kinds[M.bcast_calls] = kind;
        M.bcast_events[M.bcast_calls] = item_events;
        M.bcast_event_funcs[M.bcast_calls] = item_event_funcs;
        M.bcast_modes[M.bcast_calls] = mode;
    }
    ++M.bcast_calls;
}
static int32_t mock_stat_token(void*) { return M.stat_token_ret; }
static void* mock_unit_statlist(void*) { return M.unit_statlist_ret; }
static void mock_stp(void*, void*, int32_t* x, int32_t* y) {
    *x = M.path_x_val; *y = M.path_y_val;
}
static int32_t mock_udist(void*, int32_t, int32_t) { return 0; }

/* Original function mocks */
static int64_t mock_orig_i64_4(int64_t, int64_t, int64_t, int64_t) {
    ++M.orig_calls; return M.orig_ret;
}
static void* mock_orig_v_6(void* a1, void* a2, void* a3, void* a4, uint32_t a5, void* a6) {
    ++M.orig_calls; (void)a1;(void)a3;(void)a4;(void)a5;(void)a6; return a2;
}
static uint16_t g_bind_rules_value;
static void mock_orig_bind_rules(void*, uint16_t v) { ++M.orig_calls; g_bind_rules_value = v; }
static int64_t mock_orig_i64_v2i2(void*, void*, int32_t, int32_t) {
    ++M.orig_calls; return M.orig_ret;
}
static void mock_orig_v2(void*, void*) { ++M.orig_calls; }
static int64_t mock_orig_vi3(void*, int32_t, int32_t) { ++M.orig_calls; return M.orig_ret; }
static int32_t mock_orig_vvi(void* u, void* l, int32_t a3) {
    ++M.orig_calls; (void)u;(void)l;(void)a3; return static_cast<int32_t>(M.orig_ret);
}
static void* mock_orig_v5(void*, void*, void*, void*, uint32_t) {
    ++M.orig_calls; return M.found_unit;
}
static uint64_t mock_orig_link(void*, void**, int64_t, int64_t) {
    ++M.orig_calls; return static_cast<uint64_t>(M.orig_ret);
}
static int64_t mock_orig_vf(void*, float) { ++M.orig_calls; return M.orig_ret; }
static void mock_orig_vui(void*, uint32_t, int32_t) { ++M.orig_calls; }
static int32_t mock_orig_resist(void*, void*, int32_t flag) {
    ++M.orig_calls; M.resist_flag = flag; return static_cast<int32_t>(M.orig_ret);
}
static int64_t mock_orig_v2_i2(void*, void*, int64_t, int64_t) {
    ++M.orig_calls; return M.orig_ret;
}
static int64_t mock_orig_v4(void* a1, void* a2, void* a3, void* a4) {
    ++M.orig_calls;
    M.orig_arg[0] = a1; M.orig_arg[1] = a2; M.orig_arg[2] = a3; M.orig_arg[3] = a4;
    return M.orig_ret;
}
static size_t mock_orig_format(uint8_t, void*, char* text, int64_t) {
    if (M.format_texts[M.format_call]) {
        size_t len = std::strlen(M.format_texts[M.format_call]);
        std::memcpy(text, M.format_texts[M.format_call], len + 1);
        ++M.format_call;
        return len;
    }
    ++M.format_call;
    return 0;
}

/* ── Core mock ────────────────────────────────────────────────────── */
static bool g_ar32 = false, g_br32 = false;
static CrMonPetRow g_mp_rows[3];
static CrMonPetTable g_mp_tbl = {3, 100, g_mp_rows};
static bool g_mp_valid = true;
static bool g_mod_dis = false;
static std::vector<std::string> g_log_lines;
static CrModifierPolicy* g_policy = nullptr;
static bool g_consume_ret = false;

struct ScriptExpr { enum{NONE,CONST,PARAM,FUNC}kind=NONE; int32_t v=0; int32_t id=0; int32_t args[4]{}; int32_t argc=0; };
static ScriptExpr g_script[32]; static int g_script_n=0;

static bool core_ar32() { return g_ar32; }
static bool core_br32() { return g_br32; }
static CrMonPetTable* core_mptbl(uint8_t) { return g_mp_valid ? &g_mp_tbl : nullptr; }
static bool core_mpeval(uint8_t, uint32_t off, const CrResolvers* r, int32_t* out) {
    for (int i=0;i<g_script_n;++i) {
        if (g_script[i].kind == ScriptExpr::NONE) continue;
        if (static_cast<uint32_t>(i) != off) continue;
        switch(g_script[i].kind) {
        case ScriptExpr::CONST: *out = g_script[i].v; return true;
        case ScriptExpr::PARAM: {
            auto res = r->param(r->ctx, g_script[i].id);
            if(!res.handled) return false;
            *out = res.value; return true;
        }
        case ScriptExpr::FUNC: {
            auto res = r->func(r->ctx, g_script[i].id, g_script[i].args, g_script[i].argc);
            if(!res.handled) return false;
            *out = res.value; return true;
        }
        default: return false;
        }
    }
    return false;
}
static CrModifierPolicy* core_policy(void*, void*) { return g_policy; }
static bool core_consume(void*, void*) { return g_consume_ret; }
static bool core_moddis() { return g_mod_dis; }
static void core_log(const char* t) { g_log_lines.emplace_back(t); }
static const char* core_lookup(const char* k) {
    static const char* empty = "";
    if (!k) return empty;
    if (std::strcmp(k,"ItemStats1l")==0) return "Damage: %d to %d";
    if (std::strcmp(k,"ItemStats1m")==0) return "Two-Hand Damage: %d to %d";
    if (std::strcmp(k,"strItemStatThrowDamageRange")==0) return "Throw Damage: %d to %d";
    if (std::strcmp(k,"ChronicleModifierRange")==0) return "%s (%s)";
    if (std::strcmp(k,"newline")==0) return "\n";
    return empty;
}

static void reset_all() {
    M.reset();
    g_ar32 = false; g_br32 = false;
    std::memset(g_mp_rows, 0, sizeof(g_mp_rows));
    g_mp_tbl = {3, 100, g_mp_rows};
    g_mp_valid = true;
    g_mod_dis = false;
    g_log_lines.clear();
    g_policy = nullptr;
    g_consume_ret = false;
    ol::cr::stash::reset_for_tests();
    for (auto& s : g_script) s = ScriptExpr{};
    g_script_n = 0;
}

/* The calc function table is laid out inline: a function and its argument count per entry. */
struct CalcEnt { void (*fn)(void); int64_t arity; };
static CalcEnt g_calc_table[9];
static int32_t calc_fn2(uint8_t bank, int32_t a0, int32_t a1, int32_t a2, void*) {
    return bank * 1000 + a0 * 10 + a1 + a2 * 100;
}

#define FN(name, fn) b.set_fn(name, reinterpret_cast<void(*)(void)>(fn))

static void setup(ol::cr::Bindings& b, ol::cr::ExportTable& e, CrCombatCore& core) {
    reset_all();

    /* fields */
    b.set_field("game.field.unit.kind", o::U_KIND);
    b.set_field("game.field.unit.id", o::U_ID);
    b.set_field("game.field.unit.class_id", o::U_CLS);
    b.set_field("game.field.unit.game_version", o::U_BANK);
    b.set_field("game.field.unit.data", o::U_DATA);
    b.set_field("game.field.unit.path", o::U_PATH);
    b.set_field("game.field.unit.flags", o::U_FLAGS);
    b.set_field("game.field.unit.flags2", o::U_FLAGS2);
    b.set_field("game.field.unit.seed", o::U_SEED);
    b.set_field("game.field.state_set.bits", o::SS_BITS);
    b.set_field("game.field.unit_statlist.first_list", o::UL_FIRST);
    b.set_field("game.field.statlist.state", o::SLN_STATE);
    b.set_field("game.field.statlist.source_id", o::SLN_ID);
    b.set_field("game.field.statlist.source_class", o::SLN_CLS);
    b.set_field("game.field.statlist.next", o::SLN_NEXT);
    b.set_field("game.field.unit.mode", o::U_MODE);
    b.set_field("game.field.unit.owner_kind", o::U_OKIND);
    b.set_field("game.field.unit.owner_id", o::U_OID);
    b.set_field("game.field.unit.state_set", o::U_SSET);
    b.set_field("game.field.unit.events", o::U_EV);
    b.set_field("game.field.unit.instance_key", o::U_IKEY);
    b.set_field("game.field.unit.client_owner_key", o::U_COK);
    b.set_field("game.field.monster_data.type_flags", o::MD_TF);
    b.set_field("game.field.monster_data.superunique_id", o::MD_SUID);
    b.set_field("game.field.monster_data.modifier_ids", o::MD_MODS);
    b.set_field("game.field.monster_data.fixed_tier_set", o::MD_FTSET);
    b.set_field("game.field.monster_data.fixed_tier", o::MD_FT);
    b.set_field("game.field.game.game_version", o::G_BANK);
    b.set_field("game.field.game.frame", o::G_FRAME);
    b.set_field("game.field.game.init_seed", o::G_ISEED);
    b.set_field("game.field.game.herald_tier", o::G_HTIER);
    b.set_field("game.field.game.difficulty", o::G_DIFF);
    b.set_field("game.field.skill_record.state_id", o::SK_STATE);
    b.set_field("game.field.skill_record.server_missile", o::SK_SMISS);
    b.set_field("game.field.monstats_record.monpet_link", o::MS_MPL);
    b.set_field("game.field.monstats_record.special_end_death", o::MS_SED);
    b.set_field("game.field.monstats_record.threat_range", o::MS_TRANGE);
    b.set_field("game.field.monstats_record.monstats_flags", o::MS_MSF);
    b.set_field("game.field.superunique_record.monpet_link", o::SU_MPL);
    b.set_field("game.field.data_tables.state_count", o::DT_SCOUNT);
    b.set_field("game.field.data_tables.remhit_states", o::DT_REMHIT);
    b.set_field("game.field.data_tables.itemstatcost_count", o::DT_ISC);
    b.set_field("game.field.data_tables.itemstatcost_rows", o::DT_ISCROWS);
    b.set_field("game.field.itemstatcost.item_event", o::ISC_IE);
    b.set_field("game.field.itemstatcost.item_event_func", o::ISC_IEF);
    b.set_field("game.field.missile_record.damage_flags", o::MR_DF);
    b.set_field("game.field.missile_record.damage_flags2", o::MR_DF2);
    b.set_field("game.field.missile_record.owner_follow_up", o::MR_OFU);
    b.set_field("game.field.missile_record.bonus_calc", o::MR_BC);
    b.set_field("game.field.missile_record.link_calc", o::MR_LC);
    b.set_field("game.field.missile_record.herald_calc", o::MR_HC);
    b.set_field("game.field.missile_record.herald_tier_override", o::MR_HTO);
    b.set_field("game.field.missile_record.burst_missile", o::MR_BM);
    b.set_field("game.field.missile_record.burst_frame", o::MR_BF);
    b.set_field("game.field.missile_record.trail_missile", o::MR_TM);
    b.set_field("game.field.missile_record.trail_calc", o::MR_TC);
    b.set_field("game.field.missile_record.trail_count", o::MR_TCNT);
    b.set_field("game.field.missile_data.flags", o::MD2_F);
    b.set_field("game.field.missile_data.flags2", o::MD2_F2);
    b.set_field("game.field.missile_data.state_flags", o::MD2_SF);
    b.set_field("game.field.missile_data.level", o::MD2_LV);
    b.set_field("game.field.missile_data.skill_id", o::MD2_SK);
    b.set_field("game.field.missile_data.life_value", o::MD2_LIF);
    b.set_field("game.field.missile_data.life_total", o::MD2_LIT);
    b.set_field("game.field.missile_data.trail_multiplier", o::MD2_TMUL);
    b.set_field("game.field.missile_data.link_kind", o::MD2_LK);
    b.set_field("game.field.missile_data.link_id", o::MD2_LI);
    b.set_field("game.field.missile_data.carried_a", o::MD2_CA);
    b.set_field("game.field.missile_data.carried_b", o::MD2_CB);
    b.set_field("game.field.missile_data.chain_key", o::MD2_CK);
    b.set_field("game.field.leap.landed", o::LP_LAND);
    b.set_field("game.field.leap.recovery_armed", o::LP_ARM);
    b.set_field("game.field.link_spawn.missile", o::LS_M);
    b.set_field("game.field.link_spawn.owner", o::LS_O);
    b.set_field("game.field.collision_ctx.game", o::CC_G);
    b.set_field("game.field.damage_ctx.game", o::DC_G);
    b.set_field("game.field.damage_ctx.attacker", o::DC_A);
    b.set_field("game.field.damage_ctx.defender", o::DC_D);
    b.set_field("game.field.resist_component.value", o::RC_V);
    b.set_field("game.field.damage_info.flags", o::DI_F);
    b.set_field("game.field.damage_info.flags2", o::DI_F2);
    b.set_field("game.field.missile_create_params.carried_a", o::MCP_A);
    b.set_field("game.field.missile_create_params.carried_b", o::MCP_B);
    b.set_field("game.field.item_data.flags", o::ID_F);
    b.set_field("game.field.item_data.quality", o::ID_Q);
    b.set_field("game.field.item_data.file_index", o::ID_FI);
    b.set_field("game.field.item_data.item_level", o::ID_IL);
    b.set_field("game.field.event.next", o::EV_NX);
    b.set_field("game.field.event.kind", o::EV_K);
    b.set_field("game.field.event.state", o::EV_S);
    b.set_field("game.field.event.source_id", o::EV_SI);
    b.set_field("game.field.event.source_class", o::EV_SC);

    /* constants */
    b.set_const("game.const.unit_kind_player", K::PLAYER);
    b.set_const("game.const.unit_kind_monster", K::MONSTER);
    b.set_const("game.const.unit_kind_missile", K::MISSILE);
    b.set_const("game.const.unit_kind_item", K::ITEM);
    b.set_const("game.const.monster_flag_champion", K::F_CHAMP);
    b.set_const("game.const.monster_flag_superunique", K::F_SU);
    b.set_const("game.const.monster_flag_minion", K::F_MINION);
    b.set_const("game.const.monster_flag_unique", K::F_UNIQUE);
    b.set_const("game.const.monster_flag_rank_a", K::F_RANKA);
    b.set_const("game.const.monster_flag_rank_b", K::F_RANKB);
    b.set_const("game.const.monster_flag_bind_rules", K::F_BINDR);
    b.set_const("game.const.monster_flags_unbindable", K::UNBINDABLE);
    b.set_const("game.const.unit_flag_has_owner", K::HAS_OWNER);
    b.set_const("game.const.unit_flag_skill_aborted", K::SKILL_ABORT);
    b.set_const("game.const.unit_flag_threat_excluded", K::THREAT_EXCL);
    b.set_const("game.const.unit_flag_channel_refresh", K::CHAN_REFRESH);
    b.set_const("game.const.action_flag_channel", K::AF_CHAN);
    b.set_const("game.const.player_mode_death", K::PM_DEATH);
    b.set_const("game.const.player_mode_dead", K::PM_DEAD);
    b.set_const("game.const.stat_life", K::S_LIFE);
    b.set_const("game.const.stat_max_life", K::S_MAXLIFE);
    b.set_const("game.const.stat_level", K::S_LEVEL);
    b.set_const("game.const.stat_threat", K::S_THREAT);
    b.set_const("game.const.stat_aura", K::S_AURA);
    b.set_const("game.const.stat_bound_skill", K::S_BSKILL);
    b.set_const("game.const.stat_bound_target", K::S_BTARGET);
    b.set_const("game.const.stat_tether_kind", K::S_TKIND);
    b.set_const("game.const.stat_tether_id", K::S_TID);
    b.set_const("game.const.stat_bind_refreshes", K::S_BREFRESH);
    b.set_const("game.const.state_shared_stash", K::STATE_SHARED_STASH);
    b.set_const("game.const.state_bind_demon", K::STATE_BIND);
    b.set_const("game.const.state_prime_evil_threat", K::STATE_PE_THREAT);
    b.set_const("game.const.statlist_kind_timed", K::SLK_TIMED);
    b.set_const("game.const.statlist_kind_plain", K::SLK_PLAIN);
    b.set_const("game.const.statlist_attach_mode", K::SL_AMODE);
    b.set_const("game.const.statlist_flag_aura", K::SLF_AURA);
    b.set_const("game.const.seed_multiplier", K::SEED_M);
    b.set_const("game.const.seed_increment", K::SEED_I);
    b.set_const("game.const.event_statlist_expire", K::EV_SL_EXP);
    b.set_const("game.const.missile_flag_first_hit_done", K::MF_FHD);
    b.set_const("game.const.missile_flag_follow_up_done", K::MF_FUD);
    b.set_const("game.const.missile_flag_bonus_enabled", K::MF_BEN);
    b.set_const("game.const.missile_flag_has_link", K::MF_HLINK);
    b.set_const("game.const.missile_state_follow_up_blocked", K::MSF_FUBL);
    b.set_const("game.const.damage_flag_bonus_hit", K::DF_BONUS);
    b.set_const("game.const.missile_create_default", K::MC_DEF);
    b.set_const("game.const.missile_create_trail", K::MC_TRAIL);
    b.set_const("game.const.missile_link_kind", K::ML_KIND);
    b.set_const("game.const.path_flag_client_herald", K::PF_CH);
    b.set_const("game.const.collision_mask_trail", K::CM_TRAIL);
    b.set_const("game.const.skill_event_hit", K::SE_HIT);
    b.set_const("game.const.skill_fail_reason_bind", K::SF_BIND);
    b.set_const("game.const.monpet_link_none", K::MPL_NONE);
    b.set_const("game.const.tier_query_kind", K::TQK);
    b.set_const("game.const.special_end_death_kind3", K::SED_K3);
    b.set_const("game.const.monstats_flag_prime_evil", K::MSFLAG_PE);
    b.set_const("game.const.item_flag_chronicle_preview", K::IF_CPREV);
    b.set_const("game.const.item_flag_chronicle_excluded", K::IF_CEXCL);
    b.set_const("game.const.item_flag_range_variant", K::IF_RVAR);
    b.set_const("game.const.item_quality_set", K::IQ_SET);
    b.set_const("game.const.item_quality_unique", K::IQ_UNIQ);
    b.set_const("game.const.damage_text_capacity", K::DTC);
    b.set_const("game.const.max_state_count", K::MSC);
    b.set_const("game.const.monumod_aura_enchanted", K::MONUMOD_AE);
    b.set_const("game.const.stat_change_kind", K::SC_KIND);
    b.set_const("game.const.stat_change_mode", K::SC_MODE);
    b.set_const("game.const.calc_function_last_id", 8);
    b.set_const("game.const.itemstatcost_row_size", o::ISC_ROW_SIZE);
    b.set_const("game.const.stats_fixed_point_low_first", 2);
    b.set_const("game.const.stats_fixed_point_low_count", 2);
    b.set_const("game.const.stats_fixed_point_high_first", 6);
    b.set_const("game.const.stats_fixed_point_high_count", 1);

    /* functions */
    FN("game.fn.get_monstats_record", mock_get_ms);
    FN("game.fn.get_superunique_record", mock_get_su);
    FN("game.fn.get_data_tables", mock_get_dt);
    FN("game.fn.get_skill_record", mock_get_sk);
    FN("game.fn.get_missile_record", mock_get_mr);
    FN("game.fn.get_unit_stat", mock_get_stat);
    FN("game.fn.get_unit_stat_signed", mock_get_stat_signed);
    FN("game.fn.unit_is_dying", mock_dying);
    FN("game.fn.monster_is_bind_immune", mock_immune);
    FN("game.fn.monster_has_type_flags", mock_htf);
    FN("game.fn.unit_can_be_targeted", mock_can_target);
    FN("game.fn.unit_has_state", mock_has_state);
    FN("game.fn.unit_game", mock_unit_game);
    FN("game.fn.unit_room", mock_unit_room);
    FN("game.fn.unit_position_xy", mock_unit_pos);
    FN("game.fn.find_unit", mock_find_unit);
    FN("game.fn.set_unit_state", mock_set_state);
    FN("game.fn.set_unit_state_synced", mock_set_state_synced);
    FN("game.fn.schedule_unit_event", mock_sched);
    FN("game.fn.cancel_event", mock_cancel_event);
    FN("game.fn.statlist_find_by_state", mock_sl_find_state);
    FN("game.fn.statlist_find_by_flag", mock_sl_find_flag);
    FN("game.fn.statlist_create", mock_sl_create);
    FN("game.fn.statlist_attach", mock_sl_attach);
    FN("game.fn.statlist_set_state", mock_sl_set_state);
    FN("game.fn.statlist_set_expire_callback", mock_sl_set_cb);
    FN("game.fn.statlist_refresh", mock_sl_refresh);
    FN("game.fn.statlist_set_expiry", mock_sl_set_expiry);
    FN("game.fn.statlist_set_stat", mock_sl_set);
    FN("game.fn.statlist_get_stat", mock_sl_get);
    FN("game.fn.server_skill_target", mock_server_target);
    FN("game.fn.client_skill_target", mock_client_target);
    FN("game.fn.client_skill_fail", mock_client_fail);
    FN("game.fn.unit_set_action_flag", mock_set_af);
    FN("game.fn.unit_update_flags", mock_upf);
    FN("game.fn.eval_missile_calc", mock_eval_mc);
    FN("game.fn.missile_level", mock_mlevel);
    FN("game.fn.missile_lifetime", mock_mlifetime);
    FN("game.fn.missile_frame", mock_mframe);
    FN("game.fn.missile_owner", mock_mowner);
    FN("game.fn.path_x", mock_path_x);
    FN("game.fn.path_y", mock_path_y);
    FN("game.fn.path_set_flags", mock_psf);
    FN("game.fn.room_check_collision", mock_room_collision);
    FN("game.fn.spawn_herald_at", mock_spawn_herald);
    FN("game.fn.add_unit_skill", mock_add_skill);
    FN("game.fn.set_active_skill", mock_set_active);
    FN("game.fn.monster_aura_seed", mock_aura_seed);
    FN("game.fn.monster_base_id", mock_base_id);
    FN("game.fn.end_death_room_cleanup", mock_edr);
    FN("game.fn.end_death_unit_cleanup", mock_edu);
    FN("game.fn.find_collision_target", mock_fct);
    FN("game.fn.missile_set_target", mock_mst);
    FN("game.fn.missile_mark_hit", mock_mmh);
    FN("game.fn.client_complete_landing", mock_ccl);
    FN("game.fn.client_missile_context", mock_cmc);
    FN("game.fn.create_client_missile", mock_ccm);
    FN("game.fn.client_missile_init", mock_cmi);
    FN("game.fn.run_skill_hit_event", mock_rsh);
    FN("game.fn.owner_follow_up", mock_ofu);
    FN("game.fn.apply_owner_follow_up", mock_afu);
    FN("game.fn.monster_matches_tier", mock_match_tier);
    FN("game.fn.create_server_missile", mock_csm);
    FN("game.fn.attach_missile_link", mock_attach_link);
    FN("game.fn.missile_link_callback", mock_link_cb);
    FN("game.fn.unit_data_context", mock_udc);
    FN("game.fn.context_data_tables", mock_ctx_dt);
    FN("game.fn.statlist_detach", mock_detach);
    FN("game.fn.statlist_free", mock_free);
    FN("game.fn.set_unit_base_stat", mock_set_base);
    FN("game.fn.broadcast_stat_change", mock_bcast);
    FN("game.fn.stat_update_token", mock_stat_token);
    FN("game.fn.unit_statlist", mock_unit_statlist);
    FN("game.fn.server_skill_target_point", mock_stp);
    FN("game.fn.unit_distance_to", mock_udist);
    /* originals */
    FN("game.fn.orig_CreateMirroredUnitInstance", mock_orig_v_6);
    FN("game.fn.orig_SendDebugMissileUpdateToObservers", mock_orig_i64_4);
    FN("game.fn.orig_PrepareBindDemonRules", mock_orig_bind_rules);
    FN("game.fn.orig_ClientSkillStartBindDemon", mock_orig_vi3);
    FN("game.fn.orig_ApplyBindDemonBoundStats", mock_orig_v2);
    FN("game.fn.orig_ServerSkillDoHexBane", mock_orig_i64_v2i2);
    FN("game.fn.orig_ProcessMonsterSpecialEndDeath", mock_orig_v2);
    FN("game.fn.orig_ProgressClientLeapWithLandingRecovery", mock_orig_vvi);
    FN("game.fn.orig_ReconstructCreatedMissile", mock_orig_v5);
    FN("game.fn.orig_FinalizeMissileLinkSpawn", mock_orig_link);
    FN("game.fn.orig_ClientDoHerald", mock_orig_vf);
    FN("game.fn.orig_ApplyAuraEnchanted", mock_orig_vui);
    FN("game.fn.orig_ApplyResistanceComponentWithPrimeEvilThreat", mock_orig_resist);
    FN("game.fn.orig_ScoreBaalTargetWithPrimeEvilThreat", mock_orig_v2_i2);
    FN("game.fn.orig_ScoreAiThink4TargetWithPrimeEvilThreat", mock_orig_v4);
    FN("game.fn.orig_ServerSkillDoSigilDeath", mock_orig_i64_v2i2);
    FN("game.fn.orig_FormatItemDamageWithChronicleRanges", mock_orig_format);
    int32_t dbg0 = 0;
    b.set_var("game.var.debug_disabled", &dbg0);
    b.set_var("game.var.missile_link_closure_fn", &g_link_closure_fn);

    /* core */
    core.aura_rules_32 = core_ar32;
    core.bind_rules_32 = core_br32;
    core.monpet_table = core_mptbl;
    core.monpet_evaluate = core_mpeval;
    core.applied_policy = core_policy;
    core.consume_pending_herald = core_consume;
    core.mod_disabled_debug = core_moddis;
    core.log_info = core_log;
    core.strings_lookup = core_lookup;
    b.set_var("core.combat", &core);
    b.set_var("game.var.calc_function_table", g_calc_table);

    ol_cr_register_combat(e.get(), b.get());
}

/* ── Fake unit builder ────────────────────────────────────────────── */
struct FU {
    uint8_t buf[512]{};
    uint8_t md[512]{};
    FU& kind(int32_t k) { W<int32_t>(buf, o::U_KIND, k); return *this; }
    FU& id(uint32_t v) { W<uint32_t>(buf, o::U_ID, v); return *this; }
    FU& cls(int16_t c) { W<int16_t>(buf, o::U_CLS, c); return *this; }
    FU& bank(uint8_t b) { W<uint8_t>(buf, o::U_BANK, b); return *this; }
    FU& data() { W<void*>(buf, o::U_DATA, md); return *this; }
    FU& flags(uint32_t f) { W<uint32_t>(buf, o::U_FLAGS, f); return *this; }
    FU& flags2(uint32_t f) { W<uint32_t>(buf, o::U_FLAGS2, f); return *this; }
    FU& seed(uint64_t v) { W<uint64_t>(buf, o::U_SEED, v); return *this; }
    FU& mode(int32_t m) { W<int32_t>(buf, o::U_MODE, m); return *this; }
    FU& path(void* p) { W<void*>(buf, o::U_PATH, p); return *this; }
    FU& ikey(void* k) { W<void*>(buf, o::U_IKEY, k); return *this; }
    FU& cok(uint32_t k) { W<uint32_t>(buf, o::U_COK, k); return *this; }
    FU& sset(void* s) { W<void*>(buf, o::U_SSET, s); return *this; }
    FU& events(void* e) { W<void*>(buf, o::U_EV, e); return *this; }
    FU& tflags(uint32_t f) { W<uint32_t>(md, o::MD_TF, f); return *this; }
    FU& suid(uint32_t s) { W<uint32_t>(md, o::MD_SUID, s); return *this; }
    FU& mod(uint8_t id) { for(int i=0;i<255;++i) if(!md[o::MD_MODS+i]){md[o::MD_MODS+i]=id;break;} return *this; }
    void* ptr() { return buf; }
};

/* ═══════════════════════════════════════════════════════════════════ */
/* Test vectors                                                       */
/* ═══════════════════════════════════════════════════════════════════ */

static ol::cr::Bindings* G_B = nullptr;
static ol::cr::ExportTable* G_E = nullptr;
static CrCombatCore G_CORE{};

template<typename Fn>
static Fn* EXP(uint32_t ord) {
    return G_E->find_by_ordinal<Fn>(ord);
}

static void init() {
    static ol::cr::Bindings b;
    static ol::cr::ExportTable e;
    G_B = &b;
    G_E = &e;
    setup(b, e, G_CORE);
}

static void test_1074_all() {
    auto fn = EXP<int32_t(uint8_t, void*, void*, uint32_t)>(1074);
    CR_CHECK(fn != nullptr);

    /* V-1074-1: param 0, life percent = 50 */
    reset_all();
    FU subj; subj.kind(K::MONSTER).cls(0).data();
    M.stat_values[K::S_LIFE] = 12800;
    M.stat_values[K::S_MAXLIFE] = 25600;
    g_script[10] = {ScriptExpr::PARAM, 0, 0, {}, 0}; g_script_n = 32;
    CR_CHECK_EQ(fn(0, subj.ptr(), nullptr, 10), 50);

    /* V-1074-2: max life 0 -> 0 */
    M.stat_values[K::S_MAXLIFE] = 0;
    CR_CHECK_EQ(fn(0, subj.ptr(), nullptr, 10), 0);

    /* V-1074-3: param 4 with formula_slot[0]=10 -> cycle -> 0 */
    reset_all();
    FU s3; s3.kind(K::MONSTER).cls(0).data();
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 0);
    g_mp_rows[0].formula_slot[0] = 10;
    g_script[10] = {ScriptExpr::PARAM, 0, 4, {}, 0}; g_script_n = 32;
    CR_CHECK_EQ(fn(0, s3.ptr(), nullptr, 10), 0);

    /* V-1074-4: offset 100 >= code_length(100) -> 0 */
    CR_CHECK_EQ(fn(0, s3.ptr(), nullptr, 100), 0);

    /* V-1074-5a: func 8(8,30), monster has modifier 30 -> 1 */
    reset_all();
    FU s5; s5.kind(K::MONSTER).cls(0).data().mod(30);
    g_script[10] = {ScriptExpr::FUNC, 0, 8, {8, 30}, 2}; g_script_n = 32;
    CR_CHECK_EQ(fn(0, s5.ptr(), nullptr, 10), 1);

    /* V-1074-5b: func 8(8,256) -> 0 (256 out of range) */
    g_script[10] = {ScriptExpr::FUNC, 0, 8, {8, 256}, 2};
    CR_CHECK_EQ(fn(0, s5.ptr(), nullptr, 10), 0);

    /* V-1074-6: param 3, champion+unique flags -> 2 (champion wins) */
    reset_all();
    FU s6; s6.kind(K::MONSTER).cls(0).data().tflags(K::F_CHAMP | K::F_UNIQUE);
    g_script[10] = {ScriptExpr::PARAM, 0, 3, {}, 0}; g_script_n = 32;
    CR_CHECK_EQ(fn(0, s6.ptr(), nullptr, 10), 2);

    /* V-1074-8: a calc table entry is {function, argument count} at a 16-byte stride; an argument count of -1 takes any */
    reset_all();
    g_calc_table[2] = {reinterpret_cast<void (*)(void)>(calc_fn2), 2};
    g_calc_table[3] = {reinterpret_cast<void (*)(void)>(calc_fn2), -1};
    g_calc_table[4] = {nullptr, 0};
    FU s8; s8.kind(K::MONSTER).cls(0).data();
    g_script[10] = {ScriptExpr::FUNC, 0, 2, {3, 4}, 2}; g_script_n = 32;
    CR_CHECK_EQ(fn(7, s8.ptr(), nullptr, 10), 7 * 1000 + 3 * 10 + 4);
    g_script[10] = {ScriptExpr::FUNC, 0, 2, {3, 4, 5}, 3};
    CR_CHECK_EQ(fn(7, s8.ptr(), nullptr, 10), 0);
    g_script[10] = {ScriptExpr::FUNC, 0, 3, {3, 4, 5}, 3};
    CR_CHECK_EQ(fn(7, s8.ptr(), nullptr, 10), 7 * 1000 + 3 * 10 + 4 + 500);
    g_script[10] = {ScriptExpr::FUNC, 0, 4, {1, 2}, 2};
    CR_CHECK_EQ(fn(7, s8.ptr(), nullptr, 10), 0);
    g_script[10] = {ScriptExpr::FUNC, 0, 9, {1, 2}, 2};
    CR_CHECK_EQ(fn(7, s8.ptr(), nullptr, 10), 0);
    g_calc_table[2] = {}; g_calc_table[3] = {};

    /* V-1074-7: table missing -> 0 */
    g_mp_valid = false;
    CR_CHECK_EQ(fn(0, s6.ptr(), nullptr, 10), 0);
}

static void test_1087_all() {
    auto fn = EXP<void*(void*)>(1087);
    CR_CHECK(fn != nullptr);

    /* V-1087-1: monster class 5, MonStats[5] link 2 -> row 2 */
    reset_all();
    FU u; u.kind(K::MONSTER).cls(5).data();
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 2);
    CR_CHECK(fn(u.ptr()) == &g_mp_rows[2]);

    /* V-1087-2: superunique flag, su id 1, SU[1] link 0, MS link 2 -> row 0 */
    reset_all();
    FU u2; u2.kind(K::MONSTER).cls(5).data().tflags(K::F_SU).suid(1);
    M.su_ok = true; W<int32_t>(M.su_buf, o::SU_MPL, 0);
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 2);
    CR_CHECK(fn(u2.ptr()) == &g_mp_rows[0]);

    /* V-1087-3: player -> null */
    reset_all();
    FU u3; u3.kind(K::PLAYER);
    CR_CHECK(fn(u3.ptr()) == nullptr);
}

static void test_1088_all() {
    auto fn = EXP<void*(uint8_t, int16_t)>(1088);
    CR_CHECK(fn != nullptr);

    /* V-1088-1: class 5, link 2 -> row 2 */
    reset_all();
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 2);
    CR_CHECK(fn(0, 5) == &g_mp_rows[2]);

    /* V-1088-2a: class -1 -> null */
    CR_CHECK(fn(0, -1) == nullptr);

    /* V-1088-2b: link 3 >= row count(3) -> null */
    reset_all();
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 3);
    CR_CHECK(fn(0, 5) == nullptr);

    /* V-1088-2c: MonStats missing -> null */
    reset_all(); M.ms_ok = false;
    CR_CHECK(fn(0, 5) == nullptr);
}

static void test_1089_all() {
    auto fn = EXP<void*(uint8_t, uint32_t)>(1089);
    CR_CHECK(fn != nullptr);

    /* V-1089-1: id 1, link 0 -> row 0 */
    reset_all();
    M.su_ok = true; W<int32_t>(M.su_buf, o::SU_MPL, 0);
    CR_CHECK(fn(0, 1) == &g_mp_rows[0]);

    /* V-1089-2a: id 0xFFFFFFFF (negative as signed) -> null */
    CR_CHECK(fn(0, 0xFFFFFFFF) == nullptr);

    /* V-1089-2b: SU table missing -> null */
    reset_all(); M.su_ok = false;
    CR_CHECK(fn(0, 1) == nullptr);
}

static void test_1069_all() {
    auto fn = EXP<int64_t(int64_t,int64_t,int64_t,int64_t)>(1069);
    CR_CHECK(fn != nullptr);

    /* V-1069-1: mod_disabled false, debug_disabled 0 -> original called */
    reset_all();
    g_mod_dis = false;
    static int32_t dbg = 0;
    G_B->set_var("game.var.debug_disabled", &dbg);
    ol_cr_register_combat(G_E->get(), G_B->get());
    M.orig_ret = 42;
    CR_CHECK_EQ(fn(1,2,3,4), 42);
    CR_CHECK_EQ(M.orig_calls, 1);

    /* V-1069-2a: debug_disabled 1 -> 0 */
    reset_all();
    static int32_t dbg1 = 1;
    G_B->set_var("game.var.debug_disabled", &dbg1);
    ol_cr_register_combat(G_E->get(), G_B->get());
    CR_CHECK_EQ(fn(1,2,3,4), 0);
    CR_CHECK_EQ(M.orig_calls, 0);

    /* V-1069-2b: mod_disabled true -> 0 */
    reset_all();
    g_mod_dis = true;
    static int32_t dbg2 = 0;
    G_B->set_var("game.var.debug_disabled", &dbg2);
    ol_cr_register_combat(G_E->get(), G_B->get());
    CR_CHECK_EQ(fn(1,2,3,4), 0);
}

/* V-1069-3: the debug-disabled flag is one byte; a set neighbouring byte does not disable. */
static void test_1069_byte_flag() {
    auto fn = EXP<int64_t(int64_t,int64_t,int64_t,int64_t)>(1069);
    reset_all();
    g_mod_dis = false;
    static uint32_t word = 0x0100;   /* flag byte 0, next byte 1 */
    G_B->set_var("game.var.debug_disabled", &word);
    ol_cr_register_combat(G_E->get(), G_B->get());
    M.orig_ret = 7;
    CR_CHECK_EQ(fn(1,2,3,4), 7);
    CR_CHECK_EQ(M.orig_calls, 1);
    static int32_t dbg0 = 0;
    G_B->set_var("game.var.debug_disabled", &dbg0);
    ol_cr_register_combat(G_E->get(), G_B->get());
}

/* V-CORE-UNBOUND: without core.combat every export that asks the core for
 * a rule or service takes the vanilla answer instead of calling through null. */
static void test_core_unbound() {
    reset_all();
    g_mod_dis = false;
    G_B->set_var("core.combat", nullptr);
    ol_cr_register_combat(G_E->get(), G_B->get());

    /* 1069: mod debugging is not disabled, debug flag clear -> original. */
    M.orig_ret = 5;
    CR_CHECK_EQ((EXP<int64_t(int64_t,int64_t,int64_t,int64_t)>(1069))(1,2,3,4), 5);

    /* 1084: no pending herald; a null missile is ignored. */
    FU game; game.kind(0);
    CR_CHECK_EQ((EXP<int64_t(void*, void*)>(1084))(game.ptr(), nullptr), 1);

    /* 1091: no 32-aura rules, so a null monster goes to the original. */
    reset_all();
    (EXP<void(void*, uint32_t, int32_t)>(1091))(nullptr, 0, 1);
    CR_CHECK_EQ(M.orig_calls, 1);

    /* 1092 and 1078: no bind rules, so the monster's type flags are unchanged. */
    reset_all();
    FU mon; mon.kind(K::MONSTER).cls(0).data().tflags(0);
    (EXP<void(void*, uint16_t)>(1092))(mon.ptr(), 1);
    CR_CHECK_EQ(R<uint32_t>(mon.md, o::MD_TF), 0u);
    FU owner; owner.kind(0).data();
    (EXP<void(void*, void*)>(1078))(owner.ptr(), mon.ptr());
    CR_CHECK_EQ(R<uint32_t>(mon.md, o::MD_TF), 0u);

    G_B->set_var("core.combat", &G_CORE);
    ol_cr_register_combat(G_E->get(), G_B->get());
}

static void test_1027_all() {
    auto fn = EXP<void*(void*,void*,void*,void*,uint32_t,void*)>(1027);
    CR_CHECK(fn != nullptr);

    /* V-1027-1: source in the shared-stash state, id 9, ikey K */
    reset_all();
    int dummy_key = 7;
    FU src; src.kind(K::MONSTER).id(9).ikey(&dummy_key);
    M.has_state_id = K::STATE_SHARED_STASH; M.has_state_val = true;
    uint8_t out_buf[64];
    std::memset(out_buf, 0xFF, sizeof(out_buf));
    void* r = fn(nullptr, out_buf, nullptr, nullptr, 0, src.ptr());
    CR_CHECK(r == out_buf);
    for (int i = 0; i < 16; ++i) CR_CHECK_EQ(out_buf[i], 0);
    CR_CHECK_EQ(out_buf[16], 0xFF);
    CR_CHECK(ol::cr::stash::is_tab_body(9));
    CR_CHECK(ol::cr::stash::is_detached(&dummy_key));
    CR_CHECK_EQ(M.orig_calls, 0);

    /* V-1027-2: same but out null -> null */
    reset_all();
    M.has_state_id = K::STATE_SHARED_STASH; M.has_state_val = true;
    r = fn(nullptr, nullptr, nullptr, nullptr, 0, src.ptr());
    CR_CHECK(r == nullptr);

    /* V-1027-3: source not in state -> original called */
    reset_all();
    M.has_state_id = K::STATE_SHARED_STASH; M.has_state_val = false;
    fn(nullptr, out_buf, nullptr, nullptr, 0, src.ptr());
    CR_CHECK_EQ(M.orig_calls, 1);
}

static void test_1092_all() {
    auto fn = EXP<void(void*, uint32_t)>(1092);
    CR_CHECK(fn != nullptr);

    /* V-1092-1: null -> original not called */
    reset_all();
    fn(nullptr, 1);
    CR_CHECK_EQ(M.orig_calls, 0);

    /* V-1092-2: monster, BindRules32 -> original + flag set */
    reset_all();
    g_br32 = true;
    FU u; u.kind(K::MONSTER).cls(0).data();
    g_bind_rules_value = 0;
    fn(u.ptr(), 0xAAAA8001u);
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK_EQ(g_bind_rules_value, static_cast<uint16_t>(0x8001));
    CR_CHECK(R<uint32_t>(u.md, o::MD_TF) & K::F_BINDR);

    /* V-1092-3: both rules 3.1 -> original, flags unchanged */
    reset_all();
    FU u2; u2.kind(K::MONSTER).cls(0).data();
    fn(u2.ptr(), 7);
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(!(R<uint32_t>(u2.md, o::MD_TF) & K::F_BINDR));
}

static void test_1131_all() {
    auto fn = EXP<int64_t(void*,void*,int32_t,int32_t)>(1131);
    CR_CHECK(fn != nullptr);

    /* V-1131-1: caster (100,100), target (160,180): 80 + 60/2 = 110 > 100 -> abort, original not called */
    reset_all();
    uint8_t game[64]{}; M.game_ptr = game;
    FU cas; cas.kind(K::PLAYER);
    M.unit_x = 100; M.unit_y = 100;
    M.path_x_val = 160; M.path_y_val = 180;
    CR_CHECK_EQ(fn(game, cas.ptr(), 1, 1), 0);
    CR_CHECK_EQ(M.orig_calls, 0);
    CR_CHECK_EQ(M.unit_pos_calls, 1);
    CR_CHECK(R<uint32_t>(cas.ptr(), o::U_FLAGS) & static_cast<uint32_t>(K::SKILL_ABORT));

    /* V-1131-2: target (130,100): distance 30 -> original called */
    reset_all();
    M.game_ptr = game;
    FU cas2; cas2.kind(K::PLAYER);
    M.unit_x = 100; M.unit_y = 100;
    M.path_x_val = 130; M.path_y_val = 100;
    fn(game, cas2.ptr(), 1, 1);
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(!(R<uint32_t>(cas2.ptr(), o::U_FLAGS) & static_cast<uint32_t>(K::SKILL_ABORT)));

    /* V-1131-3: target x 0 -> abort without reading the caster position */
    reset_all();
    M.game_ptr = game;
    FU cas3; cas3.kind(K::PLAYER);
    M.path_x_val = 0; M.path_y_val = 50;
    fn(game, cas3.ptr(), 1, 1);
    CR_CHECK_EQ(M.orig_calls, 0);
    CR_CHECK_EQ(M.unit_pos_calls, 0);
    CR_CHECK(R<uint32_t>(cas3.ptr(), o::U_FLAGS) & static_cast<uint32_t>(K::SKILL_ABORT));
}

static void test_1095_all() {
    auto fn = EXP<int64_t(void*,void*,int32_t,int32_t)>(1095);
    CR_CHECK(fn != nullptr);

    /* V-1095-1: original returns 0 -> no state change */
    reset_all();
    uint8_t game[64]{}; W<uint8_t>(game, o::G_BANK, 0);
    M.sk_ok = true; W<int32_t>(M.sk_buf, o::SK_STATE, 99);
    FU cas; cas.kind(K::PLAYER);
    M.orig_ret = 0;
    CR_CHECK_EQ(fn(game, cas.ptr(), 1, 1), 0);
    CR_CHECK_EQ(M.state_set_calls, 0);

    /* V-1095-2: original returns 1, state 99 set */
    reset_all();
    M.sk_ok = true; W<int32_t>(M.sk_buf, o::SK_STATE, 99);
    M.orig_ret = 1;
    CR_CHECK_EQ(fn(game, cas.ptr(), 1, 1), 1);
    CR_CHECK_EQ(M.state_set_calls, 1);
    CR_CHECK_EQ(M.state_set_last_st, 99);
}

static void test_1130_all() {
    auto fn = EXP<int64_t(void*, void*, void*, void*)>(1130);
    CR_CHECK(fn != nullptr);

    /* V-1130-1: the fourth argument reaches the original and its result comes back */
    reset_all();
    uint8_t game[16]{}, boss[16]{}, target[16]{}, info[16]{};
    M.orig_ret = 41;
    CR_CHECK_EQ(fn(game, boss, target, info), int64_t{41});
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(M.orig_arg[0] == game);
    CR_CHECK(M.orig_arg[1] == boss);
    CR_CHECK(M.orig_arg[2] == target);
    CR_CHECK(M.orig_arg[3] == info);
}

static void test_1132_all() {
    auto fn = EXP<int32_t(void*,void*,int32_t)>(1132);
    CR_CHECK(fn != nullptr);

    /* V-1132-1: landed 1, armed 1, orig returns 1 -> landing called, armed 0 */
    reset_all();
    FU u; u.kind(K::PLAYER);
    uint8_t leap[16]{};
    W<uint8_t>(leap, o::LP_LAND, 1);
    W<uint8_t>(leap, o::LP_ARM, 1);
    M.orig_ret = 1;
    CR_CHECK_EQ(fn(u.ptr(), leap, 0), 1);
    CR_CHECK_EQ(M.ccl_calls, 1);
    /* armed should be set to (orig_ret == 0 ? 1 : 0) = 0 */
    CR_CHECK_EQ(R<uint8_t>(leap, o::LP_ARM), 0);

    /* V-1132-2: landed 0, orig returns 0 -> no landing, armed = 1 */
    reset_all();
    std::memset(leap, 0, sizeof(leap));
    M.orig_ret = 0;
    CR_CHECK_EQ(fn(u.ptr(), leap, 0), 0);
    CR_CHECK_EQ(M.ccl_calls, 0);
    CR_CHECK_EQ(R<uint8_t>(leap, o::LP_ARM), 1);

    /* V-1132-3: leap null -> original called and its result returned */
    reset_all();
    M.orig_ret = 5;
    CR_CHECK_EQ(fn(u.ptr(), nullptr, 0), 5);
    CR_CHECK_EQ(M.orig_calls, 1);

    /* V-1132-4: a nonzero result the game tests in eax passes through unchanged */
    reset_all();
    std::memset(leap, 0, sizeof(leap));
    M.orig_ret = -3;
    CR_CHECK_EQ(fn(u.ptr(), leap, 0), -3);
}

static void test_1127_all() {
    auto fn = EXP<int64_t(void*, void*)>(1127);
    CR_CHECK(fn != nullptr);

    /* V-1127-1: target found */
    reset_all();
    uint8_t ctx_buf[64]{}; uint8_t game_buf[64]{};
    W<void*>(ctx_buf, o::CC_G, game_buf);
    FU missile; missile.kind(K::MISSILE).data();
    uint8_t found_buf[64]{};
    M.fct_ret = found_buf;
    CR_CHECK_EQ(fn(ctx_buf, missile.ptr()), 1);
    CR_CHECK_EQ(M.mst_calls, 1);
    CR_CHECK_EQ(M.mmh_calls, 1);

    /* V-1127-2a: none found -> 0 */
    reset_all();
    W<void*>(ctx_buf, o::CC_G, game_buf);
    M.fct_ret = nullptr;
    CR_CHECK_EQ(fn(ctx_buf, missile.ptr()), 0);

    /* V-1127-2b: ctx game null -> 0 */
    reset_all();
    uint8_t ctx2[64]{};
    CR_CHECK_EQ(fn(ctx2, missile.ptr()), 0);
}

static void test_1128_all() {
    /* The game's third argument is a 32-bit int; the upper register half is garbage. */
    auto fn = EXP<int32_t(void*, void*, uint64_t)>(1128);
    CR_CHECK(fn != nullptr);

    reset_all();
    M.orig_ret = -123456;
    CR_CHECK_EQ(fn(nullptr, nullptr, 0xDEADBEEFFFFFFFFBULL), static_cast<int32_t>(-123456));
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK_EQ(M.resist_flag, static_cast<int32_t>(-5));

    reset_all();
    M.orig_ret = 7;
    CR_CHECK_EQ(fn(nullptr, nullptr, 0xCAFEF00D00000001ULL), static_cast<int32_t>(7));
    CR_CHECK_EQ(M.resist_flag, static_cast<int32_t>(1));
}

static void test_1096_all() {
    auto fn = EXP<void(void*, void*)>(1096);
    CR_CHECK(fn != nullptr);

    /* V-1096-1: special_end_death = kind3 -> orig + room + unit cleanup */
    reset_all();
    uint8_t game[64]{};
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_SED, K::SED_K3);
    M.room_ptr = reinterpret_cast<void*>(0x1234);
    FU mon; mon.kind(K::MONSTER).cls(5).data().id(42);
    fn(game, mon.ptr());
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK_EQ(M.edr_calls, 1);
    CR_CHECK_EQ(M.edu_calls, 1);

    /* V-1096-2a: other kind -> original only */
    reset_all();
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_SED, 0);
    fn(game, mon.ptr());
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK_EQ(M.edr_calls, 0);

    /* V-1096-2b: class -1 -> original only */
    reset_all();
    FU mon2; mon2.kind(K::MONSTER).cls(-1).data();
    fn(game, mon2.ptr());
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK_EQ(M.edr_calls, 0);
}

static void test_1093_all() {
    auto fn = EXP<void*(void*,void*,void*,void*,uint32_t)>(1093);
    CR_CHECK(fn != nullptr);

    /* V-1093-1: params carried 7/9 -> missile gets them */
    reset_all();
    FU missile; missile.kind(K::MISSILE).data();
    M.found_unit = missile.ptr(); // orig returns this
    uint8_t params[64]{};
    W<int32_t>(params, o::MCP_A, 7);
    W<int32_t>(params, o::MCP_B, 9);
    void* r = fn(nullptr, nullptr, nullptr, params, 0);
    CR_CHECK(r == missile.ptr());
    CR_CHECK_EQ(R<int32_t>(missile.md, o::MD2_CA), 7);
    CR_CHECK_EQ(R<int32_t>(missile.md, o::MD2_CB), 9);

    /* V-1093-2: params null -> missile unchanged */
    reset_all();
    FU m2; m2.kind(K::MISSILE).data();
    M.found_unit = m2.ptr();
    r = fn(nullptr, nullptr, nullptr, nullptr, 0);
    CR_CHECK(r == m2.ptr());
    CR_CHECK_EQ(R<int32_t>(m2.md, o::MD2_CA), 0);
}

/* Keep remaining tests compact */

static void test_1076_all() {
    auto fn = EXP<bool(uint8_t,void*,void*,void*,uint8_t)>(1076);
    CR_CHECK(fn != nullptr);

    /* Setup common state */
    auto setup76 = [&]() {
        reset_all();
        M.dt_ok = true;
        W<int32_t>(M.dt_buf, o::DT_SCOUNT, 100);
        M.sk_ok = true; W<int32_t>(M.sk_buf, o::SK_STATE, 5);
        M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 0);
        g_mp_rows[0].bindable = 0;
        g_mp_rows[0].formula_slot[1] = -1;
        M.can_target = 1;
    };

    /* V-1076-1: basic true case */
    setup76();
    FU cas; cas.kind(K::PLAYER);
    FU tgt; tgt.kind(K::MONSTER).cls(0).data();
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == true);

    /* V-1076-2: bindable = -1 -> false */
    setup76();
    g_mp_rows[0].bindable = -1;
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == false);

    /* V-1076-3: target is player -> false */
    setup76();
    FU tgt3; tgt3.kind(K::PLAYER);
    CR_CHECK(fn(0, cas.ptr(), tgt3.ptr(), M.sk_buf, 1) == false);

    /* V-1076-4: requireCheck 0, can_be_targeted 0 -> false */
    setup76();
    M.can_target = 0;
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 0) == false);

    /* V-1076-5a: slot 1 = const 0 -> false */
    setup76();
    g_mp_rows[0].formula_slot[1] = 20;
    g_script[20] = {ScriptExpr::CONST, 0, 0, {}, 0}; g_script_n = 32;
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == false);

    /* V-1076-5b: const 3 -> true */
    g_script[20] = {ScriptExpr::CONST, 3, 0, {}, 0};
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == true);

    /* V-1076-6: state_id >= state_count -> false */
    setup76();
    W<int32_t>(M.sk_buf, o::SK_STATE, 200);
    CR_CHECK(fn(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == false);
}

static void test_1090_all() {
    auto fn = EXP<bool(void*,void*,void*)>(1090);
    CR_CHECK(fn != nullptr);

    /* V-1090-1: caster null -> false */
    reset_all();
    CR_CHECK(fn(nullptr, nullptr, nullptr) == false);

    /* V-1090-2: valid case with requireCheck=0, slot 1=const 0 still true */
    reset_all();
    M.dt_ok = true; W<int32_t>(M.dt_buf, o::DT_SCOUNT, 100);
    M.sk_ok = true; W<int32_t>(M.sk_buf, o::SK_STATE, 5);
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 0);
    g_mp_rows[0].bindable = 0;
    g_mp_rows[0].formula_slot[1] = 20;
    g_script[20] = {ScriptExpr::CONST, 0, 0, {}, 0}; g_script_n = 32;
    M.can_target = 1;
    FU cas; cas.kind(K::PLAYER);
    FU tgt; tgt.kind(K::MONSTER).cls(0).data();
    /* requireCheck=0 returns can_be_targeted != 0, slot 1 not evaluated */
    CR_CHECK(fn(cas.ptr(), tgt.ptr(), M.sk_buf) == true);
}

static void test_1091_basic() {
    auto fn = EXP<void(void*,uint32_t,int32_t)>(1091);
    CR_CHECK(fn != nullptr);

    /* V-1091-1: AuraRules32, no policy, h=1, L=10 -> E0: skill 98 level 1 */
    reset_all();
    g_ar32 = true;
    FU mon; mon.kind(K::MONSTER).cls(5).data();
    M.stat_values[K::S_LEVEL] = 10;
    M.aura_seed_val = 1;
    M.base_id_val = 0;
    M.game_ptr = reinterpret_cast<void*>(0x1); // non-null game
    fn(mon.ptr(), K::MONUMOD_AE, 1);
    CR_CHECK_EQ(M.add_skill_id, 98);
    CR_CHECK_EQ(M.add_skill_lv, 1);

    /* V-1091-5: class 704 -> skill 123 level 20 */
    reset_all();
    g_ar32 = true;
    FU mon5; mon5.kind(K::MONSTER).cls(704).data();
    M.game_ptr = reinterpret_cast<void*>(0x1);
    fn(mon5.ptr(), K::MONUMOD_AE, 1);
    CR_CHECK_EQ(M.add_skill_id, 123);
    CR_CHECK_EQ(M.add_skill_lv, 20);

    /* V-1091-10a: rules 3.1, no policy -> original called */
    reset_all();
    g_ar32 = false; g_br32 = false;
    FU mon10; mon10.kind(K::MONSTER).cls(0).data();
    fn(mon10.ptr(), 0, 1);
    CR_CHECK_EQ(M.orig_calls, 1);

    /* V-1091-10b: monster null, AuraRules32 -> return, original not called */
    reset_all();
    g_ar32 = true;
    fn(nullptr, 0, 1);
    CR_CHECK_EQ(M.orig_calls, 0);
}

/* Remaining tests as simple checks */

static void test_1153_all() {
    auto fn = EXP<void(void*)>(1153);
    CR_CHECK(fn != nullptr);

    /* V-1153-1: the unit's state bitset is ANDed with the RemHit bitset: remhit {3,9,34}, active {3,34,35} */
    reset_all();
    M.dt_ok = true;
    W<uint64_t>(M.dt_buf, o::DT_SCOUNT, 40);
    W<void*>(M.dt_buf, o::DT_REMHIT, M.remhit_bits);
    M.remhit_bits[0] |= 1u << 3;  M.remhit_bits[0] |= 1u << 9;  M.remhit_bits[1] |= 1u << 2;
    uint8_t state_set[256]{};
    uint32_t active[2] = {1u << 3, (1u << 2) | (1u << 3)};
    std::memcpy(state_set + o::SS_BITS, active, sizeof(active));
    FU u; u.kind(K::PLAYER).sset(state_set);
    uint8_t fake_list[64]{};
    M.sl_find_state_ret = fake_list;
    fn(u.ptr());
    /* state 3 and 34 are in both; 9 is only in remhit and 35 only on the unit */
    CR_CHECK_EQ(M.detach_calls, 2);
    CR_CHECK_EQ(M.free_calls, 2);
    CR_CHECK_EQ(M.state_set_calls, 2);
    CR_CHECK_EQ(M.state_set_last_st, 34);
    CR_CHECK_EQ(M.state_set_last_v, 0);

    /* V-1153-2: the count is 64 bits wide; any count over max_state_count -> no change */
    reset_all();
    M.dt_ok = true;
    W<uint64_t>(M.dt_buf, o::DT_SCOUNT, 300);
    W<void*>(M.dt_buf, o::DT_REMHIT, M.remhit_bits);
    FU u2; u2.kind(K::PLAYER).sset(state_set);
    fn(u2.ptr());
    CR_CHECK_EQ(M.detach_calls, 0);
    reset_all();
    M.dt_ok = true;
    W<uint64_t>(M.dt_buf, o::DT_SCOUNT, 0x100000000ull + 8);
    W<void*>(M.dt_buf, o::DT_REMHIT, M.remhit_bits);
    M.remhit_bits[0] = 0xFFFFFFFFu;
    FU u3; u3.kind(K::PLAYER).sset(state_set);
    fn(u3.ptr());
    CR_CHECK_EQ(M.state_set_calls, 0);
}

/* The owner of a missile is found only when the second flags dword says it has one. */
static void test_1086_owner_flag() {
    auto fn = EXP<int64_t(void*,void*,void*,void*)>(1086);
    CR_CHECK(fn != nullptr);
    for (int via_flags2 = 0; via_flags2 < 2; ++via_flags2) {
        reset_all();
        uint8_t game[64]{}; M.game_ptr = game;
        M.mr_ok = true;
        FU owner; owner.kind(K::PLAYER);
        M.found_unit = owner.ptr();
        FU missile; missile.kind(K::MISSILE).cls(3).data();
        if (via_flags2) missile.flags2(static_cast<uint32_t>(K::HAS_OWNER));
        else missile.flags(static_cast<uint32_t>(K::HAS_OWNER));
        uint8_t damage[64]{};
        CR_CHECK_EQ(fn(game, missile.ptr(), nullptr, damage), 1);
        CR_CHECK_EQ(M.rsh_calls, via_flags2);
    }
}

/* The unit's seed steps as low * multiplier + high; the new low word is the roll. */
static void test_1086_seed_step() {
    auto fn = EXP<int64_t(void*,void*,void*,void*)>(1086);
    reset_all();
    uint8_t game[64]{}; M.game_ptr = game;
    M.mr_ok = true;
    W<int32_t>(M.mr_buf, o::MR_BC, 9);
    M.eval_mc_ret = 100;
    FU missile; missile.kind(K::MISSILE).cls(3).data().seed((0x7ull << 32) | 20u);
    W<uint32_t>(missile.md, o::MD2_F2, static_cast<uint32_t>(K::MF_BEN));
    uint8_t damage[64]{};
    fn(game, missile.ptr(), nullptr, damage);
    const uint64_t stepped = 20ull * static_cast<uint64_t>(K::SEED_M) + 7ull;
    CR_CHECK_EQ(R<uint64_t>(missile.ptr(), o::U_SEED), stepped);
}

/* A threat bonus needs the boss's own list: state, source id and source class all match. */
static void test_1129_threat_list() {
    auto fn = EXP<int64_t(void*,void*,int64_t,int64_t)>(1129);
    CR_CHECK(fn != nullptr);
    reset_all();
    uint8_t game[64]{}; M.game_ptr = game;
    M.ms_ok = true;
    W<int32_t>(M.ms_buf, o::MS_TRANGE, 100);
    M.sl_get_stat_map[K::S_THREAT] = 50;
    M.unit_x = 10; M.unit_y = 20;
    FU boss; boss.kind(K::MONSTER).id(500).cls(7);
    FU target; target.kind(K::PLAYER);
    uint8_t other[64]{}, mine[64]{};
    W<int32_t>(other, o::SLN_STATE, static_cast<int32_t>(K::STATE_PE_THREAT));
    W<uint32_t>(other, o::SLN_ID, 500); W<int32_t>(other, o::SLN_CLS, 8);
    W<void*>(other, o::SLN_NEXT, mine);
    W<int32_t>(mine, o::SLN_STATE, static_cast<int32_t>(K::STATE_PE_THREAT));
    W<uint32_t>(mine, o::SLN_ID, 500); W<int32_t>(mine, o::SLN_CLS, 7);
    uint8_t unit_lists[64]{};
    M.unit_statlist_ret = unit_lists;
    W<void*>(unit_lists, o::UL_FIRST, other);
    CR_CHECK(fn(boss.ptr(), target.ptr(), 0, 0) > M.orig_ret);
    CR_CHECK_EQ(M.unit_pos_calls, 1);

    W<int32_t>(mine, o::SLN_CLS, 9);
    M.unit_pos_calls = 0;
    CR_CHECK_EQ(fn(boss.ptr(), target.ptr(), 0, 0), M.orig_ret);
    CR_CHECK_EQ(M.unit_pos_calls, 0);
}

/* A stat marked as fixed point is stored shifted by 8; the stat's row comes from an array behind a pointer. */
static void test_1078_stat_rows() {
    auto fn = EXP<void(void*, void*)>(1078);
    CR_CHECK(fn != nullptr);
    reset_all();
    uint8_t game[64]{}; M.game_ptr = game;
    M.dt_ok = true;
    W<uint64_t>(M.dt_buf, o::DT_ISC, 8);
    W<void*>(M.dt_buf, o::DT_ISCROWS, M.isc_rows);
    M.unit_statlist_ret = M.isc_rows;
    FU monster; monster.kind(K::MONSTER).cls(0).data().bank(0);
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 1);
    g_mp_rows[1].bound_stat[0] = 2;   g_mp_rows[1].bound_stat_formula[0] = 10;
    g_mp_rows[1].bound_stat[1] = 4;   g_mp_rows[1].bound_stat_formula[1] = 10;
    g_mp_rows[1].bound_stat[2] = 8;   g_mp_rows[1].bound_stat_formula[2] = 10;
    g_mp_rows[1].bound_stat[3] = -1;  g_mp_rows[1].bound_stat_formula[3] = 10;
    g_mp_rows[1].bound_stat[4] = 6;   g_mp_rows[1].bound_stat_formula[4] = 10;
    FU owner; owner.kind(K::PLAYER);
    fn(owner.ptr(), monster.ptr());
    CR_CHECK_EQ(M.set_base_calls, 3);
    CR_CHECK_EQ(M.bcast_calls, 3);
    const int32_t expected[3] = {2, 4, 6};
    for (int i = 0; i < 3; ++i) {
        CR_CHECK_EQ(M.bcast_stats[i], expected[i]);
        CR_CHECK_EQ(M.bcast_kinds[i], K::SC_KIND);
        CR_CHECK_EQ(M.bcast_modes[i], K::SC_MODE);
        const uint8_t* row = M.isc_rows + expected[i] * o::ISC_ROW_SIZE;
        CR_CHECK(M.bcast_events[i] == row + o::ISC_IE);
        CR_CHECK(M.bcast_event_funcs[i] == row + o::ISC_IEF);
    }

    for (const char* missing : {"game.field.itemstatcost.item_event",
                                "game.field.itemstatcost.item_event_func"}) {
        ol::cr::Bindings b2;
        ol::cr::ExportTable e2;
        CrCombatCore c2{};
        setup(b2, e2, c2);
        b2.set_fn(missing, nullptr);
        ol_cr_register_combat(e2.get(), b2.get());
        M.set_base_calls = 0;
        M.bcast_calls = 0;
        M.game_ptr = game;
        M.dt_ok = true;
        W<uint64_t>(M.dt_buf, o::DT_ISC, 8);
        W<void*>(M.dt_buf, o::DT_ISCROWS, M.isc_rows);
        M.unit_statlist_ret = M.isc_rows;
        M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 1);
        g_mp_rows[1].bound_stat[0] = 2;   g_mp_rows[1].bound_stat_formula[0] = 10;
        g_mp_rows[1].bound_stat[1] = 4;   g_mp_rows[1].bound_stat_formula[1] = 10;
        g_mp_rows[1].bound_stat[2] = 8;   g_mp_rows[1].bound_stat_formula[2] = 10;
        g_mp_rows[1].bound_stat[3] = -1;  g_mp_rows[1].bound_stat_formula[3] = 10;
        g_mp_rows[1].bound_stat[4] = 6;   g_mp_rows[1].bound_stat_formula[4] = 10;
        fn(owner.ptr(), monster.ptr());
        CR_CHECK_EQ(M.set_base_calls, 3);
        CR_CHECK_EQ(M.bcast_calls, 0);
    }

    {
        ol::cr::Bindings b2;
        ol::cr::ExportTable e2;
        CrCombatCore c2{};
        e2.register_export(1249, "SetWideUnitStat",
                           reinterpret_cast<void(*)(void)>(&mock_wide_set_unit_stat));
        setup(b2, e2, c2);
        b2.set_fn("game.fn.set_unit_base_stat", nullptr);
        ol_cr_register_combat(e2.get(), b2.get());
        M.set_base_calls = 0;
        M.wide_set_calls = 0;
        M.game_ptr = game;
        M.dt_ok = true;
        W<uint64_t>(M.dt_buf, o::DT_ISC, 8);
        W<void*>(M.dt_buf, o::DT_ISCROWS, M.isc_rows);
        M.unit_statlist_ret = M.isc_rows;
        M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 1);
        g_mp_rows[1].bound_stat[0] = 2;   g_mp_rows[1].bound_stat_formula[0] = 10;
        g_mp_rows[1].bound_stat[1] = 4;   g_mp_rows[1].bound_stat_formula[1] = 10;
        g_mp_rows[1].bound_stat[2] = 8;   g_mp_rows[1].bound_stat_formula[2] = 10;
        g_mp_rows[1].bound_stat[3] = -1;  g_mp_rows[1].bound_stat_formula[3] = 10;
        g_mp_rows[1].bound_stat[4] = 6;   g_mp_rows[1].bound_stat_formula[4] = 10;
        fn(owner.ptr(), monster.ptr());
        CR_CHECK_EQ(M.set_base_calls, 0);
        CR_CHECK_EQ(M.wide_set_calls, 3);
    }

    ol_cr_register_combat(G_E->get(), G_B->get());
}

static void test_1083_link_spawn() {
    auto fn = EXP<uint64_t(void*, void**, int64_t, int64_t)>(1083);
    CR_CHECK(fn != nullptr);
    reset_all();

    uint8_t game[64]{};
    W<uint8_t>(game, o::G_BANK, 0);
    W<int32_t>(game, o::G_FRAME, 100);
    M.game_ptr = game;
    M.mr_ok = true;
    W<int32_t>(M.mr_buf, o::MR_LC, 5);
    M.eval_mc_ret = 10;
    M.missile_lifetime_ret = 25;

    FU missile; missile.kind(K::MISSILE).cls(3);
    FU owner; owner.kind(K::PLAYER);
    FU spawned; spawned.kind(K::MISSILE);
    void* spawned_ptr = spawned.ptr();
    uint8_t ctx[32]{};
    W<void*>(ctx, o::LS_M, missile.ptr());
    W<void*>(ctx, o::LS_O, owner.ptr());

    CR_CHECK_EQ(fn(ctx, &spawned_ptr, 0, 0), 1u);
    CR_CHECK_EQ(M.attach_link_calls, 1);
    CR_CHECK(M.attach_link_cb == reinterpret_cast<void*>(&mock_link_cb));
    CR_CHECK(M.attach_link_closure_fn == &g_link_closure_fn);
    CR_CHECK(M.attach_link_closure_game == game);

    {
        ol::cr::Bindings b2;
        ol::cr::ExportTable e2;
        CrCombatCore c2{};
        setup(b2, e2, c2);
        b2.set_fn("game.fn.missile_link_callback", nullptr);
        ol_cr_register_combat(e2.get(), b2.get());
        M.attach_link_calls = 0;
        M.orig_ret = 7;
        M.game_ptr = game;
        M.mr_ok = true;
        W<int32_t>(M.mr_buf, o::MR_LC, 5);
        M.eval_mc_ret = 10;
        M.missile_lifetime_ret = 25;
        CR_CHECK_EQ(fn(ctx, &spawned_ptr, 0, 0), 7u);
        CR_CHECK_EQ(M.attach_link_calls, 0);
    }

    ol_cr_register_combat(G_E->get(), G_B->get());
}

static void test_missile_create_params_abi() {
    auto fn_1077 = EXP<int64_t(void*, void*, int32_t, int32_t)>(1077);
    auto fn_1085 = EXP<int64_t(void*, float)>(1085);
    CR_CHECK(fn_1077 != nullptr);
    CR_CHECK(fn_1085 != nullptr);

    reset_all();
    uint8_t game[64]{};
    W<uint8_t>(game, o::G_BANK, 0);
    W<int32_t>(game, o::G_FRAME, 100);
    M.dt_ok = true;
    W<int32_t>(M.dt_buf, o::DT_SCOUNT, 100);
    M.sk_ok = true;
    W<int32_t>(M.sk_buf, o::SK_STATE, 5);
    W<int32_t>(M.sk_buf, o::SK_SMISS, 77);
    M.ms_ok = true;
    W<int32_t>(M.ms_buf, o::MS_MPL, 0);
    g_mp_rows[0].bindable = 0;
    g_mp_rows[0].formula_slot[1] = -1;
    M.can_target = 1;
    FU caster; caster.kind(K::PLAYER).id(11);
    FU target; target.kind(K::MONSTER).id(22).cls(0).data();
    FU tether; tether.kind(K::MISSILE).id(33).data();
    uint8_t fake_list[64]{};
    M.target_unit = target.ptr();
    M.sl_created = fake_list;
    M.csm_ret = tether.ptr();
    M.unit_x = 123;
    M.unit_y = 456;

    CR_CHECK_EQ(fn_1077(game, caster.ptr(), 42, 12), 1);
    CR_CHECK_EQ(M.csm_calls, 1);
    CR_CHECK(M.csm_game == game);
    CR_CHECK_EQ(R<uint32_t>(M.csm_params, 0x00), static_cast<uint32_t>(K::MC_DEF));
    CR_CHECK(R<void*>(M.csm_params, 0x08) == caster.ptr());
    CR_CHECK(R<void*>(M.csm_params, 0x10) == target.ptr());
    CR_CHECK_EQ(R<int32_t>(M.csm_params, 0x20), 77);
    CR_CHECK_EQ(R<int32_t>(M.csm_params, 0x24), 123);
    CR_CHECK_EQ(R<int32_t>(M.csm_params, 0x28), 456);
    CR_CHECK_EQ(R<int32_t>(M.csm_params, 0x3c), 42);
    CR_CHECK_EQ(R<int32_t>(M.csm_params, 0x40), 12);
    CR_CHECK_EQ(R<uint32_t>(M.csm_params, 0x68), 0u);

    reset_all();
    uint8_t dummy_path[16]{};
    uint8_t dummy_ctx[16]{};
    FU burst_m; burst_m.kind(K::MISSILE).cls(3).data().path(dummy_path).cok(0x12345678u);
    W<int32_t>(burst_m.md, o::MD2_LV, 9);
    W<int32_t>(burst_m.md, o::MD2_SK, 55);
    M.mr_ok = true;
    W<int32_t>(M.mr_buf, o::MR_BM, 88);
    W<int32_t>(M.mr_buf, o::MR_BF, 4);
    W<int32_t>(M.mr_buf, o::MR_TM, -1);
    M.missile_frame_ret = 4;
    M.path_x_val = 210;
    M.path_y_val = 320;
    M.cmc_ret = dummy_ctx;
    fn_1085(burst_m.ptr(), 0.0f);
    CR_CHECK_EQ(M.ccm_calls, 1);
    CR_CHECK_EQ(M.ccm_arg2, 0);
    CR_CHECK_EQ(R<uint32_t>(M.ccm_params, 0x00), static_cast<uint32_t>(K::MC_DEF));
    CR_CHECK(R<void*>(M.ccm_params, 0x08) == dummy_ctx);
    CR_CHECK(R<void*>(M.ccm_params, 0x10) == nullptr);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x20), 88);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x24), 210);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x28), 320);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x3c), 55);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x40), 9);
    CR_CHECK_EQ(R<uint32_t>(M.ccm_params, 0x68), 0x12345678u);

    reset_all();
    uint8_t dummy_room[16]{};
    uint8_t dummy_trail[16]{};
    FU trail_m; trail_m.kind(K::MISSILE).cls(3).data().path(dummy_path).seed(0).cok(0xCAFEBABEu);
    W<int32_t>(trail_m.md, o::MD2_LV, 15);
    W<int32_t>(trail_m.md, o::MD2_SK, 61);
    M.mr_ok = true;
    W<int32_t>(M.mr_buf, o::MR_BM, -1);
    W<int32_t>(M.mr_buf, o::MR_TM, 99);
    W<int32_t>(M.mr_buf, o::MR_TC, 1);
    M.eval_mc_ret = 2;
    M.missile_frame_ret = 4;
    M.path_x_val = 500;
    M.path_y_val = 600;
    M.cmc_ret = dummy_ctx;
    M.room_ptr = dummy_room;
    M.room_collision = 0;
    M.ccm_ret = dummy_trail;
    fn_1085(trail_m.ptr(), 0.0f);
    CR_CHECK_EQ(M.ccm_calls, 1);
    CR_CHECK_EQ(M.ccm_arg2, 0);
    CR_CHECK_EQ(M.cmi_calls, 1);
    CR_CHECK_EQ(R<uint32_t>(M.ccm_params, 0x00), static_cast<uint32_t>(K::MC_TRAIL));
    CR_CHECK(R<void*>(M.ccm_params, 0x08) == dummy_ctx);
    CR_CHECK(R<void*>(M.ccm_params, 0x10) == nullptr);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x20), 99);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x24), 503);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x28), 603);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x3c), 61);
    CR_CHECK_EQ(R<int32_t>(M.ccm_params, 0x40), 15);
    CR_CHECK_EQ(R<uint32_t>(M.ccm_params, 0x68), 0xCAFEBABEu);
}

static void test_widestat_fallbacks_zero_unbound() {
    const auto path = std::filesystem::current_path() / "combat_widestat_record.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));

    ol::cr::Bindings b2;
    ol::cr::ExportTable e2;
    CrCombatCore c2{};
    e2.register_export(1241, "ReadWideListStat",
                       reinterpret_cast<void(*)(void)>(&mock_wide_read_list_stat));
    e2.register_export(1242, "ReadWideUnitBaseStat",
                       reinterpret_cast<void(*)(void)>(&mock_wide_read_unit_base_stat));
    e2.register_export(1243, "ReadWideUnitStat",
                       reinterpret_cast<void(*)(void)>(&mock_wide_read_unit_stat));
    e2.register_export(1246, "SetWideListStat",
                       reinterpret_cast<void(*)(void)>(&mock_wide_set_list_stat));
    e2.register_export(1251, "ClearWideListStats",
                       reinterpret_cast<void(*)(void)>(&mock_wide_clear_list_stats));
    e2.register_export(1254, "AttachWideStatList",
                       reinterpret_cast<void(*)(void)>(&mock_wide_attach_stat_list));
    e2.register_export(1276, "ReadWideUnitAlignment",
                       reinterpret_cast<void(*)(void)>(&mock_wide_read_unit_alignment));
    setup(b2, e2, c2);
    b2.set_fn("game.fn.get_unit_stat", nullptr);
    b2.set_fn("game.fn.get_unit_stat_signed", nullptr);
    b2.set_fn("game.fn.statlist_get_stat", nullptr);
    b2.set_fn("game.fn.statlist_set_stat", nullptr);
    b2.set_fn("game.fn.statlist_attach", nullptr);
    b2.set_fn("game.fn.statlist_refresh", nullptr);
    b2.set_fn("game.fn.unit_is_dying", nullptr);
    ol_cr_register_combat(e2.get(), b2.get());

    // 1074: ReadWideUnitBaseStat (1242) and no set_calc_context lookup.
    auto fn_1074 = e2.find_by_ordinal<int32_t(uint8_t, void*, void*, uint32_t)>(1074);
    FU subj; subj.kind(K::MONSTER).cls(0).data();
    M.stat_values[K::S_LIFE] = 12800;
    M.stat_values[K::S_MAXLIFE] = 25600;
    M.stat_values[K::S_LEVEL] = 33;
    g_script[10] = {ScriptExpr::PARAM, 0, 0, {}, 0};
    g_script[11] = {ScriptExpr::PARAM, 0, 2, {}, 0};
    g_script_n = 32;
    CR_CHECK_EQ(fn_1074(0, subj.ptr(), nullptr, 10), 50);
    CR_CHECK_EQ(fn_1074(0, subj.ptr(), nullptr, 11), 33);
    CR_CHECK_EQ(M.wide_read_unit_base_calls, 3);

    // 1076 & 1090: ReadWideUnitAlignment (1276).
    auto fn_1076 = e2.find_by_ordinal<bool(uint8_t, void*, void*, void*, uint8_t)>(1076);
    auto fn_1090 = e2.find_by_ordinal<bool(void*, void*, void*)>(1090);
    M.dt_ok = true; W<int32_t>(M.dt_buf, o::DT_SCOUNT, 100);
    M.sk_ok = true; W<int32_t>(M.sk_buf, o::SK_STATE, 5);
    W<int32_t>(M.sk_buf, o::SK_SMISS, -1);
    M.ms_ok = true; W<int32_t>(M.ms_buf, o::MS_MPL, 0);
    g_mp_rows[0].bindable = 0;
    g_mp_rows[0].formula_slot[1] = -1;
    M.can_target = 1;
    FU cas; cas.kind(K::PLAYER).id(1);
    FU tgt; tgt.kind(K::MONSTER).id(2).cls(0).data();
    M.dying = false;
    CR_CHECK(fn_1076(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == true);
    CR_CHECK(fn_1090(cas.ptr(), tgt.ptr(), M.sk_buf) == true);
    M.dying = true;
    CR_CHECK(fn_1076(0, cas.ptr(), tgt.ptr(), M.sk_buf, 1) == false);
    CR_CHECK_EQ(M.wide_unit_align_calls, 3);

    // 1077: AttachWideStatList (1254), SetWideListStat (1246), ReadWideListStat (1241).
    auto fn_1077 = e2.find_by_ordinal<int64_t(void*, void*, int32_t, int32_t)>(1077);
    uint8_t game[64]{};
    W<uint8_t>(game, o::G_BANK, 0);
    W<int32_t>(game, o::G_FRAME, 50);
    uint8_t fake_list[64]{};
    M.dying = false;
    M.target_unit = tgt.ptr();
    M.sl_find_state_ret = nullptr;
    M.sl_created = fake_list;
    CR_CHECK_EQ(fn_1077(game, cas.ptr(), 10, 5), 1);
    CR_CHECK_EQ(M.wide_attach_list_calls, 1);
    CR_CHECK_EQ(M.wide_set_list_calls, 3);
    M.sl_find_state_ret = fake_list;
    M.sl_get_stat_map[K::S_BTARGET] = 2;
    M.sl_get_stat_map[K::S_BREFRESH] = 1;
    CR_CHECK_EQ(fn_1077(game, cas.ptr(), 10, 5), 1);
    CR_CHECK_EQ(M.wide_read_list_calls, 4);
    CR_CHECK_EQ(M.wide_set_list_calls, 4);

    // 1091: ReadWideUnitStat (1243), AttachWideStatList (1254), ClearWideListStats (1251), SetWideListStat (1246).
    auto fn_1091 = e2.find_by_ordinal<void(void*, uint32_t, int32_t)>(1091);
    g_ar32 = true;
    FU aura_mon; aura_mon.kind(K::MONSTER).cls(5).data().tflags(K::F_RANKA);
    M.stat_values[K::S_LEVEL] = 30;
    M.aura_seed_val = 1;
    M.base_id_val = 0;
    M.game_ptr = game;
    M.sl_find_flag_ret = nullptr;
    M.sl_created = fake_list;
    fn_1091(aura_mon.ptr(), K::MONUMOD_AE, 1);
    CR_CHECK_EQ(M.wide_read_unit_stat_calls, 1);
    CR_CHECK_EQ(M.wide_attach_list_calls, 2);
    CR_CHECK_EQ(M.wide_set_list_calls, 5);
    M.sl_find_flag_ret = fake_list;
    fn_1091(aura_mon.ptr(), K::MONUMOD_AE, 1);
    CR_CHECK_EQ(M.wide_read_unit_stat_calls, 2);
    CR_CHECK_EQ(M.wide_clear_list_calls, 1);
    CR_CHECK_EQ(M.wide_set_list_calls, 6);

    // 1128: AttachWideStatList (1254), ReadWideListStat (1241), SetWideListStat (1246).
    auto fn_1128 = e2.find_by_ordinal<int32_t(void*, void*, int32_t)>(1128);
    FU boss; boss.kind(K::MONSTER).id(500).cls(7).data();
    FU holder; holder.kind(K::PLAYER).id(9);
    uint8_t dc[32]{}, comp[16]{};
    int32_t comp_dmg = 2560;
    W<void*>(dc, o::DC_G, game);
    W<void*>(dc, o::DC_A, holder.ptr());
    W<void*>(dc, o::DC_D, boss.ptr());
    W<void*>(comp, o::RC_V, &comp_dmg);
    W<uint32_t>(M.ms_buf, o::MS_MSF, static_cast<uint32_t>(K::MSFLAG_PE));
    M.unit_statlist_ret = nullptr;
    M.sl_created = fake_list;
    M.sl_get_stat_map[K::S_THREAT] = 1;
    M.orig_ret = 12;
    CR_CHECK_EQ(fn_1128(dc, comp, 0), 12);
    CR_CHECK_EQ(M.wide_attach_list_calls, 3);
    CR_CHECK_EQ(M.wide_read_list_calls, 5);
    CR_CHECK_EQ(M.wide_set_list_calls, 8);

    // 1129 & 1130: ReadWideListStat (1241) via threat_bonus.
    auto fn_1129 = e2.find_by_ordinal<int64_t(void*, void*, int64_t, int64_t)>(1129);
    auto fn_1130 = e2.find_by_ordinal<int64_t(void*, void*, void*, void*)>(1130);
    W<int32_t>(M.ms_buf, o::MS_TRANGE, 100);
    M.sl_get_stat_map[K::S_THREAT] = 50;
    M.unit_x = 10; M.unit_y = 20;
    uint8_t threat_node[64]{}, unit_lists[64]{};
    W<int32_t>(threat_node, o::SLN_STATE, static_cast<int32_t>(K::STATE_PE_THREAT));
    W<uint32_t>(threat_node, o::SLN_ID, 500);
    W<int32_t>(threat_node, o::SLN_CLS, 7);
    W<void*>(unit_lists, o::UL_FIRST, threat_node);
    M.unit_statlist_ret = unit_lists;
    M.orig_ret = 10;
    CR_CHECK(fn_1129(boss.ptr(), holder.ptr(), 0, 0) > 10);
    CR_CHECK(fn_1130(game, boss.ptr(), holder.ptr(), nullptr) > 10);
    CR_CHECK_EQ(M.wide_read_list_calls, 7);

    ol_cr_record_flush();
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    in.close();
    ol_cr_record_close();
    std::error_code ec;
    std::filesystem::remove(path, ec);

    CR_CHECK(text.find("\t" OL_CR_KIND_UNBOUND "\t") == std::string::npos);

    ol_cr_register_combat(G_E->get(), G_B->get());
}

/* ═══════════════════════════════════════════════════════════════════ */
/* Main                                                               */
/* ═══════════════════════════════════════════════════════════════════ */

int main() {
    init();

    test_1074_all();
    test_1087_all();
    test_1088_all();
    test_1089_all();
    test_1069_all();
    test_1069_byte_flag();
    test_core_unbound();
    test_1027_all();
    test_1092_all();
    test_1095_all();
    test_1131_all();
    test_1130_all();
    test_1132_all();
    test_1127_all();
    test_1128_all();
    test_1096_all();
    test_1093_all();
    test_1076_all();
    test_1090_all();
    test_1091_basic();
    test_1153_all();
    test_1086_owner_flag();
    test_1086_seed_step();
    test_1129_threat_list();
    test_1078_stat_rows();
    test_1083_link_spawn();
    test_missile_create_params_abi();
    test_widestat_fallbacks_zero_unbound();

    std::printf("combat: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
