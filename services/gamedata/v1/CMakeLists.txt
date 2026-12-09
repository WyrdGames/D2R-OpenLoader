# Open API v1 data service: ol_data_api implementation backed by the host's
# ol_data_items_backend. Separate from the MVP ol_gamedata library.

add_library(ol_data_service STATIC
    src/data_service.cpp
    src/register.cpp
)
add_library(openloader::data_service ALIAS ol_data_service)
target_include_directories(ol_data_service PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_data_service PUBLIC ol_seam_headers)
if(MSVC)
    target_compile_options(ol_data_service PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_data_service PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
target_compile_features(ol_data_service PUBLIC cxx_std_20)

if(BUILD_TESTING)
    add_executable(ol_contract_data_items
        "${PROJECT_SOURCE_DIR}/tests/contract/data_items/data_items_contract_test.cpp")
    target_link_libraries(ol_contract_data_items PRIVATE ol_data_service)
    if(MSVC)
        target_compile_options(ol_contract_data_items PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(ol_contract_data_items PRIVATE -Wall -Wextra -Wshadow -Werror)
    endif()
    add_test(NAME contract.data_items COMMAND ol_contract_data_items)
endif()
