/*
 * widestats_effects.cpp — §6: Effects (9 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include <cstdint>
#include <cstring>

using namespace ws;

static constexpr uint32_t kEffectCallbackMaxIndex = 0x28;

static int32_t add_effect(void* u, uint8_t type, uint64_t ownerParam, int32_t a,
                          int32_t b, void* callback, int32_t kind, uint64_t key,
                          const ParamBlock& pb) {
    if (!u || !callback) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    auto* rec = static_cast<EffectRecord*>(g_ws.fn_Allocate(sizeof(EffectRecord)));
    if (!rec) return 0;
    std::memset(rec, 0, sizeof(*rec));
    rec->type = type;
    rec->state = 0;
    rec->kind = kind;
    rec->ownerKey = key;
    rec->ownerParam = ownerParam;
    rec->a = a;
    rec->b = b;
    rec->paramBlock = pb;
    rec->callback = callback;

    EffectRecord*& head = sl_effects(list);
    rec->next = head;
    rec->prev = nullptr;
    if (head) head->prev = rec;
    head = rec;
    return 1;
}

/* 1303 */ static int32_t RegisterWideEffect(void* /*ctx*/, void* u, uint8_t type,
                                            uint64_t ownerParam, int32_t a,
                                            int32_t b, void* owner, int32_t kind,
                                            uint64_t key, void* srcUnit) {
    return add_effect(u, type, ownerParam, a, b, owner, kind, key,
                      source_param_block(srcUnit));
}

/* 1304 */ static void UnregisterWideEffects(void* /*ctx*/, void* u, int32_t kind,
                                            uint64_t key) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list) return;
    EffectRecord* cur = sl_effects(list);
    while (cur) {
        EffectRecord* nxt = cur->next;
        if (cur->kind == kind && cur->ownerKey == key) {
            if (cur->state & EFFECT_DISPATCHING) {
                cur->state |= EFFECT_PENDING_DELETE;
            } else {
                if (cur->prev) cur->prev->next = cur->next;
                else sl_effects(list) = cur->next;
                if (cur->next) cur->next->prev = cur->prev;
                g_ws.fn_Free(cur);
            }
        }
        cur = nxt;
    }
}

/* 1305 */ static int32_t HasWideEffect(void* /*ctx*/, void* u, int32_t kind,
                                       uint64_t key, uint64_t ownerParam) {
    if (!u) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    for (auto* r = sl_effects(list); r; r = r->next)
        if (!(r->state & EFFECT_PENDING_DELETE) &&
            r->kind == kind && r->ownerKey == key && r->ownerParam == ownerParam)
            return 1;
    return 0;
}

/* 1306 */ static void FreeWideEffects(void* /*ctx*/, void* u) {
    if (!u) return;
    void* list = unit_statList(u);
    if (!list) return;
    EffectRecord* cur = sl_effects(list);
    while (cur) {
        if (cur->state & EFFECT_DISPATCHING) return;
        cur = cur->next;
    }
    cur = sl_effects(list);
    while (cur) {
        EffectRecord* nxt = cur->next;
        g_ws.fn_Free(cur);
        cur = nxt;
    }
    sl_effects(list) = nullptr;
}

using EffectCallback = int32_t (*)(void* game, int32_t event, void* unit, int64_t arg4, void* arg5,
                                   uint64_t ownerParam, int32_t a, int32_t b, ParamBlock* params);

// Slot 1 of the game's hook object: it takes every callback argument by pointer, and the callback last.
using EffectHookInvoke = int32_t (*)(void* self, void** game, int32_t* event, void** unit, int64_t* arg4,
                                     void** arg5, uint64_t* ownerParam, int32_t* a, int32_t* b,
                                     ParamBlock* params, EffectCallback* callback);

// With bit 0 set the holder is a tagged pointer (no pointer: no hook), otherwise it is the hook object.
static void* effect_hook_object(void* holder) {
    if (!holder) return nullptr;
    const uintptr_t word = *static_cast<const uintptr_t*>(holder);
    return (word & 1) ? reinterpret_cast<void*>(word & ~uintptr_t{1}) : holder;
}

// Marks a record busy for one call. Releasing it in the destructor also covers a call that throws.
class DispatchGuard {
public:
    DispatchGuard(void* list, EffectRecord* rec) : list_(list), rec_(rec) { rec_->state |= EFFECT_DISPATCHING; }
    ~DispatchGuard() {
        rec_->state &= ~EFFECT_DISPATCHING;
        if (!(rec_->state & EFFECT_PENDING_DELETE) && rec_->kind != 0) return;
        if (rec_->prev) rec_->prev->next = rec_->next;
        else sl_effects(list_) = rec_->next;
        if (rec_->next) rec_->next->prev = rec_->prev;
        g_ws.fn_Free(rec_);
    }
    DispatchGuard(const DispatchGuard&) = delete;
    DispatchGuard& operator=(const DispatchGuard&) = delete;

private:
    void* list_;
    EffectRecord* rec_;
};

