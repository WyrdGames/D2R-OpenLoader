/*
 * test_ui.cpp — 65 synthetic test vectors for Group 11 (UI) compat exports.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "cr_harness.hpp"
#include "ui_exports.h"
#include "ui_internal.hpp"

#include "openloader/compat/d2rcore_record.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>
#include <string>
#include <vector>

using namespace ol_cr_ui;

/* ── Mock objects ────────────────────────────────────────────────────── */

// Inline slot with synthetic offsets; the non-zero tail catches a size read wider than 32 bits.
struct MockFontSlot {
    void *bytes;
    uint32_t sz;
    uint32_t tail = 0xA5A5A5A5u;
    void *pad;
    void *face;
};

struct MockFTSize {
    int32_t ascender;
    int32_t descender;
    int32_t height;
    int32_t max_advance;
};

struct MockFTFace {
    void *size_ptr;
};

struct MockTextSystem {
    void *font_map;
};

struct MockWidget {
    int32_t active;
    int32_t visible;
    const char *name;
    void *parent;
    void **children;
    int32_t children_count;
};

struct MockTypeNode {
    const char *name;
    void *next;
};

struct MockDebugPanelHost {
    int32_t desecrated_zones_open;
};

/* ── Mock state ──────────────────────────────────────────────────────── */

struct MockState {
    bool mod_disabled_debug = false;
    bool font_logging_on = false;
    bool startup_in_progress = false;
    int reload_phase = 0;
    bool load_screen_hold = false;
    bool launch_warning_pending = false;
    bool ui_pump_requested = false;
    bool herald_valid = false;
    HeraldSnapshot herald_snap{};

    std::vector<std::string> log_info_lines;
    std::vector<std::string> log_warn_lines;
    std::vector<std::string> log_error_lines;
    std::vector<std::string> imgui_texts;
    std::vector<std::string> imgui_buttons;
    std::vector<std::string> console_cmds;
    std::vector<void *> released_textures;
    std::vector<void *> updated_widgets;
    std::vector<void *> drawn_widgets;

    int orig_calls = 0;
    int overlay_render_calls = 0;
    int ui_pump_calls = 0;
    int set_ui_thread_calls = 0;
    int drain_calls = 0;
    int lifecycle_calls = 0;
    int notify_calls = 0;
    bool hold_cleared = false;
    int imgui_begin_result = 1;
    int button_press_idx = -1;
    int buttons_seen = 0;
    bool collapsing_open = false;

    int ft_new_face_err = 0;
    void *ft_new_face_out = nullptr;
    uint32_t ft_char_index_result = 0;

    void *orig_tex_write = nullptr;
    uint64_t orig_tex_ret = 0;
    void *orig_tex_a1 = nullptr;
    void *orig_tex_a3 = nullptr;
    void *orig_tex_a4 = nullptr;
    uint32_t orig_tex_count = 0;
    uint32_t orig_tex_state = 0;
    uint8_t orig_tex_flag = 0;

    bool resource_read_ok = false;
    const uint8_t *resource_bytes = nullptr;
    size_t resource_size = 0;

    AssetResolveResult asset_result{};

    void *orig_font_return = nullptr;
    void *atlas_add_font_return = nullptr;
    bool add_font_called = false;
    OlImFontConfig last_font_config{};

    void *find_child_result = nullptr;
    void *create_child_result = nullptr;
    float screen_rect[4] = {};

    std::vector<std::string> resource_names;
    std::string mod_settings_path;
    std::string mod_data_dir;

    MockFontSlot font_slots[11] = {};
    const char *font_paths[11] = {};

    MockTextSystem text_sys{};
    uint32_t resolved_face = 0;

    MockFTFace ft_face_obj{};
    MockFTSize ft_size_obj{};

    void *invalid_tex_a = nullptr;
    void *invalid_tex_b = nullptr;
    int32_t debug_disabled = 0;
    int32_t overlay_room_bounds = 0;
    uint8_t overlay_collision = 0;
    int32_t overlay_logical_rooms = 0;
    int32_t overlay_env_details = 0;
    int32_t overlay_pathing = 0;
    void *ft_library = nullptr;
    void *panel_manager = nullptr;

    void reset() {
        *this = MockState{};
    }
};

static MockState g_m;

/* ── Mock functions ──────────────────────────────────────────────────── */

static void m_log_info(const char *t) { g_m.log_info_lines.emplace_back(t); }
static void m_log_warn(const char *t) { g_m.log_warn_lines.emplace_back(t); }
static void m_log_error(const char *t) { g_m.log_error_lines.emplace_back(t); }
static bool m_font_logging() { return g_m.font_logging_on; }
static bool m_mod_disabled_debug() { return g_m.mod_disabled_debug; }
static bool m_startup_in_progress() { return g_m.startup_in_progress; }
static void m_startup_announce(const char *) {}
static void m_startup_step_done(const char *) {}
static int m_reload_phase() { return g_m.reload_phase; }
static bool m_load_screen_hold() { return g_m.load_screen_hold; }
static void m_clear_load_screen_hold() { g_m.hold_cleared = true; }
static bool m_launch_warning_pending() { return g_m.launch_warning_pending; }
static void m_ui_pump() { g_m.ui_pump_calls++; }
static bool m_ui_pump_requested() { return g_m.ui_pump_requested; }
static void m_set_ui_thread(uint32_t) { g_m.set_ui_thread_calls++; }
static void m_drain_ui_queue() { g_m.drain_calls++; }
static void m_lifecycle_ui_frame() { g_m.lifecycle_calls++; }
static void m_notify_ui_frame() { g_m.notify_calls++; }
static void m_overlay_render() { g_m.overlay_render_calls++; }

static bool m_herald_copy(void *out) {
    std::memcpy(out, &g_m.herald_snap, sizeof(HeraldSnapshot));
    return g_m.herald_valid;
}

static bool m_resource_read(const char *, ResourceReadResult *out) {
    if (!g_m.resource_read_ok) return false;
    out->bytes = g_m.resource_bytes;
    out->size = g_m.resource_size;
    return true;
}

static size_t m_resource_list(const char *prefix, const char **names,
                              size_t max_n) {
    size_t count = 0;
    for (auto &n : g_m.resource_names) {
        if (n.rfind(prefix, 0) == 0 && count < max_n) {
            names[count++] = n.c_str();
        }
    }
    return count;
}

static void m_asset_resolve(const char *, AssetResolveResult *out) {
    *out = g_m.asset_result;
}

static bool m_asset_from_mod(const char *) { return false; }
static const char *m_mod_data_dir() { return g_m.mod_data_dir.c_str(); }
static const char *m_mod_settings_file() {
    return g_m.mod_settings_path.c_str();
}

static void m_orig_void() { g_m.orig_calls++; }
static void m_orig_host(void *) { g_m.orig_calls++; }
static void m_orig_pm(void *) { g_m.orig_calls++; }

static uint64_t m_orig_tex4(void *, void **out, void *, void *) {
    if (out && g_m.orig_tex_write) *out = g_m.orig_tex_write;
    g_m.orig_calls++;
    return g_m.orig_tex_ret;
}

static uint64_t m_orig_tex7(void *a1, void **out, void *a3, void *a4,
                            uint32_t count, uint8_t state, uint8_t flag) {
    g_m.orig_tex_a1 = a1;
    g_m.orig_tex_a3 = a3;
    g_m.orig_tex_a4 = a4;
    if (out && g_m.orig_tex_write) *out = g_m.orig_tex_write;
    g_m.orig_tex_count = count;
    g_m.orig_tex_state = state;
    g_m.orig_tex_flag = flag;
    g_m.orig_calls++;
    return g_m.orig_tex_ret;
}

static uint64_t m_orig_vfx(uint8_t **owner, void *, void *, void *,
                            uint32_t off, uint32_t) {
    if (owner && *owner && g_m.orig_tex_write)
        std::memcpy(*owner + off, &g_m.orig_tex_write, sizeof(void *));
    g_m.orig_calls++;
    return g_m.orig_tex_ret;
}

static void *m_orig_add_font(void *, void *, void *, void *, void *,
                              void *) {
    g_m.orig_calls++;
    return g_m.orig_font_return;
}

static void m_texture_release(void *t) { g_m.released_textures.push_back(t); }

static void *m_game_alloc(size_t sz) { return std::malloc(sz); }
static void m_game_free(void *p) { std::free(p); }

static int m_ft_new_memory_face(void *, const void *, long, long,
                                void **out) {
    if (out) *out = g_m.ft_new_face_out;
    return g_m.ft_new_face_err;
}

static void m_ft_done_face(void *) {}

static int m_ft_set_pixel_sizes(void *, uint32_t, uint32_t) { return 0; }

static uint32_t m_ft_get_char_index(void *, uint32_t) {
    return g_m.ft_char_index_result;
}

static void *m_text_system() { return &g_m.text_sys; }
static int32_t m_current_language() { return 0; }

static uint32_t m_font_map_resolve(void *, int64_t, int32_t) {
    return g_m.resolved_face;
}

static bool m_reflection_enum_add(const char *, const char *, int32_t) {
    return true;
}

static void *m_imgui_atlas_add_font(void *, void *cfg) {
    g_m.add_font_called = true;
    if (cfg)
        std::memcpy(&g_m.last_font_config, cfg, sizeof(OlImFontConfig));
    return g_m.atlas_add_font_return;
}

static bool m_imgui_begin(const char *, int32_t *open, int) {
    (void)open;
    return g_m.imgui_begin_result != 0;
}

static void m_imgui_end() {}

static void m_imgui_text(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_m.imgui_texts.emplace_back(buf);
}

static bool m_imgui_button(const char *label) {
    g_m.imgui_buttons.emplace_back(label);
    bool pressed = (g_m.buttons_seen == g_m.button_press_idx);
    g_m.buttons_seen++;
    return pressed;
}

static void m_imgui_same_line(float, float) {}
static void m_imgui_separator() {}

static bool m_imgui_collapsing_header(const char *, int) {
    return g_m.collapsing_open;
}

static void m_console_execute(const char *cmd) {
    g_m.console_cmds.emplace_back(cmd);
}

static void m_widget_update(void *w) { g_m.updated_widgets.push_back(w); }
static void m_widget_draw(void *w) { g_m.drawn_widgets.push_back(w); }

static void *m_widget_type_chain(void *) { return nullptr; }
static void *m_panel_find_child(void *, const char *) {
    return g_m.find_child_result;
}
static void *m_panel_create_child(void *, const char *) {
    return g_m.create_child_result;
}
static void m_panel_screen_rect(void *, float *r) {
    std::memcpy(r, g_m.screen_rect, sizeof(float) * 4);
}
static void m_draw_filled_rect(float, float, float, float, const float *,
                                int) {}
