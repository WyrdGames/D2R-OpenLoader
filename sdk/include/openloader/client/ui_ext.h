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
 * <openloader/client/ui_ext.h> - Open API client v1.1: extended UI framework.
 *
 * OL_SERVICE_UI_EXT (1000). Additive to <openloader/presentation.h>: every
 * handle, rect, colour, panel, widget, overlay and image here is the v1 one.
 *   - child layouts on more stock panels [UI-01]
 *   - load-time layout patches with rollback, applied in priority order [UI-03]
 *   - more widget setters: opacity, scale, sprite frame, tabs, hit-test of
 *     every widget under a point, widget kind [UI-04]
 *   - overlay textures with source regions and live pixel updates [UI-06]
 *   - more shapes and text styles (ol_uix_draw_api) [UI-07]
 *   - more overlay layers, cross-plugin order and user visibility [UI-08]
 *   - declared plugin settings pages in the game's options menu [UI-09]
 *   - documented per-plugin limits; panels are not capped at 64 [UI-10]
 *   - suppressing the game's hover highlight under plugin panels [UI-11]
 *   - non-consuming widget event listeners [UI-15]
 *   - hover-text providers for stock widgets [TT-06]
 *
 * It also defines the two types every client v1.1 header shares:
 * ol_uix_text_sink (caller-unbounded text out [TT-05]) and the decision
 * codes OL_DECIDE_*.
 *
 * Thread rule: UI thread (OL_THREAD_UI) unless a function says ANY.
 * Callbacks run on the UI thread. Once a plugin's unload started, none of its
 * callbacks runs and its register and attach calls answer
 * OL_ERR_STALE_HANDLE. A host without the UI-ext backend answers
 * queryService with OL_ERR_UNSUPPORTED (capability OL_CAP_UI_EXT clear).
 * Nothing here is an engine pointer; ids are numbers, objects are handles.
 * Design notes: docs/design/client-v1.1.md.
 */

#ifndef OPENLOADER_SDK_CLIENT_UI_EXT_H
#define OPENLOADER_SDK_CLIENT_UI_EXT_H

#include <openloader/api.h>
#include <openloader/presentation.h>
#include <openloader/client_world.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Client v1.1: versions, service ids, capability bits ----------------- */

/* Every client v1.1 table reports version 1.1. A v1.0 core does not know
 * the service ids below and answers queryService with OL_ERR_NOT_FOUND; a
 * plugin uses them optionally and keeps ol_plugin_manifest.apiVersion at
 * OL_API_VERSION. Ids 1000..1699 and events in the same hundreds belong to
 * client v1.1; 600..899 stay free. */
#define OL_CLIENT_API_VERSION OL_MAKE_VERSION(1, 1)

#define OL_SERVICE_UI_EXT     1000u /* <openloader/client/ui_ext.h> */
#define OL_SERVICE_STASH_UI   1100u /* <openloader/client/stash_ui.h> */
#define OL_SERVICE_STRINGS_UI 1200u /* <openloader/client/strings_ui.h> */
#define OL_SERVICE_CHAT       1300u /* <openloader/client/chat.h> */
#define OL_SERVICE_WEBSOCKET  1301u /* <openloader/client/chat.h> */
#define OL_SERVICE_RENDER     1400u /* <openloader/client/render_audio.h> */
#define OL_SERVICE_AUDIO      1401u /* <openloader/client/render_audio.h> */
#define OL_SERVICE_CONTROLLER 1500u /* <openloader/client/controller.h> */
#define OL_SERVICE_WORLD_VIEW 1600u /* <openloader/client/world_view.h> */
#define OL_SERVICE_AUTOMAP    1601u /* <openloader/client/world_view.h> */

