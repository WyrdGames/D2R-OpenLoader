/*
 * items.cpp — Group 08 (Items, inventory and tooltips) clean-room compat.
 * 28 exports, registered via ol_cr_register_items.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "openloader/compat/d2rcore_seam.h"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_field.hpp"
#include "openloader/compat/d2rcore_record.hpp"
#include "items_types.h"
#include "item_stat_ranges.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace ol::cr::items;

// Export 1223 has no original and runs at every start, so start-up requires its bindings.
#define OL_CR_DESC_ORDER_NEEDS \
    {"game.field.tables.item_stat_cost_count", OL_CR_BIND_FIELD}, \
    {"game.field.tables.item_stat_cost_data", OL_CR_BIND_FIELD}, \
    {"game.field.tables.item_stat_desc_order", OL_CR_BIND_FIELD}, \
    {"game.field.item_stat_cost.desc_func", OL_CR_BIND_FIELD}, \
    {"game.field.item_stat_cost.desc_priority", OL_CR_BIND_FIELD}, \
    {"game.const.item_stat_cost_row_size", OL_CR_BIND_CONST}, \
    {"game.fn.stat_desc_order_resize", OL_CR_BIND_FN},

static const ol_cr_required_binding_t kDescOrderNeeds[] = {OL_CR_DESC_ORDER_NEEDS {nullptr, OL_CR_BIND_FN}};

// Start-up also requires the fields of the exports with no original to fall back on, the panel message and the session and unit flags the group reads.
extern "C" const ol_cr_required_binding_t ol_cr_items_required[] = {
    {"game.field.string_view.data", OL_CR_BIND_FIELD},
    {"game.field.unique_record.carry_one_group", OL_CR_BIND_FIELD},
    {"game.field.item_data.flags", OL_CR_BIND_FIELD},
    {"game.fn.ui_name_token_init", OL_CR_BIND_FN},
    {"game.fn.ui_message_build", OL_CR_BIND_FN},
    {"game.fn.ui_message_set_argument", OL_CR_BIND_FN},
    {"game.fn.ui_message_post", OL_CR_BIND_FN},
    {"game.fn.ui_free_block", OL_CR_BIND_FN},
    {"game.var.session", OL_CR_BIND_VAR},
    {"game.field.ui_message.argument", OL_CR_BIND_FIELD},
    {"game.field.unit.flags2", OL_CR_BIND_FIELD},
    {"game.field.session.role", OL_CR_BIND_FIELD},
    {"game.const.ui_name_token_size", OL_CR_BIND_CONST},
    {"game.const.ui_message_size", OL_CR_BIND_CONST},
    {"game.const.unit_flag_dead", OL_CR_BIND_CONST},
    {"game.const.unit_flag_pending_removal", OL_CR_BIND_CONST},
    {"game.const.session_role_listen_bit", OL_CR_BIND_CONST},
    {"game.const.session_role_offline", OL_CR_BIND_CONST},
    OL_CR_DESC_ORDER_NEEDS
    /* The game's original of every wrapper export: with one unbound, the host does not attach. */
    {"game.fn.original_ActivateBeltItem", OL_CR_BIND_FN},
    {"game.fn.original_ActivateInventoryGridWidget", OL_CR_BIND_FN},
    {"game.fn.original_BuildItemTooltipWithStatRanges", OL_CR_BIND_FN},
    {"game.fn.original_DispatchWidgetTooltipWithStatRangeHint", OL_CR_BIND_FN},
    {"game.fn.original_DrawInventoryGridItemPlacement", OL_CR_BIND_FN},
    {"game.fn.original_FormatItemEligibilityNotice", OL_CR_BIND_FN},
    {"game.fn.original_GetItemName", OL_CR_BIND_FN},
    {"game.fn.original_PersistChronicleRewardSelection", OL_CR_BIND_FN},
    {"game.fn.original_PickupItemFromInventoryGridWidget", OL_CR_BIND_FN},
    {"game.fn.original_PutItemInInventoryGridWidget", OL_CR_BIND_FN},
    {"game.fn.original_ReceiveChronicleUpdateWithRewardRestore", OL_CR_BIND_FN},
    {"game.fn.original_RelocateItemInLocationModel", OL_CR_BIND_FN},
    {"game.fn.original_ResolveCustomPlayerPageInventoryRecordId", OL_CR_BIND_FN},
    {"game.fn.original_ResolveInventoryGridInfo", OL_CR_BIND_FN},
    {"game.fn.original_UpdateInventoryItemControllerLegend", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

namespace {

/* ================================================================
 * Binding layer
 * ================================================================ */

const ol_cr_bindings_t* g_b = nullptr;

/* The pluginsdk group's CanEquipItemPair (ordinal 2003), registered before this group. */
using CanEquipItemPairFn = bool(void*, void*, void*, int32_t, uint32_t);
CanEquipItemPairFn* g_can_equip_item_pair = nullptr;

template <typename F>
F* BFn(const char* n) {
    return reinterpret_cast<F*>(ol_cr_bindings_get_fn(g_b, n));
}
void* BVar(const char* n) { return ol_cr_bindings_get_var(g_b, n); }
ol::cr::Field BFld(const char* n) { return ol::cr::find_field(g_b, n); }
intptr_t BCst(const char* n) { return ol_cr_bindings_get_const(g_b, n); }

template <typename T>
T& F_(void* p, intptr_t off) {
    return *reinterpret_cast<T*>(reinterpret_cast<char*>(p) + off);
}
template <typename T>
const T& CF_(const void* p, intptr_t off) {
    return *reinterpret_cast<const T*>(reinterpret_cast<const char*>(p) + off);
}

uint8_t DataVersion(void* unit) {
    return F_<uint8_t>(unit, BFld("game.field.unit.data_version"));
}

/* Bindings an export needs before it may touch game memory */
const ol_cr_required_binding_t kChronicleRestoreNeeds[] = {
    {"game.field.chronicle_update.kind", OL_CR_BIND_FIELD},
    {"game.field.chronicle_update.unit_id", OL_CR_BIND_FIELD},
    {"game.field.unit.data", OL_CR_BIND_FIELD},
    {"game.field.unit.data_version", OL_CR_BIND_FIELD},
    {"game.field.player_data.chronicle_reward_state", OL_CR_BIND_FIELD},
    {"game.field.cmd_chronicle_reward.opcode", OL_CR_BIND_FIELD},
    {"game.field.cmd_chronicle_reward.state", OL_CR_BIND_FIELD},
    {"game.field.cmd_chronicle_reward.value", OL_CR_BIND_FIELD},
    {"game.field.cmd_chronicle_reward.flag", OL_CR_BIND_FIELD},
    {"game.const.chronicle_update_kind_reward", OL_CR_BIND_CONST},
    {"game.const.data_version_rotw", OL_CR_BIND_CONST},
    {"game.const.cmd_chronicle_reward_size", OL_CR_BIND_CONST},
    {"game.const.cmd_chronicle_reward_opcode", OL_CR_BIND_CONST},
    {nullptr, OL_CR_BIND_FN},
};

const ol_cr_required_binding_t kUnitStateNeeds[] = {
    {"game.const.unit_flag_dead", OL_CR_BIND_CONST},
    {"game.const.unit_flag_pending_removal", OL_CR_BIND_CONST},
    {nullptr, OL_CR_BIND_FN},
};

const ol_cr_required_binding_t kLegendPromptNeeds[] = {
    {"game.field.legend_entry.button", OL_CR_BIND_FIELD},
    {"game.field.legend_entry.count", OL_CR_BIND_FIELD},
    {"game.field.legend_entry.text", OL_CR_BIND_FIELD},
    {"game.field.string.data", OL_CR_BIND_FIELD},
    {"game.field.string.size", OL_CR_BIND_FIELD},
    {"game.field.string.capacity", OL_CR_BIND_FIELD},
    {"game.field.string.inline_buffer", OL_CR_BIND_FIELD},
    {"game.const.legend_entry_size", OL_CR_BIND_CONST},
    {"game.const.string_inline_capacity", OL_CR_BIND_CONST},
    {"game.const.allocator_free_slot", OL_CR_BIND_CONST},
    {"game.fn.string_assign", OL_CR_BIND_FN},
    {"game.fn.ui_legend_add", OL_CR_BIND_FN},
    {"game.fn.default_allocator", OL_CR_BIND_FN},
    {nullptr, OL_CR_BIND_FN},
};

ol::cr::UnboundLog g_unbound;

bool Ready(const char* exportName, std::initializer_list<ol::cr::Field> fields) {
    return g_unbound.ready(exportName, fields, BFn<void(const char*)>("core.log.error"));
}

bool Ready(const char* exportName, const ol_cr_required_binding_t* needs) {
    for (; needs->name; ++needs) {
        if (ol_cr_bindings_is_bound(g_b, needs->name, needs->kind)) continue;
        g_unbound.report(exportName, needs->name, BFn<void(const char*)>("core.log.error"));
        return false;
    }
    return true;
}

/* ================================================================
 * TLS state
 * ================================================================ */

struct PropOverlay { void* from = nullptr; void* to = nullptr; };

thread_local bool        tls_inactive_charm_pending = false;
thread_local PropOverlay tls_property_overlay{};

bool    g_ranges_legend_active  = false;
bool    g_ranges_legend_touched = false;
int32_t g_ranges_legend_glyph   = 0;

struct ScopedPropertyOverlay {
    PropOverlay prev_;
    ScopedPropertyOverlay(void* from, void* to) : prev_(tls_property_overlay) {
        tls_property_overlay = (from && to) ? PropOverlay{from, to} : PropOverlay{};
    }
    ~ScopedPropertyOverlay() { tls_property_overlay = prev_; }
    ScopedPropertyOverlay(const ScopedPropertyOverlay&) = delete;
    ScopedPropertyOverlay& operator=(const ScopedPropertyOverlay&) = delete;
};

/* ================================================================
 * Tooltip cache (per-thread, §7.7)
 * ================================================================ */

constexpr size_t kMaxTooltipCacheEntries = 64;

struct CacheEntry {
    std::string     text;
    void*           item        = nullptr;
    bool            hint        = false;
    bool            show_ranges = false;
    ItemRangeResult ranges{};
};

thread_local std::vector<CacheEntry> tc;

std::string_view ExtractGameStringText(const void* gameStr) {
    if (!gameStr || !ol_cr_bindings_is_bound(g_b, "game.field.string.data", OL_CR_BIND_FIELD))
        return {};
    const char* data = CF_<const char*>(gameStr, BFld("game.field.string.data"));
    if (!data) return {};
    if (ol_cr_bindings_is_bound(g_b, "game.field.string.size", OL_CR_BIND_FIELD)) {
        const uint64_t len = CF_<uint64_t>(gameStr, BFld("game.field.string.size"));
        return len > 0 ? std::string_view(data, static_cast<size_t>(len)) : std::string_view{};
    }
    return *data ? std::string_view(data) : std::string_view{};
}

void tooltip_cache_record(void* item, std::string_view text, bool hint,
                          bool show_ranges = false,
                          ItemRangeResult ranges = {}) {
    if (text.empty()) return;
    std::string key(text);
    for (auto& e : tc) {
        if (e.text == key) {
            e.item        = item;
            e.hint        = hint;
            e.show_ranges = show_ranges;
            e.ranges      = std::move(ranges);
            return;
        }
    }
    if (tc.size() >= kMaxTooltipCacheEntries) {
        tc.erase(tc.begin());
    }
    tc.push_back({std::move(key), item, hint, show_ranges, std::move(ranges)});
}

struct CacheLookup {
    bool            found       = false;
    void*           item        = nullptr;
    bool            hint        = false;
    bool            show_ranges = false;
    ItemRangeResult ranges{};
};

CacheLookup tooltip_cache_lookup(const char* displayed) {
    if (!displayed) return {};
    for (auto it = tc.rbegin(); it != tc.rend(); ++it) {
        if (!it->text.empty() &&
            std::strncmp(it->text.c_str(), displayed, it->text.size()) == 0)
            return {true, it->item, it->hint, it->show_ranges, it->ranges};
    }
    return {};
}

/* ================================================================
 * Chronicle table (§5)
 * ================================================================ */

struct ChronicleEntry {
    const char* const_name_category;
    const char* const_name_state;
    const char* profile_key;
};

static const ChronicleEntry kChronicle[] = {
    {"game.const.chronicle_category_uniques",
     "game.const.state_chronicle_uniques_reward",
     "Uniques Reward"},
    {"game.const.chronicle_category_sets",
     "game.const.state_chronicle_sets_reward",
     "Sets Reward"},
    {"game.const.chronicle_category_runewords",
     "game.const.state_chronicle_runewords_reward",
     "Runewords Reward"},
};

/* ================================================================
 * Helpers (§0, §8)
 * ================================================================ */

const char* TryLocalize(const char* key) {
    auto fn = BFn<const char*(const char*, const char*, bool)>(
                  "game.fn.string_lookup_by_key");
    if (!fn || !key || key[0] == '\0') return nullptr;
    const char* r = fn("d2r", key, true);
    if (!r || r[0] == '\0') return nullptr;
    auto** missing = static_cast<const char**>(BVar("game.var.missing_string_text"));
    if (missing && *missing && (r == *missing || std::strcmp(r, *missing) == 0))
        return nullptr;
    return r;
}

const char* Localize(const char* key) {
    if (const char* r = TryLocalize(key)) return r;
    if (!BFn<const char*(const char*, const char*, bool)>("game.fn.string_lookup_by_key"))
        return "";
    auto** p = static_cast<const char**>(BVar("game.var.missing_string_text"));
    return (p && *p) ? *p : "";
}

const char* ResolveTooltipNewline() {
    const char* r = TryLocalize("newline");
    return r ? r : "\n";
}

constexpr size_t kMaxFormatFieldWidth = 64;

bool IsValidSingleIntFormat(const char* fmt) {
    if (!fmt || fmt[0] == '\0') return false;
    int int_specs = 0;
    for (const char* p = fmt; *p != '\0'; ++p) {
        if (*p != '%') continue;
        ++p;
        if (*p == '%') continue;
        bool signed_only_flag = false;
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '0') {
            if (*p == '+' || *p == ' ') signed_only_flag = true;
            ++p;
        }
        size_t width = 0;
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + static_cast<size_t>(*p - '0');
            if (width > kMaxFormatFieldWidth) return false;
            ++p;
        }
        if (*p == 'u') {
            if (signed_only_flag) return false;
        } else if (*p != 'd' && *p != 'i') {
            return false;
        }
        if (++int_specs > 1) return false;
    }
    return int_specs == 1;
}

