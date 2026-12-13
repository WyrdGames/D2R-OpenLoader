// test_stash.cpp — Vectors V200–V276 for the stash group (docs/specs/d2rcore-compat/stash-tabs.md).
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "cr_harness.hpp"
#include "stash_state.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

extern "C" void ol_cr_register_stash(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

namespace {

struct FUnit {
    int32_t kind = 0;
    uint32_t id = 0;
    uint32_t mode = 0;
    void* data = nullptr;
    void* ikey = nullptr;
};
struct FItemData {
    void* inv = nullptr;
    uint8_t page = 0;
};
struct FInv {
    int32_t tag = 0x01020304;
    void* owner = nullptr;
    void* first_item = nullptr;
};
struct FRecord {
    void* unit = nullptr;
};
struct FTabNode {
    uint32_t pad = 0;
    uint32_t unit_id = 0;
    uint32_t tag = 0;
};
struct FList {
    FTabNode** entries = nullptr;
    uint64_t count = 0;
    uint64_t capacity = 0;
};
struct FPanel {
    uint64_t active_tab_index = 0;
    uint64_t prev_ladder_tab_index = 0;
    uint8_t category = 1;
    bool prev_ladder = false;
    std::vector<FTabNode*> tabs;
    FTabNode* explicit_selected = nullptr;
    bool use_explicit_selected = false;
};
struct FLaunch {
    int32_t pad = 0;
    int32_t extra_tabs = 0;
};
struct FModel {
    const char* asset = nullptr;
};
// The caller passes 136 a pointer to its shared_ptr to the model.
struct FModelRef {
    FModel* model = nullptr;
    void* control = nullptr;
};
struct Model {
    FModel m;
    FModelRef ref{&m, nullptr};
    explicit Model(const char* asset) : m{asset} {}
};

constexpr intptr_t kPlayer = 0;
constexpr intptr_t kItem = 4;
constexpr intptr_t kStateShared = 186;
constexpr const char* kPlaceholder = "data/openloader/stash/openloader_stash_tab_body.json";

struct Logged {
    std::string level, text;
};

struct Mock {
    std::set<void*> in_state;
    std::map<uint32_t, void*> units;
    std::map<void*, void*> inventories;
    std::map<void*, int32_t> gold;
    std::vector<Logged> logs;
    bool devlog_models = false;
    std::map<uint32_t, uint32_t> keys;
    int32_t setting = 0;
    const char* placeholder = kPlaceholder;
    FLaunch launch;
    int32_t local_player_index = 3;
    std::map<int32_t, void*> players_by_index;
    int player_by_index_calls = 0;
    std::map<void*, void*> selected;

    int orig_calls = 0;
    const char* last_path = nullptr;
    void* last_a = nullptr;
    void* last_b = nullptr;
    intptr_t last_c = 0, last_d = 0, last_e = 0, last_f = 0, last_g = 0, last_h = 0;
    bool last_flag = false;
    intptr_t ret = 0x5150;
};
Mock M;

void log_to(const char* level, const char* t) { M.logs.push_back({level, t}); }
void f_log_info(const char* t) { log_to("INFO", t); }
void f_log_warn(const char* t) { log_to("WARN", t); }
void f_log_error(const char* t) { log_to("ERROR", t); }
bool f_devlog(const char* cat) { return M.devlog_models && std::strcmp(cat, "models") == 0; }
int32_t f_has_state(void* u, int32_t s) { return s == kStateShared && M.in_state.count(u) ? 1 : 0; }
void* f_find_unit(uint32_t id, int32_t kind) {
    if (kind != kPlayer) return nullptr;
    auto it = M.units.find(id);
    return it == M.units.end() ? nullptr : it->second;
}
void* f_get_inventory(void* u) {
    auto it = M.inventories.find(u);
    return it == M.inventories.end() ? nullptr : it->second;
}
int32_t f_base_stat(void* u, intptr_t stat, int32_t layer) {
    if (stat != 15 || layer != 0) return 0;
    auto it = M.gold.find(u);
    return it == M.gold.end() ? 0 : it->second;
}
const char* f_asset_name(void* ref) { return static_cast<FModelRef*>(ref)->model->asset; }
uint64_t f_panel_tab_count(void* p) { return p ? static_cast<FPanel*>(p)->tabs.size() : 0; }
bool f_panel_prev_ladder(void* p) { return p && static_cast<FPanel*>(p)->prev_ladder; }
uint8_t f_panel_category(void* p) { return p ? static_cast<FPanel*>(p)->category : 0; }
void* f_panel_selected_tab(void* p) {
    if (!p) return nullptr;
    auto* panel = static_cast<FPanel*>(p);
    if (panel->use_explicit_selected) return panel->explicit_selected;
    const uint64_t idx = panel->prev_ladder ? panel->prev_ladder_tab_index : panel->active_tab_index;
    return idx < panel->tabs.size() ? panel->tabs[idx] : nullptr;
}
int32_t f_local_player_index() { return M.local_player_index; }
void* f_player_by_index(int32_t idx) {
    ++M.player_by_index_calls;
    auto it = M.players_by_index.find(idx);
    return it == M.players_by_index.end() ? nullptr : it->second;
}
void* f_get_launch() { return &M.launch; }
uint32_t f_key(uint32_t vk) { return M.keys.count(vk) ? M.keys[vk] : 0; }
int32_t f_setting() { return M.setting; }
const char* f_placeholder() { return M.placeholder; }

intptr_t o_load_def(void* a1, void* a2, const char* path, void* a4, uint64_t a5, void* unit, int32_t a7, uint64_t a8,
                    bool a9, uint64_t a10) {
    ++M.orig_calls;
    M.last_a = a1;
    M.last_b = a2;
    M.last_path = path;
    M.last_c = reinterpret_cast<intptr_t>(a4);
    M.last_d = static_cast<intptr_t>(a5);
    M.last_e = reinterpret_cast<intptr_t>(unit);
    M.last_f = a7;
    M.last_g = static_cast<intptr_t>(a8);
    M.last_flag = a9;
    M.last_h = static_cast<intptr_t>(a10);
    return M.ret;
}
void* o_create_model(void* ctx, void* comp, uint32_t id) {
    ++M.orig_calls;
    M.last_a = ctx;
    M.last_b = comp;
    M.last_c = id;
    return reinterpret_cast<void*>(M.ret);
}
intptr_t o_select(void* panel, void* unit) {
    ++M.orig_calls;
    M.last_a = panel;
    M.last_b = unit;
    M.selected[panel] = unit;
    return M.ret;
}
void o_translate(void* ctx, void* out, void* rec, bool flag) {
    ++M.orig_calls;
    M.last_a = ctx;
    M.last_b = out;
    M.last_c = reinterpret_cast<intptr_t>(rec);
    M.last_flag = flag;
}
void o_release(void* ctx, void* handle, int32_t a, bool b) {
    ++M.orig_calls;
    M.last_a = ctx;
    M.last_b = handle;
    M.last_c = a;
    M.last_flag = b;
}
void* o_build_list(void* list, void* inventory) {
    ++M.orig_calls;
    M.last_a = list;
    M.last_b = inventory;
    return nullptr;
}
intptr_t o_142(intptr_t a, intptr_t b, intptr_t c) {
    ++M.orig_calls;
    M.last_c = a * 100 + b * 10 + c;
    return M.ret;
}

template <typename F>
void (*vp(F* f))(void) {
    return reinterpret_cast<void (*)(void)>(f);
}

ol::cr::ExportTable* g_exports = nullptr;

void setup(const std::set<std::string>& skip = {}, intptr_t entry_size = static_cast<intptr_t>(sizeof(FTabNode*))) {
    M = Mock{};
    ol::cr::stash::reset_for_tests();
    ol::cr::Bindings b;
    auto fn = [&](const char* n, void (*f)(void)) {
        if (!skip.count(n)) b.set_fn(n, f);
    };
    auto fld = [&](const char* n, intptr_t off) {
        if (!skip.count(n)) b.set_field(n, off);
    };
    auto cst = [&](const char* n, intptr_t v) {
        if (!skip.count(n)) b.set_const(n, v);
    };
    fn("game.slot.load_unit_definition", vp(&o_load_def));
    fn("game.slot.create_model_component", vp(&o_create_model));
    fn("game.slot.select_stash_panel_unit", vp(&o_select));
    fn("game.slot.translate_client_unit", vp(&o_translate));
    fn("game.slot.release_render_entity", vp(&o_release));
    fn("game.slot.build_shared_tab_list", vp(&o_build_list));
    fn("game.slot.shared_stash_142", vp(&o_142));
    fn("game.fn.unit_has_state", vp(&f_has_state));
    fn("game.fn.client_find_unit", vp(&f_find_unit));
    fn("game.fn.unit_get_inventory", vp(&f_get_inventory));
    fn("game.fn.unit_get_base_stat", vp(&f_base_stat));
    fn("game.fn.model_component_asset_name", vp(&f_asset_name));
    fn("game.fn.stash_panel_tab_count", vp(&f_panel_tab_count));
    fn("game.fn.stash_panel_prev_ladder", vp(&f_panel_prev_ladder));
    fn("game.fn.stash_panel_category", vp(&f_panel_category));
    fn("game.fn.stash_panel_selected_tab", vp(&f_panel_selected_tab));
    fn("game.fn.client_local_player_index", vp(&f_local_player_index));
    fn("game.fn.client_player_by_index", vp(&f_player_by_index));
    fn("game.fn.get_launch_parameters", vp(&f_get_launch));
    fn("core.settings.add_shared_tabs", vp(&f_setting));
    fn("core.paths.stash_placeholder_definition", vp(&f_placeholder));
    fn("core.fn.get_async_key_state", vp(&f_key));
    fn("d2rloader.devlog", vp(&f_devlog));
    fn("core.log.info", vp(&f_log_info));
    fn("core.log.warn", vp(&f_log_warn));
    fn("core.log.error", vp(&f_log_error));
    fld("game.field.unit.kind", offsetof(FUnit, kind));
    fld("game.field.unit.id", offsetof(FUnit, id));
    fld("game.field.unit.mode", offsetof(FUnit, mode));
    fld("game.field.unit.data", offsetof(FUnit, data));
    fld("game.field.unit.instance_key", offsetof(FUnit, ikey));
    fld("game.field.item_data.owner_inventory", offsetof(FItemData, inv));
    fld("game.field.item_data.page", offsetof(FItemData, page));
    fld("game.field.inventory.owner", offsetof(FInv, owner));
    fld("game.field.Inventory.tag", offsetof(FInv, tag));
    fld("game.field.inventory.first_item", offsetof(FInv, first_item));
    fld("game.field.unit_translation.unit", offsetof(FRecord, unit));
    fld("game.field.shared_tab_list.entries", offsetof(FList, entries));
    fld("game.field.shared_tab_list.count", offsetof(FList, count));
    fld("game.field.shared_tab_entry.unit_id", offsetof(FTabNode, unit_id));
    fld("game.field.stash_panel.active_tab_index", offsetof(FPanel, active_tab_index));
    fld("game.field.stash_panel.prev_ladder_tab_index", offsetof(FPanel, prev_ladder_tab_index));
    fld("game.field.launch_params.extra_shared_tabs", offsetof(FLaunch, extra_tabs));
    cst("game.const.state_shared_stash", kStateShared);
    cst("game.const.unit_kind_player", kPlayer);
    cst("game.const.unit_kind_item", kItem);
    cst("game.const.shared_tab_entry_size", entry_size);
    delete g_exports;
    g_exports = new ol::cr::ExportTable();
    ol_cr_register_stash(g_exports->get(), b.get());
}

template <typename Fn>
Fn* exp(uint32_t ord) {
    return g_exports->find_by_ordinal<Fn>(ord);
}

size_t count_logs(const char* level, const char* needle) {
    size_t n = 0;
    for (const Logged& l : M.logs)
        if (l.level == level && l.text.find(needle) != std::string::npos) ++n;
    return n;
}

using LoadDefFn = intptr_t(void*, void*, const char*, void*, uint64_t, void*, int32_t, uint64_t, bool, uint64_t);

intptr_t load_def(void* unit, const char* path) {
    return g_exports->find_by_ordinal<LoadDefFn>(143)(nullptr, nullptr, path, nullptr, 0, unit, 0, 0, false, 0);
}
using CreateFn = void*(void*, void*, uint32_t);
using SelectFn = intptr_t(void*, void*);
using TranslateFn = void(void*, void*, void*, bool);
using ReleaseFn = void(void*, void*, int32_t, bool);
using BuildFn = void*(void*, void*);
using StepFn = void(void*, bool, bool);
using Fwd142Fn = intptr_t(intptr_t, intptr_t, intptr_t);

/* ── add_shared_tabs ─────────────────────────────────────────────────── */

void v200_setting_unbound() {
    setup({"core.settings.add_shared_tabs"});
    M.launch.extra_tabs = 7;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 7);
    CR_CHECK_EQ(count_logs("ERROR", "core.settings.add_shared_tabs is unbound"), size_t{1});
}

void v201_zero_overrides_command_line() {
    setup();
    M.launch.extra_tabs = 7;
    M.setting = 0;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 0);
    CR_CHECK(M.logs.empty());
}

