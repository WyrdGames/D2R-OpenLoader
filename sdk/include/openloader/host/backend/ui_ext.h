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
 * <openloader/host/backend/ui_ext.h> - host backend: extended UI (client
 * v1.1, optional).
 *
 * What the host supplies so the core can serve <openloader/client/ui_ext.h>
 * (OL_SERVICE_UI_EXT). The core keeps plugin ownership, handles, priority
 * order, rollback and the settings values; the host only builds, shows and
 * draws. Panels, widgets, overlays and images are the host's uint64_t ids
 * (ol_ui_panel_id and ol_ui_overlay_id of backend/ui.h; widget and image
 * ids alike, 0 = none). Decision points the host reaches call back into the
 * core through ol_ui_ext_core_hooks, which the core hands over with
 * bindCore during attach.
 *
 * When absent (or a slot is NULL) the matching plugin call answers
 * OL_ERR_UNSUPPORTED. Threading: UI thread, except bindCore and getLimits
 * (the binding thread), getDrawApi (ANY), and the two teardown calls, hook
 * withdrawal and discardSessionUi (the tearing down thread). The table and
 * userData stay valid until those have returned. A slot counts only when
 * structSize covers all of it. Not a plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_UI_EXT_H
#define OPENLOADER_SDK_HOST_BACKEND_UI_EXT_H

#include <openloader/host/backend/ui.h>
#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_UI_EXT_BACKEND_VERSION OL_CLIENT_API_VERSION

/* A widget event as the host reports it (ids, not core handles). */
typedef struct ol_ui_ext_be_widget_event {
    uint32_t structSize;
    uint32_t kind;           /* one OL_WIDGET_EV_* bit */
    uint64_t panelId;
    uint64_t widgetId;
    uint32_t button;
    int32_t value;
    int32_t x;
    int32_t y;
    const char* panelName;   /* valid during the call */
    const char* path;
} ol_ui_ext_be_widget_event;

/* Implemented by the core, called by the host. coreContext is the value
 * bindCore received; it is a token, not a pointer to read. */
typedef struct ol_ui_ext_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* Every widget event of the kinds the core asked for with
     * setWidgetEventMask; observe only. */
    void (OL_CALL *widgetEvent)(const ol_ui_ext_be_widget_event* event, void* coreContext) OL_NOEXCEPT_TYPE;
    /* Before the host shows hover text for a stock widget: the core fills
     * text (it holds the stock text) and returns OL_DECIDE_*. */
    uint32_t (OL_CALL *hoverText)(const char* panelName, const char* path, uint64_t widgetId,
                                  const ol_uix_text_sink* text, void* coreContext) OL_NOEXCEPT_TYPE;
    /* The user pressed apply (OL_SETTINGS_APPLY) or reset on a page. For
     * APPLY the host passes each edited setting once (key and TOML value
     * text) to validate and stage it; any refusal drops the staged batch.
     * A final APPLY call with key == NULL atomically writes the staged
     * batch to the plugin's config table and raises OL_EVENT_SETTINGS_APPLIED
     * only if the write succeeds. */
    ol_result (OL_CALL *settingsAction)(uint64_t pageId, uint32_t action, const char* key, const char* valueText,
                                        void* coreContext) OL_NOEXCEPT_TYPE;
    /* The current value of a setting as TOML value text (for drawing the page). */
    ol_result (OL_CALL *settingValue)(uint64_t pageId, const char* key, const ol_uix_text_sink* valueText,
                                      void* coreContext) OL_NOEXCEPT_TYPE;
} ol_ui_ext_core_hooks;

