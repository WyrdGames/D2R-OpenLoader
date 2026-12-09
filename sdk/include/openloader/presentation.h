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
 * <openloader/presentation.h> - Open API v1: client presentation.
 *
 * Four tables, all driven through the host's UI and input backends:
 *   OL_SERVICE_UI            panels, widgets, UI modes, the UI-thread frame
 *                            listener [RC-09]
 *   OL_SERVICE_OVERLAY       draw callbacks: vector shapes, text, images, and
 *                            Dear ImGui frames when the host provides one
 *   OL_SERVICE_INPUT         keyboard and pointer hooks, hotkeys
 *   OL_SERVICE_LOCALIZATION  string lookup, key -> id [TT-09], run-time string
 *                            registration with rollback [TT-10]
 *
 * Thread rule: every function here is UI-thread only (OL_THREAD_UI) unless
 * it says ANY; callbacks run on the UI thread. Presentation is client-only:
 * a host without a UI backend answers queryService with OL_ERR_UNSUPPORTED.
 * Coordinates are UI pixels of the current viewport, origin top-left.
 */

#ifndef OPENLOADER_SDK_PRESENTATION_H
#define OPENLOADER_SDK_PRESENTATION_H

#include <openloader/api.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_UI_VERSION           OL_MAKE_VERSION(1, 0)
#define OL_OVERLAY_VERSION      OL_MAKE_VERSION(1, 0)
#define OL_INPUT_VERSION        OL_MAKE_VERSION(1, 0)
#define OL_LOCALIZATION_VERSION OL_MAKE_VERSION(1, 0)

/* ---- Shared types -------------------------------------------------------- */

typedef struct ol_rect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} ol_rect;

/* 0xAARRGGBB, straight (not premultiplied) alpha. */
typedef uint32_t ol_color;
#define OL_COLOR_ARGB(a, r, g, b)                                                          \
    ((ol_color)(((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(r) << 16) |         \
                ((uint32_t)(uint8_t)(g) << 8) | (uint32_t)(uint8_t)(b)))

OL_DEFINE_HANDLE(ol_panel);
OL_DEFINE_HANDLE(ol_widget);
OL_DEFINE_HANDLE(ol_overlay);
OL_DEFINE_HANDLE(ol_image);
OL_DEFINE_HANDLE(ol_input_hook);
OL_DEFINE_HANDLE(ol_hotkey);
OL_DEFINE_HANDLE(ol_string_batch);

/* ---- Events (200..299) --------------------------------------------------- */

#define OL_EVENT_UI_FRAME        200u /* ol_event_ui_frame, UI thread [RC-09] */
#define OL_EVENT_WIDGET_ACTIVATE 201u /* ol_event_widget: a click or confirm on a plugin widget */
#define OL_EVENT_PANEL_VISIBLE   202u /* ol_event_widget: a plugin panel was shown or hidden */
#define OL_EVENT_UI_MODE         203u /* ol_event_ui_mode */
#define OL_EVENT_LOCALE_CHANGED  204u /* ol_event */
#define OL_EVENT_VIEWPORT        205u /* ol_event_ui_frame: the viewport size changed */

/* Once per UI frame, on the UI thread, before overlays draw [RC-09]. */
typedef struct ol_event_ui_frame {
    ol_event header;
    uint64_t frameIndex;    /* the host's UI frame index */
    uint64_t deltaMicros;   /* since the previous UI frame */
    int32_t viewportWidth;
    int32_t viewportHeight;
} ol_event_ui_frame;

typedef struct ol_event_widget {
    ol_event header;
    ol_panel panel;
    ol_widget widget;       /* null for OL_EVENT_PANEL_VISIBLE */
    uint32_t value;         /* ACTIVATE: pointer button (1 left, 2 right, 3 middle, 0 keyboard);
                               PANEL_VISIBLE: 1 shown, 0 hidden */
    uint32_t reserved;
} ol_event_widget;

typedef struct ol_event_ui_mode {
    ol_event header;
    uint64_t modes;         /* OL_UI_MODE_* now */
    uint64_t changed;       /* bits that changed */
} ol_event_ui_mode;

/* ---- UI: panels and widgets ---------------------------------------------- */

#define OL_UI_MODE_FRONTEND     (UINT64_C(1) << 0) /* menus before a game */
#define OL_UI_MODE_IN_GAME      (UINT64_C(1) << 1)
#define OL_UI_MODE_LOADING      (UINT64_C(1) << 2)
#define OL_UI_MODE_PANEL_OPEN   (UINT64_C(1) << 3) /* any full panel (inventory, stash, ...) */
#define OL_UI_MODE_TEXT_INPUT   (UINT64_C(1) << 4) /* chat or another text field has focus */
#define OL_UI_MODE_CURSOR_ITEM  (UINT64_C(1) << 5) /* an item is on the cursor */
#define OL_UI_MODE_PAUSED       (UINT64_C(1) << 6)
#define OL_UI_MODE_CONTROLLER   (UINT64_C(1) << 7) /* controller UI is active */

#define OL_PANEL_FLAG_START_HIDDEN  0x1u
#define OL_PANEL_FLAG_MODAL         0x2u
#define OL_PANEL_FLAG_CLOSE_ON_ESC  0x4u

typedef struct ol_panel_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_PANEL_FLAG_* */
    const char* name;        /* unique per session; plugin names should start with the plugin id */
    const char* layoutPath;  /* VFS path of a layout document; NULL = an empty panel */
    const char* parent;      /* NULL = top level; else the name of a panel that accepts
                                child layouts (OL_ERR_UNSUPPORTED when it does not) */
    ol_rect rect;            /* initial placement; width/height 0 = from the layout */
} ol_panel_desc;

