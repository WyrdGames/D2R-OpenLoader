cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_tables_tests
  test_tables.cpp
)

target_link_libraries(ol_cr_tables_tests PRIVATE ol_cr_tables ol_cr_seam)

target_include_directories(ol_cr_tables_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/tables"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_tables_tests PRIVATE cxx_std_20)

if(MSVC)
  # setjmp/longjmp intercepts the fatal path on purpose (warning 4611).
  target_compile_options(ol_cr_tables_tests PRIVATE /W4 /WX /wd4611)
else()
  target_compile_options(ol_cr_tables_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_tables_tests COMMAND ol_cr_tables_tests)

# Fatal-path vectors longjmp out of the validator, skipping the destructors of
# its local containers by design; LeakSanitizer would report those frames.
set_tests_properties(ol_cr_tables_tests PROPERTIES
  ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0"
)
