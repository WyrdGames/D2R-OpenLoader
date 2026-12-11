cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_seam)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.."
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_seam_root")
endif()

if(NOT TARGET ol_cr_widestats)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_widestats")
endif()

add_library(ol_cr_widestats_fakes STATIC
  ws_fake_game.cpp
)

target_link_libraries(ol_cr_widestats_fakes PUBLIC ol_cr_widestats ol_cr_seam)

target_include_directories(ol_cr_widestats_fakes PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
)

target_compile_features(ol_cr_widestats_fakes PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_widestats_fakes PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_widestats_fakes PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_executable(ol_cr_widestats_tests
  test_widestats.cpp
)

target_link_libraries(ol_cr_widestats_tests PRIVATE ol_cr_widestats_fakes ol_cr_widestats ol_cr_saves ol_cr_seam)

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
  )
endif()

add_test(NAME ol_cr_widestats_tests COMMAND ol_cr_widestats_tests)

add_executable(ol_cr_widestats_render_tests
  test_render.cpp
)

target_link_libraries(ol_cr_widestats_render_tests PRIVATE ol_cr_widestats ol_cr_saves ol_cr_seam)

target_include_directories(ol_cr_widestats_render_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
)

target_compile_features(ol_cr_widestats_render_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_widestats_render_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_widestats_render_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_widestats_render_tests COMMAND ol_cr_widestats_render_tests)

foreach(op_test aggregate recompute write)
  add_executable(ol_cr_widestats_ops_${op_test}_tests
    test_ops_${op_test}.cpp
  )

  target_link_libraries(ol_cr_widestats_ops_${op_test}_tests PRIVATE ol_cr_widestats_fakes)

  target_compile_features(ol_cr_widestats_ops_${op_test}_tests PRIVATE cxx_std_20)

  if(MSVC)
    target_compile_options(ol_cr_widestats_ops_${op_test}_tests PRIVATE /W4 /WX)
  else()
    target_compile_options(ol_cr_widestats_ops_${op_test}_tests PRIVATE
      -Wall -Wextra -Wshadow -Werror -pedantic
    )
  endif()

  add_test(NAME ol_cr_widestats_ops_${op_test}_tests COMMAND ol_cr_widestats_ops_${op_test}_tests)
endforeach()

add_executable(ol_cr_widestats_row_tests
  test_row_reads.cpp
)

target_link_libraries(ol_cr_widestats_row_tests PRIVATE ol_cr_widestats_fakes)

target_compile_features(ol_cr_widestats_row_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_widestats_row_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_widestats_row_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_widestats_row_tests COMMAND ol_cr_widestats_row_tests)
