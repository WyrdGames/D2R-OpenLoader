# SPDX-License-Identifier: MIT
# Automap service (client v1.1, OL_SERVICE_AUTOMAP 1601): reveal, markers, map layers,
# header and terror label providers, limits, terror zones and the waypoint panel. It
# shares the world view's backend binding and decision chains (services/world_view).
# Host-neutral: builds on every platform.

add_library(ol_automap STATIC
    src/automap_service.cpp
)
add_library(openloader::automap ALIAS ol_automap)
target_include_directories(ol_automap PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_automap PUBLIC ol_world_view)
target_compile_features(ol_automap PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_automap PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(ol_automap PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

# The contract suite uses services/world_view's helper; whichever of the two directories
# is added second defines it (the root adds services/automap first).
if(BUILD_TESTING AND COMMAND ol_world_view_contract AND NOT TARGET ol_contract_automap)
    ol_world_view_contract(ol_contract_automap
        "${PROJECT_SOURCE_DIR}/tests/contract/automap/automap_contract_test.cpp")
    target_link_libraries(ol_contract_automap PRIVATE ol_automap ol_units)
endif()