/* Capability bits 20..29 (api.h reserves 20..47 for later Open API areas). */
#define OL_CAP_UI_EXT     (UINT64_C(1) << 20)
#define OL_CAP_STASH_UI   (UINT64_C(1) << 21)
#define OL_CAP_STRINGS_UI (UINT64_C(1) << 22)
#define OL_CAP_CHAT       (UINT64_C(1) << 23)
#define OL_CAP_WEBSOCKET  (UINT64_C(1) << 24)
#define OL_CAP_RENDER     (UINT64_C(1) << 25)
#define OL_CAP_AUDIO      (UINT64_C(1) << 26)
#define OL_CAP_CONTROLLER (UINT64_C(1) << 27)
#define OL_CAP_WORLD_VIEW (UINT64_C(1) << 28)
#define OL_CAP_AUTOMAP    (UINT64_C(1) << 29)

#define OL_UI_EXT_VERSION OL_CLIENT_API_VERSION

/* ---- Shared: decisions and the text sink --------------------------------- */

/* What a decision callback (filter, provider, hook) returns. PASS leaves the
 * value to the next callback and the game; HANDLED keeps what the callback
 * wrote and stops later callbacks of the chain; CONSUME suppresses the
 * action or value altogether (where the decision point allows it, else it
 * counts as PASS and logs one line). Lower priority runs first. */
#define OL_DECIDE_PASS    0u
#define OL_DECIDE_HANDLED 1u
#define OL_DECIDE_CONSUME 2u

/* Text the core collects for the caller: no fixed buffer [TT-05]. Valid only
 * during the call that hands it out. append copies; length is in bytes, or
 * OL_TEXT_NUL_TERMINATED. Color escapes are kept. A sink holds at most
 * maxBytes (>= 65536); past it append returns OL_ERR_LIMIT and keeps what
 * fit. */
#define OL_TEXT_NUL_TERMINATED ((size_t)-1)

typedef struct ol_uix_text_sink {
    uint32_t structSize;
    uint32_t maxBytes;
    void* context;
    ol_result (OL_CALL *append)(void* context, const char* text, size_t length) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *clear)(void* context) OL_NOEXCEPT_TYPE;
    /* Bytes held now (no NUL). */
    size_t (OL_CALL *length)(void* context) OL_NOEXCEPT_TYPE;
    /* Copy out what the sink holds (text copy-out rule of api.h). */
    ol_result (OL_CALL *read)(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;
} ol_uix_text_sink;

/* ---- Handles, events ----------------------------------------------------- */

OL_DEFINE_HANDLE(ol_layout_patch);
OL_DEFINE_HANDLE(ol_settings_page);
OL_DEFINE_HANDLE(ol_widget_listener);
OL_DEFINE_HANDLE(ol_hover_provider);

#define OL_EVENT_SETTINGS_APPLIED  1000u /* ol_event_settings: the user applied or reset a page */
#define OL_EVENT_LAYOUT_PATCHED    1001u /* ol_event_layout: a stock layout was (re)built with patches */
#define OL_EVENT_OVERLAY_VISIBILITY 1002u /* ol_event: the user toggled overlays in the settings */

typedef struct ol_event_settings {
    ol_event header;
    ol_settings_page page;
    uint32_t action;      /* OL_SETTINGS_APPLY or OL_SETTINGS_RESET */
    uint32_t changed;     /* settings whose value changed */
} ol_event_settings;

typedef struct ol_event_layout {
    ol_event header;
    uint32_t patchCount;  /* patches applied to the layout */
    uint32_t failedCount; /* operations that did not apply (each logged) */
    char layout[64];      /* the stock layout name */
} ol_event_layout;

/* ---- Stock panels [UI-01] ------------------------------------------------ */

typedef enum ol_uix_stock_panel {
    OL_STOCK_PANEL_INVENTORY = 1,
    OL_STOCK_PANEL_STASH = 2,
    OL_STOCK_PANEL_CHARACTER = 3,
    OL_STOCK_PANEL_SKILL_TREE = 4,
    OL_STOCK_PANEL_WAYPOINT = 5,
    OL_STOCK_PANEL_MERCENARY = 6,
    OL_STOCK_PANEL_QUEST_LOG = 7,
    OL_STOCK_PANEL_CUBE = 8,
    OL_STOCK_PANEL_VENDOR = 9,
    OL_STOCK_PANEL_PARTY = 10,
    OL_STOCK_PANEL_OPTIONS = 11,
    OL_STOCK_PANEL_HUD = 12
} ol_uix_stock_panel_t;

