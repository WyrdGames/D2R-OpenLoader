cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_seam STATIC
  src/d2rcore_seam.cpp
)

target_include_directories(ol_cr_seam PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ol_cr_seam PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_seam PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_seam PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

if(OPENLOADER_BUILD_TESTS)
  add_subdirectory(tests)
endif()
