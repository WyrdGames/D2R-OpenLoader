# SPDX-License-Identifier: LGPL-3.0-or-later
# OL_SERVICE_CHAT (1300) [CH-01..08]: chat filters, tabs and history, item links, slash commands and
# sending, over the host's ol_chat_backend. Host-neutral (no Windows headers).
add_library(ol_chat_service STATIC
    src/chat_service.cpp)
add_library(openloader::chat ALIAS ol_chat_service)
target_include_directories(ol_chat_service PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")
target_compile_features(ol_chat_service PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_chat_service PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_chat_service PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
