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
 * <openloader/client/stash_ui.h> - Open API client v1.1: stash tabs, grid
 * binding, stash navigation, all-page iteration and the belt.
 *
 * OL_SERVICE_STASH_UI (1100). Client presentation only: it shows, selects
 * and reads. Moving items stays a request (client_world.h ITEM_ACTIONS) or
 * an authoritative rule (gameplay/stash.h); nothing here writes item state.
 *   - plugin stash tabs with their own art, label and deposit highlight [SH-01]
 *   - binding a page to part of a grid widget, or to a grid inside a stock
 *     panel such as the mercenary panel [SH-05]
 *   - selecting stock stash tabs and shared pages, reading the active tab,
 *     flashing a tab [SH-06]
 *   - iterating items on every stash page, open or not [SH-12]
 *   - the belt: layout, where the game would put a potion, belt events [IT-20]
 *
 * Thread rule: UI thread unless a function says ANY. Items are ol_unit
 * handles of client_world.h (OL_UNIT_ITEM); pages are numbered as
 * ol_item_info.location / .page number them.
 */

#ifndef OPENLOADER_SDK_CLIENT_STASH_UI_H
#define OPENLOADER_SDK_CLIENT_STASH_UI_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STASH_UI_VERSION OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_stash_tab);
OL_DEFINE_HANDLE(ol_grid_binding);

/* ---- Events (1100..1199) ------------------------------------------------- */

#define OL_EVENT_STASH_TAB_SELECTED 1100u /* ol_event_stash_tab: the visible stash tab changed */
#define OL_EVENT_STASH_PAGE_CHANGED 1101u /* ol_event_stash_tab: items on a page changed */
#define OL_EVENT_BELT_CHANGED       1102u /* ol_event_belt [IT-20] */

/* Which tab family a tab belongs to. */
typedef enum ol_stash_tab_kind {
    OL_STASH_TAB_PERSONAL = 1, /* the character's own stash; index 0 */
    OL_STASH_TAB_SHARED = 2,   /* shared pages; index = page */
    OL_STASH_TAB_PLUGIN = 3,   /* a registered ol_stash_tab; index = its page id */
    OL_STASH_TAB_EXTRA = 4     /* host-specific extra tabs (seasonal and the like); index host-defined */
} ol_stash_tab_kind_t;

typedef struct ol_event_stash_tab {
    ol_event header;
    uint32_t kind;          /* OL_STASH_TAB_* */
    uint32_t index;
    ol_stash_tab tab;       /* PLUGIN tabs only, else null */
} ol_event_stash_tab;

typedef enum ol_belt_change {
    OL_BELT_ITEM_ADDED = 1,
    OL_BELT_ITEM_REMOVED = 2, /* moved away or used */
    OL_BELT_ITEM_USED = 3,
    OL_BELT_LAYOUT = 4        /* the belt itself changed (rows) */
} ol_belt_change_t;

typedef struct ol_event_belt {
    ol_event header;
    uint32_t change;        /* OL_BELT_* */
    uint32_t column;
    uint32_t row;
    uint32_t reserved;
    ol_unit item;           /* null for OL_BELT_LAYOUT; stale for USED */
} ol_event_belt;

/* ---- Stash tabs [SH-01, SH-06] ------------------------------------------- */

#define OL_STASH_TAB_FLAG_HIDDEN         0x1u /* registered but not shown in the strip */
#define OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT 0x2u /* takes quick deposits (ctrl-click and the like) */
#define OL_STASH_TAB_FLAG_SHARED         0x4u /* the page lives with the shared stash, not the character */

typedef struct ol_stash_tab_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_STASH_TAB_FLAG_* */
    const char* name;        /* unique per session; start with the plugin id */
    const char* label;       /* text or localization key */
    const char* artPath;     /* VFS path of the tab art (normal, hover, selected frames); NULL = stock art */
    const char* layoutPath;  /* VFS layout of the page body; NULL = a stock-sized grid */
    uint32_t pageId;         /* the OL_ITEM_LOC_CUSTOM page id the tab shows */
    int32_t order;           /* position after the stock tabs; lower first */
    ol_color depositHighlight; /* drawn on the tab while it is a deposit target; 0 = none */
    uint32_t reserved;
} ol_stash_tab_desc;

typedef struct ol_stash_tab_info {
    uint32_t structSize;
    uint32_t kind;           /* OL_STASH_TAB_* */
    uint32_t index;
    uint32_t pageCount;      /* SHARED: shared pages the host shows; else 1 */
    uint32_t itemCount;      /* items on the tab's page(s) */
    uint32_t flags;          /* OL_STASH_TAB_FLAG_* for PLUGIN tabs */
    ol_stash_tab tab;        /* PLUGIN tabs only */
    char label[64];          /* resolved label */
} ol_stash_tab_info;

/* ---- Grid binding [SH-05] ------------------------------------------------ */

