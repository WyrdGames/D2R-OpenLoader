cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_other_tests
  test_other.cpp
)

target_link_libraries(ol_cr_other_tests PRIVATE ol_cr_other ol_cr_seam)

target_include_directories(ol_cr_other_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_other_tests PRIVATE cxx_std_20)

if(MSVC)
  # setjmp/longjmp intercepts the fatal path on purpose (warning 4611).
  target_compile_options(ol_cr_other_tests PRIVATE /W4 /WX /wd4611)
else()
  target_compile_options(ol_cr_other_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_other_tests COMMAND ol_cr_other_tests)
