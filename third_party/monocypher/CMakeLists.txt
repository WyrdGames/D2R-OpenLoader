# SPDX-License-Identifier: MIT
# Monocypher 4.0.2 (CC0-1.0 OR BSD-2-Clause), vendored with small local patches
# (README.md: two unused functions removed, four comments reworded), with the optional
# Ed25519 (SHA-512) functions. Only crypto_ed25519_check is used: pure Ed25519.
add_library(ol_monocypher STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src/monocypher.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
add_library(openloader::monocypher ALIAS ol_monocypher)
target_include_directories(ol_monocypher SYSTEM PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/optional")
set_target_properties(ol_monocypher PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(ol_monocypher PRIVATE /W0 /utf-8)
else()
  target_compile_options(ol_monocypher PRIVATE -w)
endif()
