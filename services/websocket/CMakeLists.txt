# SPDX-License-Identifier: LGPL-3.0-or-later
# OL_SERVICE_WEBSOCKET (1301) [NW-04]: managed WebSocket connections under the DC-1 endpoint rule.
# Host-neutral: no sockets or TLS here; bytes move through the host's transport (ol_chat_backend ws* slots).
add_library(ol_websocket_service STATIC
    src/endpoint_policy.cpp
    src/websocket_service.cpp
    src/ws_codec.cpp)
add_library(openloader::websocket ALIAS ol_websocket_service)
target_include_directories(ol_websocket_service PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")
target_compile_features(ol_websocket_service PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_websocket_service PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_websocket_service PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