static void *m_file_open(const char *) { return nullptr; }
static uint64_t m_file_size(void *) { return 0; }
static bool m_file_read(void *, void *, size_t, size_t *) { return false; }
static void m_file_close(void *) {}

/* ── Helpers for checking log messages ───────────────────────────────── */

static bool has_line(const std::vector<std::string> &lines,
                     const char *substr) {
    for (const auto &l : lines)
        if (l.find(substr) != std::string::npos) return true;
    return false;
}

/* ── Setup ───────────────────────────────────────────────────────────── */

static ol::cr::Bindings g_bindings;
static ol::cr::ExportTable g_exports;
static bool g_setup_done = false;

static void setup_once() {
    if (g_setup_done) return;
    g_setup_done = true;

#define SF(name, fn) \
    g_bindings.set_fn(name, reinterpret_cast<void (*)(void)>(fn))

    SF("core.log.info", &m_log_info);
    SF("core.log.warn", &m_log_warn);
    SF("core.log.error", &m_log_error);
    SF("core.settings.font_logging", &m_font_logging);
    SF("core.debug.mod_disabled_debug", &m_mod_disabled_debug);
    SF("core.startup.in_progress", &m_startup_in_progress);
    SF("core.startup.announce", &m_startup_announce);
    SF("core.startup.step_done", &m_startup_step_done);
    SF("core.reload.phase", &m_reload_phase);
    SF("core.reload.load_screen_hold", &m_load_screen_hold);
    SF("core.reload.clear_load_screen_hold", &m_clear_load_screen_hold);
    SF("core.frontend.launch_warning_pending", &m_launch_warning_pending);
    SF("core.net.ui_pump", &m_ui_pump);
    SF("core.net.ui_pump_requested", &m_ui_pump_requested);
    SF("core.thread.set_ui_thread", &m_set_ui_thread);
    SF("core.thread.drain_ui_queue", &m_drain_ui_queue);
    SF("core.lifecycle.ui_frame", &m_lifecycle_ui_frame);
    SF("core.notify.ui_frame", &m_notify_ui_frame);
    SF("core.overlay.render_plugin_frame", &m_overlay_render);
    SF("core.herald.copy_snapshot", &m_herald_copy);
    SF("core.resource.read", &m_resource_read);
    SF("core.resource.list", &m_resource_list);
    SF("core.assets.resolve", &m_asset_resolve);
    SF("core.assets.from_mod", &m_asset_from_mod);
    SF("core.paths.mod_data_dir", &m_mod_data_dir);
    SF("core.paths.mod_settings_file", &m_mod_settings_file);

    SF("game.fn.orig_ReloadTextRenderResourcesAndFonts", &m_orig_void);
    SF("game.fn.orig_DrawDesecratedZonesDebugPanel", &m_orig_host);
    SF("game.fn.orig_FindOrLoadTextureForNullSafeCaller", &m_orig_tex4);
    SF("game.fn.orig_FindOrLoadMeshTextureForNullSafeCaller", &m_orig_tex7);
    SF("game.fn.orig_LoadVfxTextureWithoutInvalidSlot", &m_orig_vfx);
    SF("game.fn.orig_LoadPopcornTextureWithoutInvalidOutput", &m_orig_tex4);
    SF("game.fn.orig_AddDefaultImGuiFontWithUnicode", &m_orig_add_font);
    SF("game.fn.orig_DrawPanelManagerWithReloadScreen", &m_orig_pm);
    SF("game.fn.orig_FinalizeImGuiFrameWithPluginOverlays", &m_orig_void);

    SF("game.fn.imgui_atlas_add_font", &m_imgui_atlas_add_font);
    SF("game.fn.imgui_begin", &m_imgui_begin);
    SF("game.fn.imgui_end", &m_imgui_end);
    SF("game.fn.imgui_text", &m_imgui_text);
    SF("game.fn.imgui_button", &m_imgui_button);
    SF("game.fn.imgui_same_line", &m_imgui_same_line);
    SF("game.fn.imgui_separator", &m_imgui_separator);
    SF("game.fn.imgui_collapsing_header", &m_imgui_collapsing_header);

    SF("game.fn.ft_new_memory_face", &m_ft_new_memory_face);
    SF("game.fn.ft_done_face", &m_ft_done_face);
    SF("game.fn.ft_set_pixel_sizes", &m_ft_set_pixel_sizes);
    SF("game.fn.ft_get_char_index", &m_ft_get_char_index);

    SF("game.fn.texture_release", &m_texture_release);
    SF("game.fn.game_alloc", &m_game_alloc);
    SF("game.fn.game_free", &m_game_free);
    SF("game.fn.console_execute", &m_console_execute);
    SF("game.fn.text_system", &m_text_system);
    SF("game.fn.current_language", &m_current_language);
    SF("game.fn.font_map_resolve_face", &m_font_map_resolve);
    SF("game.fn.reflection_enum_add_value", &m_reflection_enum_add);
    SF("game.fn.widget_update", &m_widget_update);
    SF("game.fn.widget_draw", &m_widget_draw);
    SF("game.fn.widget_type_chain", &m_widget_type_chain);
    SF("game.fn.panel_find_child", &m_panel_find_child);
    SF("game.fn.panel_create_child", &m_panel_create_child);
    SF("game.fn.panel_screen_rect", &m_panel_screen_rect);
    SF("game.fn.draw_filled_rect", &m_draw_filled_rect);
    SF("game.fn.file_open", &m_file_open);
    SF("game.fn.file_size", &m_file_size);
    SF("game.fn.file_read", &m_file_read);
    SF("game.fn.file_close", &m_file_close);

#undef SF

    g_bindings.set_var("game.var.debug_disabled", &g_m.debug_disabled);
    g_bindings.set_var("game.var.overlay_room_bounds",
                       &g_m.overlay_room_bounds);
    g_bindings.set_var("game.var.overlay_collision", &g_m.overlay_collision);
    g_bindings.set_var("game.var.overlay_logical_rooms",
                       &g_m.overlay_logical_rooms);
    g_bindings.set_var("game.var.overlay_environment_details",
                       &g_m.overlay_env_details);
    g_bindings.set_var("game.var.overlay_pathing_details",
                       &g_m.overlay_pathing);
    g_bindings.set_var("game.var.invalid_texture_primary",
                       &g_m.invalid_tex_a);
    g_bindings.set_var("game.var.invalid_texture_secondary",
                       &g_m.invalid_tex_b);
    g_bindings.set_var("game.var.ft_library", &g_m.ft_library);
    g_bindings.set_var("game.var.builtin_font_table", g_m.font_slots);
    g_bindings.set_const("game.const.font_slot_stride",
                         static_cast<intptr_t>(sizeof(MockFontSlot)));
    g_bindings.set_var("game.var.builtin_font_paths", g_m.font_paths);
    g_bindings.set_var("game.var.panel_manager", &g_m.panel_manager);

    g_bindings.set_field("game.field.font_slot.face",
                         static_cast<intptr_t>(offsetof(MockFontSlot, face)));
    g_bindings.set_field("game.field.font_slot.size",
                         static_cast<intptr_t>(offsetof(MockFontSlot, sz)));
    g_bindings.set_field(
        "game.field.text_system.font_map",
        static_cast<intptr_t>(offsetof(MockTextSystem, font_map)));
    g_bindings.set_field(
        "game.field.ft_face.size",
        static_cast<intptr_t>(offsetof(MockFTFace, size_ptr)));
    g_bindings.set_field(
        "game.field.ft_size.ascender",
        static_cast<intptr_t>(offsetof(MockFTSize, ascender)));
    g_bindings.set_field(
        "game.field.ft_size.descender",
        static_cast<intptr_t>(offsetof(MockFTSize, descender)));
    g_bindings.set_field("game.field.ft_size.height",
                         static_cast<intptr_t>(offsetof(MockFTSize, height)));
    g_bindings.set_field(
        "game.field.ft_size.max_advance",
        static_cast<intptr_t>(offsetof(MockFTSize, max_advance)));
    g_bindings.set_field("game.field.widget.active",
                         static_cast<intptr_t>(offsetof(MockWidget, active)));
    g_bindings.set_field("game.field.widget.visible",
                         static_cast<intptr_t>(offsetof(MockWidget, visible)));
    g_bindings.set_field("game.field.widget.name",
                         static_cast<intptr_t>(offsetof(MockWidget, name)));
    g_bindings.set_field("game.field.widget.parent",
                         static_cast<intptr_t>(offsetof(MockWidget, parent)));
    g_bindings.set_field(
        "game.field.widget.children",
        static_cast<intptr_t>(offsetof(MockWidget, children)));
    g_bindings.set_field(
        "game.field.widget.children_count",
        static_cast<intptr_t>(offsetof(MockWidget, children_count)));
    g_bindings.set_field(
        "game.field.debug_panel_host.desecrated_zones_open",
        static_cast<intptr_t>(
            offsetof(MockDebugPanelHost, desecrated_zones_open)));
    g_bindings.set_field(
        "game.field.type_node.name",
        static_cast<intptr_t>(offsetof(MockTypeNode, name)));
    g_bindings.set_field("game.field.type_node.next",
                         static_cast<intptr_t>(offsetof(MockTypeNode, next)));

    ol_cr_register_ui(g_exports.get(), g_bindings.get());
}

/* ── V1–V5: overlay toggles ─────────────────────────────────────────── */

static void test_V1() {
    g_m.reset();
    setup_once();
    g_m.mod_disabled_debug = true;
    auto fn = g_exports.find_by_ordinal<bool()>(1118);
    CR_CHECK_EQ(fn(), false);
}

static void test_V2() {
    g_m.reset();
    g_m.debug_disabled = 1;
    auto fn = g_exports.find_by_ordinal<bool()>(1118);
    CR_CHECK_EQ(fn(), false);

    g_m.debug_disabled = 0x100;
    g_m.overlay_room_bounds = 0;
    CR_CHECK_EQ(fn(), true);
}

static void test_V3() {
    g_m.reset();
    g_m.overlay_room_bounds = 0;
    auto fn = g_exports.find_by_ordinal<bool()>(1118);
    CR_CHECK_EQ(fn(), true);
    CR_CHECK_EQ(g_m.overlay_room_bounds, 1);
}

static void test_V4() {
    g_m.reset();
    g_m.overlay_logical_rooms = 7;
    auto fn = g_exports.find_by_ordinal<bool()>(1120);
    CR_CHECK_EQ(fn(), false);
    CR_CHECK_EQ(g_m.overlay_logical_rooms, 0);
}