#define OL_WIDGET_VISIBLE 0x1u
#define OL_WIDGET_ENABLED 0x2u
#define OL_WIDGET_FOCUSED 0x4u
#define OL_WIDGET_HOVERED 0x8u

typedef enum ol_widget_kind {
    OL_WIDGET_KIND_OTHER = 0,
    OL_WIDGET_KIND_PANEL = 1,
    OL_WIDGET_KIND_TEXT = 2,
    OL_WIDGET_KIND_BUTTON = 3,
    OL_WIDGET_KIND_IMAGE = 4,
    OL_WIDGET_KIND_INPUT = 5,
    OL_WIDGET_KIND_GRID = 6
} ol_widget_kind_t;

typedef struct ol_widget_state {
    uint32_t structSize;
    uint32_t kind;           /* OL_WIDGET_KIND_* */
    uint32_t flags;          /* OL_WIDGET_* */
    ol_color textColor;
    ol_rect rect;            /* in viewport pixels */
    uint32_t frame;          /* sprite frame, image widgets */
    uint32_t reserved;
} ol_widget_state;

typedef struct ol_ui_api {
    uint32_t structSize;
    uint32_t version; /* OL_UI_VERSION */

    /* Panels: stock panels by their layout name, plugin panels by desc->name. */
    ol_result (OL_CALL *findPanel)(ol_plugin self, const char* name, ol_panel* outPanel) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *createPanel)(ol_plugin self, const ol_panel_desc* desc, ol_panel* outPanel) OL_NOEXCEPT_TYPE;
    /* Own panels only. */
    ol_result (OL_CALL *destroyPanel)(ol_plugin self, ol_panel panel) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setPanelVisible)(ol_plugin self, ol_panel panel, int32_t visible) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getPanelVisible)(ol_plugin self, ol_panel panel, int32_t* outVisible) OL_NOEXCEPT_TYPE;

    /* Widgets by '/'-separated path inside a panel. */
    ol_result (OL_CALL *findWidget)(ol_plugin self, ol_panel panel, const char* path, ol_widget* outWidget) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getWidgetState)(ol_plugin self, ol_widget widget, ol_widget_state* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetVisible)(ol_plugin self, ol_widget widget, int32_t visible) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetEnabled)(ol_plugin self, ol_widget widget, int32_t enabled) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetRect)(ol_plugin self, ol_widget widget, ol_rect rect) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetTextColor)(ol_plugin self, ol_widget widget, ol_color color) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getWidgetText)(ol_plugin self, ol_widget widget, char* buffer, size_t capacity,
                                       size_t* outLength) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetText)(ol_plugin self, ol_widget widget, const char* text) OL_NOEXCEPT_TYPE;
    /* imagePath: a VFS sprite or image; frame: sprite frame. */
    ol_result (OL_CALL *setWidgetImage)(ol_plugin self, ol_widget widget, const char* imagePath,
                                        uint32_t frame) OL_NOEXCEPT_TYPE;
    /* The topmost visible widget at (x, y); OL_ERR_NOT_FOUND when none. */
    ol_result (OL_CALL *hitTest)(ol_plugin self, int32_t x, int32_t y, ol_widget* outWidget) OL_NOEXCEPT_TYPE;

    /* OL_UI_MODE_* now. */
    ol_result (OL_CALL *getUiModes)(ol_plugin self, uint64_t* outModes) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getViewport)(ol_plugin self, int32_t* outWidth, int32_t* outHeight) OL_NOEXCEPT_TYPE;
} ol_ui_api;