void v202_max_accepted_with_warning() {
    setup();
    M.setting = 995;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 995);
    CR_CHECK_EQ(count_logs("WARN", "add_shared_tabs = 995"), size_t{1});
    CR_CHECK_EQ(count_logs("ERROR", ""), size_t{0});
}

void v203_warning_threshold() {
    setup();
    M.setting = 500;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 500);
    CR_CHECK_EQ(count_logs("WARN", ""), size_t{0});
    M.setting = 501;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 501);
    CR_CHECK_EQ(count_logs("WARN", "add_shared_tabs = 501"), size_t{1});
}

void v204_above_range_keeps_previous() {
    setup();
    M.setting = 2;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    M.setting = 996;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 2);
    CR_CHECK_EQ(count_logs("ERROR", "add_shared_tabs must be an integer from 0 to 995; keeping 2"), size_t{1});
}

void v205_negative_keeps_previous() {
    setup();
    M.setting = 3;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    M.setting = -1;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(M.launch.extra_tabs, 3);
    CR_CHECK_EQ(count_logs("ERROR", "must be an integer from 0 to 995"), size_t{1});
}

void v206_reload_applies_live() {
    setup();
    M.setting = 2;
    ol::cr::stash::apply_shared_tabs(nullptr);
    CR_CHECK_EQ(M.launch.extra_tabs, 2);
    M.setting = 4;
    ol::cr::stash::apply_shared_tabs(nullptr);
    CR_CHECK_EQ(M.launch.extra_tabs, 4);
    CR_CHECK(M.logs.empty());
}

