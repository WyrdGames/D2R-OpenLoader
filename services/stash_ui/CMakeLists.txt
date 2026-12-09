# SPDX-License-Identifier: LGPL-3.0-or-later
# Stash UI service (client v1.1, OL_SERVICE_STASH_UI 1100): ol_stash_ui_api over
# the host's ol_stash_ui_backend. Host-neutral; its contract suite
# (tests/contract/stash_ui) is defined here, next to the service, like units.

add_library(ol_stash_ui STATIC src/stash_ui_service.cpp)
add_library(openloader::stash_ui ALIAS ol_stash_ui)
target_include_directories(ol_stash_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_stash_ui PUBLIC ol_sdk_headers)
target_compile_features(ol_stash_ui PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_stash_ui PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_stash_ui PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

if(BUILD_TESTING)
  # The repository root, from this directory (works with any enclosing project).
  cmake_path(SET _ol_root NORMALIZE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  set(_stash_ui_suite "${_ol_root}/tests/contract/stash_ui/stash_ui_contract_test.cpp")
  add_executable(ol_contract_stash_ui "${_stash_ui_suite}"
    "${_ol_root}/tests/fakegame/sites/stash_ui/stash_ui_site.cpp")
  target_link_libraries(ol_contract_stash_ui PRIVATE ol_stash_ui)
  if(MSVC)
    target_compile_options(ol_contract_stash_ui PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_contract_stash_ui PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(ol_contract_stash_ui PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
  # One CTest test per `{"name", test_fn}` case of the suite.
  file(STRINGS "${_stash_ui_suite}" _cases REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  foreach(_line IN LISTS _cases)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" _case "${_line}")
    add_test(NAME contract.stash_ui.${_case} COMMAND ol_contract_stash_ui ${_case})
    set_tests_properties(contract.stash_ui.${_case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
  endforeach()
endif()
