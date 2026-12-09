include("${PROJECT_SOURCE_DIR}/services/frontend/cmake/frontend.cmake")

# panel service: library, fixtures and tests.
ol_frontend_service(panel
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/panel.cpp")

ol_frontend_fixture(panel panel_fixture SOURCE tests/fixtures/panel_fixture.cpp ID "panel.fixture")

ol_frontend_tests(panel
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/panel_tests.cpp"
    TESTS
        table_layout
        register_panel_validation
        register_needs_ui_thread
        publish_rules
        unregister_panel
        panel_info
        open_close_toggle
        bind_player_page_grid
        bind_without_page_source
        child_layouts
        controller_route
        route_reserved_namespaces
        teardown_quiesce_finalize
        quiesce_off_ui_thread
        stale_handles
        plugin_panel_scenario
        child_layout_limit_after_panel_conflict
        route_without_plugin_id
        route_failed_label_consumes_handle
        route_plugin_id_namespace_chars)
