# Game-data services: DataTable, CustomTable, GameRule, Encounter, Item,
# ItemInteraction and Inventory, built as a static library that ol_core links.

set(OPENLOADER_GAMEDATA_SERVICES
    data_tables
    custom_tables
    game_rules
    encounters
    items
    item_interactions
    inventory
)

set(gamedata_sources
    src/gamedata.cpp
    src/handles.cpp
    src/mpq_archive.cpp
)
foreach(service IN LISTS OPENLOADER_GAMEDATA_SERVICES)
    list(APPEND gamedata_sources src/${service}.cpp)
endforeach()

add_library(ol_gamedata STATIC ${gamedata_sources})
add_library(openloader::gamedata ALIAS ol_gamedata)
target_include_directories(ol_gamedata PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The two static libraries reference each other: the Core constructor calls
# register_gamedata_services, and the services use the core registries.
target_link_libraries(ol_gamedata PUBLIC ol_core D2RLPlugin::D2RLPlugin PRIVATE shell32)
target_link_libraries(ol_core PUBLIC ol_gamedata)
target_compile_options(ol_gamedata PRIVATE /W4 /permissive- /utf-8)

# Open API v1 data service (ol_data_api over the host's ol_data_items_backend).
# A separate target beside the MVP services above; it shares no symbols with them.
add_subdirectory(v1)

if(NOT BUILD_TESTING)
    return()
endif()

add_library(ol_gamedata_test_support STATIC
    tests/gamedata_test_support.cpp
    "${PROJECT_SOURCE_DIR}/core/host/tests/test_support.cpp"
)
target_include_directories(ol_gamedata_test_support PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${PROJECT_SOURCE_DIR}/core/host/tests")
target_link_libraries(ol_gamedata_test_support PUBLIC ol_core)
target_compile_options(ol_gamedata_test_support PRIVATE /W4 /permissive- /utf-8)

foreach(service IN LISTS OPENLOADER_GAMEDATA_SERVICES ITEMS common)
    set(target ol_gamedata_${service}_tests)
    add_executable(${target} tests/${service}_tests.cpp)
    # Tests register through static objects; keep the support library whole.
    target_link_libraries(${target} PRIVATE ol_gamedata_test_support)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    add_test(NAME ol_gamedata_${service} COMMAND ${target})
    set_tests_properties(ol_gamedata_${service} PROPERTIES TIMEOUT 60)
endforeach()

# Fixture plugins for the loader scenarios: one source, one DLL per plugin id.
set(gamedata_fixture_lines "#pragma once\n")
foreach(fixture IN ITEMS a b)
    set(target ol_gamedata_fixture_${fixture})
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/fixtures/gamedata_${fixture}-manifest.rc")
    file(WRITE "${rc}" "1001 RCDATA { 4L }\n")
    add_library(${target} SHARED tests/fixtures/gamedata_plugin.cpp "${rc}")
    target_link_libraries(${target} PRIVATE D2RLPlugin::D2RLPlugin)
    target_compile_definitions(${target} PRIVATE FIXTURE_ID="gamedata.${fixture}")
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    set_target_properties(${target} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        OUTPUT_NAME "gamedata_${fixture}")
    string(APPEND gamedata_fixture_lines
        "#define GAMEDATA_FIXTURE_DLL_gamedata_${fixture} L\"$<TARGET_FILE:${target}>\"\n")
endforeach()
string(APPEND gamedata_fixture_lines
    "#define GAMEDATA_FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/scenario-work\"\n")
set(gamedata_fixture_header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/gamedata_fixture_paths_$<CONFIG>.h")
file(GENERATE OUTPUT "${gamedata_fixture_header}" CONTENT "${gamedata_fixture_lines}")

add_executable(ol_gamedata_scenario_tests tests/scenario_tests.cpp)
target_link_libraries(ol_gamedata_scenario_tests PRIVATE ol_gamedata_test_support)
# The generated null games leave their parameters unused.
target_compile_options(ol_gamedata_scenario_tests PRIVATE /W4 /permissive- /utf-8 /wd4100)
target_compile_definitions(ol_gamedata_scenario_tests PRIVATE
    "GAMEDATA_FIXTURE_PATHS_HEADER=\"${CMAKE_CURRENT_BINARY_DIR}/fixtures/gamedata_fixture_paths_$<CONFIG>.h\"")
add_dependencies(ol_gamedata_scenario_tests ol_gamedata_fixture_a ol_gamedata_fixture_b)
foreach(scenario IN ITEMS queries teardown_unload teardown_fault)
    add_test(NAME ol_gamedata_scenario_${scenario} COMMAND ol_gamedata_scenario_tests ${scenario})
    set_tests_properties(ol_gamedata_scenario_${scenario} PROPERTIES TIMEOUT 60)
endforeach()
