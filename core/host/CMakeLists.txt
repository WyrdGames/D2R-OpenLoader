# Host core: plugin discovery, manifest checks, load order, owners and the service registry.
add_library(ol_core STATIC
    src/approval.cpp
    src/companion_resources.cpp
    src/config.cpp
    src/console.cpp
    src/core.cpp
    src/crash_dump.cpp
    src/discovery.cpp
    src/families/charselect_tabs.cpp
    src/families/data.cpp
    src/families/data_game.cpp
    src/families/data_table_game.cpp
    src/families/game_rule_game.cpp
    src/families/game_runtime.cpp
    src/families/gameplay.cpp
    src/families/input_game.cpp
    src/families/items.cpp
    src/families/item_game.cpp
    src/families/localization.cpp
    src/families/multiplayer_ui.cpp
    src/families/multiplayer_ui_layout.cpp
    src/families/network.cpp
    src/families/network_game.cpp
    src/families/overlay.cpp
    src/families/overlay_game.cpp
    src/families/panel_widget_game.cpp
    src/families/settings_ui.cpp
    src/families/settings_ui_about.cpp
    src/families/settings_ui_backup.cpp
    src/families/settings_ui_extensions.cpp
    src/families/settings_ui_gameplay.cpp
    src/families/settings_ui_general.cpp
    src/families/settings_ui_layout.cpp
    src/families/settings_ui_theme.cpp
    src/families/tcpip_launch.cpp
    src/families/ui.cpp
    src/families/units_inventory_game.cpp
    src/file_hash.cpp
    src/load_order.cpp
    src/log.cpp
    src/manifest.cpp
    src/mod_info.cpp
    src/open_services.cpp
    src/owners.cpp
    src/plugin_api.cpp
    src/plugin_id.cpp
    src/plugin_order.cpp
    src/plugin_settings_store.cpp
    src/plugin_host.cpp
    src/compose_host.cpp
    src/service_router.cpp
    src/runtime.cpp
    src/seh.cpp
    src/services.cpp
    src/settings.cpp
    src/startup_settings.cpp
    src/toml_patch.cpp
    src/workers.cpp
)
# The dump helper: everything that runs in the helper process, as a library so tests can drive it, plus its executable.
add_library(ol_dump_helper_lib STATIC src/crash_dump_helper.cpp)
target_include_directories(ol_dump_helper_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_dump_helper_lib PUBLIC dbghelp shell32 ole32)
target_compile_options(ol_dump_helper_lib PRIVATE /W4 /permissive- /utf-8)
add_executable(openloader-dump src/dump_helper_main.cpp)
target_link_libraries(openloader-dump PRIVATE ol_dump_helper_lib)
target_compile_options(openloader-dump PRIVATE /W4 /permissive- /utf-8)
add_library(openloader::core ALIAS ol_core)
target_include_directories(ol_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_core PUBLIC D2RLPlugin::D2RLPlugin ol_seam_headers ol_api ol_backup ol_dump_helper_lib PRIVATE ol_frontend_v1 ol_ui_ext ol_render_audio ol_mpq ol_net_wire tomlplusplus_headers bcrypt dbghelp shell32 ole32)
if(WIN32)
    target_link_libraries(ol_core PRIVATE iphlpapi user32)
endif()
target_compile_options(ol_core PRIVATE /W4 /permissive- /utf-8)
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    OUTPUT_VARIABLE OL_GIT_SHA
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE OL_GIT_RESULT
)
if(NOT OL_GIT_RESULT EQUAL 0 OR OL_GIT_SHA STREQUAL "")
    set(OL_GIT_SHA "unknown")
endif()
target_compile_definitions(ol_core PRIVATE
    "OPENLOADER_CORE_VERSION=\"${PROJECT_VERSION}\""
    "OPENLOADER_GIT_SHA=\"${OL_GIT_SHA}\""
)

if(NOT BUILD_TESTING)
    return()