bool FormatOptionalSingleString(const char* fmt, const char* arg, char* out, size_t out_cap) {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!fmt || fmt[0] == '\0') return false;

    const size_t limit = out_cap - 1;
    size_t pos = 0;
    auto push_char = [&](char c) {
        if (pos < limit) out[pos++] = c;
    };
    auto fail = [&]() {
        out[0] = '\0';
        return false;
    };

    int str_specs = 0;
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
        bool left_align = false;
        if (*p == '-') {
            left_align = true;
            ++p;
        }
        size_t width = 0;
        if (*p >= '1' && *p <= '9') {
            while (*p >= '0' && *p <= '9') {
                width = width * 10 + static_cast<size_t>(*p - '0');
                if (width > kMaxFormatFieldWidth) return fail();
                ++p;
            }
        }
        if (*p != 's') return fail();
        if (++str_specs > 1) return fail();

        const char* s = arg ? arg : "";
        const size_t slen = std::strlen(s);
        const size_t pad = (width > slen) ? (width - slen) : 0;
        if (!left_align) {
            for (size_t i = 0; i < pad; ++i) push_char(' ');
        }
        for (size_t i = 0; i < slen; ++i) push_char(s[i]);
        if (left_align) {
            for (size_t i = 0; i < pad; ++i) push_char(' ');
        }
    }
    out[pos] = '\0';
    return true;
}

