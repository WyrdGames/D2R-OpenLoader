// stash.cpp — Shared-stash tab hooks 135, 136, 138–143 and the add_shared_tabs setting (stash-tabs.md).
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "stash_state.hpp"
#include "openloader/compat/d2rcore_fallback.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>

/* The game's original of every wrapper export: with one unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_stash_required[] = {
    {"game.slot.build_shared_tab_list", OL_CR_BIND_FN},
    {"game.slot.create_model_component", OL_CR_BIND_FN},
    {"game.slot.load_unit_definition", OL_CR_BIND_FN},
    {"game.slot.release_render_entity", OL_CR_BIND_FN},
    {"game.slot.select_stash_panel_unit", OL_CR_BIND_FN},
    {"game.slot.shared_stash_142", OL_CR_BIND_FN},
    {"game.slot.translate_client_unit", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

namespace {

constexpr int32_t kTabsMax = 995;
constexpr int32_t kTabsWarnAbove = 500;
constexpr uint32_t kStatGold = 15;
constexpr uint32_t kItemModeStored = 0;
constexpr uint8_t kSharedStashPage = 4;
constexpr uint8_t kStashCategoryShared = 1;
constexpr int32_t kInventoryMagic = 0x01020304;
constexpr uint32_t kVkShift = 0x10;
constexpr uint32_t kVkControl = 0x11;
constexpr uint32_t kKeyHeld = 0x8000;
constexpr size_t kOutHandleBytes = 16;
constexpr uint32_t kNoEntity = 0xFFFFF;
constexpr std::string_view kDummyTorsoModel = "objects/dummy/ambient_sound/model/torso.model";

struct Field {
    intptr_t off = 0;
    bool bound = false;
    const char* name = nullptr;
};

struct Bindings {
    intptr_t (*load_unit_definition)(void*, void*, const char*, void*, uint64_t, void*, int32_t, uint64_t, bool,
                                     uint64_t) = nullptr;
    void* (*create_model_component)(void*, void*, uint32_t) = nullptr;
    intptr_t (*select_stash_panel_unit)(void*, void*) = nullptr;
    void (*translate_client_unit)(void*, void*, void*, bool) = nullptr;
    void (*release_render_entity)(void*, void*, int32_t, bool) = nullptr;
    void* (*build_shared_tab_list)(void*, void*) = nullptr;
    intptr_t (*shared_stash_142)(intptr_t, intptr_t, intptr_t) = nullptr;

    int32_t (*unit_has_state)(void*, int32_t) = nullptr;
    void* (*client_find_unit)(uint32_t, int32_t) = nullptr;
    void* (*unit_get_inventory)(void*) = nullptr;
    int32_t (*unit_get_base_stat)(void*, intptr_t, int32_t) = nullptr;
    const char* (*model_component_asset_name)(void*) = nullptr;
    uint64_t (*stash_panel_tab_count)(void*) = nullptr;
    bool (*stash_panel_prev_ladder)(void*) = nullptr;
    uint8_t (*stash_panel_category)(void*) = nullptr;
    void* (*stash_panel_selected_tab)(void*) = nullptr;
    int32_t (*client_local_player_index)() = nullptr;
    void* (*client_player_by_index)(int32_t) = nullptr;
    void* (*get_launch_parameters)() = nullptr;

    Field unit_kind{0, false, "game.field.unit.kind"};
    Field unit_id{0, false, "game.field.unit.id"};
    Field unit_mode{0, false, "game.field.unit.mode"};
    Field unit_data{0, false, "game.field.unit.data"};
    Field unit_instance_key{0, false, "game.field.unit.instance_key"};
    Field item_owner_inventory{0, false, "game.field.item_data.owner_inventory"};
    Field item_page{0, false, "game.field.item_data.page"};
    Field inventory_owner{0, false, "game.field.inventory.owner"};
    Field inventory_tag{0, false, "game.field.Inventory.tag"};
    Field inventory_first_item{0, false, "game.field.inventory.first_item"};
    Field translation_unit{0, false, "game.field.unit_translation.unit"};
    Field tab_list_entries{0, false, "game.field.shared_tab_list.entries"};
    Field tab_list_count{0, false, "game.field.shared_tab_list.count"};
    Field tab_entry_unit_id{0, false, "game.field.shared_tab_entry.unit_id"};
    Field stash_panel_active_tab_index{0, false, "game.field.stash_panel.active_tab_index"};
    Field stash_panel_prev_ladder_tab_index{0, false, "game.field.stash_panel.prev_ladder_tab_index"};
    Field launch_extra_shared_tabs{0, false, "game.field.launch_params.extra_shared_tabs"};

    bool state_bound = false;
    int32_t state_shared_stash = 0;
    int32_t kind_player = 0;
    int32_t kind_item = 0;
    bool kinds_bound = false;
    size_t tab_entry_size = 0;

    int32_t (*setting_add_shared_tabs)() = nullptr;
    const char* (*placeholder_definition)() = nullptr;
    uint32_t (*get_async_key_state)(uint32_t) = nullptr;
    bool (*devlog)(const char*) = nullptr;
    void (*log_info)(const char*) = nullptr;
    void (*log_warn)(const char*) = nullptr;
    void (*log_error)(const char*) = nullptr;
};

Bindings g_b;

enum class Shown { None, Unresolved, Body };

struct State {
    std::mutex mu;
    std::unordered_set<uint32_t> bodies;
    std::unordered_set<void*> detached;
    Shown shown = Shown::None;
    uint32_t shown_id = 0;
    std::set<std::string> logged_once;
    bool setting_seen = false;
    int32_t setting_last = 0;
    int32_t setting_active = 0;
};

State& st() {
    static State s;
    return s;
}

enum class Level { Info, Warn, Error };

void log_line(Level level, const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    void (*sink)(const char*) = level == Level::Error ? g_b.log_error
                                : level == Level::Warn ? g_b.log_warn
                                                       : g_b.log_info;
    if (sink) sink(line);
    else std::fprintf(stderr, "%s\n", line);
}

bool first_time(const std::string& key) {
    std::lock_guard lock(st().mu);
    return st().logged_once.insert(key).second;
}

void log_unbound_once(const char* hook, const char* binding) {
    if (first_time(std::string(hook) + '|' + binding))
        log_line(Level::Error, "%s: %s is unbound; falling back to the game's behaviour.", hook, binding);
}

bool fields_bound(const char* hook, std::initializer_list<const Field*> fields) {
    for (const Field* f : fields)
        if (!f->bound) {
            log_unbound_once(hook, f->name);
            return false;
        }
    return true;
}

template <typename T>
T rd(const void* base, const Field& f) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(base) + f.off, sizeof(T));
    return v;
}

template <typename T>
void wr(void* base, const Field& f, T v) {
    std::memcpy(static_cast<uint8_t*>(base) + f.off, &v, sizeof(T));
}

bool devlog_models() {
    return g_b.devlog && g_b.devlog("models");
}

bool in_shared_stash(const char* hook, void* unit) {
    if (!unit) return false;
    if (!g_b.unit_has_state) {
        log_unbound_once(hook, "game.fn.unit_has_state");
        return false;
    }
    if (!g_b.state_bound) {
        log_unbound_once(hook, "game.const.state_shared_stash");
        return false;
    }
    return g_b.unit_has_state(unit, g_b.state_shared_stash) != 0;
}

// Remembers unit as a tab body when it is in the shared-stash state; returns whether it is.
bool track_tab_body(const char* hook, void* unit) {
    if (!in_shared_stash(hook, unit)) return false;
    if (fields_bound(hook, {&g_b.unit_id})) ol::cr::stash::note_tab_body(rd<uint32_t>(unit, g_b.unit_id));
    return true;
}

void update_shown_from_panel(const char* hook, void* panel) {
    {
        std::lock_guard lock(st().mu);
        st().shown = Shown::Unresolved;
        st().shown_id = 0;
    }
    if (!panel) return;
    if (!g_b.stash_panel_category) {
        log_unbound_once(hook, "game.fn.stash_panel_category");
        return;
    }
    if (!g_b.stash_panel_selected_tab) {
        log_unbound_once(hook, "game.fn.stash_panel_selected_tab");
        return;
    }
    if (!fields_bound(hook, {&g_b.tab_entry_unit_id})) return;
    if (g_b.stash_panel_category(panel) != kStashCategoryShared) return;
    void* node = g_b.stash_panel_selected_tab(panel);
    if (!node) return;
    const uint32_t id = rd<uint32_t>(node, g_b.tab_entry_unit_id);
    if (id == 0) return;
    std::lock_guard lock(st().mu);
    st().shown = Shown::Body;
    st().shown_id = id;
}

void reattach(void* handle) {
    if (!handle) return;
    std::lock_guard lock(st().mu);
    st().detached.erase(handle);
}

bool take_detached(void* handle) {
    if (!handle) return false;
    std::lock_guard lock(st().mu);
    return st().detached.erase(handle) != 0;
}

std::string normalise_path(std::string_view p) {
    std::string out(p);
    for (char& c : out) c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool ends_with_path(const char* asset, std::string_view suffix) {
    if (!asset || suffix.empty()) return false;
    const std::string a = normalise_path(asset);
    const std::string s = normalise_path(suffix);
    return a.size() >= s.size() && a.compare(a.size() - s.size(), s.size(), s) == 0;
}

const char* placeholder_path(const char* hook) {
    const char* p = g_b.placeholder_definition ? g_b.placeholder_definition() : nullptr;
    if (p && *p) return p;
    if (first_time("placeholder"))
        log_line(Level::Error,
                 "%s: OpenLoader's shared stash tab placeholder definition cannot be served "
                 "(core.paths.stash_placeholder_definition is %s); tab bodies keep the game's own definition.",
                 hook, g_b.placeholder_definition ? "empty" : "unbound");
    return nullptr;
}

/* 143: the asset path is argument 3 and the unit is argument 6. */
intptr_t LoadUnitDefinition(void* a1, void* a2, const char* asset_path, void* a4, uint64_t a5, void* unit, int32_t a7,
                            uint64_t a8, bool a9, uint64_t a10) {
    static constexpr const char* kName = "LoadUnitDefinition";
    if (!g_b.load_unit_definition) {
        log_unbound_once(kName, "game.slot.load_unit_definition");
        return 0;
    }
    try {
        if (track_tab_body(kName, unit))
            if (const char* p = placeholder_path(kName)) asset_path = p;
    } catch (...) {}
    return g_b.load_unit_definition(a1, a2, asset_path, a4, a5, unit, a7, a8, a9, a10);
}