endif()

add_subdirectory("${PROJECT_SOURCE_DIR}/compat/tests/abi4/fixtures" "${CMAKE_CURRENT_BINARY_DIR}/abi4_fixtures")

add_executable(ol_core_unit_tests tests/unit_tests.cpp tests/test_support.cpp)
target_link_libraries(ol_core_unit_tests PRIVATE ol_core)
target_compile_options(ol_core_unit_tests PRIVATE /W4 /permissive- /utf-8)
add_test(NAME ol_core_unit COMMAND ol_core_unit_tests)
set_tests_properties(ol_core_unit PROPERTIES TIMEOUT 180)

add_executable(ol_core_toml_patch_tests tests/toml_patch_tests.cpp)
target_link_libraries(ol_core_toml_patch_tests PRIVATE ol_core)
target_compile_options(ol_core_toml_patch_tests PRIVATE /W4 /permissive- /utf-8)
add_test(NAME ol_core_toml_patch COMMAND ol_core_toml_patch_tests)
set_tests_properties(ol_core_toml_patch PROPERTIES TIMEOUT 60)

add_executable(ol_core_inventory_game_tests tests/inventory_game_tests.cpp tests/test_support.cpp)
target_link_libraries(ol_core_inventory_game_tests PRIVATE ol_core)
target_compile_options(ol_core_inventory_game_tests PRIVATE /W4 /permissive- /utf-8)
add_test(NAME ol_core_inventory_game COMMAND ol_core_inventory_game_tests)
set_tests_properties(ol_core_inventory_game PROPERTIES TIMEOUT 60)

