/*
 * noname.cpp — Group 15: Internal NONAME slots (141 exports; 135–143 are in the stash group).
 *
 * Clean-room implementation from docs/specs/d2rcore-compat/noname.md.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_noname_stage_abi.hpp"
#include "openloader/compat/d2rcore_noname_abi.hpp"
#include "openloader/compat/d2rcore_record.hpp"
#include "openloader/compat/d2rcore_seam.h"
#include "openloader/compat/d2rcore_tcpip.h"
#include "noname_types.h"
#include "session.h"
#include "stash_state.hpp"
#include "tables_text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <type_traits>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace noname_abi = ol::cr::noname_abi;

/* Draining mark shared by 1361 and 1362; defined with the other exported C entries below. */
extern "C" bool ol_cr_noname_thread_is_draining(const void* container);

namespace {

/* ── Binding cache (resolved once at registration) ───────────────────── */

/* A struct offset that may legitimately be 0, so boundness is kept apart from the value. */
struct FieldBinding {
    bool bound;
    intptr_t offset;
};

/* A constant that may legitimately be 0, so boundness is kept apart from the value. */
struct ConstBinding {
    bool bound;
    intptr_t value;
};

// Layout-identical to ol_panel_controller_route in <openloader/host/attach.h>.
struct ControllerRouteWire {
    uint32_t structSize;
    uint32_t placement;
    uint32_t flags;
    uint32_t reserved;
    const char* panelName;
    const char* labelKey;
    uint8_t dirty;
    uint8_t applied;
    uint8_t active;
    uint8_t reserved2[5];
};

using ControllerRouteVisitorFn = void (*)(const ControllerRouteWire* route, void* userData);

static_assert(std::is_standard_layout_v<ControllerRouteWire>);
static_assert(std::is_trivially_copyable_v<ControllerRouteWire>);
static_assert(offsetof(ControllerRouteWire, structSize) == 0);
static_assert(offsetof(ControllerRouteWire, placement) == 4);
static_assert(offsetof(ControllerRouteWire, flags) == 8);
static_assert(offsetof(ControllerRouteWire, reserved) == 12);
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
static_assert(offsetof(ControllerRouteWire, panelName) == 16);
static_assert(offsetof(ControllerRouteWire, labelKey) == 24);
static_assert(offsetof(ControllerRouteWire, dirty) == 32);
static_assert(offsetof(ControllerRouteWire, applied) == 33);
static_assert(offsetof(ControllerRouteWire, active) == 34);
static_assert(offsetof(ControllerRouteWire, reserved2) == 35);
static_assert(sizeof(ControllerRouteWire) == 40);
#endif

struct ControllerRouteEntry {
    uint32_t placement = 0;
    uint32_t flags = 0;
    std::string panel_name;
    std::string label_key;
    bool dirty = false;
    bool applied = false;
    bool active = false;
};

struct ControllerRouteQuery {
    bool has_any = false;
    bool any_dirty = false;
    bool has_active = false;
    ControllerRouteEntry active_route;
};

struct ControllerRouteState {
    bool route_open = false;
    int32_t injected_tab_idx = -1;
    int32_t stock_panel_count = 0;
    bool paired_inv_opened = false;
    void* last_switcher = nullptr;
    std::string active_panel_name;
    bool capacity_warned = false;
};

struct NonameBindings {
    /* game.fn */
    void (*fn_fatal_error)(const char*);
    uintptr_t* (*fn_platform_factory)(void*, uintptr_t*);
    intptr_t (*fn_parse_launch_params)(uint32_t, void*, void*);
    uintptr_t (*fn_begin_thread)(void*, uint32_t, void*, void*, uint32_t, uint32_t*);
    uint32_t (*fn_text_locale)(void);
    void (*fn_set_text_locale)(int32_t);
    int32_t (*fn_launcher_text_locale)(void);
    int32_t (*fn_locale_code_to_index)(const char*);
    uint32_t (*fn_audio_locale)(void);
    void (*fn_set_audio_locale)(int32_t);
    int32_t (*fn_default_text_locale)(void);
    void* (*fn_get_launch_parameters)(void);
    void* (*fn_get_render_context)(void);
    void* (*fn_memory_budget)(void*, void*);
    void* (*fn_table_bin_build)(void*, uintptr_t, void*);
    uint32_t (*fn_key_down)(void*);
    intptr_t (*fn_key_up)(void*);
    void (*fn_panel_186)(void*, void*);
    void (*fn_panel_187)(void*, void*);
    void (*fn_panel_188)(void*);
    void (*fn_panel_189)(void*);
    void (*fn_panel_190)(void*, void*);
    void (*fn_panel_1068)(void*);
    int32_t (*fn_server_dispatch_client_message)(void*, void*, const uint8_t*, int32_t);
    void (*fn_mp_panel_refresh_game_name)(void*);
    int32_t (*fn_client_main_loop)(int32_t, void*, void*);
    void (*fn_set_unit_state)(void*, int32_t, int32_t);

    /* game.fn — startup stages */
    noname_abi::stage::UiExtensions* fn_stage_ui_extensions;
    noname_abi::stage::ConsoleAndPlugins* fn_stage_console_and_plugins;
    noname_abi::stage::MountArchives* fn_stage_mount_archives;
    noname_abi::stage::CommonDataOverlay* fn_stage_common_data_overlay;
    noname_abi::stage::FrontendLaunchTask* fn_stage_frontend_launch_task;
    noname_abi::stage::PlatformServices* fn_stage_platform_services;
    noname_abi::stage::NetworkInit* fn_network_init;
    noname_abi::stage::TaskManager* fn_stage_task_manager;
    noname_abi::stage::JobSystem* fn_stage_job_system;
    noname_abi::stage::HuffmanTables* fn_stage_huffman_tables;
    noname_abi::stage::LanguageSettings* fn_stage_language_settings;
    noname_abi::stage::StartupAction* fn_stage_startup_action;
    noname_abi::stage::InputEvents* fn_stage_input_events;
    noname_abi::stage::UiSystem* fn_stage_ui_system;
    noname_abi::stage::SoundTables* fn_stage_sound_tables;
    noname_abi::stage::UiPanels* fn_stage_ui_panels;
    noname_abi::stage::StringTables* fn_stage_string_tables;
    noname_abi::stage::GraphicsContext* fn_stage_graphics_context;
    noname_abi::stage::RenderContext* fn_stage_render_context;
    noname_abi::stage::Shutdown* fn_stage_shutdown;

    /* game.slot — startup-suppress gates */
    void (*slot_suppressed_118)(void*, float, int32_t);
    intptr_t (*slot_suppressed_119)(intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_suppressed_120)(intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_suppressed_195)(intptr_t, intptr_t, intptr_t);

    /* game.slot — Excel/archive */
    void (*slot_excel_read_archive)(uint32_t, void*, void*);
    void* (*slot_archive_open)(const char*, bool);
    void* (*slot_archive_lookup)(const char*, bool);
    void* (*slot_archive_open_logged)(const char*);
    uint32_t (*slot_write_original)(void* const*, const void*, uint32_t, uint32_t*);

    /* game.slot — CASC wrappers */
    intptr_t (*slot_casc_file_manager)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_prefetch_summary)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_fetch_keep)(intptr_t, intptr_t, intptr_t, intptr_t, void*);
    intptr_t (*slot_casc_archive_init)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_residency)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_materialize)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_progress_cb)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_prefetch_cb)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_index_manifest)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_metadata_batch)(intptr_t, intptr_t, intptr_t, intptr_t, int32_t);
    intptr_t (*slot_casc_selected_files)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_make_resident_req)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_make_resident_wait)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_resolve_metadata)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_tvfs_parse)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_file_manifest)(intptr_t, intptr_t, intptr_t, intptr_t);
    intptr_t (*slot_casc_open_tact)(intptr_t, intptr_t, intptr_t, intptr_t, uint8_t);
    intptr_t (*slot_casc_file_lookup)(intptr_t, intptr_t, intptr_t, intptr_t);

    /* game.slot — protocol/network */
    void (*slot_protocol_original)(void*);
    bool (*slot_frame_passthrough)(void*);
    void* (*slot_host_param_original)(void*, const char*, intptr_t);
    uint8_t (*slot_host_getter_original)(void*);

    /* game.slot — inventory */
    uint32_t (*slot_inventory_grid)(intptr_t, uint32_t, bool);
    void (*slot_draw_name_icon)(const void*, const void*, const void*);
    void (*slot_unit_state_1072)(intptr_t, intptr_t, intptr_t, intptr_t);

    /* game.slot — game state */
    bool (*slot_query_1135)(void** out, void* name, const char* const* names, uint32_t count);
    void (*slot_release_1135)(void*);

    /* game.slot — encounter */
    void (*slot_encounter_1070)(intptr_t, intptr_t, intptr_t, intptr_t);

    /* game.fn — encounter and spawn (1111, 1117, 1145-1147, 1164, 1165) */
    void (*fn_broadcast_to_clients)(void* game, const void* message);
    int32_t (*fn_room_level_id)(void* room);
    int32_t (*fn_room_level_id_drlg)(void* room);
    void (*fn_spawn_monster_minions)(void* request, void* monster);
    uint16_t (*fn_monster_treasure_class)(void* game, void* monster, int32_t difficulty, uint8_t alt);
    void (*fn_apply_monster_tier)(void* monster, int32_t a, int32_t b, int32_t c, int32_t d);
    void (*fn_roll_monster_modifiers)(void* game, void* monster, int32_t a, int32_t lo, int32_t hi, void* ctx);
    void (*fn_assign_monster_modifier)(void* game, void* monster, int32_t modifier, int32_t flag);

    /* game.field — level table read by 1117 */
    bool level_table_bound;
    bool level_count_bound;
    intptr_t f_level_table;
    intptr_t f_level_entry_activation_count;

    /* game.fn — title screen and boot (113, 121, 130) */
    void (*fn_label_set_text)(void* label, const void* text);
    void (*fn_register_input_handler)(int32_t msg_id, void (*handler)(void));
    void (*fn_enumerate_language_pack)(int32_t locale, void* callable);

    /* game.fn — key-binding panel (197-203) */
    void (*fn_keybind_panel_build_list)(void* panel);
    void (*fn_keybind_panel_on_message)(void* panel, const void* message);
    bool (*fn_keybind_assign)(int32_t action, int32_t slot, uint32_t key);
    bool (*fn_keybind_clear)(int32_t action, int32_t slot);
    const char* (*fn_keybind_action_name)(int32_t action);
    const char* (*fn_keybind_key_text)(int32_t action, int32_t slot, bool flag);
    bool (*fn_keybind_is_bound)(int32_t action, int32_t slot);
    void* (*fn_keybind_list_add_item)(void* bindings_list);
    void (*fn_widget_set_y)(void* widget, int32_t y);
    void (*fn_keybind_row_init)(void* binding_widget, void* panel, int32_t row_index, int32_t action_id);
    void* (*fn_widget_find_child)(void* widget, const char* name);

    /* game.fn and game.const — TCP/IP hosting (205, 206) */
    bool listener_slot_bound;
    intptr_t c_start_listener_slot;
    void* (*fn_net_client_session_start)(int32_t mode, const char* host, uint16_t port);

    /* game.fn — multiplayer game panel (211, 213-215); 215 alone is optional */
    void (*fn_mp_panel_refresh_password)(void* panel, bool show_plain);
    void (*fn_mp_panel_on_message)(void* panel, const void* message);
    const char* (*fn_mp_panel_build_text)(void* panel);
    const char* (*fn_net_address_to_text)(char* buf, const void* address);
    void (*fn_string_assign)(void* str, const char* data, size_t size);

    /* game.fn — renderer warning (222); optional, 222 is a no-op without it */
    void (*fn_log_message)(const char* file, int32_t level, const char* category, int32_t line, const char* fmt, ...);


    /* game.slot — UI panel/layout */
    bool (*slot_load_panel)(intptr_t, intptr_t, intptr_t, intptr_t);
    bool (*slot_load_controller_layout)(intptr_t, intptr_t, intptr_t, intptr_t);
    bool (*slot_build_layout)(intptr_t, intptr_t, intptr_t, intptr_t);

    /* game.slot — string files */
    bool (*slot_load_string_file)(const char*, uint8_t);

    /* game.slot — plugin dispatchers */
    int32_t (*slot_dispatch_outbound)(intptr_t, intptr_t, intptr_t, intptr_t);
    int32_t (*slot_dispatch_inbound)(intptr_t, intptr_t, intptr_t, intptr_t);

    /* game.field — plugin-channel client ids (191, 193) */
    FieldBinding f_client_id;
    FieldBinding f_net_conn_node_client_id;
    FieldBinding f_net_conn_node_decoder;

    /* game.slot — UI state */

    /* game.fn — item quality records (1106) */
    void* (*fn_get_data_tables)(uint8_t data_ctx);
    void* (*fn_item_get_data)(void* item);

    /* game.field */
    intptr_t field_session_protocol_byte;
    FieldBinding f_item_quality;
    FieldBinding f_setitems_rows;
    FieldBinding f_setitems_count;
    FieldBinding f_uniqueitems_rows;
    FieldBinding f_uniqueitems_count;
    FieldBinding f_launch_reset_offline_maps;
    FieldBinding f_launch_enable_respec;
    FieldBinding f_launch_rotw_legacy_graphics;
    FieldBinding f_launch_game_mode;
    FieldBinding f_launch_locale_code;
    FieldBinding f_render_context_rotw_legacy_graphics;
    FieldBinding f_mp_panel_show_area_name;
    FieldBinding f_mp_panel_show_game_version;
    FieldBinding f_mp_panel_show_game_difficulty;
    FieldBinding f_mp_panel_show_game_ip_address;
    FieldBinding f_mp_panel_show_game_type_expansion;
    FieldBinding f_mp_panel_info_text;
    FieldBinding f_string_data;
    FieldBinding f_string_size;
    FieldBinding f_widget_rect;
    FieldBinding f_widget_children;
    FieldBinding f_widget_children_count;
    FieldBinding f_keybind_panel_bindings_list;
    FieldBinding f_keybind_panel_rebind_action;
    FieldBinding f_ui_message_target;
    FieldBinding f_ui_message_command;

    /* game.const */
    intptr_t c_protocol_marker;
    intptr_t c_loader_plugin_magic;
    intptr_t c_loader_plugin_protocol_version;
    intptr_t c_loader_plugin_frame_size;
    ConstBinding c_plugin_channel_packet_id;
    ConstBinding c_unit_state_1072;
    ConstBinding c_item_quality_set;
    ConstBinding c_item_quality_unique;
    ConstBinding c_setitems_row_size;
    ConstBinding c_uniqueitems_row_size;
    ConstBinding c_inventory_page_stash;
    ConstBinding c_inventory_grid_sentinel;
    ConstBinding c_keybind_action_none;
    ConstBinding c_ui_message_name_size;

    /* core.fn */
    void (*core_parse_cheatsettings)(void);
    bool (*core_check_inventory_page)(intptr_t);
    void (*core_encounter_cheat_helper)(intptr_t, intptr_t, intptr_t, intptr_t);
    bool (*core_draw_mod_icon)(const void*, const void*, const void*, void*, void*);
    bool (*core_is_loader_plugin_message)(void*);
    int32_t (*core_plugin_channel_server_packet)(uint32_t client_id, const uint8_t* data, uint32_t size);
    int (*core_plugin_channel_client_packet)(const uint8_t*, uint32_t);
    int32_t (*core_read_plugin_resource)(const char*, void*, size_t, size_t*);
    uint8_t (*svc_panel_visit_child_layouts)(uint32_t, uint8_t, void (*)(const char*, void*), void*);
    uint32_t (*svc_panel_classify_grid_widget)(void*, void*);
    uint32_t (*core_keybind_enum_actions)(void (*)(int32_t, const char*, const char*, void*), void*);
    uint8_t (*core_keybind_assign)(int32_t, int32_t, uint32_t, const char**);
    uint8_t (*core_keybind_clear)(int32_t, int32_t);
    const char* (*core_keybind_action_name)(int32_t);
    const char* (*core_keybind_key_text)(int32_t, int32_t);
    uint8_t (*core_keybind_is_bound)(int32_t, int32_t);
    void (*core_keybind_panel_event)(uint32_t, uint32_t);

    /* core.mutex (simulated as void*) */
    void* core_mutex_hosting;

    /* core.flag */
    bool* flag_startup_suppress;
    bool* flag_cheatsettings_dirty;
    bool* flag_host_override_active;
    bool* flag_extended_limits;
    bool* flag_reload_restart_active;

    /* core.config */
    uint16_t* config_game_port;
    uint16_t* var_tcpip_port;
    bool* config_automatic_port_mapping;
    const char* config_text_locale;
    const char* config_audio_locale;

    /* core.settings */
    bool (*settings_player_enable_respec)(void);
    bool (*settings_rotw_legacy_graphics_keybind)(void);
    bool (*settings_always_generate_new_maps)(void);
    ol::cr::noname::AutomapSettings (*settings_automap)(void);
    ol::cr::noname::LocaleCode (*settings_text_locale)(void);
    ol::cr::noname::LocaleCode (*settings_audio_locale)(void);
    const char* (*fn_mod_name)(void);
    const char* (*fn_session_game_id)(void);

    /* core.tls (accessible per-thread; for the test harness we use globals) */
    bool* tls_capture_mode;
    void** tls_capture_handle;
    uint8_t** tls_capture_buffer;
    uint32_t* tls_capture_limit;
    uint32_t* tls_capture_offset;
    bool* tls_capture_ok;

    /* core state storage */
    intptr_t* core_stored_state_a;
    intptr_t* core_stored_state_b;
    bool* core_stored_state_flag;
    bool* core_ui_combined_state;
    uint32_t* config_floor_item_display_limit;
    const char* core_host_override_string;

    /* Debug queue interface (for console frame, ordinal 104) */
    uint32_t (*dbg_queue_take_dropped)(int queue_id);
    bool (*dbg_queue_pop_oldest)(int queue_id, char* buffer, uint32_t buf_size);
    void (*console_print_line)(const char* text, uint32_t colour);

    /* Console state */
    bool* console_visible;
    uint32_t (*get_async_key_state)(uint32_t vk);
    void (*console_close)(void);
    void (*console_tab_complete)(void);
    void (*console_scroll_up)(void);
    void (*console_scroll_down)(void);

    /* Monster-death hook (ordinal 1370) */
    void (*slot_monster_death_original)(void*, void*);
    void (*core_dispatch_monster_death)(const void*);
    FieldBinding f_death_event_unit;
    FieldBinding f_death_event_killer;
    FieldBinding f_game_id;
    FieldBinding f_game_difficulty;
    FieldBinding f_unit_kind;
    FieldBinding f_unit_class_id;
    FieldBinding f_unit_id;
    FieldBinding f_unit_data;
    FieldBinding f_monster_level_id;
    ConstBinding c_unit_kind_monster;

    /* Game task container operations behind ordinal 1361 */
    uint32_t (*task_container_snapshot)(void*, void**, uint32_t);
    void (*task_container_remove)(void*, void*);
    bool (*task_container_close_if_empty)(void*);
    bool (*task_item_claim_cancel)(void*);
    void (*task_item_cancel)(void*);
    bool (*task_item_finished)(void*);
    void (*task_item_release)(void*);

    /* Package-cache async operations: 1362, 1367 and 1368 */
    void (*slot_async_cancel_by_id)(void*, uint64_t);
    void (*slot_data_request_complete)(void*, void*, uint8_t, uint32_t, void*, void*, uint32_t);
    bool (*fn_request_queue_withdraw)(void*, void*);
    void (*fn_span_op_complete)(void*, void*, uint32_t);
    void (*fn_payload_release)(void*);
    FieldBinding f_manager_container;
    FieldBinding f_op_cancel_flag;
    FieldBinding f_span_state;
    FieldBinding f_span_pending_request;
    FieldBinding f_span_owner;
    FieldBinding f_span_completion_interface;
    FieldBinding f_owner_request_queue;
    ConstBinding c_span_state_finished;

    /* Startup stage log */
    void (*log_init_stage)(const char* label);

    /* Core log sink: (level, message) */
    void (*core_log)(const char* level, const char* message);

    /* game.field — archive-manager request (ordinal 168) */
    bool archive_request_bound;
    intptr_t f_request_build_info_path;
    intptr_t f_request_data_path;
    intptr_t f_request_app_id_backed;
    intptr_t f_request_static_config;

    /* Controller-route state machine (105, 187–190, 1068) */
    bool controller_routes_bound;
    uint8_t (*svc_panel_visit_controller_routes)(uint8_t, ControllerRouteVisitorFn, void*);
    uint8_t (*svc_panel_set_controller_route_active)(uint8_t);
    void** var_root_ui;
    void* (*fn_ui_find_panel)(void*, const char*);
    const char* (*fn_string_lookup_by_key)(const char*, const char*, bool);
    void* (*fn_default_allocator)(void);
    void (*fn_controller_overlay_refresh)(void*, uint32_t);
    void (*fn_panel_focus)(void*);
    void (*fn_tab_bar_select_tab)(void*, int32_t, bool);
    void (*fn_controller_overlay_clear_tabs)(void*);
    void (*fn_controller_overlay_add_tab)(void*, int32_t);
    void (*fn_controller_overlay_add_custom_tab)(void*, const void*, const void*, void*);
    void (*fn_controller_overlay_set_tab_enabled)(void*, int32_t, bool);
    void (*fn_controller_overlay_show_active_tab_bar)(void*);
    void (*fn_uiswitcher_set_active_index)(void*, int32_t, bool);
    void (*fn_widget_unfocus)(void*);
    bool (*fn_widget_is_hovered)(void*);
    void (*fn_tab_bar_set_highlight)(void*, int32_t, bool);
    bool (*fn_panel_manager_open_panel)(int32_t, bool);
    void (*fn_panel_manager_close_panel)(int32_t, bool);
    void (*fn_ui_consume_message)(void);
    bool (*fn_ui_modal_blocked)(void);
    void* (*fn_focus_manager_get)(void);
    FieldBinding f_controller_overlay_refresh_arg;
    FieldBinding f_controller_overlay_dual_bg_frame;
    FieldBinding f_controller_overlay_switcher_tabs;
    FieldBinding f_widget_visible;
    FieldBinding f_ui_message_text;
    FieldBinding f_string_capacity;
    FieldBinding f_string_inline_buffer;
    FieldBinding f_uiswitcher_panels;
    FieldBinding f_uiswitcher_panel_count;
    FieldBinding f_uiswitcher_active_index;
    FieldBinding f_tab_bar_hovered_tab_index;
    FieldBinding f_tab_bar_tab_count;
    FieldBinding f_tab_bar_tab_enabled;
    FieldBinding f_focus_manager_text_input_active;
    FieldBinding f_input_event_action;
    FieldBinding f_input_event_is_repeat;
    ConstBinding c_string_inline_capacity;
    ConstBinding c_allocator_free_slot;
    ConstBinding c_ui_panel_inventory;
    ConstBinding c_ctrl_action_accept;
    ConstBinding c_ctrl_action_cancel;
    ConstBinding c_ctrl_action_prev_tab;
    ConstBinding c_ctrl_action_next_tab;
    ConstBinding c_ctrl_action_toggle_menu;
};

static NonameBindings g_nb{};
static ControllerRouteState g_route_state{};
static void (*g_overlay_tick)(void) = nullptr;

static void reset_controller_route_state() {
    g_route_state.route_open = false;
    g_route_state.injected_tab_idx = -1;
    g_route_state.stock_panel_count = 0;
    g_route_state.paired_inv_opened = false;
    g_route_state.last_switcher = nullptr;
    g_route_state.active_panel_name.clear();
    g_route_state.capacity_warned = false;
}

static void reset_per_game_state() {
    ol::cr::stash::reset_tab_tracking();
    reset_controller_route_state();
}

/* Once-only warnings: the exports run on several game threads. */
static std::atomic<bool> g_label_unbound_logged{false};
static std::atomic<bool> g_counter_unbound_logged{false};
static std::atomic<bool> g_address_unbound_logged{false};
static std::atomic<uint16_t> g_tcpip_host_port_override{0};
static std::atomic<uint32_t> g_tcpip_join_attempts{0};

/* ── Helper: get binding typed values ─────────────────────────────────── */

template<typename T>
static T get_slot(const ol_cr_bindings_t* b, const char* name) {
    return reinterpret_cast<T>(ol_cr_bindings_get_fn(b, name));
}

static void* get_var(const ol_cr_bindings_t* b, const char* name) {
    return ol_cr_bindings_get_var(b, name);
}

static intptr_t get_const(const ol_cr_bindings_t* b, const char* name) {
    return ol_cr_bindings_get_const(b, name);
}

static ConstBinding get_const_binding(const ol_cr_bindings_t* b, const char* name) {
    return ConstBinding{ol_cr_bindings_is_bound(b, name, OL_CR_BIND_CONST), get_const(b, name)};
}

static intptr_t get_field(const ol_cr_bindings_t* b, const char* name) {
    return ol_cr_bindings_get_field(b, name);
}

static FieldBinding get_field_binding(const ol_cr_bindings_t* b, const char* name) {
    return FieldBinding{ol_cr_bindings_is_bound(b, name, OL_CR_BIND_FIELD), get_field(b, name)};
}

static const char* missing_field(std::initializer_list<std::pair<const FieldBinding*, const char*>> fields) {
    for (const auto& f : fields)
        if (!f.first->bound) return f.second;
    return nullptr;
}

static char* at_offset(void* base, const FieldBinding& f) { return static_cast<char*>(base) + f.offset; }

template<typename T>
static T read_at(void* base, const FieldBinding& f) {
    T value;
    std::memcpy(&value, at_offset(base, f), sizeof(value));
    return value;
}

/* ── §2: Startup stages ─────────────────────────────────────────────── */

static void log_stage(const char* label) {
    if (g_nb.log_init_stage) {
        g_nb.log_init_stage(label);
    }
}

/* ── §3: Configuration exports ───────────────────────────────────────── */

static void NONAME_118(void* self, float value, int32_t mode) {
    try {
        if (g_nb.flag_startup_suppress && *g_nb.flag_startup_suppress)
            return;
        if (g_nb.slot_suppressed_118)
            g_nb.slot_suppressed_118(self, value, mode);
    } catch (...) {}
}