/* 1307 */ static int32_t DispatchWideEffects(void* game, int32_t event, void* u,
                                             int64_t arg4, void* arg5, void* hookHolder) {
    if (!u) return 0;
    void* list = unit_statList(u);
    if (!list) return 0;
    int32_t result = 0;

    EffectRecord* cur = sl_effects(list);
    while (cur) {
        if (static_cast<int32_t>(cur->type) != event || (cur->state & EFFECT_DISPATCHING)) {
            cur = cur->next;
            continue;
        }
        const DispatchGuard busy(list, cur);
        auto callback = reinterpret_cast<EffectCallback>(cur->callback);
        uint64_t ownerParam = cur->ownerParam;
        int32_t a = cur->a;
        int32_t b = cur->b;
        ParamBlock params = cur->paramBlock;
        if (void* hook = effect_hook_object(hookHolder)) {
            void* hookGame = game;
            int32_t hookEvent = event;
            void* hookUnit = u;
            int64_t hookArg4 = arg4;
            void* hookArg5 = arg5;
            auto invoke = (*static_cast<EffectHookInvoke**>(hook))[1];
            result = invoke(hook, &hookGame, &hookEvent, &hookUnit, &hookArg4, &hookArg5,
                            &ownerParam, &a, &b, &params, &callback);
        } else {
            result = callback(game, event, u, arg4, arg5, ownerParam, a, b, &params);
        }
        // Read after the call: the callback may have unregistered the following record.
        // The guard releases this one after the read.
        cur = cur->next;
    }
    return result;
}

/* 1308 */ static int32_t RegisterWideSkillEffect(void* ctx, void* u, int32_t type,
                                                  uint64_t ownerParam, int32_t a,
                                                  int32_t b, int32_t cbIndex,
                                                  int32_t kind, uint64_t key,
                                                  void* srcUnit) {
    if (static_cast<uint32_t>(cbIndex) > kEffectCallbackMaxIndex) return 0;
    void* cb = g_ws.fn_EffectCallback(cbIndex);
    if (!cb) return 0;
    ParamBlock pb = source_param_block(srcUnit);
    if (type == g_ws.c_EffectTypeImmediate) {
        auto fn = reinterpret_cast<int32_t(*)(void*, int32_t, void*, void*, uint64_t,
                                              uint64_t, int32_t, int32_t, ParamBlock*)>(cb);
        return fn(ctx, type, u, srcUnit, 0, ownerParam, a, b, &pb);
    }
    return add_effect(u, static_cast<uint8_t>(type), ownerParam, a, b, cb, kind, key, pb);
}

/* 1309 */ static uint64_t InvokeWideMirroredBladesEffect(
    void* g, void** pUnit, int32_t* pSkillId, void** pAttacker,
    void** pDefender, uint64_t* pStatKey, uint64_t* pExtra,
    int32_t* pMode, int32_t* pArg, uint64_t flags,
    void** pCb) {
    if (!pCb || !*pCb) return 0;
    auto cb = reinterpret_cast<uint64_t(*)(void*, void*, int32_t, void*, void*,
                                           uint64_t, uint64_t, int32_t, int32_t,
                                           uint64_t)>(*pCb);
    if (!g) return 0;
    return cb(g, *pUnit, *pSkillId, *pAttacker, *pDefender,
              *pStatKey, *pExtra, *pMode, *pArg, flags);
}

/* 1310 */ static uint64_t ApplyWideMirroredBladesEffect(
    void* g, void* unit, int32_t skillId, void* attacker, void* defender,
    uint64_t statKey, uint64_t extra, int32_t mode, int32_t arg,
    uint64_t flags, void* cb) {
    if (!g || !cb) return 0;
    auto fn = reinterpret_cast<uint64_t(*)(void*, void*, int32_t, void*, void*,
                                           uint64_t, uint64_t, int32_t, int32_t,
                                           uint64_t)>(cb);
    return fn(g, unit, skillId, attacker, defender, statKey, extra, mode, arg, flags);
}

