cmake_minimum_required(VERSION 3.25)

# The host-side providers: the combat group's core.combat table and the [d2rcore.*] mod settings.
add_library(ol_cr_combat_host STATIC
  src/combat_host.cpp
  src/settings_host.cpp
  src/fault_core.cpp
  "${PROJECT_SOURCE_DIR}/core/host/src/config.cpp"
)

if(WIN32)
  target_sources(ol_cr_combat_host PRIVATE src/guarded_call_win.cpp)
else()
  target_sources(ol_cr_combat_host PRIVATE src/guarded_call_posix.cpp)
endif()

target_link_libraries(ol_cr_combat_host PUBLIC ol_cr_seam PRIVATE tomlplusplus_headers)

target_include_directories(ol_cr_combat_host
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/combat"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/items"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/noname"
    "${PROJECT_SOURCE_DIR}/core/host/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_features(ol_cr_combat_host PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_combat_host PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_combat_host PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()
