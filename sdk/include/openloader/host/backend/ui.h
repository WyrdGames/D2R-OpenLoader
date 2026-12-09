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
 * <openloader/host/backend/ui.h> - host backend: UI framework (optional).
 *
 * The host supplies this backend to give the core access to its UI framework:
 * panel creation and visibility, overlay drawing surface, widget text updates
 * and UI-mode queries. When absent the core answers OL_ERR_UNSUPPORTED for
 * presentation.h panel, widget and overlay calls.
 *
 * Threading: all UI backend calls are on the UI thread only.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_UI_H
#define OPENLOADER_SDK_HOST_BACKEND_UI_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque panel and overlay identifiers returned by the host. */
typedef uint64_t ol_ui_panel_id;
typedef uint64_t ol_ui_overlay_id;

/* Create a named panel. Returns OL_OK and sets *outId, or an error.
 * UI thread only. */
typedef int32_t (OL_CALL *ol_ui_create_panel_fn)(
    const char* name, uint32_t flags, ol_ui_panel_id* outId,
    void* userData) OL_NOEXCEPT_TYPE;

typedef int32_t (OL_CALL *ol_ui_destroy_panel_fn)(
    ol_ui_panel_id panel, void* userData) OL_NOEXCEPT_TYPE;

typedef int32_t (OL_CALL *ol_ui_set_panel_visible_fn)(
    ol_ui_panel_id panel, int32_t visible, void* userData) OL_NOEXCEPT_TYPE;

/* Create an overlay drawing surface. Returns OL_OK and sets *outId. */
typedef int32_t (OL_CALL *ol_ui_create_overlay_fn)(
    const char* name, uint32_t flags, ol_ui_overlay_id* outId,
    void* userData) OL_NOEXCEPT_TYPE;

typedef int32_t (OL_CALL *ol_ui_destroy_overlay_fn)(
    ol_ui_overlay_id overlay, void* userData) OL_NOEXCEPT_TYPE;

/* Query whether the game is in a specific UI mode (in-game, loading, menu).
 * Returns OL_OK and sets *outMode, or OL_ERR_UNAVAILABLE. */
typedef int32_t (OL_CALL *ol_ui_get_mode_fn)(
    uint32_t* outMode, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_ui_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_ui_create_panel_fn createPanel;     /* NULL = unavailable */
    ol_ui_destroy_panel_fn destroyPanel;   /* NULL = unavailable */
    ol_ui_set_panel_visible_fn setPanelVisible; /* NULL = unavailable */
    ol_ui_create_overlay_fn createOverlay; /* NULL = unavailable */
    ol_ui_destroy_overlay_fn destroyOverlay; /* NULL = unavailable */
    ol_ui_get_mode_fn getMode;             /* NULL = unavailable */
} ol_ui_backend;

#define OL_UI_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_ui_backend, getMode) + sizeof(ol_ui_get_mode_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_UI_BACKEND_V1_SIZE == 56u, "ol_ui_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_UI_H */
