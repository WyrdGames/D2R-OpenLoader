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
ReadWideUnitBaseStatFn  g_wide_read_unit_stat = nullptr;
ReadWideListStatFn      g_wide_read_list_stat = nullptr;

constexpr int32_t kStatItemMaxDamagePercent = 17;
constexpr int32_t kStatItemMinDamagePercent = 18;
constexpr int     kMaxSocketItems = 16;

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

        const int64_t lo = static_cast<int64_t>(std::min(raw_min, raw_max));
        const int64_t hi = static_cast<int64_t>(std::max(raw_min, raw_max));

        for (intptr_t k = 0; k < layout.prop_stat_slots; ++k) {
            const uint8_t fk = read_at<uint8_t>(prop_row, layout.prop_funcs_off + k);
            const int16_t sk = read_at<int16_t>(
                prop_row, layout.prop_stats_off + k * static_cast<intptr_t>(sizeof(int16_t)));
            int32_t resolved_stat = static_cast<int32_t>(sk);
            int32_t resolved_param = param;
            if (fk == 7 && sk < 0) {
                resolved_stat = kStatItemMinDamagePercent;
                resolved_param = 0;
            } else if (fk == 0 || sk < 0) {
                continue;
            }

            bool merged = false;
            for (auto& entry : accum) {
                if (entry.stat_id == resolved_stat && entry.param == resolved_param) {
                    entry.min_sum += lo;
                    entry.max_sum += hi;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                accum.push_back({prop_id, resolved_stat, resolved_param, lo, hi});
            }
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
        } else if (text.size() >= 4 &&
                   static_cast<unsigned char>(text[0]) == 0xEE &&
                   static_cast<unsigned char>(text[1]) == 0x81 &&
                   static_cast<unsigned char>(text[2]) == 0xBE) {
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

const char* try_localize(const char* key) {
    if (!g_bindings || !key || key[0] == '\0' ||
        !ol_cr_bindings_is_bound(g_bindings, "game.fn.string_lookup_by_key", OL_CR_BIND_FN)) {
        return nullptr;
    }
    auto fn = BFn<const char*(const char*, const char*, bool)>("game.fn.string_lookup_by_key");
    if (!fn) return nullptr;
    const char* r = fn("d2r", key, true);
    if (!r || r[0] == '\0') return nullptr;
    if (ol_cr_bindings_is_bound(g_bindings, "game.var.missing_string_text", OL_CR_BIND_VAR)) {
        auto** missing = static_cast<const char**>(
            ol_cr_bindings_get_var(g_bindings, "game.var.missing_string_text"));
        if (missing && *missing && (r == *missing || std::strcmp(r, *missing) == 0)) {
            return nullptr;
        }
    }
    return r;
}

bool format_int_template(const char* fmt, const int32_t* vals, int expected_count,
                         char* out, size_t out_cap) {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!fmt || fmt[0] == '\0' || expected_count <= 0) return false;

    const size_t limit = out_cap - 1;
    size_t pos = 0;
    auto push_char = [&](char c) {
        if (pos < limit) out[pos++] = c;
    };
    auto fail = [&]() {
        out[0] = '\0';
        return false;
    };

    int spec_idx = 0;
    for (const char* p = fmt; *p != '\0'; ++p) {
        if (*p != '%') {
            push_char(*p);
            continue;
        }
        ++p;
        if (*p == '%') {
            push_char('%');
            continue;
        }
        if (spec_idx >= expected_count) return fail();

        bool left_align = false;
        bool force_plus = false;
        bool space_sign = false;
        bool zero_pad = false;
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '0') {
            if (*p == '-') left_align = true;
            else if (*p == '+') force_plus = true;
            else if (*p == ' ') space_sign = true;
            else if (*p == '0') zero_pad = true;
            ++p;
        }
        size_t width = 0;
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + static_cast<size_t>(*p - '0');
            if (width > 64) return fail();
            ++p;
        }
        const char conv = *p;
        if (conv == 'u') {
            if (force_plus || space_sign) return fail();
        } else if (conv != 'd' && conv != 'i') {
            return fail();
        }

        const int32_t val = vals[spec_idx++];
        char sign_ch = '\0';
        uint64_t mag = 0;
        if (conv == 'u') {
            mag = static_cast<uint32_t>(val);
        } else {
            const int64_t sv = static_cast<int64_t>(val);
            if (sv < 0) {
                sign_ch = '-';
                mag = static_cast<uint64_t>(-sv);
            } else {
                if (force_plus) sign_ch = '+';
                else if (space_sign) sign_ch = ' ';
                mag = static_cast<uint64_t>(sv);
            }
        }

        char digits[24] = {};
        size_t dlen = 0;
        do {
            digits[dlen++] = static_cast<char>('0' + (mag % 10));
            mag /= 10;
        } while (mag > 0);

        const size_t total = dlen + (sign_ch != '\0' ? 1 : 0);
        const size_t pad = (width > total) ? (width - total) : 0;
        if (!left_align && !zero_pad) {
            for (size_t i = 0; i < pad; ++i) push_char(' ');
        }
        if (sign_ch != '\0') push_char(sign_ch);
        if (!left_align && zero_pad) {
            for (size_t i = 0; i < pad; ++i) push_char('0');
        }
        for (size_t i = dlen; i > 0; --i) push_char(digits[i - 1]);
        if (left_align) {
            for (size_t i = 0; i < pad; ++i) push_char(' ');
        }
    }
    if (spec_idx != expected_count) return fail();
    out[pos] = '\0';
    return pos > 0;
}

