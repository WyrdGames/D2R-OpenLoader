cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_noname STATIC
  noname.cpp
)

target_link_libraries(ol_cr_noname PUBLIC ol_cr_seam)

target_include_directories(ol_cr_noname PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_noname PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_noname PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_noname PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
