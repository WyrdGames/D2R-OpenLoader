# SPDX-License-Identifier: LGPL-3.0-or-later
# server_ref: the Linux-native reference host for the X6 Gameplay API [LH-19],
# with the reference d2rgs wire layer (handshake, facts, policy, pushed UI).
# Host-neutral: it builds wherever a C++20 compiler does.

find_package(Threads REQUIRED)

add_library(ol_server_ref STATIC
  src/areas.cpp
  src/core_api.cpp
  src/crypto.cpp
  src/d2rgs.cpp
  src/gameplay.cpp
  src/model.cpp
  src/simulation.cpp
)
add_library(OpenLoader::ServerRef ALIAS ol_server_ref)

target_include_directories(ol_server_ref PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(TARGET ol_sdk_headers)
  target_link_libraries(ol_server_ref PUBLIC ol_sdk_headers)
else()
  target_include_directories(ol_server_ref PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")
endif()
target_link_libraries(ol_server_ref PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
target_compile_features(ol_server_ref PUBLIC cxx_std_20)
set_target_properties(ol_server_ref PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
if(MSVC)
  target_compile_options(ol_server_ref PRIVATE /W4 /permissive- /utf-8)
  target_compile_definitions(ol_server_ref PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(ol_server_ref PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
