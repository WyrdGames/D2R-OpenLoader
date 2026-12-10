cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_handoff STATIC
  handoff.cpp
)

target_include_directories(ol_cr_handoff PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_include_directories(ol_cr_handoff PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../mapper/include"
)

target_link_libraries(ol_cr_handoff PUBLIC ol_cr_seam)

target_compile_features(ol_cr_handoff PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_handoff PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_handoff PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
  target_link_libraries(ol_cr_handoff PRIVATE ${CMAKE_DL_LIBS})
endif()
