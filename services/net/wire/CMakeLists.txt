# Open API v1 net wire layer (host-neutral): the D2RL envelope, the 0xd0 handshake
# fragments, D2EM manifests, wire profiles and the join-session state machine
# (services/net/src/olw_*). Built on every platform; the frontend Network and Http
# services in services/net/ stay Windows-only.
#
# Client v1.1 (W2-L7, docs/design/lua-ui-push.md): the ServerPolicy extension block,
# its Ed25519 signatures and local trust (olw_policy_ext), type 18 reassembly and
# admission (olw_ui_push), and SHA-256 / Ed25519 verification (olw_crypto, through
# the vendored Monocypher). The client only verifies; it holds no secret key.
add_library(ol_net_wire STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_net.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_tcpenv.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_crypto.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_policy_ext.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/olw_ui_push.cpp")
add_library(openloader::net_wire ALIAS ol_net_wire)
target_include_directories(ol_net_wire PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(ol_net_wire PUBLIC ol_seam_headers PRIVATE ol_monocypher tomlplusplus_headers)
target_compile_features(ol_net_wire PUBLIC cxx_std_20)
set_target_properties(ol_net_wire PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(ol_net_wire PRIVATE /W4 /permissive- /utf-8)
  target_compile_definitions(ol_net_wire PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(ol_net_wire PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
