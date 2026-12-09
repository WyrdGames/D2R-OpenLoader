# Units service: ol_world_api and ol_item_actions_api implementation backed
# by the host's ol_units_backend and ol_data_items_backend.

add_library(ol_units STATIC
    src/unit_service.cpp
    src/backend_bridge.cpp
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

if(BUILD_TESTING)
    add_executable(ol_contract_units
        "${PROJECT_SOURCE_DIR}/tests/contract/units/units_contract_test.cpp"
        "${PROJECT_SOURCE_DIR}/tests/contract/units/test_backends.cpp")
    target_link_libraries(ol_contract_units PRIVATE ol_units)
    if(MSVC)
        target_compile_options(ol_contract_units PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(ol_contract_units PRIVATE -Wall -Wextra -Wshadow -Werror)
    endif()
    add_test(NAME contract.units COMMAND ol_contract_units)
endif()
