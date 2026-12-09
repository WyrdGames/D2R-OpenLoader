# SPDX-License-Identifier: MIT
# openloader-lua (W2-L7): Lua 5.4 for OpenLoader. No hooks: it uses only the Open API
# v1/v1.1 tables (core, net, overlay). docs/design/lua-ui-push.md.
#
#  ol_lua_runtime  portable library: the Lua VM host (heap cap, instruction budget),
#                  the read-only UI sandbox for server-pushed modules, the push
#                  manager (its own Ed25519 check of the policy, sections 3.6/3.7)
#                  and the local script host (policy gate, hot reload with rollback,
#                  the `ol` bindings that mirror the OOP SDK).
#  openloader-lua  the plugin module (src/plugin.cpp).
#
# The contract tests live in tests/contract/lua/ and build on every platform.
if(TARGET ol_lua_runtime)
  return()
endif()

add_library(ol_lua_runtime STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src/lua_vm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/ui_sandbox.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/push_manager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/script_host.cpp")
add_library(openloader::lua_runtime ALIAS ol_lua_runtime)
target_include_directories(ol_lua_runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(ol_lua_runtime PUBLIC ol_lua ol_net_wire ol_sdk_headers)
target_compile_features(ol_lua_runtime PUBLIC cxx_std_20)
set_target_properties(ol_lua_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(openloader-lua MODULE "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin.cpp")
target_link_libraries(openloader-lua PRIVATE ol_lua_runtime)
set_target_properties(openloader-lua PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)

foreach(target IN ITEMS ol_lua_runtime openloader-lua)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endforeach()