static intptr_t NONAME_119(intptr_t a, intptr_t b, intptr_t c) {
    try {
        if (g_nb.flag_startup_suppress && *g_nb.flag_startup_suppress)
            return 0;
        if (g_nb.slot_suppressed_119)
            return g_nb.slot_suppressed_119(a, b, c);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_120(intptr_t a, intptr_t b, intptr_t c) {
    try {
        if (g_nb.flag_startup_suppress && *g_nb.flag_startup_suppress)
            return 0;
        if (g_nb.slot_suppressed_120)
            return g_nb.slot_suppressed_120(a, b, c);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_195(intptr_t a, intptr_t b, intptr_t c) {
    try {
        if (g_nb.flag_startup_suppress && *g_nb.flag_startup_suppress)
            return 0;
        if (g_nb.slot_suppressed_195)
            return g_nb.slot_suppressed_195(a, b, c);
    } catch (...) {}
    return 0;
}

static void NONAME_101(void) {
    try {
        if (!g_nb.flag_cheatsettings_dirty || !*g_nb.flag_cheatsettings_dirty)
            return;
        if (g_nb.core_parse_cheatsettings)
            g_nb.core_parse_cheatsettings();
        *g_nb.flag_cheatsettings_dirty = false;
    } catch (...) {}
}

static void NONAME_123(void) {
    try {
        if (g_nb.core_parse_cheatsettings)
            g_nb.core_parse_cheatsettings();
    } catch (...) {}
}

/* The debug menu's "Save Cheat Settings" button does nothing. */
static void NONAME_124(void* /*scratch*/, void* /*job_data*/) {}

static void log_line(const char* level, const char* message) {
    if (g_nb.core_log) {
        g_nb.core_log(level, message);
        return;
    }
    std::fprintf(stderr, "[%s] %s\n", level, message);
}

static void log_unbound(const char* export_name, const char* binding) {
    char line[160];
    std::snprintf(line, sizeof(line), "%s: %s is unbound", export_name, binding);
    log_line("ERROR", line);
    (void)ol_cr_record(0, OL_CR_KIND_UNBOUND, binding, nullptr);
}

/* Paths that run on every call (death events, span cancels) report an unbound binding once per registration. */
static std::atomic<bool> g_span_unbound_logged{false};
static std::atomic<bool> g_death_unbound_logged{false};
static std::atomic<bool> g_dispatch_unbound_logged{false};
static std::atomic<bool> g_plugin_channel_logged{false};
static std::atomic<bool> g_server_receive_unbound_logged{false};
static std::atomic<bool> g_game_name_unbound_logged{false};

static void log_unbound_once(std::atomic<bool>& logged, const char* export_name, const char* binding) {
    if (!logged.exchange(true)) log_unbound(export_name, binding);
}

constexpr uintptr_t kPlatformModeMask = 3;
constexpr uintptr_t kPlatformModePc = 1;
constexpr uintptr_t kPlatformModeSteam = 0;
constexpr uintptr_t kPlatformModeSteamAlt = 3;

static uintptr_t* NONAME_125(void* ctx, uintptr_t* out) {
    if (!g_nb.fn_platform_factory) {
        log_line("ERROR", "PlatformFactory: game.fn.platform_factory is unbound; the platform mode is left unset");
        (void)ol_cr_record(125, OL_CR_KIND_UNBOUND, "game.fn.platform_factory", OL_CR_RETURN_ADDRESS());
        return out;
    }
    uintptr_t* result = g_nb.fn_platform_factory(ctx, out);
    try {
        if (!result) {
            log_line("ERROR", "PlatformFactory: the game factory returned no platform record");
            return result;
        }
        const auto mode = static_cast<unsigned>(*result & kPlatformModeMask);
        char line[128];
        if (mode == kPlatformModePc) {
            std::snprintf(line, sizeof(line), "PlatformFactory: mode %u (PC)", mode);
            log_line("INFO", line);
        } else if (mode == kPlatformModeSteam || mode == kPlatformModeSteamAlt) {
            std::snprintf(line, sizeof(line), "PlatformFactory: mode %u is Steam mode; Steam mode is not supported", mode);
            log_line("WARN", line);
        } else {
            std::snprintf(line, sizeof(line), "PlatformFactory: mode %u is unknown", mode);
            log_line("WARN", line);
        }
    } catch (...) {}
    return result;
}

/* ── §4: Locale exports ──────────────────────────────────────────────── */

constexpr uint32_t kLocaleNone = 0xFFFFFFFFu;
constexpr uint32_t kLocaleCount = 13;

/* A loader-config or launcher locale is used only when it names one of the game's locale indices. */
static bool valid_locale_index(int32_t index) {
    return index >= 0 && index < static_cast<int32_t>(kLocaleCount);
}

static int32_t resolve_locale_config(const char* code, const char* export_name, const char* key_name) {
    if (!code || !code[0]) return -1;
    if (!g_nb.fn_locale_code_to_index) {
        log_unbound(export_name, "game.fn.locale_code_to_index");
        return -1;
    }
    const int32_t index = g_nb.fn_locale_code_to_index(code);
    if (valid_locale_index(index)) return index;
    char line[192];
    std::snprintf(line, sizeof(line),
                  "%s: [d2rcore.locale] %s \"%.32s\" is not a game locale code; ignored",
                  export_name, key_name, code);
    log_line("WARN", line);
    return -1;
}

static int32_t resolve_text_locale_config(const char* export_name) {
    if (g_nb.settings_text_locale) {
        ol::cr::noname::LocaleCode code = g_nb.settings_text_locale();
        code.value[sizeof(code.value) - 1] = '\0';
        return resolve_locale_config(code.value, export_name, "text_locale");
    }
    return resolve_locale_config(g_nb.config_text_locale, export_name, "text_locale");
}

static int32_t resolve_audio_locale_config(const char* export_name) {
    if (g_nb.settings_audio_locale) {
        ol::cr::noname::LocaleCode code = g_nb.settings_audio_locale();
        code.value[sizeof(code.value) - 1] = '\0';
        return resolve_locale_config(code.value, export_name, "audio_locale");
    }
    return resolve_locale_config(g_nb.config_audio_locale, export_name, "audio_locale");
}

static std::atomic<int32_t> g_audio_only_preserved_text_locale{-1};

static intptr_t NONAME_111(uint32_t argc, void* argv, void* params) {
    if (!g_nb.fn_parse_launch_params) {
        log_unbound("ParseLaunchParams", "game.fn.parse_launch_params");
        return 0;
    }
    const intptr_t parsed = g_nb.fn_parse_launch_params(argc, argv, params);
    ol::cr::stash::apply_shared_tabs(params);
    try {
        if (params) {
            auto* bytes = static_cast<uint8_t*>(params);
            if (g_nb.f_launch_reset_offline_maps.bound && g_nb.settings_always_generate_new_maps) {
                uint8_t* p = bytes + g_nb.f_launch_reset_offline_maps.offset;
                if (*p == 0 && g_nb.settings_always_generate_new_maps()) *p = 1;
            }
            if (g_nb.f_launch_enable_respec.bound && g_nb.settings_player_enable_respec) {
                uint8_t* p = bytes + g_nb.f_launch_enable_respec.offset;
                if (*p == 0 && g_nb.settings_player_enable_respec()) *p = 1;
            }
            if (g_nb.f_launch_rotw_legacy_graphics.bound && g_nb.settings_rotw_legacy_graphics_keybind) {
                uint8_t* p = bytes + g_nb.f_launch_rotw_legacy_graphics.offset;
                if (*p == 0 && g_nb.settings_rotw_legacy_graphics_keybind()) *p = 1;
            }
        }
        const int32_t text_idx = resolve_text_locale_config("ParseLaunchParams");
        const int32_t audio_idx = resolve_audio_locale_config("ParseLaunchParams");
        g_audio_only_preserved_text_locale.store(-1, std::memory_order_release);
        if (text_idx >= 0 && g_nb.fn_set_text_locale) {
            g_nb.fn_set_text_locale(text_idx);
        }
        if (audio_idx >= 0 && g_nb.fn_set_audio_locale) {
            if (text_idx < 0 && g_nb.fn_set_text_locale) {
                int32_t preserved = -1;
                if (params && g_nb.f_launch_locale_code.bound && g_nb.fn_locale_code_to_index) {
                    const char* cli_loc = reinterpret_cast<const char*>(
                        static_cast<const uint8_t*>(params) + g_nb.f_launch_locale_code.offset);
                    if (cli_loc[0]) {
                        const int32_t cli_idx = g_nb.fn_locale_code_to_index(cli_loc);
                        if (valid_locale_index(cli_idx)) preserved = cli_idx;
                    }
                }
                if (preserved < 0 && g_nb.fn_text_locale) {
                    const int32_t cur_idx = static_cast<int32_t>(g_nb.fn_text_locale());
                    if (valid_locale_index(cur_idx)) preserved = cur_idx;
                }
                if (preserved < 0 && g_nb.fn_default_text_locale) {
                    const int32_t def_idx = g_nb.fn_default_text_locale();
                    if (valid_locale_index(def_idx)) preserved = def_idx;
                }
                if (preserved < 0) preserved = 0;
                g_audio_only_preserved_text_locale.store(preserved, std::memory_order_release);
                g_nb.fn_set_text_locale(preserved);
            }
            g_nb.fn_set_audio_locale(audio_idx);
        }
    } catch (...) {}
    return parsed;
}

static uint32_t NONAME_126(void) {
    try {
        const int32_t cfg = resolve_text_locale_config("TextLocale");
        if (cfg >= 0) return static_cast<uint32_t>(cfg);
        if (!g_nb.fn_text_locale) {
            log_unbound("TextLocale", "game.fn.text_locale");
            return kLocaleNone;
        }
        return g_nb.fn_text_locale();
    } catch (...) {}
    return kLocaleNone;
}

static uint32_t NONAME_127(void) {
    try {
        const int32_t cfg = resolve_audio_locale_config("AudioLocale");
        if (cfg >= 0) return static_cast<uint32_t>(cfg);
        if (!g_nb.fn_audio_locale) {
            log_unbound("AudioLocale", "game.fn.audio_locale");
            return kLocaleNone;
        }
        const uint32_t locale = g_nb.fn_audio_locale();
        return locale < kLocaleCount ? locale : kLocaleNone;
    } catch (...) {}
    return kLocaleNone;
}

static int32_t locale_override_index() {
    const int32_t cfg_idx = resolve_text_locale_config("ApplyTextLocale");
    if (cfg_idx >= 0) return cfg_idx;
    if (g_nb.fn_launcher_text_locale) {
        const int32_t index = g_nb.fn_launcher_text_locale();
        if (valid_locale_index(index)) return index;
    }
    return -1;
}

static void NONAME_132(int32_t index) {
    try {
        if (!g_nb.fn_set_text_locale) {
            log_unbound("ApplyTextLocale", "game.fn.set_text_locale");
            return;
        }
        const int32_t override_index = locale_override_index();
        if (override_index >= 0) {
            g_audio_only_preserved_text_locale.store(-1, std::memory_order_release);
            g_nb.fn_set_text_locale(override_index);
            return;
        }
        int32_t preserved = g_audio_only_preserved_text_locale.load(std::memory_order_acquire);
        if (preserved >= 0) {
            const int32_t audio_idx = resolve_audio_locale_config("ApplyTextLocale");
            if (audio_idx >= 0 && index == audio_idx) {
                if (g_audio_only_preserved_text_locale.compare_exchange_strong(
                        preserved, -1, std::memory_order_acq_rel)) {
                    g_nb.fn_set_text_locale(preserved);
                    return;
                }
            } else if (index != preserved) {
                g_audio_only_preserved_text_locale.store(-1, std::memory_order_release);
            }
        }
        g_nb.fn_set_text_locale(index);
    } catch (...) {}
}

static uint32_t NONAME_128(uint32_t /*locale*/) {
    return 1u;
}

static const char* NONAME_129(const char* /*locale*/) {
    try {
        static char buf[260];
        return buf;
    } catch (...) {}
    return nullptr;
}

static void NONAME_130(int32_t locale, void* callable) {
    try {
        if (!g_nb.fn_enumerate_language_pack) {
            log_unbound("EnumerateLanguagePack", "game.fn.enumerate_language_pack");
            return;
        }
        g_nb.fn_enumerate_language_pack(locale, callable);
    } catch (...) {}
}

static void NONAME_131(void) {
    /* Out-of-scope ordinal: no-op stub */
}

/* ── §5: CASC/TACT diagnostics wrappers ──────────────────────────────── */

template <class R, class... Args>
static R forward_required_slot(R (*slot)(Args...), const char* export_name, const char* binding,
                               Args... args) {
    if (!slot) {
        log_unbound(export_name, binding);
        return R{};
    }
    try {
        return slot(args...);
    } catch (...) {}
    return R{};
}

/* ── §2: Startup stage forwards ─────────────────────────────────────── */

/* Logs the stage, then forwards every argument to the bound game original and returns its result unchanged. */
template <class R, class... Args>
static R forward_stage(const char* label, R (*original)(Args...), const char* binding, Args... args) {
    try { log_stage(label); } catch (...) {}
    return forward_required_slot(original, label, binding, args...);
}

static intptr_t NONAME_106() {
    return forward_stage("UIExtensions", g_nb.fn_stage_ui_extensions, "game.fn.stage_ui_extensions");
}

static intptr_t NONAME_144(int32_t a, void* b) {
    return forward_stage("ConsoleAndPlugins", g_nb.fn_stage_console_and_plugins, "game.fn.stage_console_and_plugins", a, b);
}

static bool NONAME_145(void* a) {
    return forward_stage("MountArchives", g_nb.fn_stage_mount_archives, "game.fn.stage_mount_archives", a);
}

static bool NONAME_146(void* a) {
    return forward_stage("CommonDataOverlay", g_nb.fn_stage_common_data_overlay, "game.fn.stage_common_data_overlay", a);
}

static void* NONAME_147(void* a, int32_t b, void* c) {
    return forward_stage("FrontendLaunchTask", g_nb.fn_stage_frontend_launch_task, "game.fn.stage_frontend_launch_task", a, b, c);
}

static intptr_t NONAME_148(int32_t a, void* b) {
    return forward_stage("PlatformServices", g_nb.fn_stage_platform_services, "game.fn.stage_platform_services", a, b);
}

static intptr_t NONAME_149() {
    return forward_stage("NetworkInit", g_nb.fn_network_init, "game.fn.network_init");
}

static intptr_t NONAME_150(void* a, void* b) {
    return forward_stage("TaskManager", g_nb.fn_stage_task_manager, "game.fn.stage_task_manager", a, b);
}

static intptr_t NONAME_151(void* a) {
    return forward_stage("JobSystem", g_nb.fn_stage_job_system, "game.fn.stage_job_system", a);
}

static intptr_t NONAME_152() {
    return forward_stage("HuffmanTables", g_nb.fn_stage_huffman_tables, "game.fn.stage_huffman_tables");
}

static intptr_t NONAME_153() {
    return forward_stage("LanguageSettings", g_nb.fn_stage_language_settings, "game.fn.stage_language_settings");
}

static intptr_t NONAME_154(void* a, void* b) {
    return forward_stage("StartupAction", g_nb.fn_stage_startup_action, "game.fn.stage_startup_action", a, b);
}

static intptr_t NONAME_155(void* a, int32_t b, int32_t c) {
    return forward_stage("InputEvents", g_nb.fn_stage_input_events, "game.fn.stage_input_events", a, b, c);
}

static bool NONAME_156() {
    return forward_stage("UISystem", g_nb.fn_stage_ui_system, "game.fn.stage_ui_system");
}

static intptr_t NONAME_157() {
    return forward_stage("SoundTables", g_nb.fn_stage_sound_tables, "game.fn.stage_sound_tables");
}

static intptr_t NONAME_158() {
    return forward_stage("UIPanels", g_nb.fn_stage_ui_panels, "game.fn.stage_ui_panels");
}

static intptr_t NONAME_162() {
    return forward_stage("StringTables", g_nb.fn_stage_string_tables, "game.fn.stage_string_tables");
}

static int32_t NONAME_163(void* a, void* b) {
    return forward_stage("GraphicsContext", g_nb.fn_stage_graphics_context, "game.fn.stage_graphics_context", a, b);
}

static intptr_t NONAME_164(void* a) {
    const intptr_t result = forward_stage("RenderContext", g_nb.fn_stage_render_context, "game.fn.stage_render_context", a);
    try { ol_cr_noname_apply_rotw_legacy_graphics_keybind(); } catch (...) {}
    return result;
}

static intptr_t NONAME_204() {
    return forward_stage("Shutdown", g_nb.fn_stage_shutdown, "game.fn.stage_shutdown");
}

static_assert(std::is_same_v<decltype(NONAME_106), noname_abi::stage::UiExtensions>);
static_assert(std::is_same_v<decltype(NONAME_144), noname_abi::stage::ConsoleAndPlugins>);
static_assert(std::is_same_v<decltype(NONAME_145), noname_abi::stage::MountArchives>);
static_assert(std::is_same_v<decltype(NONAME_146), noname_abi::stage::CommonDataOverlay>);
static_assert(std::is_same_v<decltype(NONAME_147), noname_abi::stage::FrontendLaunchTask>);
static_assert(std::is_same_v<decltype(NONAME_148), noname_abi::stage::PlatformServices>);
static_assert(std::is_same_v<decltype(NONAME_149), noname_abi::stage::NetworkInit>);
static_assert(std::is_same_v<decltype(NONAME_150), noname_abi::stage::TaskManager>);
static_assert(std::is_same_v<decltype(NONAME_151), noname_abi::stage::JobSystem>);
static_assert(std::is_same_v<decltype(NONAME_152), noname_abi::stage::HuffmanTables>);
static_assert(std::is_same_v<decltype(NONAME_153), noname_abi::stage::LanguageSettings>);
static_assert(std::is_same_v<decltype(NONAME_154), noname_abi::stage::StartupAction>);
static_assert(std::is_same_v<decltype(NONAME_155), noname_abi::stage::InputEvents>);
static_assert(std::is_same_v<decltype(NONAME_156), noname_abi::stage::UiSystem>);
static_assert(std::is_same_v<decltype(NONAME_157), noname_abi::stage::SoundTables>);
static_assert(std::is_same_v<decltype(NONAME_158), noname_abi::stage::UiPanels>);
static_assert(std::is_same_v<decltype(NONAME_162), noname_abi::stage::StringTables>);
static_assert(std::is_same_v<decltype(NONAME_163), noname_abi::stage::GraphicsContext>);
static_assert(std::is_same_v<decltype(NONAME_164), noname_abi::stage::RenderContext>);
static_assert(std::is_same_v<decltype(NONAME_204), noname_abi::stage::Shutdown>);

static int32_t NONAME_100(int32_t a, void* b, void* c) {
    try { log_stage("MainInit"); } catch (...) {}
    try { ol_cr_session_boot_debug_policy(); } catch (...) {}
    return forward_required_slot(g_nb.fn_client_main_loop, "MainInit", "game.fn.client_main_loop", a, b, c);
}

static intptr_t NONAME_165(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    return forward_required_slot(g_nb.slot_casc_file_manager, "CASCFileManager",
                                 "game.slot.casc_file_manager", a, b, c, d);
}

static intptr_t NONAME_166(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    return forward_required_slot(g_nb.slot_casc_prefetch_summary, "CASCPrefetchSummary",
                                 "game.slot.casc_prefetch_summary", a, b, c, d);
}

static intptr_t NONAME_167(intptr_t a, intptr_t b, intptr_t c, intptr_t d, void* e) {
    try {
        if (g_nb.slot_casc_fetch_keep)
            return g_nb.slot_casc_fetch_keep(a, b, c, d, e);
    } catch (...) {}
    return 0;
}

// A request path field: character pointer, then length.
struct RequestPath {
    const char* data;
    size_t size;
};

constexpr char kBuildInfoName[] = ".build.info";
constexpr char kBuildConfigName[] = ".build.config";
constexpr size_t kProbePathCapacity = 1024;
constexpr size_t kMaxDataPathLength = kProbePathCapacity - 1 - sizeof(kBuildConfigName);

static RequestPath read_request_path(const uint8_t* request, intptr_t offset) {
    RequestPath p{};
    std::memcpy(&p, request + offset, sizeof(p));
    return p;
}

static bool ends_with_build_info(const RequestPath& path) {
    const size_t n = sizeof(kBuildInfoName) - 1;
    if (!path.data || path.size < n) return false;
    const char* tail = path.data + path.size - n;
    for (size_t i = 0; i < n; ++i) {
        const auto lower = static_cast<char>(std::tolower(static_cast<unsigned char>(tail[i])));
        if (lower != kBuildInfoName[i]) return false;
    }
    return true;
}

static bool static_build_config_present(const RequestPath& data_path) {
    if (!data_path.data || data_path.size == 0 || data_path.size > kMaxDataPathLength) return false;
    std::string probe(data_path.data, data_path.size);
    if (probe.back() != '/' && probe.back() != '\\') probe += '/';
    probe += kBuildConfigName;
    std::error_code ec;
    const auto status = std::filesystem::status(probe, ec);
    return !ec && std::filesystem::exists(status) && !std::filesystem::is_directory(status);
}

static intptr_t NONAME_168(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    auto* request = reinterpret_cast<uint8_t*>(a);
    bool selected = false;
    bool static_config = false;
    if (request && !g_nb.archive_request_bound) {
        log_line("ERROR", "CASCArchiveManagerInit: the archive request fields are unbound; storage left as requested");
        (void)ol_cr_record(168, OL_CR_KIND_UNBOUND, "game.field.archive_request.*", OL_CR_RETURN_ADDRESS());
    } else if (request &&
               ends_with_build_info(read_request_path(request, g_nb.f_request_build_info_path))) {
        static_config = static_build_config_present(read_request_path(request, g_nb.f_request_data_path));
        request[g_nb.f_request_app_id_backed] = 1;
        request[g_nb.f_request_static_config] = static_config ? 1 : 0;
        selected = true;
        log_line("INFO", static_config ? "CASCArchiveManagerInit: storage app-id backed with static build config"
                                       : "CASCArchiveManagerInit: storage app-id backed (no static build config)");
    }
    intptr_t result = 0;
    try {
        if (g_nb.slot_casc_archive_init)
            result = g_nb.slot_casc_archive_init(a, b, c, d);
    } catch (...) {}
    if (selected && static_config) request[g_nb.f_request_app_id_backed] = 0;
    return result;
}

static intptr_t NONAME_169(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_residency)
            return g_nb.slot_casc_residency(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_170(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_materialize)
            return g_nb.slot_casc_materialize(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_171(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_progress_cb)
            return g_nb.slot_casc_progress_cb(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_172(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_prefetch_cb)
            return g_nb.slot_casc_prefetch_cb(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_173(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_index_manifest)
            return g_nb.slot_casc_index_manifest(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_174(intptr_t a, intptr_t b, intptr_t c, intptr_t d, int32_t e) {
    try {
        if (g_nb.slot_casc_metadata_batch)
            return g_nb.slot_casc_metadata_batch(a, b, c, d, e);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_175(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_selected_files)
            return g_nb.slot_casc_selected_files(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_176(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e) {
    try {
        if (g_nb.slot_casc_make_resident_req)
            return g_nb.slot_casc_make_resident_req(a, b, c, d, e);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_177(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_make_resident_wait)
            return g_nb.slot_casc_make_resident_wait(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_178(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_resolve_metadata)
            return g_nb.slot_casc_resolve_metadata(a, b, c, d);
    } catch (...) {}
    return 0;
}

static intptr_t NONAME_179(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    return forward_required_slot(g_nb.slot_casc_tvfs_parse, "CASCTVFSParse", "game.slot.casc_tvfs_parse",
                                 a, b, c, d);
}

static intptr_t NONAME_180(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_file_manifest)
            return g_nb.slot_casc_file_manifest(a, b, c, d);
    } catch (...) {}
    return 0;
}

/* The game's fifth argument is a byte on the stack; the slot reads it the same way. */
static intptr_t NONAME_181(intptr_t a, intptr_t b, intptr_t c, intptr_t d, uint8_t e) {
    return forward_required_slot(g_nb.slot_casc_open_tact, "CASCOpenTactPath", "game.slot.casc_open_tact",
                                 a, b, c, d, e);
}

static intptr_t NONAME_182(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_casc_file_lookup)
            return g_nb.slot_casc_file_lookup(a, b, c, d);
    } catch (...) {}
    return 0;
}

/* ── §6: Excel/archive exports ───────────────────────────────────────── */

static void NONAME_122(uint32_t mode, void* name, void* out) {
    try {
        if (g_nb.slot_excel_read_archive)
            g_nb.slot_excel_read_archive(mode, name, out);
    } catch (...) {}
}

static void* NONAME_133(const char* path, bool flag) {
    return forward_required_slot(g_nb.slot_archive_open, "TLSArchiveOpen", "game.slot.archive_open", path, flag);
}

static void* NONAME_134(const char* name, bool flag) {
    return forward_required_slot(g_nb.slot_archive_lookup, "ArchiveLookup", "game.slot.archive_lookup", name, flag);
}

static_assert(std::is_same_v<decltype(NONAME_100), ol::cr::noname_abi::MainInit>);
static_assert(std::is_same_v<decltype(NONAME_133), ol::cr::noname_abi::TlsArchiveOpen>);
static_assert(std::is_same_v<decltype(NONAME_134), ol::cr::noname_abi::ArchiveLookup>);

static void* NONAME_160(const char* path) {
    return forward_required_slot(g_nb.slot_archive_open_logged, "ArchiveOpenLogged",
                                 "game.slot.archive_open_logged", path);
}

static void* NONAME_183(void* out, uintptr_t flags, void* source) {
    if (!g_nb.fn_table_bin_build) {
        log_unbound("TableBinBuild", "game.fn.table_bin_build");
        return nullptr;
    }
    return g_nb.fn_table_bin_build(out, flags, source);
}

// 219 returns a Win32 error code, 0 for success, as the game's write routine does.
constexpr uint32_t kErrorSuccess = 0;
constexpr uint32_t kErrorInvalidFunction = 1;
constexpr uint32_t kErrorInvalidParameter = 0x57;
constexpr uint32_t kErrorFileTooLarge = 0xDF;

static uint32_t capture_failed(uint32_t error) {
    *g_nb.tls_capture_ok = false;
    return error;
}

static uint32_t capture_write(const void* buffer, uint32_t size, uint32_t* written) {
    if (!g_nb.tls_capture_buffer || !g_nb.tls_capture_limit || !g_nb.tls_capture_offset || !g_nb.tls_capture_ok)
        return kErrorInvalidFunction;
    if (!written) return capture_failed(kErrorInvalidParameter);
    *written = 0;
    if (size != 0 && !buffer) return capture_failed(kErrorInvalidParameter);
    const uint32_t offset = *g_nb.tls_capture_offset;
    const uint32_t limit = *g_nb.tls_capture_limit;
    if (offset > limit || size > limit - offset) return capture_failed(kErrorFileTooLarge);
    if (size != 0) {
        std::memcpy(*g_nb.tls_capture_buffer + offset, buffer, size);
        *g_nb.tls_capture_offset = offset + size;
    }
    *written = size;
    return kErrorSuccess;
}

static uint32_t NONAME_219(void* const* handle, const void* buffer, uint32_t size, uint32_t* written) {
    try {
        if (handle && g_nb.tls_capture_mode && *g_nb.tls_capture_mode &&
            g_nb.tls_capture_handle && *handle == *g_nb.tls_capture_handle)
            return capture_write(buffer, size, written);
        if (g_nb.slot_write_original)
            return g_nb.slot_write_original(handle, buffer, size, written);
    } catch (...) {}
    return kErrorInvalidFunction;
}

/* ── §7: Console and input ───────────────────────────────────────────── */

static void NONAME_104(void) {
    try {
        /* Console frame: drain debug queues */
        for (int q = 0; q < 2; ++q) {
            uint32_t dropped = 0;
            if (g_nb.dbg_queue_take_dropped)
                dropped = g_nb.dbg_queue_take_dropped(q);
            if (g_nb.dbg_queue_pop_oldest) {
                char buf[1024];
                while (g_nb.dbg_queue_pop_oldest(q, buf, sizeof(buf))) {
                    if (g_nb.console_print_line)
                        g_nb.console_print_line(buf, q == 0 ? 0xFFFFFF : 0xFF8080);
                }
            }
            if (dropped > 0 && g_nb.console_print_line) {
                char msg[128];
                std::snprintf(msg, sizeof(msg), "[%u messages dropped]", dropped);
                g_nb.console_print_line(msg, 0xFFFF00);
            }
        }

        /* Poll input keys */
        if (g_nb.get_async_key_state) {
            if (g_nb.get_async_key_state(0x1B) && g_nb.console_close)
                g_nb.console_close();
            if (g_nb.get_async_key_state(0x09) && g_nb.console_tab_complete)
                g_nb.console_tab_complete();
            if (g_nb.get_async_key_state(0x26) && g_nb.console_scroll_up)
                g_nb.console_scroll_up();
            if (g_nb.get_async_key_state(0x28) && g_nb.console_scroll_down)
                g_nb.console_scroll_down();
        }
    } catch (...) {}
}

static void NONAME_121(int32_t msg_id, void (*handler)(void)) {
    try {
        if (!g_nb.fn_register_input_handler) {
            log_unbound("RegisterInputHandler", "game.fn.register_input_handler");
            return;
        }
        g_nb.fn_register_input_handler(msg_id, handler);
    } catch (...) {}
}

static uint32_t NONAME_159(void* message) {
    if (!g_nb.fn_key_down) {
        log_unbound("OnKeyDown", "game.fn.key_down");
        return 0;
    }
    return g_nb.fn_key_down(message);
}

static intptr_t NONAME_196(void* message) {
    if (!g_nb.fn_key_up) {
        log_unbound("OnKeyRelease", "game.fn.key_up");
        return 0;
    }
    return g_nb.fn_key_up(message);
}

static const char* const kEmptyText = "";

static constexpr uint32_t kKeybindPanelEventCaptureState = 0u;
static constexpr uint32_t kKeybindPanelEventResetDefaults = 1u;
static constexpr uint32_t kKeybindPanelEventSaveCustomDefaults = 2u;
static constexpr uint32_t kKeybindPanelEventRestoreCustomDefaults = 3u;
static constexpr uint32_t kKeybindPanelEventDeleteCustomDefaults = 4u;
static constexpr int32_t kDefaultKeybindActionNone = 0x45;
static constexpr size_t kDefaultUiMessageNameSize = 64u;

static bool read_ui_message_name(const void* message, const FieldBinding& field, size_t max_len,
                                 std::string_view& out) {
    const char* ptr = static_cast<const char*>(message) + field.offset;
    const void* nul = std::memchr(ptr, '\0', max_len);
    if (!nul) return false;
    out = std::string_view(ptr, static_cast<size_t>(static_cast<const char*>(nul) - ptr));
    return true;
}

static void NONAME_198(void* panel, const void* message) {
    try {
        if (!g_nb.fn_keybind_panel_on_message) {
            log_unbound("KeyBindPanelMessage", "game.fn.keybind_panel_on_message");
            return;
        }
        if (g_nb.core_keybind_panel_event && panel && message &&
            g_nb.f_ui_message_target.bound && g_nb.f_ui_message_command.bound) {
            const size_t name_size = (g_nb.c_ui_message_name_size.bound && g_nb.c_ui_message_name_size.value >= 32)
                ? static_cast<size_t>(g_nb.c_ui_message_name_size.value)
                : kDefaultUiMessageNameSize;
            std::string_view target;
            std::string_view command;
            if (read_ui_message_name(message, g_nb.f_ui_message_target, name_size, target) &&
                read_ui_message_name(message, g_nb.f_ui_message_command, name_size, command) &&
                target == "KeyBindingPanelMessage") {
                if (command == "ResetToClassicDefaults" || command == "ResetToResurrectedDefaults") {
                    g_nb.core_keybind_panel_event(kKeybindPanelEventResetDefaults, 0u);
                } else if (command == "ResetToCustomDefaults") {
                    g_nb.core_keybind_panel_event(kKeybindPanelEventRestoreCustomDefaults, 0u);
                } else if (command == "SaveCustomDefaults" || command == "SaveCustomDefaultsConfirm") {
                    g_nb.core_keybind_panel_event(kKeybindPanelEventSaveCustomDefaults, 0u);
                } else if (command == "DeleteCustomDefaultsConfirm") {
                    g_nb.core_keybind_panel_event(kKeybindPanelEventDeleteCustomDefaults, 0u);
                }
            }
        }
        g_nb.fn_keybind_panel_on_message(panel, message);
        if (g_nb.core_keybind_panel_event && panel && g_nb.f_keybind_panel_rebind_action.bound) {
            const int32_t action_none = g_nb.c_keybind_action_none.bound
                ? static_cast<int32_t>(g_nb.c_keybind_action_none.value)
                : kDefaultKeybindActionNone;
            const int32_t active = read_at<int32_t>(panel, g_nb.f_keybind_panel_rebind_action);
            g_nb.core_keybind_panel_event(kKeybindPanelEventCaptureState, active != action_none ? 1u : 0u);
        }
    } catch (...) {}
}

/* Negative action ids belong to plugins when core.keybind.* is bound. */
static bool NONAME_199(int32_t action, int32_t slot, uint32_t key, const char** err_out) {
    try {
        if (action < 0 && g_nb.core_keybind_assign) {
            return g_nb.core_keybind_assign(action, slot, key, err_out) != 0;
        }
        if (!g_nb.fn_keybind_assign) {
            log_unbound("KeyBindAssign", "game.fn.keybind_assign");
            return false;
        }
        return g_nb.fn_keybind_assign(action, slot, key);
    } catch (...) {}
    return false;
}

static bool NONAME_200(int32_t action, int32_t slot) {
    try {
        if (action < 0 && g_nb.core_keybind_clear) {
            return g_nb.core_keybind_clear(action, slot) != 0;
        }
        if (!g_nb.fn_keybind_clear) {
            log_unbound("KeyBindClear", "game.fn.keybind_clear");
            return false;
        }
        return g_nb.fn_keybind_clear(action, slot);
    } catch (...) {}
    return false;
}

/* The game reads the string, so a failure still returns a valid empty one. */
static const char* NONAME_201(int32_t action) {
    try {
        if (action < 0 && g_nb.core_keybind_action_name) {
            const char* name = g_nb.core_keybind_action_name(action);
            return name ? name : kEmptyText;
        }
        if (!g_nb.fn_keybind_action_name) {
            log_unbound("KeyBindActionName", "game.fn.keybind_action_name");
            return kEmptyText;
        }
        return g_nb.fn_keybind_action_name(action);
    } catch (...) {}
    return kEmptyText;
}

static const char* NONAME_202(int32_t action, int32_t slot, bool flag) {
    try {
        if (action < 0 && g_nb.core_keybind_key_text) {
            const char* text = g_nb.core_keybind_key_text(action, slot);
            return text ? text : kEmptyText;
        }
        if (!g_nb.fn_keybind_key_text) {
            log_unbound("KeyBindKeyText", "game.fn.keybind_key_text");
            return kEmptyText;
        }
        return g_nb.fn_keybind_key_text(action, slot, flag);
    } catch (...) {}
    return kEmptyText;
}

static bool NONAME_203(int32_t action, int32_t slot) {
    try {
        if (action < 0 && g_nb.core_keybind_is_bound) {
            return g_nb.core_keybind_is_bound(action, slot) != 0;
        }
        if (!g_nb.fn_keybind_is_bound) {
            log_unbound("KeyBindIsBound", "game.fn.keybind_is_bound");
            return false;
        }
        return g_nb.fn_keybind_is_bound(action, slot);
    } catch (...) {}
    return false;
}

/* ── §8: UI exports ──────────────────────────────────────────────────── */

static std::string normalize_resource_path(const char* raw) {
    std::string out;
    if (!raw)
        return out;
    out.reserve(std::strlen(raw) + 5);
    for (const char* p = raw; *p != '\0'; ++p) {
        const unsigned char uc = static_cast<unsigned char>(*p);
        out.push_back(uc == '\\' ? '/' : static_cast<char>(std::tolower(uc)));
    }
    const size_t first = out.find_first_not_of('/');
    out.erase(0, first == std::string::npos ? out.size() : first);
    if (out.rfind("global/", 0) == 0 || out.rfind("local/", 0) == 0 || out.rfind("hd/", 0) == 0) {
        out.insert(0, "data/");
    }
    return out;
}

static bool probe_plugin_resource(const std::string& path, size_t* out_size = nullptr) {
    size_t size = 0;
    const int32_t status = g_nb.core_read_plugin_resource(path.c_str(), nullptr, 0, &size);
    if (status == 0 || status == -8) {
        if (out_size)
            *out_size = size;
        return true;
    }
    return false;
}

static bool NONAME_102(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.core_read_plugin_resource && a != 0) {
            const char* raw = *reinterpret_cast<const char* const*>(a);
            if (raw && raw[0] != '\0') {
                const std::string norm = normalize_resource_path(raw);
                if (!norm.empty()) {
                    const bool is_json = norm.size() >= 5 && norm.compare(norm.size() - 5, 5, ".json") == 0;
                    if (is_json) {
                        const std::string cand = norm.rfind("data/", 0) == 0 ? norm : "data/global/ui/layouts/" + norm;
                        if (probe_plugin_resource(cand))
                            return true;
                    } else if (probe_plugin_resource("data/global/ui/layouts/" + norm + "hd.json") ||
                               probe_plugin_resource("data/global/ui/layouts/" + norm + ".json")) {
                        return true;
                    }
                }
            }
        }
        if (g_nb.slot_load_panel)
            return g_nb.slot_load_panel(a, b, c, d);
    } catch (...) {}
    return false;
}

static bool NONAME_105(intptr_t a, intptr_t b, intptr_t c, intptr_t d);

static bool read_plugin_resource_string(const std::string& path, std::string& out) {
    size_t size = 0;
    if (!probe_plugin_resource(path, &size)) return false;
    std::string buf(size, '\0');
    size_t read_size = 0;
    int32_t status = g_nb.core_read_plugin_resource(
        path.c_str(), buf.empty() ? nullptr : buf.data(), buf.size(), &read_size);
    if (status == -8) {
        buf.resize(read_size);
        read_size = 0;
        status = g_nb.core_read_plugin_resource(
            path.c_str(), buf.empty() ? nullptr : buf.data(), buf.size(), &read_size);
    }
    if (status != 0) return false;
    buf.resize(read_size);
    out = std::move(buf);
    return true;
}

static bool is_ascii_ws(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static size_t skip_ws_and_comments(std::string_view s, size_t pos) {
    while (pos < s.size()) {
        while (pos < s.size() && is_ascii_ws(s[pos])) ++pos;
        if (pos + 1 < s.size() && s[pos] == '/' && s[pos + 1] == '/') {
            pos += 2;
            while (pos < s.size() && s[pos] != '\n') ++pos;
            if (pos < s.size()) ++pos;
            continue;
        }
        if (pos + 1 < s.size() && s[pos] == '/' && s[pos + 1] == '*') {
            pos += 2;
            const size_t end = s.find("*/", pos);
            pos = (end == std::string_view::npos) ? s.size() : end + 2;
            continue;
        }
        break;
    }
    return pos;
}

static size_t skip_json_string(std::string_view s, size_t pos) {
    if (pos >= s.size() || s[pos] != '"') return std::string_view::npos;
    ++pos;
    while (pos < s.size()) {
        if (s[pos] == '\\') {
            pos += (pos + 1 < s.size()) ? 2u : 1u;
        } else if (s[pos] == '"') {
            return pos + 1;
        } else {
            ++pos;
        }
    }
    return std::string_view::npos;
}

static size_t find_matching_bracket(std::string_view s, size_t open_pos, char open_ch, char close_ch) {
    size_t pos = open_pos + 1;
    int depth = 1;
    while (pos < s.size()) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= s.size()) break;
        if (s[pos] == '"') {
            pos = skip_json_string(s, pos);
            if (pos == std::string_view::npos) return std::string_view::npos;
            continue;
        }
        if (s[pos] == open_ch) {
            ++depth;
            ++pos;
        } else if (s[pos] == close_ch) {
            if (--depth == 0) return pos;
            ++pos;
        } else {
            ++pos;
        }
    }
    return std::string_view::npos;
}

static char last_significant_char_in_range(std::string_view s, size_t open_pos, size_t close_pos, char open_ch) {
    char last = open_ch;
    size_t pos = open_pos + 1;
    while (pos < close_pos) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= close_pos) break;
        if (s[pos] == '"') {
            const size_t next = skip_json_string(s, pos);
            if (next == std::string_view::npos || next > close_pos) break;
            last = '"';
            pos = next;
        } else {
            last = s[pos];
            ++pos;
        }
    }
    return last;
}

/* Relaxed-JSON splice tolerating comments and trailing commas in mod-authored layouts. */
static bool splice_child_layouts(std::string_view parent, const std::vector<std::string>& children, std::string& out) {
    if (children.empty()) return false;
    size_t pos = 0;
    if (parent.size() >= 3 &&
        static_cast<unsigned char>(parent[0]) == 0xEF &&
        static_cast<unsigned char>(parent[1]) == 0xBB &&
        static_cast<unsigned char>(parent[2]) == 0xBF) {
        pos = 3;
    }
    pos = skip_ws_and_comments(parent, pos);
    if (pos >= parent.size() || parent[pos] != '{') return false;
    const size_t root_open = pos;
    const size_t root_close = find_matching_bracket(parent, root_open, '{', '}');
    if (root_close == std::string_view::npos) return false;

    auto join_children = [&](std::string& dst) {
        for (size_t i = 0; i < children.size(); ++i) {
            if (i > 0) dst.append(", ");
            dst.append(children[i]);
        }
    };

    pos = root_open + 1;
    while (pos < root_close) {
        pos = skip_ws_and_comments(parent, pos);
        if (pos >= root_close) break;
        if (parent[pos] == ',') {
            ++pos;
            continue;
        }
        if (parent[pos] == '{') {
            pos = find_matching_bracket(parent, pos, '{', '}');
            if (pos == std::string_view::npos) return false;
            ++pos;
            continue;
        }
        if (parent[pos] == '[') {
            pos = find_matching_bracket(parent, pos, '[', ']');
            if (pos == std::string_view::npos) return false;
            ++pos;
            continue;
        }
        if (parent[pos] != '"') {
            ++pos;
            continue;
        }
        const size_t str_end = skip_json_string(parent, pos);
        if (str_end == std::string_view::npos || str_end > root_close) return false;
        const std::string_view key = parent.substr(pos + 1, str_end - pos - 2);
        pos = skip_ws_and_comments(parent, str_end);
        if (pos >= root_close || parent[pos] != ':') continue;
        pos = skip_ws_and_comments(parent, pos + 1);
        if (pos >= root_close) break;

        if (key == "children" && parent[pos] == '[') {
            const size_t arr_open = pos;
            const size_t arr_close = find_matching_bracket(parent, arr_open, '[', ']');
            if (arr_close == std::string_view::npos || arr_close > root_close) return false;
            const char last = last_significant_char_in_range(parent, arr_open, arr_close, '[');
            std::string insert;
            if (last != '[' && last != ',') insert.append(", ");
            join_children(insert);
            out.reserve(parent.size() + insert.size());
            out.assign(parent.data(), arr_close);
            out.append(insert);
            out.append(parent.data() + arr_close, parent.size() - arr_close);
            return true;
        }

        if (parent[pos] == '{') {
            pos = find_matching_bracket(parent, pos, '{', '}');
            if (pos == std::string_view::npos) return false;
            ++pos;
        } else if (parent[pos] == '[') {
            pos = find_matching_bracket(parent, pos, '[', ']');
            if (pos == std::string_view::npos) return false;
            ++pos;
        } else if (parent[pos] == '"') {
            pos = skip_json_string(parent, pos);
            if (pos == std::string_view::npos) return false;
        } else {
            while (pos < root_close && parent[pos] != ',' && !is_ascii_ws(parent[pos]) &&
                   !(pos + 1 < root_close && parent[pos] == '/' &&
                     (parent[pos + 1] == '/' || parent[pos + 1] == '*'))) {
                ++pos;
            }
        }
    }

    const char last = last_significant_char_in_range(parent, root_open, root_close, '{');
    std::string insert;
    if (last != '{' && last != ',') insert.append(", ");
    insert.append("\"children\": [");
    join_children(insert);
    insert.push_back(']');
    out.reserve(parent.size() + insert.size());
    out.assign(parent.data(), root_close);
    out.append(insert);
    out.append(parent.data() + root_close, parent.size() - root_close);
    return true;
}

static bool match_child_layout_target(const std::string& norm, uint32_t& out_stock_panel, uint8_t& out_controller) {
    /* D2RL::Panels::StockPanel::PlayerInventory == 1 (Unknown == 0). */
    constexpr uint32_t kStockPanelPlayerInventory = 1u;
    if (norm == "data/global/ui/layouts/playerinventoryoriginallayouthd.json" ||
        norm == "data/global/ui/layouts/playerinventoryexpansionlayouthd.json") {
        out_stock_panel = kStockPanelPlayerInventory;
        out_controller = 0u;
        return true;
    }
    if (norm == "data/global/ui/layouts/controller/playerinventoryoriginallayouthd.json" ||
        norm == "data/global/ui/layouts/controller/playerinventoryexpansionlayouthd.json") {
        out_stock_panel = kStockPanelPlayerInventory;
        out_controller = 1u;
        return true;
    }
    return false;
}

static std::string_view trim_bom_and_ws(std::string_view s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    while (!s.empty() && is_ascii_ws(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_ascii_ws(s.back())) s.remove_suffix(1);
    return s;
}

static bool NONAME_103(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.core_read_plugin_resource && g_nb.slot_build_layout && a != 0 && b != 0) {
            const char* raw = *reinterpret_cast<const char* const*>(b);
            if (raw && raw[0] != '\0') {
                const std::string norm = normalize_resource_path(raw);
                std::string buf;
                if (!norm.empty() && read_plugin_resource_string(norm, buf)) {
                    return NONAME_105(
                        a,
                        reinterpret_cast<intptr_t>(buf.data()),
                        static_cast<intptr_t>(buf.size()),
                        reinterpret_cast<intptr_t>(norm.c_str()));
                }
            }
        }
        if (g_nb.slot_load_controller_layout)
            return g_nb.slot_load_controller_layout(a, b, c, d);
    } catch (...) {}
    return false;
}

static bool is_controller_overlay_layout(const std::string& norm) {
    return norm == "data/global/ui/layouts/controller/controlleroverlayhd.json" ||
           norm == "data/global/ui/layouts/controller/controlleroverlaylayouthd.json";
}

static bool is_controller_main_menu_layout(const std::string& norm) {
    return norm == "data/global/ui/layouts/controller/mainmenupanelhd.json";
}

static bool parse_nonneg_int(std::string_view token, int32_t& out) {
    if (token.empty()) return false;
    int64_t val = 0;
    for (char ch : token) {
        if (ch < '0' || ch > '9') return false;
        val = val * 10 + (ch - '0');
        if (val > 1000000) return false;
    }
    out = static_cast<int32_t>(val);
    return true;
}

static bool find_direct_tab_count(std::string_view s, size_t obj_open, size_t obj_close,
                                  size_t& out_start, size_t& out_end, int32_t& out_val) {
    size_t pos = obj_open + 1;
    while (pos < obj_close) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= obj_close) break;
        if (s[pos] == ',') {
            ++pos;
            continue;
        }
        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] != '"') {
            ++pos;
            continue;
        }
        const size_t key_end = skip_json_string(s, pos);
        if (key_end == std::string_view::npos || key_end > obj_close) return false;
        const std::string_view key = s.substr(pos + 1, key_end - pos - 2);
        pos = skip_ws_and_comments(s, key_end);
        if (pos >= obj_close || s[pos] != ':') continue;
        pos = skip_ws_and_comments(s, pos + 1);
        if (pos >= obj_close) break;

        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '"') {
            const size_t end = skip_json_string(s, pos);
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end;
        } else {
            const size_t val_start = pos;
            while (pos < obj_close && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
                   !is_ascii_ws(s[pos]) &&
                   !(pos + 1 < obj_close && s[pos] == '/' &&
                     (s[pos + 1] == '/' || s[pos + 1] == '*'))) {
                ++pos;
            }
            if (pos == val_start) {
                ++pos;
                continue;
            }
            if (key == "tabCount" && parse_nonneg_int(s.substr(val_start, pos - val_start), out_val)) {
                out_start = val_start;
                out_end = pos;
                return true;
            }
        }
    }
    return false;
}

