cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_widestats STATIC
  widestats_core.cpp
  widestats_ops_aggregate.cpp
  widestats_ops_recompute.cpp
  widestats_ops_write.cpp
  widestats_read.cpp
  widestats_write.cpp
  widestats_skills.cpp
  widestats_effects.cpp
  widestats_effect_callbacks.cpp
  widestats_combat.cpp
  widestats_charges.cpp
  widestats_render.cpp
  widestats_wire.cpp
  widestats_register.cpp
)

target_link_libraries(ol_cr_widestats PUBLIC ol_cr_seam)

target_include_directories(ol_cr_widestats PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_widestats PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_widestats PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_widestats PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
