cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_network)
  project(ol_cr_network_tests_standalone LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  include(CTest)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../src/network
                   ${CMAKE_CURRENT_BINARY_DIR}/_network EXCLUDE_FROM_ALL)
endif()

add_executable(ol_cr_network_tests
  test_network.cpp
)

target_link_libraries(ol_cr_network_tests PRIVATE ol_cr_network ol_cr_seam)

target_include_directories(ol_cr_network_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/network"
)

target_compile_features(ol_cr_network_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_network_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_network_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

if(NOT MSVC)
  target_compile_options(ol_cr_network_tests PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer
  )
  target_link_options(ol_cr_network_tests PRIVATE
    -fsanitize=address,undefined
  )
endif()

add_test(NAME ol_cr_network_tests COMMAND ol_cr_network_tests)
