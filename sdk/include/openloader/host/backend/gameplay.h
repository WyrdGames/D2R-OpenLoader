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
 * <openloader/host/backend/gameplay.h> - Gameplay backend sub-interface
 *
 * One table that server_ref, d2rgs and any host's gameplay backend supply.
 * The core queries the host for this table when OL_CAP_GAMEPLAY is set;
 * every gameplay API table function (stats, combat, items, etc.) dispatches
 * through it. A host that sets OL_CAP_GAMEPLAY supplies exactly one
 * ol_gameplay_backend.
 *
 * The backend is not a plugin-facing header. It is included by the core
 * and by gameplay-backend implementations (server_ref, d2rgs bridge, the
 * private in-process backend). Plugins use the gameplay area headers.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_GAMEPLAY_H
#define OPENLOADER_SDK_HOST_BACKEND_GAMEPLAY_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_GAMEPLAY_BACKEND_VERSION OL_MAKE_VERSION(1, 0)

typedef struct ol_gameplay_backend {
    uint32_t structSize;
    uint32_t version; /* OL_GAMEPLAY_BACKEND_VERSION */
    void* userData;

    /* ---- lifecycle ------------------------------------------------------ */

    ol_result (OL_CALL *onGameCreate)(void* userData, ol_game game,
                                      const ol_ev_game_create* info) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *onGameDestroy)(void* userData, ol_game game,
                                       uint32_t reason) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *onGameFrame)(void* userData, ol_game game,
                                     uint32_t frame) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *onClientJoin)(void* userData, ol_game game,
                                      const ol_ev_client_join* info) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *onClientLeave)(void* userData, ol_game game,
                                       uint32_t playerId,
                                       uint32_t reason) OL_NOEXCEPT_TYPE;

    /* ---- dispatch ------------------------------------------------------- */

    ol_result (OL_CALL *dispatchEvent)(void* userData, ol_game game,
                                       uint32_t eventId,
                                       const ol_gameplay_event* payload,
                                       void* out) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *submitAction)(void* userData, ol_game game,
                                      uint32_t actionId,
                                      const void* request) OL_NOEXCEPT_TYPE;

    /* ---- queries -------------------------------------------------------- */

    ol_result (OL_CALL *getGameInfo)(void* userData, ol_game game,
                                     ol_game_info* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *enumPlayers)(void* userData, ol_game game,
                                     uint32_t* outPlayerIds, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getPlayer)(void* userData, ol_game game,
                                   uint32_t playerId,
                                   ol_player_view* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getRelation)(void* userData, ol_game game,
                                     uint32_t fromPlayer, uint32_t toPlayer,
                                     uint32_t* outFlags) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *nextRandom)(void* userData, ol_game game,
                                    uint32_t pluginSeed,
                                    uint32_t* outValue) OL_NOEXCEPT_TYPE;

    /* ---- capabilities --------------------------------------------------- */

    uint32_t areaCount;      /* how many area headers this backend supports */
    const uint32_t* areaIds; /* OL_SERVICE_STATS..OL_SERVICE_SAVES that it handles */
} ol_gameplay_backend;

#define OL_GAMEPLAY_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_gameplay_backend, areaIds) + sizeof(const uint32_t*)))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_GAMEPLAY_BACKEND_V1_SIZE == 128u, "ol_gameplay_backend");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_GAMEPLAY_H */
