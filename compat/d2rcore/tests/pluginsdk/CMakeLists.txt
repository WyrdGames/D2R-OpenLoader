cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_pluginsdk_tests
  test_pluginsdk.cpp
)

target_link_libraries(ol_cr_pluginsdk_tests PRIVATE
  ol_cr_pluginsdk
  ol_cr_seam
)

target_include_directories(ol_cr_pluginsdk_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/combat"
  "${CMAKE_SOURCE_DIR}/third_party/d2rl_pluginsdk/include"
)

target_compile_features(ol_cr_pluginsdk_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_pluginsdk_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_pluginsdk_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_pluginsdk_tests COMMAND ol_cr_pluginsdk_tests)
