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
 * <openloader/client/world_view.h> - Open API client v1.1: world
 * projections, line of sight, level facts, the automap and world labels.
 *
 * OL_SERVICE_WORLD_VIEW (1600):
 *   - world <-> screen <-> automap conversion, the cursor's world position,
 *     the hovered unit and the visible world area [WU-10]
 *   - line of sight between points or units [WU-11]
 *   - level exits, preset positions and the map seed [LG-03]
 *   - unit display decisions: name colour and hover lines [TT-07]
 *   - ground item label filters that can hide, and the shared "show items"
 *     vote [IT-11]
 * OL_SERVICE_AUTOMAP (1601):
 *   - reveal a level, markers and labels, header lines [LG-04]
 *   - automap limits sized from data (loader fix) [LG-05]
 *   - explored-map memory for high layers and plugin map layers [LG-06]
 *   - active terror zones and their label providers [LG-07]
 *   - a data-sized waypoint panel (more than nine per act tab) [UI-16]
 *
 * Coordinates: world positions use the units of ol_unit_info.x and .y; screen
 * positions are viewport pixels (presentation.h); automap positions are
 * pixels of the automap's own surface. Threads: UI thread unless a function
 * says ANY. LG-03 reads are ANY (copy-out snapshots of what the client
 * knows). Automap and label callbacks run on the UI thread.
 */

#ifndef OPENLOADER_SDK_CLIENT_WORLD_VIEW_H
#define OPENLOADER_SDK_CLIENT_WORLD_VIEW_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_WORLD_VIEW_VERSION OL_CLIENT_API_VERSION
#define OL_AUTOMAP_VERSION    OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_view_hook);       /* a display hook, label filter or provider */
OL_DEFINE_HANDLE(ol_automap_marker);
OL_DEFINE_HANDLE(ol_automap_layer);

/* ---- Events (1600..1699) ------------------------------------------------- */

#define OL_EVENT_AUTOMAP_STATE    1600u /* ol_event: opened, closed, mode or zoom changed */
#define OL_EVENT_TERROR_ZONES     1601u /* ol_event: the active terror zones changed */
#define OL_EVENT_SHOW_ITEMS       1602u /* ol_event: the show-items state changed */

/* ---- Projections [WU-10] ------------------------------------------------- */

typedef enum ol_view_space {
    OL_SPACE_WORLD = 1,
    OL_SPACE_SCREEN = 2,
    OL_SPACE_AUTOMAP = 3
} ol_view_space_t;

typedef struct ol_view_point {
    int32_t x;
    int32_t y;
} ol_view_point;

typedef struct ol_cursor_info {
    uint32_t structSize;
    uint32_t overUi;         /* 1 when the pointer is over a UI element */
    ol_view_point screen;
    ol_view_point world;     /* where a click would go */
    ol_unit hovered;         /* null when none */
} ol_cursor_info;

typedef struct ol_view_area {
    uint32_t structSize;
    uint32_t areaId;         /* the local player's area */
    ol_view_point worldMin;  /* the world rectangle the screen shows */
    ol_view_point worldMax;
} ol_view_area;

/* ---- Line of sight [WU-11] ----------------------------------------------- */

#define OL_LOS_MISSILE 0x1u /* missile collision rules instead of vision */
#define OL_LOS_WALK    0x2u /* walkable path in a straight line */

/* ---- Level facts [LG-03] ------------------------------------------------- */

typedef enum ol_exit_kind {
    OL_EXIT_EDGE = 1,        /* an open edge to the next area */
    OL_EXIT_DOOR = 2,        /* a stair, cave mouth or other tile exit */
    OL_EXIT_PORTAL = 3,
    OL_EXIT_WAYPOINT = 4
} ol_exit_kind_t;

typedef struct ol_level_exit {
    uint32_t structSize;
    uint32_t kind;           /* OL_EXIT_* */
    uint32_t targetArea;
    uint32_t reserved;
    ol_view_point world;
} ol_level_exit;

typedef struct ol_level_preset {
    uint32_t structSize;
    uint32_t presetType;     /* OL_UNIT_* of the preset unit */
    uint32_t classId;
    uint32_t reserved;
    ol_view_point world;
} ol_level_preset;

