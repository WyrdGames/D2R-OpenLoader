# SPDX-License-Identifier: LGPL-3.0-or-later
# openloader-menu: the offline title menu (Offline Play, Direct TCP/IP to d2rgs, Settings & Plugins, Exit).
# ol_menu_runtime is host-neutral and builds everywhere; tests/contract/menu holds its contract suite.

add_library(ol_menu_runtime STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src/endpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/menu_controller.cpp")
add_library(openloader::menu_runtime ALIAS ol_menu_runtime)
target_include_directories(ol_menu_runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(ol_menu_runtime PUBLIC ol_sdk_headers)
target_compile_features(ol_menu_runtime PUBLIC cxx_std_20)
set_target_properties(ol_menu_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(openloader-menu MODULE "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin.cpp")
target_link_libraries(openloader-menu PRIVATE ol_menu_runtime)
set_target_properties(openloader-menu PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
add_custom_command(TARGET openloader-menu POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/data/direct_join.json"
          "$<TARGET_FILE_DIR:openloader-menu>/openloader-menu/direct_join.json")

foreach(target IN ITEMS ol_menu_runtime openloader-menu)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endforeach()
