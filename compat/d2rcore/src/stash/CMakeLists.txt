cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_stash STATIC
  stash.cpp
)

target_link_libraries(ol_cr_stash PUBLIC ol_cr_seam)

# stash_state.hpp is the API world, combat and noname use to feed the shared tab state.
target_include_directories(ol_cr_stash PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_stash PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_stash PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_stash PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

