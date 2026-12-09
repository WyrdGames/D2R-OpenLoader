cmake_minimum_required(VERSION 3.25)

# Items test — builds both the library and the test executable.
# When included from the parent build, ol_cr_seam and ol_cr_items exist.
# When built standalone (for lane testing), we build them here.

if(NOT TARGET ol_cr_seam)
  # Standalone build
  project(ol_cr_items_standalone LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  include(CTest)

  add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../"
    "${CMAKE_CURRENT_BINARY_DIR}/d2rcore_seam"
  )
endif()

if(NOT TARGET ol_cr_items)
  add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/items"
    "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_items_lib"
  )
endif()

add_executable(ol_cr_items_tests
  test_items.cpp
)

target_link_libraries(ol_cr_items_tests PRIVATE ol_cr_items ol_cr_seam)

target_include_directories(ol_cr_items_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/items"
)

target_compile_features(ol_cr_items_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_items_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_items_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
    -fsanitize=address,undefined -fno-omit-frame-pointer
  )
  target_link_options(ol_cr_items_tests PRIVATE
    -fsanitize=address,undefined
  )
endif()

add_test(NAME ol_cr_items_tests COMMAND ol_cr_items_tests)
