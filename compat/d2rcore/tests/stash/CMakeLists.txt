cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_seam)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.."
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_seam_root")
endif()

if(NOT TARGET ol_cr_stash)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/stash"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_stash")
endif()

add_executable(ol_cr_stash_tests
  test_stash.cpp
)

target_link_libraries(ol_cr_stash_tests PRIVATE ol_cr_stash ol_cr_seam)

target_include_directories(ol_cr_stash_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_stash_tests PRIVATE cxx_std_20)

target_compile_definitions(ol_cr_stash_tests PRIVATE
  OL_STASH_PLACEHOLDER_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../../../data/stash/openloader_stash_tab_body.json"
)

if(MSVC)
  target_compile_options(ol_cr_stash_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_stash_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_stash_tests COMMAND ol_cr_stash_tests)
set_tests_properties(ol_cr_stash_tests PROPERTIES LABELS "CR")
