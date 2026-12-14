include("${PROJECT_SOURCE_DIR}/services/frontend/cmake/frontend.cmake")

# network service: library, fixtures and tests.
ol_frontend_service(network SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/network.cpp")

ol_frontend_fixture(network network_fixture SOURCE tests/fixtures/network_fixture.cpp ID "net.fixture")

ol_frontend_tests(network
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/network_tests.cpp"
    TESTS
        table_layout
        register_validation
        register_owner_states
        unregister_paths
        channel_info
        connect_local
        connect_client
        connect_client_timeout
        session_transport_change
        accept_reject_header_rules
        unregister_after_quiesce
        client_receive
        send_to_host_validation
        send_to_host_client_role
        send_rate_limit
        send_to_client_paths
        callback_depth
        host_receive
        forget_client_drops_peers
        forget_then_reconnect
        host_reject_reasons
        malformed_packet_logged_once
        session_change_resets
        peer_player
        callback_fault
        quiesce_and_finalize
        stale_handle_after_reregister
        plugin_fixture)

# http service: library, fixtures and tests.
ol_frontend_service(http
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/http.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/http_winhttp.cpp"
    LIBS winhttp)

ol_frontend_fixture(http http_plugin SOURCE tests/fixtures/http_fixture.cpp ID "http.plugin")

ol_frontend_tests(http
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/http_tests.cpp"
    LIBS ws2_32
    TESTS
        http_table
        http_send_validation
        http_url_rules
        http_header_rules
        http_owner_state
        http_delivery
        http_cancel
        http_cancel_busy_during_callback
        http_limits
        http_owner_quiesce
        http_owner_finalize_waits_for_callback
        http_callback_fault
        http_detach_stops_workers
        http_error_mapping
        http_response_header_parsing
        http_response_header_parsing_reference
        http_winhttp_get
        http_winhttp_user_agent_override
        http_winhttp_post
        http_winhttp_status
        http_winhttp_size_limit
        http_winhttp_timeout
        http_winhttp_redirect
        http_winhttp_cancel_in_flight
        http_plugin_send
        http_plugin_unload_in_flight)
