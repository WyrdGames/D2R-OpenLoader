#include "item_stat_ranges.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ol::cr::items {
namespace {

const ol_cr_bindings_t* g_bindings = nullptr;
ReadWideUnitBaseStatFn  g_wide_read_unit_base_stat = nullptr;

thread_local void*           tls_last_item = nullptr;
thread_local ItemRangeResult tls_last_result{};

template <typename F>
F* BFn(const char* name) {
    return reinterpret_cast<F*>(ol_cr_bindings_get_fn(g_bindings, name));
}

intptr_t BFld(const char* name) {
    return ol_cr_bindings_get_field(g_bindings, name);
}

intptr_t BCst(const char* name) {
    return ol_cr_bindings_get_const(g_bindings, name);
}

template <typename T>
T read_at(const void* base, intptr_t off) {
    T val{};
    std::memcpy(&val, static_cast<const char*>(base) + off, sizeof(T));
    return val;
}

int32_t clamp_i32(int64_t v) {
    if (v < static_cast<int64_t>(INT32_MIN)) return INT32_MIN;
    if (v > static_cast<int64_t>(INT32_MAX)) return INT32_MAX;
    return static_cast<int32_t>(v);
}

struct PropertyLayout {
    const char* properties_rows = nullptr;
    uint32_t    properties_count = 0;
    intptr_t    properties_row_stride = 0;
    intptr_t    prop_funcs_off = 0;
    intptr_t    prop_stats_off = 0;
    intptr_t    prop_stat_slots = 0;
    intptr_t    slot_id_off = 0;
    intptr_t    slot_param_off = 0;
    intptr_t    slot_min_off = 0;
    intptr_t    slot_max_off = 0;
    intptr_t    slot_size = 0;
};

struct AccumEntry {
    int32_t prop_id = -1;
    int32_t stat_id = -1;
    int32_t param   = 0;
    int64_t min_sum = 0;
    int64_t max_sum = 0;
};

void collect_property_slots(const PropertyLayout& layout,
                            const char* props_base,
                            intptr_t prop_count,
                            std::vector<AccumEntry>& accum) {
    if (!props_base || prop_count <= 0) return;
    for (intptr_t s = 0; s < prop_count; ++s) {
        const char* slot = props_base + s * layout.slot_size;
        const int32_t prop_id = read_at<int32_t>(slot, layout.slot_id_off);
        if (prop_id < 0 || static_cast<uint64_t>(prop_id) >= layout.properties_count) {
            continue;
        }
        const int32_t param   = read_at<int32_t>(slot, layout.slot_param_off);
        const int32_t raw_min = read_at<int32_t>(slot, layout.slot_min_off);
        const int32_t raw_max = read_at<int32_t>(slot, layout.slot_max_off);

        const char* prop_row = layout.properties_rows +
                               static_cast<intptr_t>(prop_id) * layout.properties_row_stride;
        const uint8_t func0 = read_at<uint8_t>(prop_row, layout.prop_funcs_off);
        if (func0 == 15 && layout.prop_stat_slots > 1 &&
            read_at<uint8_t>(prop_row, layout.prop_funcs_off + 1) == 16) {
            continue;
        }
        if (func0 == 11 || func0 == 19 || func0 == 17) {
            continue;
        }

        int32_t resolved_stat = -1;
        for (intptr_t k = 0; k < layout.prop_stat_slots; ++k) {
            const uint8_t fk = read_at<uint8_t>(prop_row, layout.prop_funcs_off + k);
            const int16_t sk = read_at<int16_t>(
                prop_row, layout.prop_stats_off + k * static_cast<intptr_t>(sizeof(int16_t)));
            if (fk != 0 && sk >= 0) {
                resolved_stat = static_cast<int32_t>(sk);
                break;
            }
        }
        if (resolved_stat < 0) continue;

        const int64_t lo = static_cast<int64_t>(std::min(raw_min, raw_max));
        const int64_t hi = static_cast<int64_t>(std::max(raw_min, raw_max));

        bool merged = false;
        for (auto& entry : accum) {
            if (entry.stat_id == resolved_stat && entry.param == param) {
                entry.min_sum += lo;
                entry.max_sum += hi;
                merged = true;
                break;
            }
        }
        if (!merged) {
            accum.push_back({prop_id, resolved_stat, param, lo, hi});
        }
    }
}

std::string_view strip_leading_color_codes(std::string_view text) {
    while (!text.empty()) {
        if (text.size() >= 4 &&
            static_cast<unsigned char>(text[0]) == 0xC3 &&
            static_cast<unsigned char>(text[1]) == 0xBF &&
            text[2] == 'c') {
            text.remove_prefix(4);
        } else if (text.size() >= 3 &&
                   static_cast<unsigned char>(text[0]) == 0xFF &&
                   text[1] == 'c') {
            text.remove_prefix(3);
        } else {
            break;
        }
    }
    return text;
}

std::vector<std::string> split_by_token(const std::string& text, std::string_view token) {
    std::vector<std::string> parts;
    if (token.empty()) {
        parts.push_back(text);
        return parts;
    }
    size_t pos = 0;
    while (true) {
        const size_t next = text.find(token, pos);
        if (next == std::string::npos) {
            parts.push_back(text.substr(pos));
            break;
        }
        parts.push_back(text.substr(pos, next - pos));
        pos = next + token.size();
    }
    return parts;
}

} // namespace