static void test_overlay_toggle_width() {
    g_m.reset();
    struct Toggle {
        uint32_t ordinal;
        const char *var;
        int32_t *home;
    };
    for (const Toggle &t : {
             Toggle{1118, "game.var.overlay_room_bounds",
                    &g_m.overlay_room_bounds},
             Toggle{1120, "game.var.overlay_logical_rooms",
                    &g_m.overlay_logical_rooms},
             Toggle{1123, "game.var.overlay_environment_details",
                    &g_m.overlay_env_details},
             Toggle{1124, "game.var.overlay_pathing_details",
                    &g_m.overlay_pathing}}) {
        constexpr int32_t kJunk = 0x5A5A5A5A;
        int32_t words[3] = {kJunk, 0x100, kJunk};
        g_bindings.set_var(t.var, &words[1]);
        auto fn = g_exports.find_by_ordinal<bool()>(t.ordinal);
        CR_CHECK_EQ(fn(), false);
        CR_CHECK_EQ(words[1], 0);
        CR_CHECK_EQ(fn(), true);
        CR_CHECK_EQ(words[1], 1);
        CR_CHECK_EQ(words[0], kJunk);
        CR_CHECK_EQ(words[2], kJunk);
        g_bindings.set_var(t.var, t.home);
    }
}

static void test_V5() {
    g_m.reset();
    ol::cr::Bindings b2;
    ol::cr::ExportTable e2;
    // No overlay_pathing_details binding → absent
    b2.set_fn("core.debug.mod_disabled_debug",
              reinterpret_cast<void (*)(void)>(&m_mod_disabled_debug));
    b2.set_var("game.var.debug_disabled", &g_m.debug_disabled);
    ol_cr_register_ui(e2.get(), b2.get());
    auto fn = e2.find_by_ordinal<bool()>(1124);
    CR_CHECK_EQ(fn(), false);
    // Restore main bindings
    ol_cr_register_ui(g_exports.get(), g_bindings.get());
}

/* ── V6–V9: SetCollisionOverlayMode ─────────────────────────────────── */

static void test_V6() {
    g_m.reset();
    g_m.overlay_collision = 0;
    auto fn = g_exports.find_by_ordinal<uint8_t(uint8_t)>(1119);
    CR_CHECK_EQ(fn(5), uint8_t{5});
    CR_CHECK_EQ(g_m.overlay_collision, uint8_t{1});
}

static void test_V7() {
    g_m.reset();
    g_m.overlay_collision = 1;
    auto fn = g_exports.find_by_ordinal<uint8_t(uint8_t)>(1119);
    CR_CHECK_EQ(fn(1), uint8_t{0});
    CR_CHECK_EQ(g_m.overlay_collision, uint8_t{0});
}

static void test_V8() {
    g_m.reset();
    g_m.overlay_collision = 0;
    auto fn = g_exports.find_by_ordinal<uint8_t(uint8_t)>(1119);
    CR_CHECK_EQ(fn(0), uint8_t{0});
    CR_CHECK_EQ(g_m.overlay_collision, uint8_t{0});
}

static void test_V9() {
    g_m.reset();
    g_m.debug_disabled = 1;
    g_m.overlay_collision = 0;
    auto fn = g_exports.find_by_ordinal<uint8_t(uint8_t)>(1119);
    CR_CHECK_EQ(fn(1), uint8_t{0});
    CR_CHECK_EQ(g_m.overlay_collision, uint8_t{0});

    g_m.debug_disabled = 0x100;
    CR_CHECK_EQ(fn(1), uint8_t{1});
    CR_CHECK_EQ(g_m.overlay_collision, uint8_t{1});
}

/* ── V10–V17: texture loads ─────────────────────────────────────────── */

static void test_V10() {
    g_m.reset();
    int placeholder_a = 0xAA;
    g_m.invalid_tex_a = &placeholder_a;
    g_m.orig_tex_write = &placeholder_a;
    g_m.orig_tex_ret = 9;
    void *out_val = nullptr;
    auto fn =
        g_exports.find_by_ordinal<uint64_t(void *, void **, void *, void *)>(
            1136);
    uint64_t r = fn(nullptr, &out_val, nullptr, nullptr);
    CR_CHECK_EQ(r, uint64_t{9});
    CR_CHECK_EQ(out_val, nullptr);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{1});
    CR_CHECK_EQ(g_m.released_textures[0], static_cast<void *>(&placeholder_a));
}

static void test_V11() {
    g_m.reset();
    int pa = 0xAA, pb = 0xBB;
    g_m.invalid_tex_a = &pa;
    g_m.invalid_tex_b = &pb;
    g_m.orig_tex_write = &pb;
    void *out_val = nullptr;
    auto fn = g_exports.find_by_ordinal<uint64_t(
        void *, void **, void *, void *, uint32_t, uint64_t, uint8_t)>(1137);
    int cache = 0, array_name = 0, member_names = 0;
    /* The state is a byte: the upper bits of its stack slot are garbage. */
    fn(&cache, &out_val, &array_name, &member_names, 7, 0xDEADBEEFCAFEBA05ULL, 1);
    CR_CHECK_EQ(g_m.orig_tex_a1, static_cast<void *>(&cache));
    CR_CHECK_EQ(g_m.orig_tex_a3, static_cast<void *>(&array_name));
    CR_CHECK_EQ(g_m.orig_tex_a4, static_cast<void *>(&member_names));
    CR_CHECK_EQ(g_m.orig_tex_count, uint32_t{7});
    CR_CHECK_EQ(g_m.orig_tex_state, uint32_t{5});
    CR_CHECK_EQ(g_m.orig_tex_flag, uint8_t{1});
    CR_CHECK_EQ(out_val, nullptr);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{1});
    CR_CHECK_EQ(g_m.released_textures[0], static_cast<void *>(&pb));
}

static void test_V12() {
    g_m.reset();
    int pa = 0xAA, pb = 0xBB;
    int real_tex = 0xCC;
    g_m.invalid_tex_a = &pa;
    g_m.invalid_tex_b = &pb;
    g_m.orig_tex_write = &real_tex;
    void *out_val = nullptr;
    auto fn =
        g_exports.find_by_ordinal<uint64_t(void *, void **, void *, void *)>(
            1139);
    fn(nullptr, &out_val, nullptr, nullptr);
    CR_CHECK_EQ(out_val, static_cast<void *>(&real_tex));
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{0});
}

static void test_V13() {
    g_m.reset();
    g_m.orig_tex_ret = 42;
    auto fn =
        g_exports.find_by_ordinal<uint64_t(void *, void **, void *, void *)>(
            1139);
    uint64_t r = fn(nullptr, nullptr, nullptr, nullptr);
    CR_CHECK_EQ(r, uint64_t{42});
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{0});
}

static void test_V14() {
    g_m.reset();
    int pa = 0xAA;
    g_m.invalid_tex_a = &pa;
    uint8_t buf[32] = {};
    uint8_t *buf_ptr = buf;
    std::memcpy(buf + 16, &g_m.invalid_tex_a, sizeof(void *));
    auto fn =
        g_exports
            .find_by_ordinal<uint64_t(uint8_t **, void *, void *, void *,
                                      uint32_t, uint32_t)>(1138);
    g_m.orig_tex_write = &pa;
    fn(&buf_ptr, nullptr, nullptr, nullptr, 16, 0);
    void *slot_val = nullptr;
    std::memcpy(&slot_val, buf + 16, sizeof(void *));
    CR_CHECK_EQ(slot_val, nullptr);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{1});
}

static void test_V15() {
    g_m.reset();
    int pa = 0xAA;
    g_m.invalid_tex_a = &pa;
    uint8_t buf[32] = {};
    uint8_t *buf_ptr = buf;
    void *pa_ptr = &pa;
    std::memcpy(buf + 16, &pa_ptr, sizeof(void *));
    auto fn =
        g_exports
            .find_by_ordinal<uint64_t(uint8_t **, void *, void *, void *,
                                      uint32_t, uint32_t)>(1138);
    fn(&buf_ptr, nullptr, nullptr, nullptr, 1048577, 0);
    void *slot_val = nullptr;
    std::memcpy(&slot_val, buf + 16, sizeof(void *));
    CR_CHECK(slot_val != nullptr);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{0});
}

static void test_V16() {
    g_m.reset();
    uint8_t *null_ptr = nullptr;
    auto fn =
        g_exports
            .find_by_ordinal<uint64_t(uint8_t **, void *, void *, void *,
                                      uint32_t, uint32_t)>(1138);
    fn(&null_ptr, nullptr, nullptr, nullptr, 16, 0);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{0});
}

static void test_V17() {
    g_m.reset();
    int x = 0xFF;
    void *out_val = &x;
    auto fn = g_exports.find_by_ordinal<void(void *, void **)>(1140);
    fn(nullptr, &out_val);
    CR_CHECK_EQ(out_val, nullptr);
    CR_CHECK_EQ(g_m.released_textures.size(), size_t{0});
}

/* ── V18–V21: GetLoadedTextFontFace ─────────────────────────────────── */

static void test_V18() {
    g_m.reset();
    int fake_face = 0xF4;
    g_m.font_slots[4].face = &fake_face;
    auto fn = g_exports.find_by_ordinal<void *(uint32_t)>(1010);
    CR_CHECK_EQ(fn(4), static_cast<void *>(&fake_face));
}

static void test_V19() {
    g_m.reset();
    int f2 = 0xF2;
    g_m.font_slots[4].face = nullptr;
    g_m.font_slots[2].face = &f2;
    auto fn = g_exports.find_by_ordinal<void *(uint32_t)>(1010);
    CR_CHECK_EQ(fn(4), static_cast<void *>(&f2));
}

static void test_V20() {
    g_m.reset();
    int fc = 0xFC;
    {
        std::unique_lock wl(g_ui_font_registry.mtx);
        g_ui_font_registry.entries.clear();
        FontRegistryEntry e;
        e.name = "TestFont";
        e.index = 11;
        e.active = true;
        e.face = &fc;
        g_ui_font_registry.entries.push_back(std::move(e));
    }
    auto fn = g_exports.find_by_ordinal<void *(uint32_t)>(1010);
    CR_CHECK_EQ(fn(11), static_cast<void *>(&fc));
    std::unique_lock wl(g_ui_font_registry.mtx);
    g_ui_font_registry.entries.clear();
}

static void test_V21() {
    g_m.reset();
    int f0 = 0xF0;
    g_m.font_slots[2].face = nullptr;
    g_m.font_slots[0].face = &f0;
    {
        std::unique_lock wl(g_ui_font_registry.mtx);
        g_ui_font_registry.entries.clear();
    }
    auto fn = g_exports.find_by_ordinal<void *(uint32_t)>(1010);
    CR_CHECK_EQ(fn(12), static_cast<void *>(&f0));
}