/* ---- Overlay ------------------------------------------------------------- */

typedef enum ol_overlay_layer {
    OL_LAYER_WORLD = 0,       /* over the world, under the HUD */
    OL_LAYER_HUD = 1,         /* over the HUD and panels */
    OL_LAYER_PRE_TOOLTIP = 2, /* over panels, under tooltips */
    OL_LAYER_TOP = 3,         /* over everything */
    OL_LAYER_IMGUI = 4        /* inside the host's Dear ImGui frame */
} ol_overlay_layer_t;

typedef struct ol_draw_context ol_draw_context;

/* Drawing functions, valid only inside a draw callback with its context. */
typedef struct ol_draw_api {
    uint32_t structSize;
    uint32_t version;
    void (OL_CALL *fillRect)(const ol_draw_context* dc, ol_rect rect, ol_color color) OL_NOEXCEPT_TYPE;
    void (OL_CALL *strokeRect)(const ol_draw_context* dc, ol_rect rect, ol_color color, int32_t thickness) OL_NOEXCEPT_TYPE;
    void (OL_CALL *drawLine)(const ol_draw_context* dc, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                             ol_color color, int32_t thickness) OL_NOEXCEPT_TYPE;
    /* fontId 0 = the host's default UI font. Color escapes in text are kept. */
    void (OL_CALL *drawText)(const ol_draw_context* dc, int32_t x, int32_t y, const char* text, ol_color color,
                             uint32_t fontId) OL_NOEXCEPT_TYPE;
    void (OL_CALL *measureText)(const ol_draw_context* dc, const char* text, uint32_t fontId,
                                int32_t* outWidth, int32_t* outHeight) OL_NOEXCEPT_TYPE;
    /* tint 0xFFFFFFFF = unchanged. */
    void (OL_CALL *drawImage)(const ol_draw_context* dc, ol_image image, ol_rect destination,
                              ol_color tint) OL_NOEXCEPT_TYPE;
    void (OL_CALL *pushClip)(const ol_draw_context* dc, ol_rect clip) OL_NOEXCEPT_TYPE;
    void (OL_CALL *popClip)(const ol_draw_context* dc) OL_NOEXCEPT_TYPE;
} ol_draw_api;

