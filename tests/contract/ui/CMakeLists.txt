# UI/overlay/input/frame-listener contract tests.
add_executable(ui_contract_test
    ui_contract_test.cpp
    ${CMAKE_SOURCE_DIR}/services/frontend/v1/src/ui_service.cpp
    ${CMAKE_SOURCE_DIR}/services/frontend/v1/src/overlay_service.cpp
    ${CMAKE_SOURCE_DIR}/services/frontend/v1/src/input_service.cpp
    ${CMAKE_SOURCE_DIR}/services/frontend/v1/src/frame_listener.cpp)
target_include_directories(ui_contract_test PRIVATE
    ${CMAKE_SOURCE_DIR}/sdk/include
    ${CMAKE_SOURCE_DIR}/core/api/include
    ${CMAKE_SOURCE_DIR}/services/frontend/v1/include)
target_compile_features(ui_contract_test PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(ui_contract_test PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ui_contract_test PRIVATE -Wall -Wextra -Wshadow -Werror)
    target_link_options(ui_contract_test PRIVATE -fsanitize=address,undefined)
    target_compile_options(ui_contract_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME ui_contract COMMAND ui_contract_test)