typedef struct ol_uix_child_layout_desc {
    uint32_t structSize;
    uint32_t stockPanel;     /* OL_STOCK_PANEL_* */
    const char* name;        /* unique per session; start with the plugin id */
    const char* layoutPath;  /* VFS path of a layout document; NULL = empty */
    const char* anchor;      /* widget path inside the stock panel to anchor to; NULL = its root */
    ol_rect rect;            /* relative to the anchor; width/height 0 = from the layout */
    int32_t zOrder;          /* among the panel's children; lower draws first */
    uint32_t flags;          /* OL_PANEL_FLAG_* and OL_UIX_PANEL_* */
} ol_uix_child_layout_desc;

/* ---- Layout patches [UI-03] ---------------------------------------------- */

typedef enum ol_uix_patch_op_kind {
    OL_PATCH_OP_ADD = 1,      /* add a widget from `value` (a layout fragment) under `parent` */
    OL_PATCH_OP_MOVE = 2,     /* set the widget's rect */
    OL_PATCH_OP_HIDE = 3,     /* hide the widget (it stays in the tree) */
    OL_PATCH_OP_REMOVE = 4,   /* drop the widget from the built tree */
    OL_PATCH_OP_SET = 5,      /* set one property (`property` = `value`) */
    OL_PATCH_OP_REPARENT = 6  /* move the widget under `parent` */
} ol_uix_patch_op_kind_t;

typedef struct ol_uix_patch_op {
    uint32_t structSize;
    uint32_t kind;           /* OL_PATCH_OP_* */
    const char* path;        /* widget path in the layout */
    const char* parent;      /* ADD, REPARENT */
    const char* property;    /* SET */
    const char* value;       /* ADD (fragment), SET (value text) */
    ol_rect rect;            /* MOVE, ADD */
} ol_uix_patch_op;

#define OL_PATCH_FLAG_OPTIONAL 0x1u /* a missing target skips the op instead of failing the patch */

typedef struct ol_uix_layout_patch_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_PATCH_FLAG_* */
    const char* layout;      /* stock layout name */
    int32_t priority;        /* lower applies first; ties in registration order */
    uint32_t opCount;
    const ol_uix_patch_op* ops; /* stride = ops[0].structSize; copied */
} ol_uix_layout_patch_desc;

/* ---- Widgets [UI-04, UI-11, UI-15, TT-06] -------------------------------- */

/* Kinds past presentation.h's OL_WIDGET_KIND_GRID (6). */
#define OL_WIDGET_KIND_TAB_STRIP 7
#define OL_WIDGET_KIND_TAB       8
#define OL_WIDGET_KIND_SLIDER    9
#define OL_WIDGET_KIND_TOGGLE    10
#define OL_WIDGET_KIND_DROPDOWN  11
#define OL_WIDGET_KIND_SCROLL    12
#define OL_WIDGET_KIND_PROGRESS  13
#define OL_WIDGET_KIND_ANIMATION 14

/* Panel flags past presentation.h's OL_PANEL_FLAG_*. */
#define OL_UIX_PANEL_BLOCK_HOVER    0x100u /* the game draws no hover highlight under it [UI-11] */
#define OL_UIX_PANEL_BLOCK_WORLD    0x200u /* pointer events over it never reach the world */
#define OL_UIX_PANEL_CONTROLLER_NAV 0x400u /* controller focus may enter it */

/* Widget events a listener can observe [UI-15]. */
#define OL_WIDGET_EV_CLICK        0x1u
#define OL_WIDGET_EV_HOVER_ENTER  0x2u
#define OL_WIDGET_EV_HOVER_LEAVE  0x4u
#define OL_WIDGET_EV_FOCUS        0x8u
#define OL_WIDGET_EV_VALUE        0x10u /* slider, toggle, dropdown, tab changed */
#define OL_WIDGET_EV_ALL          0x1Fu