static bool find_switcher_tab_count_in_object(std::string_view s, size_t obj_open, size_t obj_close,
                                              int depth, size_t& out_start, size_t& out_end,
                                              int32_t& out_val) {
    if (depth > 32) return false;
    bool is_switcher_tabs = false;
    bool has_fields = false;
    size_t fields_open = 0;
    size_t fields_close = 0;
    bool has_direct = false;
    size_t direct_start = 0;
    size_t direct_end = 0;
    int32_t direct_val = 0;
    std::vector<std::pair<size_t, size_t>> child_arrays;

    size_t pos = obj_open + 1;
    while (pos < obj_close) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= obj_close) break;
        if (s[pos] == ',') {
            ++pos;
            continue;
        }
        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] != '"') {
            ++pos;
            continue;
        }
        const size_t key_end = skip_json_string(s, pos);
        if (key_end == std::string_view::npos || key_end > obj_close) return false;
        const std::string_view key = s.substr(pos + 1, key_end - pos - 2);
        pos = skip_ws_and_comments(s, key_end);
        if (pos >= obj_close || s[pos] != ':') continue;
        pos = skip_ws_and_comments(s, pos + 1);
        if (pos >= obj_close) break;

        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            if (key == "fields") {
                has_fields = true;
                fields_open = pos;
                fields_close = end;
            }
            pos = end + 1;
        } else if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            if (key == "children") {
                child_arrays.emplace_back(pos, end);
            }
            pos = end + 1;
        } else if (s[pos] == '"') {
            const size_t end = skip_json_string(s, pos);
            if (end == std::string_view::npos || end > obj_close) return false;
            if (key == "name" && s.substr(pos + 1, end - pos - 2) == "UISwitcherTabs") {
                is_switcher_tabs = true;
            }
            pos = end;
        } else {
            const size_t val_start = pos;
            while (pos < obj_close && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
                   !is_ascii_ws(s[pos]) &&
                   !(pos + 1 < obj_close && s[pos] == '/' &&
                     (s[pos + 1] == '/' || s[pos + 1] == '*'))) {
                ++pos;
            }
            if (pos == val_start) {
                ++pos;
                continue;
            }
            if (key == "tabCount" && parse_nonneg_int(s.substr(val_start, pos - val_start), direct_val)) {
                has_direct = true;
                direct_start = val_start;
                direct_end = pos;
            }
        }
    }

    if (is_switcher_tabs) {
        if (has_fields && find_direct_tab_count(s, fields_open, fields_close, out_start, out_end, out_val)) {
            return true;
        }
        if (has_direct) {
            out_start = direct_start;
            out_end = direct_end;
            out_val = direct_val;
            return true;
        }
        return false;
    }

    for (const auto& arr : child_arrays) {
        size_t elem = arr.first + 1;
        while (elem < arr.second) {
            elem = skip_ws_and_comments(s, elem);
            if (elem >= arr.second) break;
            if (s[elem] == ',') {
                ++elem;
                continue;
            }
            if (s[elem] == '{') {
                const size_t elem_close = find_matching_bracket(s, elem, '{', '}');
                if (elem_close == std::string_view::npos || elem_close > arr.second) return false;
                if (find_switcher_tab_count_in_object(s, elem, elem_close, depth + 1, out_start, out_end, out_val)) {
                    return true;
                }
                elem = elem_close + 1;
            } else if (s[elem] == '[') {
                const size_t elem_close = find_matching_bracket(s, elem, '[', ']');
                if (elem_close == std::string_view::npos || elem_close > arr.second) return false;
                elem = elem_close + 1;
            } else if (s[elem] == '"') {
                const size_t elem_close = skip_json_string(s, elem);
                if (elem_close == std::string_view::npos || elem_close > arr.second) return false;
                elem = elem_close;
            } else {
                ++elem;
            }
        }
    }
    return false;
}

static bool patch_switcher_tab_count(std::string_view doc, std::string& out) {
    size_t pos = 0;
    if (doc.size() >= 3 &&
        static_cast<unsigned char>(doc[0]) == 0xEF &&
        static_cast<unsigned char>(doc[1]) == 0xBB &&
        static_cast<unsigned char>(doc[2]) == 0xBF) {
        pos = 3;
    }
    pos = skip_ws_and_comments(doc, pos);
    if (pos >= doc.size() || doc[pos] != '{') return false;
    const size_t root_close = find_matching_bracket(doc, pos, '{', '}');
    if (root_close == std::string_view::npos) return false;

    size_t val_start = 0;
    size_t val_end = 0;
    int32_t tab_count = 0;
    if (!find_switcher_tab_count_in_object(doc, pos, root_close, 0, val_start, val_end, tab_count)) {
        return false;
    }
    if (tab_count >= 8) return false;
    out.reserve(doc.size() + 2);
    out.assign(doc.data(), val_start);
    out.push_back('8');
    out.append(doc.data() + val_end, doc.size() - val_end);
    return true;
}

static bool find_direct_children_array(std::string_view s, size_t obj_open, size_t obj_close,
                                       size_t& arr_open, size_t& arr_close) {
    size_t pos = obj_open + 1;
    while (pos < obj_close) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= obj_close) break;
        if (s[pos] == ',') {
            ++pos;
            continue;
        }
        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] != '"') {
            ++pos;
            continue;
        }
        const size_t key_end = skip_json_string(s, pos);
        if (key_end == std::string_view::npos || key_end > obj_close) return false;
        const std::string_view key = s.substr(pos + 1, key_end - pos - 2);
        pos = skip_ws_and_comments(s, key_end);
        if (pos >= obj_close || s[pos] != ':') continue;
        pos = skip_ws_and_comments(s, pos + 1);
        if (pos >= obj_close) break;

        if (key == "children" && s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            arr_open = pos;
            arr_close = end;
            return true;
        }
        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '"') {
            const size_t end = skip_json_string(s, pos);
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end;
        } else {
            const size_t val_start = pos;
            while (pos < obj_close && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
                   !is_ascii_ws(s[pos]) &&
                   !(pos + 1 < obj_close && s[pos] == '/' &&
                     (s[pos + 1] == '/' || s[pos + 1] == '*'))) {
                ++pos;
            }
            if (pos == val_start) ++pos;
        }
    }
    return false;
}

static bool inspect_direct_object_fields(std::string_view s, size_t obj_open, size_t obj_close,
                                         std::string_view& out_name, bool& out_has_children) {
    out_name = {};
    out_has_children = false;
    size_t pos = obj_open + 1;
    while (pos < obj_close) {
        pos = skip_ws_and_comments(s, pos);
        if (pos >= obj_close) break;
        if (s[pos] == ',') {
            ++pos;
            continue;
        }
        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
            continue;
        }
        if (s[pos] != '"') {
            ++pos;
            continue;
        }
        const size_t key_end = skip_json_string(s, pos);
        if (key_end == std::string_view::npos || key_end > obj_close) return false;
        const std::string_view key = s.substr(pos + 1, key_end - pos - 2);
        pos = skip_ws_and_comments(s, key_end);
        if (pos >= obj_close || s[pos] != ':') continue;
        pos = skip_ws_and_comments(s, pos + 1);
        if (pos >= obj_close) break;

        if (key == "children") {
            out_has_children = true;
        }

        if (s[pos] == '{') {
            const size_t end = find_matching_bracket(s, pos, '{', '}');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '[') {
            const size_t end = find_matching_bracket(s, pos, '[', ']');
            if (end == std::string_view::npos || end > obj_close) return false;
            pos = end + 1;
        } else if (s[pos] == '"') {
            const size_t end = skip_json_string(s, pos);
            if (end == std::string_view::npos || end > obj_close) return false;
            if (key == "name") {
                out_name = s.substr(pos + 1, end - pos - 2);
            }
            pos = end;
        } else {
            const size_t val_start = pos;
            while (pos < obj_close && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
                   !is_ascii_ws(s[pos]) &&
                   !(pos + 1 < obj_close && s[pos] == '/' &&
                     (s[pos + 1] == '/' || s[pos + 1] == '*'))) {
                ++pos;
            }
            if (pos == val_start) ++pos;
        }
    }
    return true;
}

// Re-parent OnlinePlaySettingsButton under QuickPlayButton so basedOn override resolution matches base MainMenuPanelHD.
static bool patch_controller_main_menu_settings_button(std::string_view doc, std::string& out) {
    size_t pos = 0;
    if (doc.size() >= 3 &&
        static_cast<unsigned char>(doc[0]) == 0xEF &&
        static_cast<unsigned char>(doc[1]) == 0xBB &&
        static_cast<unsigned char>(doc[2]) == 0xBF) {
        pos = 3;
    }
    pos = skip_ws_and_comments(doc, pos);
    if (pos >= doc.size() || doc[pos] != '{') return false;
    const size_t root_open = pos;
    const size_t root_close = find_matching_bracket(doc, root_open, '{', '}');
    if (root_close == std::string_view::npos) return false;

    size_t arr_open = 0;
    size_t arr_close = 0;
    if (!find_direct_children_array(doc, root_open, root_close, arr_open, arr_close)) {
        return false;
    }

    bool has_quick = false;
    size_t quick_open = 0;
    size_t quick_close = 0;
    bool quick_has_children = false;

    bool has_settings = false;
    size_t settings_open = 0;
    size_t settings_close = 0;
    size_t settings_prev_comma = std::string_view::npos;

    size_t elem = arr_open + 1;
    size_t prev_comma = std::string_view::npos;
    while (elem < arr_close) {
        elem = skip_ws_and_comments(doc, elem);
        if (elem >= arr_close) break;
        if (doc[elem] == ',') {
            prev_comma = elem;
            ++elem;
            continue;
        }
        if (doc[elem] == '{') {
            const size_t elem_close = find_matching_bracket(doc, elem, '{', '}');
            if (elem_close == std::string_view::npos || elem_close > arr_close) return false;
            std::string_view elem_name;
            bool elem_has_children = false;
            if (!inspect_direct_object_fields(doc, elem, elem_close, elem_name, elem_has_children)) {
                return false;
            }
            if (elem_name == "QuickPlayButton" && !has_quick) {
                has_quick = true;
                quick_open = elem;
                quick_close = elem_close;
                quick_has_children = elem_has_children;
            } else if (elem_name == "OnlinePlaySettingsButton" && !has_settings) {
                has_settings = true;
                settings_open = elem;
                settings_close = elem_close;
                settings_prev_comma = prev_comma;
            }
            prev_comma = std::string_view::npos;
            elem = elem_close + 1;
        } else if (doc[elem] == '[') {
            const size_t elem_close = find_matching_bracket(doc, elem, '[', ']');
            if (elem_close == std::string_view::npos || elem_close > arr_close) return false;
            prev_comma = std::string_view::npos;
            elem = elem_close + 1;
        } else if (doc[elem] == '"') {
            const size_t elem_close = skip_json_string(doc, elem);
            if (elem_close == std::string_view::npos || elem_close > arr_close) return false;
            prev_comma = std::string_view::npos;
            elem = elem_close;
        } else {
            const size_t val_start = elem;
            while (elem < arr_close && doc[elem] != ',' && doc[elem] != ']' &&
                   !is_ascii_ws(doc[elem]) &&
                   !(elem + 1 < arr_close && doc[elem] == '/' &&
                     (doc[elem + 1] == '/' || doc[elem + 1] == '*'))) {
                ++elem;
            }
            if (elem == val_start) return false;
            prev_comma = std::string_view::npos;
        }
    }

    if (!has_quick || !has_settings || quick_has_children) return false;

    const std::string_view settings_slice = doc.substr(settings_open, settings_close - settings_open + 1);
    const char last = last_significant_char_in_range(doc, quick_open, quick_close, '{');
    std::string insert_text;
    insert_text.reserve(settings_slice.size() + 14);
    if (last != '{' && last != ',') insert_text.push_back(',');
    insert_text.append("\"children\":[");
    insert_text.append(settings_slice);
    insert_text.push_back(']');

    const size_t after_settings = skip_ws_and_comments(doc, settings_close + 1);
    const bool has_comma_after = (after_settings < arr_close && doc[after_settings] == ',');
    const bool has_element_after =
        has_comma_after && (skip_ws_and_comments(doc, after_settings + 1) < arr_close);

    size_t remove_start = 0;
    size_t remove_end = 0;
    if (settings_open < quick_open) {
        if (!has_comma_after) return false;
        remove_start = settings_open;
        remove_end = after_settings + 1;
        out.clear();
        out.reserve((doc.size() - (remove_end - remove_start)) + insert_text.size());
        out.append(doc.data(), remove_start);
        out.append(doc.data() + remove_end, quick_close - remove_end);
        out.append(insert_text);
        out.append(doc.data() + quick_close, doc.size() - quick_close);
    } else {
        if (has_element_after) {
            remove_start = settings_open;
            remove_end = after_settings + 1;
        } else {
            if (settings_prev_comma == std::string_view::npos || settings_prev_comma <= quick_close) {
                return false;
            }
            remove_start = settings_prev_comma;
            remove_end = has_comma_after ? (after_settings + 1) : (settings_close + 1);
        }
        out.clear();
        out.reserve((doc.size() - (remove_end - remove_start)) + insert_text.size());
        out.append(doc.data(), quick_close);
        out.append(insert_text);
        out.append(doc.data() + quick_close, remove_start - quick_close);
        out.append(doc.data() + remove_end, doc.size() - remove_end);
    }
    return true;
}

static ControllerRouteQuery query_controller_routes(uint8_t clear_dirty) {
    ControllerRouteQuery result{};
    if (!g_nb.svc_panel_visit_controller_routes) return result;
    auto visitor = [](const ControllerRouteWire* route, void* ud) {
        if (!route || route->structSize < sizeof(ControllerRouteWire)) return;
        if (!route->panelName || route->panelName[0] == '\0') return;
        auto* q = static_cast<ControllerRouteQuery*>(ud);
        q->has_any = true;
        if (route->dirty != 0u) q->any_dirty = true;
        if (route->active != 0u && !q->has_active) {
            q->has_active = true;
            q->active_route.placement = route->placement;
            q->active_route.flags = route->flags;
            q->active_route.panel_name = route->panelName;
            q->active_route.label_key = (route->labelKey && route->labelKey[0] != '\0') ? route->labelKey : "";
            q->active_route.dirty = route->dirty != 0u;
            q->active_route.applied = route->applied != 0u;
            q->active_route.active = true;
        }
    };
    (void)g_nb.svc_panel_visit_controller_routes(clear_dirty, visitor, &result);
    return result;
}

static bool NONAME_105(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (!g_nb.slot_build_layout) return false;
        if (b != 0 && c > 0 && d != 0) {
            const char* raw_path = reinterpret_cast<const char*>(d);
            const std::string norm = normalize_resource_path(raw_path);
            std::string_view current_doc(reinterpret_cast<const char*>(b), static_cast<size_t>(c));
            std::string patched_storage;
            bool modified = false;

            if (is_controller_main_menu_layout(norm)) {
                std::string patched;
                if (patch_controller_main_menu_settings_button(current_doc, patched)) {
                    patched_storage = std::move(patched);
                    current_doc = patched_storage;
                    modified = true;
                }
            }

            if (g_nb.svc_panel_visit_controller_routes && is_controller_overlay_layout(norm)) {
                if (query_controller_routes(0u).has_any) {
                    std::string patched;
                    if (patch_switcher_tab_count(current_doc, patched)) {
                        patched_storage = std::move(patched);
                        current_doc = patched_storage;
                        modified = true;
                    }
                }
            }

            if (g_nb.svc_panel_visit_child_layouts && g_nb.core_read_plugin_resource) {
                uint32_t stock_panel = 0u;
                uint8_t controller_layout = 0u;
                if (match_child_layout_target(norm, stock_panel, controller_layout)) {
                    std::vector<std::string> child_names;
                    auto visitor = [](const char* full_name, void* ud) {
                        if (!full_name || full_name[0] == '\0') return;
                        static_cast<std::vector<std::string>*>(ud)->emplace_back(full_name);
                    };
                    g_nb.svc_panel_visit_child_layouts(stock_panel, controller_layout, visitor, &child_names);

                    std::vector<std::string> child_objects;
                    child_objects.reserve(child_names.size());
                    for (const std::string& full_name : child_names) {
                        std::string lower_name;
                        lower_name.reserve(full_name.size());
                        for (char ch : full_name) {
                            const unsigned char uc = static_cast<unsigned char>(ch);
                            lower_name.push_back(uc == '\\' ? '/' : static_cast<char>(std::tolower(uc)));
                        }
                        const size_t first = lower_name.find_first_not_of('/');
                        lower_name.erase(0, first == std::string::npos ? lower_name.size() : first);
                        if (lower_name.empty()) continue;

                        std::string body;
                        bool loaded = false;
                        if (controller_layout != 0u) {
                            loaded = read_plugin_resource_string(
                                "data/global/ui/layouts/controller/" + lower_name + "hd.json", body);
                        }
                        if (!loaded) {
                            loaded = read_plugin_resource_string(
                                "data/global/ui/layouts/" + lower_name + "hd.json", body);
                        }
                        if (!loaded) {
                            if (g_nb.core_log) {
                                const std::string msg = "UILayoutBuilder: missing child layout resource for " + full_name;
                                g_nb.core_log("WARN", msg.c_str());
                            }
                            continue;
                        }
                        const std::string_view trimmed = trim_bom_and_ws(body);
                        if (trimmed.size() < 2 || trimmed.front() != '{' || trimmed.back() != '}') {
                            if (g_nb.core_log) {
                                const std::string msg = "UILayoutBuilder: malformed child layout JSON for " + full_name;
                                g_nb.core_log("WARN", msg.c_str());
                            }
                            continue;
                        }
                        child_objects.emplace_back(trimmed);
                    }

                    if (!child_objects.empty()) {
                        std::string patched;
                        if (splice_child_layouts(current_doc, child_objects, patched)) {
                            patched_storage = std::move(patched);
                            current_doc = patched_storage;
                            modified = true;
                        }
                    }
                }
            }

            if (modified) {
                return g_nb.slot_build_layout(
                    a,
                    reinterpret_cast<intptr_t>(patched_storage.data()),
                    static_cast<intptr_t>(patched_storage.size()),
                    d);
            }
        }
        return g_nb.slot_build_layout(a, b, c, d);
    } catch (...) {}
    return false;
}

