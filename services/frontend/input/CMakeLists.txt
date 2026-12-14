include("${PROJECT_SOURCE_DIR}/services/frontend/cmake/frontend.cmake")

# input service: library, fixtures and tests.
ol_frontend_service(input
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/input.cpp")

ol_frontend_fixture(input input_fixture SOURCE tests/fixtures/input_fixture.cpp ID "input.plugin")

ol_frontend_tests(input
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/input_tests.cpp"
    TESTS
        input_table
        input_register_validation
        input_register_owner_state
        input_register_conflict
        input_binding_rules
        input_get_binding
        input_unregister
        input_publish_activates
        input_dispatch_press_release
        input_dispatch_order
        input_dispatch_modifier_exact
        input_callback_invalid_result
        input_callback_raises
        input_release_callback_raises
        input_owner_quiesce
        input_owner_finalize
        input_finalize_waits_for_callback
        input_unregister_from_callback
        input_unregister_waits_for_callback
        input_stale_handles
        input_bindings_load
        input_bindings_load_value_rules
        input_bindings_parse_error
        input_bindings_size_limit
        input_bindings_save
        input_bindings_write_failure
        input_detach_clears_instance
        plugin_input_scenario
        input_controls_enum_snapshot
        input_controls_assign_and_persist
        input_controls_clear_and_text
        input_controls_panel_events)
