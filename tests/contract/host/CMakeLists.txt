# Plugin-host contract tests: the real host (compose/link/load) against fake seam interfaces and fixture plugins.
# On Windows core/host adds this directory; elsewhere tests/contract/CMakeLists.txt does, and only the
# host-neutral Open API v1 and archive suites build.
if(NOT BUILD_TESTING)
    return()
endif()

if(OPENLOADER_WINDOWS_TARGETS)
    set(OL_HOST_FIXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/host_fixture.cpp")
    set(OL_HOST_FIXTURES "")

    # ol_add_host_fixture(<name> ID <plugin id> [ABI <manifest abi>] [DEFINES ...])
    function(ol_add_host_fixture name)
        cmake_parse_arguments(PARSE_ARGV 1 FX "" "ID;ABI" "DEFINES")
        if(NOT FX_ABI)
            set(FX_ABI 4)
        endif()
        set(rc "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${name}-manifest.rc")
        file(WRITE "${rc}" "1001 RCDATA { ${FX_ABI}L }\n")
        set(target "ol_host_fixture_${name}")
        add_library(${target} SHARED "${OL_HOST_FIXTURE_SOURCE}" "${rc}")
        target_link_libraries(${target} PRIVATE D2RLPlugin::D2RLPlugin)
        target_compile_definitions(${target} PRIVATE FIXTURE_ID="${FX_ID}" FIXTURE_ABI=${FX_ABI} ${FX_DEFINES})
        set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" OUTPUT_NAME "hf_${name}")
        set(OL_HOST_FIXTURES ${OL_HOST_FIXTURES} ${name} PARENT_SCOPE)
    endfunction()

    ol_add_host_fixture(good ID "fx.good")
    ol_add_host_fixture(a ID "fx.a")
    ol_add_host_fixture(b ID "fx.b")
    ol_add_host_fixture(c ID "fx.c")
    ol_add_host_fixture(d ID "fx.d")
    ol_add_host_fixture(e ID "fx.e")
    ol_add_host_fixture(faulttask ID "fx.faulttask" DEFINES FIXTURE_FAULT_TASK)
    ol_add_host_fixture(report ID "fx.report" DEFINES FIXTURE_FAULT_TASK)
    ol_add_host_fixture(crashload ID "fx.crashload" DEFINES FIXTURE_FAULT_LOAD)
    ol_add_host_fixture(abi2 ID "fx.abi2" ABI 2)
    ol_add_host_fixture(abi3 ID "fx.abi3" ABI 3)
    ol_add_host_fixture(abi5 ID "fx.abi5" ABI 5)
    ol_add_host_fixture(abi6 ID "fx.abi6" ABI 6)

    set(header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/host_fixture_paths_$<CONFIG>.h")
    set(lines "#pragma once\n")
    foreach(name IN LISTS OL_HOST_FIXTURES)
        string(APPEND lines "#define HOST_FIXTURE_DLL_${name} L\"$<TARGET_FILE:ol_host_fixture_${name}>\"\n")
    endforeach()
    string(APPEND lines "#define HOST_FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/host-contract-work\"\n")
    file(GENERATE OUTPUT "${header}" CONTENT "${lines}")

    add_executable(ol_host_contract_tests host_contract_tests.cpp "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_host_contract_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests"
        "${PROJECT_SOURCE_DIR}/compat/d2rcore/tests/handoff" "${PROJECT_SOURCE_DIR}/core/include")
    target_link_libraries(ol_host_contract_tests PRIVATE ol_core ol_mapper_core ol_cr_handoff ol_cr_pluginsdk)
    target_compile_options(ol_host_contract_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_host_contract_tests PRIVATE "HOST_FIXTURE_PATHS_HEADER=\"${header}\"")
    foreach(name IN LISTS OL_HOST_FIXTURES)
        add_dependencies(ol_host_contract_tests ol_host_fixture_${name})
    endforeach()

    set(OL_HOST_CONTRACTS
        lh07_order_cycle lh07_order_rules lh12_fault_policy lh12_load_fault lh14_workers lh14_worker_stuck lh14_worker_fault lh16_vfs
        cf02_typed_config cf03_loader_settings svc1_lifecycle svc13_thread svc2_resource svc9_21_tables
        seam_unsupported_ids svc_enablement_gate svc_family_teardown seam_owner_resolver seam_unload_order seam_abi_probe
        scopes_from_launch launch_mod_flag
    )
    foreach(scenario IN LISTS OL_HOST_CONTRACTS)
        add_test(NAME contract.host.${scenario} COMMAND ol_host_contract_tests ${scenario})
        set_tests_properties(contract.host.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    set(OL_HOST_FIXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/family_ui_fixture.cpp")
    ol_add_host_fixture(input ID "fx.input")
    add_library(ol_host_fixture_open_good SHARED "${PROJECT_SOURCE_DIR}/core/host/tests/open_fixture.cpp")
    target_link_libraries(ol_host_fixture_open_good PRIVATE ol_sdk_headers)
    target_compile_definitions(ol_host_fixture_open_good PRIVATE OPEN_ID="open.good")
    target_compile_options(ol_host_fixture_open_good PRIVATE /W4 /permissive- /utf-8)
    add_library(ol_host_fixture_open_second SHARED "${PROJECT_SOURCE_DIR}/core/host/tests/open_fixture.cpp")
    target_link_libraries(ol_host_fixture_open_second PRIVATE ol_sdk_headers)
    target_compile_definitions(ol_host_fixture_open_second PRIVATE OPEN_ID="open.second")
    target_compile_options(ol_host_fixture_open_second PRIVATE /W4 /permissive- /utf-8)
    add_executable(ol_family_ui_contract_tests family_ui_tests.cpp "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_family_ui_contract_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests" "${PROJECT_SOURCE_DIR}/core/host/src/families")
    target_link_libraries(ol_family_ui_contract_tests PRIVATE ol_core ol_frontend_input ol_frontend_panel ol_frontend_widget)
    target_compile_options(ol_family_ui_contract_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_family_ui_contract_tests PRIVATE
        "FAMILY_UI_FIXTURE_DLL=L\"$<TARGET_FILE:ol_host_fixture_input>\""
        "FAMILY_UI_OPEN_PLUGIN_DLL=L\"$<TARGET_FILE:ol_host_fixture_open_good>\""
        "FAMILY_UI_OPEN_SIBLING_DLL=L\"$<TARGET_FILE:ol_host_fixture_open_second>\""
        "FAMILY_UI_WORK_DIR=L\"${CMAKE_CURRENT_BINARY_DIR}/family-ui-work\"")
    add_dependencies(ol_family_ui_contract_tests ol_host_fixture_input ol_host_fixture_open_good ol_host_fixture_open_second)
    foreach(scenario IN ITEMS missing_symbol no_symbol_table full_resolver key_dispatch bindings_file
            panel_missing_symbol widget_missing_symbol ui_no_symbol_table ui_full_resolver panel_bind_no_page panel_filter panel_present
            widget_calls panel_backend charselect_tabs_hidden charselect_tabs_toggle_off charselect_tabs_fault_latch
            settings_ui_gear_opens_game_creation settings_ui_tab_switch_hides_and_restores_native
            settings_ui_f10_charselect_toggle settings_ui_native_fault_latch
            settings_ui_auto_backup_waits_for_frontend_and_saves_idle
            settings_ui_auto_backup_shutdown_drain_and_reenter_cancel
            ui_message_non_matching_skips_bogus_text ui_message_bounded_text_read ui_message_reader_seh_fault_latch
            multiplayer_host_port_occupied multiplayer_host_listener_failed multiplayer_join_retry
            multiplayer_join_preflight multiplayer_join_socket settings_ui_plugin_widgets
            settings_ui_plugin_validate_blocks_apply settings_ui_plugin_discard_reverts settings_ui_plugin_apply_persists
            settings_ui_plugin_open_settings_page settings_ui_plugin_removed_while_closed
            settings_ui_plugin_removed_while_open settings_ui_plugin_fault_removes_pages
            settings_ui_plugin_slot_carousel)
        add_test(NAME contract.family_ui.${scenario} COMMAND ol_family_ui_contract_tests ${scenario})
        set_tests_properties(contract.family_ui.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    set(OL_HOST_FIXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/family_data_fixture.cpp")
    ol_add_host_fixture(tables ID "fx.tables")
    add_executable(ol_family_data_contract_tests family_data_tests.cpp "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_family_data_contract_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests")
    target_link_libraries(ol_family_data_contract_tests PRIVATE ol_core)
    target_compile_options(ol_family_data_contract_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_family_data_contract_tests PRIVATE
        "FAMILY_DATA_FIXTURE_DLL=L\"$<TARGET_FILE:ol_host_fixture_tables>\""
        "FAMILY_DATA_WORK_DIR=L\"${CMAKE_CURRENT_BINARY_DIR}/family-data-work\"")
    add_dependencies(ol_family_data_contract_tests ol_host_fixture_tables)
    foreach(scenario IN ITEMS unbacked packed_tables missing_txt game_runtime data_missing_symbol data_tables)
        add_test(NAME contract.family_data.${scenario} COMMAND ol_family_data_contract_tests ${scenario})
        set_tests_properties(contract.family_data.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    add_executable(ol_family_overlay_contract_tests family_overlay_tests.cpp
        "${PROJECT_SOURCE_DIR}/services/frontend/tests/test_main.cpp" "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_family_overlay_contract_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/services/frontend/tests" "${PROJECT_SOURCE_DIR}/core/host/tests")
    target_link_libraries(ol_family_overlay_contract_tests PRIVATE ol_core ol_frontend_overlay ol_gamedata)
    target_compile_options(ol_family_overlay_contract_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS family_overlay_missing_symbol family_overlay_frame_reaches_game)
        add_test(NAME contract.host.${scenario} COMMAND ol_family_overlay_contract_tests ${scenario})
        set_tests_properties(contract.host.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    add_executable(ol_family_network_contract_tests family_network_tests.cpp
        "${PROJECT_SOURCE_DIR}/services/frontend/tests/test_main.cpp" "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_family_network_contract_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/services/frontend/tests" "${PROJECT_SOURCE_DIR}/core/host/tests"
        "${PROJECT_SOURCE_DIR}/core/host/src/families")
    target_link_libraries(ol_family_network_contract_tests PRIVATE ol_core ol_frontend_network ol_net_wire ol_gamedata)
    target_compile_options(ol_family_network_contract_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS family_network_missing_symbol family_network_versions_and_teardown
            family_network_local_and_framing family_network_packet_routing_and_malformed family_network_peer_player
            family_network_tcpenv_handshake)
        add_test(NAME contract.host.${scenario} COMMAND ol_family_network_contract_tests ${scenario})
        set_tests_properties(contract.host.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    # The localization family over fake compat string lookups.
    add_executable(ol_host_family_localization_tests family_localization_tests.cpp "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")
    target_include_directories(ol_host_family_localization_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests")
    target_link_libraries(ol_host_family_localization_tests PRIVATE ol_core)
    target_compile_options(ol_host_family_localization_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS no_symbols_unavailable any_missing_lookup_symbol_unavailable lookups_reach_compat
            plugin_strings_reach_store missing_plugin_string_symbol_still_serves teardown_restores_defaults)
        add_test(NAME contract.host.family_localization.${scenario} COMMAND ol_host_family_localization_tests ${scenario})
        set_tests_properties(contract.host.family_localization.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    # The item family over a fake game-symbol resolver.
    add_executable(ol_host_family_items_tests family_items_tests.cpp)
    target_link_libraries(ol_host_family_items_tests PRIVATE ol_gamedata_test_support)
    target_compile_options(ol_host_family_items_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS FullResolverEnablesItemInteraction AnyMissingSymbolDisablesAffectedServices
            FullResolverEnablesInventory NoRuntimeEnablesNothing GridEventReachesListener InventoryQueriesReachFakeGame
            CustomPageSavedLoadForwardsThroughEventHub)
        add_test(NAME contract.host.family_items.${scenario} COMMAND ol_host_family_items_tests ${scenario})
        set_tests_properties(contract.host.family_items.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    # Item (service 15) over a fake game-symbol resolver.
    add_executable(ol_host_family_item15_tests family_item15_tests.cpp)
    target_link_libraries(ol_host_family_item15_tests PRIVATE ol_gamedata_test_support)
    target_compile_options(ol_host_family_item15_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS FullResolverEnablesItem15 AnyMissingSymbolLeavesItem15Unavailable
            NoRuntimeEnablesNothing DispatchesItemCallsToFakeGame)
        add_test(NAME contract.host.family_item15.${scenario} COMMAND ol_host_family_item15_tests ${scenario})
        set_tests_properties(contract.host.family_item15.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()

    # GameRule (service 11) over a fake game-symbol resolver.
    add_executable(ol_host_family_game_rule_tests family_game_rule_tests.cpp)
    target_link_libraries(ol_host_family_game_rule_tests PRIVATE ol_gamedata_test_support)
    target_compile_options(ol_host_family_game_rule_tests PRIVATE /W4 /permissive- /utf-8)
    foreach(scenario IN ITEMS FullResolverEnablesGameRuleTable TeardownDisablesGameRule NoRuntimeEnablesNoGameRule
            MaxSocketsReachesFakeGame MaxSocketsRejectsBadCalls TotalMaxStackReachesFakeGame TotalMaxStackRejectsBadCalls
            RuntimeMaxSkillLevelReadsCallerBank RuntimeMaxSkillLevelRejectsBadCalls CanAllocateSkillChecksGatesCapAndPoints
            CanAllocateSkillShortCircuitsGates CanAllocateSkillEvaluatesPointCostCalc CanAllocateSkillRejectsBadCalls
            MissingGameRuleSymbolDisablesOnlyGameRule TownLevelRegistrationFollowsOwnerLifecycle
            TownRuleSlotsFailClosed)
        add_test(NAME contract.host.family_game_rule.${scenario} COMMAND ol_host_family_game_rule_tests ${scenario})
        set_tests_properties(contract.host.family_game_rule.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
    endforeach()
endif()

# The host wire (game symbols and game events), header-only on every platform.
add_executable(ol_host_wire_contract_tests host_wire_tests.cpp)
target_include_directories(ol_host_wire_contract_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/include")
target_link_libraries(ol_host_wire_contract_tests PRIVATE ol_seam_headers)
target_compile_features(ol_host_wire_contract_tests PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(ol_host_wire_contract_tests PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_host_wire_contract_tests PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
foreach(scenario IN ITEMS game_symbols event_hub_fan_out native_ui_message_fields)
    add_test(NAME contract.host_wire.${scenario} COMMAND ol_host_wire_contract_tests ${scenario})
    set_tests_properties(contract.host_wire.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
endforeach()

# Open API v1 contract tests (detail store, events, leases, console, dispatch).
add_executable(ol_api_contract_tests
    ol_api_tests.cpp
    "${PROJECT_SOURCE_DIR}/core/api/src/detail_store.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/event_dispatch.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/service_lease.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/ol_dispatch.cpp"
)
target_include_directories(ol_api_contract_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/sdk/include"
    "${PROJECT_SOURCE_DIR}/core/api/include"
)
find_package(Threads REQUIRED)
target_link_libraries(ol_api_contract_tests PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(ol_api_contract_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_api_contract_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(ol_api_contract_tests PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

set(OL_API_CONTRACTS
    detail_store event_dispatch event_callback_guard event_fire_to service_leases ol_session console_commands plugin_registry
    config_change_event plugin_record_stride service_lease_reentrancy service_lease_remove_plugin unsubscribe_in_flight
    config_set_throws registration_races_teardown registries_refuse_closed_plugin fault_before_record_stands
    emit_after_source_closed concurrent_faults_do_not_deadlock detached_plugin_is_drained
    sweep_does_not_block_in_plugin_call sweep_skips_leased_service_then_finishes teardown_finalizes_detached_plugins
    detached_plugin_reclaimed_when_calls_end
    stop_callbacks_before_unload one_shot_callback_drained command_handlers_drained leases_drained_before_unload
)
foreach(scenario IN LISTS OL_API_CONTRACTS)
    add_test(NAME contract.api.${scenario} COMMAND ol_api_contract_tests ${scenario})
    set_tests_properties(contract.api.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
endforeach()

# Open API v1 service tables of the core (queryService results, UI availability and thread rule, net getters).
add_executable(ol_open_services_contract_tests
    open_services_tests.cpp
    "${PROJECT_SOURCE_DIR}/core/host/src/open_services.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/detail_store.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/event_dispatch.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/service_lease.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/ol_dispatch.cpp"
)
target_include_directories(ol_open_services_contract_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/core/host/src"
    "${PROJECT_SOURCE_DIR}/core/host/include"
    "${PROJECT_SOURCE_DIR}/core/api/include"
    "${PROJECT_SOURCE_DIR}/sdk/include"
)
target_link_libraries(ol_open_services_contract_tests PRIVATE ol_frontend_v1 ol_ui_ext ol_render_audio Threads::Threads)
target_compile_features(ol_open_services_contract_tests PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(ol_open_services_contract_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_open_services_contract_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(ol_open_services_contract_tests PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
foreach(scenario IN ITEMS unknown_service_ids ui_without_backend ui_rejects_worker_threads
        unloaded_plugin_leaves_no_panels net_struct_size cleanup_runs_on_ui_thread backend_reentry
        panel_swept_during_create ui_ext_alone_rejects_worker_threads
        ui_ext_rebind_keeps_old_thread ui_ext_stopped_plugin_is_drained overlay_and_capabilities
        overlay_quiesce_and_ui_thread_destroy overlay_fault_isolation render_audio_capabilities
        render_aspect_stacking render_wrong_thread render_events_reach_session ui_ext_config
        ui_ext_settings_applied_is_targeted ui_ext_page_title_fallback ui_ext_close_removes_pages
        dev_session_query_and_policy dev_session_debug_and_console resolve_session_policy_truth_table)
    add_test(NAME contract.open_services.${scenario} COMMAND ol_open_services_contract_tests ${scenario})
    set_tests_properties(contract.open_services.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
endforeach()

# Plugin settings pages: UI-ext service, OpenServices and the core's settings store, on every platform.
add_executable(plugin_settings_contract_test
    plugin_settings_contract_test.cpp
    "${PROJECT_SOURCE_DIR}/core/host/src/open_services.cpp"
    "${PROJECT_SOURCE_DIR}/core/host/src/plugin_settings_store.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/detail_store.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/event_dispatch.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/service_lease.cpp"
    "${PROJECT_SOURCE_DIR}/core/api/src/ol_dispatch.cpp"
)
target_include_directories(plugin_settings_contract_test PRIVATE
    "${PROJECT_SOURCE_DIR}/core/host/src"
    "${PROJECT_SOURCE_DIR}/core/host/include"
    "${PROJECT_SOURCE_DIR}/core/api/include"
    "${PROJECT_SOURCE_DIR}/sdk/include"
)
target_link_libraries(plugin_settings_contract_test PRIVATE ol_frontend_v1 ol_ui_ext ol_render_audio Threads::Threads)
target_compile_features(plugin_settings_contract_test PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(plugin_settings_contract_test PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(plugin_settings_contract_test PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(plugin_settings_contract_test PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
foreach(scenario IN ITEMS registration_multi_kind registration_rejects registration_limits
        registration_table_type_mismatch title_fallback pagination validate_blocks_apply discard_reverts
        apply_persists_and_targets_owner apply_reports_write_failure reset_to_defaults remove_page_drops_drafts
        stale_page_during_apply closed_plugin_is_refused off_thread_close_removes_on_ui_thread open_page_requests
        unbind_withdraws_hooks_and_pages)
    add_test(NAME contract.plugin_settings.${scenario} COMMAND plugin_settings_contract_test ${scenario})
    set_tests_properties(contract.plugin_settings.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
endforeach()

# Plugin archive tests [SP-05]: approval gating, ZIP hardening, mount hygiene.
# On Linux the same source builds against tests/contract/host/file_hash_stub.cpp.
if(TARGET ol_core)
    add_executable(ol_archive_contract_tests archive_tests.cpp)
    target_link_libraries(ol_archive_contract_tests PRIVATE ol_core)
else()
    add_executable(ol_archive_contract_tests archive_tests.cpp file_hash_stub.cpp
        "${PROJECT_SOURCE_DIR}/services/host/src/archives.cpp"
        "${PROJECT_SOURCE_DIR}/core/host/src/approval.cpp"
        "${PROJECT_SOURCE_DIR}/core/host/src/config.cpp")
    target_link_libraries(ol_archive_contract_tests PRIVATE tomlplusplus_headers)
    target_include_directories(ol_archive_contract_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/core/host/include"
        "${PROJECT_SOURCE_DIR}/services/host/include"
        "${PROJECT_SOURCE_DIR}/third_party/d2rl_pluginsdk/include")
endif()
if(MSVC)
    target_compile_options(ol_archive_contract_tests PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_archive_contract_tests PRIVATE -Wall -Wextra -Werror)
endif()

set(OL_ARCHIVE_CONTRACTS extract_good extract_rejects discovery_approval)
foreach(scenario IN LISTS OL_ARCHIVE_CONTRACTS)
    add_test(NAME contract.archive.${scenario} COMMAND ol_archive_contract_tests ${scenario})
    set_tests_properties(contract.archive.${scenario} PROPERTIES TIMEOUT 60 LABELS "CONTRACT")
endforeach()