struct ol_draw_context {
    uint32_t structSize;
    uint32_t layer;           /* OL_LAYER_* */
    const ol_draw_api* api;
    uint64_t frameIndex;
    int32_t viewportWidth;
    int32_t viewportHeight;
    void* imguiContext;       /* OL_LAYER_IMGUI only: the host's ImGuiContext*, else NULL */
    uint32_t imguiVersion;    /* IMGUI_VERSION_NUM the host was built with; 0 = none.
                                 A plugin must not touch imguiContext when its own
                                 ImGui version differs. */
    uint32_t reserved;
};

typedef void (OL_CALL *ol_draw_fn)(const ol_draw_context* dc, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_overlay_desc {
    uint32_t structSize;
    uint32_t layer;          /* OL_LAYER_* */
    int32_t zOrder;          /* lower draws first within a layer */
    uint32_t flags;          /* 0 */
    const char* name;
    ol_draw_fn draw;
    void* userData;
} ol_overlay_desc;

typedef struct ol_overlay_api {
    uint32_t structSize;
    uint32_t version; /* OL_OVERLAY_VERSION */

    /* OL_ERR_UNSUPPORTED for OL_LAYER_IMGUI when the host has no ImGui. */
    ol_result (OL_CALL *addOverlay)(ol_plugin self, const ol_overlay_desc* desc, ol_overlay* outOverlay) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeOverlay)(ol_plugin self, ol_overlay overlay) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setOverlayEnabled)(ol_plugin self, ol_overlay overlay, int32_t enabled) OL_NOEXCEPT_TYPE;

    /* Images: from the VFS (formats the host's renderer accepts) or from
     * 32-bit 0xAARRGGBB pixels, rows top to bottom (copied). */
    ol_result (OL_CALL *loadImage)(ol_plugin self, const char* virtualPath, ol_image* outImage) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *createImage)(ol_plugin self, uint32_t width, uint32_t height, const uint32_t* pixels,
                                     ol_image* outImage) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getImageSize)(ol_plugin self, ol_image image, uint32_t* outWidth,
                                      uint32_t* outHeight) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *releaseImage)(ol_plugin self, ol_image image) OL_NOEXCEPT_TYPE;
} ol_overlay_api;

/* ---- Input --------------------------------------------------------------- */

/* Key codes are Windows virtual-key numbers (a stable, documented numbering;
 * hosts on other platforms translate). */
#define OL_MOD_SHIFT 0x1u
#define OL_MOD_CTRL  0x2u
#define OL_MOD_ALT   0x4u
#define OL_MOD_META  0x8u

typedef enum ol_key_action {
    OL_KEY_DOWN = 1,
    OL_KEY_UP = 2,
    OL_KEY_CHAR = 3 /* text input: codepoint is set */
} ol_key_action_t;

#define OL_KEY_FLAG_REPEAT     0x1u
#define OL_KEY_FLAG_TEXT_FOCUS 0x2u /* a text field has focus */

typedef struct ol_key_event {
    uint32_t structSize;
    uint32_t action;      /* OL_KEY_* */
    uint32_t key;         /* virtual key; 0 for OL_KEY_CHAR */
    uint32_t scanCode;
    uint32_t modifiers;   /* OL_MOD_* */
    uint32_t codepoint;   /* Unicode scalar for OL_KEY_CHAR */
    uint32_t flags;       /* OL_KEY_FLAG_* */
    uint32_t reserved;
} ol_key_event;

typedef enum ol_pointer_action {
    OL_POINTER_MOVE = 1,
    OL_POINTER_DOWN = 2,
    OL_POINTER_UP = 3,
    OL_POINTER_WHEEL = 4
} ol_pointer_action_t;

typedef struct ol_pointer_event {
    uint32_t structSize;
    uint32_t action;      /* OL_POINTER_* */
    uint32_t button;      /* 1 left, 2 right, 3 middle, 4..5 extra; 0 for MOVE/WHEEL */
    uint32_t modifiers;   /* OL_MOD_* */
    int32_t x;
    int32_t y;
    int32_t wheelDelta;   /* WHEEL: +120 per notch away from the user */
    uint32_t reserved;
} ol_pointer_event;

