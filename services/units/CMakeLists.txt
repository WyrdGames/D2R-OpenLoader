# Units service: ol_world_api and ol_item_actions_api implementation backed
# by the host's ol_units_backend and ol_data_items_backend.

add_library(ol_units STATIC
    src/unit_service.cpp
    src/register.cpp
)
add_library(openloader::units ALIAS ol_units)
target_include_directories(ol_units PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_units PUBLIC ol_seam_headers)
if(MSVC)
    target_compile_options(ol_units PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_units PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
target_compile_features(ol_units PUBLIC cxx_std_20)
