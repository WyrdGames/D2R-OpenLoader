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
 * <openloader/host/backend/lifecycle.h> - host backend: lifecycle (optional).
 *
 * The host supplies this backend to give the core access to process-mode
 * queries (single-player, LAN, online), the current session state (frame
 * counter, difficulty, act, area, town flag, hardcore flag) and game-thread
 * task posting. When absent the core reports all session queries as
 * unavailable and plugins see OL_ERR_UNSUPPORTED for session-dependent calls.
 *
 * Threading: query functions are ANY (called from any thread, concurrently).
 * postToGameThread follows the same contract as ol_post_game_thread_fn in
 * attach.h: the host never runs the task inside the call.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_LIFECYCLE_H
#define OPENLOADER_SDK_HOST_BACKEND_LIFECYCLE_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_PROCESS_MODE_SINGLEPLAYER 0u
#define OL_PROCESS_MODE_LAN          1u
#define OL_PROCESS_MODE_ONLINE       2u

/* Return the current process mode (OL_PROCESS_MODE_*). Called from any
 * thread. OL_ERR_UNAVAILABLE when the mode is not yet known. */
typedef int32_t (OL_CALL *ol_lifecycle_get_process_mode_fn)(
    void* userData, uint32_t* outMode) OL_NOEXCEPT_TYPE;

typedef struct ol_session_state {
    uint32_t structSize;
    uint32_t frame;       /* the current game frame counter */
    uint32_t difficulty;  /* OL_DIFFICULTY_* from gameplay.h */
    uint32_t act;         /* 0..4 */
    uint32_t areaId;
    uint32_t flags;       /* bit 0: inTown; bit 1: hardcore */
    uint32_t reserved;
    uint32_t pad;
} ol_session_state;

/* ol_session_state.flags. Not client_world.h's OL_SESSION_* flags (other values). */
#define OL_SESSION_STATE_IN_TOWN  0x1u
#define OL_SESSION_STATE_HARDCORE 0x2u

#define OL_SESSION_STATE_V1_SIZE \
    ((uint32_t)(offsetof(ol_session_state, pad) + sizeof(uint32_t)))

/* Fill *out with the current session state. OL_ERR_UNAVAILABLE when no game
 * session is active. Called from any thread. */
typedef int32_t (OL_CALL *ol_lifecycle_get_session_fn)(
    void* userData, ol_session_state* out) OL_NOEXCEPT_TYPE;

typedef struct ol_lifecycle_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_lifecycle_get_process_mode_fn getProcessMode; /* NULL = unavailable */
    ol_lifecycle_get_session_fn getSession;           /* NULL = unavailable */
} ol_lifecycle_backend;

#define OL_LIFECYCLE_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_lifecycle_backend, getSession) + sizeof(ol_lifecycle_get_session_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_SESSION_STATE_V1_SIZE == 32u, "ol_session_state v1 layout changed");
OL_STATIC_ASSERT(OL_LIFECYCLE_BACKEND_V1_SIZE == 24u, "ol_lifecycle_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_LIFECYCLE_H */