typedef struct ol_ui_ext_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    /* Hands over the core hooks. Called again with hooks and coreContext NULL
     * to withdraw them (unbind or session end): the host drops its copies
     * before returning, safely against its UI thread, and starts no hook call
     * afterwards. The core waits out the calls already running; a late one
     * with the old context answers OL_ERR_UNAVAILABLE or OL_DECIDE_PASS.
     * A replacing backend gets its hooks before the one it replaces is torn
     * down, and anything but OL_OK leaves that one in place. A rebind with
     * the same bindCore and userData replaces the hooks with no withdrawal. */
    int32_t (OL_CALL *bindCore)(const ol_ui_ext_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getLimits)(ol_uix_limits* out, void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-01] */
    int32_t (OL_CALL *attachChildLayout)(const ol_uix_child_layout_desc* desc, ol_ui_panel_id* outPanel,
                                         void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getStockPanel)(uint32_t stockPanel, ol_ui_panel_id* outPanel, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *findWidget)(ol_ui_panel_id panel, const char* path, uint64_t* outWidget,
                                  void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-03] The full, priority-ordered op list for one stock layout (every
     * plugin's patches merged by the core; count 0 = stock). The host
     * rebuilds the layout and reports ops that did not apply. */
    int32_t (OL_CALL *setLayoutOps)(const char* layout, const ol_uix_patch_op* ops, uint32_t count,
                                    uint32_t* outFailed, void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-04, UI-11] */
    int32_t (OL_CALL *setWidgetOpacity)(uint64_t widget, float opacity, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setWidgetScale)(uint64_t widget, float scale, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setWidgetFrame)(uint64_t widget, uint32_t frame, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *selectTab)(uint64_t tabStrip, uint32_t index, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setTabEnabled)(uint64_t tabStrip, uint32_t index, int32_t enabled, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getSelectedTab)(uint64_t tabStrip, uint32_t* outIndex, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *hitTestAll)(int32_t x, int32_t y, uint64_t* outWidgets, uint32_t capacity, uint32_t* outCount,
                                  void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getWidgetPath)(uint64_t widget, char* buffer, size_t capacity, size_t* outLength,
                                     void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setPanelFlags)(ol_ui_panel_id panel, uint32_t flags, uint32_t mask, void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-15, TT-06] Which widget event kinds to report (OL_WIDGET_EV_*;
     * 0 = none) and whether to ask hoverText at all. */
    int32_t (OL_CALL *setWidgetEventMask)(uint32_t eventMask, int32_t hoverHooks, void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-06..UI-08] */
    int32_t (OL_CALL *getDrawApi)(const ol_uix_draw_api** outApi, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setOverlayPlacement)(ol_ui_overlay_id overlay, uint32_t layer, int32_t zOrder,
                                           ol_ui_panel_id anchorPanel, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *updateImage)(uint64_t image, const uint32_t* pixels, uint32_t width, uint32_t height,
                                   void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-09] The host builds a page in its options menu from the desc
     * (copied) and reports edits through settingsAction. */
    int32_t (OL_CALL *addSettingsPage)(uint64_t pageId, const ol_uix_settings_page_desc* desc,
                                       void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *removeSettingsPage)(uint64_t pageId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *openSettingsPage)(uint64_t pageId, void* userData) OL_NOEXCEPT_TYPE;

    /* Unbind or session end, after the hooks are withdrawn: remove every
     * settings page and child layout this table built, rebuild patched
     * layouts as stock and stop reporting widget events. It may be called off
     * the UI thread: the host then runs the removal on the UI thread and
     * returns only once it is done. The core queues nothing of its own for it.
     * A host that builds any of these fills this slot. Without it, a teardown
     * off the UI thread posts removeSettingsPage, setLayoutOps and
     * setWidgetEventMask there and waits a bounded time (2 s) for them to
     * start; if they do not, they are dropped and what was built stays. Child
     * layouts stay in any case. */
    int32_t (OL_CALL *discardSessionUi)(void* userData) OL_NOEXCEPT_TYPE;
} ol_ui_ext_backend;

#define OL_UI_EXT_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_ui_ext_core_hooks, settingValue) + sizeof(void (*)(void))))
#define OL_UI_EXT_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_ui_ext_backend, openSettingsPage) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_UI_EXT_CORE_HOOKS_V1_SIZE == 40u, "ol_ui_ext_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_UI_EXT_BACKEND_V1_SIZE == 184u, "ol_ui_ext_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ui_ext_backend) == 192u, "ol_ui_ext_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ui_ext_be_widget_event) == 56u, "ol_ui_ext_be_widget_event v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_UI_EXT_H */