typedef struct ol_grid_binding_desc {
    uint32_t structSize;
    uint32_t location;       /* OL_ITEM_LOC_* of the page shown */
    uint32_t page;           /* page within the location */
    uint32_t stockPanel;     /* OL_STOCK_PANEL_* when gridPath names a stock grid; 0 = `widget` */
    ol_widget widget;        /* a plugin grid widget (stockPanel 0) */
    const char* gridPath;    /* stock grid path inside stockPanel; NULL with widget */
    uint32_t cellX;          /* the sub-rectangle of the grid, in cells */
    uint32_t cellY;
    uint32_t cellWidth;      /* 0 = to the grid's right edge */
    uint32_t cellHeight;     /* 0 = to the grid's bottom edge */
    uint32_t pageOffsetX;    /* the page cell shown in the sub-rectangle's top-left */
    uint32_t pageOffsetY;
} ol_grid_binding_desc;

/* ---- Belt [IT-20] -------------------------------------------------------- */

#define OL_BELT_MAX_SLOTS 16u

typedef struct ol_belt_layout {
    uint32_t structSize;
    uint32_t columns;        /* 4 on stock belts */
    uint32_t rows;           /* 1..4 by belt */
    uint32_t reserved;
    ol_unit slots[OL_BELT_MAX_SLOTS]; /* index row * columns + column; null = empty */
} ol_belt_layout;

/* ---- The stash UI table -------------------------------------------------- */

typedef struct ol_stash_ui_api {
    uint32_t structSize;
    uint32_t version; /* OL_STASH_UI_VERSION */

    /* -- plugin tabs [SH-01] ---------------------------------------------- */

    ol_result (OL_CALL *registerTab)(ol_plugin self, const ol_stash_tab_desc* desc, ol_stash_tab* outTab) OL_NOEXCEPT_TYPE;
    /* The tab disappears; items on its page stay where they are (the page
     * stays readable through client_world.h). */
    ol_result (OL_CALL *removeTab)(ol_plugin self, ol_stash_tab tab) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setTabLabel)(ol_plugin self, ol_stash_tab tab, const char* label) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setTabHidden)(ol_plugin self, ol_stash_tab tab, int32_t hidden) OL_NOEXCEPT_TYPE;

    /* -- navigation [SH-06] ----------------------------------------------- */

    /* Every tab in strip order (stock and plugin). Array copy-out. */
    ol_result (OL_CALL *enumTabs)(ol_plugin self, ol_stash_tab_info* out, uint32_t capacity,
                                  uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* OL_ERR_UNAVAILABLE when the stash is closed. */
    ol_result (OL_CALL *getActiveTab)(ol_plugin self, ol_stash_tab_info* out) OL_NOEXCEPT_TYPE;
    /* Select a tab (kind, index); opens nothing: OL_ERR_UNAVAILABLE when the
     * stash is closed. */
    ol_result (OL_CALL *selectTab)(ol_plugin self, uint32_t kind, uint32_t index) OL_NOEXCEPT_TYPE;
    /* Flash a tab for durationMs (0 = until it is selected). */
    ol_result (OL_CALL *flashTab)(ol_plugin self, uint32_t kind, uint32_t index, ol_color color,
                                  uint32_t durationMs) OL_NOEXCEPT_TYPE;

    /* -- grid binding [SH-05] --------------------------------------------- */

    ol_result (OL_CALL *bindGrid)(ol_plugin self, const ol_grid_binding_desc* desc,
                                  ol_grid_binding* outBinding) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *unbindGrid)(ol_plugin self, ol_grid_binding binding) OL_NOEXCEPT_TYPE;

    /* -- all pages [SH-12] ------------------------------------------------ */

    /* Pages of a location (OL_ITEM_LOC_STASH, _SHARED_STASH, _CUSTOM) the
     * client holds, open or closed. Array copy-out of page numbers. */
    ol_result (OL_CALL *enumPages)(ol_plugin self, uint32_t location, uint32_t* out, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* Items on one page whether or not it is shown. Array copy-out. */
    ol_result (OL_CALL *enumPageItems)(ol_plugin self, uint32_t location, uint32_t page, ol_unit* out,
                                       uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* -- belt [IT-20] ----------------------------------------------------- */

    ol_result (OL_CALL *getBeltLayout)(ol_plugin self, ol_belt_layout* out) OL_NOEXCEPT_TYPE;
    /* Where the game would put item now: OL_OK with the cell, or
     * OL_ERR_NOT_FOUND when it would not go to the belt. */
    ol_result (OL_CALL *routeToBelt)(ol_plugin self, ol_unit item, uint32_t* outColumn,
                                     uint32_t* outRow) OL_NOEXCEPT_TYPE;
} ol_stash_ui_api;

#define OL_STASH_TAB_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_stash_tab_desc, reserved) + sizeof(uint32_t)))
#define OL_GRID_BINDING_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_grid_binding_desc, pageOffsetY) + sizeof(uint32_t)))
#define OL_STASH_UI_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_stash_ui_api, routeToBelt) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_STASH_TAB_DESC_V1_SIZE == 56u, "ol_stash_tab_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_GRID_BINDING_DESC_V1_SIZE == 56u, "ol_grid_binding_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_STASH_UI_API_V1_SIZE == 120u, "ol_stash_ui_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_stash_tab) == 40u, "ol_event_stash_tab v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_belt) == 48u, "ol_event_belt v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stash_tab_info) == 96u, "ol_stash_tab_info v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_belt_layout) == 144u, "ol_belt_layout v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_STASH_UI_H */