/* ── V22–V24: HasGlyphOrClassicControlMarker ─────────────────────────── */

static void test_V22() {
    g_m.reset();
    g_m.text_sys.font_map = nullptr;
    g_m.font_slots[2].face = nullptr;
    g_m.font_slots[0].face = nullptr;
    auto fn =
        g_exports.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(
            1009);
    CR_CHECK_EQ(fn(0xE07E, 0, nullptr, nullptr), true);
}

static void test_V23() {
    g_m.reset();
    g_m.text_sys.font_map = nullptr;
    g_m.font_slots[2].face = nullptr;
    g_m.font_slots[0].face = nullptr;
    g_m.ft_char_index_result = 0;
    auto fn =
        g_exports.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(
            1009);
    CR_CHECK_EQ(fn(0x41, 0, nullptr, nullptr), false);
}

static void test_V24() {
    g_m.reset();
    int f2 = 0xF2;
    g_m.font_slots[2].face = &f2;
    g_m.text_sys.font_map = nullptr;
    g_m.ft_char_index_result = 1;
    auto fn =
        g_exports.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(
            1009);
    CR_CHECK_EQ(fn(0x41, 0, nullptr, nullptr), true);
}

/* ── V25–V27: GetHDTextFontMetrics ───────────────────────────────────── */

static void test_V25() {
    g_m.reset();
    auto fn = g_exports.find_by_ordinal<void(int64_t, int32_t, int32_t *,
                                             void *)>(1008);
    fn(0, 12, nullptr, nullptr);
}

static void test_V26() {
    g_m.reset();
    int32_t out[4] = {-1, -1, -1, -1};
    g_m.ft_size_obj = {1000, -300, 1280, 640};
    g_m.ft_face_obj.size_ptr = &g_m.ft_size_obj;
    int fake_face = 42;
    g_m.font_slots[2].face = &fake_face;
    g_m.text_sys.font_map = nullptr;

    // We need ft_set_pixel_sizes and ft_face.size to work through the face
    // face_for_key returns fallback (slot 2) since font_map is null
    // But ft_face.size field offset points into the face object.
    // The face is &fake_face (an int), so we need a proper MockFTFace
    MockFTFace mock_face;
    mock_face.size_ptr = &g_m.ft_size_obj;
    g_m.font_slots[2].face = &mock_face;

    auto fn = g_exports.find_by_ordinal<void(int64_t, int32_t, int32_t *,
                                             void *)>(1008);
    fn(0, 12, out, nullptr);
    CR_CHECK_EQ(out[0], 15);
    CR_CHECK_EQ(out[1], -5);
    CR_CHECK_EQ(out[2], 20);
    CR_CHECK_EQ(out[3], 10);
}

static void test_V27() {
    g_m.reset();
    int32_t out[4] = {-1, -1, -1, -1};
    g_m.text_sys.font_map = nullptr;
    g_m.font_slots[2].face = nullptr;
    g_m.font_slots[0].face = nullptr;
    auto fn = g_exports.find_by_ordinal<void(int64_t, int32_t, int32_t *,
                                             void *)>(1008);
    fn(0, 12, out, nullptr);
    CR_CHECK_EQ(out[0], 0);
    CR_CHECK_EQ(out[1], 0);
    CR_CHECK_EQ(out[2], 0);
    CR_CHECK_EQ(out[3], 0);
}

/* ── V28–V31: AddDefaultImGuiFontWithUnicode ─────────────────────────── */

static void test_V28() {
    g_m.reset();
    g_m.orig_font_return = nullptr;
    auto fn =
        g_exports
            .find_by_ordinal<void *(void *, void *, void *, void *, void *,
                                    void *)>(1144);
    void *r = fn(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    CR_CHECK_EQ(r, nullptr);
    CR_CHECK_EQ(g_m.resource_read_ok, false);
}

static void test_V29() {
    g_m.reset();
    int fake_font = 0xFF;
    g_m.orig_font_return = &fake_font;
    uint8_t font_data[100] = {};
    g_m.resource_read_ok = true;
    g_m.resource_bytes = font_data;
    g_m.resource_size = 100;
    int merged = 0x01;
    g_m.atlas_add_font_return = &merged;

    auto fn =
        g_exports
            .find_by_ordinal<void *(void *, void *, void *, void *, void *,
                                    void *)>(1144);
    void *r = fn(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    CR_CHECK_EQ(r, static_cast<void *>(&fake_font));
    CR_CHECK(g_m.add_font_called);
    CR_CHECK_EQ(g_m.last_font_config.MergeMode, true);
    CR_CHECK_EQ(g_m.last_font_config.SizePixels, 13.0f);
    CR_CHECK_EQ(g_m.last_font_config.DstFont,
                static_cast<void *>(&fake_font));
    CR_CHECK_EQ(g_m.last_font_config.FontDataOwnedByAtlas, false);
}

static void test_V30() {
    g_m.reset();
    int fake_font = 0xFF;
    g_m.orig_font_return = &fake_font;
    g_m.resource_read_ok = false;
    auto fn =
        g_exports
            .find_by_ordinal<void *(void *, void *, void *, void *, void *,
                                    void *)>(1144);
    void *r = fn(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    CR_CHECK_EQ(r, static_cast<void *>(&fake_font));
    CR_CHECK(has_line(g_m.log_error_lines, "could not be loaded"));
}

static void test_V31() {
    g_m.reset();
    int fake_font = 0xFF;
    g_m.orig_font_return = &fake_font;
    uint8_t font_data[100] = {};
    g_m.resource_read_ok = true;
    g_m.resource_bytes = font_data;
    g_m.resource_size = 100;
    g_m.atlas_add_font_return = nullptr;

    auto fn =
        g_exports
            .find_by_ordinal<void *(void *, void *, void *, void *, void *,
                                    void *)>(1144);
    void *r = fn(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    CR_CHECK_EQ(r, static_cast<void *>(&fake_font));
    CR_CHECK(has_line(g_m.log_error_lines, "could not be merged"));
}

/* ── V32–V38: AddCandidate ───────────────────────────────────────────── */

static void test_V32() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    ol_cr_ui_add_candidate(cs, "my-font", "my-font.ttf", "test");
    CR_CHECK_EQ(cs.size(), size_t{1});
    CR_CHECK(cs[0].name == "MyFont");
}

static void test_V33() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    ol_cr_ui_add_candidate(cs, "3d_title", "3d_title.otf", "test");
    CR_CHECK_EQ(cs.size(), size_t{1});
    CR_CHECK(cs[0].name == "Font3d_title");
}

static void test_V34() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    bool added = ol_cr_ui_add_candidate(cs, "Exocet", "Exocet.ttf", "test");
    CR_CHECK_EQ(added, false);
    CR_CHECK_EQ(cs.size(), size_t{0});
    CR_CHECK(has_line(g_m.log_warn_lines, "built-in"));
}

static void test_V35() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    bool added = ol_cr_ui_add_candidate(cs, "--", "--.ttf", "test");
    CR_CHECK_EQ(added, false);
    CR_CHECK_EQ(cs.size(), size_t{0});
    CR_CHECK(has_line(g_m.log_warn_lines, "enum name"));
}

static void test_V36() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    bool added = ol_cr_ui_add_candidate(cs, "foo", "foo.png", "test");
    CR_CHECK_EQ(added, false);
    CR_CHECK_EQ(cs.size(), size_t{0});
    CR_CHECK(has_line(g_m.log_warn_lines, "not a .ttf/.otf"));
}

static void test_V37() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    ol_cr_ui_add_candidate(cs, "My Font", "My Font.ttf", "test");
    ol_cr_ui_add_candidate(cs, "my_font", "my_font.ttf", "test");
    CR_CHECK_EQ(cs.size(), size_t{2});
    CR_CHECK(cs[0].name == "MyFont");
    CR_CHECK(cs[1].name == "My_font");
}

static void test_V38() {
    g_m.reset();
    std::vector<FontCandidate> cs;
    ol_cr_ui_add_candidate(cs, "MyFont", "MyFont.ttf", "test");
    bool added = ol_cr_ui_add_candidate(cs, "MyFont", "MyFont2.ttf", "test");
    CR_CHECK_EQ(added, false);
    CR_CHECK_EQ(cs.size(), size_t{1});
    CR_CHECK(has_line(g_m.log_warn_lines, "duplicate"));
}

static void clear_font_registry() {
    std::unique_lock wl(g_ui_font_registry.mtx);
    for (auto &e : g_ui_font_registry.entries) {
        if (e.bytes) {
            std::free(e.bytes);
            e.bytes = nullptr;
        }
    }
    g_ui_font_registry.entries.clear();
}

/* ── V39: RebuildFontRegistry (via 1007) ─────────────────────────────── */

static void test_V39() {
    g_m.reset();
    g_m.ft_library = reinterpret_cast<void *>(1);
    g_m.ft_new_face_out = reinterpret_cast<void *>(0xFACE);
    g_m.asset_result = {1, nullptr, 0, 2};

    std::error_code ec;
    const std::string tmpfile =
        (std::filesystem::temp_directory_path(ec) /
         ("ol_cr_ui_test_v39_" + std::to_string(std::random_device{}())))
            .string();
    const char *tmppath = tmpfile.c_str();
    {
        std::ofstream out(tmpfile, std::ios::binary | std::ios::trunc);
        out << "[D2RCore.Fonts]\nTitle = \"fonts\\Title.TTF\"\n";
    }
    g_m.mod_settings_path = tmppath;

    auto fn = g_exports.find_by_ordinal<void()>(1007);
    fn();

    bool found = false;
    {
        std::shared_lock rl(g_ui_font_registry.mtx);
        for (auto &e : g_ui_font_registry.entries) {
            if (e.name == "Title" &&
                e.path == "data/hd/ui/fonts/fonts/title.ttf") {
                found = true;
                break;
            }
        }
    }
    CR_CHECK(found);

    std::remove(tmppath);
    clear_font_registry();
}

/* ── V60: built-in font slots are inline, logged with a 32-bit size ──── */

static void test_V60() {
    g_m.reset();
    clear_font_registry();
    g_m.font_logging_on = true;
    int f7 = 0xF7;
    g_m.font_slots[7].face = &f7;
    g_m.font_slots[7].sz = 1234;
    g_m.font_paths[7] = "data/hd/ui/fonts/iris.ttf";
    auto get = g_exports.find_by_ordinal<void *(uint32_t)>(1010);
    CR_CHECK_EQ(get(7), static_cast<void *>(&f7));

    auto reload = g_exports.find_by_ordinal<void()>(1007);
    reload();
    char want[96];
    std::snprintf(want, sizeof(want), "built-in [7] Iris loaded from %s (1234 bytes, face=%p)",
                  g_m.font_paths[7], static_cast<void *>(&f7));
    CR_CHECK(has_line(g_m.log_info_lines, want));
    CR_CHECK(has_line(g_m.log_info_lines, "built-in [6] KoDia not loaded from <null> (0 bytes"));
    clear_font_registry();
}