/* The build-version label keeps the text and colour of the game's layout. */
static void NONAME_112(void* /*label*/, const void* /*text*/) {}

/* Runs every frame, so an unbound set-text routine is logged once. */
static void NONAME_113(void* label, const void* text) {
    try {
        if (!g_nb.fn_label_set_text) {
            if (!g_label_unbound_logged.exchange(true)) log_unbound("EnvironmentLabel", "game.fn.label_set_text");
            return;
        }
        g_nb.fn_label_set_text(label, text);
    } catch (...) {}
}

/* Leaving the string empty makes the game skip the BGS address label. */
static void NONAME_114(void* /*out*/, void* /*unused*/) {}

static intptr_t NONAME_115(void) {
    return 0;
}

static void NONAME_186(void* panel, void* message) {
    if (!g_nb.fn_panel_186) {
        log_unbound("MainMenuPanelHook186", "game.fn.panel_186");
        return;
    }
    g_nb.fn_panel_186(panel, message);
}

class ScopedGameString {
public:
    explicit ScopedGameString(std::string_view text) {
        const size_t inline_cap = static_cast<size_t>(g_nb.c_string_inline_capacity.value);
        const size_t end_data = static_cast<size_t>(g_nb.f_string_data.offset) + sizeof(char*);
        const size_t end_size = static_cast<size_t>(g_nb.f_string_size.offset) + sizeof(uint64_t);
        const size_t end_cap = static_cast<size_t>(g_nb.f_string_capacity.offset) + sizeof(uint64_t);
        const size_t end_inline = static_cast<size_t>(g_nb.f_string_inline_buffer.offset) + inline_cap + 1u;
        const size_t bytes = std::max({end_data, end_size, end_cap, end_inline});
        storage_.assign((bytes + sizeof(uint64_t) - 1u) / sizeof(uint64_t), 0u);
        char* base = reinterpret_cast<char*>(storage_.data());
        char* inline_buf = base + g_nb.f_string_inline_buffer.offset;
        const uint64_t init_size = 0u;
        const uint64_t init_cap = static_cast<uint64_t>(inline_cap) | kNotOwned;
        std::memcpy(base + g_nb.f_string_data.offset, &inline_buf, sizeof(inline_buf));
        std::memcpy(base + g_nb.f_string_size.offset, &init_size, sizeof(init_size));
        std::memcpy(base + g_nb.f_string_capacity.offset, &init_cap, sizeof(init_cap));
        const char* src = text.empty() ? "" : text.data();
        g_nb.fn_string_assign(base, src, text.size());
    }

    ~ScopedGameString() {
        if (storage_.empty()) return;
        char* base = reinterpret_cast<char*>(storage_.data());
        uint64_t cap = 0u;
        char* ptr = nullptr;
        std::memcpy(&cap, base + g_nb.f_string_capacity.offset, sizeof(cap));
        std::memcpy(&ptr, base + g_nb.f_string_data.offset, sizeof(ptr));
        char* inline_buf = base + g_nb.f_string_inline_buffer.offset;
        if ((cap & kNotOwned) != 0u || !ptr || ptr == inline_buf) return;
        void* allocator = g_nb.fn_default_allocator();
        if (!allocator) return;
        void** vtable = nullptr;
        std::memcpy(&vtable, allocator, sizeof(vtable));
        if (!vtable) return;
        void* release = vtable[g_nb.c_allocator_free_slot.value];
        if (release) {
            reinterpret_cast<void (*)(void*, void*)>(release)(allocator, ptr);
        }
    }

    ScopedGameString(const ScopedGameString&) = delete;
    ScopedGameString& operator=(const ScopedGameString&) = delete;

    const void* raw() const { return storage_.data(); }

private:
    static constexpr uint64_t kNotOwned = uint64_t{1} << 63;
    std::vector<uint64_t> storage_;
};

static void NONAME_1068(void* panel);
static void DeactivateCustomRoute(void* overlay, bool close_companion);

static void sync_switcher_identity(void* switcher) {
    if (switcher && g_route_state.last_switcher && g_route_state.last_switcher != switcher) {
        if (g_route_state.route_open && g_nb.svc_panel_set_controller_route_active) {
            (void)g_nb.svc_panel_set_controller_route_active(0u);
        }
        reset_controller_route_state();
    }
}

static std::string_view resolve_route_label(const ControllerRouteEntry& route) {
    if (!route.label_key.empty()) {
        if (g_nb.fn_string_lookup_by_key) {
            const char* localized = g_nb.fn_string_lookup_by_key("d2r", route.label_key.c_str(), true);
            if (localized && localized[0] != '\0') return localized;
        }
        return route.label_key;
    }
    return route.panel_name;
}

static int32_t find_inventory_panel_index(void* switcher) {
    if (!switcher) return -1;
    const int32_t panel_count = read_at<int32_t>(switcher, g_nb.f_uiswitcher_panel_count);
    if (panel_count <= 0 || panel_count > 8) return -1;
    int32_t panels[8] = {};
    std::memcpy(panels, at_offset(switcher, g_nb.f_uiswitcher_panels), sizeof(panels));
    const int32_t inv_panel_id = static_cast<int32_t>(g_nb.c_ui_panel_inventory.value);
    for (int32_t i = 0; i < panel_count; ++i) {
        if (panels[i] == inv_panel_id) return i;
    }
    return -1;
}

static void RebuildSwitcherTabs(void* switcher, void* overlay, const ControllerRouteEntry& route,
                                const uint8_t stock_enabled[8]) {
    if (!switcher || !overlay) return;
    void* tabs = read_at<void*>(overlay, g_nb.f_controller_overlay_switcher_tabs);
    if (!tabs) {
        if (g_route_state.route_open) {
            DeactivateCustomRoute(overlay, true);
        }
        g_route_state.injected_tab_idx = -1;
        g_route_state.last_switcher = switcher;
        return;
    }
    const int32_t panel_count = read_at<int32_t>(switcher, g_nb.f_uiswitcher_panel_count);
    const int32_t tab_count = read_at<int32_t>(tabs, g_nb.f_tab_bar_tab_count);
    // Strict panel_count + 1 <= tab_count avoids AddCustomTab's off-by-one overflow trap.
    if (panel_count < 0 || panel_count > 7 || panel_count + 1 > tab_count) {
        if (!g_route_state.capacity_warned) {
            g_route_state.capacity_warned = true;
            log_line("WARN", "ControllerRoute: insufficient UISwitcherTabs capacity for custom route");
        }
        if (g_route_state.route_open) {
            DeactivateCustomRoute(overlay, true);
        }
        if (g_route_state.injected_tab_idx >= 0 && panel_count >= 0 && panel_count <= 8) {
            int32_t panels[8] = {};
            std::memcpy(panels, at_offset(switcher, g_nb.f_uiswitcher_panels), sizeof(panels));
            g_nb.fn_controller_overlay_clear_tabs(overlay);
            for (int32_t i = 0; i < panel_count; ++i) {
                g_nb.fn_controller_overlay_add_tab(overlay, panels[i]);
                g_nb.fn_controller_overlay_set_tab_enabled(overlay, i, stock_enabled[i] != 0u);
            }
        }
        g_route_state.injected_tab_idx = -1;
        g_route_state.stock_panel_count = (panel_count >= 0 && panel_count <= 8) ? panel_count : 0;
        g_route_state.last_switcher = switcher;
        return;
    }

    int32_t panels[8] = {};
    std::memcpy(panels, at_offset(switcher, g_nb.f_uiswitcher_panels), sizeof(panels));
    const int32_t inv_panel_id = static_cast<int32_t>(g_nb.c_ui_panel_inventory.value);
    int32_t insert_idx = panel_count;
    if (route.placement == 1u) {
        int32_t inv_idx = -1;
        for (int32_t i = 0; i < panel_count; ++i) {
            if (panels[i] == inv_panel_id) {
                inv_idx = i;
                break;
            }
        }
        insert_idx = (inv_idx >= 0) ? (inv_idx + 1) : panel_count;
    }

    g_nb.fn_controller_overlay_clear_tabs(overlay);

    struct EmptyOptionalInt32 {
        int32_t value;
        uint8_t has_value;
        uint8_t pad[3];
    };
    static_assert(sizeof(EmptyOptionalInt32) == 8);

    for (int32_t v = 0; v <= panel_count; ++v) {
        if (v == insert_idx) {
            ScopedGameString panel_name_str(route.panel_name);
            ScopedGameString label_str(resolve_route_label(route));
            EmptyOptionalInt32 empty_opt{};
            g_nb.fn_controller_overlay_add_custom_tab(overlay, panel_name_str.raw(), label_str.raw(), &empty_opt);
            g_nb.fn_controller_overlay_set_tab_enabled(overlay, v, true);
        } else {
            const int32_t stock_idx = (v < insert_idx) ? v : (v - 1);
            g_nb.fn_controller_overlay_add_tab(overlay, panels[stock_idx]);
            g_nb.fn_controller_overlay_set_tab_enabled(overlay, v, stock_enabled[stock_idx] != 0u);
        }
    }

    g_route_state.injected_tab_idx = insert_idx;
    g_route_state.stock_panel_count = panel_count;
    g_route_state.last_switcher = switcher;
    NONAME_1068(overlay);
}

static bool ActivateCustomRoute(void* switcher, void* overlay, const ControllerRouteEntry& route) {
    if (!switcher || !overlay || g_route_state.injected_tab_idx < 0) return false;
    const int32_t prev_idx = read_at<int32_t>(switcher, g_nb.f_uiswitcher_active_index);
    const int32_t panel_count = read_at<int32_t>(switcher, g_nb.f_uiswitcher_panel_count);
    const int32_t inv_panel_id = static_cast<int32_t>(g_nb.c_ui_panel_inventory.value);

    g_nb.fn_uiswitcher_set_active_index(switcher, -1, true);
    const bool paired = (route.flags & 1u) != 0u;
    if (paired) {
        (void)g_nb.fn_panel_manager_open_panel(inv_panel_id, false);
    }
    if (g_nb.svc_panel_set_controller_route_active(1u) == 0u) {
        if (paired) {
            g_nb.fn_panel_manager_close_panel(inv_panel_id, false);
        }
        const int32_t restore_idx = (prev_idx >= 0) ? prev_idx : 0;
        if (prev_idx >= 0 || panel_count > 0) {
            g_nb.fn_uiswitcher_set_active_index(switcher, restore_idx, true);
        }
        return false;
    }

    const uint32_t bg_frame = paired
        ? read_at<uint32_t>(overlay, g_nb.f_controller_overlay_dual_bg_frame)
        : read_at<uint32_t>(overlay, g_nb.f_controller_overlay_refresh_arg);
    g_nb.fn_controller_overlay_refresh(overlay, bg_frame);

    if (void* root = *g_nb.var_root_ui) {
        if (void* custom_panel = g_nb.fn_ui_find_panel(root, route.panel_name.c_str())) {
            g_nb.fn_panel_focus(custom_panel);
        }
    }
    if (void* tabs = read_at<void*>(overlay, g_nb.f_controller_overlay_switcher_tabs)) {
        g_nb.fn_tab_bar_select_tab(tabs, g_route_state.injected_tab_idx, true);
        g_nb.fn_tab_bar_set_highlight(tabs, g_route_state.injected_tab_idx, false);
    }

    g_route_state.route_open = true;
    g_route_state.paired_inv_opened = paired;
    g_route_state.active_panel_name = route.panel_name;
    return true;
}

static void DeactivateCustomRoute(void* /*overlay*/, bool close_companion) {
    if (!g_route_state.route_open) return;
    const bool was_paired = g_route_state.paired_inv_opened;
    std::string panel_name = std::move(g_route_state.active_panel_name);
    g_route_state.route_open = false;
    g_route_state.paired_inv_opened = false;
    g_route_state.active_panel_name.clear();

    if (void* root = *g_nb.var_root_ui) {
        if (!panel_name.empty()) {
            if (void* custom_panel = g_nb.fn_ui_find_panel(root, panel_name.c_str())) {
                g_nb.fn_widget_unfocus(custom_panel);
            }
        }
    }
    (void)g_nb.svc_panel_set_controller_route_active(0u);
    if (close_companion && was_paired) {
        g_nb.fn_panel_manager_close_panel(static_cast<int32_t>(g_nb.c_ui_panel_inventory.value), false);
    }
}

static void NONAME_187(void* panel, void* message) {
    try {
        if (!g_nb.fn_panel_187) {
            log_unbound("MainMenuPanelHook187", "game.fn.panel_187");
            return;
        }
        if (!g_nb.controller_routes_bound || !panel || !message) {
            g_nb.fn_panel_187(panel, message);
            return;
        }
        sync_switcher_identity(panel);
        if (g_route_state.injected_tab_idx < 0) {
            g_nb.fn_panel_187(panel, message);
            return;
        }

        const size_t name_size = (g_nb.c_ui_message_name_size.bound && g_nb.c_ui_message_name_size.value >= 32)
            ? static_cast<size_t>(g_nb.c_ui_message_name_size.value)
            : kDefaultUiMessageNameSize;
        std::string_view target;
        std::string_view command;
        if (!read_ui_message_name(message, g_nb.f_ui_message_target, name_size, target) ||
            !read_ui_message_name(message, g_nb.f_ui_message_command, name_size, command)) {
            g_nb.fn_panel_187(panel, message);
            return;
        }

        void* root = *g_nb.var_root_ui;
        void* overlay = root ? g_nb.fn_ui_find_panel(root, "ControllerOverlay") : nullptr;

        if (target == "SystemMessage" && command == "InputMethodChanged") {
            if (g_route_state.route_open) {
                DeactivateCustomRoute(overlay, true);
            }
            g_nb.fn_panel_187(panel, message);
            return;
        }

        if (target == "InputMessage" && command == "ControllerActionBegin") {
            void* payload = read_at<void*>(message, g_nb.f_ui_message_text);
            if (payload && read_at<uint8_t>(payload, g_nb.f_input_event_is_repeat) == 0u &&
                !g_nb.fn_ui_modal_blocked()) {
                void* focus_mgr = g_nb.fn_focus_manager_get();
                const bool text_input_active =
                    focus_mgr && read_at<uint8_t>(focus_mgr, g_nb.f_focus_manager_text_input_active) != 0u;
                if (!text_input_active) {
                    const int32_t action = read_at<int32_t>(payload, g_nb.f_input_event_action);
                    const int32_t prev_tab = static_cast<int32_t>(g_nb.c_ctrl_action_prev_tab.value);
                    const int32_t next_tab = static_cast<int32_t>(g_nb.c_ctrl_action_next_tab.value);
                    const int32_t cancel_act = static_cast<int32_t>(g_nb.c_ctrl_action_cancel.value);
                    const int32_t toggle_menu = static_cast<int32_t>(g_nb.c_ctrl_action_toggle_menu.value);

                    if (action == prev_tab || action == next_tab) {
                        const ControllerRouteQuery q = query_controller_routes(0u);
                        void* tabs = overlay ? read_at<void*>(overlay, g_nb.f_controller_overlay_switcher_tabs) : nullptr;
                        const int32_t panel_count = read_at<int32_t>(panel, g_nb.f_uiswitcher_panel_count);
                        const int32_t route_idx = g_route_state.injected_tab_idx;
                        if (q.has_active && overlay && tabs && panel_count >= 0 && panel_count <= 7 &&
                            route_idx >= 0 && route_idx <= panel_count) {
                            const int32_t active_idx = read_at<int32_t>(panel, g_nb.f_uiswitcher_active_index);
                            if (g_route_state.route_open || (active_idx >= 0 && active_idx < panel_count)) {
                                uint8_t tab_enabled[8] = {};
                                std::memcpy(tab_enabled, at_offset(tabs, g_nb.f_tab_bar_tab_enabled), sizeof(tab_enabled));
                                const int32_t total = panel_count + 1;
                                const int32_t cur_v = g_route_state.route_open
                                    ? route_idx
                                    : ((active_idx < route_idx) ? active_idx : (active_idx + 1));
                                const int32_t step = (action == next_tab) ? 1 : -1;
                                int32_t next_v = cur_v;
                                for (int32_t i = 1; i <= total; ++i) {
                                    const int32_t cand = (cur_v + step * i + total * 2) % total;
                                    if (cand == route_idx || tab_enabled[cand] != 0u) {
                                        next_v = cand;
                                        break;
                                    }
                                }
                                if (next_v == route_idx) {
                                    if (!g_route_state.route_open) {
                                        (void)ActivateCustomRoute(panel, overlay, q.active_route);
                                    }
                                    g_nb.fn_ui_consume_message();
                                    return;
                                }
                                const int32_t stock_idx = (next_v < route_idx) ? next_v : (next_v - 1);
                                if (g_route_state.route_open) {
                                    DeactivateCustomRoute(overlay, true);
                                }
                                g_nb.fn_uiswitcher_set_active_index(panel, stock_idx, action == next_tab);
                                g_nb.fn_ui_consume_message();
                                return;
                            }
                        }
                    } else if ((action == cancel_act || action == toggle_menu) && g_route_state.route_open) {
                        DeactivateCustomRoute(overlay, true);
                    }
                }
            }
        } else if (target == "InputMessage" && command == "FocusPanel" && g_route_state.route_open) {
            if (root && !g_route_state.active_panel_name.empty()) {
                if (void* custom_panel = g_nb.fn_ui_find_panel(root, g_route_state.active_panel_name.c_str())) {
                    g_nb.fn_panel_focus(custom_panel);
                }
            }
        }

        g_nb.fn_panel_187(panel, message);
    } catch (...) {}
}

static void NONAME_188(void* panel) {
    try {
        if (!g_nb.fn_panel_188) {
            log_unbound("MainMenuPanelHook188", "game.fn.panel_188");
            return;
        }
        if (!g_nb.controller_routes_bound || !panel) {
            g_nb.fn_panel_188(panel);
            return;
        }
        sync_switcher_identity(panel);
        if (g_route_state.route_open) {
            void* root_before = *g_nb.var_root_ui;
            void* overlay_before = root_before ? g_nb.fn_ui_find_panel(root_before, "ControllerOverlay") : nullptr;
            DeactivateCustomRoute(overlay_before, true);
        }

        g_nb.fn_panel_188(panel);
        g_route_state.injected_tab_idx = -1;

        void* root = *g_nb.var_root_ui;
        void* overlay = root ? g_nb.fn_ui_find_panel(root, "ControllerOverlay") : nullptr;
        void* tabs = overlay ? read_at<void*>(overlay, g_nb.f_controller_overlay_switcher_tabs) : nullptr;
        if (overlay && tabs) {
            const ControllerRouteQuery q = query_controller_routes(1u);
            if (q.has_active) {
                uint8_t stock_enabled[8] = {};
                std::memcpy(stock_enabled, at_offset(tabs, g_nb.f_tab_bar_tab_enabled), sizeof(stock_enabled));
                RebuildSwitcherTabs(panel, overlay, q.active_route, stock_enabled);
                return;
            }
        }
        g_route_state.injected_tab_idx = -1;
        g_route_state.last_switcher = panel;
    } catch (...) {}
}

static void NONAME_189(void* panel) {
    try {
        if (!g_nb.fn_panel_189) {
            log_unbound("ControllerOverlayHook189", "game.fn.panel_189");
            return;
        }
        if (g_nb.controller_routes_bound && panel) {
            if (void* root = *g_nb.var_root_ui) {
                void* switcher = g_nb.fn_ui_find_panel(root, "UISwitcher");
                sync_switcher_identity(switcher);
                const bool switcher_visible = switcher && read_at<uint8_t>(switcher, g_nb.f_widget_visible) != 0u;
                const bool was_route_open = g_route_state.route_open;
                ControllerRouteQuery q = query_controller_routes(0u);

                if (g_route_state.route_open) {
                    const int32_t active_idx = switcher ? read_at<int32_t>(switcher, g_nb.f_uiswitcher_active_index) : -1;
                    void* custom_panel = !g_route_state.active_panel_name.empty()
                        ? g_nb.fn_ui_find_panel(root, g_route_state.active_panel_name.c_str())
                        : nullptr;
                    const bool custom_visible = custom_panel && read_at<uint8_t>(custom_panel, g_nb.f_widget_visible) != 0u;
                    const bool panel_mismatch = q.has_active && q.active_route.panel_name != g_route_state.active_panel_name;
                    if (!switcher || !switcher_visible || active_idx != -1 || !q.has_active ||
                        panel_mismatch || !custom_panel || !custom_visible) {
                        const int32_t inv_idx = find_inventory_panel_index(switcher);
                        const bool keep_companion = switcher && switcher_visible && inv_idx >= 0 && active_idx == inv_idx;
                        DeactivateCustomRoute(panel, !keep_companion);
                        q = query_controller_routes(0u);
                    }
                }

                void* tabs = read_at<void*>(panel, g_nb.f_controller_overlay_switcher_tabs);
                if (switcher && switcher_visible && tabs) {
                    const bool state_mismatch = q.has_active != (g_route_state.injected_tab_idx >= 0);
                    const int32_t panel_count = read_at<int32_t>(switcher, g_nb.f_uiswitcher_panel_count);
                    const int32_t tab_count = read_at<int32_t>(tabs, g_nb.f_tab_bar_tab_count);
                    const bool blocked_by_capacity = q.has_active && !q.any_dirty &&
                        g_route_state.injected_tab_idx < 0 && g_route_state.capacity_warned &&
                        (panel_count < 0 || panel_count > 7 || panel_count + 1 > tab_count);
                    if ((q.any_dirty || state_mismatch) && !blocked_by_capacity) {
                        uint8_t raw_enabled[8] = {};
                        std::memcpy(raw_enabled, at_offset(tabs, g_nb.f_tab_bar_tab_enabled), sizeof(raw_enabled));
                        uint8_t stock_enabled[8] = {};
                        const int32_t old_r = g_route_state.injected_tab_idx;
                        const int32_t clamped_count = (panel_count >= 0 && panel_count <= 8) ? panel_count : 0;
                        for (int32_t i = 0; i < clamped_count; ++i) {
                            const int32_t src_idx = (old_r >= 0 && i >= old_r) ? (i + 1) : i;
                            stock_enabled[i] = (src_idx < 8) ? raw_enabled[src_idx] : 1u;
                        }
                        (void)g_nb.svc_panel_visit_controller_routes(1u, nullptr, nullptr);
                        if (q.has_active) {
                            RebuildSwitcherTabs(switcher, panel, q.active_route, stock_enabled);
                        } else if (g_route_state.injected_tab_idx >= 0) {
                            if (g_route_state.route_open) {
                                DeactivateCustomRoute(panel, true);
                            }
                            if (panel_count >= 0 && panel_count <= 8) {
                                int32_t panels[8] = {};
                                std::memcpy(panels, at_offset(switcher, g_nb.f_uiswitcher_panels), sizeof(panels));
                                g_nb.fn_controller_overlay_clear_tabs(panel);
                                for (int32_t i = 0; i < panel_count; ++i) {
                                    g_nb.fn_controller_overlay_add_tab(panel, panels[i]);
                                    g_nb.fn_controller_overlay_set_tab_enabled(panel, i, stock_enabled[i] != 0u);
                                }
                            }
                            g_route_state.injected_tab_idx = -1;
                            g_route_state.stock_panel_count = clamped_count;
                            g_route_state.last_switcher = switcher;
                        }
                    }
                }

                if (was_route_open && !g_route_state.route_open && switcher && switcher_visible &&
                    read_at<int32_t>(switcher, g_nb.f_uiswitcher_active_index) < 0) {
                    const int32_t panel_count = read_at<int32_t>(switcher, g_nb.f_uiswitcher_panel_count);
                    if (panel_count > 0) {
                        int32_t restore_idx = 0;
                        if (tabs) {
                            uint8_t tab_enabled[8] = {};
                            std::memcpy(tab_enabled, at_offset(tabs, g_nb.f_tab_bar_tab_enabled), sizeof(tab_enabled));
                            const int32_t limit = (panel_count < 8) ? panel_count : 8;
                            const int32_t inj = g_route_state.injected_tab_idx;
                            for (int32_t i = 0; i < limit; ++i) {
                                const int32_t visual_idx = (inj >= 0 && i >= inj) ? (i + 1) : i;
                                if (visual_idx < 8 && tab_enabled[visual_idx] != 0u) {
                                    restore_idx = i;
                                    break;
                                }
                            }
                        }
                        g_nb.fn_uiswitcher_set_active_index(switcher, restore_idx, true);
                    }
                }
            }
        }
        g_nb.fn_panel_189(panel);
        if (g_overlay_tick) g_overlay_tick();
    } catch (...) {}
}