/* 136 */
void* CreateModelComponent(void* ctx, void* model_ref, uint32_t entity_id) {
    static constexpr const char* kName = "CreateModelComponent";
    if (!g_b.create_model_component) {
        log_unbound_once(kName, "game.slot.create_model_component");
        return nullptr;
    }
    const char* asset = nullptr;
    try {
        if (model_ref && g_b.model_component_asset_name) asset = g_b.model_component_asset_name(model_ref);
        const char* shown_asset = asset ? asset : "";
        const bool has_entity = entity_id && entity_id != kNoEntity;
        bool hidden = has_entity && ol::cr::stash::is_tab_body(entity_id);
        if (!hidden && has_entity && g_b.client_find_unit && g_b.kinds_bound)
            hidden = track_tab_body(kName, g_b.client_find_unit(entity_id, g_b.kind_player));
        if (hidden) {
            if (devlog_models())
                log_line(Level::Info, "[MODEL] create skipped hidden shared stash proxy entity=%u component=%p asset=%s",
                         entity_id, model_ref, shown_asset);
            return nullptr;
        }
        const char* own = g_b.placeholder_definition ? g_b.placeholder_definition() : nullptr;
        if (ends_with_path(asset, kDummyTorsoModel) || (own && ends_with_path(asset, own))) {
            if (devlog_models())
                log_line(Level::Info, "[MODEL] create skipped shared stash proxy placeholder entity=%u component=%p asset=%s",
                         entity_id, model_ref, shown_asset);
            return nullptr;
        }
        if (devlog_models()) {
            log_line(Level::Info, "[MODEL] create begin entity=%u component=%p asset=%s", entity_id, model_ref, shown_asset);
            void* r = g_b.create_model_component(ctx, model_ref, entity_id);
            log_line(Level::Info, "[MODEL] create end entity=%u component=%p asset=%s result=%p", entity_id, model_ref,
                     shown_asset, r);
            return r;
        }
    } catch (...) {}
    return g_b.create_model_component(ctx, model_ref, entity_id);
}