# The crash dump helper and the faulting side that launches it.
add_executable(ol_core_crash_dump_tests tests/crash_dump_tests.cpp tests/test_support.cpp)
target_link_libraries(ol_core_crash_dump_tests PRIVATE ol_core)
target_compile_options(ol_core_crash_dump_tests PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(ol_core_crash_dump_tests PRIVATE "OL_DUMP_HELPER_PATH=L\"$<TARGET_FILE:openloader-dump>\"")
add_dependencies(ol_core_crash_dump_tests openloader-dump)
foreach(scenario IN ITEMS local_dump directory refuses_remote unwritable worker_thread deadline linked_folder redirected_file
        blocked_folder components_pinned cleanup_through_handle helper_kills_target end_spawn_fails end_helper_exits end_helper_hangs end_spawn_blocks end_helper_missing end_to_end
        components_no_write_share creates_relative relative_create_primitive end_prepared_helper helper_handle_rights busy_folder_is_logged)
    add_test(NAME ol_core_crash_dump_${scenario} COMMAND ol_core_crash_dump_tests ${scenario})
    set_tests_properties(ol_core_crash_dump_${scenario} PROPERTIES TIMEOUT 120)
endforeach()

# Open API v1 fixture plugins: open_fixture.cpp built once per scenario.
set(OL_OPEN_FIXTURES "")
# 64 bytes: one over OL_PLUGIN_ID_MAX.
string(REPEAT "a" 64 OL_LONG_OPEN_ID)
function(ol_add_open_fixture name)
    set(target "d2rl_fixture_${name}")
    add_library(${target} SHARED tests/open_fixture.cpp)
    target_link_libraries(${target} PRIVATE ol_sdk_headers)
    target_compile_definitions(${target} PRIVATE ${ARGN})
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${name}")
    set(OL_OPEN_FIXTURES ${OL_OPEN_FIXTURES} ${name} PARENT_SCOPE)
endfunction()
ol_add_open_fixture(open_good OPEN_ID="open.good")
ol_add_open_fixture(open_needs_good OPEN_ID="open.needs" OPEN_REQUIRES="open.good")
ol_add_open_fixture(open_needs_missing OPEN_ID="open.orphan" OPEN_REQUIRES="open.absent")
ol_add_open_fixture(open_null_query OPEN_ID="open.null" OPEN_QUERY=1)
ol_add_open_fixture(open_short_manifest OPEN_ID="open.short" OPEN_QUERY=2)
ol_add_open_fixture(open_query_fault OPEN_ID="open.qfault" OPEN_QUERY=3)
ol_add_open_fixture(open_newer_minor OPEN_ID="open.newer" "OPEN_API_VERSION=(OL_API_VERSION + 1)")
ol_add_open_fixture(open_other_major OPEN_ID="open.major" "OPEN_API_VERSION=OL_MAKE_VERSION(2, 0)")
ol_add_open_fixture(open_bad_id OPEN_ID="bad+id")
ol_add_open_fixture(open_reserved_id OPEN_ID="d2rloader.open")
ol_add_open_fixture(open_no_load OPEN_ID="open.noload" OPEN_NO_LOAD_EXPORT)
ol_add_open_fixture(open_refuse OPEN_ID="open.refuse" OPEN_LOAD=1)
ol_add_open_fixture(open_load_fault OPEN_ID="open.lfault" OPEN_LOAD=2)
ol_add_open_fixture(open_needs_caps OPEN_ID="open.caps" "OPEN_REQUIRED_CAPS=OL_CAP_HOOKS")
ol_add_open_fixture(open_api_major_zero OPEN_ID="open.zero" "OPEN_API_VERSION=OL_MAKE_VERSION(0, 5)")
ol_add_open_fixture(open_null_id OPEN_NULL_ID)
ol_add_open_fixture(open_long_id OPEN_ID="${OL_LONG_OPEN_ID}")
ol_add_open_fixture(open_null_deps OPEN_ID="open.nulldeps" OPEN_DEPS=1)
ol_add_open_fixture(open_wide_deps OPEN_ID="open.widedeps" OPEN_DEPS=2)
ol_add_open_fixture(open_event_fault OPEN_ID="open.efault" OPEN_EVENT=1)
ol_add_open_fixture(open_ui_fault OPEN_ID="open.uifault" OPEN_EVENT=1 OPEN_LISTEN=1)
ol_add_open_fixture(open_race OPEN_ID="open.race" OPEN_RACE=1)
ol_add_open_fixture(open_provider OPEN_ID="open.provider" OPEN_SERVICE=1)
ol_add_open_fixture(open_provider_refuse OPEN_ID="open.provider" OPEN_SERVICE=1 OPEN_LOAD=1)
ol_add_open_fixture(open_provider_ui OPEN_ID="open.provider" OPEN_SERVICE=1 OPEN_RACE=1)
ol_add_open_fixture(open_holder OPEN_ID="open.holder" OPEN_SERVICE=2)
ol_add_open_fixture(open_cycle_a OPEN_ID="open.cycle.a" OPEN_SERVICE=3 OPEN_PUBLISH="cycle.a" OPEN_ACQUIRE="cycle.b")
ol_add_open_fixture(open_cycle_b OPEN_ID="open.cycle.b" OPEN_SERVICE=3 OPEN_PUBLISH="cycle.b" OPEN_ACQUIRE="cycle.a")
ol_add_open_fixture(open_event_fault_multi OPEN_ID="open.emulti" OPEN_EVENT=1 OPEN_SECOND=1)
ol_add_open_fixture(open_second OPEN_ID="open.second" OPEN_SECOND=1)
ol_add_open_fixture(open_nested_fault OPEN_ID="open.nested" OPEN_NESTED=1)
ol_add_open_fixture(open_load_nested_fault OPEN_ID="open.lnested" OPEN_NESTED=2)
ol_add_open_fixture(open_frame_ok OPEN_ID="open.frame.ok" OPEN_FRAME=1)
ol_add_open_fixture(open_frame_fault OPEN_ID="open.frame.fault" OPEN_FRAME=2)
ol_add_open_fixture(open_overlay_ok OPEN_ID="open.overlay.ok" OPEN_OVERLAY=1)
ol_add_open_fixture(open_overlay_fault OPEN_ID="open.overlay.fault" OPEN_OVERLAY=2)
ol_add_open_fixture(open_config OPEN_ID="open.config" OPEN_CONFIG=1)
ol_add_open_fixture(open_unload_fault OPEN_ID="open.unload.fault" OPEN_UNLOAD_FAULT=1)
ol_add_open_fixture(open_dev_tool OPEN_ID="open.dev.tool" OPEN_DEV_TOOL=1)
ol_add_open_fixture(open_dev_probe OPEN_ID="open.dev.probe" OPEN_DEV_PROBE=1)

set(OL_WARMUP_FIXTURES "")
function(ol_add_warmup_abi_fixture name source)
    set(target "ol_fixture_${name}")
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${name}-manifest.rc")
    file(WRITE "${rc}" "1001 RCDATA { 4L }\n")
    add_library(${target} SHARED "${source}" "${rc}")
    target_link_libraries(${target} PRIVATE D2RLPlugin::D2RLPlugin ${ARGN})
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${name}")
    set(OL_WARMUP_FIXTURES ${OL_WARMUP_FIXTURES} ${name} PARENT_SCOPE)
endfunction()
add_library(ol_fixture_win32_ui_warmup_helper SHARED tests/fixtures/win32_ui_warmup_helper.cpp)
target_link_libraries(ol_fixture_win32_ui_warmup_helper PRIVATE user32)
target_compile_options(ol_fixture_win32_ui_warmup_helper PRIVATE /W4 /permissive- /utf-8)
set_target_properties(ol_fixture_win32_ui_warmup_helper PROPERTIES OUTPUT_NAME "win32_ui_warmup_helper")
list(APPEND OL_WARMUP_FIXTURES win32_ui_warmup_helper)
ol_add_warmup_abi_fixture(win32_ui_warmup_worker tests/fixtures/win32_ui_warmup_worker.cpp user32)
ol_add_warmup_abi_fixture(win32_ui_warmup_loader tests/fixtures/win32_ui_warmup_loader.cpp)
add_library(ol_fixture_win32_ui_warmup_open SHARED tests/fixtures/win32_ui_warmup_open.cpp)
target_link_libraries(ol_fixture_win32_ui_warmup_open PRIVATE ol_sdk_headers)
target_compile_options(ol_fixture_win32_ui_warmup_open PRIVATE /W4 /permissive- /utf-8)
set_target_properties(ol_fixture_win32_ui_warmup_open PROPERTIES OUTPUT_NAME "win32_ui_warmup_open")
list(APPEND OL_WARMUP_FIXTURES win32_ui_warmup_open)

set(fixture_header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/fixture_paths_$<CONFIG>.h")
set(fixture_lines "#pragma once\n")
foreach(name IN LISTS D2RL_FIXTURES OL_OPEN_FIXTURES)
    string(APPEND fixture_lines "#define FIXTURE_DLL_${name} L\"$<TARGET_FILE:d2rl_fixture_${name}>\"\n")
endforeach()
foreach(name IN LISTS OL_WARMUP_FIXTURES)
    string(APPEND fixture_lines "#define FIXTURE_DLL_${name} L\"$<TARGET_FILE:ol_fixture_${name}>\"\n")
endforeach()
# The shipped Open API plugins, loaded as they are built.
foreach(plugin IN ITEMS openloader-lua openloader-menu sample_client_hud)
    if(TARGET ${plugin})
        string(MAKE_C_IDENTIFIER "${plugin}" macro)
        string(APPEND fixture_lines "#define REAL_PLUGIN_${macro} L\"$<TARGET_FILE:${plugin}>\"\n")
    endif()
endforeach()
string(APPEND fixture_lines "#define FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/plugin-test-work\"\n")
file(GENERATE OUTPUT "${fixture_header}" CONTENT "${fixture_lines}")

add_executable(ol_core_plugin_tests tests/plugin_tests.cpp tests/test_support.cpp tests/d2rgs_loopback_helper.cpp)
target_link_libraries(ol_core_plugin_tests PRIVATE ol_core ol_net_wire ol_server_ref)
target_include_directories(ol_core_plugin_tests PRIVATE "${PROJECT_SOURCE_DIR}/services/net/src")
target_compile_options(ol_core_plugin_tests PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(ol_core_plugin_tests PRIVATE
    "FIXTURE_PATHS_HEADER=\"${CMAKE_CURRENT_BINARY_DIR}/fixtures/fixture_paths_$<CONFIG>.h\"")
foreach(name IN LISTS D2RL_FIXTURES OL_OPEN_FIXTURES)
    add_dependencies(ol_core_plugin_tests d2rl_fixture_${name})
endforeach()
foreach(name IN LISTS OL_WARMUP_FIXTURES)
    add_dependencies(ol_core_plugin_tests ol_fixture_${name})
endforeach()
foreach(plugin IN ITEMS openloader-lua openloader-menu sample_client_hud)
    if(TARGET ${plugin})
        add_dependencies(ol_core_plugin_tests ${plugin})
    endif()
endforeach()

set(OPENLOADER_PLUGIN_SCENARIOS
    discovery
    good_abi
    bad_abi
    missing_export
    invalid_info
    duplicate_same_scope
    mod_beats_global
    mod_beats_global_ordered
    load_order_star
    load_order_no_star
    load_order_unmatched
    startup_mod_settings
    scope_disabled
    failed_load_decline
    failed_load_fault
    publish_failure
    fault_before_publish
    fault_after_fault_check_abi
    fault_after_fault_check_open
    unload_order
    unload_dependencies
    service_queries
    config_and_console
    console_fault
    report_policy_fault
    report_policy_fault_gameplay
    open_api_load
    open_api_bad_query
    open_api_load_failures
    open_api_directory
    open_api_event_fault
    open_api_unload_race
    open_api_attach_phase
    open_api_hooks_withdrawn
    open_api_lease_order
    open_api_lease_cycle
    open_api_retained_state
    open_api_retained_reload
    open_api_refused_provider
    open_api_ui_unsupported
    open_api_event_fault_stops_plugin
    open_api_event_fault_nested
    open_api_event_fault_during_load
    open_api_event_fault_gameplay
    open_api_event_fault_stops_ui_callbacks
    open_api_real_plugins
    unreadable_dll_fails
    open_api_game_frame_fault
    open_api_overlay_fault
    open_api_config
    open_api_unload_fault
    open_api_capabilities
    host_session_open_lifecycle
    host_session_render_aspect
    host_session_render_stock
    host_session_render_no_backend
    host_session_context_scopes
    host_session_context_scopes_v1
    host_session_context_directory
    host_session_context_directory_v1
    host_session_gameplay_poll
    host_session_dev_default_on
    host_session_dev_server_off
    host_session_dev_server_on
    host_session_dev_local_tighten
    host_session_dev_runtime_override
    host_session_dev_join_session_e2e
    scoped_requires_default_order
    scoped_open_api_requires
    scoped_requires_explicit_load_order
    scoped_requires_failures_and_counts
    scoped_requires_config_end_to_end
    win32_ui_warmup
    win32_ui_warmup_open
)
foreach(scenario IN LISTS OPENLOADER_PLUGIN_SCENARIOS)
    add_test(NAME ol_core_plugin_${scenario} COMMAND ol_core_plugin_tests ${scenario})
    set_tests_properties(ol_core_plugin_${scenario} PROPERTIES TIMEOUT 60)
endforeach()

add_subdirectory("${PROJECT_SOURCE_DIR}/tests/contract/host" "${CMAKE_BINARY_DIR}/tests/contract/host")
