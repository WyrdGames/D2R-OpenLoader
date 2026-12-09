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
 * <openloader/host/backend/stash_ui.h> - host backend: stash tabs, grid
 * binding, stash pages and the belt (client v1.1, optional).
 *
 * Serves <openloader/client/stash_ui.h> (OL_SERVICE_STASH_UI). Items are
 * (type, id) pairs as the game numbers them (ol_unit_ref); the core maps
 * them to client_world.h handles. Tabs and bindings are host uint64_t ids.
 * The host reports tab, page and belt changes through ol_stash_ui_core_hooks.
 * Presentation only: nothing here moves or writes an item.
 *
 * Threading: UI thread, except bindCore (attach thread). Not a
 * plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_STASH_UI_H
#define OPENLOADER_SDK_HOST_BACKEND_STASH_UI_H

#include <openloader/host/backend/ui.h>
#include <openloader/client/stash_ui.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STASH_UI_BACKEND_VERSION OL_CLIENT_API_VERSION

/* A grid binding as the host sees it: ol_grid_binding_desc with the plugin
 * widget handle replaced by the host's widget id. */
typedef struct ol_stash_ui_be_binding {
    uint32_t structSize;
    uint32_t location;
    uint32_t page;
    uint32_t stockPanel;
    uint64_t widgetId;
    const char* gridPath;
    uint32_t cellX;
    uint32_t cellY;
    uint32_t cellWidth;
    uint32_t cellHeight;
    uint32_t pageOffsetX;
    uint32_t pageOffsetY;
} ol_stash_ui_be_binding;

typedef struct ol_stash_ui_be_tab {
    uint32_t structSize;
    uint32_t kind;           /* OL_STASH_TAB_* */
    uint32_t index;
    uint32_t pageCount;
    uint32_t itemCount;
    uint32_t flags;
    uint64_t tabId;          /* PLUGIN tabs: the id addTab returned */
    char label[64];
} ol_stash_ui_be_tab;

typedef struct ol_stash_ui_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    void (OL_CALL *tabSelected)(uint32_t kind, uint32_t index, uint64_t tabId, void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *pageChanged)(uint32_t location, uint32_t page, void* coreContext) OL_NOEXCEPT_TYPE;
    /* change = OL_BELT_*; item = {0, 0} when none. */
    void (OL_CALL *beltChanged)(uint32_t change, uint32_t column, uint32_t row, ol_unit_ref item,
                                void* coreContext) OL_NOEXCEPT_TYPE;
} ol_stash_ui_core_hooks;

typedef struct ol_stash_ui_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_stash_ui_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;

    /* [SH-01] desc is copied; the host shows the tab after the stock ones. */
    int32_t (OL_CALL *addTab)(const ol_stash_tab_desc* desc, uint64_t* outTabId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *removeTab)(uint64_t tabId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setTabLabel)(uint64_t tabId, const char* label, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setTabHidden)(uint64_t tabId, int32_t hidden, void* userData) OL_NOEXCEPT_TYPE;

    /* [SH-06] */
    int32_t (OL_CALL *enumTabs)(ol_stash_ui_be_tab* out, uint32_t capacity, uint32_t* outCount,
                                void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getActiveTab)(ol_stash_ui_be_tab* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *selectTab)(uint32_t kind, uint32_t index, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *flashTab)(uint32_t kind, uint32_t index, ol_color color, uint32_t durationMs,
                                void* userData) OL_NOEXCEPT_TYPE;

    /* [SH-05] */
    int32_t (OL_CALL *bindGrid)(const ol_stash_ui_be_binding* desc, uint64_t* outBindingId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *unbindGrid)(uint64_t bindingId, void* userData) OL_NOEXCEPT_TYPE;

    /* [SH-12] */
    int32_t (OL_CALL *enumPages)(uint32_t location, uint32_t* out, uint32_t capacity, uint32_t* outCount,
                                 void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *enumPageItems)(uint32_t location, uint32_t page, ol_unit_ref* out, uint32_t capacity,
                                     uint32_t* outCount, void* userData) OL_NOEXCEPT_TYPE;

    /* [IT-20] slots: row * columns + column, {0, 0} = empty. */
    int32_t (OL_CALL *getBelt)(uint32_t* outColumns, uint32_t* outRows, ol_unit_ref* slots, uint32_t capacity,
                               void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *routeToBelt)(ol_unit_ref item, uint32_t* outColumn, uint32_t* outRow, void* userData) OL_NOEXCEPT_TYPE;
} ol_stash_ui_backend;

#define OL_STASH_UI_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_stash_ui_core_hooks, beltChanged) + sizeof(void (*)(void))))
#define OL_STASH_UI_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_stash_ui_backend, routeToBelt) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_STASH_UI_CORE_HOOKS_V1_SIZE == 32u, "ol_stash_ui_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_STASH_UI_BACKEND_V1_SIZE == 128u, "ol_stash_ui_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stash_ui_be_binding) == 56u, "ol_stash_ui_be_binding v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stash_ui_be_tab) == 96u, "ol_stash_ui_be_tab v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_STASH_UI_H */
