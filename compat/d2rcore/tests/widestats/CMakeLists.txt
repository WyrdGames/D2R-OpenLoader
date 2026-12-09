cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_seam)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.."
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_seam_root")
endif()

if(NOT TARGET ol_cr_widestats)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_widestats")
endif()

add_executable(ol_cr_widestats_tests
  test_widestats.cpp
)

target_link_libraries(ol_cr_widestats_tests PRIVATE ol_cr_widestats ol_cr_seam)

target_include_directories(ol_cr_widestats_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
)

target_compile_features(ol_cr_widestats_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_widestats_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_widestats_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
    -Wno-unused-parameter -Wno-unused-but-set-variable -Wno-unused-variable
  )
endif()

if(NOT MSVC)
  target_compile_options(ol_cr_widestats_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(ol_cr_widestats_tests PRIVATE -fsanitize=address,undefined)
endif()

add_test(NAME ol_cr_widestats_tests COMMAND ol_cr_widestats_tests)