void v207_logs_once_per_change() {
    setup();
    M.setting = 700;
    for (int i = 0; i < 3; ++i) ol::cr::stash::apply_shared_tabs(&M.launch);
    M.setting = 1000;
    for (int i = 0; i < 3; ++i) ol::cr::stash::apply_shared_tabs(&M.launch);
    CR_CHECK_EQ(count_logs("WARN", ""), size_t{1});
    CR_CHECK_EQ(count_logs("ERROR", ""), size_t{1});
    CR_CHECK_EQ(M.launch.extra_tabs, 700);
}

void v208_field_unbound() {
    setup({"game.field.launch_params.extra_shared_tabs"});
    M.launch.extra_tabs = 9;
    M.setting = 3;
    ol::cr::stash::apply_shared_tabs(&M.launch);
    ol::cr::stash::apply_shared_tabs(nullptr);
    CR_CHECK_EQ(M.launch.extra_tabs, 9);
    CR_CHECK_EQ(count_logs("ERROR", "game.field.launch_params.extra_shared_tabs is unbound"), size_t{1});
}

/* ── 143 ─────────────────────────────────────────────────────────────── */

void v210_143_tab_body_gets_placeholder() {
    setup();
    FUnit body{static_cast<int32_t>(kPlayer), 41};
    M.in_state.insert(&body);
    const char* game_path = "data/hd/character/player.json";
    int ctx = 0, other = 0;
    intptr_t r = exp<LoadDefFn>(143)(&ctx, &other, game_path, &body, 4, &body, 7, 8, true, 10);
    CR_CHECK_EQ(r, M.ret);
    CR_CHECK(M.last_a == &ctx);
    CR_CHECK(M.last_b == &other);
    CR_CHECK(M.last_path && std::strcmp(M.last_path, kPlaceholder) == 0);
    CR_CHECK(M.last_c == reinterpret_cast<intptr_t>(&body));
    CR_CHECK_EQ(M.last_d, 4);
    CR_CHECK(M.last_e == reinterpret_cast<intptr_t>(&body));
    CR_CHECK_EQ(M.last_f, 7);
    CR_CHECK_EQ(M.last_g, 8);
    CR_CHECK(M.last_flag);
    CR_CHECK_EQ(M.last_h, 10);
    CR_CHECK(ol::cr::stash::is_tab_body(41));
}

void v211_143_other_unit_unchanged() {
    setup();
    FUnit hero{static_cast<int32_t>(kPlayer), 5};
    const char* game_path = "data/hd/character/player.json";
    load_def(&hero, game_path);
    CR_CHECK(M.last_path == game_path);
    CR_CHECK(!ol::cr::stash::is_tab_body(5));
}

void v212_143_placeholder_unavailable() {
    setup({"core.paths.stash_placeholder_definition"});
    FUnit body{static_cast<int32_t>(kPlayer), 42};
    M.in_state.insert(&body);
    const char* game_path = "data/hd/character/player.json";
    load_def(&body, game_path);
    load_def(&body, game_path);
    CR_CHECK(M.last_path == game_path);
    CR_CHECK_EQ(M.orig_calls, 2);
    CR_CHECK(ol::cr::stash::is_tab_body(42));
    CR_CHECK_EQ(count_logs("ERROR", "placeholder definition cannot be served"), size_t{1});
}

void v213_143_original_unbound() {
    setup({"game.slot.load_unit_definition"});
    FUnit body{static_cast<int32_t>(kPlayer), 43};
    CR_CHECK_EQ(load_def(&body, "x"), 0);
    CR_CHECK_EQ(count_logs("ERROR", "game.slot.load_unit_definition is unbound"), size_t{1});
}

/* ── 136 ─────────────────────────────────────────────────────────────── */

void v215_136_known_body() {
    setup();
    ol::cr::stash::note_tab_body(60);
    Model c{"data/hd/character/model/body.model"};
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 60) == nullptr);
    CR_CHECK_EQ(M.orig_calls, 0);
}

void v216_136_client_unit_in_state() {
    setup();
    FUnit body{static_cast<int32_t>(kPlayer), 61};
    M.units[61] = &body;
    M.in_state.insert(&body);
    Model c{"data/hd/character/model/body.model"};
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 61) == nullptr);
    CR_CHECK_EQ(M.orig_calls, 0);
    CR_CHECK(ol::cr::stash::is_tab_body(61));
}

void v217_136_dummy_torso() {
    setup();
    Model c{"Data\\HD\\Objects\\Dummy\\Ambient_Sound\\Model\\TORSO.model"};
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 7) == nullptr);
    CR_CHECK_EQ(M.orig_calls, 0);
}

void v218_136_own_placeholder() {
    setup();
    Model c{"DATA\\openloader\\stash\\openloader_stash_tab_body.json"};
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 7) == nullptr);
    CR_CHECK_EQ(M.orig_calls, 0);
}