bool item_hidden(void* item) {
    static constexpr const char* kName = "TranslateClientUnit";
    if (!g_b.kinds_bound || !fields_bound(kName, {&g_b.unit_kind, &g_b.unit_mode, &g_b.unit_data}))
        return false;
    if (rd<int32_t>(item, g_b.unit_kind) != g_b.kind_item) return false;
    if (rd<uint32_t>(item, g_b.unit_mode) != kItemModeStored) return false;
    void* data = rd<void*>(item, g_b.unit_data);
    if (!data || !fields_bound(kName, {&g_b.item_owner_inventory, &g_b.item_page, &g_b.inventory_owner, &g_b.unit_id}))
        return false;
    void* inv = rd<void*>(data, g_b.item_owner_inventory);
    void* owner = inv ? rd<void*>(inv, g_b.inventory_owner) : nullptr;
    const bool in_tab = owner && in_shared_stash(kName, owner);
    const bool page_shared = rd<uint8_t>(data, g_b.item_page) == kSharedStashPage;
    Shown shown;
    uint32_t shown_id;
    {
        std::lock_guard lock(st().mu);
        shown = st().shown;
        shown_id = st().shown_id;
    }
    switch (shown) {
    case Shown::None: return in_tab || page_shared;
    case Shown::Unresolved: return in_tab;
    case Shown::Body: return in_tab && rd<uint32_t>(owner, g_b.unit_id) != shown_id;
    }
    return false;
}