/* ── V40–V43: ReloadTextRenderResourcesAndFonts ─────────────────────── */

static void test_V40() {
    g_m.reset();
    g_m.ft_library = reinterpret_cast<void *>(1);
    g_m.ft_new_face_out = reinterpret_cast<void *>(0xFACE);

    static uint8_t font_bytes[64] = {1, 2, 3};
    g_m.asset_result = {1, font_bytes, 64, 2};
    g_m.resource_names = {"data/hd/ui/fonts/testfont.ttf"};

    auto fn = g_exports.find_by_ordinal<void()>(1007);
    fn();

    CR_CHECK(g_m.orig_calls >= 1);
    {
        std::shared_lock rl(g_ui_font_registry.mtx);
        bool found = false;
        for (auto &e : g_ui_font_registry.entries) {
            if (e.name == "Testfont" && e.size == 64 && e.face != nullptr)
                found = true;
        }
        CR_CHECK(found);
    }
    clear_font_registry();
}

static void test_V41() {
    g_m.reset();
    g_m.ft_library = reinterpret_cast<void *>(1);
    g_m.asset_result = {0, nullptr, 0, 0};
    g_m.resource_names = {"data/hd/ui/fonts/badfont.ttf"};

    auto fn = g_exports.find_by_ordinal<void()>(1007);
    fn();

    CR_CHECK(has_line(g_m.log_warn_lines, "failed to open"));
    {
        std::shared_lock rl(g_ui_font_registry.mtx);
        for (auto &e : g_ui_font_registry.entries) {
            if (e.name == "Badfont") CR_CHECK_EQ(e.face, nullptr);
        }
    }
    clear_font_registry();
}

static void test_V42() {
    g_m.reset();
    g_m.ft_library = reinterpret_cast<void *>(1);
    g_m.asset_result = {2, nullptr, 0, 0};
    g_m.resource_names = {"data/hd/ui/fonts/rejfont.ttf"};

    auto fn = g_exports.find_by_ordinal<void()>(1007);
    fn();

    CR_CHECK(has_line(g_m.log_warn_lines, "rejected invalid higher-priority"));
    clear_font_registry();
}

static void test_V43() {
    g_m.reset();
    g_m.ft_library = nullptr;
    g_m.resource_names = {"data/hd/ui/fonts/anyfont.ttf"};

    auto fn = g_exports.find_by_ordinal<void()>(1007);
    fn();

    CR_CHECK(has_line(g_m.log_warn_lines, "FreeType library is unavailable"));
    clear_font_registry();
}

/* ── V44–V50: DrawDesecratedZonesDebugPanel ─────────────────────────── */

static void test_V44() {
    g_m.reset();
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(nullptr);
    CR_CHECK_EQ(g_m.orig_calls, 0);
    CR_CHECK_EQ(g_m.imgui_texts.size(), size_t{0});
}

static void test_V45() {
    g_m.reset();
    g_m.herald_valid = false;
    MockDebugPanelHost host{};
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK_EQ(g_m.orig_calls, 1);
}

static void test_V46() {
    g_m.reset();
    g_m.herald_valid = true;
    MockDebugPanelHost host{};
    host.desecrated_zones_open = 0;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK_EQ(g_m.orig_calls, 0);
    CR_CHECK_EQ(g_m.imgui_texts.size(), size_t{0});
}

static void test_V47() {
    g_m.reset();
    g_m.herald_valid = true;
    g_m.imgui_begin_result = 1;
    g_m.button_press_idx = 0;
    g_m.herald_snap = {};
    g_m.herald_snap.valid = true;
    g_m.herald_snap.max_tier = 5;
    g_m.herald_snap.current_tier = 2;
    MockDebugPanelHost host{};
    host.desecrated_zones_open = 1;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK(g_m.console_cmds.size() >= 1);
    if (!g_m.console_cmds.empty())
        CR_CHECK(g_m.console_cmds[0] == "setheraldtier 3");
}

static void test_V48() {
    g_m.reset();
    g_m.herald_valid = true;
    g_m.imgui_begin_result = 1;
    g_m.herald_snap = {};
    g_m.herald_snap.valid = true;
    g_m.herald_snap.max_tier = 0;
    MockDebugPanelHost host{};
    host.desecrated_zones_open = 1;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK_EQ(g_m.imgui_buttons.size(), size_t{0});
}

static void test_V49() {
    g_m.reset();
    g_m.herald_valid = true;
    g_m.imgui_begin_result = 1;
    g_m.herald_snap = {};
    g_m.herald_snap.valid = true;
    g_m.herald_snap.selected_tier = 1;
    g_m.herald_snap.selected_max = 1;
    g_m.herald_snap.slope = 1.0f;
    g_m.herald_snap.midpoint = 50.0f;
    g_m.herald_snap.asymptote = 10.0f;
    g_m.herald_snap.shift = -5.0f;
    g_m.herald_snap.chance_base = 0.0f;
    MockDebugPanelHost host{};
    host.desecrated_zones_open = 1;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK(has_line(g_m.imgui_texts, "about 50.00%"));
}

static void test_V50() {
    g_m.reset();
    g_m.herald_valid = true;
    g_m.imgui_begin_result = 1;
    g_m.herald_snap = {};
    g_m.herald_snap.valid = true;
    g_m.herald_snap.eligibility = 25;
    g_m.herald_snap.outcome = 12;
    MockDebugPanelHost host{};
    host.desecrated_zones_open = 1;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1116);
    fn(&host);
    CR_CHECK(has_line(g_m.imgui_texts, "Eligibility: unknown"));
    CR_CHECK(has_line(g_m.imgui_texts, "Outcome: unknown"));
}

/* ── V51: FinalizeImGuiFrameWithPluginOverlays ──────────────────────── */

static void test_V51() {
    g_m.reset();
    auto fn = g_exports.find_by_ordinal<void()>(1372);
    fn();
    CR_CHECK_EQ(g_m.overlay_render_calls, 1);
    CR_CHECK_EQ(g_m.orig_calls, 1);
}

/* ── V52–V54: UpdateWidget ───────────────────────────────────────────── */

static void test_V52() {
    g_m.reset();
    MockWidget root{};
    root.active = 1;
    root.visible = 1;
    root.name = "PanelManager";

    MockWidget child_a{};
    child_a.active = 1;
    MockWidget child_b{};
    child_b.active = 0;

    void *children[3] = {&child_a, &child_b, nullptr};
    root.children = children;
    root.children_count = 3;

    g_m.panel_manager = &root;

    auto fn = g_exports.find_by_ordinal<void(void *)>(1002);
    fn(&root);

    CR_CHECK_EQ(g_m.ui_pump_calls, 1);
    CR_CHECK_EQ(g_m.set_ui_thread_calls, 1);
    CR_CHECK_EQ(g_m.drain_calls, 1);
    CR_CHECK_EQ(g_m.lifecycle_calls, 1);
    CR_CHECK_EQ(g_m.notify_calls, 1);
    CR_CHECK_EQ(g_m.updated_widgets.size(), size_t{1});
    CR_CHECK_EQ(g_m.updated_widgets[0], static_cast<void *>(&child_a));
}

static void test_V53() {
    g_m.reset();
    g_m.ui_pump_requested = true;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1002);
    fn(nullptr);
    CR_CHECK_EQ(g_m.ui_pump_calls, 1);
    CR_CHECK_EQ(g_m.updated_widgets.size(), size_t{0});
}

static void test_V54() {
    g_m.reset();
    MockWidget w{};
    w.active = 0;
    w.children = nullptr;
    w.children_count = 0;
    g_m.panel_manager = nullptr;

    auto fn = g_exports.find_by_ordinal<void(void *)>(1002);
    fn(&w);
    CR_CHECK_EQ(g_m.updated_widgets.size(), size_t{0});
}

/* ── V55–V59: DrawPanelManagerWithReloadScreen ──────────────────────── */

static void test_V55() {
    g_m.reset();
    g_m.reload_phase = 0;
    MockWidget pm{};
    pm.active = 1;
    pm.children_count = 0;
    pm.children = nullptr;
    g_m.panel_manager = &pm;
    auto fn = g_exports.find_by_ordinal<void(void *)>(1168);
    fn(&pm);
    CR_CHECK_EQ(g_m.orig_calls, 1);
}

static void test_V56() {
    g_m.reset();
    g_m.reload_phase = 5;
    MockWidget pm{};
    pm.active = 1;
    pm.visible = 1;
    pm.children_count = 0;
    pm.children = nullptr;
    g_m.panel_manager = &pm;
    g_m.screen_rect[0] = 0;
    g_m.screen_rect[1] = 0;
    g_m.screen_rect[2] = 1920;
    g_m.screen_rect[3] = 1080;

    MockWidget lsp{};
    lsp.active = 0;
    lsp.visible = 0;
    lsp.parent = nullptr;
    g_m.find_child_result = &lsp;

    auto fn = g_exports.find_by_ordinal<void(void *)>(1168);
    fn(&pm);

    CR_CHECK_EQ(g_m.orig_calls, 0);
    CR_CHECK_EQ(g_m.drawn_widgets.size(), size_t{1});
    CR_CHECK_EQ(g_m.drawn_widgets[0], static_cast<void *>(&lsp));
    CR_CHECK_EQ(lsp.visible, 0);
}

static void test_V57() {
    g_m.reset();
    g_m.reload_phase = 5;

    MockWidget pm{};
    pm.active = 1;
    pm.visible = 1;

    MockWidget modal_child{};
    modal_child.active = 1;
    modal_child.visible = 1;
    modal_child.name = "SomePanel";

    void *children[] = {&modal_child};
    pm.children = children;
    pm.children_count = 1;
    g_m.panel_manager = &pm;

    static MockTypeNode modal_node;
    modal_node.name = "Modal";
    modal_node.next = nullptr;

    // Temporarily swap widget_type_chain to return modal node
    auto orig_chain =
        reinterpret_cast<void *(*)(void *)>(
            ol_cr_bindings_get_fn(g_bindings.get(),
                                  "game.fn.widget_type_chain"));
    (void)orig_chain;
    // Set a custom type chain that returns the modal node
    auto m_chain_modal = +[](void *) -> void * {
        return static_cast<void *>(&modal_node);
    };
    g_bindings.set_fn(
        "game.fn.widget_type_chain",
        reinterpret_cast<void (*)(void)>(m_chain_modal));

    auto fn = g_exports.find_by_ordinal<void(void *)>(1168);
    fn(&pm);

    CR_CHECK_EQ(g_m.orig_calls, 1);

    // Restore original chain
    g_bindings.set_fn(
        "game.fn.widget_type_chain",
        reinterpret_cast<void (*)(void)>(&m_widget_type_chain));
}

