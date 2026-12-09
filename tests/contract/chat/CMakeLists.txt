# SPDX-License-Identifier: MIT
# Contract suite: chat (W2-L3, client v1.1 chat.h), one CTest test per case; the fakegame chat site is the host.

add_executable(ol_contract_chat
  chat_contract_test.cpp
  "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/chat/chat_site.cpp")
target_include_directories(ol_contract_chat PRIVATE "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/chat")
target_link_libraries(ol_contract_chat PRIVATE ol_chat_service Threads::Threads)
ol_contract_strict(ol_contract_chat)
ol_contract_cases(ol_contract_chat contract.chat "${CMAKE_CURRENT_SOURCE_DIR}/chat_contract_test.cpp")
