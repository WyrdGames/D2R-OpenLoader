cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_frontend STATIC
  frontend.cpp
)

target_include_directories(ol_cr_frontend PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ol_cr_frontend PUBLIC ol_cr_seam PRIVATE ol_cr_tables)

target_compile_features(ol_cr_frontend PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_frontend PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_frontend PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