static void NONAME_190(void* panel, void* message) {
    try {
        if (!g_nb.fn_panel_190) {
            log_unbound("ControllerOverlayHook190", "game.fn.panel_190");
            return;
        }
        if (g_nb.controller_routes_bound && panel && message) {
            if (void* root = *g_nb.var_root_ui) {
                void* switcher = g_nb.fn_ui_find_panel(root, "UISwitcher");
                sync_switcher_identity(switcher);
                if (g_route_state.injected_tab_idx >= 0 && switcher &&
                    read_at<uint8_t>(switcher, g_nb.f_widget_visible) != 0u) {
                    const size_t name_size = (g_nb.c_ui_message_name_size.bound && g_nb.c_ui_message_name_size.value >= 32)
                        ? static_cast<size_t>(g_nb.c_ui_message_name_size.value)
                        : kDefaultUiMessageNameSize;
                    std::string_view target;
                    std::string_view command;
                    if (read_ui_message_name(message, g_nb.f_ui_message_target, name_size, target) &&
                        read_ui_message_name(message, g_nb.f_ui_message_command, name_size, command) &&
                        target == "InputMessage" && command == "ControllerActionBegin") {
                        void* payload = read_at<void*>(message, g_nb.f_ui_message_text);
                        if (payload && read_at<uint8_t>(payload, g_nb.f_input_event_is_repeat) == 0u &&
                            !g_nb.fn_ui_modal_blocked() &&
                            read_at<int32_t>(payload, g_nb.f_input_event_action) ==
                                static_cast<int32_t>(g_nb.c_ctrl_action_accept.value)) {
                            void* tabs = read_at<void*>(panel, g_nb.f_controller_overlay_switcher_tabs);
                            if (tabs && g_nb.fn_widget_is_hovered(tabs)) {
                                const int32_t hovered = read_at<int32_t>(tabs, g_nb.f_tab_bar_hovered_tab_index);
                                if (hovered == g_route_state.injected_tab_idx) {
                                    const ControllerRouteQuery q = query_controller_routes(0u);
                                    if (q.has_active) {
                                        const bool was_open = g_route_state.route_open;
                                        const bool ok = was_open || ActivateCustomRoute(switcher, panel, q.active_route);
                                        if (ok && was_open) {
                                            g_nb.fn_tab_bar_select_tab(tabs, hovered, true);
                                        }
                                        g_nb.fn_ui_consume_message();
                                        return;
                                    }
                                } else if (g_route_state.route_open && hovered >= 0 &&
                                           hovered != g_route_state.injected_tab_idx) {
                                    const int32_t tab_count = read_at<int32_t>(tabs, g_nb.f_tab_bar_tab_count);
                                    const int32_t limit = (tab_count > 8) ? 8 : tab_count;
                                    uint8_t tab_enabled[8] = {};
                                    std::memcpy(tab_enabled, at_offset(tabs, g_nb.f_tab_bar_tab_enabled),
                                                sizeof(tab_enabled));
                                    if (hovered < limit && tab_enabled[hovered] != 0u) {
                                        DeactivateCustomRoute(panel, true);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        g_nb.fn_panel_190(panel, message);
    } catch (...) {}
}

static void NONAME_1068(void* panel) {
    try {
        if (!g_nb.fn_panel_1068) {
            log_unbound("PanelHook1068", "game.fn.panel_1068");
            return;
        }
        if (g_nb.controller_routes_bound && panel) {
            if (void* root = *g_nb.var_root_ui) {
                if (void* switcher = g_nb.fn_ui_find_panel(root, "UISwitcher")) {
                    sync_switcher_identity(switcher);
                    const bool visible = read_at<uint8_t>(switcher, g_nb.f_widget_visible) != 0u;
                    const int32_t active_idx = read_at<int32_t>(switcher, g_nb.f_uiswitcher_active_index);
                    if (visible && (g_route_state.route_open || active_idx < 0)) {
                        g_nb.fn_controller_overlay_show_active_tab_bar(panel);
                        if (g_route_state.route_open) {
                            void* tabs = read_at<void*>(panel, g_nb.f_controller_overlay_switcher_tabs);
                            if (tabs && g_route_state.injected_tab_idx >= 0) {
                                const int32_t tab_count = read_at<int32_t>(tabs, g_nb.f_tab_bar_tab_count);
                                if (g_route_state.injected_tab_idx < tab_count) {
                                    g_nb.fn_tab_bar_select_tab(tabs, g_route_state.injected_tab_idx, true);
                                    g_nb.fn_tab_bar_set_highlight(tabs, g_route_state.injected_tab_idx, false);
                                }
                            }
                        }
                        return;
                    }
                }
            }
        }
        g_nb.fn_panel_1068(panel);
    } catch (...) {}
}

struct PluginKeybindAction {
    int32_t action_id;
    std::string category;
    std::string display_name;
};

static void NONAME_197(void* panel) {
    try {
        if (!g_nb.fn_keybind_panel_build_list) {
            log_unbound("KeyBindPanelBuildList", "game.fn.keybind_panel_build_list");
            return;
        }
        g_nb.fn_keybind_panel_build_list(panel);

        if (!panel || !g_nb.core_keybind_enum_actions || !g_nb.fn_keybind_list_add_item ||
            !g_nb.fn_widget_set_y || !g_nb.fn_keybind_row_init || !g_nb.fn_widget_find_child ||
            !g_nb.f_widget_rect.bound) {
            return;
        }

        std::vector<PluginKeybindAction> actions;
        auto visitor = [](int32_t action_id, const char* category, const char* display_name, void* ud) {
            static_cast<std::vector<PluginKeybindAction>*>(ud)->push_back(PluginKeybindAction{
                action_id,
                category ? category : "",
                display_name ? display_name : "",
            });
        };
        g_nb.core_keybind_enum_actions(visitor, &actions);
        if (actions.empty()) return;

        void* bindings_list = nullptr;
        if (g_nb.f_keybind_panel_bindings_list.bound) {
            bindings_list = read_at<void*>(panel, g_nb.f_keybind_panel_bindings_list);
        }
        if (!bindings_list) {
            bindings_list = g_nb.fn_widget_find_child(panel, "BindingsList");
        }
        if (!bindings_list) return;

        auto find_row_container = [&](void* root, void* target_row, auto& self, int depth) -> void* {
            if (!root || depth > 2) return nullptr;
            void* const* children = read_at<void* const*>(root, g_nb.f_widget_children);
            const int32_t count = read_at<int32_t>(root, g_nb.f_widget_children_count);
            if (!children || count <= 0 || count > 4096) return nullptr;
            for (int32_t i = 0; i < count; ++i) {
                if (children[i] == target_row) return root;
            }
            for (int32_t i = 0; i < count; ++i) {
                if (!children[i]) continue;
                if (void* found = self(children[i], target_row, self, depth + 1)) {
                    return found;
                }
            }
            return nullptr;
        };

        int32_t existing_count = 0;
        int32_t max_bottom_y = 0;
        int32_t row_height = 0;
        int32_t y = 0;
        int32_t row_index = 0;
        bool first_action = true;
        std::string prev_category;
        for (const PluginKeybindAction& action : actions) {
            void* row = g_nb.fn_keybind_list_add_item(bindings_list);
            if (!row) break;
            if (first_action) {
                int32_t row_rect[4] = {};
                std::memcpy(row_rect, at_offset(row, g_nb.f_widget_rect), sizeof(row_rect));
                if (row_rect[3] > 0) {
                    row_height = row_rect[3];
                }
                if (g_nb.f_widget_children.bound && g_nb.f_widget_children_count.bound) {
                    void* container = find_row_container(bindings_list, row, find_row_container, 0);
                    if (!container) container = bindings_list;
                    void* const* siblings = read_at<void* const*>(container, g_nb.f_widget_children);
                    const int32_t sib_count = read_at<int32_t>(container, g_nb.f_widget_children_count);
                    if (siblings && sib_count > 0 && sib_count <= 4096) {
                        for (int32_t i = 0; i < sib_count; ++i) {
                            if (!siblings[i] || siblings[i] == row) continue;
                            int32_t rect[4] = {};
                            std::memcpy(rect, at_offset(siblings[i], g_nb.f_widget_rect), sizeof(rect));
                            const int32_t bottom = rect[1] + rect[3];
                            if (bottom > max_bottom_y) max_bottom_y = bottom;
                            if (row_height <= 0 && rect[3] > 0) row_height = rect[3];
                            ++existing_count;
                        }
                    }
                }
                y = max_bottom_y + row_height;
                row_index = existing_count;
            }
            if (!first_action && action.category != prev_category) {
                y += row_height;
            }
            g_nb.fn_widget_set_y(row, y);
            y += row_height;
            void* binding = g_nb.fn_widget_find_child(row, "Binding");
            if (binding) {
                g_nb.fn_keybind_row_init(binding, panel, row_index, action.action_id);
            }
            prev_category = action.category;
            first_action = false;
            ++row_index;
        }
    } catch (...) {}
}

static void NONAME_211(void* panel, bool show_plain) {
    try {
        if (!g_nb.fn_mp_panel_refresh_password) {
            log_unbound("MultiplayerPanelPassword", "game.fn.mp_panel_refresh_password");
            return;
        }
        g_nb.fn_mp_panel_refresh_password(panel, show_plain);
    } catch (...) {}
}

/* Cosmetic: fills the panel's game-name line, which every reader skips while it is empty. */
static void NONAME_212(void* panel) {
    try {
        if (!g_nb.fn_mp_panel_refresh_game_name) {
            log_unbound_once(g_game_name_unbound_logged, "GameInfoPanelCompanion", "game.fn.mp_panel_refresh_game_name");
            return;
        }
        g_nb.fn_mp_panel_refresh_game_name(panel);
    } catch (...) {}
}

/* Every message goes to the game; none is filtered. */
static void NONAME_213(void* panel, const void* message) {
    try {
        if (!g_nb.fn_mp_panel_on_message) {
            log_unbound("MultiplayerPanelMessages", "game.fn.mp_panel_on_message");
            return;
        }
        g_nb.fn_mp_panel_on_message(panel, message);
    } catch (...) {}
}

/* ── §9: Network/hosting exports ─────────────────────────────────────── */

static void NONAME_137(void* session) {
    try {
        if (session) {
            auto* byte_ptr = reinterpret_cast<uint8_t*>(
                reinterpret_cast<uintptr_t>(session) +
                static_cast<uintptr_t>(g_nb.field_session_protocol_byte));
            *byte_ptr = static_cast<uint8_t>(g_nb.c_protocol_marker);
        }
        if (g_nb.slot_protocol_original)
            g_nb.slot_protocol_original(session);
    } catch (...) {}
}

struct PluginPacketSpan {
    const uint8_t* begin;
    const uint8_t* end;
};

static uint8_t plugin_channel_packet_id() {
    return g_nb.c_plugin_channel_packet_id.bound
               ? static_cast<uint8_t>(g_nb.c_plugin_channel_packet_id.value)
               : uint8_t{0xD0};
}

static bool match_plugin_channel_frame(const uint8_t* data, size_t remaining, size_t* out_frame_len) {
    constexpr size_t kMinFrameBytes = 8;
    if (!data || remaining < kMinFrameBytes) return false;
    if (data[0] != plugin_channel_packet_id()) return false;
    const uint16_t inner_len = static_cast<uint16_t>(
        static_cast<uint16_t>(data[1]) | (static_cast<uint16_t>(data[2]) << 8));
    if (inner_len < 5u) return false;
    const size_t total_len = static_cast<size_t>(inner_len) + 3u;
    if (total_len > remaining) return false;
    if (data[3] != 'D' || data[4] != '2' || data[5] != 'R' || data[6] != 'L') return false;
    if (data[7] != 1u) return false;
    if (out_frame_len) *out_frame_len = total_len;
    return true;
}

/* frame (also passed to core_is_loader_plugin_message) is a 16-byte stack-allocated PluginPacketSpan { const uint8_t* begin; const uint8_t* end; } from the client inbound packet pump, NOT a native D2R UIMessage; never route it to ol_core_callbacks::onUiMessage. */
static bool NONAME_192(void* frame) {
    try {
        if (g_nb.core_plugin_channel_client_packet && frame) {
            PluginPacketSpan span{};
            std::memcpy(&span, frame, sizeof(span));
            if (span.begin && span.end && span.end > span.begin) {
                const size_t len = static_cast<size_t>(span.end - span.begin);
                size_t frame_len = 0;
                if (match_plugin_channel_frame(span.begin, len, &frame_len) && frame_len == len &&
                    g_nb.core_plugin_channel_client_packet(span.begin, static_cast<uint32_t>(frame_len)) != 0)
                    return true;
            }
        }
        if (g_nb.core_is_loader_plugin_message &&
            g_nb.core_is_loader_plugin_message(frame))
            return true;
        if (g_nb.slot_frame_passthrough)
            return g_nb.slot_frame_passthrough(frame);
    } catch (...) {}
    return false;
}

/* Calls the server manager's start-listener method: a byte offset into the method table that mgr points at. */
static void* NONAME_205(void* mgr, uint16_t port) {
    try {
        if (!g_nb.listener_slot_bound) {
            log_unbound("StartTCPIPHost", "game.const.server_manager.start_listener_slot");
            return nullptr;
        }
        if (!mgr) return nullptr;
        char* table = nullptr;
        std::memcpy(&table, mgr, sizeof(table));
        if (!table) return nullptr;
        void* method = nullptr;
        std::memcpy(&method, table + g_nb.c_start_listener_slot, sizeof(method));
        if (!method) return nullptr;
        uint16_t effective_port = port;
        const uint16_t override_port = g_tcpip_host_port_override.exchange(0, std::memory_order_acq_rel);
        if (override_port != 0) {
            effective_port = override_port;
        } else if (g_nb.var_tcpip_port && *g_nb.var_tcpip_port != 0 && port == 4000u) {
            effective_port = *g_nb.var_tcpip_port;
        }
        return reinterpret_cast<void* (*)(void*, uint16_t)>(method)(mgr, effective_port);
    } catch (...) {}
    return nullptr;
}

static void* NONAME_206(int32_t mode, const char* host, uint16_t port) {
    void* ret = nullptr;
    try {
        if (!g_nb.fn_net_client_session_start) {
            log_unbound("JoinTCPIPGame", "game.fn.net_client_session_start");
        } else {
            ret = g_nb.fn_net_client_session_start(mode, host, port);
        }
    } catch (...) {}
    g_tcpip_join_attempts.fetch_add(1, std::memory_order_release);
    return ret;
}

static void* NONAME_207(void* ctx, const char* param, intptr_t extra) {
    try {
        if (g_nb.flag_host_override_active && *g_nb.flag_host_override_active) {
            if (g_nb.slot_host_param_original)
                return g_nb.slot_host_param_original(ctx, g_nb.core_host_override_string, extra);
        }
        if (g_nb.slot_host_param_original)
            return g_nb.slot_host_param_original(ctx, param, extra);
    } catch (...) {}
    return nullptr;
}

static uint8_t NONAME_208(void* ctx) {
    try {
        if (g_nb.flag_host_override_active && *g_nb.flag_host_override_active) {
            return 1;
        }
        if (g_nb.slot_host_getter_original)
            return g_nb.slot_host_getter_original(ctx);
    } catch (...) {}
    return 0;
}

static const char* lookup_text_or(const char* key, const char* fallback) {
    const char* text = ol::cr::tables::text_lookup("d2r", key, true);
    return (text && text[0]) ? text : fallback;
}

static const char* NONAME_214(void* panel) {
    try {
        if (!g_nb.fn_mp_panel_build_text) {
            log_unbound("MultiplayerPanelText", "game.fn.mp_panel_build_text");
            return kEmptyText;
        }
        bool has_automap = false;
        ol::cr::noname::AutomapSettings automap{};
        if (panel && g_nb.settings_automap) {
            automap = g_nb.settings_automap();
            has_automap = true;
            auto* bytes = static_cast<uint8_t*>(panel);
            if (g_nb.f_mp_panel_show_area_name.bound) {
                bytes[g_nb.f_mp_panel_show_area_name.offset] = automap.show_area_name ? 1 : 0;
            }
            if (g_nb.f_mp_panel_show_game_version.bound) {
                bytes[g_nb.f_mp_panel_show_game_version.offset] = automap.show_game_version ? 1 : 0;
            }
            if (g_nb.f_mp_panel_show_game_difficulty.bound) {
                bytes[g_nb.f_mp_panel_show_game_difficulty.offset] = automap.show_game_difficulty ? 1 : 0;
            }
            if (g_nb.f_mp_panel_show_game_ip_address.bound) {
                bool is_tcpip = false;
                if (g_nb.fn_get_launch_parameters && g_nb.f_launch_game_mode.bound) {
                    if (const auto* lp = static_cast<const uint8_t*>(g_nb.fn_get_launch_parameters())) {
                        uint32_t mode = 0;
                        std::memcpy(&mode, lp + g_nb.f_launch_game_mode.offset, sizeof(mode));
                        is_tcpip = (mode == 5u || mode == 7u);
                    }
                }
                bytes[g_nb.f_mp_panel_show_game_ip_address.offset] = (automap.show_game_ip_address && is_tcpip) ? 1 : 0;
            }
            if (g_nb.f_mp_panel_show_game_type_expansion.bound) {
                bytes[g_nb.f_mp_panel_show_game_type_expansion.offset] = automap.show_game_type_expansion ? 1 : 0;
            }
        }
        const char* result = g_nb.fn_mp_panel_build_text(panel);
        if (has_automap && g_nb.f_mp_panel_info_text.bound && g_nb.f_string_data.bound &&
            g_nb.f_string_size.bound && g_nb.fn_string_assign) {
            auto* info_str = static_cast<uint8_t*>(panel) + g_nb.f_mp_panel_info_text.offset;
            const char* data_ptr = nullptr;
            size_t size = 0;
            std::memcpy(&data_ptr, info_str + g_nb.f_string_data.offset, sizeof(data_ptr));
            std::memcpy(&size, info_str + g_nb.f_string_size.offset, sizeof(size));
            const std::string text = (data_ptr && size > 0) ? std::string(data_ptr, size) : std::string();

            std::string_view sv(text);
            while (!sv.empty() && sv.back() == '\n') {
                sv.remove_suffix(1);
            }
            std::vector<std::string> lines;
            if (!sv.empty()) {
                size_t pos = 0;
                while (pos <= sv.size()) {
                    const size_t nl = sv.find('\n', pos);
                    if (nl == std::string_view::npos) {
                        lines.emplace_back(sv.substr(pos));
                        break;
                    }
                    lines.emplace_back(sv.substr(pos, nl - pos));
                    pos = nl + 1;
                }
            }

            for (std::string& line : lines) {
                if (line == "Garden") {
                    line = "ROTW";
                }
            }

            if (automap.show_game_id && g_nb.fn_session_game_id) {
                const char* game_id = g_nb.fn_session_game_id();
                if (game_id && game_id[0]) {
                    std::string id_line(lookup_text_or("d2rloader:D2RLoaderAutomapGameId", "ID"));
                    id_line.append(": ");
                    id_line.append(game_id);
                    const std::string game_prefix(lookup_text_or("d2r:automapgame", "Game: "));
                    auto insert_at = lines.end();
                    for (auto cur = lines.begin(); cur != lines.end(); ++cur) {
                        if (cur->starts_with(game_prefix)) {
                            insert_at = cur + 1;
                            break;
                        }
                    }
                    lines.insert(insert_at, std::move(id_line));
                }
            }

            if (automap.show_current_mod) {
                const char* mod_name = g_nb.fn_mod_name ? g_nb.fn_mod_name() : nullptr;
                if (!mod_name || !mod_name[0]) {
                    mod_name = lookup_text_or("d2rloader:D2RLoaderAutomapVanilla", "OpenLoader");
                }
                lines.emplace_back(mod_name);
            }

            std::string composed;
            for (size_t i = 0; i < lines.size(); ++i) {
                if (i > 0) composed.push_back('\n');
                composed.append(lines[i]);
            }
            if (composed != text) {
                g_nb.fn_string_assign(info_str, composed.data(), composed.size());
                const char* updated = nullptr;
                std::memcpy(&updated, info_str + g_nb.f_string_data.offset, sizeof(updated));
                return updated ? updated : kEmptyText;
            }
        }
        return result;
    } catch (...) {}
    return kEmptyText;
}

// Optional forward: when unbound, leave buf untouched, log once, and return an empty string.
static const char* NONAME_215(char* buf, const void* address) {
    try {
        if (!g_nb.fn_net_address_to_text) {
            if (!g_address_unbound_logged.exchange(true)) {
                log_line("WARN", "MultiplayerPanelAddress: game.fn.net_address_to_text is unbound; the host-address line stays empty");
                (void)ol_cr_record(215, OL_CR_KIND_UNBOUND, "game.fn.net_address_to_text", OL_CR_RETURN_ADDRESS());
            }
            return kEmptyText;
        }
        return g_nb.fn_net_address_to_text(buf, address);
    } catch (...) {}
    return kEmptyText;
}

/* ── §10: Diagnostics exports ────────────────────────────────────────── */

/* Reads no argument and never asks the caller to break into the debugger. */
static bool NONAME_107(void) { return false; }

static uintptr_t NONAME_223(void* security, uint32_t stack_size, void* start, void* arg,
                            uint32_t init_flags, uint32_t* thread_id) {
    if (!g_nb.fn_begin_thread) {
        log_unbound("BeginThread", "game.fn.begin_thread");
        return 0;
    }
    const uintptr_t handle = g_nb.fn_begin_thread(security, stack_size, start, arg, init_flags, thread_id);
    if (!handle) log_line("ERROR", "BeginThread: the game's thread start returned no handle");
    return handle;
}

/* ── §11: Game-logic exports ─────────────────────────────────────────── */

/* The two layout floats are dropped; the overlay loses one same-line step. */
static void NONAME_218(float offset, float spacing) {
    (void)offset;
    (void)spacing;
}

static void* NONAME_184(void* device, void* adapter) {
    if (!g_nb.fn_memory_budget) {
        log_unbound("MemoryBudget", "game.fn.memory_budget");
        return nullptr;
    }
    return g_nb.fn_memory_budget(device, adapter);
}

static void NONAME_185(uint32_t* target, uint32_t value) {
    if (!target) return;
    target[0] = value;
    target[1] = 0xFFFFFFFFu;
    target[2] = 0xFFFFFFFFu;
    target[3] = 0xFFFFFFFFu;
}

/* Texture array creation. The game passes the output handle, the array name
 * (a string object the callee takes ownership of), the member texture names,
 * their count and a trailing flag byte; it checks the returned bool. The game
 * routine bound here takes the first four unchanged. The flag's meaning is not
 * known yet, so it is accepted and ignored. On a failed build the handle left
 * in the slot is cleared and released, as the spec (noname.md 11.9) requires. */
static bool NONAME_1135(void** out, void* name, const char* const* names, uint32_t count, uint8_t flag) {
    (void)flag;
    try {
        if (!g_nb.slot_query_1135) return false;
        if (g_nb.slot_query_1135(out, name, names, count)) return true;
        if (out) {
            void* p = *out;
            *out = nullptr;
            if (p && g_nb.slot_release_1135)
                g_nb.slot_release_1135(p);
        }
    } catch (...) {}
    return false;
}

/* Encounter hooks */
static void NONAME_1070(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.slot_encounter_1070)
            g_nb.slot_encounter_1070(a, b, c, d);
    } catch (...) {}
}

/* The monster-death observer only watches; the desecrated-zone encounter feature is not implemented. */
static void NONAME_1071(void* /*game*/, void* /*monster*/, void* /*room*/) {}

static void NONAME_1111(void* game, const void* message) {
    try {
        if (!g_nb.fn_broadcast_to_clients) {
            log_unbound("BroadcastToClients", "game.fn.broadcast_to_clients");
            return;
        }
        g_nb.fn_broadcast_to_clients(game, message);
    } catch (...) {}
}

/* A failing warning must not change the result: the game skips room population on 0. */
static void warn_counter_unbound(const void* caller) {
    if (g_counter_unbound_logged.exchange(true)) return;
    try {
        log_line("WARN", "RoomActivation: game.field.level_entry.activation_count is unbound; the room activation count is not advanced");
        (void)ol_cr_record(1117, OL_CR_KIND_UNBOUND, "game.field.level_entry.activation_count", caller);
    } catch (...) {}
}

/* Counts the room activation (when its counter is bound) and returns the room's level id; the game skips room population on 0. */
static int32_t NONAME_1117(void* game, void* room) {
    const void* const caller = OL_CR_RETURN_ADDRESS();
    try {
        if (!game || !room) return 0;
        const char* const unbound = !g_nb.fn_room_level_id ? "game.fn.room_level_id"
            : !g_nb.fn_room_level_id_drlg ? "game.fn.room_level_id_drlg"
            : !g_nb.level_table_bound ? "game.field.level_table"
            : nullptr;
        if (unbound) {
            log_unbound("RoomActivation", unbound);
            return 0;
        }
        const int32_t id = g_nb.fn_room_level_id(room);
        if (id < 1 || id > 0xFFFF) return 0;
        char* const* table = nullptr;
        std::memcpy(&table, static_cast<char*>(game) + g_nb.f_level_table, sizeof(table));
        if (!table) return 0;
        char* const entry = table[id];
        if (!entry) return 0;
        if (g_nb.level_count_bound) {
            uint32_t count = 0;
            std::memcpy(&count, entry + g_nb.f_level_entry_activation_count, sizeof(count));
            ++count;
            std::memcpy(entry + g_nb.f_level_entry_activation_count, &count, sizeof(count));
        } else {
            warn_counter_unbound(caller);
        }
        const int32_t level = g_nb.fn_room_level_id_drlg(room);
        return level < 1 ? 0 : level;
    } catch (...) {}
    return 0;
}

static void NONAME_1145(void* request, void* monster) {
    try {
        if (!g_nb.fn_spawn_monster_minions) {
            log_unbound("SpawnMonsterMinions", "game.fn.spawn_monster_minions");
            return;
        }
        g_nb.fn_spawn_monster_minions(request, monster);
    } catch (...) {}
}

static uint16_t NONAME_1146(void* game, void* monster, int32_t difficulty, uint8_t alt) {
    try {
        if (!g_nb.fn_monster_treasure_class) {
            log_unbound("MonsterTreasureClass", "game.fn.monster_treasure_class");
            return 0;
        }
        return g_nb.fn_monster_treasure_class(game, monster, difficulty, alt);
    } catch (...) {}
    return 0;
}

static void NONAME_1147(void* monster, int32_t a, int32_t b, int32_t c, int32_t d) {
    try {
        if (!g_nb.fn_apply_monster_tier) {
            log_unbound("ApplyMonsterTier", "game.fn.apply_monster_tier");
            return;
        }
        g_nb.fn_apply_monster_tier(monster, a, b, c, d);
    } catch (...) {}
}

static void NONAME_1164(void* game, void* monster, int32_t a, int32_t lo, int32_t hi, void* ctx) {
    try {
        if (!g_nb.fn_roll_monster_modifiers) {
            log_unbound("RollMonsterModifiers", "game.fn.roll_monster_modifiers");
            return;
        }
        g_nb.fn_roll_monster_modifiers(game, monster, a, lo, hi, ctx);
    } catch (...) {}
}

static void NONAME_1165(void* game, void* monster, int32_t modifier, int32_t flag) {
    try {
        if (!g_nb.fn_assign_monster_modifier) {
            log_unbound("AssignMonsterModifier", "game.fn.assign_monster_modifier");
            return;
        }
        g_nb.fn_assign_monster_modifier(game, monster, modifier, flag);
    } catch (...) {}
}

/* ── §12: Plugin-host exports ────────────────────────────────────────── */

static bool NONAME_161(const char* path, uint8_t set) {
    if (!g_nb.slot_load_string_file) {
        log_unbound("LoadStringFile", "game.slot.load_string_file");
        return false;
    }
    return g_nb.slot_load_string_file(path, set);
}

/* The game's client-to-server message dispatcher returns a per-message code that the caller compares, so it passes through unchanged. */
static int32_t NONAME_191(void* game, void* client, const uint8_t* packet, int32_t size) {
    try {
        const bool check_channel = g_nb.c_plugin_channel_packet_id.bound ||
                                   g_nb.core_plugin_channel_server_packet != nullptr;
        if (check_channel && packet && size != 0 && packet[0] == plugin_channel_packet_id()) {
            if (g_nb.core_plugin_channel_server_packet && client && g_nb.f_client_id.bound) {
                if (size > 0)
                    (void)g_nb.core_plugin_channel_server_packet(read_at<uint32_t>(client, g_nb.f_client_id), packet,
                                                                 static_cast<uint32_t>(size));
                return 0;
            }
            if (!g_plugin_channel_logged.exchange(true))
                log_line("WARN", "PluginChannelFilter: dropped a loader plugin-channel packet");
            return 0;
        }
        if (!g_nb.fn_server_dispatch_client_message) {
            log_unbound_once(g_dispatch_unbound_logged, "PluginChannelFilter", "game.fn.server_dispatch_client_message");
            return 0;
        }
        return g_nb.fn_server_dispatch_client_message(game, client, packet, size);
    } catch (...) {}
    return 0;
}

static int32_t server_receive_stock(intptr_t decoder, intptr_t span, intptr_t c, intptr_t d) {
    return g_nb.slot_dispatch_outbound && g_nb.slot_dispatch_outbound(decoder, span, c, d) == 1 ? 1 : 0;
}

static int32_t server_receive_stock(intptr_t decoder, const PluginPacketSpan& span, intptr_t c, intptr_t d) {
    return server_receive_stock(decoder, reinterpret_cast<intptr_t>(&span), c, d);
}

// The caller drops the client when this returns 1, so only a stock decoder error may produce it.
static int32_t NONAME_193(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (!g_nb.core_plugin_channel_server_packet || a == 0 || b == 0)
            return server_receive_stock(a, b, c, d);
        PluginPacketSpan span{};
        std::memcpy(&span, reinterpret_cast<const void*>(b), sizeof(span));
        if (!span.begin || !span.end || span.end < span.begin)
            return server_receive_stock(a, b, c, d);
        if (const char* missing = missing_field({
                {&g_nb.f_net_conn_node_client_id, "game.field.net_conn_node.client_id"},
                {&g_nb.f_net_conn_node_decoder, "game.field.net_conn_node.decoder"},
            })) {
            log_unbound_once(g_server_receive_unbound_logged, "ServerReceive", missing);
            return server_receive_stock(a, b, c, d);
        }
        uint32_t client_id = 0;
        std::memcpy(&client_id,
                    reinterpret_cast<const uint8_t*>(a) - g_nb.f_net_conn_node_decoder.offset +
                        g_nb.f_net_conn_node_client_id.offset,
                    sizeof(client_id));
        const uint8_t* cur = span.begin;
        do {
            const uint8_t* scan = cur;
            size_t frame_len = 0;
            bool found = false;
            while (static_cast<size_t>(span.end - scan) >= 8u) {
                if (match_plugin_channel_frame(scan, static_cast<size_t>(span.end - scan), &frame_len)) {
                    found = true;
                    break;
                }
                ++scan;
            }
            if (!found)
                return server_receive_stock(a, PluginPacketSpan{cur, span.end}, c, d);
            if (cur < scan && server_receive_stock(a, PluginPacketSpan{cur, scan}, c, d) == 1)
                return 1;
            const int32_t handled =
                g_nb.core_plugin_channel_server_packet(client_id, scan, static_cast<uint32_t>(frame_len));
            if (handled == 0 && server_receive_stock(a, PluginPacketSpan{scan, scan + frame_len}, c, d) == 1)
                return 1;
            cur = scan + frame_len;
        } while (cur < span.end);
    } catch (...) {}
    return 0;
}

// The game tests the result against 1.
static int32_t NONAME_194(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (!g_nb.core_plugin_channel_client_packet || a == 0 || b == 0) {
            if (g_nb.slot_dispatch_inbound)
                return g_nb.slot_dispatch_inbound(a, b, c, d) == 1 ? 1 : 0;
            return 0;
        }
        PluginPacketSpan span{};
        std::memcpy(&span, reinterpret_cast<const void*>(b), sizeof(span));
        if (!span.begin || !span.end || span.end < span.begin) {
            if (g_nb.slot_dispatch_inbound)
                return g_nb.slot_dispatch_inbound(a, b, c, d) == 1 ? 1 : 0;
            return 0;
        }
        const uint8_t* cur = span.begin;
        while (cur < span.end) {
            const uint8_t* scan = cur;
            size_t frame_len = 0;
            bool found = false;
            while (static_cast<size_t>(span.end - scan) >= 8u) {
                if (match_plugin_channel_frame(scan, static_cast<size_t>(span.end - scan), &frame_len)) {
                    found = true;
                    break;
                }
                ++scan;
            }
            if (!found) {
                if (g_nb.slot_dispatch_inbound) {
                    PluginPacketSpan tail{cur, span.end};
                    return g_nb.slot_dispatch_inbound(a, reinterpret_cast<intptr_t>(&tail), c, d) == 1 ? 1 : 0;
                }
                return 0;
            }
            if (cur < scan && g_nb.slot_dispatch_inbound) {
                PluginPacketSpan prefix{cur, scan};
                if (g_nb.slot_dispatch_inbound(a, reinterpret_cast<intptr_t>(&prefix), c, d) == 1)
                    return 1;
            }
            const int handled = g_nb.core_plugin_channel_client_packet(
                scan, static_cast<uint32_t>(frame_len));
            if (handled == 0 && g_nb.slot_dispatch_inbound) {
                PluginPacketSpan slice{scan, scan + frame_len};
                if (g_nb.slot_dispatch_inbound(a, reinterpret_cast<intptr_t>(&slice), c, d) == 1)
                    return 1;
            }
            cur = scan + frame_len;
        }
    } catch (...) {}
    return 0;
}

constexpr uint32_t kFloorItemLimitDefault = 32;
constexpr uint32_t kFloorItemLimitMax = 128;

/* The host may rewrite the setting on a config reload while the game thread reads it; a load of an in-range value never returns 0. */
static uint32_t NONAME_217(void) {
    try {
        if (g_nb.config_floor_item_display_limit) {
            const uint32_t limit = std::atomic_ref<uint32_t>(*g_nb.config_floor_item_display_limit).load(std::memory_order_relaxed);
            if (limit >= kFloorItemLimitDefault && limit <= kFloorItemLimitMax) return limit;
        }
    } catch (...) {}
    return kFloorItemLimitDefault;
}

/* The monster-death event handed to plugin listeners: the same 0x38-byte layout as the plugin SDK's. */
struct MonsterDeathEventWire {
    uint32_t size;
    uint32_t flags;
    uint32_t game_id;
    uint32_t difficulty;
    int32_t level_id;
    uint32_t reserved;
    uint32_t monster_type;
    uint32_t monster_id;
    uint32_t monster_class;
    uint32_t monster_reserved;
    int32_t killer_type;
    int32_t killer_id;
    int32_t killer_class;
    uint32_t killer_reserved;
};
static_assert(sizeof(MonsterDeathEventWire) == 0x38, "monster-death event layout");

constexpr int32_t kNoUnit = -1;

static const char* missing_death_binding() {
    if (const char* field = missing_field({
        {&g_nb.f_death_event_unit, "game.field.death_event.unit"},
        {&g_nb.f_death_event_killer, "game.field.death_event.killer"},
        {&g_nb.f_game_id, "game.field.game.id"},
        {&g_nb.f_game_difficulty, "game.field.game.difficulty"},
        {&g_nb.f_unit_kind, "game.field.unit.kind"},
        {&g_nb.f_unit_class_id, "game.field.unit.class_id"},
        {&g_nb.f_unit_id, "game.field.unit.id"},
        {&g_nb.f_unit_data, "game.field.unit.data"},
        {&g_nb.f_monster_level_id, "game.field.monster_data.level_id"},
    })) return field;
    return g_nb.c_unit_kind_monster.bound ? nullptr : "game.const.unit_kind_monster";
}

/* True when a plugin event is due; fills it from the game objects, which the game's own handler may change afterwards. */
static bool capture_death_event(void* game, void* death_event, MonsterDeathEventWire& event) {
    if (!game || !death_event) return false;
    void* unit = read_at<void*>(death_event, g_nb.f_death_event_unit);
    if (!unit || read_at<uint32_t>(unit, g_nb.f_unit_kind) != static_cast<uint32_t>(g_nb.c_unit_kind_monster.value))
        return false;
    void* killer = read_at<void*>(death_event, g_nb.f_death_event_killer);
    void* unit_data = read_at<void*>(unit, g_nb.f_unit_data);
    event = MonsterDeathEventWire{};
    event.size = sizeof(event);
    event.game_id = read_at<uint16_t>(game, g_nb.f_game_id);
    event.difficulty = read_at<uint8_t>(game, g_nb.f_game_difficulty);
    event.level_id = unit_data ? read_at<int32_t>(unit_data, g_nb.f_monster_level_id) : kNoUnit;
    event.monster_type = 1;
    event.monster_id = read_at<uint32_t>(unit, g_nb.f_unit_id);
    event.monster_class = read_at<uint32_t>(unit, g_nb.f_unit_class_id);
    event.killer_type = killer ? read_at<int32_t>(killer, g_nb.f_unit_kind) : kNoUnit;
    event.killer_id = killer ? read_at<int32_t>(killer, g_nb.f_unit_id) : kNoUnit;
    event.killer_class = killer ? read_at<int32_t>(killer, g_nb.f_unit_class_id) : kNoUnit;
    return true;
}

/* The game's own handler always runs first; plugin listeners see the death after it. */
static void NONAME_1370(void* game, void* death_event) {
    try {
        if (!g_nb.slot_monster_death_original) {
            log_unbound_once(g_death_unbound_logged, "DispatchMonsterDeath", "game.slot.monster_death_original");
            return;
        }
        MonsterDeathEventWire event;
        bool dispatch = false;
        if (g_nb.core_dispatch_monster_death) {
            if (const char* missing = missing_death_binding()) {
                log_unbound_once(g_death_unbound_logged, "DispatchMonsterDeath", missing);
            } else {
                dispatch = capture_death_event(game, death_event, event);
            }
        }
        g_nb.slot_monster_death_original(game, death_event);
        if (dispatch) g_nb.core_dispatch_monster_death(&event);
    } catch (...) {}
}

/* ── §13: Register-adapter stubs ─────────────────────────────────────── */

extern "C" void ol_cr_noname_1073_body(intptr_t a, intptr_t b, intptr_t c, intptr_t d) {
    try {
        if (g_nb.core_encounter_cheat_helper)
            g_nb.core_encounter_cheat_helper(a, b, c, d);
    } catch (...) {}
}

extern "C" uint32_t ol_cr_noname_1342_limit(void) {
    try {
        if (g_nb.flag_extended_limits && *g_nb.flag_extended_limits)
            return 0xffff;
        return 0x100000;
    } catch (...) {}
    return 0x100000;
}

/* ── §14: package-cache async operations (1361, 1362, 1367, 1368) and time (1369) ── */

/* Winsock struct timeval layout: ordinal 1369 fills the game's select() timeout. */
struct Timeval32 {
    int32_t seconds;
    int32_t microseconds;
};

static void NONAME_1369(int64_t nanoseconds, Timeval32* out) {
    if (!out) return;
    constexpr int64_t kNanosPerSecond = 1000000000;
    constexpr int64_t kNanosPerMicro = 1000;
    out->seconds = static_cast<int32_t>(nanoseconds / kNanosPerSecond);
    out->microseconds = static_cast<int32_t>((nanoseconds % kNanosPerSecond) / kNanosPerMicro);
}

/* ── Task container drain (1361) ─────────────────────────────────────── */

struct DrainFrame {
    const void* container;
    const DrainFrame* previous;
};

thread_local const DrainFrame* t_drain_head = nullptr;

class DrainScope {
public:
    explicit DrainScope(const void* container) : frame_{container, t_drain_head} { t_drain_head = &frame_; }
    ~DrainScope() { t_drain_head = frame_.previous; }
    DrainScope(const DrainScope&) = delete;
    DrainScope& operator=(const DrainScope&) = delete;

private:
    DrainFrame frame_;
};

static const char* missing_task_binding() {
    if (!g_nb.task_container_snapshot) return "core.fn.task_container_snapshot";
    if (!g_nb.task_container_remove) return "core.fn.task_container_remove";
    if (!g_nb.task_container_close_if_empty) return "core.fn.task_container_close_if_empty";
    if (!g_nb.task_item_claim_cancel) return "core.fn.task_item_claim_cancel";
    if (!g_nb.task_item_cancel) return "core.fn.task_item_cancel";
    if (!g_nb.task_item_finished) return "core.fn.task_item_finished";
    if (!g_nb.task_item_release) return "core.fn.task_item_release";
    return nullptr;
}

enum class DrainPass { Empty, Progress, Running };

/* One snapshot-cancel-remove pass; never holds the container lock across an item call. */
static DrainPass drain_pass(void* container, std::vector<void*>& items) {
    const uint32_t total = g_nb.task_container_snapshot(container, items.data(), static_cast<uint32_t>(items.size()));
    if (total == 0) {
        /* The binding answers true when the container is empty under its exclusive lock; a later registration restarts the drain. */
        return g_nb.task_container_close_if_empty(container) ? DrainPass::Empty : DrainPass::Progress;
    }
    const size_t held = total < items.size() ? total : items.size();
    bool running = false;
    for (size_t i = 0; i < held; ++i) {
        void* item = items[i];
        try {
            if (g_nb.task_item_claim_cancel(item)) g_nb.task_item_cancel(item);
            if (g_nb.task_item_finished(item)) g_nb.task_container_remove(container, item);
            else running = true;
        } catch (...) { running = true; }
        g_nb.task_item_release(item);
    }
    if (total > items.size()) items.resize(total);
    return running ? DrainPass::Running : DrainPass::Progress;
}

static void NONAME_1361(void* container) {
    try {
        if (const char* missing = missing_task_binding()) {
            log_unbound("CancelDrainTaskContainer", missing);
            return;
        }
        DrainScope scope(container);
        std::vector<void*> items(16);
        for (DrainPass pass; (pass = drain_pass(container, items)) != DrainPass::Empty;)
            if (pass == DrainPass::Running) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } catch (...) {}
}

/* A cancel by id is skipped while this thread drains the manager's own container: the drain reaps every operation anyway. */
static void NONAME_1362(void* manager, uint64_t op_id) {
    try {
        if (!g_nb.slot_async_cancel_by_id) {
            log_unbound("CancelAsyncOpById", "game.slot.async_cancel_by_id");
            return;
        }
        if (manager) {
            if (!g_nb.f_manager_container.bound) {
                log_unbound("CancelAsyncOpById", "game.field.async_manager.container");
                return;
            }
            if (ol_cr_noname_thread_is_draining(at_offset(manager, g_nb.f_manager_container))) return;
        }
        g_nb.slot_async_cancel_by_id(manager, op_id);
    } catch (...) {}
}

/* The game's cancel method for a span-stream download only withdrew the request; this also completes the operation. */
static void NONAME_1367(void* op) {
    try {
        if (!op) return;
        const char* missing = missing_field({
            {&g_nb.f_span_state, "game.field.span_op.state"},
            {&g_nb.f_span_pending_request, "game.field.span_op.pending_request"},
            {&g_nb.f_span_owner, "game.field.span_op.owner"},
            {&g_nb.f_span_completion_interface, "game.field.span_op.completion_interface"},
            {&g_nb.f_owner_request_queue, "game.field.span_owner.request_queue"},
        });
        if (!missing && !g_nb.fn_request_queue_withdraw) missing = "game.fn.request_queue_withdraw";
        if (!missing && !g_nb.fn_span_op_complete) missing = "game.fn.span_op_complete";
        if (!missing && !g_nb.c_span_state_finished.bound) missing = "game.const.span_op_state_finished";
        if (missing) {
            log_unbound_once(g_span_unbound_logged, "CancelSpanStreamOp", missing);
            return;
        }
        if (read_at<uint8_t>(op, g_nb.f_span_state) == static_cast<uint8_t>(g_nb.c_span_state_finished.value)) return;
        void* request = read_at<void*>(op, g_nb.f_span_pending_request);
        if (!request) return;
        void* owner = read_at<void*>(op, g_nb.f_span_owner);
        if (!owner) return;
        if (g_nb.fn_request_queue_withdraw(at_offset(owner, g_nb.f_owner_request_queue), request))
            g_nb.fn_span_op_complete(at_offset(op, g_nb.f_span_completion_interface), request, 0);
    } catch (...) {}
}

/* A request that was cancelled drops its late result and only frees the payload. */
static void NONAME_1368(void* request, void* handle, uint8_t result, uint32_t detail,
                        void* payload, void* ranges, uint32_t range_count) {
    try {
        if (!g_nb.f_op_cancel_flag.bound) {
            log_unbound("DataRequestCompletionFilter", "game.field.async_op.cancel_flag");
            return;
        }
        if (!request) return;
        if (read_at<uint8_t>(request, g_nb.f_op_cancel_flag) & 1u) {
            if (!payload) return;
            if (g_nb.fn_payload_release) g_nb.fn_payload_release(payload);
            else log_unbound("DataRequestCompletionFilter", "game.fn.payload_release");
            return;
        }
        if (g_nb.slot_data_request_complete)
            g_nb.slot_data_request_complete(request, handle, result, detail, payload, ranges, range_count);
        else
            log_unbound("DataRequestCompletionFilter", "game.slot.data_request_complete");
    } catch (...) {}
}

/* ── §15: Render-maths exports ───────────────────────────────────────── */

/* A bounding box is two float4: min at +0x00 and max at +0x10, with w written as 1. Matrices are 16 floats in row-vector layout. */
struct BoxMath {
    static constexpr float kHalf = 0.5f;

    static float load(const void* base, size_t index) {
        float v;
        std::memcpy(&v, static_cast<const char*>(base) + index * sizeof(float), sizeof(v));
        return v;
    }

    static void store(void* base, size_t index, float v) {
        std::memcpy(static_cast<char*>(base) + index * sizeof(float), &v, sizeof(v));
    }

    /* Output axis j of the point (x, y, z) mapped through the matrix: x*row0 + y*row1 + z*row2 + row3. */
    static float centre(const void* m, size_t j, float x, float y, float z) {
        return ((x * load(m, j) + y * load(m, 4 + j)) + z * load(m, 8 + j)) + load(m, 12 + j);
    }

    /* Output axis j of the half-extents (x, y, z) taken through the matrix with absolute values. */
    static float extent(const void* m, size_t j, float x, float y, float z) {
        return (std::fabs(x * load(m, j)) + std::fabs(y * load(m, 4 + j))) + std::fabs(z * load(m, 8 + j));
    }
};

/* Transforms an axis-aligned box by a matrix: the new box holds the transformed centre plus and minus the rotated half-extents. */
static void NONAME_220(const void* box, const void* matrix, void* out) {
    try {
        if (!box || !matrix || !out) return;
        float c[3], e[3];
        for (size_t i = 0; i < 3; ++i) {
            const float lo = BoxMath::load(box, i);
            const float hi = BoxMath::load(box, 4 + i);
            c[i] = (lo + hi) * BoxMath::kHalf;
            e[i] = (hi - lo) * BoxMath::kHalf;
        }
        for (size_t j = 0; j < 3; ++j) {
            const float centre = BoxMath::centre(matrix, j, c[0], c[1], c[2]);
            const float extent = BoxMath::extent(matrix, j, e[0], e[1], e[2]);
            BoxMath::store(out, j, centre - extent);
            BoxMath::store(out, 4 + j, extent + centre);
        }
        BoxMath::store(out, 3, 1.0f);
        BoxMath::store(out, 7, 1.0f);
    } catch (...) {}
}

/* A reflection plane is flat in its local y: only its centre (x, y, z at +0x00), width (+0x18) and depth (+0x20) matter. */
static void NONAME_221(const void* plane, const void* matrix, void* out_box, void* out_centre) {
    try {
        if (!plane || !matrix || !out_box || !out_centre) return;
        constexpr size_t kWidth = 6;
        constexpr size_t kDepth = 8;
        const float half_width = BoxMath::load(plane, kWidth) * BoxMath::kHalf;
        const float half_depth = BoxMath::load(plane, kDepth) * BoxMath::kHalf;
        const float x = BoxMath::load(plane, 0);
        const float y = BoxMath::load(plane, 1);
        const float z = BoxMath::load(plane, 2);
        for (size_t j = 0; j < 3; ++j) {
            const float centre = BoxMath::centre(matrix, j, x, y, z);
            const float extent = BoxMath::extent(matrix, j, half_width, 0.0f, half_depth);
            BoxMath::store(out_centre, j, centre);
            BoxMath::store(out_box, j, centre - extent);
            BoxMath::store(out_box, 4 + j, extent + centre);
        }
        BoxMath::store(out_centre, 3, 1.0f);
        BoxMath::store(out_box, 3, 1.0f);
        BoxMath::store(out_box, 7, 1.0f);
    } catch (...) {}
}

/* A reflective plane is too small: forward the warning to the game's logger, or do nothing if it is unbound. */
static void NONAME_222(const char* mesh, int32_t index) {
    constexpr int32_t kWarnLevel = 4;
    try {
        if (!g_nb.fn_log_message)
            return;
        g_nb.fn_log_message("OpenLoader", kWarnLevel, "OpenLoader", 0,
                            "Reflective plane %d in mesh '%s' is smaller than the minimum size.", index,
                            mesh ? mesh : "(null)");
    } catch (...) {}
}

} /* anonymous namespace */

/* ── §13.9: TXT "Expansion" row test (ordinal 1344) ─────────────────── */

struct TxtRowReader {
    const char* base;
    size_t size;
    uint8_t reserved[0x14];
    uint32_t column_count;
};
static_assert(offsetof(TxtRowReader, column_count) == 0x24, "game TXT reader layout");

namespace {

struct ByteSpan {
    const char* data;
    size_t size;
};

/* A field ends at its NUL; a newline or the end of the span first means the row is malformed. */
static bool take_field(ByteSpan& span, ByteSpan& field) {
    for (size_t i = 0; i < span.size; ++i) {
        const char ch = span.data[i];
        if (ch == '\n') return false;
        if (ch == '\0') {
            field = ByteSpan{span.data, i};
            span = ByteSpan{span.data + i + 1, span.size - i - 1};
            return true;
        }
    }
    return false;
}

static bool is_expansion_row(ByteSpan header, ByteSpan row, uint32_t columns) {
    static constexpr char kMarker[] = "Expansion";
    for (uint32_t column = 0; column < columns; ++column) {
        ByteSpan head{}, cell{};
        if (!take_field(header, head) || !take_field(row, cell)) return false;
        if (head.size != 0 && head.data[0] == '*') continue;
        return cell.size == sizeof(kMarker) - 1 && std::memcmp(cell.data, kMarker, cell.size) == 0;
    }
    return false;
}

} /* anonymous namespace */

extern "C" uint32_t ol_cr_noname_1344_row_check(const char* cursor, const void* reader_ptr) {
    const auto* reader = static_cast<const TxtRowReader*>(reader_ptr);
    if (!cursor || !reader || !reader->base) return 1;
    const auto offset = static_cast<size_t>(reinterpret_cast<uintptr_t>(cursor) -
                                            reinterpret_cast<uintptr_t>(reader->base));
    if (offset >= reader->size) return 1;
    const ByteSpan header{reader->base, reader->size};
    const ByteSpan row{cursor, reader->size - offset};
    return is_expansion_row(header, row, reader->column_count) ? 0u : 1u;
}

/* ── §13.2: name icon (ordinals 1064, 1065) ─────────────────────────── */

// On the Windows target the 1064 and 1065 entry stubs derive context and anchor from the caller's registers.
extern "C" void ol_cr_noname_name_icon(const void* name, const void* second, const void* third,
                                       void* context, void* anchor) {
    try {
        if (g_nb.core_draw_mod_icon && g_nb.core_draw_mod_icon(name, second, third, context, anchor)) return;
        if (g_nb.slot_draw_name_icon) g_nb.slot_draw_name_icon(name, second, third);
    } catch (...) {}
}

/* ── §14: task container drain mark shared with 1362 ─────────────────── */

/* True while the calling thread is inside a 1361 drain of this container; 1362 shares this mark. */
extern "C" void ol_cr_noname_apply_rotw_legacy_graphics_keybind(void) {
    try {
        if (!g_nb.settings_rotw_legacy_graphics_keybind || !g_nb.settings_rotw_legacy_graphics_keybind()) return;
        if (!g_nb.fn_get_render_context || !g_nb.f_render_context_rotw_legacy_graphics.bound) return;
        if (void* ctx = g_nb.fn_get_render_context()) {
            *(static_cast<uint8_t*>(ctx) + g_nb.f_render_context_rotw_legacy_graphics.offset) = 1;
        }
    } catch (...) {}
}

extern "C" void ol_cr_noname_set_overlay_tick(void (*tick)(void)) {
    g_overlay_tick = tick;
}

extern "C" void ol_cr_noname_reset_for_tests(void) {
    reset_controller_route_state();
    g_overlay_tick = nullptr;
}

extern "C" bool ol_cr_noname_thread_is_draining(const void* container) {
    for (const DrainFrame* f = t_drain_head; f; f = f->previous)
        if (f->container == container) return true;
    return false;
}

extern "C" void ol_compat_set_tcpip_host_port(uint16_t port) {
    g_tcpip_host_port_override.store(port, std::memory_order_release);
}

extern "C" uint16_t ol_compat_get_tcpip_host_port(void) {
    return g_tcpip_host_port_override.load(std::memory_order_acquire);
}

extern "C" uint32_t ol_compat_tcpip_join_attempts(void) {
    return g_tcpip_join_attempts.load(std::memory_order_relaxed);
}

// Shared by 1047, 1051 and 1052: Windows stubs forward InventoryGridWidget* (rsi/rbp/rdi) as widget while p1 is Unit*.
extern "C" uint32_t ol_cr_noname_inventory_grid_body(intptr_t p1, uint32_t page, bool flag, void* widget) {
    try {
        constexpr uint32_t kGridClassBound = 1u;
        if (g_nb.c_inventory_page_stash.bound && g_nb.c_inventory_grid_sentinel.bound &&
            static_cast<intptr_t>(page & 0xffu) == g_nb.c_inventory_page_stash.value &&
            g_nb.svc_panel_classify_grid_widget &&
            g_nb.svc_panel_classify_grid_widget(widget, nullptr) == kGridClassBound &&
            g_nb.core_check_inventory_page &&
            g_nb.core_check_inventory_page(p1)) {
            return static_cast<uint32_t>(g_nb.c_inventory_grid_sentinel.value);
        }
        if (g_nb.slot_inventory_grid)
            return g_nb.slot_inventory_grid(p1, page, flag);
    } catch (...) {}
    return 0;
}

/* Entered through ol_cr_noname_1072_entry on the Windows target: `caller_flag` is the caller's r14b, zero-extended. */
extern "C" void ol_cr_noname_1072_body(intptr_t a, intptr_t b, intptr_t c, intptr_t unit, uint64_t caller_flag) {
    try {
        if ((caller_flag & 0xffu) != 0 && unit && g_nb.c_unit_state_1072.bound && g_nb.fn_set_unit_state)
            g_nb.fn_set_unit_state(reinterpret_cast<void*>(unit), static_cast<int32_t>(g_nb.c_unit_state_1072.value), 1);
        if (g_nb.slot_unit_state_1072)
            g_nb.slot_unit_state_1072(a, b, c, unit);
    } catch (...) {}
}

/* ── §13.5: set and unique item rows (ordinal 1106) ───────────────────── */

namespace {

constexpr uint32_t kItemRecordIdLimit = 0x10000;
std::atomic<bool> g_item_record_unbound_logged{false};

const void* item_table_row(void* tables, const FieldBinding& rows, const FieldBinding& count,
                           const ConstBinding& row_size, uint32_t id) {
    if (id >= read_at<uint64_t>(tables, count)) return nullptr;
    char* base = read_at<char*>(tables, rows);
    if (!base) return nullptr;
    return base + static_cast<uintptr_t>(id) * static_cast<uintptr_t>(row_size.value);
}

} /* anonymous namespace */

/* The game reads the result in rax as a row pointer; `item` is the caller's rdi, captured by the entry stub. */
extern "C" const void* ol_cr_noname_1106_row(uint32_t data_ctx, uint32_t id, void* item) {
    try {
        if (!item || id >= kItemRecordIdLimit) return nullptr;
        const char* missing = missing_field({
            {&g_nb.f_item_quality, "game.field.item_data.quality"},
            {&g_nb.f_setitems_rows, "game.field.data_tables.setitems_rows"},
            {&g_nb.f_setitems_count, "game.field.data_tables.setitems_count"},
            {&g_nb.f_uniqueitems_rows, "game.field.data_tables.uniqueitems_rows"},
            {&g_nb.f_uniqueitems_count, "game.field.data_tables.uniqueitems_count"},
        });
        if (!missing && !g_nb.fn_get_data_tables) missing = "game.fn.get_data_tables";
        if (!missing && !g_nb.fn_item_get_data) missing = "game.fn.item_get_data";
        if (!missing && !g_nb.c_item_quality_set.bound) missing = "game.const.item_quality_set";
        if (!missing && !g_nb.c_item_quality_unique.bound) missing = "game.const.item_quality_unique";
        if (!missing && !g_nb.c_setitems_row_size.bound) missing = "game.const.setitems_row_size";
        if (!missing && !g_nb.c_uniqueitems_row_size.bound) missing = "game.const.uniqueitems_row_size";
        if (missing) {
            log_unbound_once(g_item_record_unbound_logged, "ItemQualityRecord", missing);
            return nullptr;
        }
        void* tables = g_nb.fn_get_data_tables(static_cast<uint8_t>(data_ctx));
        void* data = g_nb.fn_item_get_data(item);
        if (!tables || !data) return nullptr;
        const intptr_t quality = read_at<int32_t>(data, g_nb.f_item_quality);
        if (quality == g_nb.c_item_quality_set.value)
            return item_table_row(tables, g_nb.f_setitems_rows, g_nb.f_setitems_count,
                                  g_nb.c_setitems_row_size, id);
        if (quality == g_nb.c_item_quality_unique.value)
            return item_table_row(tables, g_nb.f_uniqueitems_rows, g_nb.f_uniqueitems_count,
                                  g_nb.c_uniqueitems_row_size, id);
    } catch (...) {}
    return nullptr;
}

#if defined(_MSC_VER)
extern "C" void ol_cr_noname_1072_entry(void);
extern "C" void ol_cr_noname_1073_entry(void);
extern "C" const void* ol_cr_noname_1106_entry(void);
extern "C" uint32_t ol_cr_noname_1342_entry(void);
extern "C" uint32_t ol_cr_noname_1344_entry(void);
extern "C" uint32_t ol_cr_noname_1047_entry(void);
extern "C" uint32_t ol_cr_noname_1051_entry(void);
extern "C" uint32_t ol_cr_noname_1052_entry(void);
extern "C" void ol_cr_noname_1064_entry(void);
extern "C" void ol_cr_noname_1065_entry(void);
#endif

extern "C" const ol_cr_required_binding_t ol_cr_noname_required[] = {
    {"game.fn.platform_factory", OL_CR_BIND_FN},
    {"game.fn.parse_launch_params", OL_CR_BIND_FN},
    {"game.fn.begin_thread", OL_CR_BIND_FN},
    {"game.fn.text_locale", OL_CR_BIND_FN},
    {"game.fn.audio_locale", OL_CR_BIND_FN},
    {"game.fn.memory_budget", OL_CR_BIND_FN},
    {"game.fn.table_bin_build", OL_CR_BIND_FN},
    {"game.fn.native_game_task", OL_CR_BIND_FN},
    {"game.fn.key_down", OL_CR_BIND_FN},
    {"game.fn.key_up", OL_CR_BIND_FN},
    {"game.fn.panel_186", OL_CR_BIND_FN},
    {"game.fn.panel_187", OL_CR_BIND_FN},
    {"game.fn.panel_188", OL_CR_BIND_FN},
    {"game.fn.panel_189", OL_CR_BIND_FN},
    {"game.fn.panel_190", OL_CR_BIND_FN},
    {"game.fn.panel_1068", OL_CR_BIND_FN},
    {"game.fn.stage_ui_extensions", OL_CR_BIND_FN},
    {"game.fn.stage_console_and_plugins", OL_CR_BIND_FN},
    {"game.fn.stage_mount_archives", OL_CR_BIND_FN},
    {"game.fn.stage_common_data_overlay", OL_CR_BIND_FN},
    {"game.fn.stage_frontend_launch_task", OL_CR_BIND_FN},
    {"game.fn.stage_platform_services", OL_CR_BIND_FN},
    {"game.fn.network_init", OL_CR_BIND_FN},
    {"game.fn.stage_task_manager", OL_CR_BIND_FN},
    {"game.fn.stage_job_system", OL_CR_BIND_FN},
    {"game.fn.stage_huffman_tables", OL_CR_BIND_FN},
    {"game.fn.stage_language_settings", OL_CR_BIND_FN},
    {"game.fn.stage_startup_action", OL_CR_BIND_FN},
    {"game.fn.stage_input_events", OL_CR_BIND_FN},
    {"game.fn.stage_ui_system", OL_CR_BIND_FN},
    {"game.fn.stage_sound_tables", OL_CR_BIND_FN},
    {"game.fn.stage_ui_panels", OL_CR_BIND_FN},
    {"game.fn.stage_string_tables", OL_CR_BIND_FN},
    {"game.fn.stage_graphics_context", OL_CR_BIND_FN},
    {"game.fn.stage_render_context", OL_CR_BIND_FN},
    {"game.fn.stage_shutdown", OL_CR_BIND_FN},
    {"game.fn.server_dispatch_client_message", OL_CR_BIND_FN},
    {"game.fn.client_main_loop", OL_CR_BIND_FN},
    {"game.field.archive_request.build_info_path", OL_CR_BIND_FIELD},
    {"game.field.archive_request.data_path", OL_CR_BIND_FIELD},
    {"game.field.archive_request.app_id_backed", OL_CR_BIND_FIELD},
    {"game.field.archive_request.static_config", OL_CR_BIND_FIELD},
    /* Encounter, title-screen and language-pack forwards: no safe fallback, so a missing one stops start-up. */
    {"game.fn.broadcast_to_clients", OL_CR_BIND_FN},
    {"game.fn.room_level_id", OL_CR_BIND_FN},
    {"game.fn.room_level_id_drlg", OL_CR_BIND_FN},
    {"game.field.level_table", OL_CR_BIND_FIELD},
    {"game.fn.spawn_monster_minions", OL_CR_BIND_FN},
    {"game.fn.monster_treasure_class", OL_CR_BIND_FN},
    {"game.fn.apply_monster_tier", OL_CR_BIND_FN},
    {"game.fn.roll_monster_modifiers", OL_CR_BIND_FN},
    {"game.fn.assign_monster_modifier", OL_CR_BIND_FN},
    {"game.fn.register_input_handler", OL_CR_BIND_FN},
    {"game.fn.enumerate_language_pack", OL_CR_BIND_FN},
    {"game.fn.keybind_panel_build_list", OL_CR_BIND_FN},
    {"game.fn.keybind_panel_on_message", OL_CR_BIND_FN},
    {"game.fn.keybind_assign", OL_CR_BIND_FN},
    {"game.fn.keybind_clear", OL_CR_BIND_FN},
    {"game.fn.keybind_action_name", OL_CR_BIND_FN},
    {"game.fn.keybind_key_text", OL_CR_BIND_FN},
    {"game.fn.keybind_is_bound", OL_CR_BIND_FN},
    {"game.const.server_manager.start_listener_slot", OL_CR_BIND_CONST},
    {"game.fn.net_client_session_start", OL_CR_BIND_FN},
    {"game.fn.mp_panel_refresh_password", OL_CR_BIND_FN},
    {"game.fn.mp_panel_on_message", OL_CR_BIND_FN},
    {"game.fn.mp_panel_build_text", OL_CR_BIND_FN},
    {"game.field.net_conn_node.client_id", OL_CR_BIND_FIELD},
    {"game.field.net_conn_node.decoder", OL_CR_BIND_FIELD},
    /* The game's original of every wrapper export: with one unbound, the host does not attach. */
    {"game.slot.archive_lookup", OL_CR_BIND_FN},
    {"game.slot.archive_open", OL_CR_BIND_FN},
    {"game.slot.archive_open_logged", OL_CR_BIND_FN},
    {"game.slot.async_cancel_by_id", OL_CR_BIND_FN},
    {"game.slot.build_layout", OL_CR_BIND_FN},
    {"game.slot.casc_archive_init", OL_CR_BIND_FN},
    {"game.slot.casc_fetch_keep", OL_CR_BIND_FN},
    {"game.slot.casc_file_lookup", OL_CR_BIND_FN},
    {"game.slot.casc_file_manager", OL_CR_BIND_FN},
    {"game.slot.casc_file_manifest", OL_CR_BIND_FN},
    {"game.slot.casc_index_manifest", OL_CR_BIND_FN},
    {"game.slot.casc_make_resident_req", OL_CR_BIND_FN},
    {"game.slot.casc_make_resident_wait", OL_CR_BIND_FN},
    {"game.slot.casc_materialize", OL_CR_BIND_FN},
    {"game.slot.casc_metadata_batch", OL_CR_BIND_FN},
    {"game.slot.casc_open_tact", OL_CR_BIND_FN},
    {"game.slot.casc_prefetch_summary", OL_CR_BIND_FN},
    {"game.slot.casc_progress_cb", OL_CR_BIND_FN},
    {"game.slot.casc_residency", OL_CR_BIND_FN},
    {"game.slot.casc_resolve_metadata", OL_CR_BIND_FN},
    {"game.slot.casc_selected_files", OL_CR_BIND_FN},
    {"game.slot.casc_tvfs_parse", OL_CR_BIND_FN},
    {"game.slot.data_request_complete", OL_CR_BIND_FN},
    {"game.slot.dispatch_inbound", OL_CR_BIND_FN},
    {"game.slot.dispatch_outbound", OL_CR_BIND_FN},
    {"game.slot.draw_name_icon", OL_CR_BIND_FN},
    {"game.slot.encounter_1070", OL_CR_BIND_FN},
    {"game.slot.excel_read_archive", OL_CR_BIND_FN},
    {"game.slot.frame_passthrough", OL_CR_BIND_FN},
    {"game.slot.host_getter_original", OL_CR_BIND_FN},
    {"game.slot.host_param_original", OL_CR_BIND_FN},
    {"game.slot.inventory_grid", OL_CR_BIND_FN},
    {"game.slot.load_controller_layout", OL_CR_BIND_FN},
    {"game.slot.load_panel", OL_CR_BIND_FN},
    {"game.slot.load_string_file", OL_CR_BIND_FN},
    {"game.slot.monster_death_original", OL_CR_BIND_FN},
    {"game.slot.protocol_original", OL_CR_BIND_FN},
    {"game.slot.query_1135", OL_CR_BIND_FN},
    {"game.slot.release_1135", OL_CR_BIND_FN},
    {"game.slot.suppressed_118", OL_CR_BIND_FN},
    {"game.slot.suppressed_119", OL_CR_BIND_FN},
    {"game.slot.suppressed_120", OL_CR_BIND_FN},
    {"game.slot.suppressed_195", OL_CR_BIND_FN},
    {"game.slot.unit_state_1072", OL_CR_BIND_FN},
    {"game.slot.write_original", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

/* ── Registration ────────────────────────────────────────────────────── */

extern "C" void ol_cr_register_noname(ol_cr_export_table_t* exports,
                                      const ol_cr_bindings_t* bindings) {
    if (!exports || !bindings) return;

    std::memset(&g_nb, 0, sizeof(g_nb));
    g_label_unbound_logged.store(false);
    g_counter_unbound_logged.store(false);
    g_address_unbound_logged.store(false);
    g_span_unbound_logged.store(false);
    g_death_unbound_logged.store(false);
    g_item_record_unbound_logged.store(false);
    g_dispatch_unbound_logged.store(false);
    g_plugin_channel_logged.store(false);
    g_server_receive_unbound_logged.store(false);
    g_game_name_unbound_logged.store(false);
    g_tcpip_host_port_override.store(0, std::memory_order_release);
    g_audio_only_preserved_text_locale.store(-1, std::memory_order_release);
    reset_controller_route_state();

    /* game.fn */
    g_nb.fn_fatal_error = get_slot<decltype(g_nb.fn_fatal_error)>(bindings, "game.fn.fatal_error");
    g_nb.fn_platform_factory = get_slot<decltype(g_nb.fn_platform_factory)>(bindings, "game.fn.platform_factory");
    g_nb.fn_parse_launch_params = get_slot<decltype(g_nb.fn_parse_launch_params)>(bindings, "game.fn.parse_launch_params");
    g_nb.fn_begin_thread = get_slot<decltype(g_nb.fn_begin_thread)>(bindings, "game.fn.begin_thread");
    g_nb.fn_text_locale = get_slot<decltype(g_nb.fn_text_locale)>(bindings, "game.fn.text_locale");
    g_nb.fn_audio_locale = get_slot<decltype(g_nb.fn_audio_locale)>(bindings, "game.fn.audio_locale");
    g_nb.fn_set_text_locale = get_slot<decltype(g_nb.fn_set_text_locale)>(bindings, "game.fn.set_text_locale");
    g_nb.fn_set_audio_locale = get_slot<decltype(g_nb.fn_set_audio_locale)>(bindings, "game.fn.set_audio_locale");
    g_nb.fn_default_text_locale = get_slot<decltype(g_nb.fn_default_text_locale)>(bindings, "game.fn.default_text_locale");
    g_nb.fn_launcher_text_locale = get_slot<decltype(g_nb.fn_launcher_text_locale)>(bindings, "game.fn.launcher_text_locale");
    g_nb.fn_locale_code_to_index = get_slot<decltype(g_nb.fn_locale_code_to_index)>(bindings, "game.fn.locale_code_to_index");
    g_nb.fn_get_launch_parameters = get_slot<decltype(g_nb.fn_get_launch_parameters)>(bindings, "game.fn.get_launch_parameters");
    g_nb.fn_get_render_context = get_slot<decltype(g_nb.fn_get_render_context)>(bindings, "game.fn.get_render_context");
    g_nb.fn_memory_budget = get_slot<decltype(g_nb.fn_memory_budget)>(bindings, "game.fn.memory_budget");
    g_nb.fn_table_bin_build = get_slot<decltype(g_nb.fn_table_bin_build)>(bindings, "game.fn.table_bin_build");
    g_nb.fn_key_down = get_slot<decltype(g_nb.fn_key_down)>(bindings, "game.fn.key_down");
    g_nb.fn_key_up = get_slot<decltype(g_nb.fn_key_up)>(bindings, "game.fn.key_up");
    g_nb.fn_panel_186 = get_slot<decltype(g_nb.fn_panel_186)>(bindings, "game.fn.panel_186");
    g_nb.fn_panel_187 = get_slot<decltype(g_nb.fn_panel_187)>(bindings, "game.fn.panel_187");
    g_nb.fn_panel_188 = get_slot<decltype(g_nb.fn_panel_188)>(bindings, "game.fn.panel_188");
    g_nb.fn_panel_189 = get_slot<decltype(g_nb.fn_panel_189)>(bindings, "game.fn.panel_189");
    g_nb.fn_panel_190 = get_slot<decltype(g_nb.fn_panel_190)>(bindings, "game.fn.panel_190");
    g_nb.fn_panel_1068 = get_slot<decltype(g_nb.fn_panel_1068)>(bindings, "game.fn.panel_1068");
    g_nb.fn_stage_ui_extensions = get_slot<decltype(g_nb.fn_stage_ui_extensions)>(bindings, "game.fn.stage_ui_extensions");
    g_nb.fn_stage_console_and_plugins = get_slot<decltype(g_nb.fn_stage_console_and_plugins)>(bindings, "game.fn.stage_console_and_plugins");
    g_nb.fn_stage_mount_archives = get_slot<decltype(g_nb.fn_stage_mount_archives)>(bindings, "game.fn.stage_mount_archives");
    g_nb.fn_stage_common_data_overlay = get_slot<decltype(g_nb.fn_stage_common_data_overlay)>(bindings, "game.fn.stage_common_data_overlay");
    g_nb.fn_stage_frontend_launch_task = get_slot<decltype(g_nb.fn_stage_frontend_launch_task)>(bindings, "game.fn.stage_frontend_launch_task");
    g_nb.fn_stage_platform_services = get_slot<decltype(g_nb.fn_stage_platform_services)>(bindings, "game.fn.stage_platform_services");
    g_nb.fn_network_init = get_slot<decltype(g_nb.fn_network_init)>(bindings, "game.fn.network_init");
    g_nb.fn_stage_task_manager = get_slot<decltype(g_nb.fn_stage_task_manager)>(bindings, "game.fn.stage_task_manager");
    g_nb.fn_stage_job_system = get_slot<decltype(g_nb.fn_stage_job_system)>(bindings, "game.fn.stage_job_system");
    g_nb.fn_stage_huffman_tables = get_slot<decltype(g_nb.fn_stage_huffman_tables)>(bindings, "game.fn.stage_huffman_tables");
    g_nb.fn_stage_language_settings = get_slot<decltype(g_nb.fn_stage_language_settings)>(bindings, "game.fn.stage_language_settings");
    g_nb.fn_stage_startup_action = get_slot<decltype(g_nb.fn_stage_startup_action)>(bindings, "game.fn.stage_startup_action");
    g_nb.fn_stage_input_events = get_slot<decltype(g_nb.fn_stage_input_events)>(bindings, "game.fn.stage_input_events");
    g_nb.fn_stage_ui_system = get_slot<decltype(g_nb.fn_stage_ui_system)>(bindings, "game.fn.stage_ui_system");
    g_nb.fn_stage_sound_tables = get_slot<decltype(g_nb.fn_stage_sound_tables)>(bindings, "game.fn.stage_sound_tables");
    g_nb.fn_stage_ui_panels = get_slot<decltype(g_nb.fn_stage_ui_panels)>(bindings, "game.fn.stage_ui_panels");
    g_nb.fn_stage_string_tables = get_slot<decltype(g_nb.fn_stage_string_tables)>(bindings, "game.fn.stage_string_tables");
    g_nb.fn_stage_graphics_context = get_slot<decltype(g_nb.fn_stage_graphics_context)>(bindings, "game.fn.stage_graphics_context");
    g_nb.fn_stage_render_context = get_slot<decltype(g_nb.fn_stage_render_context)>(bindings, "game.fn.stage_render_context");
    g_nb.fn_stage_shutdown = get_slot<decltype(g_nb.fn_stage_shutdown)>(bindings, "game.fn.stage_shutdown");
    g_nb.fn_mp_panel_refresh_game_name = get_slot<decltype(g_nb.fn_mp_panel_refresh_game_name)>(bindings, "game.fn.mp_panel_refresh_game_name");
    g_nb.fn_server_dispatch_client_message = get_slot<decltype(g_nb.fn_server_dispatch_client_message)>(bindings, "game.fn.server_dispatch_client_message");
    g_nb.fn_client_main_loop = get_slot<decltype(g_nb.fn_client_main_loop)>(bindings, "game.fn.client_main_loop");
    g_nb.fn_set_unit_state = get_slot<decltype(g_nb.fn_set_unit_state)>(bindings, "game.fn.set_unit_state");

    /* game.slot — suppress gates */
    g_nb.slot_suppressed_118 = get_slot<decltype(g_nb.slot_suppressed_118)>(bindings, "game.slot.suppressed_118");
    g_nb.slot_suppressed_119 = get_slot<decltype(g_nb.slot_suppressed_119)>(bindings, "game.slot.suppressed_119");
    g_nb.slot_suppressed_120 = get_slot<decltype(g_nb.slot_suppressed_120)>(bindings, "game.slot.suppressed_120");
    g_nb.slot_suppressed_195 = get_slot<decltype(g_nb.slot_suppressed_195)>(bindings, "game.slot.suppressed_195");

    /* game.slot — Excel/archive */
    g_nb.slot_excel_read_archive = get_slot<decltype(g_nb.slot_excel_read_archive)>(bindings, "game.slot.excel_read_archive");
    g_nb.slot_archive_open = get_slot<decltype(g_nb.slot_archive_open)>(bindings, "game.slot.archive_open");
    g_nb.slot_archive_lookup = get_slot<decltype(g_nb.slot_archive_lookup)>(bindings, "game.slot.archive_lookup");
    g_nb.slot_archive_open_logged = get_slot<decltype(g_nb.slot_archive_open_logged)>(bindings, "game.slot.archive_open_logged");
    g_nb.slot_write_original = get_slot<decltype(g_nb.slot_write_original)>(bindings, "game.slot.write_original");

    /* game.slot — CASC wrappers */
    g_nb.slot_casc_file_manager = get_slot<decltype(g_nb.slot_casc_file_manager)>(bindings, "game.slot.casc_file_manager");
    g_nb.slot_casc_prefetch_summary = get_slot<decltype(g_nb.slot_casc_prefetch_summary)>(bindings, "game.slot.casc_prefetch_summary");
    g_nb.slot_casc_fetch_keep = get_slot<decltype(g_nb.slot_casc_fetch_keep)>(bindings, "game.slot.casc_fetch_keep");
    g_nb.slot_casc_archive_init = get_slot<decltype(g_nb.slot_casc_archive_init)>(bindings, "game.slot.casc_archive_init");
    g_nb.slot_casc_residency = get_slot<decltype(g_nb.slot_casc_residency)>(bindings, "game.slot.casc_residency");
    g_nb.slot_casc_materialize = get_slot<decltype(g_nb.slot_casc_materialize)>(bindings, "game.slot.casc_materialize");
    g_nb.slot_casc_progress_cb = get_slot<decltype(g_nb.slot_casc_progress_cb)>(bindings, "game.slot.casc_progress_cb");
    g_nb.slot_casc_prefetch_cb = get_slot<decltype(g_nb.slot_casc_prefetch_cb)>(bindings, "game.slot.casc_prefetch_cb");
    g_nb.slot_casc_index_manifest = get_slot<decltype(g_nb.slot_casc_index_manifest)>(bindings, "game.slot.casc_index_manifest");
    g_nb.slot_casc_metadata_batch = get_slot<decltype(g_nb.slot_casc_metadata_batch)>(bindings, "game.slot.casc_metadata_batch");
    g_nb.slot_casc_selected_files = get_slot<decltype(g_nb.slot_casc_selected_files)>(bindings, "game.slot.casc_selected_files");
    g_nb.slot_casc_make_resident_req = get_slot<decltype(g_nb.slot_casc_make_resident_req)>(bindings, "game.slot.casc_make_resident_req");
    g_nb.slot_casc_make_resident_wait = get_slot<decltype(g_nb.slot_casc_make_resident_wait)>(bindings, "game.slot.casc_make_resident_wait");
    g_nb.slot_casc_resolve_metadata = get_slot<decltype(g_nb.slot_casc_resolve_metadata)>(bindings, "game.slot.casc_resolve_metadata");
    g_nb.slot_casc_tvfs_parse = get_slot<decltype(g_nb.slot_casc_tvfs_parse)>(bindings, "game.slot.casc_tvfs_parse");
    g_nb.slot_casc_file_manifest = get_slot<decltype(g_nb.slot_casc_file_manifest)>(bindings, "game.slot.casc_file_manifest");
    g_nb.slot_casc_open_tact = get_slot<decltype(g_nb.slot_casc_open_tact)>(bindings, "game.slot.casc_open_tact");
    g_nb.slot_casc_file_lookup = get_slot<decltype(g_nb.slot_casc_file_lookup)>(bindings, "game.slot.casc_file_lookup");

    /* game.slot — protocol/network */
    g_nb.slot_protocol_original = get_slot<decltype(g_nb.slot_protocol_original)>(bindings, "game.slot.protocol_original");
    g_nb.slot_frame_passthrough = get_slot<decltype(g_nb.slot_frame_passthrough)>(bindings, "game.slot.frame_passthrough");
    g_nb.slot_host_param_original = get_slot<decltype(g_nb.slot_host_param_original)>(bindings, "game.slot.host_param_original");
    g_nb.slot_host_getter_original = get_slot<decltype(g_nb.slot_host_getter_original)>(bindings, "game.slot.host_getter_original");

    /* game.slot — inventory */
    g_nb.slot_inventory_grid = get_slot<decltype(g_nb.slot_inventory_grid)>(bindings, "game.slot.inventory_grid");
    g_nb.slot_draw_name_icon = get_slot<decltype(g_nb.slot_draw_name_icon)>(bindings, "game.slot.draw_name_icon");
    g_nb.slot_unit_state_1072 = get_slot<decltype(g_nb.slot_unit_state_1072)>(bindings, "game.slot.unit_state_1072");

    /* game.slot — game state */
    g_nb.slot_query_1135 = get_slot<decltype(g_nb.slot_query_1135)>(bindings, "game.slot.query_1135");
    g_nb.slot_release_1135 = get_slot<decltype(g_nb.slot_release_1135)>(bindings, "game.slot.release_1135");

    /* game.slot — encounter */
    g_nb.slot_encounter_1070 = get_slot<decltype(g_nb.slot_encounter_1070)>(bindings, "game.slot.encounter_1070");

    /* game.fn — encounter and spawn */
    g_nb.fn_broadcast_to_clients = get_slot<decltype(g_nb.fn_broadcast_to_clients)>(bindings, "game.fn.broadcast_to_clients");
    g_nb.fn_room_level_id = get_slot<decltype(g_nb.fn_room_level_id)>(bindings, "game.fn.room_level_id");
    g_nb.fn_room_level_id_drlg = get_slot<decltype(g_nb.fn_room_level_id_drlg)>(bindings, "game.fn.room_level_id_drlg");
    g_nb.fn_spawn_monster_minions = get_slot<decltype(g_nb.fn_spawn_monster_minions)>(bindings, "game.fn.spawn_monster_minions");
    g_nb.fn_monster_treasure_class = get_slot<decltype(g_nb.fn_monster_treasure_class)>(bindings, "game.fn.monster_treasure_class");
    g_nb.fn_apply_monster_tier = get_slot<decltype(g_nb.fn_apply_monster_tier)>(bindings, "game.fn.apply_monster_tier");
    g_nb.fn_roll_monster_modifiers = get_slot<decltype(g_nb.fn_roll_monster_modifiers)>(bindings, "game.fn.roll_monster_modifiers");
    g_nb.fn_assign_monster_modifier = get_slot<decltype(g_nb.fn_assign_monster_modifier)>(bindings, "game.fn.assign_monster_modifier");

    /* game.fn — title screen and boot; 113 alone is optional */
    g_nb.fn_label_set_text = get_slot<decltype(g_nb.fn_label_set_text)>(bindings, "game.fn.label_set_text");
    g_nb.fn_register_input_handler = get_slot<decltype(g_nb.fn_register_input_handler)>(bindings, "game.fn.register_input_handler");
    g_nb.fn_enumerate_language_pack = get_slot<decltype(g_nb.fn_enumerate_language_pack)>(bindings, "game.fn.enumerate_language_pack");

    /* game.fn — key-binding panel, TCP/IP hosting and the multiplayer game panel */
    g_nb.fn_keybind_panel_build_list = get_slot<decltype(g_nb.fn_keybind_panel_build_list)>(bindings, "game.fn.keybind_panel_build_list");
    g_nb.fn_keybind_panel_on_message = get_slot<decltype(g_nb.fn_keybind_panel_on_message)>(bindings, "game.fn.keybind_panel_on_message");
    g_nb.fn_keybind_assign = get_slot<decltype(g_nb.fn_keybind_assign)>(bindings, "game.fn.keybind_assign");
    g_nb.fn_keybind_clear = get_slot<decltype(g_nb.fn_keybind_clear)>(bindings, "game.fn.keybind_clear");
    g_nb.fn_keybind_action_name = get_slot<decltype(g_nb.fn_keybind_action_name)>(bindings, "game.fn.keybind_action_name");
    g_nb.fn_keybind_key_text = get_slot<decltype(g_nb.fn_keybind_key_text)>(bindings, "game.fn.keybind_key_text");
    g_nb.fn_keybind_is_bound = get_slot<decltype(g_nb.fn_keybind_is_bound)>(bindings, "game.fn.keybind_is_bound");
    g_nb.fn_keybind_list_add_item = get_slot<decltype(g_nb.fn_keybind_list_add_item)>(bindings, "game.fn.keybind_list_add_item");
    g_nb.fn_widget_set_y = get_slot<decltype(g_nb.fn_widget_set_y)>(bindings, "game.fn.widget_set_y");
    g_nb.fn_keybind_row_init = get_slot<decltype(g_nb.fn_keybind_row_init)>(bindings, "game.fn.keybind_row_init");
    g_nb.fn_widget_find_child = get_slot<decltype(g_nb.fn_widget_find_child)>(bindings, "game.fn.widget_find_child");
    g_nb.fn_net_client_session_start = get_slot<decltype(g_nb.fn_net_client_session_start)>(bindings, "game.fn.net_client_session_start");
    g_nb.fn_mp_panel_refresh_password = get_slot<decltype(g_nb.fn_mp_panel_refresh_password)>(bindings, "game.fn.mp_panel_refresh_password");
    g_nb.fn_mp_panel_on_message = get_slot<decltype(g_nb.fn_mp_panel_on_message)>(bindings, "game.fn.mp_panel_on_message");
    g_nb.fn_mp_panel_build_text = get_slot<decltype(g_nb.fn_mp_panel_build_text)>(bindings, "game.fn.mp_panel_build_text");
    g_nb.fn_net_address_to_text = get_slot<decltype(g_nb.fn_net_address_to_text)>(bindings, "game.fn.net_address_to_text");
    g_nb.fn_string_assign = get_slot<decltype(g_nb.fn_string_assign)>(bindings, "game.fn.string_assign");
    g_nb.fn_log_message = get_slot<decltype(g_nb.fn_log_message)>(bindings, "game.fn.log_message");

    /* game.slot — UI panel/layout */
    g_nb.slot_load_panel = get_slot<decltype(g_nb.slot_load_panel)>(bindings, "game.slot.load_panel");
    g_nb.slot_load_controller_layout = get_slot<decltype(g_nb.slot_load_controller_layout)>(bindings, "game.slot.load_controller_layout");
    g_nb.slot_build_layout = get_slot<decltype(g_nb.slot_build_layout)>(bindings, "game.slot.build_layout");

    /* game.slot — string files */
    g_nb.slot_load_string_file = get_slot<decltype(g_nb.slot_load_string_file)>(bindings, "game.slot.load_string_file");

    /* game.slot — plugin dispatchers */
    g_nb.slot_dispatch_outbound = get_slot<decltype(g_nb.slot_dispatch_outbound)>(bindings, "game.slot.dispatch_outbound");
    g_nb.f_client_id = get_field_binding(bindings, "game.field.client.id");
    g_nb.f_net_conn_node_client_id = get_field_binding(bindings, "game.field.net_conn_node.client_id");
    g_nb.f_net_conn_node_decoder = get_field_binding(bindings, "game.field.net_conn_node.decoder");
    g_nb.slot_dispatch_inbound = get_slot<decltype(g_nb.slot_dispatch_inbound)>(bindings, "game.slot.dispatch_inbound");

    /* game.slot — UI state */

    /* game.field */
    g_nb.field_session_protocol_byte = get_field(bindings, "game.field.session.protocol_byte");

    /* game.const */
    g_nb.c_protocol_marker = get_const(bindings, "game.const.protocol_marker");
    g_nb.c_loader_plugin_magic = get_const(bindings, "game.const.loader_plugin_magic");
    g_nb.c_loader_plugin_protocol_version = get_const(bindings, "game.const.loader_plugin_protocol_version");
    g_nb.c_loader_plugin_frame_size = get_const(bindings, "game.const.loader_plugin_frame_size");
    g_nb.c_plugin_channel_packet_id = get_const_binding(bindings, "game.const.plugin_channel_packet_id");
    g_nb.c_unit_state_1072 = get_const_binding(bindings, "game.const.unit_state_1072");
    g_nb.c_item_quality_set = get_const_binding(bindings, "game.const.item_quality_set");
    g_nb.c_item_quality_unique = get_const_binding(bindings, "game.const.item_quality_unique");
    g_nb.c_setitems_row_size = get_const_binding(bindings, "game.const.setitems_row_size");
    g_nb.c_uniqueitems_row_size = get_const_binding(bindings, "game.const.uniqueitems_row_size");
    g_nb.fn_get_data_tables = get_slot<decltype(g_nb.fn_get_data_tables)>(bindings, "game.fn.get_data_tables");
    g_nb.fn_item_get_data = get_slot<decltype(g_nb.fn_item_get_data)>(bindings, "game.fn.item_get_data");
    g_nb.f_item_quality = get_field_binding(bindings, "game.field.item_data.quality");
    g_nb.f_setitems_rows = get_field_binding(bindings, "game.field.data_tables.setitems_rows");
    g_nb.f_setitems_count = get_field_binding(bindings, "game.field.data_tables.setitems_count");
    g_nb.f_uniqueitems_rows = get_field_binding(bindings, "game.field.data_tables.uniqueitems_rows");
    g_nb.f_uniqueitems_count = get_field_binding(bindings, "game.field.data_tables.uniqueitems_count");
    g_nb.f_launch_reset_offline_maps = get_field_binding(bindings, "game.field.launch_params.reset_offline_maps");
    g_nb.f_launch_enable_respec = get_field_binding(bindings, "game.field.launch_params.enable_respec");
    g_nb.f_launch_rotw_legacy_graphics = get_field_binding(bindings, "game.field.launch_params.rotw_legacy_graphics");
    g_nb.f_launch_game_mode = get_field_binding(bindings, "game.field.launch_params.game_mode");
    g_nb.f_launch_locale_code = get_field_binding(bindings, "game.field.launch_params.locale_code");
    g_nb.f_render_context_rotw_legacy_graphics = get_field_binding(bindings, "game.field.render_context.rotw_legacy_graphics");
    g_nb.f_mp_panel_show_area_name = get_field_binding(bindings, "game.field.mp_panel.show_area_name");
    g_nb.f_mp_panel_show_game_version = get_field_binding(bindings, "game.field.mp_panel.show_game_version");
    g_nb.f_mp_panel_show_game_difficulty = get_field_binding(bindings, "game.field.mp_panel.show_game_difficulty");
    g_nb.f_mp_panel_show_game_ip_address = get_field_binding(bindings, "game.field.mp_panel.show_game_ip_address");
    g_nb.f_mp_panel_show_game_type_expansion = get_field_binding(bindings, "game.field.mp_panel.show_game_type_expansion");
    g_nb.f_mp_panel_info_text = get_field_binding(bindings, "game.field.mp_panel.info_text");
    g_nb.f_string_data = get_field_binding(bindings, "game.field.string.data");
    g_nb.f_string_size = get_field_binding(bindings, "game.field.string.size");
    g_nb.f_widget_rect = get_field_binding(bindings, "game.field.widget.rect");
    g_nb.f_widget_children = get_field_binding(bindings, "game.field.widget.children");
    g_nb.f_widget_children_count = get_field_binding(bindings, "game.field.widget.children_count");
    g_nb.f_keybind_panel_bindings_list = get_field_binding(bindings, "game.field.keybind_panel.bindings_list");
    g_nb.f_keybind_panel_rebind_action = get_field_binding(bindings, "game.field.keybind_panel.rebind_action");
    g_nb.f_ui_message_target = get_field_binding(bindings, "game.field.ui_message.target");
    g_nb.f_ui_message_command = get_field_binding(bindings, "game.field.ui_message.command");
    g_nb.c_inventory_page_stash = get_const_binding(bindings, "game.const.inventory_page_stash");
    g_nb.c_inventory_grid_sentinel = get_const_binding(bindings, "game.const.inventory_grid_sentinel");
    g_nb.c_keybind_action_none = get_const_binding(bindings, "game.const.keybind_action_none");
    g_nb.c_ui_message_name_size = get_const_binding(bindings, "game.const.ui_message_name_size");

    /* Looked up after the session field so a missed binding is reported in the same order as before. */
    g_nb.level_table_bound = ol_cr_bindings_is_bound(bindings, "game.field.level_table", OL_CR_BIND_FIELD);
    g_nb.level_count_bound = ol_cr_bindings_is_bound(bindings, "game.field.level_entry.activation_count", OL_CR_BIND_FIELD);
    g_nb.f_level_table = get_field(bindings, "game.field.level_table");
    g_nb.f_level_entry_activation_count = get_field(bindings, "game.field.level_entry.activation_count");
    g_nb.listener_slot_bound = ol_cr_bindings_is_bound(bindings, "game.const.server_manager.start_listener_slot", OL_CR_BIND_CONST);
    g_nb.c_start_listener_slot = get_const(bindings, "game.const.server_manager.start_listener_slot");

    /* core.fn */
    g_nb.core_parse_cheatsettings = get_slot<decltype(g_nb.core_parse_cheatsettings)>(bindings, "core.fn.parse_cheatsettings");
    g_nb.core_check_inventory_page = get_slot<decltype(g_nb.core_check_inventory_page)>(bindings, "core.fn.check_inventory_page");
    g_nb.core_encounter_cheat_helper = get_slot<decltype(g_nb.core_encounter_cheat_helper)>(bindings, "core.fn.encounter_cheat_helper");
    g_nb.core_draw_mod_icon = get_slot<decltype(g_nb.core_draw_mod_icon)>(bindings, "core.fn.draw_mod_icon");
    g_nb.core_is_loader_plugin_message = get_slot<decltype(g_nb.core_is_loader_plugin_message)>(bindings, "core.fn.is_loader_plugin_message");
    g_nb.core_plugin_channel_server_packet = get_slot<decltype(g_nb.core_plugin_channel_server_packet)>(bindings, "core.fn.plugin_channel_server_packet");
    g_nb.core_plugin_channel_client_packet = get_slot<decltype(g_nb.core_plugin_channel_client_packet)>(bindings, "core.fn.plugin_channel_client_packet");
    g_nb.core_read_plugin_resource = get_slot<decltype(g_nb.core_read_plugin_resource)>(bindings, "core.fn.read_plugin_resource");
    g_nb.svc_panel_visit_child_layouts = get_slot<decltype(g_nb.svc_panel_visit_child_layouts)>(bindings, "svc.panel.visit_child_layouts");
    g_nb.svc_panel_classify_grid_widget = get_slot<decltype(g_nb.svc_panel_classify_grid_widget)>(bindings, "svc.panel.classify_grid_widget");
    g_nb.core_keybind_enum_actions = get_slot<decltype(g_nb.core_keybind_enum_actions)>(bindings, "core.keybind.enum_actions");
    g_nb.core_keybind_assign = get_slot<decltype(g_nb.core_keybind_assign)>(bindings, "core.keybind.assign");
    g_nb.core_keybind_clear = get_slot<decltype(g_nb.core_keybind_clear)>(bindings, "core.keybind.clear");
    g_nb.core_keybind_action_name = get_slot<decltype(g_nb.core_keybind_action_name)>(bindings, "core.keybind.action_name");
    g_nb.core_keybind_key_text = get_slot<decltype(g_nb.core_keybind_key_text)>(bindings, "core.keybind.key_text");
    g_nb.core_keybind_is_bound = get_slot<decltype(g_nb.core_keybind_is_bound)>(bindings, "core.keybind.is_bound");
    g_nb.core_keybind_panel_event = get_slot<decltype(g_nb.core_keybind_panel_event)>(bindings, "core.keybind.panel_event");

    /* core.flag (stored as vars pointing to bool) */
    g_nb.flag_startup_suppress = static_cast<bool*>(get_var(bindings, "core.flag.startup_suppress"));
    g_nb.flag_cheatsettings_dirty = static_cast<bool*>(get_var(bindings, "core.flag.cheatsettings_dirty"));
    g_nb.flag_host_override_active = static_cast<bool*>(get_var(bindings, "core.flag.host_override_active"));
    g_nb.flag_extended_limits = static_cast<bool*>(get_var(bindings, "core.flag.extended_limits"));
    g_nb.flag_reload_restart_active = static_cast<bool*>(get_var(bindings, "core.flag.reload_restart_active"));

    /* core.config */
    g_nb.config_game_port = static_cast<uint16_t*>(get_var(bindings, "core.config.game_port"));
    g_nb.var_tcpip_port = static_cast<uint16_t*>(get_var(bindings, "game.var.tcpip_port"));
    g_nb.config_automatic_port_mapping = static_cast<bool*>(get_var(bindings, "core.config.automatic_port_mapping"));
    g_nb.config_text_locale = static_cast<const char*>(get_var(bindings, "core.config.text_locale"));
    g_nb.config_audio_locale = static_cast<const char*>(get_var(bindings, "core.config.audio_locale"));

    /* core.settings */
    g_nb.settings_player_enable_respec = get_slot<decltype(g_nb.settings_player_enable_respec)>(bindings, "core.settings.player_enable_respec");
    g_nb.settings_rotw_legacy_graphics_keybind = get_slot<decltype(g_nb.settings_rotw_legacy_graphics_keybind)>(bindings, "core.settings.player_always_enable_rotw_legacy_graphics_keybind");
    g_nb.settings_always_generate_new_maps = get_slot<decltype(g_nb.settings_always_generate_new_maps)>(bindings, "core.settings.always_generate_new_maps");
    g_nb.settings_automap = get_slot<decltype(g_nb.settings_automap)>(bindings, "core.settings.automap");
    g_nb.settings_text_locale = get_slot<decltype(g_nb.settings_text_locale)>(bindings, "core.settings.text_locale");
    g_nb.settings_audio_locale = get_slot<decltype(g_nb.settings_audio_locale)>(bindings, "core.settings.audio_locale");
    g_nb.fn_mod_name = get_slot<decltype(g_nb.fn_mod_name)>(bindings, "core.mod.name");
    g_nb.fn_session_game_id = get_slot<decltype(g_nb.fn_session_game_id)>(bindings, "core.session.game_id");

    /* core.tls */
    g_nb.tls_capture_mode = static_cast<bool*>(get_var(bindings, "core.tls.capture_mode"));
    g_nb.tls_capture_handle = static_cast<void**>(get_var(bindings, "core.tls.capture_handle"));
    g_nb.tls_capture_buffer = static_cast<uint8_t**>(get_var(bindings, "core.tls.capture_buffer"));
    g_nb.tls_capture_limit = static_cast<uint32_t*>(get_var(bindings, "core.tls.capture_limit"));
    g_nb.tls_capture_offset = static_cast<uint32_t*>(get_var(bindings, "core.tls.capture_offset"));
    g_nb.tls_capture_ok = static_cast<bool*>(get_var(bindings, "core.tls.capture_ok"));

    /* core state storage */
    g_nb.core_stored_state_a = static_cast<intptr_t*>(get_var(bindings, "core.stored_state_a"));
    g_nb.core_stored_state_b = static_cast<intptr_t*>(get_var(bindings, "core.stored_state_b"));
    g_nb.core_stored_state_flag = static_cast<bool*>(get_var(bindings, "core.stored_state_flag"));
    g_nb.core_ui_combined_state = static_cast<bool*>(get_var(bindings, "core.ui_combined_state"));
    g_nb.config_floor_item_display_limit = static_cast<uint32_t*>(get_var(bindings, "core.config.floor_item_display_limit"));
    g_nb.core_host_override_string = static_cast<const char*>(get_var(bindings, "core.host_override_string"));

    /* Debug queue interface */
    g_nb.dbg_queue_take_dropped = get_slot<decltype(g_nb.dbg_queue_take_dropped)>(bindings, "core.fn.dbg_queue_take_dropped");
    g_nb.dbg_queue_pop_oldest = get_slot<decltype(g_nb.dbg_queue_pop_oldest)>(bindings, "core.fn.dbg_queue_pop_oldest");
    g_nb.console_print_line = get_slot<decltype(g_nb.console_print_line)>(bindings, "core.fn.console_print_line");
    g_nb.console_visible = static_cast<bool*>(get_var(bindings, "core.console_visible"));
    g_nb.get_async_key_state = get_slot<decltype(g_nb.get_async_key_state)>(bindings, "core.fn.get_async_key_state");
    g_nb.console_close = get_slot<decltype(g_nb.console_close)>(bindings, "core.fn.console_close");
    g_nb.console_tab_complete = get_slot<decltype(g_nb.console_tab_complete)>(bindings, "core.fn.console_tab_complete");
    g_nb.console_scroll_up = get_slot<decltype(g_nb.console_scroll_up)>(bindings, "core.fn.console_scroll_up");
    g_nb.console_scroll_down = get_slot<decltype(g_nb.console_scroll_down)>(bindings, "core.fn.console_scroll_down");

    /* Monster-death hook */
    g_nb.slot_monster_death_original = get_slot<decltype(g_nb.slot_monster_death_original)>(bindings, "game.slot.monster_death_original");
    g_nb.core_dispatch_monster_death = get_slot<decltype(g_nb.core_dispatch_monster_death)>(bindings, "core.fn.dispatch_monster_death");
    g_nb.f_death_event_unit = get_field_binding(bindings, "game.field.death_event.unit");
    g_nb.f_death_event_killer = get_field_binding(bindings, "game.field.death_event.killer");
    g_nb.f_game_id = get_field_binding(bindings, "game.field.game.id");
    g_nb.f_game_difficulty = get_field_binding(bindings, "game.field.game.difficulty");
    g_nb.f_unit_kind = get_field_binding(bindings, "game.field.unit.kind");
    g_nb.f_unit_class_id = get_field_binding(bindings, "game.field.unit.class_id");
    g_nb.f_unit_id = get_field_binding(bindings, "game.field.unit.id");
    g_nb.f_unit_data = get_field_binding(bindings, "game.field.unit.data");
    g_nb.f_monster_level_id = get_field_binding(bindings, "game.field.monster_data.level_id");
    g_nb.c_unit_kind_monster = get_const_binding(bindings, "game.const.unit_kind_monster");

    /* Game task container operations */
    g_nb.task_container_snapshot = get_slot<decltype(g_nb.task_container_snapshot)>(bindings, "core.fn.task_container_snapshot");
    g_nb.task_container_remove = get_slot<decltype(g_nb.task_container_remove)>(bindings, "core.fn.task_container_remove");
    g_nb.task_container_close_if_empty = get_slot<decltype(g_nb.task_container_close_if_empty)>(bindings, "core.fn.task_container_close_if_empty");
    g_nb.task_item_claim_cancel = get_slot<decltype(g_nb.task_item_claim_cancel)>(bindings, "core.fn.task_item_claim_cancel");
    g_nb.task_item_cancel = get_slot<decltype(g_nb.task_item_cancel)>(bindings, "core.fn.task_item_cancel");
    g_nb.task_item_finished = get_slot<decltype(g_nb.task_item_finished)>(bindings, "core.fn.task_item_finished");
    g_nb.task_item_release = get_slot<decltype(g_nb.task_item_release)>(bindings, "core.fn.task_item_release");

    /* Package-cache async operations */
    g_nb.slot_async_cancel_by_id = get_slot<decltype(g_nb.slot_async_cancel_by_id)>(bindings, "game.slot.async_cancel_by_id");
    g_nb.slot_data_request_complete = get_slot<decltype(g_nb.slot_data_request_complete)>(bindings, "game.slot.data_request_complete");
    g_nb.fn_request_queue_withdraw = get_slot<decltype(g_nb.fn_request_queue_withdraw)>(bindings, "game.fn.request_queue_withdraw");
    g_nb.fn_span_op_complete = get_slot<decltype(g_nb.fn_span_op_complete)>(bindings, "game.fn.span_op_complete");
    g_nb.fn_payload_release = get_slot<decltype(g_nb.fn_payload_release)>(bindings, "game.fn.payload_release");
    g_nb.f_manager_container = get_field_binding(bindings, "game.field.async_manager.container");
    g_nb.f_op_cancel_flag = get_field_binding(bindings, "game.field.async_op.cancel_flag");
    g_nb.f_span_state = get_field_binding(bindings, "game.field.span_op.state");
    g_nb.f_span_pending_request = get_field_binding(bindings, "game.field.span_op.pending_request");
    g_nb.f_span_owner = get_field_binding(bindings, "game.field.span_op.owner");
    g_nb.f_span_completion_interface = get_field_binding(bindings, "game.field.span_op.completion_interface");
    g_nb.f_owner_request_queue = get_field_binding(bindings, "game.field.span_owner.request_queue");
    g_nb.c_span_state_finished = get_const_binding(bindings, "game.const.span_op_state_finished");

    /* Startup stage log */
    g_nb.log_init_stage = get_slot<decltype(g_nb.log_init_stage)>(bindings, "core.fn.log_init_stage");
    g_nb.core_log = get_slot<decltype(g_nb.core_log)>(bindings, "core.fn.log");

    /* game.field — archive-manager request */
    static constexpr char kArchiveRequestPrefix[] = "game.field.archive_request.";
    g_nb.archive_request_bound = true;
    for (const ol_cr_required_binding_t* r = ol_cr_noname_required; r->name; ++r)
        if (std::strncmp(r->name, kArchiveRequestPrefix, sizeof(kArchiveRequestPrefix) - 1) == 0 &&
            !ol_cr_bindings_is_bound(bindings, r->name, r->kind))
            g_nb.archive_request_bound = false;
    g_nb.f_request_build_info_path = get_field(bindings, "game.field.archive_request.build_info_path");
    g_nb.f_request_data_path = get_field(bindings, "game.field.archive_request.data_path");
    g_nb.f_request_app_id_backed = get_field(bindings, "game.field.archive_request.app_id_backed");
    g_nb.f_request_static_config = get_field(bindings, "game.field.archive_request.static_config");

    g_nb.svc_panel_visit_controller_routes =
        get_slot<decltype(g_nb.svc_panel_visit_controller_routes)>(bindings, "svc.panel.visit_controller_routes");
    g_nb.svc_panel_set_controller_route_active =
        get_slot<decltype(g_nb.svc_panel_set_controller_route_active)>(bindings, "svc.panel.set_controller_route_active");
    g_nb.var_root_ui = static_cast<void**>(get_var(bindings, "game.var.root_ui"));
    g_nb.fn_ui_find_panel = get_slot<decltype(g_nb.fn_ui_find_panel)>(bindings, "game.fn.ui_find_panel");
    g_nb.fn_string_lookup_by_key =
        get_slot<decltype(g_nb.fn_string_lookup_by_key)>(bindings, "game.fn.string_lookup_by_key");
    g_nb.fn_default_allocator =
        get_slot<decltype(g_nb.fn_default_allocator)>(bindings, "game.fn.default_allocator");
    g_nb.fn_controller_overlay_refresh =
        get_slot<decltype(g_nb.fn_controller_overlay_refresh)>(bindings, "game.fn.controller_overlay_refresh");
    g_nb.fn_panel_focus = get_slot<decltype(g_nb.fn_panel_focus)>(bindings, "game.fn.panel_focus");
    g_nb.fn_tab_bar_select_tab =
        get_slot<decltype(g_nb.fn_tab_bar_select_tab)>(bindings, "game.fn.tab_bar_select_tab");
    g_nb.fn_controller_overlay_clear_tabs =
        get_slot<decltype(g_nb.fn_controller_overlay_clear_tabs)>(bindings, "game.fn.controller_overlay_clear_tabs");
    g_nb.fn_controller_overlay_add_tab =
        get_slot<decltype(g_nb.fn_controller_overlay_add_tab)>(bindings, "game.fn.controller_overlay_add_tab");
    g_nb.fn_controller_overlay_add_custom_tab =
        get_slot<decltype(g_nb.fn_controller_overlay_add_custom_tab)>(bindings, "game.fn.controller_overlay_add_custom_tab");
    g_nb.fn_controller_overlay_set_tab_enabled =
        get_slot<decltype(g_nb.fn_controller_overlay_set_tab_enabled)>(bindings, "game.fn.controller_overlay_set_tab_enabled");
    g_nb.fn_controller_overlay_show_active_tab_bar =
        get_slot<decltype(g_nb.fn_controller_overlay_show_active_tab_bar)>(bindings, "game.fn.controller_overlay_show_active_tab_bar");
    g_nb.fn_uiswitcher_set_active_index =
        get_slot<decltype(g_nb.fn_uiswitcher_set_active_index)>(bindings, "game.fn.uiswitcher_set_active_index");
    g_nb.fn_widget_unfocus = get_slot<decltype(g_nb.fn_widget_unfocus)>(bindings, "game.fn.widget_unfocus");
    g_nb.fn_widget_is_hovered = get_slot<decltype(g_nb.fn_widget_is_hovered)>(bindings, "game.fn.widget_is_hovered");
    g_nb.fn_tab_bar_set_highlight =
        get_slot<decltype(g_nb.fn_tab_bar_set_highlight)>(bindings, "game.fn.tab_bar_set_highlight");
    g_nb.fn_panel_manager_open_panel =
        get_slot<decltype(g_nb.fn_panel_manager_open_panel)>(bindings, "game.fn.panel_manager_open_panel");
    g_nb.fn_panel_manager_close_panel =
        get_slot<decltype(g_nb.fn_panel_manager_close_panel)>(bindings, "game.fn.panel_manager_close_panel");
    g_nb.fn_ui_consume_message =
        get_slot<decltype(g_nb.fn_ui_consume_message)>(bindings, "game.fn.ui_consume_message");
    g_nb.fn_ui_modal_blocked = get_slot<decltype(g_nb.fn_ui_modal_blocked)>(bindings, "game.fn.ui_modal_blocked");
    g_nb.fn_focus_manager_get = get_slot<decltype(g_nb.fn_focus_manager_get)>(bindings, "game.fn.focus_manager_get");
    g_nb.f_controller_overlay_refresh_arg = get_field_binding(bindings, "game.field.controller_overlay.refresh_arg");
    g_nb.f_controller_overlay_dual_bg_frame = get_field_binding(bindings, "game.field.controller_overlay.dual_bg_frame");
    g_nb.f_controller_overlay_switcher_tabs = get_field_binding(bindings, "game.field.controller_overlay.switcher_tabs");
    g_nb.f_widget_visible = get_field_binding(bindings, "game.field.widget.visible");
    g_nb.f_ui_message_text = get_field_binding(bindings, "game.field.ui_message.text");
    g_nb.f_string_capacity = get_field_binding(bindings, "game.field.string.capacity");
    g_nb.f_string_inline_buffer = get_field_binding(bindings, "game.field.string.inline_buffer");
    g_nb.f_uiswitcher_panels = get_field_binding(bindings, "game.field.uiswitcher.panels");
    g_nb.f_uiswitcher_panel_count = get_field_binding(bindings, "game.field.uiswitcher.panel_count");
    g_nb.f_uiswitcher_active_index = get_field_binding(bindings, "game.field.uiswitcher.active_index");
    g_nb.f_tab_bar_hovered_tab_index = get_field_binding(bindings, "game.field.tab_bar.hovered_tab_index");
    g_nb.f_tab_bar_tab_count = get_field_binding(bindings, "game.field.tab_bar.tab_count");
    g_nb.f_tab_bar_tab_enabled = get_field_binding(bindings, "game.field.tab_bar.tab_enabled");
    g_nb.f_focus_manager_text_input_active = get_field_binding(bindings, "game.field.focus_manager.text_input_active");
    g_nb.f_input_event_action = get_field_binding(bindings, "game.field.input_event.action");
    g_nb.f_input_event_is_repeat = get_field_binding(bindings, "game.field.input_event.is_repeat");
    g_nb.c_string_inline_capacity = get_const_binding(bindings, "game.const.string_inline_capacity");
    g_nb.c_allocator_free_slot = get_const_binding(bindings, "game.const.allocator_free_slot");
    g_nb.c_ui_panel_inventory = get_const_binding(bindings, "game.const.ui_panel_inventory");
    g_nb.c_ctrl_action_accept = get_const_binding(bindings, "game.const.ctrl_action_accept");
    g_nb.c_ctrl_action_cancel = get_const_binding(bindings, "game.const.ctrl_action_cancel");
    g_nb.c_ctrl_action_prev_tab = get_const_binding(bindings, "game.const.ctrl_action_prev_tab");
    g_nb.c_ctrl_action_next_tab = get_const_binding(bindings, "game.const.ctrl_action_next_tab");
    g_nb.c_ctrl_action_toggle_menu = get_const_binding(bindings, "game.const.ctrl_action_toggle_menu");

    g_nb.controller_routes_bound =
        g_nb.svc_panel_visit_controller_routes &&
        g_nb.svc_panel_set_controller_route_active &&
        g_nb.var_root_ui &&
        g_nb.fn_ui_find_panel &&
        g_nb.fn_string_assign &&
        g_nb.fn_default_allocator &&
        g_nb.fn_controller_overlay_refresh &&
        g_nb.fn_panel_focus &&
        g_nb.fn_tab_bar_select_tab &&
        g_nb.fn_controller_overlay_clear_tabs &&
        g_nb.fn_controller_overlay_add_tab &&
        g_nb.fn_controller_overlay_add_custom_tab &&
        g_nb.fn_controller_overlay_set_tab_enabled &&
        g_nb.fn_controller_overlay_show_active_tab_bar &&
        g_nb.fn_uiswitcher_set_active_index &&
        g_nb.fn_widget_unfocus &&
        g_nb.fn_widget_is_hovered &&
        g_nb.fn_tab_bar_set_highlight &&
        g_nb.fn_panel_manager_open_panel &&
        g_nb.fn_panel_manager_close_panel &&
        g_nb.fn_ui_consume_message &&
        g_nb.fn_ui_modal_blocked &&
        g_nb.fn_focus_manager_get &&
        g_nb.f_controller_overlay_refresh_arg.bound &&
        g_nb.f_controller_overlay_dual_bg_frame.bound &&
        g_nb.f_controller_overlay_switcher_tabs.bound &&
        g_nb.f_widget_visible.bound &&
        g_nb.f_ui_message_target.bound &&
        g_nb.f_ui_message_command.bound &&
        g_nb.f_ui_message_text.bound &&
        g_nb.f_string_data.bound && g_nb.f_string_data.offset >= 0 &&
        g_nb.f_string_size.bound && g_nb.f_string_size.offset >= 0 &&
        g_nb.f_string_capacity.bound && g_nb.f_string_capacity.offset >= 0 &&
        g_nb.f_string_inline_buffer.bound && g_nb.f_string_inline_buffer.offset >= 0 &&
        g_nb.f_uiswitcher_panels.bound &&
        g_nb.f_uiswitcher_panel_count.bound &&
        g_nb.f_uiswitcher_active_index.bound &&
        g_nb.f_tab_bar_hovered_tab_index.bound &&
        g_nb.f_tab_bar_tab_count.bound &&
        g_nb.f_tab_bar_tab_enabled.bound &&
        g_nb.f_focus_manager_text_input_active.bound &&
        g_nb.f_input_event_action.bound &&
        g_nb.f_input_event_is_repeat.bound &&
        g_nb.c_string_inline_capacity.bound &&
        g_nb.c_string_inline_capacity.value > 0 && g_nb.c_string_inline_capacity.value <= 4096 &&
        g_nb.c_allocator_free_slot.bound && g_nb.c_allocator_free_slot.value >= 0 &&
        g_nb.c_ui_panel_inventory.bound &&
        g_nb.c_ctrl_action_accept.bound &&
        g_nb.c_ctrl_action_cancel.bound &&
        g_nb.c_ctrl_action_prev_tab.bound &&
        g_nb.c_ctrl_action_next_tab.bound &&
        g_nb.c_ctrl_action_toggle_menu.bound;

    /* ── Register all 141 exports ──────────────────────────────────────── */

#define REG(ord, name, fn) \
    ol_cr_export_table_register(exports, (ord), (name), \
        reinterpret_cast<void(*)(void)>(&(fn)))

    /* §2 Startup stages (22 ordinals) */
    REG(100, "MainInit", NONAME_100);
    REG(106, "UIExtensions", NONAME_106);
    REG(144, "ConsoleAndPlugins", NONAME_144);
    REG(145, "MountArchives", NONAME_145);
    REG(146, "CommonDataOverlay", NONAME_146);
    REG(147, "FrontendLaunchTask", NONAME_147);
    REG(148, "PlatformServices", NONAME_148);
    REG(149, "NetworkInit", NONAME_149);
    REG(150, "TaskManager", NONAME_150);
    REG(151, "JobSystem", NONAME_151);
    REG(152, "HuffmanTables", NONAME_152);
    REG(153, "LanguageSettings", NONAME_153);
    REG(154, "StartupAction", NONAME_154);
    REG(155, "InputEvents", NONAME_155);
    REG(156, "UISystem", NONAME_156);
    REG(157, "SoundTables", NONAME_157);
    REG(158, "UIPanels", NONAME_158);
    REG(162, "StringTables", NONAME_162);
    REG(163, "GraphicsContext", NONAME_163);
    REG(164, "RenderContext", NONAME_164);
    REG(204, "Shutdown", NONAME_204);

    /* §3 Configuration exports (8 ordinals) */
    REG(101, "ReloadCheatSettings", NONAME_101);
    // The export table erases the type; pin the shapes the game calls these with.
    static_assert(std::is_same_v<decltype(&NONAME_191), int32_t (*)(void*, void*, const uint8_t*, int32_t)>);
    static_assert(std::is_same_v<decltype(&NONAME_193), int32_t (*)(intptr_t, intptr_t, intptr_t, intptr_t)>);
    static_assert(std::is_same_v<decltype(&NONAME_194), int32_t (*)(intptr_t, intptr_t, intptr_t, intptr_t)>);
    static_assert(std::is_same_v<decltype(&NONAME_219), uint32_t (*)(void* const*, const void*, uint32_t, uint32_t*)>);
    static_assert(std::is_same_v<decltype(&NONAME_167), intptr_t (*)(intptr_t, intptr_t, intptr_t, intptr_t, void*)>);
    static_assert(std::is_same_v<decltype(&NONAME_174), intptr_t (*)(intptr_t, intptr_t, intptr_t, intptr_t, int32_t)>);
    static_assert(std::is_same_v<decltype(&NONAME_176), intptr_t (*)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t)>);
    static_assert(std::is_same_v<decltype(&NONAME_118), void (*)(void*, float, int32_t)>,
                  "118 must keep the game routine's void(void*, float, int32_t) prototype");
    REG(118, "SuppressedGate118", NONAME_118);
    REG(119, "SuppressedGate119", NONAME_119);
    REG(120, "SuppressedGate120", NONAME_120);
    REG(123, "ParseCheatSettingsThunk", NONAME_123);
    REG(124, "SaveCheatSettingsButton", NONAME_124);
    REG(125, "InstallSteamCallbacks", NONAME_125);
    REG(195, "SuppressedGate195", NONAME_195);

    /* §4 Locale exports (8 ordinals, includes out-of-scope 131) */
    REG(111, "ParseLaunchParams", NONAME_111);
    REG(126, "TextLocale", NONAME_126);
    REG(127, "AudioLocale", NONAME_127);
    REG(128, "BuildLocalePath128", NONAME_128);
    REG(129, "BuildLocalePath129", NONAME_129);
    REG(130, "EnumerateLanguagePack", NONAME_130);
    REG(131, "LocaleSetterStub", NONAME_131);
    REG(132, "ApplyTextLocale", NONAME_132);

    /* §5 CASC/TACT diagnostics wrappers (18 ordinals) */
    REG(165, "CASCFileManager", NONAME_165);
    REG(166, "CASCPrefetchSummary", NONAME_166);
    REG(167, "CASCFetchKeepDecision", NONAME_167);
    REG(168, "CASCArchiveManagerInit", NONAME_168);
    REG(169, "CASCResidencyCheck", NONAME_169);
    REG(170, "CASCMaterialize", NONAME_170);
    REG(171, "CASCProgressCallback", NONAME_171);
    REG(172, "CASCPrefetchCallback", NONAME_172);
    REG(173, "CASCIndexManifest", NONAME_173);
    REG(174, "CASCMetadataBatch", NONAME_174);
    REG(175, "CASCSelectedFiles", NONAME_175);
    REG(176, "CASCMakeResidentRequest", NONAME_176);
    REG(177, "CASCMakeResidentWait", NONAME_177);
    REG(178, "CASCResolveFileMetadata", NONAME_178);
    REG(179, "CASCTVFSParse", NONAME_179);
    REG(180, "CASCFileManifestRead", NONAME_180);
    REG(181, "CASCOpenTactPath", NONAME_181);
    REG(182, "CASCFileLookup", NONAME_182);

    /* §6 Excel/archive exports (6 ordinals) */
    REG(122, "ExcelReadFromArchive", NONAME_122);
    REG(133, "TLSArchiveOpen", NONAME_133);
    REG(134, "ArchiveLookup", NONAME_134);
    REG(160, "ArchiveOpenLogged", NONAME_160);
    REG(183, "TableBinBuild", NONAME_183);
    REG(219, "WriteHookTLSCapture", NONAME_219);

    /* §7 Console and input (10 ordinals) */
    REG(104, "ConsoleInputLoop", NONAME_104);
    REG(121, "RegisterInputHandler", NONAME_121);
    REG(159, "OnKeyDown", NONAME_159);
    REG(196, "OnKeyRelease", NONAME_196);
    REG(198, "KeyBindPanelMessage", NONAME_198);
    REG(199, "KeyBindAssign", NONAME_199);
    REG(200, "KeyBindClear", NONAME_200);
    REG(201, "KeyBindActionName", NONAME_201);
    REG(202, "KeyBindKeyText", NONAME_202);
    REG(203, "KeyBindIsBound", NONAME_203);

    /* §8 UI exports (17 ordinals) */
    REG(102, "LoadPanel", NONAME_102);
    REG(103, "LoadControllerLayout", NONAME_103);
    REG(105, "UILayoutBuilder", NONAME_105);
    REG(112, "BuildVersionLabel", NONAME_112);
    REG(113, "EnvironmentLabel", NONAME_113);
    REG(114, "BgsAddressText", NONAME_114);
    REG(115, "StubReturn0", NONAME_115);
    REG(186, "MainMenuPanelHook186", NONAME_186);
    REG(187, "MainMenuPanelHook187", NONAME_187);
    REG(188, "MainMenuPanelHook188", NONAME_188);
    REG(189, "ControllerOverlayHook189", NONAME_189);
    REG(190, "ControllerOverlayHook190", NONAME_190);
    REG(197, "KeyBindPanelBuildList", NONAME_197);
    REG(211, "MultiplayerPanelPassword", NONAME_211);
    REG(212, "GameInfoPanelCompanion", NONAME_212);
    REG(213, "MultiplayerPanelMessages", NONAME_213);
    REG(1068, "PanelHook1068", NONAME_1068);

    /* §9 Network/hosting exports (9 ordinals) */
    REG(137, "SetProtocolByte", NONAME_137);
    REG(192, "PluginMessagePassthrough", NONAME_192);
    REG(205, "StartTCPIPListener", NONAME_205);
    REG(206, "JoinTCPIPGame", NONAME_206);
    REG(207, "HostParamOverride", NONAME_207);
    REG(208, "HostParamGetter", NONAME_208);
    REG(214, "MultiplayerPanelText", NONAME_214);
    REG(215, "MultiplayerPanelAddress", NONAME_215);

    /* §10 Diagnostics exports (2 ordinals) */
    REG(107, "AssertReport", NONAME_107);
    REG(223, "BeginThread", NONAME_223);

    /* §11 Game-logic exports (135–143 are registered by the stash group) */
    ol_cr_session_register(exports, bindings);
    ol_cr_session_set_stash_tab_reset(&reset_per_game_state);
    REG(184, "MemoryBudget", NONAME_184);
    REG(185, "InitBudgetRecord", NONAME_185);
    REG(218, "DebugOverlayLayoutStep", NONAME_218);
    REG(1070, "EncounterSpawnTable1070", NONAME_1070);
    REG(1071, "MonsterDeathObserver", NONAME_1071);
    REG(1111, "BroadcastToClients", NONAME_1111);
    REG(1117, "RoomActivation", NONAME_1117);
    REG(1135, "CreateTextureArray", NONAME_1135);
    REG(1145, "SpawnMonsterMinions", NONAME_1145);
    REG(1146, "MonsterTreasureClass", NONAME_1146);
    REG(1147, "ApplyMonsterTier", NONAME_1147);
    REG(1164, "RollMonsterModifiers", NONAME_1164);
    REG(1165, "AssignMonsterModifier", NONAME_1165);

    /* §12 Plugin-host exports (6 ordinals) */
    REG(161, "LoadStringFile", NONAME_161);
    REG(191, "PluginChannelFilter", NONAME_191);
    REG(193, "PluginDispatchOutbound", NONAME_193);
    REG(194, "PluginDispatchInbound", NONAME_194);
    REG(217, "FloorItemDisplayLimit", NONAME_217);
    REG(1370, "DispatchMonsterDeath", NONAME_1370);

    /* §13 Register-adapter stubs (12 ordinals) */
#if defined(_MSC_VER)
    REG(1047, "InventoryGridHook1047", ol_cr_noname_1047_entry);
    REG(1051, "InventoryGridHook1051", ol_cr_noname_1051_entry);
    REG(1052, "InventoryGridHook1052", ol_cr_noname_1052_entry);
#else
    REG(1047, "InventoryGridHook1047", ol_cr_noname_inventory_grid_body);
    REG(1051, "InventoryGridHook1051", ol_cr_noname_inventory_grid_body);
    REG(1052, "InventoryGridHook1052", ol_cr_noname_inventory_grid_body);
#endif
#if defined(_MSC_VER)
    REG(1064, "DrawIcon1064", ol_cr_noname_1064_entry);
    REG(1065, "DrawIcon1065", ol_cr_noname_1065_entry);
#else
    REG(1064, "DrawIcon1064", ol_cr_noname_name_icon);
    REG(1065, "DrawIcon1065", ol_cr_noname_name_icon);
#endif
#if defined(_MSC_VER)
    REG(1072, "UnitStateStub1072", ol_cr_noname_1072_entry);
    REG(1073, "EncounterCheatHelper1073", ol_cr_noname_1073_entry);
#else
    REG(1072, "UnitStateStub1072", ol_cr_noname_1072_body);
    REG(1073, "EncounterCheatHelper1073", ol_cr_noname_1073_body);
#endif
#if defined(_MSC_VER)
    REG(1106, "ItemQualityRecord", ol_cr_noname_1106_entry);
    REG(1342, "GetExtendedLimit", ol_cr_noname_1342_entry);
    REG(1344, "TxtExpansionRowTest", ol_cr_noname_1344_entry);
#else
    REG(1106, "ItemQualityRecord", ol_cr_noname_1106_row);
    REG(1342, "GetExtendedLimit", ol_cr_noname_1342_limit);
    REG(1344, "TxtExpansionRowTest", ol_cr_noname_1344_row_check);
#endif

    /* §14 Package-cache async operations and time conversion (5 ordinals) */
    REG(1361, "CancelDrainTaskContainer", NONAME_1361);
    REG(1362, "CancelAsyncOpById", NONAME_1362);
    REG(1367, "CancelSpanStreamOp", NONAME_1367);
    REG(1368, "DataRequestCompletionFilter", NONAME_1368);
    REG(1369, "NanosToTimeval", NONAME_1369);

    /* §15 Render-maths exports (3 ordinals) */
    REG(220, "RenderMathPPR", NONAME_220);
    REG(221, "RenderMathCompanion", NONAME_221);
    REG(222, "RenderMathSizeCheck", NONAME_222);

#undef REG
}