void v219_136_forward_with_devlog() {
    setup();
    int ctx = 0;
    Model c{"data/hd/character/model/body.model"};
    CR_CHECK(exp<CreateFn>(136)(&ctx, &c.ref, 8) == reinterpret_cast<void*>(M.ret));
    CR_CHECK(M.last_a == &ctx);
    CR_CHECK(M.last_b == &c.ref);
    CR_CHECK_EQ(M.last_c, 8);
    CR_CHECK(M.logs.empty());
    M.devlog_models = true;
    exp<CreateFn>(136)(&ctx, &c.ref, 8);
    CR_CHECK_EQ(count_logs("INFO", "[MODEL] create begin entity=8"), size_t{1});
    CR_CHECK_EQ(count_logs("INFO", "[MODEL] create end entity=8"), size_t{1});
    CR_CHECK_EQ(M.orig_calls, 2);
}

void v220_136_skip_logs() {
    setup();
    M.devlog_models = true;
    ol::cr::stash::note_tab_body(62);
    Model c{"data/hd/character/model/body.model"};
    exp<CreateFn>(136)(nullptr, &c.ref, 62);
    Model t{"objects/dummy/ambient_sound/model/torso.model"};
    exp<CreateFn>(136)(nullptr, &t.ref, 9);
    CR_CHECK_EQ(count_logs("INFO", "[MODEL] create skipped hidden shared stash proxy entity=62"), size_t{1});
    CR_CHECK_EQ(count_logs("INFO", "[MODEL] create skipped shared stash proxy placeholder entity=9"), size_t{1});
    CR_CHECK_EQ(M.orig_calls, 0);
}

/* ── 139 ─────────────────────────────────────────────────────────────── */

struct ItemWorld {
    FUnit tab_a{static_cast<int32_t>(kPlayer), 100};
    FUnit tab_b{static_cast<int32_t>(kPlayer), 101};
    FUnit hero{static_cast<int32_t>(kPlayer), 1};
    FInv inv_a, inv_b, inv_hero;
    FItemData data;
    int handle_obj = 0;
    FUnit item{static_cast<int32_t>(kItem), 500, 0};
    FRecord rec;
    uint8_t out[16];

    ItemWorld() {
        M.in_state.insert(&tab_a);
        M.in_state.insert(&tab_b);
        inv_a.owner = &tab_a;
        inv_b.owner = &tab_b;
        inv_hero.owner = &hero;
        item.data = &data;
        item.ikey = &handle_obj;
        reset(&inv_a, 0);
    }
    void reset(FInv* inv, uint8_t page) {
        data.inv = inv;
        data.page = page;
        rec.unit = &item;
        std::memset(out, 0xAB, sizeof(out));
    }
    bool translate() {
        const int before = M.orig_calls;
        exp<TranslateFn>(139)(nullptr, out, &rec, true);
        return M.orig_calls == before;
    }
};

bool zeroed(const uint8_t* p) {
    for (int i = 0; i < 16; ++i)
        if (p[i]) return false;
    return true;
}

void v222_139_none_item_in_tab_hidden() {
    setup();
    ItemWorld w;
    CR_CHECK(w.translate());
    CR_CHECK(ol::cr::stash::is_detached(&w.handle_obj));
    CR_CHECK(zeroed(w.out));
    CR_CHECK(w.rec.unit == nullptr);
}

void v223_139_none_page4_hidden() {
    setup();
    ItemWorld w;
    w.reset(&w.inv_hero, 4);
    CR_CHECK(w.translate());
}

void v224_139_visible_item_reattached() {
    setup();
    ItemWorld w;
    w.reset(&w.inv_hero, 0);
    ol::cr::stash::detach_entity(&w.handle_obj);
    CR_CHECK(!w.translate());
    CR_CHECK(!ol::cr::stash::is_detached(&w.handle_obj));
    CR_CHECK(w.rec.unit == &w.item);
    CR_CHECK(M.last_b == w.out);
    CR_CHECK_EQ(M.last_c, reinterpret_cast<intptr_t>(&w.rec));
}

void v225_139_unresolved() {
    setup();
    ItemWorld w;
    exp<SelectFn>(138)(nullptr, nullptr);
    w.reset(&w.inv_hero, 4);
    CR_CHECK(!w.translate());
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
}

void v226_139_body_shown() {
    setup();
    ItemWorld w;
    FTabNode node_a{0, w.tab_a.id, 1};
    FPanel panel;
    panel.tabs = {&node_a};
    exp<SelectFn>(138)(&panel, &w.hero);
    w.reset(&w.inv_a, 0);
    CR_CHECK(!w.translate());
    w.reset(&w.inv_b, 0);
    CR_CHECK(w.translate());
    w.reset(&w.inv_hero, 4);
    CR_CHECK(!w.translate());
}

void v227_139_non_stored_mode() {
    setup();
    ItemWorld w;
    w.item.mode = 1;
    CR_CHECK(!w.translate());
}

void v228_139_tab_body_record() {
    setup();
    ItemWorld w;
    w.rec.unit = &w.tab_b;
    CR_CHECK(!w.translate());
    CR_CHECK(ol::cr::stash::is_tab_body(101));
}

/* ── 140 ─────────────────────────────────────────────────────────────── */

void v230_140_detached_swallowed_once() {
    setup();
    int h = 0;
    ol::cr::stash::detach_entity(&h);
    exp<ReleaseFn>(140)(nullptr, &h, 1, true);
    CR_CHECK_EQ(M.orig_calls, 0);
    CR_CHECK(!ol::cr::stash::is_detached(&h));
    exp<ReleaseFn>(140)(nullptr, &h, 1, true);
    CR_CHECK_EQ(M.orig_calls, 1);
}

void v231_140_other_forwarded() {
    setup();
    int h = 0, ctx = 0;
    exp<ReleaseFn>(140)(&ctx, &h, 5, true);
    CR_CHECK(M.last_a == &ctx);
    CR_CHECK(M.last_b == &h);
    CR_CHECK_EQ(M.last_c, 5);
    CR_CHECK(M.last_flag);
    exp<ReleaseFn>(140)(&ctx, nullptr, 0, false);
    CR_CHECK_EQ(M.orig_calls, 2);
}

/* ── 141 ─────────────────────────────────────────────────────────────── */

