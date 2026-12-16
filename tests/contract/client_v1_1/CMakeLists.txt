# SPDX-License-Identifier: MIT
# Client v1.1 header checks (S2A). Every new header compiles on its own and all of
# them compile together with every Open API v1 header, net.h and every host backend
# header, as C11 and as C++20, with -Wall -Wextra -Wshadow -Werror -pedantic (MSVC: /W4 /WX).

set(ol_client_v1_1_headers
  client/ui_ext.h
  client/stash_ui.h
  client/strings_ui.h
  client/chat.h
  client/render_audio.h
  client/controller.h
  client/world_view.h
  client/client.h
  net.h
  session_policy.h
  dev_session.h
  host/backend/ui_ext.h
  host/backend/stash_ui.h
  host/backend/strings_ui.h
  host/backend/chat.h
  host/backend/render_audio.h
  host/backend/controller.h
  host/backend/world_view.h
)

# One translation unit per header: each header must stand alone.
set(each_c_sources "")
set(each_cxx_sources "")
set(each_index 0)
foreach(header IN LISTS ol_client_v1_1_headers)
  math(EXPR each_index "${each_index} + 1")
  set(content "/* generated: ${header} on its own */\n#include <openloader/${header}>\nint ol_client_v1_1_each_${each_index}(void);\nint ol_client_v1_1_each_${each_index}(void) { return 0; }\n")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/each_${each_index}.c" "${content}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/each_${each_index}.cpp" "${content}")
  list(APPEND each_c_sources "${CMAKE_CURRENT_BINARY_DIR}/each_${each_index}.c")
  list(APPEND each_cxx_sources "${CMAKE_CURRENT_BINARY_DIR}/each_${each_index}.cpp")
endforeach()

add_executable(ol_contract_client_v1_1_each_c each_main.c ${each_c_sources})
add_executable(ol_contract_client_v1_1_each_cxx each_main.cpp ${each_cxx_sources})
add_executable(ol_contract_client_v1_1_coexist_c coexist.c)
add_executable(ol_contract_client_v1_1_coexist_cxx coexist.cpp)
target_include_directories(ol_contract_client_v1_1_coexist_cxx PRIVATE "${PROJECT_SOURCE_DIR}/core/include")

foreach(target IN ITEMS ol_contract_client_v1_1_each_c ol_contract_client_v1_1_coexist_c)
  target_link_libraries(${target} PRIVATE ol_sdk_headers)
  set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
endforeach()
foreach(target IN ITEMS ol_contract_client_v1_1_each_cxx ol_contract_client_v1_1_coexist_cxx)
  target_link_libraries(${target} PRIVATE ol_sdk_headers)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endforeach()

foreach(target IN ITEMS ol_contract_client_v1_1_each_c ol_contract_client_v1_1_each_cxx
    ol_contract_client_v1_1_coexist_c ol_contract_client_v1_1_coexist_cxx)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
  endif()
  add_test(NAME contract.client_v1_1.${target} COMMAND ${target})
  set_tests_properties(contract.client_v1_1.${target} PROPERTIES LABELS "CONTRACT" TIMEOUT 30)
endforeach()