/* ---- Unit display [TT-07] ------------------------------------------------ */

typedef struct ol_unit_display_query {
    uint32_t structSize;
    uint32_t unitType;       /* OL_UNIT_* */
    ol_unit unit;
    ol_color defaultColor;   /* the game's name colour */
    uint32_t reserved;
} ol_unit_display_query;

/* HANDLED: *outColor replaces the name colour and lines (one line per
 * '\n') are added under the name. */
typedef uint32_t (OL_CALL *ol_unit_display_fn)(const ol_unit_display_query* query, ol_color* outColor,
                                               const ol_uix_text_sink* lines, void* userData) OL_NOEXCEPT_TYPE;

/* ---- Ground item labels [IT-11] ------------------------------------------ */

typedef struct ol_ground_label {
    uint32_t structSize;
    uint32_t flags;          /* OL_GROUND_LABEL_* */
    ol_color textColor;
    ol_color borderColor;    /* 0 = none */
    ol_color backColor;      /* 0 = the game's */
    uint32_t reserved;
} ol_ground_label;

#define OL_GROUND_LABEL_NO_PICKUP_CLICK 0x1u /* the label is not clickable for pickup */
#define OL_GROUND_LABEL_ALWAYS          0x2u /* shown without the show-items key */

typedef struct ol_ground_label_query {
    uint32_t structSize;
    uint32_t classicMode;    /* 1 in classic graphics */
    ol_unit item;
    ol_ground_label stock;   /* what the game would draw */
} ol_ground_label_query;

/* PASS; CONSUME hides the label (the item stays on the ground);
 * HANDLED: *outLabel (starts as the stock style) and the text in `text`
 * (starts as the stock text) are used. */
typedef uint32_t (OL_CALL *ol_ground_label_fn)(const ol_ground_label_query* query, ol_ground_label* outLabel,
                                               const ol_uix_text_sink* text, void* userData) OL_NOEXCEPT_TYPE;

#define OL_SHOW_ITEMS_VOTE_NONE 0u
#define OL_SHOW_ITEMS_VOTE_ON   1u
#define OL_SHOW_ITEMS_VOTE_OFF  2u /* OFF wins over ON; the user's key still toggles */

/* ---- The world view table ------------------------------------------------ */

typedef struct ol_world_view_api {
    uint32_t structSize;
    uint32_t version; /* OL_WORLD_VIEW_VERSION */

    /* [WU-10] from/to = OL_SPACE_*. OL_ERR_UNAVAILABLE for AUTOMAP while the
     * automap is closed. */
    ol_result (OL_CALL *project)(ol_plugin self, uint32_t from, uint32_t to, ol_view_point in,
                                 ol_view_point* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getCursor)(ol_plugin self, ol_cursor_info* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getVisibleArea)(ol_plugin self, ol_view_area* out) OL_NOEXCEPT_TYPE;

    /* [WU-11] *outVisible = 1 when nothing blocks. */
    ol_result (OL_CALL *lineOfSight)(ol_plugin self, ol_view_point from, ol_view_point to, uint32_t flags,
                                     int32_t* outVisible) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *unitLineOfSight)(ol_plugin self, ol_unit from, ol_unit to, uint32_t flags,
                                         int32_t* outVisible) OL_NOEXCEPT_TYPE;

    /* [LG-03] ANY; areas the client has loaded. Array copy-out. */
    ol_result (OL_CALL *enumExits)(ol_plugin self, uint32_t areaId, ol_level_exit* out, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *enumPresets)(ol_plugin self, uint32_t areaId, ol_level_preset* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY. The map seed of the current game. */
    ol_result (OL_CALL *getMapSeed)(ol_plugin self, uint32_t* outSeed) OL_NOEXCEPT_TYPE;

    /* [TT-07] */
    ol_result (OL_CALL *addUnitDisplayHook)(ol_plugin self, int32_t priority, ol_unit_display_fn callback,
                                            void* userData, ol_view_hook* outHook) OL_NOEXCEPT_TYPE;
    /* [IT-11] */
    ol_result (OL_CALL *addGroundLabelFilter)(ol_plugin self, int32_t priority, ol_ground_label_fn callback,
                                              void* userData, ol_view_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setShowItemsVote)(ol_plugin self, uint32_t vote) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getShowItems)(ol_plugin self, int32_t* outShown) OL_NOEXCEPT_TYPE;
    /* Show items the game hides by its own rules (low quality and the like)
     * while any plugin asks for it. */
    ol_result (OL_CALL *setShowHiddenItems)(ol_plugin self, int32_t show) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_view_hook hook) OL_NOEXCEPT_TYPE;
} ol_world_view_api;

