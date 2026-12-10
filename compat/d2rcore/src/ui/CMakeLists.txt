cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_ui STATIC
  ui_exports.cpp
)

target_include_directories(ol_cr_ui PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ol_cr_ui PUBLIC ol_cr_seam ol_cr_frontend ol_cr_noname)

target_compile_features(ol_cr_ui PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_ui PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_ui PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()