bool read_item_property_stat(void* item, int32_t stat_id, int32_t param, int32_t& out_value) {
    if (!g_bindings || !item || stat_id < 0) return false;

    const bool has_data_version =
        ol_cr_bindings_is_bound(g_bindings, "game.field.unit.data_version", OL_CR_BIND_FIELD);
    const intptr_t data_version_off =
        has_data_version ? BFld("game.field.unit.data_version") : 0;
    const uint8_t data_ctx =
        has_data_version ? read_at<uint8_t>(item, data_version_off) : uint8_t{0};

    bool has_magic_reader = false;
    if (g_wide_read_list_stat &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.FindModifierList", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.const.StatListFlagChargeHolder", OL_CR_BIND_CONST)) {
        has_magic_reader = true;
        auto find_mod_list = BFn<void*(void*, int32_t, uint32_t)>("game.fn.FindModifierList");
        const uint32_t flag_magic =
            static_cast<uint32_t>(BCst("game.const.StatListFlagChargeHolder"));
        int64_t sum = 0;
        if (void* magic_list = find_mod_list(item, 0, flag_magic)) {
            sum += g_wide_read_list_stat(
                data_ctx, magic_list, static_cast<uint32_t>(stat_id),
                static_cast<uint32_t>(param));
        }

        if (ol_cr_bindings_is_bound(g_bindings, "game.fn.unit_get_inventory", OL_CR_BIND_FN) &&
            ol_cr_bindings_is_bound(g_bindings, "game.fn.InventoryFirstItem", OL_CR_BIND_FN) &&
            ol_cr_bindings_is_bound(g_bindings, "game.fn.InventoryNextItem", OL_CR_BIND_FN)) {
            auto unit_get_inv = BFn<void*(void*)>("game.fn.unit_get_inventory");
            auto inv_first = BFn<void*(void*)>("game.fn.InventoryFirstItem");
            auto inv_next = BFn<void*(void*)>("game.fn.InventoryNextItem");
            auto unit_get_type =
                ol_cr_bindings_is_bound(g_bindings, "game.fn.unit_get_type", OL_CR_BIND_FN) &&
                ol_cr_bindings_is_bound(g_bindings, "game.const.unit_type_item", OL_CR_BIND_CONST)
                    ? BFn<int32_t(const void*)>("game.fn.unit_get_type")
                    : nullptr;
            const intptr_t item_type = unit_get_type ? BCst("game.const.unit_type_item") : 0;

            if (void* inv = unit_get_inv(item)) {
                void* seen[kMaxSocketItems] = {};
                int count = 0;
                for (void* sock = inv_first(inv); sock && count < kMaxSocketItems;
                     sock = inv_next(sock)) {
                    if (sock == item) break;
                    bool cyclic = false;
                    for (int i = 0; i < count; ++i) {
                        if (seen[i] == sock) {
                            cyclic = true;
                            break;
                        }
                    }
                    if (cyclic) break;
                    seen[count++] = sock;
                    if (unit_get_type && unit_get_type(sock) != item_type) break;
                    const uint8_t sock_dc =
                        has_data_version ? read_at<uint8_t>(sock, data_version_off) : data_ctx;
                    if (void* sock_list = find_mod_list(sock, 0, flag_magic)) {
                        sum += g_wide_read_list_stat(
                            sock_dc, sock_list, static_cast<uint32_t>(stat_id),
                            static_cast<uint32_t>(param));
                    }
                }
            }
        }

        if (sum != 0) {
            out_value = clamp_i32(sum);
            return true;
        }
    }

    if (g_wide_read_unit_stat) {
        out_value = g_wide_read_unit_stat(
            item, static_cast<uint32_t>(stat_id), static_cast<uint32_t>(param));
        return true;
    }
    if (ol_cr_bindings_is_bound(g_bindings, "game.fn.unit_get_base_stat", OL_CR_BIND_FN)) {
        auto get_base_stat = BFn<int32_t(void*, intptr_t, int32_t)>("game.fn.unit_get_base_stat");
        out_value = get_base_stat(item, static_cast<intptr_t>(stat_id), param);
        return true;
    }
    if (has_magic_reader) {
        out_value = 0;
        return true;
    }
    return false;
}

} // namespace