/* ---- Automap [LG-04..LG-07, UI-16] --------------------------------------- */

typedef enum ol_marker_shape {
    OL_MARKER_DOT = 1,
    OL_MARKER_CROSS = 2,
    OL_MARKER_SQUARE = 3,
    OL_MARKER_RING = 4,
    OL_MARKER_ARROW = 5,     /* points at `toward` */
    OL_MARKER_IMAGE = 6,     /* `image` */
    OL_MARKER_TEXT = 7       /* only the label */
} ol_marker_shape_t;

#define OL_MARKER_FLAG_FOLLOW_UNIT  0x1u /* track `unit` instead of `world` */
#define OL_MARKER_FLAG_MINIMAP_ONLY 0x2u
#define OL_MARKER_FLAG_FULL_ONLY    0x4u
#define OL_MARKER_FLAG_FIXED_SIZE   0x8u /* size in screen pixels at every zoom */

typedef struct ol_automap_marker_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_MARKER_FLAG_* */
    uint32_t shape;          /* OL_MARKER_* */
    uint32_t areaId;         /* shown while the automap shows this area */
    ol_view_point world;
    ol_view_point toward;    /* ARROW */
    ol_unit unit;            /* FOLLOW_UNIT */
    ol_image image;          /* IMAGE */
    ol_color color;
    int32_t size;            /* pixels */
    const char* label;       /* NULL = none; text or key */
    ol_automap_layer layer;  /* null = the plugin's default layer */
    float minZoom;           /* hidden below this automap zoom; 0 = always */
    int32_t zOrder;
} ol_automap_marker_desc;

/* Header lines (top-right automap text). Append lines, one per '\n'. */
typedef uint32_t (OL_CALL *ol_automap_header_fn)(uint32_t areaId, const ol_uix_text_sink* lines,
                                                 void* userData) OL_NOEXCEPT_TYPE;
/* A terror zone label for areaId; HANDLED: `label` replaces the stock one. */
typedef uint32_t (OL_CALL *ol_terror_label_fn)(uint32_t areaId, const ol_uix_text_sink* label,
                                               void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_automap_state {
    uint32_t structSize;
    uint32_t open;           /* 1 while shown */
    uint32_t mode;           /* OL_AUTOMAP_MODE_* */
    uint32_t areaId;
    float zoom;
    uint32_t reserved;
    ol_rect clip;            /* viewport pixels the automap draws in */
} ol_automap_state;

#define OL_AUTOMAP_MODE_FULL    1u
#define OL_AUTOMAP_MODE_MINIMAP 2u
#define OL_AUTOMAP_MODE_SIDE    3u

typedef struct ol_automap_limits {
    uint32_t structSize;
    uint32_t levelTypeCapacity;   /* [LG-05] sized from the data tables, never a fixed stock count */
    uint32_t layerCapacity;       /* [LG-06] explored-memory layers in use */
    uint32_t pluginLayersFree;    /* layers still available to plugins */
    uint32_t markerCapacity;      /* per plugin */
    uint32_t reserved;
} ol_automap_limits;

typedef struct ol_automap_layer_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_AUTOMAP_LAYER_* */
    const char* name;        /* unique per session; start with the plugin id */
    const char* label;       /* shown in the automap legend; NULL = hidden from it */
} ol_automap_layer_desc;

#define OL_AUTOMAP_LAYER_EXPLORED_MEMORY 0x1u /* keeps explored-map memory with the character [LG-06] */
#define OL_AUTOMAP_LAYER_USER_TOGGLE     0x2u

