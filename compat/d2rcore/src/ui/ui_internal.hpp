/*
 * ui_internal.hpp — Internal types for Group 11 (UI) compat exports.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OL_CR_UI_INTERNAL_HPP
#define OL_CR_UI_INTERNAL_HPP

#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace ol_cr_ui {

struct FontCandidate {
    std::string name;
    std::string path;
};

struct FontRegistryEntry {
    std::string name;
    std::string path;
    uint32_t index = 0;
    bool active = false;
    size_t size = 0;
    void *bytes = nullptr;
    void *face = nullptr;
};

struct FontRegistry {
    std::shared_mutex mtx;
    std::vector<FontRegistryEntry> entries;
};

struct ResourceReadResult {
    const uint8_t *bytes;
    size_t size;
};

struct AssetResolveResult {
    int status;
    const uint8_t *bytes;
    size_t size;
    int source;
};

struct HeraldLevelEntry {
    int32_t level;
    uint32_t group;
    float weight;
    int32_t max_tiers;
    int32_t curves;
    bool evaluated;
    bool latest_group;
    int32_t rooms_done;
    int32_t rooms_total;
    int32_t txt_override;
    int32_t kills;
    int32_t kills_total;
    float room_fraction;
    float kill_fraction;
    float level_product;
    float weighted_contribution;
    float group_completion;
};

struct HeraldRejection {
    uint64_t count;
    int32_t monster;
    int32_t level;
    uint32_t flags;
};

struct HeraldSnapshot {
    bool valid;
    int32_t difficulty;
    int32_t game_number;
    int32_t current_tier;
    int32_t max_tier;
    int32_t active_levels;
    int32_t herald_levels;
    int32_t shown_levels;
    HeraldLevelEntry levels[32];

    int32_t last_monster;
    int32_t last_level;
    uint32_t unit_flags;
    int32_t eligibility;
    int32_t outcome;

    int32_t eval_level;
    int32_t eval_kills;
    int32_t eval_kills_total;
    float eval_kill_fraction;
    int32_t eval_rooms;
    int32_t eval_rooms_total;
    float eval_room_fraction;
    int32_t eval_txt_override;
    float eval_progress;
    float previous_completion;
    float since_previous;

    int32_t selected_tier;
    int32_t selected_max;
    float chance_base;
    float chance_curve;
    float chance_total;
    bool roll_made;
    float roll;
    float slope;
    float midpoint;
    float asymptote;
    float shift;

    uint64_t deaths;
    uint64_t eligible_count;
    uint64_t rolls_count;
    uint64_t accepted;
    uint64_t materialized;
    uint64_t queued;
    uint64_t active_spawners;

    HeraldRejection rejections[20];
};

struct OlImFontConfig {
    void *FontData;
    int32_t FontDataSize;
    bool FontDataOwnedByAtlas;
    int32_t FontNo;
    float SizePixels;
    int32_t OversampleH;
    int32_t OversampleV;
    bool PixelSnapH;
    float GlyphExtraSpacing[2];
    float GlyphOffset[2];
    const uint16_t *GlyphRanges;
    float GlyphMinAdvanceX;
    float GlyphMaxAdvanceX;
    bool MergeMode;
    uint32_t FontBuilderFlags;
    float RasterizerMultiply;
    float RasterizerDensity;
    uint16_t EllipsisChar;
    char Name[40];
    void *DstFont;
};

inline const ol_cr_bindings_t *g_ui_bindings = nullptr;
inline FontRegistry g_ui_font_registry;

extern const uint16_t kMultilingualGlyphRanges[];

bool ol_cr_ui_add_candidate(std::vector<FontCandidate> &candidates,
                            const std::string &source_name,
                            const std::string &raw_path,
                            const std::string &origin);

// Check the expected slot first so an unchanged child array walks in O(n) comparisons.
template <typename Eq = std::equal_to<void *>>
inline bool ol_cr_ui_child_is_live(void *const *live, int32_t count,
                                   void *child, size_t &cursor,
                                   Eq eq = {}) {
    if (!live || count <= 0) return false;
    const size_t n = static_cast<size_t>(count);
    if (cursor < n && eq(live[cursor], child)) {
        ++cursor;
        return true;
    }
    for (size_t i = 0; i < n; ++i) {
        if (i == cursor) continue;
        if (eq(live[i], child)) {
            cursor = i + 1;
            return true;
        }
    }
    return false;
}

} // namespace ol_cr_ui

#endif