void v232_141_empty_tabs_dropped() {
    setup();
    FUnit full{0, 11}, empty{0, 12}, rich{0, 13};
    FInv inv_full, inv_empty;
    int stored = 0;
    inv_full.first_item = &stored;
    M.units = {{11, &full}, {12, &empty}, {13, &rich}};
    M.inventories = {{&full, &inv_full}, {&empty, &inv_empty}};
    M.gold[&rich] = 5;
    FTabNode nodes[5] = {{0, 0, 1}, {0, 99, 2}, {0, 11, 3}, {0, 12, 4}, {0, 13, 5}};
    FTabNode* e[6] = {&nodes[0], nullptr, &nodes[1], &nodes[2], &nodes[3], &nodes[4]};
    FList list{e, 6, 6};
    int player_inv = 0;
    CR_CHECK(exp<BuildFn>(141)(&list, &player_inv) == &list);
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(M.last_b == &player_inv);
    CR_CHECK_EQ(list.count, uint64_t{2});
    CR_CHECK(e[0] == &nodes[2]);
    CR_CHECK_EQ(e[0]->unit_id, 11u);
    CR_CHECK_EQ(e[0]->tag, 3u);
    CR_CHECK(e[1] == &nodes[4]);
    CR_CHECK_EQ(e[1]->unit_id, 13u);
    CR_CHECK_EQ(e[1]->tag, 5u);
}

void v233_141_bad_inventory_magic() {
    setup();
    FUnit u{0, 21};
    FInv inv;
    int stored = 0;
    inv.first_item = &stored;
    inv.tag = 0x7;
    M.units[21] = &u;
    M.inventories[&u] = &inv;
    FTabNode n{0, 21, 0};
    FTabNode* e[1] = {&n};
    FList list{e, 1, 1};
    exp<BuildFn>(141)(&list, nullptr);
    CR_CHECK_EQ(list.count, uint64_t{0});
}

void v234_141_original_unbound() {
    setup({"game.slot.build_shared_tab_list"});
    FTabNode n0{0, 0, 0}, n1{0, 0, 0};
    FTabNode* e[2] = {&n0, &n1};
    FList list{e, 2, 2};
    CR_CHECK(exp<BuildFn>(141)(&list, nullptr) == &list);
    CR_CHECK_EQ(list.count, uint64_t{2});
}

void v282_141_small_entry_size_fail_closed() {
    setup({}, static_cast<intptr_t>(sizeof(void*) - 1));
    FTabNode n0{0, 0, 0}, n1{0, 0, 0};
    FTabNode* e[2] = {&n0, &n1};
    FList list{e, 2, 2};
    CR_CHECK(exp<BuildFn>(141)(&list, nullptr) == &list);
    CR_CHECK(exp<BuildFn>(141)(&list, nullptr) == &list);
    CR_CHECK_EQ(list.count, uint64_t{2});
    CR_CHECK_EQ(count_logs("ERROR", "game.const.shared_tab_entry_size is unbound"), size_t{1});
}

/* ── 142 ─────────────────────────────────────────────────────────────── */

void v235_142_forward() {
    setup();
    CR_CHECK_EQ(exp<Fwd142Fn>(142)(1, 2, 3), M.ret);
    CR_CHECK_EQ(M.last_c, 123);
    setup({"game.slot.shared_stash_142"});
    CR_CHECK_EQ(exp<Fwd142Fn>(142)(1, 2, 3), 0);
}

/* ── 138 ─────────────────────────────────────────────────────────────── */

void v236_138_select_body() {
    setup();
    ItemWorld w;
    FTabNode node_b{0, w.tab_b.id, 0};
    FPanel panel;
    panel.tabs = {&node_b};
    CR_CHECK_EQ(exp<SelectFn>(138)(&panel, &w.hero), M.ret);
    CR_CHECK(M.last_a == &panel);
    CR_CHECK(M.last_b == &w.hero);
    w.reset(&w.inv_b, 0);
    CR_CHECK(!w.translate());
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
}

void v237_138_unresolved() {
    setup();
    FPanel panel;
    panel.use_explicit_selected = true;
    panel.explicit_selected = nullptr;
    exp<SelectFn>(138)(&panel, nullptr);
    CR_CHECK_EQ(M.orig_calls, 1);
    ItemWorld w;
    w.reset(&w.inv_hero, 4);
    CR_CHECK(!w.translate());
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
}

void v283_138_non_shared_category_and_unbound() {
    setup();
    ItemWorld w;
    FTabNode node_a{0, w.tab_a.id, 0};
    FPanel panel;
    panel.category = 0;
    panel.tabs = {&node_a};
    exp<SelectFn>(138)(&panel, &w.hero);
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
    w.reset(&w.inv_hero, 4);
    CR_CHECK(!w.translate());

    for (const char* missing :
         {"game.fn.stash_panel_category", "game.fn.stash_panel_selected_tab", "game.field.shared_tab_entry.unit_id"}) {
        setup({missing});
        ItemWorld w2;
        FTabNode n{0, w2.tab_a.id, 0};
        FPanel p;
        p.category = 1;
        p.tabs = {&n};
        exp<SelectFn>(138)(&p, &w2.hero);
        exp<SelectFn>(138)(&p, &w2.hero);
        CR_CHECK_EQ(M.orig_calls, 2);
        CR_CHECK_EQ(count_logs("ERROR", (std::string(missing) + " is unbound").c_str()), size_t{1});
        w2.reset(&w2.inv_a, 0);
        CR_CHECK(w2.translate());
        w2.reset(&w2.inv_hero, 4);
        CR_CHECK(!w2.translate());
    }
}

/* ── 135 ─────────────────────────────────────────────────────────────── */

struct Tabs {
    FUnit local_player{static_cast<int32_t>(kPlayer), 1};
    FUnit bodies[12];
    FTabNode nodes[12];
    Tabs() {
        M.players_by_index[M.local_player_index] = &local_player;
        for (uint32_t i = 0; i < 12; ++i) {
            bodies[i].id = 300 + i;
            nodes[i].unit_id = 300 + i;
            M.units[300 + i] = &bodies[i];
        }
    }
    FPanel make_panel(bool prev_ladder = false) {
        FPanel p;
        p.category = 1;
        p.prev_ladder = prev_ladder;
        for (uint32_t i = 0; i < 12; ++i) p.tabs.push_back(&nodes[i]);
        return p;
    }
};

uint64_t step(FPanel* panel, bool direction, bool wrap) {
    exp<StepFn>(135)(panel, direction, wrap);
    return panel->prev_ladder ? panel->prev_ladder_tab_index : panel->active_tab_index;
}

void v238_135_no_panel_or_list() {
    setup();
    exp<StepFn>(135)(nullptr, true, false);
    FPanel empty_panel;
    exp<StepFn>(135)(&empty_panel, true, false);
    CR_CHECK_EQ(M.orig_calls, 0);
}

void v239_135_single_steps_stop_at_ends() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{0});
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{1});
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{2});
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{1});
    for (int i = 0; i < 20; ++i) step(&panel, true, false);
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{11});
}

void v240_135_ctrl_shift() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    M.keys[0x11] = 0x8000;
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{10});
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{11});
    M.keys.clear();
    M.keys[0x10] = 0x8000;
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{6});
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{1});
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{0});
}

