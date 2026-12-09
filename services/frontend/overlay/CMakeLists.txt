include("${PROJECT_SOURCE_DIR}/services/frontend/cmake/frontend.cmake")

# overlay service: library, fixtures and tests.
ol_frontend_service(overlay SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/overlay.cpp")

ol_frontend_fixture(overlay overlay_draw SOURCE tests/fixtures/overlay_fixture.cpp ID "overlay.draw")
ol_frontend_fixture(overlay overlay_fault SOURCE tests/fixtures/overlay_fixture.cpp ID "overlay.fault"
    DEFINES FIXTURE_FAULT)

ol_frontend_tests(overlay SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/overlay_tests.cpp" TESTS
    overlay_table_layout
    overlay_unavailable_without_provider
    overlay_query_enables_frames
    overlay_register_validation
    overlay_register_after_publish_busy
    overlay_register_inactive_owner
    overlay_unregister_validation
    overlay_unregister_from_callback
    overlay_metrics_not_ready_then_ready
    overlay_metrics_validation
    overlay_frame_input_validation
    overlay_priority_order
    overlay_staged_until_publish
    overlay_no_window_without_callbacks
    overlay_draw_line_validation
    overlay_draw_rectangle_validation
    overlay_draw_filled_rectangle_validation
    overlay_draw_text_validation
    overlay_measure_text
    overlay_clip_stack
    overlay_canvas_stale_after_callback
    overlay_canvas_wrong_thread
    overlay_canvas_owner_mismatch
    overlay_null_draw_list
    overlay_color_packing
    overlay_quiesce_stops_callbacks
    overlay_finalize_erases
    overlay_callback_fault
    overlay_fixture_draw_and_unload
    overlay_fixture_fault)
