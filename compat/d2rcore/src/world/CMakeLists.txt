cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_world STATIC
  world.cpp
)

target_link_libraries(ol_cr_world PUBLIC ol_cr_seam ol_cr_stash)

target_include_directories(ol_cr_world PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_world PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_world PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_world PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