/* 139 */
void TranslateClientUnit(void* ctx, void* out_handle, void* record, bool a4) {
    static constexpr const char* kName = "TranslateClientUnit";
    try {
        // Without the handle field a hidden item's entity could not be protected from release, so do nothing.
        void* unit = record && fields_bound(kName, {&g_b.unit_instance_key, &g_b.translation_unit})
                         ? rd<void*>(record, g_b.translation_unit)
                         : nullptr;
        if (unit) {
            track_tab_body(kName, unit);
            void* handle = rd<void*>(unit, g_b.unit_instance_key);
            if (item_hidden(unit)) {
                ol::cr::stash::detach_entity(handle);
                if (out_handle) std::memset(out_handle, 0, kOutHandleBytes);
                wr<void*>(record, g_b.translation_unit, nullptr);
                return;
            }
            reattach(handle);
        }
    } catch (...) {}
    if (!g_b.translate_client_unit) {
        log_unbound_once(kName, "game.slot.translate_client_unit");
        return;
    }
    g_b.translate_client_unit(ctx, out_handle, record, a4);
}

/* 140 */
void ReleaseRenderEntity(void* ctx, void* handle, int32_t a3, bool a4) {
    try {
        if (take_detached(handle)) return;
    } catch (...) {}
    if (!g_b.release_render_entity) {
        log_unbound_once("ReleaseRenderEntity", "game.slot.release_render_entity");
        return;
    }
    g_b.release_render_entity(ctx, handle, a3, a4);
}

bool tab_entry_kept(uint32_t unit_id) {
    if (unit_id == 0) return false;
    void* unit = g_b.client_find_unit(unit_id, g_b.kind_player);
    if (!unit) return false;
    void* inv = g_b.unit_get_inventory(unit);
    if (inv && rd<int32_t>(inv, g_b.inventory_tag) == kInventoryMagic && rd<void*>(inv, g_b.inventory_first_item))
        return true;
    return g_b.unit_get_base_stat(unit, kStatGold, 0) > 0;
}