/* What an input hook returns. CONSUME stops later hooks and the game from
 * seeing the event. */
#define OL_INPUT_PASS    0u
#define OL_INPUT_CONSUME 1u

typedef uint32_t (OL_CALL *ol_key_fn)(const ol_key_event* event, void* userData) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_pointer_fn)(const ol_pointer_event* event, void* userData) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_hotkey_fn)(ol_hotkey hotkey, void* userData) OL_NOEXCEPT_TYPE;

#define OL_HOTKEY_FLAG_IN_TEXT 0x1u /* also fire while a text field has focus */

typedef struct ol_hotkey_desc {
    uint32_t structSize;
    uint32_t flags;           /* OL_HOTKEY_FLAG_* */
    const char* name;         /* stable action id; the user's binding is stored under it */
    const char* label;        /* shown in settings; may be a localization key */
    uint32_t defaultKey;      /* virtual key; 0 = unbound by default */
    uint32_t defaultModifiers;
    ol_hotkey_fn callback;
    void* userData;
} ol_hotkey_desc;

typedef struct ol_input_api {
    uint32_t structSize;
    uint32_t version; /* OL_INPUT_VERSION */

    /* Lower priority sees the event first. */
    ol_result (OL_CALL *addKeyHook)(ol_plugin self, int32_t priority, ol_key_fn callback, void* userData,
                                    ol_input_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addPointerHook)(ol_plugin self, int32_t priority, ol_pointer_fn callback, void* userData,
                                        ol_input_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_input_hook hook) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *registerHotkey)(ol_plugin self, const ol_hotkey_desc* desc, ol_hotkey* outHotkey) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *unregisterHotkey)(ol_plugin self, ol_hotkey hotkey) OL_NOEXCEPT_TYPE;
    /* The binding in effect (user's or default). */
    ol_result (OL_CALL *getHotkeyBinding)(ol_plugin self, ol_hotkey hotkey, uint32_t* outKey,
                                          uint32_t* outModifiers) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *isKeyDown)(ol_plugin self, uint32_t key, int32_t* outDown) OL_NOEXCEPT_TYPE;
    /* Pointer position in viewport pixels and held buttons (bit n-1 = button n). */
    ol_result (OL_CALL *getPointer)(ol_plugin self, int32_t* outX, int32_t* outY, uint32_t* outButtons) OL_NOEXCEPT_TYPE;
} ol_input_api;

/* ---- Localization [TT-09, TT-10] ----------------------------------------- */

#define OL_STRING_FLAG_OVERRIDE 0x1u /* may replace an existing key (base game or
                                        another plugin); without it an existing key
                                        is OL_ERR_CONFLICT */

typedef struct ol_string_entry {
    uint32_t structSize;
    uint32_t flags;        /* OL_STRING_FLAG_* */
    const char* key;       /* new keys: "<pluginId>.<name>" */
    const char* locale;    /* BCP 47 tag ("enUS" style tags accepted); NULL or "" = every locale */
    const char* text;      /* UTF-8; color escapes kept */
} ol_string_entry;

