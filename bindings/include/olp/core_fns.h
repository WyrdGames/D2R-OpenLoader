// PRIVATE. The core.fn.* host callbacks the compat core queries, and which of them it calls without a null check.
#pragma once

namespace olp {

struct CoreFnSpec {
    const char* name;
    const char* group;
    bool required;
};

// required = some call site calls the pointer unchecked, so a null value crashes the game; the others are null-checked.
inline constexpr CoreFnSpec kCoreFns[] = {
    {"core.fn.devlog", "console", true},
    {"core.fn.get_config_dir_utf8", "console", true},
    {"core.fn.get_console_suppression", "console", true},
    {"core.fn.get_local_time", "console", true},
    {"core.fn.log", "console", true},
    {"core.fn.check_inventory_page", "noname", false},
    {"core.fn.console_close", "noname", false},
    {"core.fn.console_print_line", "noname", false},
    {"core.fn.console_scroll_down", "noname", false},
    {"core.fn.console_scroll_up", "noname", false},
    {"core.fn.console_tab_complete", "noname", false},
    {"core.fn.dbg_queue_pop_oldest", "noname", false},
    {"core.fn.dbg_queue_take_dropped", "noname", false},
    {"core.fn.dispatch_monster_death", "noname", false},
    {"core.fn.draw_mod_icon", "noname", false},
    {"core.fn.encounter_cheat_helper", "noname", false},
    {"core.fn.get_async_key_state", "noname", false},
    {"core.fn.get_async_key_state", "stash", false},
    {"core.fn.is_loader_plugin_message", "noname", false},
    {"core.fn.active_save_directory", "frontend", false},
    {"core.fn.active_save_directory", "saves", false},
    {"core.fn.leave_critical_section", "frontend", false},
    {"core.fn.log", "frontend", false},
    {"core.fn.log", "noname", false},
    {"core.fn.log_init_stage", "noname", false},
    {"core.fn.parse_cheatsettings", "noname", false},
    {"core.fn.plugin_channel_client_packet", "noname", false},
    {"core.fn.plugin_channel_server_packet", "noname", false},
    {"core.fn.read_plugin_resource", "noname", false},
    {"core.fn.task_container_close_if_empty", "noname", false},
    {"core.fn.task_container_remove", "noname", false},
    {"core.fn.task_container_snapshot", "noname", false},
    {"core.fn.task_item_cancel", "noname", false},
    {"core.fn.task_item_claim_cancel", "noname", false},
    {"core.fn.task_item_finished", "noname", false},
    {"core.fn.task_item_release", "noname", false},
    {"core.fn.log", "tables", false},
    {"core.fn.active_save_directory", "host", false},
    {"core.fn.get_async_key_state", "host", false},
    {"core.fn.refresh_mod_settings", "host", false},
    {"core.fn.set_tcpip_host_port", "host", false},
    {"core.fn.tcpip_join_attempts", "host", false},
    {"core.fn.tcpip_listener_state", "host", false},
};

}  // namespace olp