/* 141 */
void* BuildSharedTabList(void* list, void* inventory) {
    static constexpr const char* kName = "BuildSharedTabList";
    if (!g_b.build_shared_tab_list) {
        log_unbound_once(kName, "game.slot.build_shared_tab_list");
        return list;
    }
    g_b.build_shared_tab_list(list, inventory);
    try {
        if (!list) return list;
        if (!fields_bound(kName, {&g_b.tab_list_entries, &g_b.tab_list_count, &g_b.tab_entry_unit_id,
                                  &g_b.inventory_tag, &g_b.inventory_first_item}))
            return list;
        if (!g_b.client_find_unit || !g_b.unit_get_inventory || !g_b.unit_get_base_stat || !g_b.kinds_bound ||
            g_b.tab_entry_size < sizeof(void*)) {
            log_unbound_once(kName, !g_b.client_find_unit ? "game.fn.client_find_unit"
                                    : !g_b.unit_get_inventory ? "game.fn.unit_get_inventory"
                                    : !g_b.unit_get_base_stat ? "game.fn.unit_get_base_stat"
                                    : !g_b.kinds_bound ? "game.const.unit_kind_player"
                                                       : "game.const.shared_tab_entry_size");
            return list;
        }
        auto* entries = rd<uint8_t*>(list, g_b.tab_list_entries);
        const uint64_t count = rd<uint64_t>(list, g_b.tab_list_count);
        if (!entries) return list;
        uint64_t kept = 0;
        for (uint64_t i = 0; i < count; ++i) {
            uint8_t* entry = entries + static_cast<size_t>(i) * g_b.tab_entry_size;
            const uint8_t* node = nullptr;
            std::memcpy(&node, entry, sizeof(node));
            if (!node || !tab_entry_kept(rd<uint32_t>(node, g_b.tab_entry_unit_id))) continue;
            if (kept != i) std::memmove(entries + static_cast<size_t>(kept) * g_b.tab_entry_size, entry, g_b.tab_entry_size);
            ++kept;
        }
        wr<uint64_t>(list, g_b.tab_list_count, kept);
    } catch (...) {}
    return list;
}

/* 142 */
intptr_t SharedStashForward142(intptr_t a1, intptr_t a2, intptr_t a3) {
    if (!g_b.shared_stash_142) {
        log_unbound_once("SharedStashForward142", "game.slot.shared_stash_142");
        return 0;
    }
    return g_b.shared_stash_142(a1, a2, a3);
}

/* 138 */
intptr_t SelectStashPanelUnit(void* panel, void* player_unit) {
    static constexpr const char* kName = "SelectStashPanelUnit";
    try {
        update_shown_from_panel(kName, panel);
    } catch (...) {}
    if (!g_b.select_stash_panel_unit) {
        log_unbound_once(kName, "game.slot.select_stash_panel_unit");
        return 0;
    }
    return g_b.select_stash_panel_unit(panel, player_unit);
}

bool key_held(uint32_t vk) {
    return g_b.get_async_key_state && (g_b.get_async_key_state(vk) & kKeyHeld) != 0;
}

/* 135 */
void StepSharedStashTab(void* panel, bool direction, bool wrap) {
    static constexpr const char* kName = "StepSharedStashTab";
    try {
        if (!panel) return;
        if (!g_b.stash_panel_tab_count) {
            log_unbound_once(kName, "game.fn.stash_panel_tab_count");
            return;
        }
        if (!g_b.stash_panel_prev_ladder) {
            log_unbound_once(kName, "game.fn.stash_panel_prev_ladder");
            return;
        }
        if (!fields_bound(kName, {&g_b.stash_panel_active_tab_index, &g_b.stash_panel_prev_ladder_tab_index}))
            return;
        if (!g_b.client_local_player_index) {
            log_unbound_once(kName, "game.fn.client_local_player_index");
            return;
        }
        if (!g_b.client_player_by_index) {
            log_unbound_once(kName, "game.fn.client_player_by_index");
            return;
        }
        if (!g_b.select_stash_panel_unit) {
            log_unbound_once(kName, "game.slot.select_stash_panel_unit");
            return;
        }

        const uint64_t count = g_b.stash_panel_tab_count(panel);
        if (count == 0) return;

        const bool prev_ladder = g_b.stash_panel_prev_ladder(panel);
        const Field& idx_field = prev_ladder ? g_b.stash_panel_prev_ladder_tab_index : g_b.stash_panel_active_tab_index;
        uint64_t cur = rd<uint64_t>(panel, idx_field);
        if (cur >= count) cur = count - 1;

        const uint64_t step = wrap ? 1u : key_held(kVkControl) ? 10u : key_held(kVkShift) ? 5u : 1u;
        uint64_t next = cur;
        if (wrap) {
            const uint64_t delta = step % count;
            if (direction) next = (cur + delta) % count;
            else next = (cur >= delta) ? (cur - delta) : (count - (delta - cur));
        } else {
            if (direction) next = (count - 1 - cur <= step) ? (count - 1) : (cur + step);
            else next = (cur <= step) ? 0 : (cur - step);
        }
        if (next == cur) return;

        const int32_t local_idx = g_b.client_local_player_index();
        if (local_idx < 0 || local_idx >= 8) return;
        void* local_player = g_b.client_player_by_index(local_idx);
        if (!local_player) return;

        wr<uint64_t>(panel, idx_field, next);
        update_shown_from_panel(kName, panel);
        g_b.select_stash_panel_unit(panel, local_player);
    } catch (...) {}
}