size_t EncodeUtf8Codepoint(uint32_t cp, char (&out)[5]) {
    size_t n = 0;
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        n = 0;
    } else if (cp < 0x80u) {
        out[n++] = static_cast<char>(cp);
    } else if (cp < 0x800u) {
        out[n++] = static_cast<char>(0xC0u | (cp >> 6));
        out[n++] = static_cast<char>(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000u) {
        out[n++] = static_cast<char>(0xE0u | (cp >> 12));
        out[n++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
        out[n++] = static_cast<char>(0x80u | (cp & 0x3Fu));
    } else {
        out[n++] = static_cast<char>(0xF0u | (cp >> 18));
        out[n++] = static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
        out[n++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
        out[n++] = static_cast<char>(0x80u | (cp & 0x3Fu));
    }
    out[n] = '\0';
    return n;
}

void FormatDefaultGroundSockets(char* buf, size_t cap, int32_t sockets) {
    constexpr uint32_t kDefaultColorEscape = 0xE07Eu;
    uint32_t cp = kDefaultColorEscape;
    if (ol_cr_bindings_is_bound(g_b, "game.const.text_color_escape", OL_CR_BIND_CONST)) {
        intptr_t bound = BCst("game.const.text_color_escape");
        cp = (bound > 0 && bound <= 0x10FFFF) ? static_cast<uint32_t>(bound) : 0u;
    }
    char esc[5] = {};
    if (EncodeUtf8Codepoint(cp, esc) == 0) {
        std::snprintf(buf, cap, " [+%d]", static_cast<int>(sockets));
    } else {
        std::snprintf(buf, cap, " %s0[%s4+%d%s0]", esc, esc, static_cast<int>(sockets), esc);
    }
}

void* LocalPlayer() {
    auto idx = BFn<int32_t()>("game.fn.client_local_player_index");
    auto byIdx = BFn<void*(int32_t)>("game.fn.client_player_by_index");
    if (!idx || !byIdx) return nullptr;
    return byIdx(idx());
}

enum { kKeyboardMouse = 0, kController = 1 };

int InputSource() {
    auto** rui = static_cast<void**>(BVar("game.var.root_ui"));
    if (rui && *rui && Ready("InputSource", {BFld("game.field.root_ui.input_source")})) {
        int32_t src = F_<int32_t>(*rui, BFld("game.field.root_ui.input_source"));
        if (src == BCst("game.const.input_source_controller"))
            return kController;
    }
    return kKeyboardMouse;
}

RangeAnalyzerFn g_range_analyzer = &ol::cr::items::DefaultAnalyseItemRanges;

StatRangeAnalysis AnalyseItemRanges(void* item) {
    return g_range_analyzer ? g_range_analyzer(item) : StatRangeAnalysis{};
}

bool AnalyseRanges(void* item) { return AnalyseItemRanges(item).has_ranges; }

bool IsControllerRightTriggerHeld() {
    auto btnDown = BFn<bool(void*, uint32_t, uint32_t)>("game.fn.input_controller_button_down");
    auto curCtrl = BFn<void*()>("game.fn.input_current_controller");
    auto idxFn   = BFn<int32_t()>("game.fn.client_local_player_index");
    if (!btnDown || !curCtrl || !idxFn ||
        !ol_cr_bindings_is_bound(g_b, "game.const.button_right_trigger", OL_CR_BIND_CONST)) {
        return false;
    }
    void* ctrl = curCtrl();
    if (!ctrl) return false;
    const int32_t idx = idxFn();
    if (idx < 0 || idx >= 8) return false;
    const uint32_t rtMask = static_cast<uint32_t>(BCst("game.const.button_right_trigger"));
    if (rtMask == 0) return false;
    return btnDown(ctrl, static_cast<uint32_t>(idx), rtMask);
}

bool IsKeyboardShiftHeld() {
    auto keyDown = BFn<bool(intptr_t)>("game.fn.input_key_down");
    if (!keyDown || !ol_cr_bindings_is_bound(g_b, "game.const.vk_shift", OL_CR_BIND_CONST)) {
        return false;
    }
    const int32_t vk = static_cast<int32_t>(BCst("game.const.vk_shift"));
    if (vk == 0) return false;
    return keyDown(static_cast<intptr_t>(vk));
}

bool IsStatRangeModifierHeld() {
    if (InputSource() == kController) return IsControllerRightTriggerHeld();
    return IsKeyboardShiftHeld();
}

ItemSettings GetSettings() {
    auto fn = BFn<ItemSettings()>("svc.settings.items");
    if (fn) return fn();
    return {false, false, true, true};
}

/* ================================================================
 * Service call helpers
 * ================================================================ */

GridClass SvcClassifyGrid(void* grid, GridClaim* out) {
    auto fn = BFn<uint32_t(void*, GridClaim*)>("svc.panel.classify_grid_widget");
    if (!fn) { if (out) *out = {}; return kNative; }
    return static_cast<GridClass>(fn(grid, out));
}

InvResult SvcResolvePage(uint64_t owner, uint64_t page, ResolvedPage* out) {
    auto fn = BFn<uint32_t(uint64_t, uint64_t, ResolvedPage*)>(
                  "svc.inventory.resolve_page");
    if (!fn) return kUnavailable;
    return static_cast<InvResult>(fn(owner, page, out));
}

uint32_t SvcApplyPageGrid(void* grid, const ResolvedPage* p) {
    auto fn = BFn<uint32_t(void*, const ResolvedPage*)>(
                  "svc.panel.apply_page_grid");
    return fn ? fn(grid, p) : 1u;
}

InvResult SvcLocalPageMove(uint64_t owner, uint64_t page, uint32_t kind,
                           uint32_t x, uint32_t y) {
    auto fn = BFn<uint32_t(uint64_t, uint64_t, uint32_t, uint32_t, uint32_t)>(
                  "svc.inventory.local_page_move");
    if (!fn) return kUnavailable;
    return static_cast<InvResult>(fn(owner, page, kind, x, y));
}

void RaiseRefusal(void* player) {
    auto fb = BFn<void(int32_t, int32_t, intptr_t)>("game.fn.client_unit_feedback");
    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (!fb || !gt || !player || !Ready("RaiseRefusal", {BFld("game.field.unit.id")})) return;
    int32_t uid = F_<int32_t>(player, BFld("game.field.unit.id"));
    int32_t utype = gt(player);
    fb(uid, utype, BCst("game.const.unit_feedback_refused"));
}

/* ================================================================
 * CustomPageGridActivate (§8.2)
 * Returns: 0 = not handled, 1 = handled.
 * ================================================================ */

int CustomPageGridActivate(void* grid, uint64_t cell) {
    GridClaim claim{};
    GridClass k = SvcClassifyGrid(grid, &claim);
    bool ctrl = false;
    {
        auto fn = BFn<bool(intptr_t)>("game.fn.input_key_down");
        if (fn) ctrl = fn(BCst("game.const.vk_control"));
    }

    if (k == kNative) return 0;
    if (k == kOrphan) return 1;

    int32_t x = static_cast<int32_t>(cell & 0xFFFFFFFF);
    int32_t y = static_cast<int32_t>((cell >> 32) & 0xFFFFFFFF);

    if (k == kBound) {
        if (!grid || x < 0 || y < 0) return 1;
        ResolvedPage rp{};
        if (SvcResolvePage(claim.owner, claim.page, &rp) != kSuccess) return 1;
        if (static_cast<uint32_t>(x) >= rp.w || static_cast<uint32_t>(y) >= rp.h) return 1;
        if (SvcApplyPageGrid(grid, &rp) != 0) return 1;

        if (ctrl && claim.set) {
            auto fn = BFn<uint32_t(uint64_t, uint64_t, int32_t, int32_t)>(
                          "svc.inventory.move_page_to_stock");
            if (fn) {
                auto r = static_cast<InvResult>(fn(claim.owner, claim.page, x, y));
                if (r == kPolicyRejected) RaiseRefusal(rp.player);
            }
        } else {
            uint32_t kind;
            auto gi = BFn<void*(void*)>("game.fn.unit_get_inventory");
            auto ci = BFn<void*(void*)>("game.fn.inventory_get_cursor_item");
            void* inv = (gi && rp.player) ? gi(rp.player) : nullptr;
            void* cur = (ci && inv) ? ci(inv) : nullptr;
            kind = (!inv || !cur) ? kPageToCursor : kCursorToPage;
            InvResult r = SvcLocalPageMove(claim.owner, claim.page, kind,
                                           static_cast<uint32_t>(x),
                                           static_cast<uint32_t>(y));
            if (r == kPolicyRejected) RaiseRefusal(rp.player);
        }
        return 1;
    }

    /* NativeWhileBound */
    if (!ctrl || !grid || x < 0 || y < 0) return 0;
    if (!claim.set || !claim.grid) return 0;
    if (!Ready("ActivateInventoryGridWidget",
               {BFld("game.field.grid_widget.columns"), BFld("game.field.grid_widget.rows")}))
        return 0;
    {
        int32_t gc = F_<int32_t>(grid, BFld("game.field.grid_widget.columns"));
        int32_t gr = F_<int32_t>(grid, BFld("game.field.grid_widget.rows"));
        if (x >= gc || y >= gr) return 0;
    }
    ResolvedPage rp{};
    if (SvcResolvePage(claim.owner, claim.page, &rp) != kSuccess) return 0;
    {
        auto gap = BFn<bool(void*, const ResolvedPage*)>(
                       "svc.panel.grid_accepts_page");
        if (!gap || !gap(grid, &rp)) return 0;
    }
    if (SvcApplyPageGrid(claim.grid, &rp) != 0) return 0;
    {
        auto fn = BFn<uint32_t(uint64_t, uint64_t, int32_t, int32_t)>(
                      "svc.inventory.move_stock_to_page");
        if (fn) {
            auto r = static_cast<InvResult>(fn(claim.owner, claim.page, x, y));
            if (r == kPolicyRejected) RaiseRefusal(rp.player);
        }
    }
    return 1;
}

/* ================================================================
 * PageGridMove (§8.3)
 * ================================================================ */

InvResult PageGridMove(GridClaim* claim, void* grid, const int32_t* cell,
                       uint32_t kind) {
    if (!grid || !cell) return kUnavailable;
    int32_t x = cell[0], y = cell[1];
    if (x < 0 || y < 0) return kUnavailable;
    ResolvedPage rp{};
    if (SvcResolvePage(claim->owner, claim->page, &rp) != kSuccess)
        return kUnavailable;
    if (static_cast<uint32_t>(x) >= rp.w || static_cast<uint32_t>(y) >= rp.h)
        return kUnavailable;
    if (SvcApplyPageGrid(grid, &rp) != 0)
        return kUnavailable;
    InvResult r = SvcLocalPageMove(claim->owner, claim->page, kind,
                                   static_cast<uint32_t>(x),
                                   static_cast<uint32_t>(y));
    if (r == kPolicyRejected) RaiseRefusal(rp.player);
    return r;
}

/* ================================================================
 * ConfirmCustomPagePlacement (§3.6)
 * ================================================================ */

bool ConfirmCustomPagePlacement(void* item, const void* location,
                                bool commit) {
    auto gt  = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    auto gid = BFn<void*(void*)>("game.fn.item_get_data");
    auto gm  = BFn<int32_t(const void*)>("game.fn.unit_get_mode");
    auto gi  = BFn<void*(void*)>("game.fn.unit_get_inventory");
    auto hs  = BFn<bool(void*, intptr_t)>("game.fn.unit_has_state");
    auto gl  = BFn<void(void*, void*)>("game.fn.item_get_location");
    auto fp  = BFn<void*(void*, int32_t, int32_t, int32_t*, int32_t*, int32_t, uint8_t)>(
                   "game.fn.inventory_find_placement");

    intptr_t TItem      = BCst("game.const.unit_type_item");
    intptr_t TPlayer    = BCst("game.const.unit_type_player");
    intptr_t MStored    = BCst("game.const.item_mode_stored");
    intptr_t BLNone     = BCst("game.const.body_loc_none");
    intptr_t PCustom    = BCst("game.const.item_page_custom");
    intptr_t FDead      = BCst("game.const.unit_flag_dead");
    intptr_t FPending   = BCst("game.const.unit_flag_pending_removal");
    intptr_t SRelBlock  = BCst("game.const.state_relocation_blocked");
    intptr_t DVClassic  = BCst("game.const.data_version_classic");
    intptr_t DVLod      = BCst("game.const.data_version_lod");
    intptr_t DVRotw     = BCst("game.const.data_version_rotw");
    intptr_t SRoleBit   = BCst("game.const.session_role_listen_bit");
    intptr_t SRoleOff   = BCst("game.const.session_role_offline");
    intptr_t ILKStored  = BCst("game.const.item_location_kind_stored");
    intptr_t LocSize    = BCst("game.const.item_location_size");

    auto acq = BFn<PageUse()>("svc.inventory.acquire_page_use");
    auto rel = BFn<void(PageUse)>("svc.inventory.release_page_use");
    auto puv = BFn<bool(PageUse)>("svc.inventory.page_use_valid");
    auto pco = BFn<bool(void*, PageUse, int32_t*, int32_t*)>(
                   "svc.inventory.page_cell_of");
    auto psn = BFn<bool(void*, PageUse, ItemList*)>(
                   "svc.inventory.page_snapshot");
    auto psc = BFn<bool(void*, const ItemList*)>(
                   "svc.inventory.page_snapshot_consistent");

    /* 1. Request */
    if (!Ready("RelocateItemInLocationModel",
               {BFld("game.field.item_data.body_location"), BFld("game.field.item_data.page"),
                BFld("game.field.item_data.owner_inventory"), BFld("game.field.inventory.is_valid"),
                BFld("game.field.inventory.cursor_item"), BFld("game.field.inventory.node_list"),
                BFld("game.field.inventory.first_node"), BFld("game.field.inventory.owner"),
                BFld("game.field.unit.flags2"), BFld("game.field.unit.data_version"),
                BFld("game.field.session.role"), BFld("game.field.item_location.kind"),
                BFld("game.field.item_location.page"), BFld("game.field.item_location.x"),
                BFld("game.field.item_location.y"), BFld("game.field.item_location.body_location")}) ||
        !Ready("RelocateItemInLocationModel", kUnitStateNeeds))
        return false;
    if (!gt || !gid) return false;
    if (gt(item) != TItem) return false;
    void* idata = gid(item);
    if (!idata || !location || !commit) return false;

    /* 2. Item state */
    if (!gm || gm(item) != MStored) return false;
    if (F_<uint8_t>(idata, BFld("game.field.item_data.body_location")) != BLNone)
        return false;
    if (F_<uint8_t>(idata, BFld("game.field.item_data.page")) != static_cast<uint8_t>(PCustom))
        return false;

    /* 3. Owner */
    void* inv = F_<void*>(idata, BFld("game.field.item_data.owner_inventory"));
    if (!inv) return false;
    if (!F_<int32_t>(inv, BFld("game.field.inventory.is_valid"))) return false;
    if (F_<void*>(inv, BFld("game.field.inventory.cursor_item")) == item) return false;
    void* nl = F_<void*>(inv, BFld("game.field.inventory.node_list"));
    if (nl && !F_<void*>(inv, BFld("game.field.inventory.first_node")))
        return false;
    void* owner = F_<void*>(inv, BFld("game.field.inventory.owner"));
    if (!owner || gt(owner) != TPlayer) return false;
    if (!gi || gi(owner) != inv) return false;

    /* 4. Player state */
    uint32_t oflags = F_<uint32_t>(owner, BFld("game.field.unit.flags2"));
    if (oflags & static_cast<uint32_t>(FDead)) return false;
    if (hs && hs(owner, SRelBlock)) return false;
    uint8_t dv = DataVersion(owner);
    if (dv != DVClassic && dv != DVLod && dv != DVRotw) return false;
    const void* session = BVar("game.var.session");
    if (!session) return false;
    {
        int32_t role = CF_<int32_t>(session, BFld("game.field.session.role"));
        int32_t masked = role & ~static_cast<int32_t>(SRoleBit);
        if (masked != static_cast<int32_t>(SRoleOff)) return false;
    }

    /* 5. Page */
    if (!acq || !rel) return false;
    PageUse use = acq();
    if (use.is_none()) return false;
    auto release_guard = [&]() { if (rel) rel(use); };

    bool ok = (use.w >= 1 && use.w <= 16 && use.h >= 1 && use.h <= 16);
    if (!ok) { release_guard(); return false; }

    /* 6. Location */
    ol::cr::Field lkOff = BFld("game.field.item_location.kind");
    ol::cr::Field lpOff = BFld("game.field.item_location.page");
    ol::cr::Field lxOff = BFld("game.field.item_location.x");
    ol::cr::Field lyOff = BFld("game.field.item_location.y");
    ol::cr::Field lbOff = BFld("game.field.item_location.body_location");

    if (CF_<int32_t>(location, lkOff) != ILKStored) { release_guard(); return false; }
    if (CF_<uint8_t>(location, lpOff) != static_cast<uint8_t>(PCustom))
        { release_guard(); return false; }
    if (CF_<uint8_t>(location, lbOff) != BLNone) { release_guard(); return false; }
    uint16_t lx = CF_<uint16_t>(location, lxOff);
    uint16_t ly = CF_<uint16_t>(location, lyOff);
    if (lx >= use.w || ly >= use.h) { release_guard(); return false; }

    /* compare with current */
    std::vector<uint8_t> curBuf(static_cast<size_t>(LocSize), 0);
    void* cur = curBuf.data();
    if (gl) gl(cur, item);
    if (CF_<int32_t>(cur, lkOff) != CF_<int32_t>(location, lkOff) ||
        CF_<uint8_t>(cur, lpOff) != CF_<uint8_t>(location, lpOff) ||
        CF_<uint16_t>(cur, lxOff) != lx ||
        CF_<uint16_t>(cur, lyOff) != ly ||
        CF_<uint8_t>(cur, lbOff) != CF_<uint8_t>(location, lbOff))
        { release_guard(); return false; }

    /* 7. Grid */
    if (!pco || !psn || !psc) { release_guard(); return false; }
    int32_t cx = 0, cy = 0;
    if (!pco(item, use, &cx, &cy)) { release_guard(); return false; }
    ItemList list{};
    if (!psn(inv, use, &list)) { release_guard(); return false; }
    {
        uint32_t found = 0;
        for (uint32_t i = 0; i < list.count; ++i)
            if (list.items[i] == item) ++found;
        if (found != 1) { release_guard(); return false; }
    }
    if (!psc(inv, &list)) { release_guard(); return false; }
    if (F_<uint32_t>(owner, BFld("game.field.unit.flags2")) &
        static_cast<uint32_t>(FPending))
        { release_guard(); return false; }

    /* 8. Placement */
    if (!fp) { release_guard(); return false; }
    int32_t px = 0, py = 0;
    void* found_item = fp(inv, cx, cy, &px, &py,
                          INT32_MIN,
                          static_cast<uint8_t>(PCustom));
    if (found_item != item || px != cx || py != cy)
        { release_guard(); return false; }
    if (puv && !puv(use)) { release_guard(); return false; }

    release_guard();
    return true;
}

/* ================================================================
 * Export implementations
 * ================================================================ */

/* 2.1 GetItemName (1006) */
void GetItemName(void* item, char* name) {
    auto orig = BFn<void(void*, char*)>("game.fn.original_GetItemName");
    if (orig) orig(item, name);
    if (!name || !item) return;

    ItemSettings s = GetSettings();
    if (!s.show_ground_sockets) return;

    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (!gt || gt(item) != BCst("game.const.unit_type_item")) return;

    auto gid = BFn<void*(void*)>("game.fn.item_get_data");
    void* idata = gid ? gid(item) : nullptr;
    if (!idata) return;

    auto gm = BFn<int32_t(const void*)>("game.fn.unit_get_mode");
    int32_t mode = gm ? gm(item) : -1;
    intptr_t mGround   = BCst("game.const.item_mode_on_ground");
    intptr_t mDropping = BCst("game.const.item_mode_dropping");
    if (mode != mGround && mode != mDropping) return;

    if (!Ready("GetItemName", {BFld("game.field.item_data.quality"), BFld("game.field.item_data.flags")}))
        return;

    int32_t quality = F_<int32_t>(idata, BFld("game.field.item_data.quality"));
    intptr_t qNormal   = BCst("game.const.item_quality_normal");
    intptr_t qSuperior = BCst("game.const.item_quality_superior");
    if (quality != qNormal && quality != qSuperior) return;

    uint32_t flags = F_<uint32_t>(idata, BFld("game.field.item_data.flags"));
    if (flags & static_cast<uint32_t>(BCst("game.const.item_flag_runeword"))) return;

    auto gbs = BFn<int32_t(void*, intptr_t, int32_t)>("game.fn.unit_get_base_stat");
    int32_t n = gbs ? gbs(item, BCst("game.const.stat_num_sockets"), 0) : 0;
    if (n <= 0) return;

    intptr_t N = BCst("game.const.item_name_capacity");
    if (N <= 1) return;
    size_t cur = std::strlen(name);
    if (cur >= static_cast<size_t>(N - 1)) return;

    char buf[128] = {};
    const char* fmt = TryLocalize("d2rloader:D2RLoaderGroundSocketCount");
    if (IsValidSingleIntFormat(fmt)) {
        std::snprintf(buf, sizeof(buf), fmt, static_cast<int>(n));
    } else {
        FormatDefaultGroundSockets(buf, sizeof(buf), n);
    }
    if (buf[0] == '\0') return;
    size_t remaining = static_cast<size_t>(N) - cur - 1;
    if (remaining > 0) std::strncat(name, buf, remaining);
}

/* 2.2 BuildItemStatDescriptionOrder (1223)
 * The description order is a vector of 16-bit stat ids embedded in the
 * tables object. The game's own resize sizes it (and owns its storage);
 * the ids are then copied straight into its data. A row is listed when
 * its one-byte description function is set, and ordered by its 16-bit
 * priority. */
void BuildItemStatDescriptionOrder(void* tables) {
    if (!Ready("BuildItemStatDescriptionOrder", kDescOrderNeeds))
        return;
    uint64_t rows = CF_<uint64_t>(tables,
                        BFld("game.field.tables.item_stat_cost_count"));
    if (rows > 32768) {
        std::fprintf(stderr,
            "Cannot load ItemStatCost: the table exceeds 32,768 rows.\n");
        ol::cr::record::fatal_hard(1223, "Cannot load ItemStatCost: the table exceeds 32,768 rows.");
        std::abort();
    }

    const char* base = CF_<const char*>(tables,
                           BFld("game.field.tables.item_stat_cost_data"));
    intptr_t rowSz = BCst("game.const.item_stat_cost_row_size");
    intptr_t dfOff = BFld("game.field.item_stat_cost.desc_func");
    intptr_t dpOff = BFld("game.field.item_stat_cost.desc_priority");

    struct Entry { uint16_t id; int16_t prio; };
    std::vector<Entry> collected;
    collected.reserve(static_cast<size_t>(rows));
    for (uint64_t i = 0; i < rows && base; ++i) {
        const char* row = base + static_cast<intptr_t>(i) * rowSz;
        if (CF_<uint8_t>(row, dfOff) == 0) continue;
        collected.push_back({static_cast<uint16_t>(i), CF_<int16_t>(row, dpOff)});
    }

    std::stable_sort(collected.begin(), collected.end(),
        [](const Entry& a, const Entry& b) { return a.prio < b.prio; });

    void* desc_order = static_cast<char*>(tables) +
                       BFld("game.field.tables.item_stat_desc_order");
    BFn<void(void*, uint64_t)>("game.fn.stat_desc_order_resize")(
        desc_order, static_cast<uint64_t>(collected.size()));
    uint16_t* ids = *static_cast<uint16_t**>(desc_order);
    if (!ids) return;
    for (size_t i = 0; i < collected.size(); ++i) ids[i] = collected[i].id;
}

/* 3.1 ActivateInventoryGridWidget (1048) */
void ActivateInventoryGridWidget(void* grid, uint64_t cell) {
    auto uig = BFn<void*(void*, const uint64_t*)>("game.fn.ui_item_at_grid_cell");
    void* item = uig ? uig(grid, &cell) : nullptr;
    if (item) {
        auto diu = BFn<bool(void*, uint64_t, void*)>(
                       "svc.item_interaction.dispatch_inventory_use");
        if (diu && diu(grid, cell, item)) return;
    }
    if (CustomPageGridActivate(grid, cell)) return;
    auto orig = BFn<void(void*, uint64_t)>(
                    "game.fn.original_ActivateInventoryGridWidget");
    if (orig) orig(grid, cell);
}

/* 3.2 PutItemInInventoryGridWidget (1049) */
bool PutItemInInventoryGridWidget(void* grid, const int32_t* cell) {
    GridClaim claim{};
    GridClass k = SvcClassifyGrid(grid, &claim);
    if (k == kBound)
        return PageGridMove(&claim, grid, cell, kCursorToPage) == kSuccess;
    if (k == kOrphan) return false;
    auto orig = BFn<bool(void*, const int32_t*)>(
                    "game.fn.original_PutItemInInventoryGridWidget");
    return orig ? orig(grid, cell) : false;
}

/* 3.3 PickupItemFromInventoryGridWidget (1050) */
void PickupItemFromInventoryGridWidget(void* grid, const int32_t* cell) {
    GridClaim claim{};
    GridClass k = SvcClassifyGrid(grid, &claim);
    if (k == kBound) {
        PageGridMove(&claim, grid, cell, kPageToCursor);
        return;
    }
    if (k == kOrphan) return;
    auto orig = BFn<void(void*, const int32_t*)>(
                    "game.fn.original_PickupItemFromInventoryGridWidget");
    if (orig) orig(grid, cell);
}

/* 3.4 ResolveInventoryGridInfo (1046) */
uint64_t ResolveInventoryGridInfo(void* context, int32_t gridRecordId,
                                  void* variant, void* out) {
    constexpr int32_t kCustomId = INT32_MIN;
    if (gridRecordId != kCustomId) {
        auto orig = BFn<uint64_t(void*, int32_t, void*, void*)>(
                        "game.fn.original_ResolveInventoryGridInfo");
        return orig ? orig(context, gridRecordId, variant, out) : 0;
    }
    if (!out) return 2147483648ULL;
    intptr_t gis = BCst("game.const.grid_info_size");
    std::memset(out, 0, static_cast<size_t>(gis));
    uint32_t w = 0, h = 0;
    auto ngd = BFn<bool(uint32_t*, uint32_t*)>(
                   "svc.inventory.native_grid_dimensions");
    bool ok = ngd ? ngd(&w, &h) : false;
    if (ok && !Ready("ResolveInventoryGridInfo",
                     {BFld("game.field.grid_info.columns"), BFld("game.field.grid_info.rows")}))
        ok = false;
    if (ok) {
        F_<int32_t>(out, BFld("game.field.grid_info.columns")) =
            static_cast<int32_t>(w);
        F_<int32_t>(out, BFld("game.field.grid_info.rows")) =
            static_cast<int32_t>(h);
    }
    return ok ? 1 : 0;
}

/* 3.5 ResolveCustomPlayerPageInventoryRecordId (1055) */
int64_t ResolveCustomPlayerPageInventoryRecordId(void* unit, uint32_t page,
                                                 uint32_t variant) {
    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (gt && gt(unit) == BCst("game.const.unit_type_player") &&
        static_cast<uint8_t>(page) == static_cast<uint8_t>(BCst("game.const.item_page_custom")))
    {
        void* lp = LocalPlayer();
        if (lp && Ready("ResolveCustomPlayerPageInventoryRecordId", {BFld("game.field.unit.id")}) &&
            F_<int32_t>(unit, BFld("game.field.unit.id")) ==
                  F_<int32_t>(lp, BFld("game.field.unit.id")))
        {
            uint32_t w = 0, h = 0;
            auto ngd = BFn<bool(uint32_t*, uint32_t*)>(
                           "svc.inventory.native_grid_dimensions");
            if (ngd && ngd(&w, &h))
                return static_cast<int64_t>(2147483648LL);
        }
    }
    auto orig = BFn<int64_t(void*, uint32_t, uint32_t)>(
                    "game.fn.original_ResolveCustomPlayerPageInventoryRecordId");
    return orig ? orig(unit, page, variant) : 0;
}

/* 3.6 RelocateItemInLocationModel (1045) */
uint32_t RelocateItemInLocationModel(void* model, void* item,
                                     const void* location, bool commit) {
    if (model && ConfirmCustomPagePlacement(item, location, commit))
        return 1;
    auto orig = BFn<uint32_t(void*, void*, const void*, bool)>(
                    "game.fn.original_RelocateItemInLocationModel");
    return orig ? orig(model, item, location, commit) : 0;
}

/* 3.7 ActivateBeltItem (1371) */
void ActivateBeltItem(void* context, uint32_t beltSlot, uint8_t flag) {
    /* The game's lookup reads the local player's id and type from the
     * object it is given; D2RCore passes 1371's context through. */
    auto clpu = BFn<void*(void*)>("game.fn.client_local_player_unit");
    void* player = clpu ? clpu(context) : nullptr;
    if (player && beltSlot < static_cast<uint32_t>(
                    BCst("game.const.belt_slot_count")))
    {
        auto gui = BFn<void*(void*)>("game.fn.unit_get_inventory");
        auto gbi = BFn<void*(void*, uint32_t)>(
                       "game.fn.inventory_get_belt_item");
        void* inv = gui ? gui(player) : nullptr;
        void* item = (gbi && inv) ? gbi(inv, beltSlot) : nullptr;
        if (item) {
            auto dbu = BFn<bool(void*, void*, uint32_t)>(
                           "svc.item_interaction.dispatch_belt_use");
            if (dbu && dbu(player, item, beltSlot)) return;
        }
    }
    auto orig = BFn<void(void*, uint32_t, uint8_t)>(
                    "game.fn.original_ActivateBeltItem");
    if (orig) orig(context, beltSlot, flag);
}

/* 4.1 CheckInventoryItemRequirementsForDisplay (1053) */
int32_t CheckInventoryItemRequirementsForDisplay(
    void* item, void* unit, void* context, void* detail,
    uint64_t extra1, uint64_t extra2, int32_t bodyLocation)
{
    tls_inactive_charm_pending = false;
    auto cr = BFn<int32_t(void*, void*, void*, void*, uint64_t, uint64_t,
                           int32_t)>("game.fn.item_check_requirements");
    int32_t r = cr ? cr(item, unit, context, detail, extra1, extra2,
                        bodyLocation) : 0;
    if (item && r != 0) {
        auto gp = BFn<uint8_t(void*)>("game.fn.item_get_page");
        auto it = BFn<bool(void*, intptr_t)>("game.fn.item_is_type");
        auto ca = BFn<bool(uint8_t)>("svc.inventory.charm_container_active");
        uint8_t pg = gp ? gp(item) : 0;
        if (pg == static_cast<uint8_t>(BCst("game.const.item_page_inventory")) &&
            it && it(item, BCst("game.const.item_type_charm")) &&
            ca && !ca(pg))
        {
            tls_inactive_charm_pending = true;
            return 0;
        }
    }
    return r;
}

/* 4.2 IsCharmUsable (1054) */
int32_t IsCharmUsable(void* item, void* unit) {
    auto iu = BFn<bool(void*)>("game.fn.item_is_usable");
    if (!iu || !iu(item)) return 0;
    auto it = BFn<bool(void*, intptr_t)>("game.fn.item_is_type");
    if (!it || !it(item, BCst("game.const.item_type_charm"))) return 0;
    auto gp = BFn<uint8_t(void*)>("game.fn.item_get_page");
    auto ca = BFn<bool(uint8_t)>("svc.inventory.charm_container_active");
    uint8_t pg = gp ? gp(item) : 0;
    if (!ca || !ca(pg)) return 0;
    auto cr = BFn<int32_t(void*, void*, void*, void*, uint64_t, uint64_t,
                           int32_t)>("game.fn.item_check_requirements");
    return cr ? cr(item, unit, nullptr, nullptr, 0, 0, 0) : 0;
}

/* 4.3 DrawInventoryGridItemPlacement (1056) */
void DrawInventoryGridItemPlacement(void* grid, void* drawContext,
                                    void* item, uint32_t highlight) {
    bool was_pending = tls_inactive_charm_pending;
    tls_inactive_charm_pending = false;

    intptr_t hRed    = BCst("game.const.grid_highlight_red");
    intptr_t hGreen  = BCst("game.const.grid_highlight_green");
    intptr_t hBlue   = BCst("game.const.grid_highlight_blue");
    intptr_t hYellow = BCst("game.const.grid_highlight_yellow");
    intptr_t hPaleR  = BCst("game.const.grid_highlight_pale_red");

    if (was_pending && highlight == static_cast<uint32_t>(hRed)) {
        auto ict = BFn<uint32_t()>("svc.inventory.inactive_charm_tint");
        uint32_t tint = ict ? ict() : 99;
        switch (tint) {
        case 0: highlight = static_cast<uint32_t>(hRed);    break; /* Red */
        case 1: highlight = static_cast<uint32_t>(hGreen);  break; /* Green */
        case 2: highlight = static_cast<uint32_t>(hBlue);   break; /* Blue */
        case 3: highlight = static_cast<uint32_t>(hYellow); break; /* Yellow */
        case 4: highlight = static_cast<uint32_t>(hPaleR);  break; /* PaleRed */
        default: highlight = static_cast<uint32_t>(hYellow); break;
        }
    }

    if (highlight == static_cast<uint32_t>(hGreen)) {
        GridClaim claim{};
        GridClass k = SvcClassifyGrid(grid, &claim);
        if (k == kOrphan) {
            highlight = static_cast<uint32_t>(hRed);
        } else if (k == kBound) {
            if (!item) {
                highlight = static_cast<uint32_t>(hRed);
            } else {
                auto ev = BFn<uint32_t(uint64_t, void*, uint32_t, uint32_t*)>(
                              "svc.inventory.evaluate_item_policy");
                uint32_t decision = kReject;
                if (!ev ||
                    static_cast<InvResult>(ev(claim.page, item, 0, &decision))
                        != kSuccess ||
                    decision != kAllow)
                {
                    highlight = static_cast<uint32_t>(hRed);
                }
            }
        }
        /* Native / NativeWhileBound → stays Green */
    }

    auto orig = BFn<void(void*, void*, void*, uint32_t)>(
                    "game.fn.original_DrawInventoryGridItemPlacement");
    if (orig) orig(grid, drawContext, item, highlight);
}

/* 4.4 UniqueItemsShareCarryOneGroup (1094) */
bool UniqueItemsShareCarryOneGroup(const void* first, const void* second) {
    auto ca = BFn<bool(uint8_t)>("svc.inventory.charm_container_active");
    if (!ca || !ca(static_cast<uint8_t>(
                BCst("game.const.item_page_inventory"))))
        return false;
    if (!first || !second ||
        !Ready("UniqueItemsShareCarryOneGroup", {BFld("game.field.unique_record.carry_one_group")}))
        return false;
    int32_t g1 = CF_<int32_t>(first,
                     BFld("game.field.unique_record.carry_one_group"));
    int32_t g2 = CF_<int32_t>(second,
                     BFld("game.field.unique_record.carry_one_group"));
    return g1 != 0 && g1 == g2;
}

/* 4.5 CanEquipItemPairTargetDefault (1080) &
       CanEquipItemPairTargetLocationModel (1081) */
// Both return a 32-bit 0 or 1: the game tests all of eax, not only al.
int32_t can_equip_pair_target(void* unit, void* firstItem, void* secondItem,
                              int32_t bodyLocation, uint32_t flags) {
    return g_can_equip_item_pair
        && g_can_equip_item_pair(unit, firstItem, secondItem, bodyLocation, flags) ? 1 : 0;
}

// The game passes four arguments; each export supplies its own flags word.
int32_t CanEquipItemPairTargetDefault(void* unit, void* firstItem,
                                      void* secondItem, int32_t bodyLocation) {
    return can_equip_pair_target(unit, firstItem, secondItem, bodyLocation,
        static_cast<uint32_t>(BCst("game.const.equip_pair_enforce_flag")));
}

int32_t CanEquipItemPairTargetLocationModel(void* unit, void* firstItem,
                                            void* secondItem, int32_t bodyLocation) {
    return can_equip_pair_target(unit, firstItem, secondItem, bodyLocation, 0u);
}

/* 4.6 CheckInventorySlotItemRequirements (1082) */
int32_t CheckInventorySlotItemRequirements(
    void* item, void* unit, void* context, void* detail,
    uint64_t extra1, uint64_t extra2, int32_t bodyLocation)
{
    auto cr = BFn<int32_t(void*, void*, void*, void*, uint64_t, uint64_t,
                           int32_t)>("game.fn.item_check_requirements");
    int32_t r = cr ? cr(item, unit, context, detail, extra1, extra2,
                        bodyLocation) : 0;
    if (!unit || r == 0) return r;

    intptr_t rh  = BCst("game.const.body_loc_right_hand");
    intptr_t lh  = BCst("game.const.body_loc_left_hand");
    intptr_t rha = BCst("game.const.body_loc_right_hand_alt");
    intptr_t lha = BCst("game.const.body_loc_left_hand_alt");

    intptr_t opposite = -1;
    if      (bodyLocation == rh)  opposite = lh;
    else if (bodyLocation == lh)  opposite = rh;
    else if (bodyLocation == rha) opposite = lha;
    else if (bodyLocation == lha) opposite = rha;
    else return r;

    auto gui = BFn<void*(void*)>("game.fn.unit_get_inventory");
    void* inv = gui ? gui(unit) : nullptr;
    if (!inv) return r;

    auto gei = BFn<void*(void*, intptr_t)>("game.fn.inventory_get_equipped_item");
    void* other = gei ? gei(inv, opposite) : nullptr;

    uint32_t flag = static_cast<uint32_t>(
                        BCst("game.const.equip_pair_enforce_flag"));
    if (g_can_equip_item_pair
        && !g_can_equip_item_pair(unit, item, other, bodyLocation, flag))
        return 0;
    return r;
}

/* 5.1 FormatItemEligibilityNotice (1359) */
void FormatItemEligibilityNotice(void* out, void* item, void* player,
                                 void* context) {
    if (!out || !player || !item) return;
    auto orig = BFn<void(void*, void*, void*, void*)>(
                    "game.fn.original_FormatItemEligibilityNotice");
    if (!Ready("FormatItemEligibilityNotice",
               {BFld("game.field.unit.data"), BFld("game.field.item_data.flags"),
                BFld("game.field.item_data.quality"), BFld("game.field.item_data.file_index")})) {
        if (orig) orig(out, item, player, context);
        return;
    }
    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (!gt) return;
    if (gt(player) != BCst("game.const.unit_type_player")) return;
    if (!F_<void*>(player, BFld("game.field.unit.data"))) return;
    if (gt(item) != BCst("game.const.unit_type_item")) return;
    auto gid = BFn<void*(void*)>("game.fn.item_get_data");
    void* idata = gid ? gid(item) : nullptr;
    if (!idata) return;
    uint32_t iflags = F_<uint32_t>(idata, BFld("game.field.item_data.flags"));
    if (iflags & static_cast<uint32_t>(BCst("game.const.item_flag_identified")))
        return;

    int32_t quality = F_<int32_t>(idata, BFld("game.field.item_data.quality"));
    intptr_t qSet    = BCst("game.const.item_quality_set");
    intptr_t qUnique = BCst("game.const.item_quality_unique");
    if (quality == qSet || quality == qUnique) {
        int32_t fi = F_<int32_t>(idata, BFld("game.field.item_data.file_index"));
        if (fi >= 0) {
            auto cgt = BFn<void*(void*)>("game.fn.chronicle_get_tracker");
            void* tracker = cgt ? cgt(player) : nullptr;
            if (tracker) {
                intptr_t cat = (quality == qSet)
                    ? BCst("game.const.chronicle_category_sets")
                    : BCst("game.const.chronicle_category_uniques");
                auto cfe = BFn<void*(void*, intptr_t, int32_t)>(
                               "game.fn.chronicle_find_entry");
                if (cfe && cfe(tracker, cat, fi)) return;
            }
        }
    }
    if (orig) orig(out, item, player, context);
}

/* 5.2 PersistChronicleRewardSelection (1097) */
uint64_t PersistChronicleRewardSelection(void* panel, void* event,
                                         void* contextA, void* contextB) {
    bool haveEntry = false;
    int entryIdx = -1;
    bool selected = false;
    bool changed = false;
    int32_t value = 0;

    if (panel && Ready("PersistChronicleRewardSelection",
                       {BFld("game.field.chronicle_panel.owner"), BFld("game.field.chronicle_panel.tab"),
                        BFld("game.field.chronicle_panel.reward_state"),
                        BFld("game.field.chronicle_owner.reward_toggle")})) {
        void* owner = F_<void*>(panel, BFld("game.field.chronicle_panel.owner"));
        uint8_t tab = F_<uint8_t>(panel, BFld("game.field.chronicle_panel.tab"));
        if (owner) {
            for (int i = 0; i < 3; ++i) {
                if (BCst(kChronicle[i].const_name_category) == tab) {
                    entryIdx = i; break;
                }
            }
            if (entryIdx >= 0) {
                void* rs = F_<void*>(panel,
                               BFld("game.field.chronicle_panel.reward_state"));
                auto crs = BFn<float(void*, intptr_t)>(
                               "game.fn.chronicle_reward_state");
                if (crs && rs) {
                    float fv = crs(rs, tab);
                    selected = static_cast<int32_t>(fv) != 0;
                }
                void* lp = LocalPlayer();
                if (lp) {
                    haveEntry = true;
                    value = F_<uint8_t>(owner,
                                BFld("game.field.chronicle_owner.reward_toggle"));
                    auto uhs = BFn<bool(void*, intptr_t)>(
                                   "game.fn.unit_has_state");
                    bool has = uhs ? uhs(lp,
                        BCst(kChronicle[entryIdx].const_name_state)) : false;
                    changed = (value != 0) != has;
                }
            }
        }
    }

    auto orig = BFn<uint64_t(void*, void*, void*, void*)>(
                    "game.fn.original_PersistChronicleRewardSelection");
    uint64_t r = orig ? orig(panel, event, contextA, contextB) : 0;

    if (haveEntry && selected && changed) {
        auto pw = BFn<void(const char*, int32_t)>("game.fn.profile_write_int");
        if (pw) pw(kChronicle[entryIdx].profile_key, value);
    }
    return r;
}

/* 5.3 ReceiveChronicleUpdateWithRewardRestore (1098) */
void ReceiveChronicleUpdateWithRewardRestore(const void* message) {
    auto orig = BFn<void(const void*)>(
                    "game.fn.original_ReceiveChronicleUpdateWithRewardRestore");
    if (orig) orig(message);
    if (!message) return;
    if (!Ready("ReceiveChronicleUpdateWithRewardRestore", kChronicleRestoreNeeds))
        return;

    uint8_t kind = CF_<uint8_t>(message,
                       BFld("game.field.chronicle_update.kind"));
    if (kind != BCst("game.const.chronicle_update_kind_reward")) return;

    int32_t uid;
    std::memcpy(&uid, ol::cr::field_at(message, BFld("game.field.chronicle_update.unit_id")),
                sizeof(uid));
    auto cfu = BFn<void*(int32_t, intptr_t)>("game.fn.client_find_unit");
    void* player = cfu ? cfu(uid, BCst("game.const.unit_type_player")) : nullptr;
    if (!player) return;
    {
        auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
        if (!gt || gt(player) != BCst("game.const.unit_type_player")) return;
    }
    if (DataVersion(player) != BCst("game.const.data_version_rotw")) return;

    void* lp = LocalPlayer();
    if (lp && lp != player) return;

    void* pdata = F_<void*>(player, BFld("game.field.unit.data"));
    if (!pdata) return;
    void* rewards = ol::cr::field_at(pdata, BFld("game.field.player_data.chronicle_reward_state"));

    auto crs = BFn<float(void*, intptr_t)>("game.fn.chronicle_reward_state");
    auto uhs = BFn<bool(void*, intptr_t)>("game.fn.unit_has_state");
    auto pr  = BFn<void(const char*, int32_t*)>("game.fn.profile_read_int");
    auto pw  = BFn<void(const char*, int32_t)>("game.fn.profile_write_int");
    auto csc = BFn<void(void*, intptr_t)>("game.fn.client_send_command");
    intptr_t cmdSz = BCst("game.const.cmd_chronicle_reward_size");

    for (int i = 0; i < 3; ++i) {
        intptr_t cat = BCst(kChronicle[i].const_name_category);
        if (!crs) continue;
        float fv = crs(rewards, cat);
        if (static_cast<int32_t>(fv) == 0) continue;

        intptr_t st = BCst(kChronicle[i].const_name_state);
        int32_t stored = 0;
        if (pr) pr(kChronicle[i].profile_key, &stored);
        bool current = uhs ? uhs(player, st) : false;

        if (stored != static_cast<int32_t>(current)) {
            std::vector<uint8_t> buf(static_cast<size_t>(cmdSz), 0);
            F_<uint8_t>(buf.data(),
                BFld("game.field.cmd_chronicle_reward.opcode")) =
                    static_cast<uint8_t>(
                        BCst("game.const.cmd_chronicle_reward_opcode"));
            auto put = [&](const char* field, int32_t v) {
                std::memcpy(ol::cr::field_at(buf.data(), BFld(field)), &v, sizeof(v));
            };
            put("game.field.cmd_chronicle_reward.state", static_cast<int32_t>(st));
            put("game.field.cmd_chronicle_reward.value", stored);
            put("game.field.cmd_chronicle_reward.flag", (stored != 0 && i == 2) ? 1 : 0);
            if (csc) csc(buf.data(), cmdSz);
        }
        if (stored == 0 && pw)
            pw(kChronicle[i].profile_key, 0);
    }
}

/* 5.4 IsChronicleRunewordPreview (1101) */
bool IsChronicleRunewordPreview(const void* unit) {
    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (!gt || gt(unit) != BCst("game.const.unit_type_item")) return false;
    auto gid = BFn<void*(void*)>("game.fn.item_get_data");
    void* idata = gid ? gid(const_cast<void*>(unit)) : nullptr;
    if (!idata || !Ready("IsChronicleRunewordPreview", {BFld("game.field.item_data.flags")}))
        return false;
    uint32_t flags = F_<uint32_t>(idata, BFld("game.field.item_data.flags"));
    uint32_t rw = static_cast<uint32_t>(BCst("game.const.item_flag_runeword"));
    uint32_t cp = static_cast<uint32_t>(BCst("game.const.item_flag_chronicle_preview"));
    uint32_t rp = static_cast<uint32_t>(BCst("game.const.item_flag_range_preview"));
    return (flags & rw) && (flags & cp) && !(flags & rp);
}

/* 5.5 IsPlayerItemRecipient (1126) */
bool IsPlayerItemRecipient(const void* player, const void* item) {
    auto gt = BFn<int32_t(const void*)>("game.fn.unit_get_type");
    if (!gt) return false;
    if (!player || gt(player) != BCst("game.const.unit_type_player")) return false;
    if (!item || gt(item) != BCst("game.const.unit_type_item")) return false;
    auto gid = BFn<void*(void*)>("game.fn.item_get_data");
    void* idata = gid ? gid(const_cast<void*>(item)) : nullptr;
    if (!idata) return false;
    auto lid = BFn<int32_t()>("game.fn.client_local_recipient_id");
    int32_t id = lid ? lid() : 0;
    if (id == 0) return false;
    auto cnt = BFn<int32_t(void*)>("game.fn.item_data_recipient_count");
    auto at  = BFn<int32_t(void*, int32_t)>("game.fn.item_data_recipient_at");
    if (!cnt || !at) return false;
    int32_t n = cnt(idata);
    for (int32_t i = 0; i < n; ++i)
        if (at(idata, i) == id) return true;
    return false;
}

/* The game builds a UI message from two name tokens, owns its argument string and posts it; the caller frees the argument. */
constexpr intptr_t kMaxNameTokenSize = 0x100;
constexpr intptr_t kMaxUiMessageSize = 0x200;

const ol_cr_required_binding_t kPanelMessageBindings[] = {
    {"game.fn.ui_name_token_init", OL_CR_BIND_FN},
    {"game.fn.ui_message_build", OL_CR_BIND_FN},
    {"game.fn.ui_message_set_argument", OL_CR_BIND_FN},
    {"game.fn.ui_message_post", OL_CR_BIND_FN},
    {"game.fn.ui_free_block", OL_CR_BIND_FN},
    {"game.field.ui_message.argument", OL_CR_BIND_FIELD},
    {"game.const.ui_name_token_size", OL_CR_BIND_CONST},
    {"game.const.ui_message_size", OL_CR_BIND_CONST},
    {nullptr, OL_CR_BIND_FN},
};

bool PostPanelMessage(const char* target, const char* command, const char* argument) {
    for (const ol_cr_required_binding_t* r = kPanelMessageBindings; r->name; ++r)
        if (!ol_cr_bindings_is_bound(g_b, r->name, r->kind)) return false;
    const intptr_t token_size = BCst("game.const.ui_name_token_size");
    const intptr_t message_size = BCst("game.const.ui_message_size");
    const intptr_t argument_slot = BFld("game.field.ui_message.argument");
    if (token_size <= 0 || token_size > kMaxNameTokenSize || message_size <= 0 || message_size > kMaxUiMessageSize ||
        argument_slot < 0 || argument_slot + static_cast<intptr_t>(sizeof(void*)) > message_size)
        return false;

    alignas(16) uint8_t target_token[kMaxNameTokenSize] = {};
    alignas(16) uint8_t command_token[kMaxNameTokenSize] = {};
    alignas(16) uint8_t message[kMaxUiMessageSize] = {};
    BFn<void*(void*, const char*)>("game.fn.ui_name_token_init")(target_token, target);
    BFn<void*(void*, const char*)>("game.fn.ui_name_token_init")(command_token, command);
    BFn<void*(void*, const void*, const void*)>("game.fn.ui_message_build")(message, target_token, command_token);
    BFn<void*(void*, const char*)>("game.fn.ui_message_set_argument")(message, argument);
    BFn<void(void*)>("game.fn.ui_message_post")(message);
    uint8_t* slot = message + argument_slot;
    void* owned = F_<void*>(slot, 0);
    if (owned) BFn<void(void*, void*)>("game.fn.ui_free_block")(slot, owned);
    return true;
}

/* 6.1 OpenLootFilterItemPanel (1042) */
void OpenLootFilterItemPanel(void* owner, uint32_t mode) {
    if (mode > 1 || !owner) return;
    if (!Ready("OpenLootFilterItemPanel",
               {BFld("game.field.loot_filter_owner.mode"), BFld("game.field.loot_filter_owner.entry"),
                BFld("game.field.loot_filter_entry.preview"), BFld("game.field.loot_filter_panel.entry"),
                BFld("game.field.loot_filter_panel.owner"), BFld("game.field.loot_filter_panel.controller"),
                BFld("game.field.loot_filter_controller.entry")}))
        return;

    void** ruip = static_cast<void**>(BVar("game.var.root_ui"));
    void* rootUi = (ruip && *ruip) ? *ruip : nullptr;
    auto findP = BFn<void*(void*, const char*)>("game.fn.ui_find_panel");
    void* rootPanel = (findP && rootUi) ?
        findP(rootUi, "LootFilterItemPanel") : nullptr;

    F_<uint32_t>(owner, BFld("game.field.loot_filter_owner.mode")) = mode;

    PostPanelMessage("PanelManager", "OpenPanel", "LootFilterItemPanel");

    void* panel = rootPanel;
    if (!panel && rootUi && findP)
        panel = findP(rootUi, "LootFilterItemPanel");

    void* entry = F_<void*>(owner, BFld("game.field.loot_filter_owner.entry"));

    auto deactivateEntry = [&](void* e) {
        if (!e) return;
        auto chFn = BFn<void(void*, void**, int32_t*)>(
                        "game.fn.loot_filter_entry_children");
        auto waFn = BFn<void(void*, bool)>("game.fn.widget_set_active");
        if (chFn && waFn) {
            void* arr[64] = {};
            int32_t cnt = 0;
            chFn(e, arr, &cnt);
            for (int32_t i = 0; i < cnt && i < 64; ++i)
                waFn(arr[i], false);
        }
        void* prev = F_<void*>(e, BFld("game.field.loot_filter_entry.preview"));
        if (prev && waFn) {
            waFn(prev, false);
            F_<void*>(e, BFld("game.field.loot_filter_entry.preview")) = nullptr;
        }
        auto smFn = BFn<void(void*, uint32_t)>(
                        "game.fn.loot_filter_entry_set_mode");
        if (smFn) smFn(e, mode);
    };

    if (entry) deactivateEntry(entry);
    if (!panel) return;

    void* previous = F_<void*>(panel, BFld("game.field.loot_filter_panel.entry"));
    if (previous && previous != entry)
        deactivateEntry(previous);

    F_<void*>(panel, BFld("game.field.loot_filter_panel.owner")) = owner;
    F_<void*>(panel, BFld("game.field.loot_filter_panel.entry")) = entry;
    void* ctrl = F_<void*>(panel,
                     BFld("game.field.loot_filter_panel.controller"));
    if (ctrl)
        F_<void*>(ctrl, BFld("game.field.loot_filter_controller.entry")) = entry;

    /* Twin copy (§6.1 step 8) — skipped when no twin table */
    /* View selection and refresh (§6.1 step 9) — skipped when entry null */

    if (!entry || !Ready("OpenLootFilterItemPanel",
                         {BFld("game.field.loot_filter_panel.view_host"),
                          BFld("game.field.loot_filter_entry.widget"), BFld("game.field.loot_filter_entry.root")}))
        return;
    void* viewHost = F_<void*>(panel,
                         BFld("game.field.loot_filter_panel.view_host"));
    void* eWidget  = F_<void*>(entry,
                         BFld("game.field.loot_filter_entry.widget"));
    void* eRoot    = F_<void*>(entry,
                         BFld("game.field.loot_filter_entry.root"));
    if (!viewHost || !eWidget || !eRoot) return;

    bool needRefresh = !rootPanel || (previous != entry);

    if (needRefresh) {
        auto vr = BFn<void(void*)>("game.fn.loot_filter_view_refresh");
        if (vr) vr(viewHost);
    }
}

/* 7.1 BuildItemTooltipWithStatRanges (1099) */
void* BuildItemTooltipWithStatRanges(
    void* builderContext, char* textBuffer, void* out, void* item,
    uint32_t builderFlags, uint8_t builderOptionA, uint8_t builderOptionB,
    void* compareSource, const void* compare)
{
    ItemSettings s = GetSettings();
    if ((!s.item_stat_ranges && !s.maximum_sockets) ||
        !Ready("BuildItemTooltipWithStatRanges",
               {BFld("game.field.item_data.flags"), BFld("game.field.compare_state.active")})) {
        auto orig = BFn<void*(void*, char*, void*, void*, uint32_t, uint8_t,
                              uint8_t, void*, const void*)>(
                        "game.fn.original_BuildItemTooltipWithStatRanges");
        void* r = orig ? orig(builderContext, textBuffer, out, item,
                              builderFlags, builderOptionA, builderOptionB,
                              compareSource, compare) : nullptr;
        tooltip_cache_record(item, ExtractGameStringText(r), false);
        return r;
    }

    bool identified = false;
    if (item) {
        auto gid = BFn<void*(void*)>("game.fn.item_get_data");
        void* idata = gid ? gid(item) : nullptr;
        if (idata) {
            uint32_t flags = F_<uint32_t>(idata,
                                 BFld("game.field.item_data.flags"));
            if (flags & static_cast<uint32_t>(
                    BCst("game.const.item_flag_identified")))
                identified = true;
        }
    }

    StatRangeAnalysis rangeInfo{};
    ItemRangeResult rangeData{};
    bool showRanges = false;
    if (!compareSource && s.item_stat_ranges && identified) {
        bool cmpActive = false;
        if (compare) {
            cmpActive = CF_<uint8_t>(compare,
                            BFld("game.field.compare_state.active")) != 0;
        }
        if (!cmpActive) {
            rangeInfo = AnalyseItemRanges(item);
            rangeData = TakeLastStatRangeResult(item);
            showRanges = IsStatRangeModifierHeld();
        }
    }

    void* r = nullptr;
    {
        void* overlayTarget = (rangeInfo.has_ranges && showRanges) ? rangeInfo.overlay_item : nullptr;
        ScopedPropertyOverlay overlayGuard(item, overlayTarget);
        auto orig = BFn<void*(void*, char*, void*, void*, uint32_t, uint8_t,
                              uint8_t, void*, const void*)>(
                        "game.fn.original_BuildItemTooltipWithStatRanges");
        r = orig ? orig(builderContext, textBuffer, out, item,
                        builderFlags, builderOptionA, builderOptionB,
                        compareSource, compare) : nullptr;
    }

    bool hintFlag = identified && s.item_stat_ranges &&
                    InputSource() == kKeyboardMouse &&
                    rangeInfo.has_ranges && !showRanges;
    auto smh = BFn<bool()>("game.fn.ui_show_modifier_hints");
    if (hintFlag && smh) hintFlag = smh();
    const bool applyRanges = showRanges && rangeInfo.has_ranges && !rangeInfo.overlay_item;
    tooltip_cache_record(item, ExtractGameStringText(r), hintFlag, applyRanges, std::move(rangeData));
    return r;
}

/* 7.2 FormatItemPropertiesWithTooltipOverlay (1109) */
// The game passes ten arguments; all of them, and the result, go through to the game function.
uint64_t FormatItemPropertiesWithTooltipOverlay(void* item, uintptr_t a2, uintptr_t a3,
                                                uintptr_t a4, uintptr_t a5, uintptr_t a6,
                                                uintptr_t a7, uintptr_t a8, uintptr_t a9,
                                                uintptr_t a10) {
    void* actual = item;
    if (tls_property_overlay.from == item && tls_property_overlay.to)
        actual = tls_property_overlay.to;
    auto fn = BFn<uint64_t(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                           uintptr_t, uintptr_t, uintptr_t, uintptr_t)>(
                  "game.fn.item_format_properties");
    return fn ? fn(actual, a2, a3, a4, a5, a6, a7, a8, a9, a10) : 0;
}

constexpr int32_t kTooltipRegionDescription  = 0;
constexpr int32_t kTooltipRegionAttributes   = 1;
constexpr int32_t kTooltipRegionActionFooter = 2;

constexpr int32_t kTooltipPosTop         = 0;
constexpr int32_t kTooltipPosBottom      = 1;
constexpr int32_t kTooltipPosAboveAnchor = 2;
constexpr int32_t kTooltipPosBelowAnchor = 3;

constexpr int32_t kTooltipAnchorNone              = 0;
constexpr int32_t kTooltipAnchorDefense           = 1;
constexpr int32_t kTooltipAnchorDamage            = 2;
constexpr int32_t kTooltipAnchorChanceToBlock     = 3;
constexpr int32_t kTooltipAnchorDurability        = 4;
constexpr int32_t kTooltipAnchorQuantity          = 5;
constexpr int32_t kTooltipAnchorRequiredStrength  = 6;
constexpr int32_t kTooltipAnchorRequiredDexterity = 7;
constexpr int32_t kTooltipAnchorRequiredLevel     = 8;
constexpr int32_t kTooltipAnchorAttackSpeed       = 9;
constexpr int32_t kTooltipAnchorSockets           = 10;
constexpr int32_t kTooltipAnchorCount             = 11;

constexpr int32_t kTooltipFallbackOmit         = 0;
constexpr int32_t kTooltipFallbackRegionTop    = 1;
constexpr int32_t kTooltipFallbackRegionBottom = 2;

int32_t ParseAnchorName(const char* name) noexcept {
    if (!name || name[0] == '\0') return kTooltipAnchorNone;
    const std::string_view sv(name);
    if (sv == "defense") return kTooltipAnchorDefense;
    if (sv == "damage") return kTooltipAnchorDamage;
    if (sv == "chance_to_block") return kTooltipAnchorChanceToBlock;
    if (sv == "durability") return kTooltipAnchorDurability;
    if (sv == "quantity") return kTooltipAnchorQuantity;
    if (sv == "required_strength") return kTooltipAnchorRequiredStrength;
    if (sv == "required_dexterity") return kTooltipAnchorRequiredDexterity;
    if (sv == "required_level") return kTooltipAnchorRequiredLevel;
    if (sv == "attack_speed") return kTooltipAnchorAttackSpeed;
    if (sv == "sockets") return kTooltipAnchorSockets;
    return kTooltipAnchorNone;
}

std::string_view StripLeadingColorCodes(std::string_view s) noexcept {
    while (!s.empty()) {
        if (s.size() >= 4 &&
            static_cast<unsigned char>(s[0]) == 0xC3 &&
            static_cast<unsigned char>(s[1]) == 0xBF &&
            s[2] == 'c') {
            s.remove_prefix(4);
        } else if (s.size() >= 4 &&
                   static_cast<unsigned char>(s[0]) == 0xEE &&
                   static_cast<unsigned char>(s[1]) == 0x81 &&
                   static_cast<unsigned char>(s[2]) == 0xBE) {
            s.remove_prefix(4);
        } else if (s.size() >= 3 &&
                   static_cast<unsigned char>(s[0]) == 0xFF &&
                   s[1] == 'c') {
            s.remove_prefix(3);
        } else {
            break;
        }
    }
    return s;
}

std::vector<std::string> SplitTooltipLines(const std::string& text, const std::string& nl) {
    std::vector<std::string> parts;
    if (text.empty()) return parts;
    if (nl.empty()) {
        parts.push_back(text);
        return parts;
    }
    size_t pos = 0;
    while (true) {
        const size_t next = text.find(nl, pos);
        if (next == std::string::npos) {
            parts.push_back(text.substr(pos));
            break;
        }
        parts.push_back(text.substr(pos, next - pos));
        pos = next + nl.size();
    }
    return parts;
}

std::string JoinTooltipLines(const std::vector<std::string_view>& parts, const std::string& nl) {
    if (parts.empty()) return {};
    size_t total = (parts.size() - 1) * nl.size();
    for (std::string_view p : parts) total += p.size();
    std::string result;
    result.reserve(total);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) result.append(nl);
        result.append(parts[i]);
    }
    return result;
}