static void test_V58() {
    g_m.reset();
    g_m.reload_phase = 0;
    g_m.load_screen_hold = true;
    MockWidget pm{};
    pm.active = 1;
    pm.children_count = 0;
    pm.children = nullptr;
    g_m.panel_manager = &pm;
    g_m.find_child_result = nullptr;

    auto fn = g_exports.find_by_ordinal<void(void *)>(1168);
    fn(&pm);

    CR_CHECK_EQ(g_m.orig_calls, 1);
    CR_CHECK(g_m.hold_cleared);
}

static void test_V59() {
    g_m.reset();
    g_m.reload_phase = 0;
    g_m.load_screen_hold = true;

    MockWidget lsp{};
    lsp.visible = 1;
    g_m.find_child_result = &lsp;

    MockWidget pm{};
    pm.active = 1;
    pm.children_count = 0;
    pm.children = nullptr;
    g_m.panel_manager = &pm;

    auto fn = g_exports.find_by_ordinal<void(void *)>(1168);
    fn(&pm);

    CR_CHECK_EQ(g_m.orig_calls, 1);
    CR_CHECK(!g_m.hold_cleared);
}

/* ── V61–V63: font exports read only bound game data ────────────────── */

static uint32_t g_px_seen = 0;
static int m_ft_set_pixel_sizes_rec(void *, uint32_t w, uint32_t) {
    g_px_seen = w;
    return 0;
}

static void test_V61() {
    g_m.reset();
    g_px_seen = 0;
    MockFTFace face;
    face.size_ptr = &g_m.ft_size_obj;
    g_m.ft_size_obj = {51 * 64 + 10, -13 * 64, 62 * 64, 70 * 64};
    g_m.font_slots[5].face = &face;
    int map = 1;
    g_m.text_sys.font_map = &map;
    g_m.resolved_face = 5;
    g_bindings.set_fn("game.fn.ft_set_pixel_sizes",
                      reinterpret_cast<void (*)(void)>(&m_ft_set_pixel_sizes_rec));
    int32_t out[4] = {-1, -1, -1, -1};
    g_exports.find_by_ordinal<void(int64_t, int32_t, int32_t *, void *)>(1008)(
        2, 32, out, nullptr);
    g_bindings.set_fn("game.fn.ft_set_pixel_sizes",
                      reinterpret_cast<void (*)(void)>(&m_ft_set_pixel_sizes));
    CR_CHECK_EQ(g_px_seen, 44u);
    CR_CHECK_EQ(out[0], 51);
    CR_CHECK_EQ(out[1], -13);
    CR_CHECK_EQ(out[2], 62);
    CR_CHECK_EQ(out[3], 70);
    CR_CHECK(g_m.log_error_lines.empty());
}

static void test_V62() {
    g_m.reset();
    int f0 = 0xF0;
    g_m.font_slots[0].face = &f0;
    ol::cr::Bindings partial;
    partial.set_fn("core.log.error", reinterpret_cast<void (*)(void)>(&m_log_error));
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    void *face = ex.find_by_ordinal<void *(uint32_t)>(1010)(0);
    g_ui_bindings = g_bindings.get();
    CR_CHECK_EQ(face, nullptr);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "GetLoadedTextFontFace: game.var.builtin_font_table is unbound"));
}

static void test_V63() {
    g_m.reset();
    MockFTFace face;
    face.size_ptr = &g_m.ft_size_obj;
    g_m.ft_size_obj = {640, -640, 1280, 640};
    g_m.font_slots[2].face = &face;
    g_m.text_sys.font_map = nullptr;
    ol::cr::Bindings partial;
    partial.set_fn("core.log.error", reinterpret_cast<void (*)(void)>(&m_log_error));
    partial.set_fn("game.fn.text_system", reinterpret_cast<void (*)(void)>(&m_text_system));
    partial.set_fn("game.fn.current_language",
                   reinterpret_cast<void (*)(void)>(&m_current_language));
    partial.set_fn("game.fn.font_map_resolve_face",
                   reinterpret_cast<void (*)(void)>(&m_font_map_resolve));
    partial.set_field("game.field.text_system.font_map",
                      static_cast<intptr_t>(offsetof(MockTextSystem, font_map)));
    partial.set_var("game.var.builtin_font_table", g_m.font_slots);
    partial.set_const("game.const.font_slot_stride",
                      static_cast<intptr_t>(sizeof(MockFontSlot)));
    partial.set_field("game.field.font_slot.face",
                      static_cast<intptr_t>(offsetof(MockFontSlot, face)));
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    int32_t out[4] = {-1, -1, -1, -1};
    ex.find_by_ordinal<void(int64_t, int32_t, int32_t *, void *)>(1008)(2, 32, out,
                                                                        nullptr);
    bool glyph = ex.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(1009)(
        0x41, 2, nullptr, nullptr);
    bool marker = ex.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(1009)(
        0xE07E, 2, nullptr, nullptr);
    g_ui_bindings = g_bindings.get();
    CR_CHECK_EQ(out[0], 0);
    CR_CHECK_EQ(out[2], 0);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "GetHDTextFontMetrics: game.fn.ft_set_pixel_sizes is unbound"));
    CR_CHECK(!glyph);
    CR_CHECK(marker);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "HasGlyphOrClassicControlMarker: game.fn.ft_get_char_index is unbound"));
    CR_CHECK_EQ(g_m.log_error_lines.size(), size_t{2});
}

/* ── V64–V67: guard placement and record mode ───────────────────────── */

static void *m_text_system_null() { return nullptr; }

static void bind_font_exports(ol::cr::Bindings &b, bool builtin_table,
                              bool font_map_fns, bool font_map_field = true,
                              void *(*text_system)() = &m_text_system) {
    b.set_fn("core.log.error", reinterpret_cast<void (*)(void)>(&m_log_error));
    b.set_fn("game.fn.text_system", reinterpret_cast<void (*)(void)>(text_system));
    if (font_map_field)
        b.set_field("game.field.text_system.font_map",
                    static_cast<intptr_t>(offsetof(MockTextSystem, font_map)));
    b.set_fn("game.fn.ft_set_pixel_sizes",
             reinterpret_cast<void (*)(void)>(&m_ft_set_pixel_sizes));
    b.set_fn("game.fn.ft_get_char_index",
             reinterpret_cast<void (*)(void)>(&m_ft_get_char_index));
    b.set_field("game.field.ft_face.size",
                static_cast<intptr_t>(offsetof(MockFTFace, size_ptr)));
    b.set_field("game.field.ft_size.ascender",
                static_cast<intptr_t>(offsetof(MockFTSize, ascender)));
    b.set_field("game.field.ft_size.descender",
                static_cast<intptr_t>(offsetof(MockFTSize, descender)));
    b.set_field("game.field.ft_size.height",
                static_cast<intptr_t>(offsetof(MockFTSize, height)));
    b.set_field("game.field.ft_size.max_advance",
                static_cast<intptr_t>(offsetof(MockFTSize, max_advance)));
    if (font_map_fns) {
        b.set_fn("game.fn.font_map_resolve_face",
                 reinterpret_cast<void (*)(void)>(&m_font_map_resolve));
        b.set_fn("game.fn.current_language",
                 reinterpret_cast<void (*)(void)>(&m_current_language));
    }
    if (builtin_table) {
        b.set_var("game.var.builtin_font_table", g_m.font_slots);
        b.set_const("game.const.font_slot_stride",
                    static_cast<intptr_t>(sizeof(MockFontSlot)));
        b.set_field("game.field.font_slot.face",
                    static_cast<intptr_t>(offsetof(MockFontSlot, face)));
    }
}

static void set_custom_font(uint32_t index, void *face) {
    std::unique_lock wl(g_ui_font_registry.mtx);
    g_ui_font_registry.entries.clear();
    if (!face) return;
    FontRegistryEntry e;
    e.name = "CustomFont";
    e.index = index;
    e.active = true;
    e.face = face;
    g_ui_font_registry.entries.push_back(std::move(e));
}

// A loaded custom font resolves without the built-in font table.
static void test_V64() {
    g_m.reset();
    MockFTFace face;
    face.size_ptr = &g_m.ft_size_obj;
    g_m.ft_size_obj = {20 * 64, -4 * 64, 24 * 64, 18 * 64};
    g_m.ft_char_index_result = 7;
    set_custom_font(11, &face);
    int map = 1;
    g_m.text_sys.font_map = &map;
    g_m.resolved_face = 11;
    ol::cr::Bindings partial;
    bind_font_exports(partial, false, true);
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    void *got = ex.find_by_ordinal<void *(uint32_t)>(1010)(11);
    int32_t out[4] = {-1, -1, -1, -1};
    ex.find_by_ordinal<void(int64_t, int32_t, int32_t *, void *)>(1008)(2, 32, out,
                                                                        nullptr);
    bool glyph = ex.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(1009)(
        'A', 2, nullptr, nullptr);
    void *fallback = ex.find_by_ordinal<void *(uint32_t)>(1010)(12);
    g_ui_bindings = g_bindings.get();
    set_custom_font(0, nullptr);
    CR_CHECK_EQ(got, static_cast<void *>(&face));
    CR_CHECK_EQ(out[0], 20);
    CR_CHECK_EQ(out[1], -4);
    CR_CHECK_EQ(out[2], 24);
    CR_CHECK_EQ(out[3], 18);
    CR_CHECK(glyph);
    CR_CHECK_EQ(fallback, nullptr);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "GetLoadedTextFontFace: game.var.builtin_font_table is unbound"));
    CR_CHECK_EQ(g_m.log_error_lines.size(), size_t{1});
}

// The slot 2 fallback for a null font map never asks for the language.
static void test_V65() {
    g_m.reset();
    MockFTFace face;
    face.size_ptr = &g_m.ft_size_obj;
    g_m.ft_size_obj = {10 * 64, -2 * 64, 12 * 64, 9 * 64};
    g_m.font_slots[2].face = &face;
    g_m.text_sys.font_map = nullptr;
    ol::cr::Bindings partial;
    bind_font_exports(partial, true, false);
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    auto metrics = ex.find_by_ordinal<void(int64_t, int32_t, int32_t *, void *)>(1008);
    int32_t out[4] = {-1, -1, -1, -1};
    metrics(2, 32, out, nullptr);
    CR_CHECK_EQ(out[0], 10);
    CR_CHECK_EQ(out[1], -2);
    CR_CHECK_EQ(out[2], 12);
    CR_CHECK_EQ(out[3], 9);
    CR_CHECK(g_m.log_error_lines.empty());

    int map = 1;
    g_m.text_sys.font_map = &map;
    metrics(2, 32, out, nullptr);
    g_ui_bindings = g_bindings.get();
    CR_CHECK_EQ(out[0], 0);
    CR_CHECK_EQ(out[3], 0);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "GetHDTextFontMetrics: game.fn.font_map_resolve_face is unbound"));
    CR_CHECK_EQ(g_m.log_error_lines.size(), size_t{1});
}


