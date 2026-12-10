/* SPDX-License-Identifier: MIT
 * Fakegame extended UI sites (client v1.1, W2-L1).
 *
 * The "game" half: exported, non-inlined UI routines that
 * sites/stash_ui/sites.list names for the stash_ui manifest section: stock
 * panel lookup, rebuilding a stock layout from a merged op list, hit-testing
 * every widget under a point, and a widget's path. The stock "Inventory"
 * layout is Root { Gold, Grid, Close } on a 400 x 300 panel.
 *
 * The "host" half: when the SDK headers are on the include path, an
 * ol_ui_ext_backend wired to those routines, ol_fakegame_ui_ext_backend.
 * The draw table and the widget setters are left NULL: the core answers
 * OL_ERR_UNSUPPORTED for them on this host.
 *
 * No C or C++ runtime headers: the sites also build into a freestanding
 * PE64 for the example manifest.
 */
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define FG_UIX_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_UIX_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// One op of a layout rebuild as the game takes it (not an SDK type).
struct FgLayoutOp {
    uint32_t kind; // 1 add, 2 move, 3 hide, 4 remove, 5 set, 6 reparent
    uint32_t reserved;
    const char* path;
    const char* parent;
};

namespace {

constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalidArg = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;
constexpr int32_t kSiteLimit = -105;

constexpr uint32_t kOpAdd = 1;
constexpr uint32_t kOpRemove = 4;
constexpr uint32_t kPanelParty = 10;
constexpr uint32_t kMaxTree = 32;

struct FgWidget {
    uint64_t id;
    const char* path;
    int32_t x, y, w, h; // screen rect
};

// Topmost last: hit-testing walks backwards.
const FgWidget g_widgets[] = {
    {0x9001, "Root", 0, 0, 400, 300},
    {0x9002, "Root/Grid", 10, 40, 300, 200},
    {0x9003, "Root/Gold", 20, 250, 80, 20},
    {0x9004, "Root/Close", 370, 5, 24, 24},
};
constexpr uint32_t kWidgetCount = sizeof(g_widgets) / sizeof(g_widgets[0]);

bool same(const char* a, const char* b) {
    if (a == nullptr || b == nullptr) return false;
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

uint32_t length(const char* s) {
    uint32_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

} // namespace

FG_UIX_SITE int32_t uix_stock_panel(uint32_t stockPanel, uint64_t* outId) {
    if (outId == nullptr) return kSiteInvalidArg;
    if (stockPanel < 1 || stockPanel > 12 || stockPanel == kPanelParty) return kSiteNotFound;
    *outId = 0x6000u + stockPanel;
    return kSiteOk;
}

FG_UIX_SITE int32_t uix_build_layout(const char* layout, const FgLayoutOp* ops, uint32_t count, uint32_t* outFailed) {
    if (layout == nullptr || outFailed == nullptr || (ops == nullptr && count > 0)) return kSiteInvalidArg;
    if (!same(layout, "Inventory")) return kSiteNotFound;
    // The built tree: stock widgets, then what the ops add or remove.
    const char* tree[kMaxTree];
    uint32_t size = 0;
    for (uint32_t i = 0; i < kWidgetCount; ++i) tree[size++] = g_widgets[i].path;
    uint32_t failed = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const FgLayoutOp& op = ops[i];
        const char* target = op.kind == kOpAdd ? op.parent : op.path;
        uint32_t at = size;
        for (uint32_t k = 0; k < size; ++k) {
            if (same(tree[k], target)) at = k;
        }
        if (at == size) {
            ++failed;
            continue;
        }
        if (op.kind == kOpAdd) {
            if (size == kMaxTree) return kSiteLimit;
            tree[size++] = op.path;
        } else if (op.kind == kOpRemove) {
            tree[at] = tree[--size];
        }
    }
    *outFailed = failed;
    return kSiteOk;
}

FG_UIX_SITE int32_t uix_hit_test_all(int32_t x, int32_t y, uint64_t* out, uint32_t capacity, uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return kSiteInvalidArg;
    uint32_t n = 0;
    for (uint32_t i = kWidgetCount; i-- > 0;) {
        const FgWidget& w = g_widgets[i];
        if (x < w.x || y < w.y || x >= w.x + w.w || y >= w.y + w.h) continue;
        if (n < capacity) out[n] = w.id;
        ++n;
    }
    *outCount = n;
    return n > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_UIX_SITE int32_t uix_widget_path(uint64_t widget, char* buffer, size_t capacity, size_t* outLength) {
    if (outLength == nullptr || (buffer == nullptr && capacity > 0)) return kSiteInvalidArg;
    for (uint32_t i = 0; i < kWidgetCount; ++i) {
        if (g_widgets[i].id != widget) continue;
        const uint32_t len = length(g_widgets[i].path);
        *outLength = len;
        if (capacity < static_cast<size_t>(len) + 1) return kSiteBufferTooSmall;
        for (uint32_t k = 0; k <= len; ++k) buffer[k] = g_widgets[i].path[k];
        return kSiteOk;
    }
    return kSiteNotFound;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/ui_ext.h>)
#include <openloader/host/backend/ui_ext.h>

static_assert(kSiteOk == OL_OK && kSiteInvalidArg == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL && kSiteLimit == OL_ERR_LIMIT,
              "fakegame site codes follow the host-attach and Open API codes");
static_assert(kOpAdd == OL_PATCH_OP_ADD && kOpRemove == OL_PATCH_OP_REMOVE && kPanelParty == OL_STOCK_PANEL_PARTY,
              "fakegame UI numbering follows ui_ext.h");

namespace {

const ol_ui_ext_core_hooks* g_uixHooks = nullptr;
void* g_uixCore = nullptr;
uint32_t g_eventMask = 0;
int32_t g_hoverHooks = 0;
uint64_t g_nextChild = 0x6100;

int32_t OL_CALL uxBindCore(const ol_ui_ext_core_hooks* hooks, void* coreContext, void* /*userData*/) noexcept {
    // NULL withdraws the hooks.
    g_uixHooks = hooks;
    g_uixCore = hooks != nullptr ? coreContext : nullptr;
    return OL_OK;
}

int32_t OL_CALL uxGetLimits(ol_uix_limits* out, void* /*userData*/) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    *out = ol_uix_limits {};
    out->structSize = sizeof(*out);
    out->maxPanelsPerPlugin = 2048;
    out->maxOverlaysPerPlugin = 256;
    out->maxLayoutPatches = 256;
    out->maxImageBytes = 4096u * 4096u * 4u;
    out->maxImagesPerPlugin = 512;
    out->maxSettingsPerPage = 256;
    out->maxTextSinkBytes = 65536;
    return OL_OK;
}

int32_t OL_CALL uxAttachChildLayout(const ol_uix_child_layout_desc* desc, ol_ui_panel_id* outPanel,
                                    void* /*userData*/) noexcept {
    if (desc == nullptr || outPanel == nullptr) return OL_ERR_INVALID_ARG;
    uint64_t stock = 0;
    const int32_t rc = uix_stock_panel(desc->stockPanel, &stock);
    if (rc != OL_OK) return rc;
    *outPanel = g_nextChild++;
    return OL_OK;
}

int32_t OL_CALL uxGetStockPanel(uint32_t stockPanel, ol_ui_panel_id* outPanel, void* /*userData*/) noexcept {
    return uix_stock_panel(stockPanel, outPanel);
}

int32_t OL_CALL uxSetLayoutOps(const char* layout, const ol_uix_patch_op* ops, uint32_t count, uint32_t* outFailed,
                               void* /*userData*/) noexcept {
    constexpr uint32_t kMaxOps = 64;
    if (count > kMaxOps) return OL_ERR_LIMIT;
    FgLayoutOp game[kMaxOps];
    for (uint32_t i = 0; i < count; ++i) {
        game[i].kind = ops[i].kind;
        game[i].reserved = 0;
        game[i].path = ops[i].path;
        game[i].parent = ops[i].parent;
    }
    return uix_build_layout(layout, game, count, outFailed);
}

int32_t OL_CALL uxHitTestAll(int32_t x, int32_t y, uint64_t* outWidgets, uint32_t capacity, uint32_t* outCount,
                             void* /*userData*/) noexcept {
    return uix_hit_test_all(x, y, outWidgets, capacity, outCount);
}

int32_t OL_CALL uxGetWidgetPath(uint64_t widget, char* buffer, size_t capacity, size_t* outLength,
                                void* /*userData*/) noexcept {
    return uix_widget_path(widget, buffer, capacity, outLength);
}

int32_t OL_CALL uxSetWidgetEventMask(uint32_t eventMask, int32_t hoverHooks, void* /*userData*/) noexcept {
    g_eventMask = eventMask;
    g_hoverHooks = hoverHooks;
    return OL_OK;
}

int32_t OL_CALL uxDiscardSessionUi(void* /*userData*/) noexcept {
    // Single-threaded: every caller is the UI thread.
    g_eventMask = 0;
    g_hoverHooks = 0;
    uint32_t failed = 0;
    return uix_build_layout("Inventory", nullptr, 0, &failed);
}

} // namespace

// The test harness reads what the core asked for.
extern "C" uint32_t ol_fakegame_ui_ext_event_mask() noexcept { return g_eventMask; }
extern "C" int32_t ol_fakegame_ui_ext_hover_hooks() noexcept { return g_hoverHooks; }

// Simulates a click on a stock widget: the host reports it to the core.
extern "C" void ol_fakegame_ui_ext_click(int32_t x, int32_t y) noexcept {
    if (g_uixHooks == nullptr || (g_eventMask & OL_WIDGET_EV_CLICK) == 0) return;
    uint64_t hits[kWidgetCount];
    uint32_t n = 0;
    if (uix_hit_test_all(x, y, hits, kWidgetCount, &n) != OL_OK || n == 0) return;
    char path[64];
    size_t len = 0;
    if (uix_widget_path(hits[0], path, sizeof(path), &len) != OL_OK) return;
    ol_ui_ext_be_widget_event ev {};
    ev.structSize = sizeof(ev);
    ev.kind = OL_WIDGET_EV_CLICK;
    ev.panelId = 0x6001; // the inventory panel
    ev.widgetId = hits[0];
    ev.button = 1;
    ev.x = x;
    ev.y = y;
    ev.panelName = "Inventory";
    ev.path = path;
    g_uixHooks->widgetEvent(&ev, g_uixCore);
}

extern "C" const ol_ui_ext_backend ol_fakegame_ui_ext_backend = {
    sizeof(ol_ui_ext_backend),
    0,
    uxBindCore,
    uxGetLimits,
    uxAttachChildLayout,
    uxGetStockPanel,
    nullptr, // findWidget
    uxSetLayoutOps,
    nullptr, // setWidgetOpacity
    nullptr, // setWidgetScale
    nullptr, // setWidgetFrame
    nullptr, // selectTab
    nullptr, // setTabEnabled
    nullptr, // getSelectedTab
    uxHitTestAll,
    uxGetWidgetPath,
    nullptr, // setPanelFlags
    uxSetWidgetEventMask,
    nullptr, // getDrawApi
    nullptr, // setOverlayPlacement
    nullptr, // updateImage
    nullptr, // addSettingsPage
    nullptr, // removeSettingsPage
    nullptr, // openSettingsPage
    uxDiscardSessionUi,
};

#endif
#endif
