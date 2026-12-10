# SPDX-License-Identifier: MIT
# Contract suite of openloader-menu (plugins/openloader-menu), one CTest test per case, on every platform.

add_executable(ol_contract_menu
  "${CMAKE_CURRENT_SOURCE_DIR}/menu_contract_test.cpp"
  "${PROJECT_SOURCE_DIR}/plugins/openloader-menu/src/plugin.cpp")
target_link_libraries(ol_contract_menu PRIVATE ol_menu_runtime ol_sdk_headers)
ol_contract_strict(ol_contract_menu)
ol_contract_cases(ol_contract_menu contract.menu "${CMAKE_CURRENT_SOURCE_DIR}/menu_contract_test.cpp")
