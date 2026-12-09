# Host core: plugin discovery, manifest checks, load order, owners and the service registry.
add_library(ol_core STATIC
    src/approval.cpp
    src/config.cpp
    src/console.cpp
    src/core.cpp
    src/discovery.cpp
    src/file_hash.cpp
    src/load_order.cpp
    src/log.cpp
    src/manifest.cpp
    src/owners.cpp
    src/plugin_api.cpp
    src/plugin_id.cpp
    src/plugin_order.cpp
    src/plugin_host.cpp
    src/compose_host.cpp
    src/service_router.cpp
    src/runtime.cpp
    src/seh.cpp
    src/services.cpp
    src/settings.cpp
    src/workers.cpp
)
add_library(openloader::core ALIAS ol_core)
target_include_directories(ol_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_core PUBLIC D2RLPlugin::D2RLPlugin ol_seam_headers PRIVATE tomlplusplus_headers bcrypt)
target_compile_options(ol_core PRIVATE /W4 /permissive- /utf-8)

if(NOT BUILD_TESTING)
    return()
endif()

add_subdirectory("${PROJECT_SOURCE_DIR}/compat/tests/abi4/fixtures" "${CMAKE_CURRENT_BINARY_DIR}/abi4_fixtures")

add_executable(ol_core_unit_tests tests/unit_tests.cpp tests/test_support.cpp)
target_link_libraries(ol_core_unit_tests PRIVATE ol_core)
target_compile_options(ol_core_unit_tests PRIVATE /W4 /permissive- /utf-8)
add_test(NAME ol_core_unit COMMAND ol_core_unit_tests)
set_tests_properties(ol_core_unit PROPERTIES TIMEOUT 60)

set(fixture_header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/fixture_paths_$<CONFIG>.h")
set(fixture_lines "#pragma once\n")
foreach(name IN LISTS D2RL_FIXTURES)
    string(APPEND fixture_lines "#define FIXTURE_DLL_${name} L\"$<TARGET_FILE:d2rl_fixture_${name}>\"\n")
endforeach()
string(APPEND fixture_lines "#define FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/plugin-test-work\"\n")
file(GENERATE OUTPUT "${fixture_header}" CONTENT "${fixture_lines}")

add_executable(ol_core_plugin_tests tests/plugin_tests.cpp tests/test_support.cpp)
target_link_libraries(ol_core_plugin_tests PRIVATE ol_core)
target_compile_options(ol_core_plugin_tests PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(ol_core_plugin_tests PRIVATE
    "FIXTURE_PATHS_HEADER=\"${CMAKE_CURRENT_BINARY_DIR}/fixtures/fixture_paths_$<CONFIG>.h\"")
foreach(name IN LISTS D2RL_FIXTURES)
    add_dependencies(ol_core_plugin_tests d2rl_fixture_${name})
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
    scope_disabled
    failed_load_decline
    failed_load_fault
    publish_failure
    unload_order
    unload_dependencies
    service_queries
    config_and_console
    console_fault
)
foreach(scenario IN LISTS OPENLOADER_PLUGIN_SCENARIOS)
    add_test(NAME ol_core_plugin_${scenario} COMMAND ol_core_plugin_tests ${scenario})
    set_tests_properties(ol_core_plugin_${scenario} PROPERTIES TIMEOUT 60)
endforeach()

add_subdirectory("${PROJECT_SOURCE_DIR}/tests/contract/host" "${CMAKE_BINARY_DIR}/tests/contract/host")