void InitStatRanges(const ol_cr_bindings_t* bindings,
                    ReadWideUnitBaseStatFn wide_read_unit_base_stat) {
    g_bindings = bindings;
    g_wide_read_unit_base_stat = wide_read_unit_base_stat;
    tls_last_item = nullptr;
    tls_last_result = {};
}

ItemRangeResult ComputeItemStatRanges(void* item) {
    if (!g_bindings || !item) return {};

    if (ol_cr_bindings_is_bound(g_bindings, "game.fn.unit_get_type", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.const.unit_type_item", OL_CR_BIND_CONST)) {
        auto unit_get_type = BFn<int32_t(const void*)>("game.fn.unit_get_type");
        if (unit_get_type(item) != BCst("game.const.unit_type_item")) {
            return {};
        }
    }

    if (!ol_cr_bindings_is_bound(g_bindings, "game.fn.item_get_data", OL_CR_BIND_FN) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.item_data.flags", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.const.item_flag_identified", OL_CR_BIND_CONST)) {
        return {};
    }

    auto item_get_data = BFn<void*(void*)>("game.fn.item_get_data");
    void* idata = item_get_data(item);
    if (!idata) return {};

    const uint32_t flags = read_at<uint32_t>(idata, BFld("game.field.item_data.flags"));
    const uint32_t identified_flag = static_cast<uint32_t>(BCst("game.const.item_flag_identified"));
    if ((flags & identified_flag) == 0) return {};

    if (!ol_cr_bindings_is_bound(g_bindings, "game.field.unit.data_version", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.fn.get_data_tables", OL_CR_BIND_FN)) {
        return {};
    }
    const uint8_t data_version = read_at<uint8_t>(item, BFld("game.field.unit.data_version"));
    auto get_data_tables = BFn<void*(uint8_t)>("game.fn.get_data_tables");
    void* tables = get_data_tables(data_version);
    if (!tables) return {};

    if (!ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.properties_rows", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.properties_count", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.const.properties_row_stride", OL_CR_BIND_CONST) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.property_row.funcs", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.property_row.stats", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.const.property_stat_slots", OL_CR_BIND_CONST) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.Property.id", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.Property.param", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.Property.min", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.Property.max", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.const.property_slot_size", OL_CR_BIND_CONST)) {
        return {};
    }

    PropertyLayout layout{};
    layout.properties_rows = read_at<const char*>(tables, BFld("game.field.data_tables.properties_rows"));
    layout.properties_count = read_at<uint32_t>(tables, BFld("game.field.data_tables.properties_count"));
    layout.properties_row_stride = BCst("game.const.properties_row_stride");
    layout.prop_funcs_off = BFld("game.field.property_row.funcs");
    layout.prop_stats_off = BFld("game.field.property_row.stats");
    layout.prop_stat_slots = BCst("game.const.property_stat_slots");
    layout.slot_id_off = BFld("game.field.Property.id");
    layout.slot_param_off = BFld("game.field.Property.param");
    layout.slot_min_off = BFld("game.field.Property.min");
    layout.slot_max_off = BFld("game.field.Property.max");
    layout.slot_size = BCst("game.const.property_slot_size");

    if (!layout.properties_rows || layout.properties_count == 0 ||
        layout.properties_row_stride <= 0 || layout.prop_stat_slots <= 0 ||
        layout.slot_size <= 0) {
        return {};
    }

    std::vector<AccumEntry> accum;

    const bool is_runeword =
        ol_cr_bindings_is_bound(g_bindings, "game.const.item_flag_runeword", OL_CR_BIND_CONST) &&
        (flags & static_cast<uint32_t>(BCst("game.const.item_flag_runeword"))) != 0;

    if (is_runeword) {
        if (!ol_cr_bindings_is_bound(g_bindings, "game.fn.item_get_prefix", OL_CR_BIND_FN) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.runes_rows", OL_CR_BIND_FIELD) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.runes_count", OL_CR_BIND_FIELD) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.const.runes_row_size", OL_CR_BIND_CONST) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.field.runes_row.name_str_id", OL_CR_BIND_FIELD) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.field.runes_row.props", OL_CR_BIND_FIELD) ||
            !ol_cr_bindings_is_bound(g_bindings, "game.const.runes_prop_count", OL_CR_BIND_CONST)) {
            return {};
        }
        auto item_get_prefix = BFn<int32_t(void*, int32_t)>("game.fn.item_get_prefix");
        const int32_t rw_id = item_get_prefix(item, 0);
        if (rw_id <= 0 || rw_id > UINT16_MAX) return {};

        const char* runes_rows = read_at<const char*>(tables, BFld("game.field.data_tables.runes_rows"));
        const uint32_t runes_count = read_at<uint32_t>(tables, BFld("game.field.data_tables.runes_count"));
        const intptr_t row_size = BCst("game.const.runes_row_size");
        const intptr_t name_off = BFld("game.field.runes_row.name_str_id");
        const intptr_t props_off = BFld("game.field.runes_row.props");
        const intptr_t prop_count = BCst("game.const.runes_prop_count");
        if (!runes_rows || runes_count == 0 || row_size <= 0 || prop_count <= 0) return {};

        const uint16_t target_id = static_cast<uint16_t>(rw_id);
        for (uint32_t i = 0; i < runes_count; ++i) {
            const char* row = runes_rows + static_cast<intptr_t>(i) * row_size;
            if (read_at<uint16_t>(row, name_off) == target_id) {
                collect_property_slots(layout, row + props_off, prop_count, accum);
                break;
            }
        }
    } else {
        if (!ol_cr_bindings_is_bound(g_bindings, "game.field.item_data.quality", OL_CR_BIND_FIELD)) return {};
        const int32_t quality = read_at<int32_t>(idata, BFld("game.field.item_data.quality"));

        const bool is_unique =
            ol_cr_bindings_is_bound(g_bindings, "game.const.item_quality_unique", OL_CR_BIND_CONST) &&
            quality == BCst("game.const.item_quality_unique");
        const bool is_set = !is_unique &&
            ol_cr_bindings_is_bound(g_bindings, "game.const.item_quality_set", OL_CR_BIND_CONST) &&
            quality == BCst("game.const.item_quality_set");
        const bool is_magic = !is_unique && !is_set &&
            ol_cr_bindings_is_bound(g_bindings, "game.const.ItemQualityMagic", OL_CR_BIND_CONST) &&
            quality == BCst("game.const.ItemQualityMagic");
        const bool is_rare = !is_unique && !is_set && !is_magic &&
            ol_cr_bindings_is_bound(g_bindings, "game.const.ItemQualityRare", OL_CR_BIND_CONST) &&
            quality == BCst("game.const.ItemQualityRare");
        const bool is_crafted = !is_unique && !is_set && !is_magic && !is_rare &&
            ol_cr_bindings_is_bound(g_bindings, "game.const.ItemQualityCrafted", OL_CR_BIND_CONST) &&
            quality == BCst("game.const.ItemQualityCrafted");

        if (is_unique) {
            if (!ol_cr_bindings_is_bound(g_bindings, "game.field.item_data.file_index", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.uniqueitems_rows", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.uniqueitems_count", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.uniqueitems_row_size", OL_CR_BIND_CONST) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.uniqueitems_row.props", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.uniqueitems_prop_count", OL_CR_BIND_CONST)) {
                return {};
            }
            const int32_t fi = read_at<int32_t>(idata, BFld("game.field.item_data.file_index"));
            const char* rows = read_at<const char*>(tables, BFld("game.field.data_tables.uniqueitems_rows"));
            const uint32_t count = read_at<uint32_t>(tables, BFld("game.field.data_tables.uniqueitems_count"));
            const intptr_t row_size = BCst("game.const.uniqueitems_row_size");
            const intptr_t props_off = BFld("game.field.uniqueitems_row.props");
            const intptr_t prop_count = BCst("game.const.uniqueitems_prop_count");
            if (!rows || row_size <= 0 || prop_count <= 0 || fi < 0 || static_cast<uint64_t>(fi) >= count) {
                return {};
            }
            const char* row = rows + static_cast<intptr_t>(fi) * row_size;
            collect_property_slots(layout, row + props_off, prop_count, accum);
        } else if (is_set) {
            if (!ol_cr_bindings_is_bound(g_bindings, "game.field.item_data.file_index", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.setitems_rows", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.data_tables.setitems_count", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.setitems_row_size", OL_CR_BIND_CONST) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.setitems_row.props", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.setitems_prop_count", OL_CR_BIND_CONST)) {
                return {};
            }
            const int32_t fi = read_at<int32_t>(idata, BFld("game.field.item_data.file_index"));
            const char* rows = read_at<const char*>(tables, BFld("game.field.data_tables.setitems_rows"));
            const uint32_t count = read_at<uint32_t>(tables, BFld("game.field.data_tables.setitems_count"));
            const intptr_t row_size = BCst("game.const.setitems_row_size");
            const intptr_t props_off = BFld("game.field.setitems_row.props");
            const intptr_t prop_count = BCst("game.const.setitems_prop_count");
            if (!rows || row_size <= 0 || prop_count <= 0 || fi < 0 || static_cast<uint64_t>(fi) >= count) {
                return {};
            }
            const char* row = rows + static_cast<intptr_t>(fi) * row_size;
            collect_property_slots(layout, row + props_off, prop_count, accum);
        } else if (is_magic || is_rare || is_crafted) {
            if (!ol_cr_bindings_is_bound(g_bindings, "game.fn.item_get_prefix", OL_CR_BIND_FN) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.fn.item_get_suffix", OL_CR_BIND_FN) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.tables.magic_affixes.rows", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.tables.magic_affixes.count", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.affix_row_stride", OL_CR_BIND_CONST) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.field.affix_row.mods", OL_CR_BIND_FIELD) ||
                !ol_cr_bindings_is_bound(g_bindings, "game.const.affix_mod_count", OL_CR_BIND_CONST)) {
                return {};
            }
            const char* affix_rows = read_at<const char*>(tables, BFld("game.field.tables.magic_affixes.rows"));
            const uint32_t affix_count = read_at<uint32_t>(tables, BFld("game.field.tables.magic_affixes.count"));
            const intptr_t row_stride = BCst("game.const.affix_row_stride");
            const intptr_t mods_off = BFld("game.field.affix_row.mods");
            const intptr_t mod_count = BCst("game.const.affix_mod_count");
            if (!affix_rows || affix_count == 0 || row_stride <= 0 || mod_count <= 0) return {};

            auto item_get_prefix = BFn<int32_t(void*, int32_t)>("game.fn.item_get_prefix");
            auto item_get_suffix = BFn<int32_t(void*, int32_t)>("game.fn.item_get_suffix");
            auto collect_affix = [&](int32_t idx) {
                if (idx > 0 && static_cast<uint64_t>(idx) <= affix_count) {
                    const char* row = affix_rows + static_cast<intptr_t>(idx - 1) * row_stride;
                    collect_property_slots(layout, row + mods_off, mod_count, accum);
                }
            };

            const int32_t slots = is_magic ? 1 : 3;
            for (int32_t i = 0; i < slots; ++i) {
                collect_affix(item_get_prefix(item, i));
            }
            for (int32_t i = 0; i < slots; ++i) {
                collect_affix(item_get_suffix(item, i));
            }
            if (ol_cr_bindings_is_bound(g_bindings, "game.fn.item_get_auto_affix", OL_CR_BIND_FN)) {
                auto item_get_auto = BFn<int32_t(void*)>("game.fn.item_get_auto_affix");
                collect_affix(item_get_auto(item));
            }
        } else {
            return {};
        }
    }

    ItemRangeResult result{};
    auto get_base_stat = ol_cr_bindings_is_bound(g_bindings, "game.fn.unit_get_base_stat", OL_CR_BIND_FN)
        ? BFn<int32_t(void*, intptr_t, int32_t)>("game.fn.unit_get_base_stat")
        : nullptr;

    for (const auto& entry : accum) {
        const int32_t min_val = clamp_i32(entry.min_sum);
        const int32_t max_val = clamp_i32(entry.max_sum);
        if (min_val == max_val) continue;

        StatRangeEntry out{};
        out.prop_id = entry.prop_id;
        out.stat_id = entry.stat_id;
        out.param   = entry.param;
        out.min_val = min_val;
        out.max_val = max_val;
        if (get_base_stat) {
            out.rolled = get_base_stat(item, static_cast<intptr_t>(entry.stat_id), entry.param);
            out.has_rolled = true;
        } else if (g_wide_read_unit_base_stat) {
            out.rolled = g_wide_read_unit_base_stat(
                item, static_cast<uint32_t>(entry.stat_id), static_cast<uint32_t>(entry.param));
            out.has_rolled = true;
        }
        result.entries.push_back(out);
    }

    result.has_ranges = !result.entries.empty();
    return result;
}