typedef struct ol_uix_widget_event {
    uint32_t structSize;
    uint32_t kind;           /* one OL_WIDGET_EV_* bit */
    ol_panel panel;
    ol_widget widget;
    uint32_t button;         /* CLICK: 1 left, 2 right, 3 middle, 0 keyboard or controller */
    int32_t value;           /* VALUE: the new value or tab index */
    int32_t x;
    int32_t y;
    char path[128];          /* the widget's path inside its panel */
} ol_uix_widget_event;

/* Observe only: the return value is ignored and the widget still acts. */
typedef void (OL_CALL *ol_uix_widget_fn)(const ol_uix_widget_event* event, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_uix_widget_listener_desc {
    uint32_t structSize;
    uint32_t eventMask;      /* OL_WIDGET_EV_* */
    const char* panel;       /* stock or plugin panel name; NULL = every panel */
    const char* pathPattern; /* '*' matches one path segment, '**' any; NULL = every widget */
    ol_uix_widget_fn callback;
    void* userData;
} ol_uix_widget_listener_desc;

/* A hover-text request for a stock widget [TT-06]. */
typedef struct ol_uix_hover_query {
    uint32_t structSize;
    uint32_t reserved;
    ol_panel panel;
    ol_widget widget;
    char path[128];
    char panelName[64];
} ol_uix_hover_query;

/* Write the hover text into `text` (it holds the stock text, if any) and
 * return OL_DECIDE_HANDLED; OL_DECIDE_CONSUME hides the hover text. */
typedef uint32_t (OL_CALL *ol_uix_hover_fn)(const ol_uix_hover_query* query, const ol_uix_text_sink* text,
                                            void* userData) OL_NOEXCEPT_TYPE;

/* ---- Overlays and drawing [UI-06, UI-07, UI-08] -------------------------- */

/* Layers past presentation.h's OL_LAYER_* (0..4). */
#define OL_LAYER_UNDER_UI   5u /* over the world and world labels, under every UI element */
#define OL_LAYER_AUTOMAP    6u /* with the automap, clipped to its rect */
#define OL_LAYER_PANEL      7u /* anchored to a panel: drawn with it, hidden with it */

typedef struct ol_uix_overlay_ext {
    uint32_t structSize;
    uint32_t flags;          /* OL_UIX_OVERLAY_* */
    ol_panel anchorPanel;    /* OL_LAYER_PANEL: the panel it draws with */
    const char* settingsLabel; /* shown in the overlay list of the settings; NULL = the overlay name */
} ol_uix_overlay_ext;

#define OL_UIX_OVERLAY_USER_TOGGLE 0x1u /* listed in the settings so the user can hide it */

typedef struct ol_uix_overlay_info {
    uint32_t structSize;
    uint32_t layer;
    int32_t zOrder;
    uint32_t flags;          /* OL_UIX_OVERLAY_* */
    int32_t enabled;         /* by its plugin */
    int32_t userVisible;     /* by the user */
    ol_overlay overlay;
    char pluginId[64];
    char name[64];
} ol_uix_overlay_info;

typedef enum ol_uix_align {
    OL_ALIGN_LEFT = 0x0,
    OL_ALIGN_CENTER = 0x1,
    OL_ALIGN_RIGHT = 0x2,
    OL_ALIGN_TOP = 0x0,
    OL_ALIGN_MIDDLE = 0x10,
    OL_ALIGN_BOTTOM = 0x20
} ol_uix_align_t;

#define OL_TEXT_STYLE_SHADOW  0x1u
#define OL_TEXT_STYLE_OUTLINE 0x2u
#define OL_TEXT_STYLE_WRAP    0x4u /* wrap at box width */
#define OL_TEXT_STYLE_ELLIPSIS 0x8u /* cut with an ellipsis at box width */

typedef struct ol_uix_text_style {
    uint32_t structSize;
    uint32_t align;          /* OL_ALIGN_* horizontal | vertical */
    uint32_t flags;          /* OL_TEXT_STYLE_* */
    uint32_t fontId;         /* 0 = the host's default UI font */
    ol_color color;
    ol_color effectColor;    /* shadow or outline */
    float scale;             /* 1.0 = the font's size */
    uint32_t reserved;
} ol_uix_text_style;

typedef struct ol_uix_point {
    int32_t x;
    int32_t y;
} ol_uix_point;

/* More drawing functions; valid only inside a draw callback with its
 * context, exactly like ol_draw_api. */
typedef struct ol_uix_draw_api {
    uint32_t structSize;
    uint32_t version;
    void (OL_CALL *fillRoundRect)(const ol_draw_context* dc, ol_rect rect, int32_t radius, ol_color color) OL_NOEXCEPT_TYPE;
    void (OL_CALL *strokeRoundRect)(const ol_draw_context* dc, ol_rect rect, int32_t radius, ol_color color,
                                    int32_t thickness) OL_NOEXCEPT_TYPE;
    void (OL_CALL *fillCircle)(const ol_draw_context* dc, int32_t cx, int32_t cy, int32_t radius,
                               ol_color color) OL_NOEXCEPT_TYPE;
    void (OL_CALL *strokeCircle)(const ol_draw_context* dc, int32_t cx, int32_t cy, int32_t radius,
                                 ol_color color, int32_t thickness) OL_NOEXCEPT_TYPE;
    void (OL_CALL *drawPolyline)(const ol_draw_context* dc, const ol_uix_point* points, uint32_t count,
                                 int32_t closed, ol_color color, int32_t thickness) OL_NOEXCEPT_TYPE;
    void (OL_CALL *fillPolygon)(const ol_draw_context* dc, const ol_uix_point* points, uint32_t count,
                                ol_color color) OL_NOEXCEPT_TYPE;
    /* progress 0..65535 of the bar filled from the left. */
    void (OL_CALL *drawProgressBar)(const ol_draw_context* dc, ol_rect rect, uint32_t progress, ol_color fill,
                                    ol_color back, ol_color border) OL_NOEXCEPT_TYPE;
    void (OL_CALL *drawTextBox)(const ol_draw_context* dc, ol_rect box, const char* text,
                                const ol_uix_text_style* style) OL_NOEXCEPT_TYPE;
    void (OL_CALL *measureTextBox)(const ol_draw_context* dc, int32_t maxWidth, const char* text,
                                   const ol_uix_text_style* style, int32_t* outWidth,
                                   int32_t* outHeight) OL_NOEXCEPT_TYPE;
    /* source: a pixel region of the image; width/height 0 = the whole image. */
    void (OL_CALL *drawImageRegion)(const ol_draw_context* dc, ol_image image, ol_rect source,
                                    ol_rect destination, ol_color tint) OL_NOEXCEPT_TYPE;
    /* Rotation in degrees, clockwise, around the destination centre. */
    void (OL_CALL *drawImageRotated)(const ol_draw_context* dc, ol_image image, ol_rect destination,
                                     float degrees, ol_color tint) OL_NOEXCEPT_TYPE;
} ol_uix_draw_api;

/* ---- Settings pages [UI-09] ---------------------------------------------- */

typedef enum ol_uix_setting_kind {
    OL_SETTING_HEADER = 0,   /* a section title; no value */
    OL_SETTING_BOOL = 1,
    OL_SETTING_INT = 2,
    OL_SETTING_FLOAT = 3,
    OL_SETTING_CHOICE = 4,   /* stored as the choice's value string */
    OL_SETTING_STRING = 5,
    OL_SETTING_COLOR = 6,    /* stored as an int: ol_color */
    OL_SETTING_HOTKEY = 7    /* names an ol_hotkey_desc.name of the plugin */
} ol_uix_setting_kind_t;

#define OL_SETTING_FLAG_RESTART  0x1u /* takes effect after a restart; the page says so */
#define OL_SETTING_FLAG_ADVANCED 0x2u /* shown under "advanced" */
#define OL_SETTING_FLAG_READONLY 0x4u

typedef struct ol_uix_setting_desc {
    uint32_t structSize;
    uint32_t kind;           /* OL_SETTING_* */
    const char* key;         /* dotted key in the plugin's own config table; the value lives there */
    const char* label;       /* text or a localization key */
    const char* help;        /* one line, text or key; NULL = none */
    double minValue;         /* INT, FLOAT */
    double maxValue;
    double step;             /* 0 = free */
    const char* const* choices;      /* CHOICE: stored values */
    const char* const* choiceLabels; /* CHOICE: labels (text or keys); NULL = the values */
    uint32_t choiceCount;
    uint32_t flags;          /* OL_SETTING_FLAG_* */
    const char* defaultValue; /* as TOML value text ("true", "3", "0.5", "\"red\""); reset writes it */
} ol_uix_setting_desc;

#define OL_SETTINGS_APPLY 1u
#define OL_SETTINGS_RESET 2u

typedef struct ol_uix_settings_page_desc {
    uint32_t structSize;
    uint32_t flags;          /* 0 */
    const char* title;       /* text or key; NULL = the plugin's display name */
    uint32_t settingCount;
    uint32_t reserved;
    const ol_uix_setting_desc* settings; /* stride = settings[0].structSize; copied */
} ol_uix_settings_page_desc;

/* ---- Limits [UI-10] ------------------------------------------------------ */

typedef struct ol_uix_limits {
    uint32_t structSize;
    uint32_t maxPanelsPerPlugin;   /* >= 1024 */
    uint32_t maxOverlaysPerPlugin; /* >= 256 */
    uint32_t maxLayoutPatches;     /* per plugin, >= 256 */
    uint32_t maxImageBytes;        /* largest single image, bytes of pixels */
    uint32_t maxImagesPerPlugin;
    uint32_t maxSettingsPerPage;   /* >= 256 */
    uint32_t maxTextSinkBytes;     /* ol_uix_text_sink.maxBytes */
} ol_uix_limits;

/* ---- The UI-ext table ---------------------------------------------------- */

typedef struct ol_ui_ext_api {
    uint32_t structSize;
    uint32_t version; /* OL_UI_EXT_VERSION */

    /* ANY [UI-10]. */
    ol_result (OL_CALL *getLimits)(ol_plugin self, ol_uix_limits* out) OL_NOEXCEPT_TYPE;

    /* -- stock panels [UI-01] --------------------------------------------- */

    /* OL_OK when stockPanel accepts child layouts on this host. */
    ol_result (OL_CALL *canAttachToStockPanel)(ol_plugin self, uint32_t stockPanel) OL_NOEXCEPT_TYPE;
    /* A plugin panel shown and hidden with the stock panel. Destroy it with
     * ol_ui_api.destroyPanel. */
    ol_result (OL_CALL *attachChildLayout)(ol_plugin self, const ol_uix_child_layout_desc* desc,
                                           ol_panel* outPanel) OL_NOEXCEPT_TYPE;
    /* The stock panel as an ol_panel (for findWidget). */
    ol_result (OL_CALL *getStockPanel)(ol_plugin self, uint32_t stockPanel, ol_panel* outPanel) OL_NOEXCEPT_TYPE;

    /* -- layout patches [UI-03] ------------------------------------------- */

    /* ANY during OL_PHASE_ATTACH, else UI. Applied when the layout is next
     * built (or rebuilt at once when it is not visible). All ops are checked
     * against the stock layout first; without OL_PATCH_FLAG_OPTIONAL a
     * missing target fails the call with OL_ERR_NOT_FOUND and changes
     * nothing. A call off the UI thread (attach) answers OL_OK and the host
     * is asked on the UI thread later: a patch that then fails is dropped and
     * its handle goes stale. */
    ol_result (OL_CALL *registerLayoutPatch)(ol_plugin self, const ol_uix_layout_patch_desc* desc,
                                             ol_layout_patch* outPatch) OL_NOEXCEPT_TYPE;
    /* Rolls the patch back: the layout is rebuilt from the stock document
     * and the remaining patches, in priority order. */
    ol_result (OL_CALL *removeLayoutPatch)(ol_plugin self, ol_layout_patch patch) OL_NOEXCEPT_TYPE;

    /* -- widgets [UI-04, UI-11] ------------------------------------------- */

    /* opacity 0.0..1.0. */
    ol_result (OL_CALL *setWidgetOpacity)(ol_plugin self, ol_widget widget, float opacity) OL_NOEXCEPT_TYPE;
    /* scale > 0; 1.0 = the layout's size, around the widget's centre. */
    ol_result (OL_CALL *setWidgetScale)(ol_plugin self, ol_widget widget, float scale) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetFrame)(ol_plugin self, ol_widget widget, uint32_t frame) OL_NOEXCEPT_TYPE;
    /* Tab strips: select tab `index`, or enable/disable it. */
    ol_result (OL_CALL *selectTab)(ol_plugin self, ol_widget tabStrip, uint32_t index) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setTabEnabled)(ol_plugin self, ol_widget tabStrip, uint32_t index,
                                       int32_t enabled) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getSelectedTab)(ol_plugin self, ol_widget tabStrip, uint32_t* outIndex) OL_NOEXCEPT_TYPE;
    /* Every visible widget under (x, y), topmost first. Array copy-out. */
    ol_result (OL_CALL *hitTestAll)(ol_plugin self, int32_t x, int32_t y, ol_widget* out, uint32_t capacity,
                                    uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* The widget's path inside its panel. Text copy-out. */
    ol_result (OL_CALL *getWidgetPath)(ol_plugin self, ol_widget widget, char* buffer, size_t capacity,
                                       size_t* outLength) OL_NOEXCEPT_TYPE;
    /* flags = OL_UIX_PANEL_* bits set where mask has a bit; own panels only. */
    ol_result (OL_CALL *setPanelFlags)(ol_plugin self, ol_panel panel, uint32_t flags, uint32_t mask) OL_NOEXCEPT_TYPE;

    /* -- widget listeners and hover text [UI-15, TT-06] ------------------- */

    ol_result (OL_CALL *addWidgetListener)(ol_plugin self, const ol_uix_widget_listener_desc* desc,
                                           ol_widget_listener* outListener) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeWidgetListener)(ol_plugin self, ol_widget_listener listener) OL_NOEXCEPT_TYPE;
    /* panel and pathPattern as in ol_uix_widget_listener_desc. */
    ol_result (OL_CALL *addHoverTextProvider)(ol_plugin self, const char* panel, const char* pathPattern,
                                              int32_t priority, ol_uix_hover_fn callback, void* userData,
                                              ol_hover_provider* outProvider) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeHoverTextProvider)(ol_plugin self, ol_hover_provider provider) OL_NOEXCEPT_TYPE;

    /* -- overlays and images [UI-06, UI-07, UI-08] ------------------------ */

    /* ANY. The extended drawing table (same lifetime as the session). */
    ol_result (OL_CALL *getDrawApi)(ol_plugin self, const ol_uix_draw_api** outApi) OL_NOEXCEPT_TYPE;
    /* Extra settings for an own overlay (anchor panel, user toggle). */
    ol_result (OL_CALL *setOverlayExt)(ol_plugin self, ol_overlay overlay, const ol_uix_overlay_ext* ext) OL_NOEXCEPT_TYPE;
    /* Move an own overlay within its layer. */
    ol_result (OL_CALL *setOverlayOrder)(ol_plugin self, ol_overlay overlay, int32_t zOrder) OL_NOEXCEPT_TYPE;
    /* ANY. Every plugin's overlays in draw order (read-only view). Array copy-out. */
    ol_result (OL_CALL *enumOverlays)(ol_plugin self, ol_uix_overlay_info* out, uint32_t capacity,
                                      uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* Replace an own image's pixels (same size; 0xAARRGGBB rows, copied). */
    ol_result (OL_CALL *updateImage)(ol_plugin self, ol_image image, const uint32_t* pixels) OL_NOEXCEPT_TYPE;

    /* -- settings pages [UI-09] ------------------------------------------- */

    /* ANY. One page per call; a plugin may have several. Values are read and
     * written through the plugin's own config table (api.h configGet*);
     * apply and reset raise OL_EVENT_SETTINGS_APPLIED. A key whose type in
     * the table differs from the setting kind is OL_ERR_TYPE_MISMATCH.
     * Off the UI thread the page reaches the menu on that thread's next
     * frame; if the menu refuses it then, the handle goes stale. */
    ol_result (OL_CALL *registerSettingsPage)(ol_plugin self, const ol_uix_settings_page_desc* desc,
                                              ol_settings_page* outPage) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeSettingsPage)(ol_plugin self, ol_settings_page page) OL_NOEXCEPT_TYPE;
    /* Open the options menu at the page. */
    ol_result (OL_CALL *openSettingsPage)(ol_plugin self, ol_settings_page page) OL_NOEXCEPT_TYPE;
} ol_ui_ext_api;

