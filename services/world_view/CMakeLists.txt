# SPDX-License-Identifier: MIT
# World view service (client v1.1, OL_SERVICE_WORLD_VIEW 1600): projections, line of
# sight, level facts, unit display hooks, ground labels and the show-items votes, plus
# the backend binding and decision chains the automap service (services/automap) shares.
# Host-neutral: builds on every platform.

add_library(ol_world_view STATIC
    src/text_sink.cpp
    src/world_view_service.cpp
)
add_library(openloader::world_view ALIAS ol_world_view)
target_include_directories(ol_world_view PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The default ol_unit <-> (type, id) resolver is the units service's handle registry.
target_link_libraries(ol_world_view PUBLIC ol_sdk_headers PRIVATE ol_units)
target_compile_features(ol_world_view PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_world_view PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(ol_world_view PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

# Contract suite: one CTest test per {"name", test_fn} case of the suite's table.
function(ol_world_view_contract target source)
    add_executable(${target} ${ARGN} "${source}"
        "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/automap/automap_site.cpp")
    target_include_directories(${target} PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/automap"
        "${PROJECT_SOURCE_DIR}/tests/contract/world_view")
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
    endif()
    file(STRINGS "${source}" lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
    get_filename_component(suite "${source}" DIRECTORY)
    get_filename_component(suite "${suite}" NAME)
    set(count 0)
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" case "${line}")
        add_test(NAME contract.${suite}.${case} COMMAND ${target} ${case})
        set_tests_properties(contract.${suite}.${case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
        math(EXPR count "${count} + 1")
    endforeach()
    if(count EQUAL 0)
        message(FATAL_ERROR "ol_world_view_contract: no test cases found in ${source}")
    endif()
endfunction()

if(BUILD_TESTING)
    ol_world_view_contract(ol_contract_world_view
        "${PROJECT_SOURCE_DIR}/tests/contract/world_view/world_view_contract_test.cpp")
    target_link_libraries(ol_contract_world_view PRIVATE ol_world_view ol_units)
endif()

# The automap suite, when services/automap was added first.
if(BUILD_TESTING AND TARGET ol_automap AND NOT TARGET ol_contract_automap)
    ol_world_view_contract(ol_contract_automap
        "${PROJECT_SOURCE_DIR}/tests/contract/automap/automap_contract_test.cpp")
    target_link_libraries(ol_contract_automap PRIVATE ol_automap ol_units)
endif()
