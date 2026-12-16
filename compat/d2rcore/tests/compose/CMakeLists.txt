cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_compose_tests
  test_compose.cpp
)

target_link_libraries(ol_cr_compose_tests PRIVATE ol_compat_core ol_cr_combat_host)

target_include_directories(ol_cr_compose_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/kernel32"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/noname"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/pluginsdk"
  "${CMAKE_SOURCE_DIR}/third_party/d2rl_pluginsdk/include"
)

target_compile_features(ol_cr_compose_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_compose_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_compose_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME test_compose COMMAND ol_cr_compose_tests)
set_tests_properties(test_compose PROPERTIES LABELS "CR")