void v241_135_wrap() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    M.keys[0x11] = 0x8000;
    CR_CHECK_EQ(step(&panel, false, true), uint64_t{11});
    CR_CHECK_EQ(step(&panel, true, true), uint64_t{0});
    CR_CHECK_EQ(step(&panel, true, true), uint64_t{1});
}

void v242_135_change_selects_tab() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{1});
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(M.last_a == &panel);
    CR_CHECK(M.last_b == &t.local_player);
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{0});
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{0});
    CR_CHECK_EQ(M.orig_calls, 2);
    ItemWorld w;
    FInv inv0, inv1;
    inv0.owner = &t.bodies[0];
    inv1.owner = &t.bodies[1];
    M.in_state.insert(&t.bodies[0]);
    M.in_state.insert(&t.bodies[1]);
    w.reset(&inv0, 0);
    CR_CHECK(!w.translate());
    w.reset(&inv1, 0);
    CR_CHECK(w.translate());
}

void v243_135_per_panel_index() {
    setup();
    Tabs t;
    FPanel p1 = t.make_panel(), p2 = t.make_panel();
    step(&p1, true, false);
    step(&p1, true, false);
    CR_CHECK_EQ(step(&p2, true, false), uint64_t{1});
    CR_CHECK_EQ(step(&p1, true, false), uint64_t{3});
}

void v284_135_prev_ladder_and_out_of_range() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel(true);
    panel.active_tab_index = 4;
    panel.prev_ladder_tab_index = 2;
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{3});
    CR_CHECK_EQ(panel.active_tab_index, uint64_t{4});
    CR_CHECK_EQ(panel.prev_ladder_tab_index, uint64_t{3});
    CR_CHECK(M.last_a == &panel);
    CR_CHECK(M.last_b == &t.local_player);
    panel.prev_ladder_tab_index = 99;
    CR_CHECK_EQ(step(&panel, false, false), uint64_t{10});
}

void v285_135_unbound_fail_closed() {
    for (const char* missing : {"game.fn.stash_panel_tab_count", "game.fn.stash_panel_prev_ladder",
                                "game.field.stash_panel.active_tab_index",
                                "game.field.stash_panel.prev_ladder_tab_index", "game.fn.client_local_player_index",
                                "game.fn.client_player_by_index", "game.slot.select_stash_panel_unit"}) {
        setup({missing});
        Tabs t;
        FPanel panel = t.make_panel();
        panel.active_tab_index = 2;
        panel.prev_ladder_tab_index = 3;
        exp<StepFn>(135)(&panel, true, false);
        exp<StepFn>(135)(&panel, true, false);
        CR_CHECK_EQ(panel.active_tab_index, uint64_t{2});
        CR_CHECK_EQ(panel.prev_ladder_tab_index, uint64_t{3});
        CR_CHECK_EQ(M.orig_calls, 0);
        CR_CHECK_EQ(count_logs("ERROR", (std::string(missing) + " is unbound").c_str()), size_t{1});
    }
}

/* ── Game creation and registration ──────────────────────────────────── */

void v245_game_creation_resets() {
    setup();
    ItemWorld w;
    FTabNode node_a{0, w.tab_a.id, 0};
    FPanel panel;
    panel.tabs = {&node_a};
    int h = 0;
    ol::cr::stash::note_tab_body(77);
    ol::cr::stash::detach_entity(&h);
    exp<SelectFn>(138)(&panel, &w.hero);
    ol::cr::stash::reset_tab_tracking();
    CR_CHECK(!ol::cr::stash::is_tab_body(77));
    CR_CHECK(!ol::cr::stash::is_detached(&h));
    w.reset(&w.inv_hero, 4);
    CR_CHECK(w.translate());
}

void v246_registers_eight() {
    setup();
    CR_CHECK_EQ(g_exports->count(), size_t{8});
    for (uint32_t ord : {135u, 136u, 138u, 139u, 140u, 141u, 142u, 143u})
        CR_CHECK(ol_cr_export_table_find_by_ordinal(g_exports->get(), ord) != nullptr);
    CR_CHECK(ol_cr_export_table_find_by_ordinal(g_exports->get(), 137) == nullptr);
}

/* ── Call-site arities ────────────────────────────────────────────────── */

void v247_136_no_entity() {
    setup();
    M.devlog_models = true;
    FUnit odd{static_cast<int32_t>(kPlayer), 0xFFFFF};
    M.units[0xFFFFF] = &odd;
    M.in_state.insert(&odd);
    ol::cr::stash::note_tab_body(0xFFFFF);
    int ctx = 0;
    Model c{"data/hd/objects/chest/model/chest.model"};
    CR_CHECK(exp<CreateFn>(136)(&ctx, &c.ref, 0xFFFFF) == reinterpret_cast<void*>(M.ret));
    CR_CHECK_EQ(M.orig_calls, 1);
    CR_CHECK(M.last_b == &c.ref);
    CR_CHECK_EQ(M.last_c, 0xFFFFF);
    CR_CHECK_EQ(count_logs("INFO", "asset=data/hd/objects/chest/model/chest.model"), size_t{2});
    CR_CHECK_EQ(count_logs("INFO", "skipped"), size_t{0});
}

void v248_143_ten_arguments() {
    setup();
    FUnit hero{static_cast<int32_t>(kPlayer), 6};
    const char* game_path = "data/hd/character/player.json";
    int ctx = 0, other = 0;
    CR_CHECK_EQ(exp<LoadDefFn>(143)(&ctx, &other, game_path, &other, 0x1122334455667788ull, &hero, -5,
                                    0x8877665544332211ull, true, 0xCAFEF00DCAFEF00Dull),
                M.ret);
    CR_CHECK(M.last_a == &ctx);
    CR_CHECK(M.last_b == &other);
    CR_CHECK(M.last_path == game_path);
    CR_CHECK(M.last_c == reinterpret_cast<intptr_t>(&other));
    CR_CHECK_EQ(static_cast<uint64_t>(M.last_d), 0x1122334455667788ull);
    CR_CHECK(M.last_e == reinterpret_cast<intptr_t>(&hero));
    CR_CHECK_EQ(M.last_f, -5);
    CR_CHECK_EQ(static_cast<uint64_t>(M.last_g), 0x8877665544332211ull);
    CR_CHECK(M.last_flag);
    CR_CHECK_EQ(static_cast<uint64_t>(M.last_h), 0xCAFEF00DCAFEF00Dull);
}

