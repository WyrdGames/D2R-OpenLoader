cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_fallback_tests
  test_fallback.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(ol_cr_fallback_tests PRIVATE ol_cr_seam Threads::Threads)

target_include_directories(ol_cr_fallback_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_fallback_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_fallback_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_fallback_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME test_fallback COMMAND ol_cr_fallback_tests)
set_tests_properties(test_fallback PROPERTIES LABELS "CR")