/* ---- v1.1 sizes ---------------------------------------------------------- */

#define OL_UIX_TEXT_SINK_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_text_sink, read) + sizeof(void (*)(void))))
#define OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_child_layout_desc, flags) + sizeof(uint32_t)))
#define OL_UIX_PATCH_OP_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_patch_op, rect) + sizeof(ol_rect)))
#define OL_UIX_LAYOUT_PATCH_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_layout_patch_desc, ops) + sizeof(void*)))
#define OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_widget_listener_desc, userData) + sizeof(void*)))
#define OL_UIX_OVERLAY_EXT_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_overlay_ext, settingsLabel) + sizeof(void*)))
#define OL_UIX_TEXT_STYLE_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_text_style, reserved) + sizeof(uint32_t)))
#define OL_UIX_SETTING_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_setting_desc, defaultValue) + sizeof(void*)))
#define OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_settings_page_desc, settings) + sizeof(void*)))
#define OL_UIX_DRAW_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_uix_draw_api, drawImageRotated) + sizeof(void (*)(void))))
#define OL_UI_EXT_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_ui_ext_api, openSettingsPage) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_UIX_TEXT_SINK_V1_SIZE == 48u, "ol_uix_text_sink v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE == 56u, "ol_uix_child_layout_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_PATCH_OP_V1_SIZE == 56u, "ol_uix_patch_op v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_LAYOUT_PATCH_DESC_V1_SIZE == 32u, "ol_uix_layout_patch_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE == 40u, "ol_uix_widget_listener_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_OVERLAY_EXT_V1_SIZE == 24u, "ol_uix_overlay_ext v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_TEXT_STYLE_V1_SIZE == 32u, "ol_uix_text_style v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_SETTING_DESC_V1_SIZE == 88u, "ol_uix_setting_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE == 32u, "ol_uix_settings_page_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_UIX_DRAW_API_V1_SIZE == 96u, "ol_uix_draw_api v1.1 layout changed");
OL_STATIC_ASSERT(OL_UI_EXT_API_V1_SIZE == 224u, "ol_ui_ext_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_settings) == 40u, "ol_event_settings v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_layout) == 96u, "ol_event_layout v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_uix_widget_event) == 168u, "ol_uix_widget_event v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_uix_hover_query) == 216u, "ol_uix_hover_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_uix_overlay_info) == 160u, "ol_uix_overlay_info v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_uix_point) == 8u, "ol_uix_point v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_uix_limits) == 32u, "ol_uix_limits v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_UI_EXT_H */
