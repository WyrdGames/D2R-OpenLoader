# SPDX-License-Identifier: MIT
# Contract suites of openloader-lua, the ServerPolicy extension and type 18 UI push
# (W2-L7, docs/design/lua-ui-push.md), one CTest test per case.
#
# The test vectors are read at run time from the design document (OL_LUA_PUSH_DOC),
# so the suites and the document cannot drift apart.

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
                                               "${PROJECT_SOURCE_DIR}/services/net/src")
  target_compile_definitions(${target} PRIVATE
    OL_LUA_PUSH_DOC="${PROJECT_SOURCE_DIR}/docs/design/lua-ui-push.md")
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
  ol_contract_cases(${target} ${prefix} "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
endforeach()