StatRangeAnalysis DefaultAnalyseItemRanges(void* item) {
    ItemRangeResult res = ComputeItemStatRanges(item);
    const bool has_ranges = res.has_ranges;
    tls_last_item = item;
    tls_last_result = std::move(res);
    return {has_ranges, nullptr};
}

ItemRangeResult TakeLastStatRangeResult(void* item) {
    if (!item || tls_last_item != item) return {};
    ItemRangeResult out = std::move(tls_last_result);
    tls_last_item = nullptr;
    tls_last_result = {};
    return out;
}

std::string ApplyStatRangesToTooltipText(void* item,
                                         const std::string& tooltip_text,
                                         const ItemRangeResult& result,
                                         const char* newline_token) {
    if (!result.has_ranges || result.entries.empty()) return tooltip_text;

    const std::string_view nl = (newline_token && *newline_token) ? std::string_view(newline_token)
                                                                  : std::string_view("\n");
    std::vector<std::string> lines = split_by_token(tooltip_text, nl);
    std::vector<bool> line_matched(lines.size(), false);
    std::vector<std::string> fallback_lines;

    const bool can_format_inline = item && g_bindings &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.ItemStatCostRow", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.ScaleStatDisplayValue", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.FormatStatLine", OL_CR_BIND_FN);

    auto fn_isc_row = can_format_inline
        ? BFn<void*(uint8_t, uint32_t)>("game.fn.ItemStatCostRow")
        : nullptr;
    auto fn_scale = can_format_inline
        ? BFn<int32_t(void*, uint32_t, int32_t, void*, void*, uint8_t)>("game.fn.ScaleStatDisplayValue")
        : nullptr;
    auto fn_format = can_format_inline
        ? BFn<uint8_t(void*, void*, int32_t, uint32_t, uint8_t, char*, int32_t)>("game.fn.FormatStatLine")
        : nullptr;

    const uint8_t data_ctx =
        (can_format_inline && ol_cr_bindings_is_bound(g_bindings, "game.field.unit.data_version", OL_CR_BIND_FIELD))
            ? read_at<uint8_t>(item, BFld("game.field.unit.data_version"))
            : uint8_t{0};

    constexpr int32_t kDefaultFormatFunc = 4;

    for (const auto& entry : result.entries) {
        const std::string tag = " [" + std::to_string(entry.min_val) + "-" +
                                std::to_string(entry.max_val) + "]";
        bool matched = false;

        if (can_format_inline && entry.has_rolled) {
            void* row = fn_isc_row(data_ctx, static_cast<uint32_t>(entry.stat_id));
            if (row) {
                uint64_t shift_state = 0;
                const int32_t scaled = fn_scale(
                    item, static_cast<uint32_t>(entry.stat_id), entry.rolled, row, &shift_state, 0);
                char formatted_buf[256] = {};
                if (fn_format(item, row, scaled, static_cast<uint32_t>(entry.param), 0,
                              formatted_buf, kDefaultFormatFunc) != 0 &&
                    formatted_buf[0] != '\0') {
                    const std::string_view expected = strip_leading_color_codes(formatted_buf);
                    if (!expected.empty()) {
                        for (size_t i = 0; i < lines.size(); ++i) {
                            if (line_matched[i]) continue;
                            if (strip_leading_color_codes(lines[i]) == expected) {
                                lines[i] += tag;
                                line_matched[i] = true;
                                matched = true;
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (!matched) {
            fallback_lines.push_back("Stat " + std::to_string(entry.stat_id) + ": [" +
                                     std::to_string(entry.min_val) + "-" +
                                     std::to_string(entry.max_val) + "]");
        }
    }

    std::string out;
    if (!tooltip_text.empty()) {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i > 0) out.append(nl.data(), nl.size());
            out += lines[i];
        }
    }

    for (const auto& fb : fallback_lines) {
        const bool ends_with_nl = out.size() >= nl.size() &&
            out.compare(out.size() - nl.size(), nl.size(), nl.data(), nl.size()) == 0;
        if (!out.empty() && !ends_with_nl) {
            out.append(nl.data(), nl.size());
        }
        out += fb;
    }

    return out;
}

} // namespace ol::cr::items
