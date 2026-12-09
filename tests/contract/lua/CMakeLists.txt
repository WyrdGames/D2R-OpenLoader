# SPDX-License-Identifier: MIT
# Contract suites of openloader-lua, the ServerPolicy extension and type 18 UI push
# (W2-L7, docs/design/lua-ui-push.md). Self-contained: it adds the portable Lua
# runtime when the platform list did not (the top level adds plugins/openloader-lua
# on Windows only) and registers one CTest test per case.
#
# The test vectors are read at run time from the design document (OL_LUA_PUSH_DOC),
# so the suites and the document cannot drift apart.

get_filename_component(ol_lua_repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

if(NOT TARGET ol_lua_runtime)
  add_subdirectory("${ol_lua_repo}/plugins/openloader-lua"
                   "${CMAKE_CURRENT_BINARY_DIR}/openloader-lua")
endif()

function(ol_lua_contract_cases target prefix source)
  file(STRINGS "${source}" lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  set(count 0)
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" case "${line}")
    add_test(NAME ${prefix}.${case} COMMAND ${target} ${case})
    set_tests_properties(${prefix}.${case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
    math(EXPR count "${count} + 1")
  endforeach()
  if(count EQUAL 0)
    message(FATAL_ERROR "ol_lua_contract_cases: no test cases found in ${source}")
  endif()
endfunction()

foreach(suite IN ITEMS
    "ol_contract_lua_policy_ext|contract.lua.policy_ext|policy_ext_contract_test.cpp"
    "ol_contract_lua_ui_push|contract.lua.ui_push|ui_push_contract_test.cpp"
    "ol_contract_lua_sandbox|contract.lua.sandbox|sandbox_contract_test.cpp"
    "ol_contract_lua_script_host|contract.lua.script_host|script_host_contract_test.cpp"
    "ol_contract_lua_push_flow|contract.lua.push_flow|push_flow_contract_test.cpp")
  string(REPLACE "|" ";" parts "${suite}")
  list(GET parts 0 target)
  list(GET parts 1 prefix)
  list(GET parts 2 source)
  add_executable(${target} "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
  target_link_libraries(${target} PRIVATE ol_lua_runtime ol_net_wire ol_monocypher ol_sdk_headers)
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                               "${ol_lua_repo}/services/net/src")
  target_compile_definitions(${target} PRIVATE
    OL_LUA_PUSH_DOC="${ol_lua_repo}/docs/design/lua-ui-push.md")
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
  ol_lua_contract_cases(${target} ${prefix} "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
endforeach()