// A null text system falls back to slot 2 without the font-map field binding.
static void test_V67() {
    g_m.reset();
    MockFTFace face;
    face.size_ptr = &g_m.ft_size_obj;
    g_m.ft_size_obj = {10 * 64, -2 * 64, 12 * 64, 9 * 64};
    g_m.ft_char_index_result = 5;
    g_m.font_slots[2].face = &face;
    ol::cr::Bindings partial;
    bind_font_exports(partial, true, false, false, &m_text_system_null);
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    int32_t out[4] = {-1, -1, -1, -1};
    ex.find_by_ordinal<void(int64_t, int32_t, int32_t *, void *)>(1008)(2, 32, out,
                                                                        nullptr);
    bool glyph = ex.find_by_ordinal<bool(uint32_t, int32_t, void *, void *)>(1009)(
        'A', 2, nullptr, nullptr);
    g_ui_bindings = g_bindings.get();
    CR_CHECK_EQ(out[0], 10);
    CR_CHECK_EQ(out[1], -2);
    CR_CHECK_EQ(out[2], 12);
    CR_CHECK_EQ(out[3], 9);
    CR_CHECK(glyph);
    CR_CHECK(g_m.log_error_lines.empty());
}

// Record mode lists each unbound font binding with its export ordinal.
static void test_V66() {
    g_m.reset();
    const auto path = std::filesystem::current_path() / "ui_record.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));
    ol::cr::Bindings partial;
    partial.set_fn("core.log.error", reinterpret_cast<void (*)(void)>(&m_log_error));
    ol::cr::ExportTable ex;
    ol_cr_register_ui(ex.get(), partial.get());
    void *face = ex.find_by_ordinal<void *(uint32_t)>(1010)(0);
    g_ui_bindings = g_bindings.get();
    ol_cr_record_flush();
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    in.close();
    ol_cr_record_close();
    std::error_code ec;
    std::filesystem::remove(path, ec);
    CR_CHECK_EQ(face, nullptr);
    CR_CHECK(has_line(g_m.log_error_lines,
                      "GetLoadedTextFontFace: game.var.builtin_font_table is unbound"));
    CR_CHECK(text.find("1010\t1\tunbound\t") != std::string::npos);
    CR_CHECK(text.find("\tgame.var.builtin_font_table\n") != std::string::npos);
}

// An unchanged 1,000-child walk checks each child once; a single removal re-syncs in O(n).
static void test_V68() {
    g_m.reset();
    constexpr size_t kN = 1000;
    std::vector<MockWidget> kids(kN);
    std::vector<void *> ptrs(kN);
    for (size_t i = 0; i < kN; ++i) {
        kids[i].active = 1;
        ptrs[i] = &kids[i];
    }

    size_t comparisons = 0;
    size_t cursor = 0;
    auto eq = [&](void *a, void *b) {
        ++comparisons;
        return a == b;
    };
    for (void *child : ptrs)
        CR_CHECK(ol_cr_ui_child_is_live(ptrs.data(), static_cast<int32_t>(kN),
                                        child, cursor, eq));
    CR_CHECK_EQ(comparisons, kN);

    std::vector<void *> live = ptrs;
    comparisons = 0;
    cursor = 0;
    for (size_t i = 0; i < kN; ++i) {
        if (i == 10) live.erase(live.begin() + 10);
        const bool alive = ol_cr_ui_child_is_live(
            live.data(), static_cast<int32_t>(live.size()), ptrs[i], cursor,
            eq);
        CR_CHECK_EQ(alive, i != 10);
    }
    CR_CHECK_EQ(comparisons, 2 * kN - 2);

    MockWidget root{};
    root.active = 1;
    root.children = ptrs.data();
    root.children_count = static_cast<int32_t>(kN);
    g_m.panel_manager = nullptr;
    g_exports.find_by_ordinal<void(void *)>(1002)(&root);
    CR_CHECK(g_m.updated_widgets == ptrs);
}

struct WalkMutationCtx {
    MockWidget *root = nullptr;
    MockWidget *kids = nullptr;
    MockWidget *added = nullptr;
    std::vector<void *> live;
    bool mutate = false;

    void sync() {
        root->children = live.empty() ? nullptr : live.data();
        root->children_count = static_cast<int32_t>(live.size());
    }

    void erase_ptr(void *p) {
        live.erase(std::remove(live.begin(), live.end(), p), live.end());
    }
};

static WalkMutationCtx *g_walk_ctx = nullptr;

static void m_widget_update_mutating(void *w) {
    g_m.updated_widgets.push_back(w);
    auto *ctx = g_walk_ctx;
    if (!ctx || !ctx->mutate) return;
    if (w == &ctx->kids[0]) {
        ctx->erase_ptr(&ctx->kids[0]);
        ctx->live.push_back(&ctx->kids[0]);
        ctx->live.push_back(ctx->added);
        ctx->kids[4].active = 0;
        ctx->sync();
    } else if (w == &ctx->kids[1]) {
        ctx->erase_ptr(&ctx->kids[2]);
        ctx->erase_ptr(&ctx->kids[1]);
        ctx->sync();
    } else if (w == &ctx->kids[3]) {
        ctx->erase_ptr(&ctx->kids[7]);
        ctx->live.insert(ctx->live.begin(), &ctx->kids[7]);
        auto it5 = std::find(ctx->live.begin(), ctx->live.end(), &ctx->kids[5]);
        auto it6 = std::find(ctx->live.begin(), ctx->live.end(), &ctx->kids[6]);
        if (it5 != ctx->live.end() && it6 != ctx->live.end())
            std::iter_swap(it5, it6);
        ctx->sync();
    } else if (w == &ctx->kids[5]) {
        ctx->erase_ptr(&ctx->kids[3]);
        ctx->live.push_back(&ctx->kids[3]);
        ctx->sync();
    }
}

// Reorders, removals, deactivation and additions mid-walk still visit each surviving snapshot child once.
static void test_V69() {
    g_m.reset();
    MockWidget root{};
    root.active = 1;
    MockWidget kids[8]{};
    for (auto &k : kids) k.active = 1;
    MockWidget added{};
    added.active = 1;

    WalkMutationCtx ctx;
    ctx.root = &root;
    ctx.kids = kids;
    ctx.added = &added;
    for (auto &k : kids) ctx.live.push_back(&k);
    ctx.sync();
    ctx.mutate = true;

    g_walk_ctx = &ctx;
    g_m.panel_manager = nullptr;
    g_bindings.set_fn("game.fn.widget_update",
                      reinterpret_cast<void (*)(void)>(&m_widget_update_mutating));
    auto fn = g_exports.find_by_ordinal<void(void *)>(1002);
    fn(&root);
    const std::vector<void *> expected_frame1 = {
        &kids[0], &kids[1], &kids[3], &kids[5], &kids[6], &kids[7]};
    CR_CHECK(g_m.updated_widgets == expected_frame1);

    g_m.updated_widgets.clear();
    ctx.mutate = false;
    fn(&root);
    g_bindings.set_fn("game.fn.widget_update",
                      reinterpret_cast<void (*)(void)>(&m_widget_update));
    g_walk_ctx = nullptr;

    const std::vector<void *> expected_frame2 = {
        &kids[7], &kids[6], &kids[5], &kids[0], &added, &kids[3]};
    CR_CHECK(g_m.updated_widgets == expected_frame2);
}

static std::vector<void *> g_vslot_updated;
static void m_vslot_widget_update(void *w) { g_vslot_updated.push_back(w); }

static void test_V70() {
    struct VtableWidget {
        void **vtable;
        uint8_t active;
        uint8_t visible;
        uint16_t pad;
        void **children;
        int32_t children_count;
    };

    g_vslot_updated.clear();
    ol::cr::Bindings b;
    ol::cr::ExportTable t;
    b.set_field("game.field.widget.active", offsetof(VtableWidget, active));
    b.set_field("game.field.widget.children", offsetof(VtableWidget, children));
    b.set_field("game.field.widget.children_count", offsetof(VtableWidget, children_count));
    b.set_const("game.const.widget_vtable_update", static_cast<intptr_t>(2 * sizeof(void *)));
    ol_cr_register_ui(t.get(), b.get());

    void *vtable_ok[3] = {nullptr, nullptr, reinterpret_cast<void *>(&m_vslot_widget_update)};
    void *vtable_null_slot[3] = {nullptr, nullptr, nullptr};

    VtableWidget child_active{vtable_ok, 1, 1, 0xBEEF, nullptr, 0};
    VtableWidget child_inactive{vtable_ok, 0, 1, 0xBEEF, nullptr, 0};
    VtableWidget child_null_vt{nullptr, 1, 1, 0, nullptr, 0};
    VtableWidget child_null_fn{vtable_null_slot, 1, 1, 0, nullptr, 0};
    void *children[4] = {&child_active, &child_inactive, &child_null_vt, &child_null_fn};

    VtableWidget root{vtable_ok, 1, 1, 0xCAFE, children, 4};
    auto fn = t.find_by_ordinal<void(void *)>(1002);
    fn(&root);

    CR_CHECK_EQ(g_vslot_updated.size(), size_t{1});
    CR_CHECK_EQ(g_vslot_updated[0], static_cast<void *>(&child_active));

    g_vslot_updated.clear();
    root.active = 0;
    root.visible = 1;
    fn(&root);
    CR_CHECK_EQ(g_vslot_updated.size(), size_t{0});

    // Fallback to game.fn.widget_update when widget_vtable_update is negative or unaligned.
    static std::vector<void *> g_fn_fallback_updated;
    const auto fn_fallback = [](void *w) { g_fn_fallback_updated.push_back(w); };
    for (intptr_t bad_offset : {intptr_t{-8}, intptr_t{5}}) {
        g_vslot_updated.clear();
        g_fn_fallback_updated.clear();
        ol::cr::Bindings bf;
        ol::cr::ExportTable tf;
        bf.set_field("game.field.widget.active", offsetof(VtableWidget, active));
        bf.set_field("game.field.widget.children", offsetof(VtableWidget, children));
        bf.set_field("game.field.widget.children_count", offsetof(VtableWidget, children_count));
        bf.set_const("game.const.widget_vtable_update", bad_offset);
        bf.set_fn("game.fn.widget_update", reinterpret_cast<void (*)()>(static_cast<void (*)(void *)>(fn_fallback)));
        ol_cr_register_ui(tf.get(), bf.get());
        root.active = 1;
        auto fn_bad = tf.find_by_ordinal<void(void *)>(1002);
        fn_bad(&root);
        CR_CHECK_EQ(g_vslot_updated.size(), size_t{0});
        CR_CHECK_EQ(g_fn_fallback_updated.size(), size_t{3});
    }

    // Precedence: valid widget_vtable_update wins when both vslot and game.fn.widget_update are bound.
    {
        g_vslot_updated.clear();
        g_fn_fallback_updated.clear();
        ol::cr::Bindings bp;
        ol::cr::ExportTable tp;
        bp.set_field("game.field.widget.active", offsetof(VtableWidget, active));
        bp.set_field("game.field.widget.children", offsetof(VtableWidget, children));
        bp.set_field("game.field.widget.children_count", offsetof(VtableWidget, children_count));
        bp.set_const("game.const.widget_vtable_update", static_cast<intptr_t>(2 * sizeof(void *)));
        bp.set_fn("game.fn.widget_update", reinterpret_cast<void (*)()>(static_cast<void (*)(void *)>(fn_fallback)));
        ol_cr_register_ui(tp.get(), bp.get());
        root.active = 1;
        auto fn_both = tp.find_by_ordinal<void(void *)>(1002);
        fn_both(&root);
        CR_CHECK_EQ(g_vslot_updated.size(), size_t{1});
        CR_CHECK_EQ(g_fn_fallback_updated.size(), size_t{0});
    }

    ol_cr_register_ui(g_exports.get(), g_bindings.get());
}

