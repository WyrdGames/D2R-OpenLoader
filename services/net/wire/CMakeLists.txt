# Open API v1 net wire layer (host-neutral): the D2RL envelope, the 0xd0 handshake
# fragments, D2EM manifests, wire profiles and the join-session state machine
# (services/net/src/olw_*). Built on every platform; the frontend Network and Http
# services in services/net/ stay Windows-only.
add_library(ol_net_wire STATIC "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_net.cpp")
add_library(openloader::net_wire ALIAS ol_net_wire)
target_include_directories(ol_net_wire PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(ol_net_wire PUBLIC ol_seam_headers)
target_compile_features(ol_net_wire PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_net_wire PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_net_wire PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