/* V281: 143 reads the unit from its sixth argument, not the first. */
void v281_143_unit_is_argument_six() {
    setup();
    FUnit body{static_cast<int32_t>(kPlayer), 64};
    FUnit hero{static_cast<int32_t>(kPlayer), 65};
    M.in_state.insert(&body);
    const char* game_path = "data/hd/character/player.json";
    exp<LoadDefFn>(143)(&body, &body, game_path, &body, 0, &hero, 0, 0, false, 0);
    CR_CHECK(M.last_path == game_path);
    CR_CHECK(!ol::cr::stash::is_tab_body(64));
    CR_CHECK(!ol::cr::stash::is_tab_body(65));
}

void v249_139_fourth_argument() {
    setup();
    ItemWorld w;
    w.reset(&w.inv_hero, 0);
    exp<TranslateFn>(139)(nullptr, w.out, &w.rec, true);
    CR_CHECK(M.last_flag);
    exp<TranslateFn>(139)(nullptr, w.out, &w.rec, false);
    CR_CHECK(!M.last_flag);
    CR_CHECK_EQ(M.orig_calls, 2);
}

/* V271: without the handle field 139 only forwards: nothing hidden, detached or tracked. */
void v271_139_without_instance_key() {
    setup({"game.field.unit.instance_key"});
    ItemWorld w;
    CR_CHECK(!w.translate());
    CR_CHECK(w.rec.unit == &w.item);
    CR_CHECK(!zeroed(w.out));
    CR_CHECK(!ol::cr::stash::is_detached(&w.handle_obj));
    w.rec.unit = &w.tab_a;
    CR_CHECK(!w.translate());
    CR_CHECK(!ol::cr::stash::is_tab_body(w.tab_a.id));
    CR_CHECK_EQ(count_logs("ERROR", "game.field.unit.instance_key is unbound"), size_t{1});
}

/* V272: 135 steps from the panel's active tab index. */
void v272_135_steps_from_selected_tab() {
    setup();
    Tabs t;
    FPanel p1 = t.make_panel(), p2 = t.make_panel();
    p1.active_tab_index = 5;
    CR_CHECK_EQ(step(&p1, true, false), uint64_t{6});
    p1.active_tab_index = 5;
    CR_CHECK_EQ(step(&p1, false, false), uint64_t{4});
    CR_CHECK_EQ(step(&p2, true, false), uint64_t{1});
}

/* V273: game creation preserves the panel's tab index. */
void v273_game_creation_keeps_tab_index() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    panel.active_tab_index = 5;
    ol::cr::stash::reset_tab_tracking();
    CR_CHECK_EQ(step(&panel, true, false), uint64_t{6});
}

/* V274: 140 swallows only handles detached since the last game creation. */
void v274_140_after_game_creation() {
    setup();
    ItemWorld w;
    CR_CHECK(w.translate());
    ol::cr::stash::reset_tab_tracking();
    const int before = M.orig_calls;
    exp<ReleaseFn>(140)(nullptr, &w.handle_obj, 1, true);
    CR_CHECK_EQ(M.orig_calls, before + 1);
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
    exp<ReleaseFn>(140)(nullptr, &w.handle_obj, 1, true);
    CR_CHECK_EQ(M.orig_calls, before + 1);
}

/* V275: a unit id is a tab body again only once a hook sees it in the state in the new game. */
void v275_tab_body_relearned_after_game_creation() {
    setup();
    FUnit body{static_cast<int32_t>(kPlayer), 63};
    M.in_state.insert(&body);
    Model c{"data/hd/character/model/body.model"};
    load_def(&body, "x");
    ol::cr::stash::reset_tab_tracking();
    int before = M.orig_calls;
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 63) != nullptr);
    CR_CHECK_EQ(M.orig_calls, before + 1);
    load_def(&body, "x");
    before = M.orig_calls;
    CR_CHECK(exp<CreateFn>(136)(nullptr, &c.ref, 63) == nullptr);
    CR_CHECK_EQ(M.orig_calls, before);
}

/* V276: after game creation, tab and page-4 items stay hidden until 135 or 138 runs. */
void v276_items_hidden_until_a_tab_is_shown() {
    setup();
    Tabs t;
    ItemWorld w;
    FPanel panel = t.make_panel();
    exp<SelectFn>(138)(&panel, &w.hero);
    ol::cr::stash::reset_tab_tracking();
    w.reset(&w.inv_a, 0);
    CR_CHECK(w.translate());
    w.reset(&w.inv_hero, 4);
    CR_CHECK(w.translate());
    step(&panel, true, false);
    w.reset(&w.inv_hero, 4);
    CR_CHECK(!w.translate());
}

/* Register images as the game leaves them: only the declared width of each argument is defined. */
constexpr uint64_t reg(uint32_t low, uint32_t width) {
    const uint64_t mask = (uint64_t{1} << width) - 1;
    return (0xDEADBEEFDEADBEEFull & ~mask) | low;
}

/* V278: 135 reads both flags from their low byte. */
void v278_135_byte_flags() {
    setup();
    Tabs t;
    FPanel panel = t.make_panel();
    auto raw = exp<void(void*, uint64_t, uint64_t)>(135);
    panel.active_tab_index = 5;
    raw(&panel, reg(0, 8), reg(0, 8));
    CR_CHECK_EQ(panel.active_tab_index, uint64_t{4});
    CR_CHECK(M.last_b == &t.local_player);
    M.keys[0x11] = 0x8000;
    raw(&panel, reg(1, 8), reg(0, 8));
    CR_CHECK_EQ(panel.active_tab_index, uint64_t{11});
    CR_CHECK(M.last_b == &t.local_player);
}

/* V279: 139 forwards its fourth argument as a byte flag. */
void v279_139_argument_widths() {
    setup();
    ItemWorld w;
    w.reset(&w.inv_hero, 0);
    int ctx = 0;
    auto raw = exp<void(void*, void*, void*, uint64_t)>(139);
    for (uint32_t flag : {1u, 0u}) {
        raw(&ctx, w.out, &w.rec, reg(flag, 8));
        CR_CHECK(M.last_a == &ctx);
        CR_CHECK(M.last_b == w.out);
        CR_CHECK_EQ(M.last_c, reinterpret_cast<intptr_t>(&w.rec));
        CR_CHECK_EQ(M.last_flag, flag != 0);
    }
}

/* V280: 140 forwards a 32-bit third argument and a byte fourth. */
void v280_140_argument_widths() {
    setup();
    int ctx = 0, h = 0;
    auto raw = exp<void(void*, void*, uint64_t, uint64_t)>(140);
    for (uint32_t flag : {1u, 0u}) {
        raw(&ctx, &h, reg(0x80000005u, 32), reg(flag, 8));
        CR_CHECK(M.last_a == &ctx);
        CR_CHECK(M.last_b == &h);
        CR_CHECK_EQ(static_cast<uint32_t>(M.last_c), 0x80000005u);
        CR_CHECK_EQ(M.last_flag, flag != 0);
    }
}