static void CollectTooltipContribution(const TooltipContributionWire* contrib, void* userData) noexcept {
    if (!contrib || !userData || contrib->structSize < kTooltipContributionWireV1Size) return;
    if (!contrib->text || contrib->text[0] == '\0') return;
    try {
        auto* out = static_cast<std::vector<Contribution>*>(userData);
        Contribution c{};
        c.position = static_cast<int32_t>(contrib->placement);
        c.priority = contrib->priority;
        c.sequence = static_cast<uint64_t>(out->size());
        c.text.assign(contrib->text);
        if (contrib->anchor) c.anchor_text.assign(contrib->anchor);
        if (contrib->structSize >= sizeof(TooltipContributionWire)) {
            c.region   = static_cast<int32_t>(contrib->region);
            c.anchor   = static_cast<int32_t>(contrib->anchorId);
            c.fallback = static_cast<int32_t>(contrib->fallback);
            c.slot     = contrib->slot;
        } else {
            c.region   = kTooltipRegionDescription;
            c.anchor   = ParseAnchorName(contrib->anchor);
            c.fallback = kTooltipFallbackOmit;
            c.slot     = 0;
        }
        out->push_back(std::move(c));
    } catch (...) {
        // Contract #2: never throw across the C DLL ABI boundary.
    }
}

