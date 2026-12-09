cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_kernel32_tests
  test_kernel32.cpp
)

target_link_libraries(ol_cr_kernel32_tests PRIVATE ol_cr_kernel32)

target_include_directories(ol_cr_kernel32_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_kernel32_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_kernel32_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_kernel32_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_kernel32_tests COMMAND ol_cr_kernel32_tests)
