# SPDX-License-Identifier: LGPL-3.0-or-later
# UI-ext service (client v1.1, OL_SERVICE_UI_EXT 1000): ol_ui_ext_api over the
# host's ol_ui_ext_backend. Host-neutral; its contract suite
# (tests/contract/ui_ext) is defined here, next to the service, like units.

add_library(ol_ui_ext STATIC
  src/ui_ext_service.cpp
  src/settings_value.cpp)
add_library(openloader::ui_ext ALIAS ol_ui_ext)
# The repository root, from this directory (works with any enclosing project).
cmake_path(SET _ol_root NORMALIZE "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
target_include_directories(ol_ui_ext PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${_ol_root}/core/api/include")
target_link_libraries(ol_ui_ext PUBLIC ol_sdk_headers)
target_compile_features(ol_ui_ext PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_ui_ext PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_ui_ext PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

if(BUILD_TESTING)
  set(_ui_ext_suite "${_ol_root}/tests/contract/ui_ext/ui_ext_contract_test.cpp")
  add_executable(ol_contract_ui_ext "${_ui_ext_suite}"
    "${_ol_root}/tests/fakegame/sites/stash_ui/ui_ext_site.cpp")
  target_link_libraries(ol_contract_ui_ext PRIVATE ol_ui_ext)
  if(MSVC)
    target_compile_options(ol_contract_ui_ext PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(ol_contract_ui_ext PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
  # One CTest test per `{"name", test_fn}` case of the suite.
  file(STRINGS "${_ui_ext_suite}" _cases REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  foreach(_line IN LISTS _cases)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" _case "${_line}")
    add_test(NAME contract.ui_ext.${_case} COMMAND ol_contract_ui_ext ${_case})
    set_tests_properties(contract.ui_ext.${_case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
  endforeach()
endif()
