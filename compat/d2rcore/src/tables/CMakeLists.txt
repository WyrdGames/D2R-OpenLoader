cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_tables STATIC
  tables_core.cpp
  tables_exports.cpp
  tables_strings.cpp
)

target_include_directories(ol_cr_tables PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core/include"
)

target_link_libraries(ol_cr_tables PUBLIC ol_cr_seam PRIVATE ol_mpq)
target_compile_features(ol_cr_tables PUBLIC cxx_std_20)
if(WIN32)
  target_link_libraries(ol_cr_tables PRIVATE user32)
endif()

if(MSVC)
  target_compile_options(ol_cr_tables PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_tables PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