void ApplyTooltipContributions(std::string& sText, std::string& sFooter, bool& hasFooter,
                               std::vector<Contribution>& contributions, const std::string& nl) {
    if (contributions.empty()) return;

    std::stable_sort(contributions.begin(), contributions.end(),
                     [](const Contribution& a, const Contribution& b) {
                         if (a.slot != b.slot) return a.slot < b.slot;
                         if (a.priority != b.priority) return a.priority > b.priority;
                         return a.sequence < b.sequence;
                     });

    std::vector<std::string_view> footerTop;
    std::vector<std::string_view> footerBottom;
    bool hasBodyContrib = false;
    for (const auto& c : contributions) {
        if (c.region == kTooltipRegionActionFooter) {
            if (c.position == kTooltipPosTop) {
                footerTop.push_back(c.text);
            } else if (c.position == kTooltipPosBottom) {
                footerBottom.push_back(c.text);
            }
        } else if (c.region == kTooltipRegionDescription || c.region == kTooltipRegionAttributes) {
            hasBodyContrib = true;
        }
    }

    if (!footerTop.empty() || !footerBottom.empty()) {
        std::vector<std::string_view> footerParts;
        footerParts.reserve(footerTop.size() + (sFooter.empty() ? 0 : 1) + footerBottom.size());
        for (std::string_view s : footerTop) footerParts.push_back(s);
        if (!sFooter.empty()) footerParts.push_back(sFooter);
        for (std::string_view s : footerBottom) footerParts.push_back(s);
        sFooter = JoinTooltipLines(footerParts, nl);
        if (!sFooter.empty()) hasFooter = true;
    }

    if (!hasBodyContrib) return;

    const std::vector<std::string> lines = SplitTooltipLines(sText, nl);

    constexpr size_t kNoLine = static_cast<size_t>(-1);
    size_t anchorLine[kTooltipAnchorCount];
    for (size_t& idx : anchorLine) idx = kNoLine;

    std::vector<std::string_view> strippedLines;
    strippedLines.reserve(lines.size());
    for (const std::string& line : lines) {
        strippedLines.push_back(StripLeadingColorCodes(line));
    }

    struct AnchorKeySpec {
        int32_t anchor;
        const char* keys[3];
    };
    static constexpr AnchorKeySpec kAnchorKeySpecs[] = {
        {kTooltipAnchorDefense,           {"ItemStats1h", nullptr, nullptr}},
        {kTooltipAnchorDamage,            {"ItemStats1l", "ItemStats1m", "strItemStatThrowDamageRange"}},
        {kTooltipAnchorChanceToBlock,     {"ItemStats1r", nullptr, nullptr}},
        {kTooltipAnchorDurability,        {"ItemStats1d", nullptr, nullptr}},
        {kTooltipAnchorQuantity,          {"ItemStats1i", nullptr, nullptr}},
        {kTooltipAnchorRequiredStrength,  {"ItemStats1e", nullptr, nullptr}},
        {kTooltipAnchorRequiredDexterity, {"ItemStats1f", nullptr, nullptr}},
        {kTooltipAnchorRequiredLevel,     {"ItemStats1p", nullptr, nullptr}},
        {kTooltipAnchorSockets,           {"Socketable", "strItemModEtherealSocketed", nullptr}},
    };

    size_t lastAnchorIdx = 0;
    if (!lines.empty()) {
        for (const auto& spec : kAnchorKeySpecs) {
            std::string prefixes[3];
            size_t prefixCount = 0;
            for (const char* key : spec.keys) {
                if (!key) continue;
                const char* localized = TryLocalize(key);
                if (!localized) continue;
                std::string_view p(localized);
                const size_t pct = p.find('%');
                if (pct != std::string_view::npos) p = p.substr(0, pct);
                p = StripLeadingColorCodes(p);
                if (!p.empty()) prefixes[prefixCount++].assign(p);
            }
            if (prefixCount == 0) continue;
            for (size_t i = 0; i < strippedLines.size(); ++i) {
                bool matched = false;
                for (size_t k = 0; k < prefixCount; ++k) {
                    if (strippedLines[i].starts_with(prefixes[k])) {
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    anchorLine[spec.anchor] = i;
                    if (i > lastAnchorIdx) lastAnchorIdx = i;
                    break;
                }
            }
        }
    }

    std::vector<std::string_view> beforeFirstLine;
    std::vector<std::vector<std::string_view>> beforeLine(lines.size());
    std::vector<std::vector<std::string_view>> afterLine(lines.size());
    std::vector<std::string_view> afterDescBoundary;
    std::vector<std::string_view> beforeAttrBoundary;
    std::vector<std::string_view> afterLastLine;
    bool bodyModified = false;

    for (const auto& c : contributions) {
        if (c.region != kTooltipRegionDescription && c.region != kTooltipRegionAttributes) {
            continue;
        }
        int32_t resolvedPos = c.position;
        size_t matchedIdx = kNoLine;
        if (c.position == kTooltipPosAboveAnchor || c.position == kTooltipPosBelowAnchor) {
            if (c.anchor > kTooltipAnchorNone && c.anchor < kTooltipAnchorCount) {
                matchedIdx = anchorLine[c.anchor];
            }
            if (matchedIdx == kNoLine) {
                if (c.fallback == kTooltipFallbackRegionTop) {
                    resolvedPos = kTooltipPosTop;
                } else if (c.fallback == kTooltipFallbackRegionBottom) {
                    resolvedPos = kTooltipPosBottom;
                } else {
                    continue;
                }
            }
        }

        if (resolvedPos == kTooltipPosAboveAnchor) {
            beforeLine[matchedIdx].push_back(c.text);
            bodyModified = true;
        } else if (resolvedPos == kTooltipPosBelowAnchor) {
            afterLine[matchedIdx].push_back(c.text);
            bodyModified = true;
        } else if (resolvedPos == kTooltipPosTop) {
            if (c.region == kTooltipRegionDescription) {
                beforeFirstLine.push_back(c.text);
            } else {
                beforeAttrBoundary.push_back(c.text);
            }
            bodyModified = true;
        } else if (resolvedPos == kTooltipPosBottom) {
            if (c.region == kTooltipRegionDescription) {
                afterDescBoundary.push_back(c.text);
            } else {
                afterLastLine.push_back(c.text);
            }
            bodyModified = true;
        }
    }

    if (!bodyModified) return;

    std::vector<std::string_view> out;
    out.reserve(lines.size() + contributions.size());
    for (std::string_view s : beforeFirstLine) out.push_back(s);
    if (lines.empty()) {
        for (std::string_view s : afterDescBoundary) out.push_back(s);
        for (std::string_view s : beforeAttrBoundary) out.push_back(s);
    } else {
        for (size_t i = 0; i < lines.size(); ++i) {
            for (std::string_view s : beforeLine[i]) out.push_back(s);
            out.push_back(lines[i]);
            for (std::string_view s : afterLine[i]) out.push_back(s);
            if (i == lastAnchorIdx) {
                for (std::string_view s : afterDescBoundary) out.push_back(s);
                for (std::string_view s : beforeAttrBoundary) out.push_back(s);
            }
        }
    }
    for (std::string_view s : afterLastLine) out.push_back(s);
    sText = JoinTooltipLines(out, nl);
}

/* 7.3 DispatchWidgetTooltipWithStatRangeHint (1100) */
uint64_t DispatchWidgetTooltipWithStatRangeHint(
    const char* text, void* placement, void* options, const char* footer)
{
    auto orig = BFn<uint64_t(const char*, void*, void*, const char*)>(
                    "game.fn.original_DispatchWidgetTooltipWithStatRangeHint");
    if (!text) return orig ? orig(nullptr, placement, options, footer) : 0;

    std::string sText(text);
    std::string sFooter(footer ? footer : "");

    auto [found, cItem, cHint, cShowRanges, cRanges] = tooltip_cache_lookup(text);

    std::vector<Contribution> contributions;
    if (found) {
        auto rtl = BFn<bool(void*, TooltipContributionVisitorFn, void*)>(
                       "svc.shared_event.run_item_tooltip_listeners");
        if (rtl) rtl(cItem, &CollectTooltipContribution, &contributions);
    }

    const char* nlStr = nullptr;
    auto getNewline = [&]() -> const char* {
        if (!nlStr) nlStr = ResolveTooltipNewline();
        return nlStr;
    };

    if (found && cShowRanges && !cRanges.entries.empty()) {
        sText = ApplyStatRangesToTooltipText(cItem, sText, cRanges, getNewline());
    }

    if (found && cHint) {
        if (const char* h = TryLocalize("d2rloader:D2RLoaderItemTooltipRangeHint")) {
            char formatted[512] = {};
            if (FormatOptionalSingleString(h, Localize("holdShift"), formatted, sizeof(formatted)) &&
                formatted[0] != '\0') {
                const char* nl = getNewline();
                if (sFooter.empty()) {
                    sFooter.assign(formatted);
                } else {
                    sFooter = std::string(formatted) + nl + sFooter;
                }
            }
        }
    }

    bool hasFooter = !sFooter.empty();
    if (!contributions.empty()) {
        ApplyTooltipContributions(sText, sFooter, hasFooter, contributions, std::string(getNewline()));
    }

    bool textChanged  = (sText != text);
    bool footerChanged = (footer ? sFooter != footer
                                 : !sFooter.empty());

    if ((!textChanged && !footerChanged) ||
        (hasFooter && !Ready("DispatchWidgetTooltipWithStatRangeHint",
                             {BFld("game.field.tooltip_options.has_footer")})))
        return orig ? orig(text, placement, options, footer) : 0;

    intptr_t optSz = BCst("game.const.tooltip_options_size");
    std::vector<uint8_t> optBuf;
    void* optPtr = options;
    if (!optPtr && hasFooter) {
        if (optSz <= 0) return orig ? orig(text, placement, options, footer) : 0;
        optBuf.resize(static_cast<size_t>(optSz), 0);
        optPtr = optBuf.data();
    } else if (optPtr) {
        if (optSz <= 0) return orig ? orig(text, placement, options, footer) : 0;
        optBuf.assign(reinterpret_cast<uint8_t*>(optPtr),
                      reinterpret_cast<uint8_t*>(optPtr) +
                          static_cast<size_t>(optSz));
        optPtr = optBuf.data();
    }
    if (optPtr && hasFooter)
        F_<uint8_t>(optPtr, BFld("game.field.tooltip_options.has_footer")) = 1;
    if (!optPtr && !hasFooter) optPtr = nullptr;

    return orig ? orig(sText.c_str(), placement, optPtr, sFooter.c_str()) : 0;
}

/* 7.4 BuildComparedItemTooltipWithStatRanges (1115) */
void* BuildComparedItemTooltipWithStatRanges(
    void* a, char* b, void* c, void* d, uint32_t e, uint8_t f, uint8_t g,
    void* h, const void* i)
{
    auto fn = BFn<void*(void*, char*, void*, void*, uint32_t, uint8_t,
                        uint8_t, void*, const void*)>(
                  "game.fn.item_build_compared_tooltip");
    return fn ? fn(a, b, c, d, e, f, g, h, i) : nullptr;
}

bool AddControllerLegendPromptImpl(void* legend, int32_t glyph, const char* text) {
    if (!Ready("UpdateInventoryItemControllerLegend", kLegendPromptNeeds))
        return false;

    std::vector<uint8_t> entry(static_cast<size_t>(BCst("game.const.legend_entry_size")), 0);
    F_<int32_t>(entry.data(), BFld("game.field.legend_entry.button")) = glyph;
    F_<uint64_t>(entry.data(), BFld("game.field.legend_entry.count")) = 1;

    // A game string starts on its inline buffer, with the top capacity bit marking it as not owned.
    constexpr uint64_t kNotOwned = uint64_t{1} << 63;
    char* str = ol::cr::field_at(entry.data(), BFld("game.field.legend_entry.text"));
    char*& data = F_<char*>(str, BFld("game.field.string.data"));
    uint64_t& capacity = F_<uint64_t>(str, BFld("game.field.string.capacity"));
    data = ol::cr::field_at(str, BFld("game.field.string.inline_buffer"));
    F_<uint64_t>(str, BFld("game.field.string.size")) = 0;
    capacity = static_cast<uint64_t>(BCst("game.const.string_inline_capacity")) | kNotOwned;

    BFn<void(void*, const char*, size_t)>("game.fn.string_assign")(str, text, std::strlen(text));
    BFn<void(void*, void*)>("game.fn.ui_legend_add")(legend, entry.data());

    if (capacity & kNotOwned) return true;
    void* allocator = BFn<void*()>("game.fn.default_allocator")();
    if (!allocator) return true;
    void* release = (*static_cast<void***>(allocator))[BCst("game.const.allocator_free_slot")];
    reinterpret_cast<void (*)(void*, void*)>(release)(allocator, data);
    return true;
}

void ClearItemRangesControllerLegend() {
    if (!g_ranges_legend_active) return;
    if (g_b) {
        auto removeGlyph = BFn<void(void*, int32_t)>("game.fn.ui_legend_remove_glyph");
        auto ucl = BFn<void*()>("game.fn.ui_controller_legend");
        void* legend = ucl ? ucl() : nullptr;
        int32_t glyph = g_ranges_legend_glyph;
        if (glyph == 0 &&
            ol_cr_bindings_is_bound(g_b, "game.const.button_right_trigger", OL_CR_BIND_CONST)) {
            auto icc = BFn<void*()>("game.fn.input_current_controller");
            auto ibg = BFn<int32_t(void*, intptr_t)>("game.fn.input_button_glyph");
            void* controller = icc ? icc() : nullptr;
            if (controller && ibg) {
                glyph = ibg(controller, BCst("game.const.button_right_trigger"));
            }
        }
        if (removeGlyph && legend && glyph != 0) {
            removeGlyph(legend, glyph);
        }
    }
    g_ranges_legend_active = false;
    g_ranges_legend_touched = false;
    g_ranges_legend_glyph = 0;
}

/* 7.5 UpdateInventoryItemControllerLegend (1102) */
void UpdateInventoryItemControllerLegend(void* widget) {
    auto orig = BFn<void(void*)>(
                    "game.fn.original_UpdateInventoryItemControllerLegend");
    if (orig) orig(widget);

    auto uhi = BFn<void*(void*, void*)>("game.fn.ui_hovered_item");
    void* item = uhi ? uhi(widget, nullptr) : nullptr;

    void* legend = nullptr;
    const char* label = nullptr;
    int32_t glyph = 0;
    bool shouldShow = false;

    ItemSettings s = GetSettings();
    if (s.item_stat_ranges && item) {
        auto gid = BFn<void*(void*)>("game.fn.item_get_data");
        void* idata = gid ? gid(item) : nullptr;
        if (idata && Ready("UpdateInventoryItemControllerLegend", {BFld("game.field.item_data.flags")})) {
            uint32_t flags = F_<uint32_t>(idata, BFld("game.field.item_data.flags"));
            const bool identified =
                (flags & static_cast<uint32_t>(BCst("game.const.item_flag_identified"))) != 0;
            if (identified) {
                const bool hasRanges = AnalyseRanges(item);
                (void)TakeLastStatRangeResult(item);
                if (hasRanges && InputSource() == kController) {
                    auto ucl = BFn<void*()>("game.fn.ui_controller_legend");
                    legend = ucl ? ucl() : nullptr;
                    label = TryLocalize("d2rloader:D2RLoaderControllerPromptItemRanges");
                    auto icc = BFn<void*()>("game.fn.input_current_controller");
                    void* controller = icc ? icc() : nullptr;
                    auto ibg = BFn<int32_t(void*, intptr_t)>("game.fn.input_button_glyph");
                    if (controller && ibg &&
                        ol_cr_bindings_is_bound(g_b, "game.const.button_right_trigger", OL_CR_BIND_CONST)) {
                        glyph = ibg(controller, BCst("game.const.button_right_trigger"));
                    }
                    shouldShow = (legend != nullptr && label != nullptr && label[0] != '\0' && glyph != 0);
                }
            }
        }
    }

    if (shouldShow) {
        if (g_ranges_legend_active && g_ranges_legend_glyph != 0 && g_ranges_legend_glyph != glyph) {
            ClearItemRangesControllerLegend();
        }
        if (AddControllerLegendPromptImpl(legend, glyph, label)) {
            g_ranges_legend_active = true;
            g_ranges_legend_touched = true;
            g_ranges_legend_glyph = glyph;
        } else {
            ClearItemRangesControllerLegend();
        }
    } else {
        ClearItemRangesControllerLegend();
    }
}

/* 7.6 ResolveInventoryItemTooltipDropText (1057) */
const char* ResolveInventoryItemTooltipDropText(const void* key) {
    auto pposi = BFn<bool()>(
                     "svc.panel.player_page_open_with_stock_inventory");
    auto slk = BFn<const char*(const char*, const char*, bool)>(
                   "game.fn.string_lookup_by_key");

    if (pposi && pposi()) {
        const char* r = slk ? slk("d2r",
            "InventoryItemTooltipAppenderMove", true) : nullptr;
        if (r) return r;
    } else {
        if (key && Ready("ResolveInventoryItemTooltipDropText", {BFld("game.field.string_view.data")})) {
            const char* kd = CF_<const char*>(key,
                                 BFld("game.field.string_view.data"));
            if (kd) {
                const char* r = slk ? slk("d2r", kd, true) : nullptr;
                if (r) return r;
            }
        }
    }
    auto** mst = static_cast<const char**>(BVar("game.var.missing_string_text"));
    if (mst && *mst) return *mst;
    return "";
}

} /* anonymous namespace */

