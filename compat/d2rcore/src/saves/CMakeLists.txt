cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_saves STATIC
  saves_state.cpp
  saves_sidecar.cpp
  saves_bitfmt.cpp
  saves_stats.cpp
  saves_items.cpp
  saves_files.cpp
  saves_stash.cpp
  saves_register.cpp
)

target_link_libraries(ol_cr_saves PUBLIC ol_cr_seam)

target_include_directories(ol_cr_saves PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_saves PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_saves PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_saves PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()