typedef struct ol_localization_api {
    uint32_t structSize;
    uint32_t version; /* OL_LOCALIZATION_VERSION */

    /* ANY [TT-09]. The numeric string id the game uses for key; plugin keys
     * get ids that stay fixed for the session. OL_ERR_NOT_FOUND when unknown. */
    ol_result (OL_CALL *lookupKey)(ol_plugin self, const char* key, uint32_t* outId) OL_NOEXCEPT_TYPE;
    /* ANY. Text for an id or a key in locale (NULL = the current locale),
     * after plugin overlays; falls back to the base game, then to the key.
     * Text copy-out. */
    ol_result (OL_CALL *getString)(ol_plugin self, uint32_t id, const char* locale, char* buffer,
                                   size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getStringByKey)(ol_plugin self, const char* key, const char* locale, char* buffer,
                                        size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;
    /* ANY. The current locale tag. */
    ol_result (OL_CALL *getLocale)(ol_plugin self, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;

    /* ANY [TT-10]. Register count entries (stride = entries[0].structSize) as
     * one batch, all or nothing. outIds (may be NULL) receives count ids in
     * entry order. Visible to lookups once this returns. */
    ol_result (OL_CALL *registerStrings)(ol_plugin self, const ol_string_entry* entries, uint32_t count,
                                         uint32_t* outIds, ol_string_batch* outBatch) OL_NOEXCEPT_TYPE;
    /* ANY. A multi-locale JSON string table from the VFS, as one batch. */
    ol_result (OL_CALL *loadStringFile)(ol_plugin self, const char* virtualPath, ol_string_batch* outBatch) OL_NOEXCEPT_TYPE;
    /* ANY [TT-10]. Roll a batch back: its keys disappear and overridden keys
     * show what they showed before (another plugin's overlay or the base
     * game), whatever order batches are removed in. Unload rolls back every
     * batch of the plugin. Ids stay reserved for the session. */
    ol_result (OL_CALL *unregisterStrings)(ol_plugin self, ol_string_batch batch) OL_NOEXCEPT_TYPE;
} ol_localization_api;

/* ---- v1 sizes ------------------------------------------------------------ */

#define OL_PANEL_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_panel_desc, rect) + sizeof(ol_rect)))
#define OL_OVERLAY_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_overlay_desc, userData) + sizeof(void*)))
#define OL_HOTKEY_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_hotkey_desc, userData) + sizeof(void*)))
#define OL_STRING_ENTRY_V1_SIZE \
    ((uint32_t)(offsetof(ol_string_entry, text) + sizeof(const char*)))
#define OL_UI_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_ui_api, getViewport) + sizeof(void (*)(void))))
#define OL_OVERLAY_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_overlay_api, releaseImage) + sizeof(void (*)(void))))
#define OL_INPUT_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_input_api, getPointer) + sizeof(void (*)(void))))
#define OL_LOCALIZATION_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_localization_api, unregisterStrings) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_rect) == 16u, "ol_rect v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_ui_frame) == 48u, "ol_event_ui_frame v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_widget) == 48u, "ol_event_widget v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_ui_mode) == 40u, "ol_event_ui_mode v1 layout changed");
OL_STATIC_ASSERT(OL_PANEL_DESC_V1_SIZE == 48u, "ol_panel_desc v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_widget_state) == 40u, "ol_widget_state v1 layout changed");
OL_STATIC_ASSERT(OL_UI_API_V1_SIZE == 144u, "ol_ui_api v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_draw_api) == 72u, "ol_draw_api v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_draw_context) == 48u, "ol_draw_context v1 layout changed");
OL_STATIC_ASSERT(OL_OVERLAY_DESC_V1_SIZE == 40u, "ol_overlay_desc v1 layout changed");
OL_STATIC_ASSERT(OL_OVERLAY_API_V1_SIZE == 64u, "ol_overlay_api v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_key_event) == 32u, "ol_key_event v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_pointer_event) == 32u, "ol_pointer_event v1 layout changed");
OL_STATIC_ASSERT(OL_HOTKEY_DESC_V1_SIZE == 48u, "ol_hotkey_desc v1 layout changed");
OL_STATIC_ASSERT(OL_INPUT_API_V1_SIZE == 72u, "ol_input_api v1 layout changed");
OL_STATIC_ASSERT(OL_STRING_ENTRY_V1_SIZE == 32u, "ol_string_entry v1 layout changed");
OL_STATIC_ASSERT(OL_LOCALIZATION_API_V1_SIZE == 64u, "ol_localization_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_PRESENTATION_H */
