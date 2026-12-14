#ifndef OL_CR_ITEMS_ITEM_STAT_RANGES_HPP
#define OL_CR_ITEMS_ITEM_STAT_RANGES_HPP

#include "items_types.h"
#include "openloader/compat/d2rcore_seam.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ol::cr::items {

struct StatRangeEntry {
    int32_t prop_id    = -1;
    int32_t stat_id    = -1;
    int32_t param      = 0;
    int32_t min_val    = 0;
    int32_t max_val    = 0;
    int32_t rolled     = 0;
    bool    has_rolled = false;
};

struct ItemRangeResult {
    bool                        has_ranges = false;
    std::vector<StatRangeEntry> entries;
};

using ReadWideUnitBaseStatFn = int32_t (*)(void*, uint32_t, uint32_t);
using ReadWideListStatFn     = int32_t (*)(uint8_t, void*, uint32_t, uint32_t);

void InitStatRanges(const ol_cr_bindings_t* bindings,
                    ReadWideUnitBaseStatFn wide_read_unit_base_stat = nullptr,
                    ReadWideListStatFn wide_read_list_stat = nullptr);
ItemRangeResult ComputeItemStatRanges(void* item);
StatRangeAnalysis DefaultAnalyseItemRanges(void* item);
ItemRangeResult TakeLastStatRangeResult(void* item);
std::string ApplyStatRangesToTooltipText(void* item,
                                         const std::string& tooltip_text,
                                         const ItemRangeResult& result,
                                         const char* newline_token);

} // namespace ol::cr::items

#endif
