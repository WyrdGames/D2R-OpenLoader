# Lifecycle, Resource, SharedEvent, Thread and PluginCommunication service providers.
# The Localization service is in services/localization and the registration glue in
# services/host; the tests below drive all of them.
add_library(ol_runtime_impl STATIC
    src/lifecycle_service.cpp
    src/plugin_communication_service.cpp
    src/resource_service.cpp
    src/shared_event_service.cpp
    src/thread_service.cpp
)
target_include_directories(ol_runtime_impl PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_runtime_impl PUBLIC ol_core ol_seam_headers D2RLPlugin::D2RLPlugin)
target_compile_options(ol_runtime_impl PRIVATE /W4 /permissive- /utf-8)

if(NOT BUILD_TESTING)
    return()
endif()

set(OPENLOADER_RUNTIME_TEST_SUPPORT "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp")

add_executable(ol_runtime_unit_tests tests/unit_tests.cpp "${OPENLOADER_RUNTIME_TEST_SUPPORT}")
target_include_directories(ol_runtime_unit_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests" "${PROJECT_SOURCE_DIR}/tests/contract/host")
target_link_libraries(ol_runtime_unit_tests PRIVATE ol_runtime_host)
target_compile_options(ol_runtime_unit_tests PRIVATE /W4 /permissive- /utf-8)
add_test(NAME ol_runtime_unit COMMAND ol_runtime_unit_tests)
set_tests_properties(ol_runtime_unit PROPERTIES TIMEOUT 60)

# Fixture plugins that query the runtime services from D2RLoaderLoadPlugin.
#   ol_add_runtime_fixture(<name> DEFINES ...)
set(OPENLOADER_RUNTIME_FIXTURES "")
function(ol_add_runtime_fixture name)
    cmake_parse_arguments(PARSE_ARGV 1 FX "" "" "DEFINES")
    set(target "ol_runtime_fixture_${name}")
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${name}-manifest.rc")
    file(WRITE "${rc}" "1001 RCDATA { 4L }\n")
    add_library(${target} SHARED tests/fixtures/runtime_fixture.cpp "${rc}")
    target_link_libraries(${target} PRIVATE D2RLPlugin::D2RLPlugin)
    target_compile_definitions(${target} PRIVATE ${FX_DEFINES})
    set_target_properties(${target} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        OUTPUT_NAME "rt_${name}")
    set(OPENLOADER_RUNTIME_FIXTURES ${OPENLOADER_RUNTIME_FIXTURES} ${name} PARENT_SCOPE)
endfunction()

ol_add_runtime_fixture(provider DEFINES FIXTURE_ID="rt.provider" FIXTURE_PROVIDER)
ol_add_runtime_fixture(consumer DEFINES FIXTURE_ID="rt.consumer" FIXTURE_CONSUMER)
ol_add_runtime_fixture(listener DEFINES FIXTURE_ID="rt.listener")
ol_add_runtime_fixture(faulty DEFINES FIXTURE_ID="rt.faulty" FIXTURE_FAULTY)

set(runtime_fixture_header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/runtime_fixture_paths_$<CONFIG>.h")
set(runtime_fixture_lines "#pragma once\n")
foreach(name IN LISTS OPENLOADER_RUNTIME_FIXTURES)
    string(APPEND runtime_fixture_lines "#define RUNTIME_FIXTURE_DLL_${name} L\"$<TARGET_FILE:ol_runtime_fixture_${name}>\"\n")
endforeach()
string(APPEND runtime_fixture_lines "#define RUNTIME_FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/runtime-test-work\"\n")
file(GENERATE OUTPUT "${runtime_fixture_header}" CONTENT "${runtime_fixture_lines}")

add_executable(ol_runtime_plugin_tests tests/plugin_tests.cpp "${OPENLOADER_RUNTIME_TEST_SUPPORT}")
target_include_directories(ol_runtime_plugin_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/host/tests" "${PROJECT_SOURCE_DIR}/tests/contract/host")
target_link_libraries(ol_runtime_plugin_tests PRIVATE ol_runtime_host)
target_compile_options(ol_runtime_plugin_tests PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(ol_runtime_plugin_tests PRIVATE
    "RUNTIME_FIXTURE_PATHS_HEADER=\"${CMAKE_CURRENT_BINARY_DIR}/fixtures/runtime_fixture_paths_$<CONFIG>.h\"")
foreach(name IN LISTS OPENLOADER_RUNTIME_FIXTURES)
    add_dependencies(ol_runtime_plugin_tests ol_runtime_fixture_${name})
endforeach()

set(OPENLOADER_RUNTIME_SCENARIOS
    queries
    lifecycle
    resources
    shared_events
    threads
    localization
    communication
    callback_faults
    event_fault
    owner_teardown
)
foreach(scenario IN LISTS OPENLOADER_RUNTIME_SCENARIOS)
    add_test(NAME ol_runtime_plugin_${scenario} COMMAND ol_runtime_plugin_tests ${scenario})
    set_tests_properties(ol_runtime_plugin_${scenario} PROPERTIES TIMEOUT 60)
endforeach()
