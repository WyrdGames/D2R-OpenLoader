cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_frontend_tests
  test_frontend.cpp
)

target_link_libraries(ol_cr_frontend_tests PRIVATE ol_cr_frontend ol_cr_ui ol_cr_tables)

target_include_directories(ol_cr_frontend_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui"
)

target_compile_features(ol_cr_frontend_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_frontend_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_frontend_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_frontend_tests COMMAND ol_cr_frontend_tests)
