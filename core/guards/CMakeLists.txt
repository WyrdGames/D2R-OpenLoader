# The guard lane: safety guards on named hook points [LH-09..11, SP-03].
add_library(ol_guards_core STATIC
  src/guard_policy.cpp
  src/guard_lane.cpp
)
target_include_directories(ol_guards_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_guards_core PUBLIC ol_seam_headers)
target_compile_definitions(ol_guards_core PRIVATE
  _CRT_SECURE_NO_WARNINGS
  NOMINMAX
)
if(MSVC)
  target_compile_options(ol_guards_core PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
endif()
