cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_items STATIC
  items.cpp
)

target_link_libraries(ol_cr_items PUBLIC ol_cr_seam)

target_include_directories(ol_cr_items PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_items PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_items PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_items PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

if(OPENLOADER_BUILD_TESTS)
  add_subdirectory(
    "${CMAKE_SOURCE_DIR}/compat/d2rcore/tests/items"
    "${CMAKE_CURRENT_BINARY_DIR}/tests_items"
  )
endif()