void InitStatRanges(const ol_cr_bindings_t* bindings,
                    ReadWideUnitBaseStatFn wide_read_unit_base_stat,
                    ReadWideListStatFn wide_read_list_stat) {
    g_bindings = bindings;
    g_wide_read_unit_stat = wide_read_unit_base_stat;
    g_wide_read_list_stat = wide_read_list_stat;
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
        int32_t rolled = 0;
        if (read_item_property_stat(item, entry.stat_id, entry.param, rolled)) {
            out.rolled = rolled;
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
    if (!result.has_ranges || result.entries.empty() || tooltip_text.empty()) return tooltip_text;

    if (!item || !g_bindings) return tooltip_text;

    const bool can_format_inline =
        ol_cr_bindings_is_bound(g_bindings, "game.fn.ItemStatCostRow", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.ScaleStatDisplayValue", OL_CR_BIND_FN) &&
        ol_cr_bindings_is_bound(g_bindings, "game.fn.FormatStatLine", OL_CR_BIND_FN);
    const bool can_localize =
        ol_cr_bindings_is_bound(g_bindings, "game.fn.string_lookup_by_key", OL_CR_BIND_FN);
    if (!can_format_inline && !can_localize) return tooltip_text;

    auto fn_isc_row = can_format_inline ? BFn<void*(uint8_t, uint32_t)>("game.fn.ItemStatCostRow") : nullptr;
    auto fn_scale = can_format_inline
        ? BFn<int32_t(void*, uint32_t, int32_t, void*, void*, uint8_t)>("game.fn.ScaleStatDisplayValue")
        : nullptr;
    auto fn_format = can_format_inline
        ? BFn<uint8_t(void*, void*, int32_t, uint32_t, uint8_t, char*, int32_t)>("game.fn.FormatStatLine")
        : nullptr;

    const uint8_t data_ctx =
        ol_cr_bindings_is_bound(g_bindings, "game.field.unit.data_version", OL_CR_BIND_FIELD)
            ? read_at<uint8_t>(item, BFld("game.field.unit.data_version"))
            : uint8_t{0};

    const std::string_view nl = (newline_token && *newline_token) ? std::string_view(newline_token)
                                                                  : std::string_view("\n");
    std::vector<std::string> lines = split_by_token(tooltip_text, nl);
    std::vector<bool> line_matched(lines.size(), false);
    bool any_matched = false;

    constexpr int32_t kDefaultFormatFunc = 4;

    struct PreparedEntry {
        const StatRangeEntry* entry = nullptr;
        void*                 row = nullptr;
        int32_t               scaled = 0;
        bool                  matched = false;
    };
    std::vector<PreparedEntry> prepared;
    prepared.reserve(result.entries.size());

    for (const auto& entry : result.entries) {
        if (!entry.has_rolled) continue;
        void* row = can_format_inline
            ? fn_isc_row(data_ctx, static_cast<uint32_t>(entry.stat_id))
            : nullptr;
        if (!row && entry.stat_id != kStatItemMinDamagePercent) continue;
        int32_t scaled = entry.rolled;
        if (row) {
            uint64_t shift_state = 0;
            scaled = fn_scale(
                item, static_cast<uint32_t>(entry.stat_id), entry.rolled, row, &shift_state, 0);
        }
        prepared.push_back({&entry, row, scaled, false});
    }

    auto try_match_expected = [&](PreparedEntry& item_entry, std::string_view candidate) -> bool {
        const std::string_view expected = strip_leading_color_codes(candidate);
        if (expected.empty()) return false;
        const StatRangeEntry& entry = *item_entry.entry;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (line_matched[i]) continue;
            if (strip_leading_color_codes(lines[i]) == expected) {
                lines[i] += " [" + std::to_string(entry.min_val) + "-" +
                            std::to_string(entry.max_val) + "]";
                line_matched[i] = true;
                item_entry.matched = true;
                any_matched = true;
                return true;
            }
        }
        return false;
    };

    auto try_match_pass = [&](uint8_t use_dgrp) {
        if (!can_format_inline) return;
        for (auto& item_entry : prepared) {
            if (item_entry.matched || !item_entry.row) continue;
            const StatRangeEntry& entry = *item_entry.entry;
            char formatted_buf[256] = {};
            if (fn_format(item, item_entry.row, item_entry.scaled, static_cast<uint32_t>(entry.param),
                          use_dgrp, formatted_buf, kDefaultFormatFunc) == 0 ||
                formatted_buf[0] == '\0') {
                continue;
            }
            formatted_buf[sizeof(formatted_buf) - 1] = '\0';
            (void)try_match_expected(item_entry, formatted_buf);
        }
    };

    try_match_pass(0);
    try_match_pass(1);

    if (can_localize) {
        for (auto& item_entry : prepared) {
            if (item_entry.matched) continue;
            const StatRangeEntry& entry = *item_entry.entry;
            if (entry.stat_id != kStatItemMinDamagePercent) continue;
            int32_t max_ed = entry.rolled;
            if (!read_item_property_stat(item, kStatItemMaxDamagePercent, 0, max_ed)) continue;
            if (entry.rolled == 0 && max_ed == 0) continue;

            char formatted_buf[256] = {};
            if (max_ed == entry.rolled) {
                const int32_t vals[1] = {entry.rolled};
                if (format_int_template(try_localize("strModEnhancedDamage"), vals, 1,
                                        formatted_buf, sizeof(formatted_buf))) {
                    (void)try_match_expected(item_entry, formatted_buf);
                }
            } else {
                const int32_t range_vals[2] = {entry.rolled, max_ed};
                if (format_int_template(try_localize("strModEnhancedDamageRange"), range_vals, 2,
                                        formatted_buf, sizeof(formatted_buf))) {
                    (void)try_match_expected(item_entry, formatted_buf);
                }
                if (!item_entry.matched && entry.rolled != 0 && max_ed != 0) {
                    const int32_t single_vals[1] = {entry.rolled};
                    if (format_int_template(try_localize("strModEnhancedDamage"), single_vals, 1,
                                            formatted_buf, sizeof(formatted_buf))) {
                        (void)try_match_expected(item_entry, formatted_buf);
                    }
                }
            }
        }
    }

    if (!any_matched) return tooltip_text;

    std::string out;
    out.reserve(tooltip_text.size() + 64);
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) out.append(nl.data(), nl.size());
        out += lines[i];
    }
    return out;
}

} // namespace ol::cr::items