void v286_placeholder_json_has_unit_root_component() {
    std::ifstream in(OL_STASH_PLACEHOLDER_PATH);
    CR_CHECK(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string body = ss.str();
    CR_CHECK(body.find("\"UnitDefinition\"") != std::string::npos);
    const size_t first_root = body.find("\"UnitRootComponent\"");
    CR_CHECK(first_root != std::string::npos);
    CR_CHECK(body.find("\"UnitRootComponent\"", first_root + 1) == std::string::npos);
    CR_CHECK(body.find("\"state_machine_filename\": \"\"") != std::string::npos);
    CR_CHECK(body.find("\"models\": []") != std::string::npos);
}

void v287_135_invalid_local_player_index_noop() {
    for (int32_t bad_idx : {static_cast<int32_t>(~0u), -5, 8}) {
        setup();
        Tabs t;
        FPanel panel = t.make_panel();
        panel.active_tab_index = 2;

        ItemWorld w;
        FInv inv2, inv3;
        inv2.owner = &t.bodies[2];
        inv3.owner = &t.bodies[3];
        M.in_state.insert(&t.bodies[2]);
        M.in_state.insert(&t.bodies[3]);

        M.local_player_index = bad_idx;
        M.players_by_index[bad_idx] = &t.local_player;

        M.player_by_index_calls = 0;
        const int select_before_none = M.orig_calls;
        exp<StepFn>(135)(&panel, true, false);
        CR_CHECK_EQ(panel.active_tab_index, uint64_t{2});
        CR_CHECK_EQ(M.player_by_index_calls, 0);
        CR_CHECK_EQ(M.orig_calls, select_before_none);
        CR_CHECK(M.selected.empty());
        w.reset(&w.inv_hero, 4);
        CR_CHECK(w.translate());

        exp<SelectFn>(138)(&panel, &t.local_player);
        for (bool wrap : {false, true}) {
            M.player_by_index_calls = 0;
            const int select_before = M.orig_calls;
            exp<StepFn>(135)(&panel, true, wrap);
            CR_CHECK_EQ(panel.active_tab_index, uint64_t{2});
            CR_CHECK_EQ(M.player_by_index_calls, 0);
            CR_CHECK_EQ(M.orig_calls, select_before);
            w.reset(&inv2, 0);
            CR_CHECK(!w.translate());
            w.reset(&inv3, 0);
            CR_CHECK(w.translate());
        }
    }
}

void v288_135_null_local_player_noop() {
    for (bool wrap : {false, true}) {
        setup();
        Tabs t;
        FPanel panel = t.make_panel();
        panel.active_tab_index = 2;

        ItemWorld w;
        FInv inv2, inv3;
        inv2.owner = &t.bodies[2];
        inv3.owner = &t.bodies[3];
        M.in_state.insert(&t.bodies[2]);
        M.in_state.insert(&t.bodies[3]);

        M.local_player_index = 0;
        M.players_by_index.clear();
        M.players_by_index[0] = nullptr;

        M.player_by_index_calls = 0;
        const int select_before_none = M.orig_calls;
        exp<StepFn>(135)(&panel, true, wrap);
        CR_CHECK_EQ(panel.active_tab_index, uint64_t{2});
        CR_CHECK_EQ(M.player_by_index_calls, 1);
        CR_CHECK_EQ(M.orig_calls, select_before_none);
        CR_CHECK(M.selected.empty());
        w.reset(&w.inv_hero, 4);
        CR_CHECK(w.translate());

        exp<SelectFn>(138)(&panel, &t.local_player);
        M.player_by_index_calls = 0;
        const int select_before = M.orig_calls;
        exp<StepFn>(135)(&panel, true, wrap);
        CR_CHECK_EQ(panel.active_tab_index, uint64_t{2});
        CR_CHECK_EQ(M.player_by_index_calls, 1);
        CR_CHECK_EQ(M.orig_calls, select_before);
        w.reset(&inv2, 0);
        CR_CHECK(!w.translate());
        w.reset(&inv3, 0);
        CR_CHECK(w.translate());
    }
}

} // namespace

int main() {
    v200_setting_unbound();
    v201_zero_overrides_command_line();
    v202_max_accepted_with_warning();
    v203_warning_threshold();
    v204_above_range_keeps_previous();
    v205_negative_keeps_previous();
    v206_reload_applies_live();
    v207_logs_once_per_change();
    v208_field_unbound();
    v210_143_tab_body_gets_placeholder();
    v211_143_other_unit_unchanged();
    v212_143_placeholder_unavailable();
    v213_143_original_unbound();
    v215_136_known_body();
    v216_136_client_unit_in_state();
    v217_136_dummy_torso();
    v218_136_own_placeholder();
    v219_136_forward_with_devlog();
    v220_136_skip_logs();
    v222_139_none_item_in_tab_hidden();
    v223_139_none_page4_hidden();
    v224_139_visible_item_reattached();
    v225_139_unresolved();
    v226_139_body_shown();
    v227_139_non_stored_mode();
    v228_139_tab_body_record();
    v230_140_detached_swallowed_once();
    v231_140_other_forwarded();
    v232_141_empty_tabs_dropped();
    v233_141_bad_inventory_magic();
    v234_141_original_unbound();
    v282_141_small_entry_size_fail_closed();
    v235_142_forward();
    v236_138_select_body();
    v237_138_unresolved();
    v283_138_non_shared_category_and_unbound();
    v238_135_no_panel_or_list();
    v239_135_single_steps_stop_at_ends();
    v240_135_ctrl_shift();
    v241_135_wrap();
    v242_135_change_selects_tab();
    v243_135_per_panel_index();
    v284_135_prev_ladder_and_out_of_range();
    v285_135_unbound_fail_closed();
    v245_game_creation_resets();
    v246_registers_eight();
    v247_136_no_entity();
    v248_143_ten_arguments();
    v281_143_unit_is_argument_six();
    v249_139_fourth_argument();
    v271_139_without_instance_key();
    v272_135_steps_from_selected_tab();
    v273_game_creation_keeps_tab_index();
    v274_140_after_game_creation();
    v275_tab_body_relearned_after_game_creation();
    v276_items_hidden_until_a_tab_is_shown();
    v278_135_byte_flags();
    v279_139_argument_widths();
    v280_140_argument_widths();
    v286_placeholder_json_has_unit_root_component();
    v287_135_invalid_local_player_index_noop();
    v288_135_null_local_player_noop();
    delete g_exports;
    std::printf("stash: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
