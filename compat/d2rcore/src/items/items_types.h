/*
 * items_types.h — Shared types for the Items compatibility group.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OL_CR_ITEMS_TYPES_H
#define OL_CR_ITEMS_TYPES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace ol::cr::items {

struct PageUse {
    uint64_t handle   = 0;
    uint64_t revision = 0;
    uint32_t w        = 0;
    uint32_t h        = 0;
    bool is_none() const { return handle == 0 && revision == 0 && w == 0 && h == 0; }
};

struct GridClaim {
    uint64_t owner = 0;
    uint64_t page  = 0;
    void*    grid  = nullptr;
    bool     set   = false;
};

struct ResolvedPage {
    void*    player = nullptr;
    uint32_t w      = 0;
    uint32_t h      = 0;
};

struct ItemList {
    void**   items = nullptr;
    uint32_t count = 0;
};

struct ItemSettings {
    bool show_ground_sockets;
    bool display_item_levels;
    bool item_stat_ranges;
    bool maximum_sockets;
};

enum InvResult : uint32_t {
    kSuccess          = 0,
    kInvalidArgument  = 1,
    kUnsupported      = 2,
    kUnavailable      = 3,
    kConflict         = 4,
    kNotFound         = 5,
    kBusy             = 6,
    kOwnerInactive    = 7,
    kOwnerMismatch    = 8,
    kStaleHandle      = 9,
    kCallbackFault    = 10,
    kPolicyRejected   = 11,
};

enum GridClass : uint32_t {
    kNative           = 0,
    kBound            = 1,
    kNativeWhileBound = 2,
    kOrphan           = 3,
};

enum MoveKind : uint32_t {
    kPageToCursor = 0,
    kCursorToPage = 1,
};

enum PolicyDecision : uint32_t {
    kAllow  = 0,
    kReject = 1,
};

struct Contribution {
    int32_t  region;
    int32_t  position;
    int32_t  anchor;
    int32_t  fallback;
    int32_t  priority;
    int32_t  slot;
    uint64_t sequence;
    std::string text;
    std::string anchor_text;
};

// Layout-identical to ol_item_tooltip_contribution in <openloader/host/attach.h>.
struct TooltipContributionWire {
    uint32_t    structSize;
    uint32_t    placement;
    int32_t     priority;
    uint32_t    reserved;
    const char* text;
    const char* anchor;
    uint32_t    region;
    uint32_t    anchorId;
    uint32_t    fallback;
    int32_t     slot;
};

inline constexpr uint32_t kTooltipContributionWireV1Size =
    static_cast<uint32_t>(offsetof(TooltipContributionWire, anchor) + sizeof(const char*));

using TooltipContributionVisitorFn = void (*)(const TooltipContributionWire* contrib, void* userData);

static_assert(std::is_standard_layout_v<TooltipContributionWire>);
static_assert(std::is_trivially_copyable_v<TooltipContributionWire>);
static_assert(offsetof(TooltipContributionWire, structSize) == 0);
static_assert(offsetof(TooltipContributionWire, placement) == 4);
static_assert(offsetof(TooltipContributionWire, priority) == 8);
static_assert(offsetof(TooltipContributionWire, reserved) == 12);
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
static_assert(offsetof(TooltipContributionWire, text) == 16);
static_assert(offsetof(TooltipContributionWire, anchor) == 24);
static_assert(kTooltipContributionWireV1Size == 32);
static_assert(offsetof(TooltipContributionWire, region) == 32);
static_assert(offsetof(TooltipContributionWire, anchorId) == 36);
static_assert(offsetof(TooltipContributionWire, fallback) == 40);
static_assert(offsetof(TooltipContributionWire, slot) == 44);
static_assert(sizeof(TooltipContributionWire) == 48);
#endif

struct StatRangeAnalysis {
    bool  has_ranges   = false;
    void* overlay_item = nullptr;
};

using RangeAnalyzerFn = StatRangeAnalysis (*)(void* item);

// The controller-legend half of export 1102; uses the bindings given to ol_cr_register_items.
void AddControllerLegendPrompt(void* legend, int32_t glyph, const char* text);

// What export 1099 remembers about a built tooltip for export 1100, on this thread.
void RecordTooltipText(void* item, const void* text, bool rangeHint);

// Overrides range analysis in unit tests; nullptr restores the default clean-room stub.
void SetRangeAnalyzerForTest(RangeAnalyzerFn fn);

} // namespace ol::cr::items
#endif
