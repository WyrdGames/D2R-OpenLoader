/* SPDX-License-Identifier: MIT
 * Fakegame stash UI sites (client v1.1, W2-L1).
 *
 * The "game" half: exported, non-inlined stash routines (a strip of plugin
 * tabs after the personal and shared tabs, items on stash pages, a 4 x 2
 * belt) that sites/stash_ui/sites.list names for the stash_ui manifest
 * section. The data is in-memory and deterministic: the personal stash
 * holds two items, shared page 1 three, and belt slots 0 and 5 hold
 * potions.
 *
 * The "host" half: when the SDK headers are on the include path, an
 * ol_stash_ui_backend wired to those routines, ol_fakegame_stash_ui_backend.
 * Like a real host it reports a tab selection through the core hooks
 * inline, from inside selectTab.
 *
 * No C or C++ runtime headers: the sites also build into a freestanding
 * PE64 for the example manifest.
 */
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define FG_STASH_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_STASH_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own records (not SDK types).
struct FgItemRef {
    uint32_t type;
    uint32_t id;
};

struct FgStashTab {
    uint64_t id;
    uint32_t pageId;
    uint32_t flags;
    uint32_t used;
    char label[64];
};

namespace {

// Same values as OL_OK / OL_ERR_INVALID_ARG / OL_ERR_NOT_FOUND /
// OL_ERR_BUFFER_TOO_SMALL / OL_ERR_UNAVAILABLE / OL_ERR_LIMIT.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalidArg = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;
constexpr int32_t kSiteUnavailable = -9;
constexpr int32_t kSiteLimit = -105;

// Item locations as client_world.h numbers them (OL_ITEM_LOC_*).
constexpr uint32_t kLocStash = 6;
constexpr uint32_t kLocSharedStash = 7;
constexpr uint32_t kLocCustom = 12;
constexpr uint32_t kTabPlugin = 3;
constexpr uint32_t kMaxTabs = 16;
constexpr uint32_t kBeltColumns = 4;
constexpr uint32_t kBeltRows = 2;
constexpr uint32_t kItemType = 4;

FgStashTab g_tabs[kMaxTabs];
uint64_t g_nextTabId = 0x5100;
uint32_t g_activeKind = 1;
uint32_t g_activeIndex = 0;
uint32_t g_stashOpen = 1;

const FgItemRef g_personal[] = {{kItemType, 10}, {kItemType, 11}};
const FgItemRef g_shared1[] = {{kItemType, 20}, {kItemType, 21}, {kItemType, 22}};
FgItemRef g_belt[kBeltColumns * kBeltRows] = {
    {kItemType, 30}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {kItemType, 31}, {0, 0}, {0, 0},
};

void copyLabel(char (&dst)[64], const char* src) {
    uint32_t i = 0;
    for (; src != nullptr && src[i] != '\0' && i + 1 < sizeof(dst); ++i) dst[i] = src[i];
    for (; i < sizeof(dst); ++i) dst[i] = '\0';
}

int32_t copyItems(const FgItemRef* items, uint32_t total, FgItemRef* out, uint32_t capacity, uint32_t* outCount) {
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = items[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

} // namespace

FG_STASH_SITE int32_t stash_ui_add_tab(uint32_t pageId, uint32_t flags, const char* label, uint64_t* outId) {
    if (label == nullptr || outId == nullptr) return kSiteInvalidArg;
    for (auto& t : g_tabs) {
        if (t.used != 0) continue;
        t.used = 1;
        t.id = g_nextTabId++;
        t.pageId = pageId;
        t.flags = flags;
        copyLabel(t.label, label);
        *outId = t.id;
        return kSiteOk;
    }
    return kSiteLimit;
}

FG_STASH_SITE int32_t stash_ui_remove_tab(uint64_t id) {
    for (auto& t : g_tabs) {
        if (t.used != 0 && t.id == id) {
            t.used = 0;
            if (g_activeKind == kTabPlugin && g_activeIndex == t.pageId) {
                g_activeKind = 1;
                g_activeIndex = 0;
            }
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_STASH_SITE int32_t stash_ui_select_tab(uint32_t kind, uint32_t index) {
    if (g_stashOpen == 0) return kSiteUnavailable;
    if (kind == kTabPlugin) {
        bool found = false;
        for (const auto& t : g_tabs) found = found || (t.used != 0 && t.pageId == index);
        if (!found) return kSiteNotFound;
    } else if (kind == 2 && index >= 3) {
        return kSiteNotFound;
    } else if (kind != 1 && kind != 2) {
        return kSiteNotFound;
    }
    g_activeKind = kind;
    g_activeIndex = index;
    return kSiteOk;
}

FG_STASH_SITE int32_t stash_ui_enum_page_items(uint32_t location, uint32_t page, FgItemRef* out, uint32_t capacity,
                                               uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return kSiteInvalidArg;
    if (location == kLocStash && page == 0) return copyItems(g_personal, 2, out, capacity, outCount);
    if (location == kLocSharedStash && page == 1) return copyItems(g_shared1, 3, out, capacity, outCount);
    if (location == kLocSharedStash || location == kLocCustom) return copyItems(nullptr, 0, out, capacity, outCount);
    return kSiteNotFound;
}

FG_STASH_SITE int32_t stash_ui_get_belt(uint32_t* outColumns, uint32_t* outRows, FgItemRef* slots, uint32_t capacity) {
    if (outColumns == nullptr || outRows == nullptr || (slots == nullptr && capacity > 0)) return kSiteInvalidArg;
    *outColumns = kBeltColumns;
    *outRows = kBeltRows;
    for (uint32_t i = 0; i < capacity && i < kBeltColumns * kBeltRows; ++i) slots[i] = g_belt[i];
    return kSiteOk;
}

FG_STASH_SITE int32_t stash_ui_route_to_belt(uint32_t type, uint32_t id, uint32_t* outColumn, uint32_t* outRow) {
    if (outColumn == nullptr || outRow == nullptr) return kSiteInvalidArg;
    // Potions are ids 30..39 in the fakegame.
    if (type != kItemType || id < 30 || id > 39) return kSiteNotFound;
    for (uint32_t i = 0; i < kBeltColumns * kBeltRows; ++i) {
        if (g_belt[i].type == 0 && g_belt[i].id == 0) {
            *outColumn = i % kBeltColumns;
            *outRow = i / kBeltColumns;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/stash_ui.h>)
#include <openloader/host/backend/stash_ui.h>

static_assert(kSiteOk == OL_OK && kSiteInvalidArg == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL && kSiteUnavailable == OL_ERR_UNAVAILABLE &&
                  kSiteLimit == OL_ERR_LIMIT,
              "fakegame site codes follow the host-attach and Open API codes");
static_assert(kLocStash == OL_ITEM_LOC_STASH && kLocSharedStash == OL_ITEM_LOC_SHARED_STASH &&
                  kLocCustom == OL_ITEM_LOC_CUSTOM && kTabPlugin == OL_STASH_TAB_PLUGIN,
              "fakegame stash numbering follows client_world.h and stash_ui.h");
static_assert(sizeof(FgItemRef) == sizeof(ol_unit_ref), "FgItemRef is an ol_unit_ref");

namespace {

const ol_stash_ui_core_hooks* g_hooks = nullptr;
void* g_core = nullptr;

ol_unit_ref toRef(const FgItemRef& r) noexcept {
    ol_unit_ref u;
    u.type = r.type;
    u.id = r.id;
    return u;
}

int32_t OL_CALL beBindCore(const ol_stash_ui_core_hooks* hooks, void* coreContext, void* /*userData*/) noexcept {
    if (hooks == nullptr) return OL_ERR_INVALID_ARG;
    g_hooks = hooks;
    g_core = coreContext;
    return OL_OK;
}

int32_t OL_CALL beAddTab(const ol_stash_tab_desc* desc, uint64_t* outTabId, void* /*userData*/) noexcept {
    if (desc == nullptr || outTabId == nullptr) return OL_ERR_INVALID_ARG;
    return stash_ui_add_tab(desc->pageId, desc->flags, desc->label, outTabId);
}

int32_t OL_CALL beRemoveTab(uint64_t tabId, void* /*userData*/) noexcept { return stash_ui_remove_tab(tabId); }

int32_t OL_CALL beSetTabLabel(uint64_t tabId, const char* label, void* /*userData*/) noexcept {
    if (label == nullptr) return OL_ERR_INVALID_ARG;
    for (auto& t : g_tabs) {
        if (t.used != 0 && t.id == tabId) {
            copyLabel(t.label, label);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beSetTabHidden(uint64_t tabId, int32_t hidden, void* /*userData*/) noexcept {
    for (auto& t : g_tabs) {
        if (t.used == 0 || t.id != tabId) continue;
        t.flags = hidden != 0 ? (t.flags | OL_STASH_TAB_FLAG_HIDDEN) : (t.flags & ~OL_STASH_TAB_FLAG_HIDDEN);
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

void fillTab(ol_stash_ui_be_tab& out, uint32_t kind, uint32_t index, uint32_t pages, uint32_t items, uint32_t flags,
             uint64_t id, const char* label) noexcept {
    out = ol_stash_ui_be_tab {};
    out.structSize = sizeof(out);
    out.kind = kind;
    out.index = index;
    out.pageCount = pages;
    out.itemCount = items;
    out.flags = flags;
    out.tabId = id;
    copyLabel(out.label, label);
}

uint32_t buildStrip(ol_stash_ui_be_tab* out, uint32_t capacity) noexcept {
    uint32_t n = 0;
    ol_stash_ui_be_tab t {};
    fillTab(t, OL_STASH_TAB_PERSONAL, 0, 1, 2, 0, 0, "Personal");
    if (n < capacity) out[n] = t;
    ++n;
    fillTab(t, OL_STASH_TAB_SHARED, 0, 3, 3, 0, 0, "Shared");
    if (n < capacity) out[n] = t;
    ++n;
    for (const auto& p : g_tabs) {
        if (p.used == 0) continue;
        fillTab(t, OL_STASH_TAB_PLUGIN, p.pageId, 1, 0, p.flags, p.id, p.label);
        if (n < capacity) out[n] = t;
        ++n;
    }
    return n;
}

int32_t OL_CALL beEnumTabs(ol_stash_ui_be_tab* out, uint32_t capacity, uint32_t* outCount, void* /*userData*/) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    const uint32_t total = buildStrip(out, capacity);
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL beGetActiveTab(ol_stash_ui_be_tab* out, void* /*userData*/) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (g_stashOpen == 0) return OL_ERR_UNAVAILABLE;
    ol_stash_ui_be_tab strip[kMaxTabs + 2];
    const uint32_t total = buildStrip(strip, kMaxTabs + 2);
    for (uint32_t i = 0; i < total; ++i) {
        const bool match = strip[i].kind == g_activeKind &&
                           (g_activeKind != OL_STASH_TAB_PLUGIN || strip[i].index == g_activeIndex);
        if (!match) continue;
        *out = strip[i];
        out->index = g_activeIndex;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beSelectTab(uint32_t kind, uint32_t index, void* /*userData*/) noexcept {
    const int32_t rc = stash_ui_select_tab(kind, index);
    if (rc != OL_OK || g_hooks == nullptr) return rc;
    uint64_t tabId = 0;
    for (const auto& t : g_tabs) {
        if (kind == OL_STASH_TAB_PLUGIN && t.used != 0 && t.pageId == index) tabId = t.id;
    }
    // Inline, like the game's own tab-click handler.
    g_hooks->tabSelected(kind, index, tabId, g_core);
    return OL_OK;
}

int32_t OL_CALL beFlashTab(uint32_t kind, uint32_t /*index*/, ol_color /*color*/, uint32_t /*durationMs*/,
                           void* /*userData*/) noexcept {
    return kind >= OL_STASH_TAB_PERSONAL && kind <= OL_STASH_TAB_PLUGIN ? OL_OK : OL_ERR_NOT_FOUND;
}

uint64_t g_nextBinding = 0x5200;

int32_t OL_CALL beBindGrid(const ol_stash_ui_be_binding* desc, uint64_t* outBindingId, void* /*userData*/) noexcept {
    if (desc == nullptr || outBindingId == nullptr) return OL_ERR_INVALID_ARG;
    *outBindingId = g_nextBinding++;
    return OL_OK;
}

int32_t OL_CALL beUnbindGrid(uint64_t bindingId, void* /*userData*/) noexcept {
    return bindingId >= 0x5200 && bindingId < g_nextBinding ? OL_OK : OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beEnumPages(uint32_t location, uint32_t* out, uint32_t capacity, uint32_t* outCount,
                            void* /*userData*/) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    uint32_t n = 0;
    auto put = [&](uint32_t page) {
        if (n < capacity) out[n] = page;
        ++n;
    };
    if (location == OL_ITEM_LOC_STASH) put(0);
    if (location == OL_ITEM_LOC_SHARED_STASH) {
        put(0);
        put(1);
        put(2);
    }
    if (location == OL_ITEM_LOC_CUSTOM) {
        for (const auto& t : g_tabs) {
            if (t.used != 0) put(t.pageId);
        }
    }
    *outCount = n;
    return n > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL beEnumPageItems(uint32_t location, uint32_t page, ol_unit_ref* out, uint32_t capacity,
                                uint32_t* outCount, void* /*userData*/) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    FgItemRef items[8];
    uint32_t total = 0;
    const int32_t rc = stash_ui_enum_page_items(location, page, items, 8, &total);
    if (rc != OL_OK) return rc;
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = toRef(items[i]);
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL beGetBelt(uint32_t* outColumns, uint32_t* outRows, ol_unit_ref* slots, uint32_t capacity,
                          void* /*userData*/) noexcept {
    if (slots == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    FgItemRef raw[OL_BELT_MAX_SLOTS] = {};
    const int32_t rc = stash_ui_get_belt(outColumns, outRows, raw, OL_BELT_MAX_SLOTS);
    if (rc != OL_OK) return rc;
    for (uint32_t i = 0; i < capacity && i < *outColumns * *outRows; ++i) slots[i] = toRef(raw[i]);
    return OL_OK;
}

int32_t OL_CALL beRouteToBelt(ol_unit_ref item, uint32_t* outColumn, uint32_t* outRow, void* /*userData*/) noexcept {
    return stash_ui_route_to_belt(item.type, item.id, outColumn, outRow);
}

} // namespace

extern "C" const ol_stash_ui_backend ol_fakegame_stash_ui_backend = {
    OL_STASH_UI_BACKEND_V1_SIZE,
    0,
    beBindCore,
    beAddTab,
    beRemoveTab,
    beSetTabLabel,
    beSetTabHidden,
    beEnumTabs,
    beGetActiveTab,
    beSelectTab,
    beFlashTab,
    beBindGrid,
    beUnbindGrid,
    beEnumPages,
    beEnumPageItems,
    beGetBelt,
    beRouteToBelt,
};

#endif
#endif
