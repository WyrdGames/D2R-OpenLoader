/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/host/backend/replication.h> - host backend: replication (optional).
 *
 * The host supplies this backend so the core's declared-facts receiver (net.h
 * type 17) can apply server-authoritative records to the client world: state
 * and cooldown timers, stats, skill costs, hits and deaths. When absent the
 * receiver still validates and counts incoming frames, but no client-world
 * state is updated and OL_EVENT_FACT fires with the DECLARED flag only.
 *
 * Threading: apply* functions are called on the game thread during frame
 * processing. Query functions are ANY.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_REPLICATION_H
#define OPENLOADER_SDK_HOST_BACKEND_REPLICATION_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Apply one state timer (stateId -> end frame; 0 = cleared). */
typedef int32_t (OL_CALL *ol_repl_apply_state_fn)(
    uint32_t unitType, uint32_t unitId,
    uint32_t stateId, uint32_t endFrame,
    void* userData) OL_NOEXCEPT_TYPE;

/* Apply one cooldown timer (skillId -> end frame; 0 = ready). */
typedef int32_t (OL_CALL *ol_repl_apply_cooldown_fn)(
    uint32_t unitType, uint32_t unitId,
    uint32_t skillId, uint32_t endFrame,
    void* userData) OL_NOEXCEPT_TYPE;

/* Apply a declared stat (statId + layer -> value). */
typedef int32_t (OL_CALL *ol_repl_apply_stat_fn)(
    uint32_t unitType, uint32_t unitId,
    uint32_t statId, uint32_t layer, int32_t value,
    void* userData) OL_NOEXCEPT_TYPE;

/* Apply a hit record (target unit, skillId, damage in fixed point). */
typedef int32_t (OL_CALL *ol_repl_apply_hit_fn)(
    uint32_t targetType, uint32_t targetId,
    uint32_t skillId, int32_t damage,
    void* userData) OL_NOEXCEPT_TYPE;

/* Apply a death record (dying unit; killer type + id). */
typedef int32_t (OL_CALL *ol_repl_apply_death_fn)(
    uint32_t unitType, uint32_t unitId,
    uint32_t killerType, uint32_t killerId,
    void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_replication_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_repl_apply_state_fn applyState;       /* NULL = skip */
    ol_repl_apply_cooldown_fn applyCooldown; /* NULL = skip */
    ol_repl_apply_stat_fn applyStat;         /* NULL = skip */
    ol_repl_apply_hit_fn applyHit;           /* NULL = skip */
    ol_repl_apply_death_fn applyDeath;       /* NULL = skip */
} ol_replication_backend;

#define OL_REPLICATION_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_replication_backend, applyDeath) + sizeof(ol_repl_apply_death_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_REPLICATION_BACKEND_V1_SIZE == 48u, "ol_replication_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_REPLICATION_H */