void ol::cr::items::RecordTooltipText(void* item, const void* text, bool rangeHint) {
    auto* s = static_cast<const char*>(text);
    tooltip_cache_record(item, s ? std::string_view(s) : std::string_view{}, rangeHint);
}

void ol::cr::items::SetRangeAnalyzerForTest(RangeAnalyzerFn fn) {
    g_range_analyzer = fn ? fn : &ol::cr::items::DefaultAnalyseItemRanges;
}

void ol::cr::items::AddControllerLegendPrompt(void* legend, int32_t glyph, const char* text) {
    (void)AddControllerLegendPromptImpl(legend, glyph, text);
}

extern "C" void ol_cr_items_tick_controller_legend(void) {
    if (!g_ranges_legend_active) return;
    if (g_ranges_legend_touched) {
        g_ranges_legend_touched = false;
        return;
    }
    ClearItemRangesControllerLegend();
}

/* ================================================================
 * Registration
 * ================================================================ */

// The game reads these results at this width; the export table erases the type, so pin it here.
static_assert(std::is_same_v<decltype(&CanEquipItemPairTargetDefault),
                             int32_t (*)(void*, void*, void*, int32_t)>,
              "1080: the game tests all of eax");
static_assert(std::is_same_v<decltype(&CanEquipItemPairTargetLocationModel),
                             int32_t (*)(void*, void*, void*, int32_t)>,
              "1081: the game tests all of eax");
