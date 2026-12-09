cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_seam)
  project(ol_cr_network_standalone LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../..
                   ${CMAKE_CURRENT_BINARY_DIR}/_seam EXCLUDE_FROM_ALL)
endif()

add_library(ol_cr_network STATIC
  network.cpp
)

target_link_libraries(ol_cr_network PUBLIC ol_cr_seam)

target_include_directories(ol_cr_network PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_network PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_network PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_network PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
