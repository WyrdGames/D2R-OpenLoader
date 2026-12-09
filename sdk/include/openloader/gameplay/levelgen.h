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
 * <openloader/gameplay/levelgen.h> - Level generation (area 10)
 * [LG-01..02, LG-08].
 *
 * Level seed and layout queries, and server-side automap marker
 * registration.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_LEVELGEN_H
#define OPENLOADER_SDK_GAMEPLAY_LEVELGEN_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_LEVELGEN_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_LEVELGEN (OL_SERVICE_GAMEPLAY + 10u) /* 510 */

/* ---- Event ids (area 10 base = 2560) ------------------------------------- */

#define OL_GAMEPLAY_EV_LEVEL_CREATED 2560u /* notify [LG-01] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_AUTOMAP_MARKER 2560u /* [LG-08] */

/* ---- Events -------------------------------------------------------------- */

typedef struct ol_ev_level_created {
    ol_gameplay_event header;
    uint32_t areaId;
    uint32_t seed;
    uint32_t width;
    uint32_t height;
} ol_ev_level_created;

/* ---- Views --------------------------------------------------------------- */

typedef struct ol_level_info {
    uint32_t structSize;
    uint32_t areaId;
    uint32_t seed;
    uint32_t width;
    uint32_t height;
    uint32_t offsetX;
    uint32_t offsetY;
    uint32_t reserved;
} ol_level_info;

/* ---- Automap marker action ----------------------------------------------- */

#define OL_MARKER_WAYPOINT  0u
#define OL_MARKER_SHRINE    1u
#define OL_MARKER_EXIT      2u
#define OL_MARKER_CUSTOM    3u

typedef struct ol_act_automap_marker {
    uint32_t structSize;
    uint32_t actionId; /* OL_GAMEPLAY_ACT_AUTOMAP_MARKER */
    uint32_t areaId;
    int32_t x;
    int32_t y;
    uint32_t kind;     /* OL_MARKER_* */
    uint32_t reserved[2];
} ol_act_automap_marker;

/* ---- The levelgen table -------------------------------------------------- */

typedef struct ol_levelgen_api {
    uint32_t structSize;
    uint32_t version; /* OL_LEVELGEN_VERSION */

    /* The game's thread. [LG-01] */
    ol_result (OL_CALL *getLevelSeed)(ol_plugin self, ol_game game,
                                      uint32_t areaId,
                                      uint32_t* outSeed) OL_NOEXCEPT_TYPE;

    /* The game's thread. [LG-02] */
    ol_result (OL_CALL *getLevelInfo)(ol_plugin self, ol_game game,
                                      uint32_t areaId,
                                      ol_level_info* out) OL_NOEXCEPT_TYPE;
} ol_levelgen_api;

#define OL_LEVELGEN_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_levelgen_api, getLevelInfo) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_level_created) == 40u, "ol_ev_level_created");
OL_STATIC_ASSERT(sizeof(ol_level_info) == 32u, "ol_level_info");
OL_STATIC_ASSERT(sizeof(ol_act_automap_marker) == 32u, "ol_act_automap_marker");
OL_STATIC_ASSERT(OL_LEVELGEN_API_V1_SIZE == 24u, "ol_levelgen_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_LEVELGEN_H */
