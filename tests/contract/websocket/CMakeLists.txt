# SPDX-License-Identifier: MIT
# Contract suite: websocket (W2-L3, client v1.1 chat.h). One CTest test per case when the
# shared tests/contract helpers (ol_contract_strict, ol_contract_cases) are in scope;
# otherwise one test for the whole suite. The fakegame chat site is the test host.
find_package(Threads REQUIRED)
get_filename_component(_ol_w2l3_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(NOT TARGET ol_websocket_service)
  add_subdirectory("${_ol_w2l3_root}/services/websocket" "${CMAKE_CURRENT_BINARY_DIR}/ol_websocket_service")
endif()

add_executable(ol_contract_websocket
  websocket_contract_test.cpp
  "${_ol_w2l3_root}/tests/fakegame/sites/chat/chat_site.cpp")
target_include_directories(ol_contract_websocket PRIVATE "${_ol_w2l3_root}/tests/fakegame/sites/chat")
target_link_libraries(ol_contract_websocket PRIVATE ol_websocket_service Threads::Threads)

if(COMMAND ol_contract_strict)
  ol_contract_strict(ol_contract_websocket)
else()
  target_compile_features(ol_contract_websocket PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(ol_contract_websocket PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(ol_contract_websocket PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endif()

if(COMMAND ol_contract_cases)
  ol_contract_cases(ol_contract_websocket contract.websocket "${CMAKE_CURRENT_SOURCE_DIR}/websocket_contract_test.cpp")
else()
  add_test(NAME contract.websocket COMMAND ol_contract_websocket)
  set_tests_properties(contract.websocket PROPERTIES LABELS "CONTRACT" TIMEOUT 120)
endif()