static_assert(std::is_same_v<decltype(&FormatItemPropertiesWithTooltipOverlay),
                             uint64_t (*)(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                          uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)>,
              "1109: the game passes ten arguments and its caller returns the result");

extern "C"
void ol_cr_register_items(ol_cr_export_table_t* exports,
                          const ol_cr_bindings_t* bindings) {
    if (!exports || !bindings) return;
    g_b = bindings;
    auto wide_read_unit_stat = reinterpret_cast<ol::cr::items::ReadWideUnitBaseStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1243));
    auto wide_read_list_stat = reinterpret_cast<ol::cr::items::ReadWideListStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, 1241));
    InitStatRanges(bindings, wide_read_unit_stat, wide_read_list_stat);
    g_can_equip_item_pair = reinterpret_cast<CanEquipItemPairFn*>(
        ol_cr_export_table_find_by_ordinal(exports, 2003));
    tc.clear();
    tls_inactive_charm_pending = false;
    tls_property_overlay = {};
    g_ranges_legend_active = false;
    g_ranges_legend_touched = false;
    g_ranges_legend_glyph = 0;
    g_range_analyzer = &ol::cr::items::DefaultAnalyseItemRanges;
    g_unbound.reset();

#define R(ord, nm, fn) \
    ol_cr_export_table_register(exports, ord, nm, ol::cr::record::export_fn<&fn>())

    R(1006, "GetItemName",                              GetItemName);
    R(1042, "OpenLootFilterItemPanel",                  OpenLootFilterItemPanel);
    R(1045, "RelocateItemInLocationModel",              RelocateItemInLocationModel);
    R(1046, "ResolveInventoryGridInfo",                 ResolveInventoryGridInfo);
    R(1048, "ActivateInventoryGridWidget",              ActivateInventoryGridWidget);
    R(1049, "PutItemInInventoryGridWidget",             PutItemInInventoryGridWidget);
    R(1050, "PickupItemFromInventoryGridWidget",        PickupItemFromInventoryGridWidget);
    R(1053, "CheckInventoryItemRequirementsForDisplay", CheckInventoryItemRequirementsForDisplay);
    R(1054, "IsCharmUsable",                            IsCharmUsable);
    R(1055, "ResolveCustomPlayerPageInventoryRecordId", ResolveCustomPlayerPageInventoryRecordId);
    R(1056, "DrawInventoryGridItemPlacement",           DrawInventoryGridItemPlacement);
    R(1057, "ResolveInventoryItemTooltipDropText",      ResolveInventoryItemTooltipDropText);
    R(1080, "CanEquipItemPairTargetDefault",            CanEquipItemPairTargetDefault);
    R(1081, "CanEquipItemPairTargetLocationModel",      CanEquipItemPairTargetLocationModel);
    R(1082, "CheckInventorySlotItemRequirements",       CheckInventorySlotItemRequirements);
    R(1094, "UniqueItemsShareCarryOneGroup",            UniqueItemsShareCarryOneGroup);
    R(1097, "PersistChronicleRewardSelection",          PersistChronicleRewardSelection);
    R(1098, "ReceiveChronicleUpdateWithRewardRestore",  ReceiveChronicleUpdateWithRewardRestore);
    R(1099, "BuildItemTooltipWithStatRanges",           BuildItemTooltipWithStatRanges);
    R(1100, "DispatchWidgetTooltipWithStatRangeHint",   DispatchWidgetTooltipWithStatRangeHint);
    R(1101, "IsChronicleRunewordPreview",               IsChronicleRunewordPreview);
    R(1102, "UpdateInventoryItemControllerLegend",      UpdateInventoryItemControllerLegend);
    R(1109, "FormatItemPropertiesWithTooltipOverlay",   FormatItemPropertiesWithTooltipOverlay);
    R(1115, "BuildComparedItemTooltipWithStatRanges",   BuildComparedItemTooltipWithStatRanges);
    R(1126, "IsPlayerItemRecipient",                    IsPlayerItemRecipient);
    R(1223, "BuildItemStatDescriptionOrder",            BuildItemStatDescriptionOrder);
    R(1359, "FormatItemEligibilityNotice",              FormatItemEligibilityNotice);
    R(1371, "ActivateBeltItem",                         ActivateBeltItem);

#undef R
}
