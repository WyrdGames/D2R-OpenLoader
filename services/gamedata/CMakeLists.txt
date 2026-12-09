# Game-data service: ol_data_api implementation backed by the host's
# ol_data_items_backend.

add_library(ol_gamedata STATIC
    src/data_service.cpp
    src/register.cpp
)
add_library(openloader::gamedata ALIAS ol_gamedata)
target_include_directories(ol_gamedata PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_gamedata PUBLIC ol_seam_headers)
if(MSVC)
    target_compile_options(ol_gamedata PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_gamedata PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
target_compile_features(ol_gamedata PUBLIC cxx_std_20)
