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
 * <openloader/host/backend/world_view.h> - host backend: projections, line
 * of sight, level facts, the automap and world labels (client v1.1,
 * optional).
 *
 * Serves <openloader/client/world_view.h> (OL_SERVICE_WORLD_VIEW,
 * OL_SERVICE_AUTOMAP). The host projects, traces and draws; the core keeps
 * plugin markers, layers, hooks and votes and calls the host with merged
 * results. Label and display decisions arrive through
 * ol_world_view_core_hooks. Units are (type, id) pairs; images are host
 * image ids. Automap reveal is client presentation of what the client
 * already knows.
 *
 * Threading: UI thread; bindCore on the attach thread; enumExits,
 * enumPresets, getMapSeed, getLimits and enumTerrorZones ANY. Not a
 * plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_WORLD_VIEW_H
#define OPENLOADER_SDK_HOST_BACKEND_WORLD_VIEW_H

#include <openloader/client/world_view.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_WORLD_VIEW_BACKEND_VERSION OL_CLIENT_API_VERSION

typedef struct ol_world_view_be_cursor {
    uint32_t structSize;
    uint32_t overUi;
    ol_view_point screen;
    ol_view_point world;
    ol_unit_ref hovered;     /* {0, 0} = none */
} ol_world_view_be_cursor;

typedef struct ol_world_view_be_marker {
    uint32_t structSize;
    uint32_t flags;          /* OL_MARKER_FLAG_* */
    uint32_t shape;
    uint32_t areaId;
    ol_view_point world;
    ol_view_point toward;
    ol_unit_ref unit;
    uint64_t imageId;
    uint64_t layerId;        /* the host id registerLayer returned; 0 = default */
    ol_color color;
    int32_t size;
    const char* label;       /* resolved text; NULL = none */
    float minZoom;
    int32_t zOrder;
} ol_world_view_be_marker;

typedef struct ol_world_view_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* [TT-07] ioColor holds the game's colour; lines collects extra lines. */
    uint32_t (OL_CALL *unitDisplay)(ol_unit_ref unit, ol_color* ioColor, const ol_uix_text_sink* lines,
                                    void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IT-11] ioLabel and text hold the stock label; CONSUME hides it. */
    uint32_t (OL_CALL *groundLabel)(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel,
                                    const ol_uix_text_sink* text, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [LG-04] Append header lines for areaId. */
    void (OL_CALL *automapHeader)(uint32_t areaId, const ol_uix_text_sink* lines, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [LG-07] HANDLED: label replaces the stock terror label. */
    uint32_t (OL_CALL *terrorLabel)(uint32_t areaId, const ol_uix_text_sink* label, void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *automapChanged)(void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *terrorZonesChanged)(void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *showItemsChanged)(int32_t shown, void* coreContext) OL_NOEXCEPT_TYPE;
} ol_world_view_core_hooks;

typedef struct ol_world_view_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_world_view_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    /* Which decision points to call (bit 0 unitDisplay, 1 groundLabel,
     * 2 automapHeader, 3 terrorLabel). */
    int32_t (OL_CALL *setActiveHooks)(uint32_t hookMask, void* userData) OL_NOEXCEPT_TYPE;

    /* [WU-10] */
    int32_t (OL_CALL *project)(uint32_t from, uint32_t to, ol_view_point in, ol_view_point* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getCursor)(ol_world_view_be_cursor* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getVisibleArea)(ol_view_area* out, void* userData) OL_NOEXCEPT_TYPE;
    /* [WU-11] */
    int32_t (OL_CALL *lineOfSight)(ol_view_point from, ol_view_point to, uint32_t flags, int32_t* outVisible,
                                   void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *unitLineOfSight)(ol_unit_ref from, ol_unit_ref to, uint32_t flags, int32_t* outVisible,
                                       void* userData) OL_NOEXCEPT_TYPE;
    /* [LG-03] */
    int32_t (OL_CALL *enumExits)(uint32_t areaId, ol_level_exit* out, uint32_t capacity, uint32_t* outCount,
                                 void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *enumPresets)(uint32_t areaId, ol_level_preset* out, uint32_t capacity, uint32_t* outCount,
                                   void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getMapSeed)(uint32_t* outSeed, void* userData) OL_NOEXCEPT_TYPE;
    /* [IT-11] The merged vote (OL_SHOW_ITEMS_VOTE_*) and the hidden-items
     * request (1 while any plugin asks). */
    int32_t (OL_CALL *setShowItems)(uint32_t vote, int32_t showHidden, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getShowItems)(int32_t* outShown, void* userData) OL_NOEXCEPT_TYPE;

    /* [LG-04..LG-07, UI-16] */
    int32_t (OL_CALL *getAutomapState)(ol_automap_state* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getLimits)(ol_automap_limits* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *revealArea)(uint32_t areaId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *addMarker)(const ol_world_view_be_marker* desc, uint64_t* outMarker, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *updateMarker)(uint64_t marker, const ol_world_view_be_marker* desc, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *removeMarker)(uint64_t marker, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *registerLayer)(const ol_automap_layer_desc* desc, uint64_t* outLayer, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setLayerVisible)(uint64_t layer, int32_t visible, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *enumTerrorZones)(uint32_t* out, uint32_t capacity, uint32_t* outCount, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *enumWaypoints)(ol_waypoint_entry* out, uint32_t capacity, uint32_t* outCount,
                                     void* userData) OL_NOEXCEPT_TYPE;
} ol_world_view_backend;

#define OL_WORLD_VIEW_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_world_view_core_hooks, showItemsChanged) + sizeof(void (*)(void))))
#define OL_WORLD_VIEW_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_world_view_backend, enumWaypoints) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_WORLD_VIEW_CORE_HOOKS_V1_SIZE == 64u, "ol_world_view_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_WORLD_VIEW_BACKEND_V1_SIZE == 184u, "ol_world_view_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_world_view_be_cursor) == 32u, "ol_world_view_be_cursor v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_world_view_be_marker) == 80u, "ol_world_view_be_marker v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_WORLD_VIEW_H */
