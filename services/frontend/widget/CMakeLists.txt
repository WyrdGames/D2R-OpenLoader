include("${PROJECT_SOURCE_DIR}/services/frontend/cmake/frontend.cmake")

# widget service: library, fixtures and tests.
ol_frontend_service(widget
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/widget.cpp")

ol_frontend_fixture(widget widget_fixture SOURCE tests/fixtures/widget_fixture.cpp ID "widget.fixture")

ol_frontend_tests(widget
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/widget_tests.cpp"
    TESTS
        table_layout
        find_panel_validation
        wrong_thread
        find_widget_validation
        handle_dedupe_and_counter
        handle_limit
        rect_and_flags
        handles_survive_reopen
        input_text
        dispatch_ui_action
        teardown_quiesce_finalize
        stale_after_reregistration
        detached_unavailable
        plugin_widget_scenario
        find_widget_allows_32_child_names)