static std::vector<std::string> g_order_events;
static void *g_order_focus_mgr = nullptr;

static void *m_order_focus_mgr_get() { return g_order_focus_mgr; }
static void m_order_ui_pump() { g_order_events.emplace_back("ui_pump"); }
static void m_order_set_ui_thread(uint32_t) { g_order_events.emplace_back("set_ui_thread"); }
static void m_order_drain_ui_queue() { g_order_events.emplace_back("drain_ui_queue"); }
static void m_order_lifecycle_ui_frame() { g_order_events.emplace_back("lifecycle_ui_frame"); }
static void m_order_notify_ui_frame() { g_order_events.emplace_back("notify_ui_frame"); }

struct OrderWidget {
    void **vtable;
    uint8_t active;
    uint8_t visible;
    uint16_t pad;
    void **children;
    int32_t children_count;
    const char *tag;
};

static void m_order_widget_update(void *w) {
    auto *ow = static_cast<OrderWidget *>(w);
    g_order_events.emplace_back(ow && ow->tag ? ow->tag : "<null>");
}

static void test_V71() {
    void *vtable[3] = {nullptr, nullptr, reinterpret_cast<void *>(&m_order_widget_update)};
    void *pm_slot = nullptr;

    auto make_bindings = [&](bool bind_focus_mgr, bool bind_vslot) {
        ol::cr::Bindings b;
        b.set_var("game.var.panel_manager", &pm_slot);
        b.set_field("game.field.widget.active", offsetof(OrderWidget, active));
        b.set_field("game.field.widget.children", offsetof(OrderWidget, children));
        b.set_field("game.field.widget.children_count", offsetof(OrderWidget, children_count));
        if (bind_vslot) {
            b.set_const("game.const.widget_vtable_update", static_cast<intptr_t>(2 * sizeof(void *)));
        } else {
            b.set_fn("game.fn.widget_update", reinterpret_cast<void (*)()>(&m_order_widget_update));
        }
        if (bind_focus_mgr) {
            b.set_fn("game.fn.focus_manager_get", reinterpret_cast<void (*)()>(&m_order_focus_mgr_get));
        }
        b.set_fn("core.net.ui_pump", reinterpret_cast<void (*)()>(&m_order_ui_pump));
        b.set_fn("core.thread.set_ui_thread", reinterpret_cast<void (*)()>(&m_order_set_ui_thread));
        b.set_fn("core.thread.drain_ui_queue", reinterpret_cast<void (*)()>(&m_order_drain_ui_queue));
        b.set_fn("core.lifecycle.ui_frame", reinterpret_cast<void (*)()>(&m_order_lifecycle_ui_frame));
        b.set_fn("core.notify.ui_frame", reinterpret_cast<void (*)()>(&m_order_notify_ui_frame));
        return b;
    };

    OrderWidget panel_a{vtable, 1, 1, 0, nullptr, 0, "panel_a"};
    OrderWidget panel_b{vtable, 1, 1, 0, nullptr, 0, "panel_b"};
    OrderWidget focus_mgr{vtable, 1, 1, 0, nullptr, 0, "focus_mgr"};
    OrderWidget panel_after{vtable, 1, 1, 0, nullptr, 0, "panel_after"};
    void *children[4] = {&panel_a, &panel_b, &focus_mgr, &panel_after};
    OrderWidget root{vtable, 1, 1, 0, children, 4, "root"};
    pm_slot = &root;
    g_order_focus_mgr = &focus_mgr;

    // ui_frame runs after normal panel updates and immediately before focus_mgr, once per frame.
    {
        ol::cr::Bindings b = make_bindings(true, true);
        ol::cr::ExportTable t;
        ol_cr_register_ui(t.get(), b.get());
        auto fn = t.find_by_ordinal<void(void *)>(1002);

        const std::vector<std::string> expected = {
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "panel_b",
            "lifecycle_ui_frame", "notify_ui_frame",
            "focus_mgr", "panel_after"};
        for (int frame = 0; frame < 2; ++frame) {
            g_order_events.clear();
            fn(&root);
            CR_CHECK(g_order_events == expected);
        }

        // Duplicate focus_mgr entry still runs ui_frame only once.
        void *dup_children[4] = {&panel_a, &focus_mgr, &panel_b, &focus_mgr};
        root.children = dup_children;
        root.children_count = 4;
        g_order_events.clear();
        fn(&root);
        CR_CHECK(g_order_events == (std::vector<std::string>{
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "lifecycle_ui_frame", "notify_ui_frame",
            "focus_mgr", "panel_b", "focus_mgr"}));

        // Absent, null, or inactive focus_mgr runs ui_frame once after the child loop.
        void *no_fm_children[2] = {&panel_a, &panel_b};
        root.children = no_fm_children;
        root.children_count = 2;
        g_order_events.clear();
        fn(&root);
        const std::vector<std::string> after_loop = {
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "panel_b",
            "lifecycle_ui_frame", "notify_ui_frame"};
        CR_CHECK(g_order_events == after_loop);

        root.children = children;
        root.children_count = 4;
        g_order_focus_mgr = nullptr;
        g_order_events.clear();
        fn(&root);
        CR_CHECK(g_order_events == (std::vector<std::string>{
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "panel_b", "focus_mgr", "panel_after",
            "lifecycle_ui_frame", "notify_ui_frame"}));

        g_order_focus_mgr = &focus_mgr;
        focus_mgr.active = 0;
        g_order_events.clear();
        fn(&root);
        CR_CHECK(g_order_events == (std::vector<std::string>{
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "panel_b", "panel_after",
            "lifecycle_ui_frame", "notify_ui_frame"}));
        focus_mgr.active = 1;

        // Inactive RootUI still runs ui_frame once without updating children.
        root.active = 0;
        g_order_events.clear();
        fn(&root);
        CR_CHECK(g_order_events == (std::vector<std::string>{
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "lifecycle_ui_frame", "notify_ui_frame"}));
        root.active = 1;

        // Non-root widget never runs ui_frame even if focus_mgr is a child.
        void *other_children[2] = {&panel_a, &focus_mgr};
        OrderWidget other{vtable, 1, 1, 0, other_children, 2, "other"};
        g_order_events.clear();
        fn(&other);
        CR_CHECK(g_order_events == (std::vector<std::string>{"panel_a", "focus_mgr"}));
    }

    // Unbound optional focus_manager_get preserves after-loop fallback and emits no unbound record.
    {
        const auto rec_path = std::filesystem::current_path() / "ui_focus_mgr_record.tsv";
        CR_CHECK(ol_cr_record_open(rec_path.string().c_str()));
        ol::cr::Bindings b = make_bindings(false, false);
        ol::cr::ExportTable t;
        ol_cr_register_ui(t.get(), b.get());
        auto fn = t.find_by_ordinal<void(void *)>(1002);
        root.children = children;
        root.children_count = 4;
        g_order_events.clear();
        fn(&root);
        ol_cr_record_flush();
        std::ifstream in(rec_path);
        std::string rec((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
        in.close();
        ol_cr_record_close();
        std::error_code ec;
        std::filesystem::remove(rec_path, ec);

        CR_CHECK(g_order_events == (std::vector<std::string>{
            "ui_pump", "set_ui_thread", "drain_ui_queue",
            "panel_a", "panel_b", "focus_mgr", "panel_after",
            "lifecycle_ui_frame", "notify_ui_frame"}));
        CR_CHECK(rec.find("game.fn.focus_manager_get") == std::string::npos);
    }

    ol_cr_register_ui(g_exports.get(), g_bindings.get());
}

/* ── Entry point ─────────────────────────────────────────────────────── */

int main() {
    setup_once();
    CR_CHECK_EQ(g_exports.count(), size_t{19});

    test_V1();
    test_V2();
    test_V3();
    test_V4();
    test_V5();
    test_overlay_toggle_width();
    test_V6();
    test_V7();
    test_V8();
    test_V9();
    test_V10();
    test_V11();
    test_V12();
    test_V13();
    test_V14();
    test_V15();
    test_V16();
    test_V17();
    test_V18();
    test_V19();
    test_V20();
    test_V21();
    test_V22();
    test_V23();
    test_V24();
    test_V25();
    test_V26();
    test_V27();
    test_V28();
    test_V29();
    test_V30();
    test_V31();
    test_V32();
    test_V33();
    test_V34();
    test_V35();
    test_V36();
    test_V37();
    test_V38();
    test_V39();
    test_V40();
    test_V41();
    test_V42();
    test_V43();
    test_V44();
    test_V45();
    test_V46();
    test_V47();
    test_V48();
    test_V49();
    test_V50();
    test_V51();
    test_V52();
    test_V53();
    test_V54();
    test_V55();
    test_V56();
    test_V57();
    test_V58();
    test_V59();
    test_V60();
    test_V61();
    test_V62();
    test_V63();
    test_V64();
    test_V65();
    test_V66();
    test_V67();
    test_V68();
    test_V69();
    test_V70();
    test_V71();

    std::printf("cr_ui: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);
    return cr_test::g_tests_failed ? 1 : 0;
}