typedef struct ol_waypoint_entry {
    uint32_t structSize;
    uint32_t areaId;
    uint32_t act;            /* 0-based */
    uint32_t index;          /* position in the act tab */
    uint32_t known;          /* 1 when the character has it */
    uint32_t reserved;
} ol_waypoint_entry;

typedef struct ol_automap_api {
    uint32_t structSize;
    uint32_t version; /* OL_AUTOMAP_VERSION */

    ol_result (OL_CALL *getState)(ol_plugin self, ol_automap_state* out) OL_NOEXCEPT_TYPE;
    /* ANY. */
    ol_result (OL_CALL *getLimits)(ol_plugin self, ol_automap_limits* out) OL_NOEXCEPT_TYPE;

    /* [LG-04] Reveal what the client knows of the area (client presentation
     * only). */
    ol_result (OL_CALL *revealArea)(ol_plugin self, uint32_t areaId) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addMarker)(ol_plugin self, const ol_automap_marker_desc* desc,
                                   ol_automap_marker* outMarker) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *updateMarker)(ol_plugin self, ol_automap_marker marker,
                                      const ol_automap_marker_desc* desc) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeMarker)(ol_plugin self, ol_automap_marker marker) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addHeaderProvider)(ol_plugin self, int32_t priority, ol_automap_header_fn callback,
                                           void* userData, ol_view_hook* outHook) OL_NOEXCEPT_TYPE;

    /* [LG-06] */
    ol_result (OL_CALL *registerLayer)(ol_plugin self, const ol_automap_layer_desc* desc,
                                       ol_automap_layer* outLayer) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setLayerVisible)(ol_plugin self, ol_automap_layer layer, int32_t visible) OL_NOEXCEPT_TYPE;

    /* [LG-07] ANY. Area ids. Array copy-out. */
    ol_result (OL_CALL *enumTerrorZones)(ol_plugin self, uint32_t* out, uint32_t capacity,
                                         uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addTerrorLabelProvider)(ol_plugin self, int32_t priority, ol_terror_label_fn callback,
                                                void* userData, ol_view_hook* outHook) OL_NOEXCEPT_TYPE;

    /* [UI-16] The waypoint panel as the loader sizes it from data. Array
     * copy-out, act order then index. */
    ol_result (OL_CALL *enumWaypoints)(ol_plugin self, ol_waypoint_entry* out, uint32_t capacity,
                                       uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* Hooks of this table (header, terror labels). */
    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_view_hook hook) OL_NOEXCEPT_TYPE;
} ol_automap_api;

#define OL_AUTOMAP_MARKER_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_automap_marker_desc, zOrder) + sizeof(int32_t)))
#define OL_AUTOMAP_LAYER_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_automap_layer_desc, label) + sizeof(void*)))
#define OL_WORLD_VIEW_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_world_view_api, removeHook) + sizeof(void (*)(void))))
#define OL_AUTOMAP_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_automap_api, removeHook) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_AUTOMAP_MARKER_DESC_V1_SIZE == 80u, "ol_automap_marker_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_AUTOMAP_LAYER_DESC_V1_SIZE == 24u, "ol_automap_layer_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_WORLD_VIEW_API_V1_SIZE == 120u, "ol_world_view_api v1.1 layout changed");
OL_STATIC_ASSERT(OL_AUTOMAP_API_V1_SIZE == 112u, "ol_automap_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_view_point) == 8u, "ol_view_point v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_cursor_info) == 32u, "ol_cursor_info v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_view_area) == 24u, "ol_view_area v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_level_exit) == 24u, "ol_level_exit v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_level_preset) == 24u, "ol_level_preset v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_unit_display_query) == 24u, "ol_unit_display_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ground_label) == 24u, "ol_ground_label v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ground_label_query) == 40u, "ol_ground_label_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_automap_state) == 40u, "ol_automap_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_automap_limits) == 24u, "ol_automap_limits v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_waypoint_entry) == 24u, "ol_waypoint_entry v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_WORLD_VIEW_H */