// Validates the configured value once per change; an out-of-range value keeps the previous valid one.
int32_t read_shared_tabs_setting() {
    const int32_t v = g_b.setting_add_shared_tabs();
    int32_t active;
    bool changed;
    {
        std::lock_guard lock(st().mu);
        changed = !st().setting_seen || st().setting_last != v;
        st().setting_seen = true;
        st().setting_last = v;
        if (changed && v >= 0 && v <= kTabsMax) st().setting_active = v;
        active = st().setting_active;
    }
    if (changed && (v < 0 || v > kTabsMax))
        log_line(Level::Error, "[d2rcore.stash] add_shared_tabs must be an integer from 0 to %d; keeping %d.", kTabsMax,
                 active);
    else if (changed && v > kTabsWarnAbove)
        log_line(Level::Warn,
                 "[d2rcore.stash] add_shared_tabs = %d: retail D2R may crash with more than about %d shared stash tabs.",
                 v, kTabsWarnAbove);
    return active;
}

template <typename T>
void bind_fn(T& out, const ol_cr_bindings_t* b, const char* name) {
    out = reinterpret_cast<T>(ol_cr_bindings_get_fn(b, name));
}

void bind_field(const ol_cr_bindings_t* b, Field& f) {
    f.off = ol_cr_bindings_get_field(b, f.name);
    f.bound = ol_cr_bindings_is_bound(b, f.name, OL_CR_BIND_FIELD);
}

} // namespace

namespace ol::cr::stash {

void note_tab_body(uint32_t unit_id) {
    if (unit_id == 0) return;
    std::lock_guard lock(st().mu);
    st().bodies.insert(unit_id);
}

void detach_entity(void* handle) {
    if (!handle) return;
    std::lock_guard lock(st().mu);
    st().detached.insert(handle);
}

void reset_tab_tracking() {
    std::lock_guard lock(st().mu);
    st().bodies.clear();
    st().detached.clear();
    st().shown = Shown::None;
    st().shown_id = 0;
}

void apply_shared_tabs(void* launch_params) {
    static constexpr const char* kName = "add_shared_tabs";
    try {
        if (!launch_params) {
            if (!g_b.get_launch_parameters) {
                log_unbound_once(kName, "game.fn.get_launch_parameters");
                return;
            }
            launch_params = g_b.get_launch_parameters();
        }
        if (!launch_params || !fields_bound(kName, {&g_b.launch_extra_shared_tabs})) return;
        if (!g_b.setting_add_shared_tabs) {
            log_unbound_once(kName, "core.settings.add_shared_tabs");
            return;
        }
        wr<int32_t>(launch_params, g_b.launch_extra_shared_tabs, read_shared_tabs_setting());
    } catch (...) {}
}

bool is_tab_body(uint32_t unit_id) {
    std::lock_guard lock(st().mu);
    return st().bodies.count(unit_id) != 0;
}

bool is_detached(void* handle) {
    std::lock_guard lock(st().mu);
    return st().detached.count(handle) != 0;
}

void reset_for_tests() {
    reset_tab_tracking();
    std::lock_guard lock(st().mu);
    st().logged_once.clear();
    st().setting_seen = false;
    st().setting_last = 0;
    st().setting_active = 0;
}

} // namespace ol::cr::stash

