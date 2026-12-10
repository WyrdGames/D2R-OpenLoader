cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_pluginsdk STATIC
  pluginsdk.cpp
)

target_include_directories(ol_cr_pluginsdk PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ol_cr_pluginsdk PUBLIC ol_cr_seam)

target_include_directories(ol_cr_pluginsdk PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../combat"
  "${CMAKE_SOURCE_DIR}/third_party/d2rl_pluginsdk/include"
)

target_compile_features(ol_cr_pluginsdk PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_pluginsdk PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_pluginsdk PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