/* 1311 */ static int64_t ApplyWideTimedStatEffect(void* e) {
    if (!e) return 0;
    void* eUnit = fld<void*>(e, g_ws.f_tse_unit);
    void* eSrc = fld<void*>(e, g_ws.f_tse_source);
    if (!eUnit || !eSrc) return 0;
    void* game = g_ws.fn_UnitGame(eSrc);
    if (!game) return 0;

    int32_t stateId = fld<int32_t>(e, g_ws.f_tse_stateId);
    int32_t level = fld<int32_t>(e, g_ws.f_tse_level);
    int32_t duration = fld<int32_t>(e, g_ws.f_tse_duration);
    int32_t frame = fld<int32_t>(game, g_ws.f_game_frame);
    uint8_t dc = fld<uint8_t>(game, g_ws.f_game_dataCtx);

    void* stateRow = g_ws.fn_StatesRow(dc, stateId);
    if (!stateRow) return 0;

    bool useAlt = g_ws.fn_StateUsesAltList(dc, stateId) != 0;
    void* existing = useAlt ? g_ws.fn_FindStateListAlt(eUnit, stateId)
                            : g_ws.fn_FindStateList(eUnit, stateId);

    if (existing && sl_stateId(existing) == stateId) {
        int32_t existingLevel = fld<int32_t>(existing, g_ws.f_sl_level);
        if (level == existingLevel) {
            if (duration != 0) {
                int32_t expiry = duration + frame;
                g_ws.fn_SetStatListExpiry(existing, expiry);
                g_ws.fn_NotifyTimedStatExpiry(game, eUnit, stateId);
            }
            return reinterpret_cast<int64_t>(existing);
        }
        if (level > existingLevel) {
            detach_list(dc, existing);
            g_ws.fn_FreeStatList(dc, existing);
        } else {
            return 0;
        }
    }

    int32_t expiry = duration + frame;
    void* newList = g_ws.fn_CreateStatList(g_ws.c_StatListCreateTimed, expiry,
                                           unit_type(eUnit), unit_id(eUnit));
    if (!newList) return 0;

    fld<int32_t>(newList, g_ws.f_sl_stateId) = stateId;
    fld<int32_t>(newList, g_ws.f_sl_level) = level;
    fld<void*>(newList, g_ws.f_sl_expireCb) = reinterpret_cast<void*>(
        cfld<intptr_t>(stateRow, g_ws.f_statesrow_onStartCb));
    fld<void*>(newList, g_ws.f_sl_removeCb) = reinterpret_cast<void*>(
        cfld<intptr_t>(stateRow, g_ws.f_statesrow_onEndCb));

    int32_t statCount = fld<int32_t>(e, g_ws.f_tse_statCount);
    const int32_t* stats = cfld_ptr<int32_t>(e, g_ws.f_tse_stats);
    if (!stats) statCount = 0;
    for (int32_t i = 0; i < statCount; ++i) {
        int32_t sid = stats[i * 2];
        int32_t sv = stats[i * 2 + 1];
        list_set(dc, newList, static_cast<uint32_t>(sid), 0, sv, nullptr);
    }

    attach_list(newList, unit_statList(eUnit), eUnit, true, dc);
    g_ws.fn_SetUnitState(eUnit, stateId, 1);
    g_ws.fn_NotifyTimedStatExpiry(game, eUnit, stateId);

    return reinterpret_cast<int64_t>(newList);
}

void ws_register_effects(ol_cr_export_table_t* t) {
    struct E { uint32_t ord; const char* name; void(*fn)(void); };
    static const E tbl[] = {
        {1303, "RegisterWideEffect", reinterpret_cast<void(*)(void)>(RegisterWideEffect)},
        {1304, "UnregisterWideEffects", reinterpret_cast<void(*)(void)>(UnregisterWideEffects)},
        {1305, "HasWideEffect", reinterpret_cast<void(*)(void)>(HasWideEffect)},
        {1306, "FreeWideEffects", reinterpret_cast<void(*)(void)>(FreeWideEffects)},
        {1307, "DispatchWideEffects", reinterpret_cast<void(*)(void)>(DispatchWideEffects)},
        {1308, "RegisterWideSkillEffect", reinterpret_cast<void(*)(void)>(RegisterWideSkillEffect)},
        {1309, "InvokeWideMirroredBladesEffect", reinterpret_cast<void(*)(void)>(InvokeWideMirroredBladesEffect)},
        {1310, "ApplyWideMirroredBladesEffect", reinterpret_cast<void(*)(void)>(ApplyWideMirroredBladesEffect)},
        {1311, "ApplyWideTimedStatEffect", reinterpret_cast<void(*)(void)>(ApplyWideTimedStatEffect)},
    };
    for (auto& e : tbl) ol_cr_export_table_register(t, e.ord, e.name, e.fn);
}
