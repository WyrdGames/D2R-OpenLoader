cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_seam_tests
  test_cr_seam.cpp
)

target_link_libraries(ol_cr_seam_tests PRIVATE ol_cr_seam)

target_include_directories(ol_cr_seam_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_seam_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_seam_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_seam_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_seam_tests COMMAND ol_cr_seam_tests)
set_tests_properties(ol_cr_seam_tests PROPERTIES LABELS "CR")

# One suite per export group, then the composition test over all of them.
foreach(group IN LISTS OL_CR_GROUPS)
  add_subdirectory("${group}")
endforeach()

add_subdirectory(combat_host)
add_subdirectory(fallback)
add_subdirectory(compose)
add_subdirectory(unit_inline)
add_subdirectory(record)
