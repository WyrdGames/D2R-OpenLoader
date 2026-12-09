cmake_minimum_required(VERSION 3.25)

# Build the handoff library if not already present in the tree.
if(NOT TARGET ol_cr_handoff)
  add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/handoff"
    "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_handoff"
  )
endif()

# Minimal shared library used as a loadable fixture by V-02-2.
add_library(ol_cr_handoff_fixture SHARED
  fixture_plugin.c
)
set_target_properties(ol_cr_handoff_fixture PROPERTIES
  OUTPUT_NAME "fixture_plugin"
  PREFIX ""
)
target_compile_features(ol_cr_handoff_fixture PRIVATE c_std_11)
if(NOT MSVC)
  target_compile_options(ol_cr_handoff_fixture PRIVATE
    -Wall -Wextra -Werror
  )
endif()

# Test executable covering all 17 synthetic test vectors.
add_executable(ol_cr_handoff_tests
  test_handoff.cpp
)

target_link_libraries(ol_cr_handoff_tests PRIVATE
  ol_cr_handoff
  ol_cr_seam
)

target_include_directories(ol_cr_handoff_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_handoff_tests PRIVATE cxx_std_20)

target_compile_definitions(ol_cr_handoff_tests PRIVATE
  "FIXTURE_PLUGIN_PATH=\"$<TARGET_FILE:ol_cr_handoff_fixture>\""
)

if(MSVC)
  target_compile_options(ol_cr_handoff_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_handoff_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_handoff_tests COMMAND ol_cr_handoff_tests)