extern "C" void ol_cr_register_stash(ol_cr_export_table_t* exports, const ol_cr_bindings_t* b) {
    if (!exports || !b) return;
    g_b = Bindings{};
    bind_fn(g_b.load_unit_definition, b, "game.slot.load_unit_definition");
    bind_fn(g_b.create_model_component, b, "game.slot.create_model_component");
    bind_fn(g_b.select_stash_panel_unit, b, "game.slot.select_stash_panel_unit");
    bind_fn(g_b.translate_client_unit, b, "game.slot.translate_client_unit");
    bind_fn(g_b.release_render_entity, b, "game.slot.release_render_entity");
    bind_fn(g_b.build_shared_tab_list, b, "game.slot.build_shared_tab_list");
    bind_fn(g_b.shared_stash_142, b, "game.slot.shared_stash_142");

    bind_fn(g_b.unit_has_state, b, "game.fn.unit_has_state");
    bind_fn(g_b.client_find_unit, b, "game.fn.client_find_unit");
    bind_fn(g_b.unit_get_inventory, b, "game.fn.unit_get_inventory");
    bind_fn(g_b.unit_get_base_stat, b, "game.fn.unit_get_base_stat");
    bind_fn(g_b.model_component_asset_name, b, "game.fn.model_component_asset_name");
    bind_fn(g_b.stash_panel_tab_count, b, "game.fn.stash_panel_tab_count");
    bind_fn(g_b.stash_panel_prev_ladder, b, "game.fn.stash_panel_prev_ladder");
    bind_fn(g_b.stash_panel_category, b, "game.fn.stash_panel_category");
    bind_fn(g_b.stash_panel_selected_tab, b, "game.fn.stash_panel_selected_tab");
    bind_fn(g_b.client_local_player_index, b, "game.fn.client_local_player_index");
    bind_fn(g_b.client_player_by_index, b, "game.fn.client_player_by_index");
    bind_fn(g_b.get_launch_parameters, b, "game.fn.get_launch_parameters");

    for (Field* f : {&g_b.unit_kind, &g_b.unit_id, &g_b.unit_mode, &g_b.unit_data, &g_b.unit_instance_key,
                      &g_b.item_owner_inventory, &g_b.item_page, &g_b.inventory_owner, &g_b.inventory_tag,
                      &g_b.inventory_first_item, &g_b.translation_unit, &g_b.tab_list_entries, &g_b.tab_list_count,
                      &g_b.tab_entry_unit_id, &g_b.stash_panel_active_tab_index,
                      &g_b.stash_panel_prev_ladder_tab_index, &g_b.launch_extra_shared_tabs})
        bind_field(b, *f);

    g_b.state_bound = ol_cr_bindings_is_bound(b, "game.const.state_shared_stash", OL_CR_BIND_CONST);
    g_b.state_shared_stash = static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.state_shared_stash"));
    g_b.kinds_bound = ol_cr_bindings_is_bound(b, "game.const.unit_kind_player", OL_CR_BIND_CONST) &&
                      ol_cr_bindings_is_bound(b, "game.const.unit_kind_item", OL_CR_BIND_CONST);
    g_b.kind_player = static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.unit_kind_player"));
    g_b.kind_item = static_cast<int32_t>(ol_cr_bindings_get_const(b, "game.const.unit_kind_item"));
    const intptr_t entry_size = ol_cr_bindings_get_const(b, "game.const.shared_tab_entry_size");
    g_b.tab_entry_size = entry_size > 0 ? static_cast<size_t>(entry_size) : 0;

    bind_fn(g_b.setting_add_shared_tabs, b, "core.settings.add_shared_tabs");
    bind_fn(g_b.placeholder_definition, b, "core.paths.stash_placeholder_definition");
    bind_fn(g_b.get_async_key_state, b, "core.fn.get_async_key_state");
    bind_fn(g_b.devlog, b, "d2rloader.devlog");
    bind_fn(g_b.log_info, b, "core.log.info");
    bind_fn(g_b.log_warn, b, "core.log.warn");
    bind_fn(g_b.log_error, b, "core.log.error");

#define REG(ord, name, fn) \
    ol_cr_export_table_register(exports, (ord), (name), reinterpret_cast<void (*)(void)>(&(fn)))
    REG(135, "StepSharedStashTab", StepSharedStashTab);
    REG(136, "CreateModelComponent", CreateModelComponent);
    REG(138, "SelectStashPanelUnit", SelectStashPanelUnit);
    REG(139, "TranslateClientUnit", TranslateClientUnit);
    REG(140, "ReleaseRenderEntity", ReleaseRenderEntity);
    REG(141, "BuildSharedTabList", BuildSharedTabList);
    REG(142, "SharedStashForward142", SharedStashForward142);
    REG(143, "LoadUnitDefinition", LoadUnitDefinition);
#undef REG
}
