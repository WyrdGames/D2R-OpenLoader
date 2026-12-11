cmake_minimum_required(VERSION 3.25)

if(NOT TARGET ol_cr_seam)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.."
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_seam_root")
endif()

if(NOT TARGET ol_cr_network)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/network"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_network")
endif()

if(NOT TARGET ol_cr_kernel32)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/kernel32"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_kernel32")
endif()

if(NOT TARGET ol_cr_noname)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../src/noname"
                   "${CMAKE_CURRENT_BINARY_DIR}/ol_cr_noname")
endif()

add_executable(ol_cr_noname_tests
  test_noname.cpp
)

if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_noname_tests PRIVATE call_with_rdi.asm call_with_rsi.asm)
  target_sources(ol_cr_noname_tests PRIVATE call_icon_site.asm)
endif()

find_package(Threads REQUIRED)
target_link_libraries(ol_cr_noname_tests PRIVATE ol_cr_noname ol_cr_seam Threads::Threads)

target_include_directories(ol_cr_noname_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_noname_tests PRIVATE cxx_std_20)

if(MSVC)
  # setjmp/longjmp intercepts the fatal path on purpose (warning 4611).
  target_compile_options(ol_cr_noname_tests PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:/W4>" "$<$<COMPILE_LANGUAGE:CXX>:/WX>" "$<$<COMPILE_LANGUAGE:CXX>:/wd4611>")
else()
  target_compile_options(ol_cr_noname_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_noname_tests COMMAND ol_cr_noname_tests)

add_executable(ol_cr_session_tests
  test_session.cpp
)

target_link_libraries(ol_cr_session_tests PRIVATE ol_cr_noname ol_cr_network ol_cr_seam ol_cr_ui)

target_include_directories(ol_cr_session_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui"
)

target_compile_features(ol_cr_session_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_session_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_session_tests PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

add_test(NAME ol_cr_session_tests COMMAND ol_cr_session_tests)

add_executable(ol_cr_q7_tests
  test_q7.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(ol_cr_q7_tests PRIVATE ol_cr_noname ol_cr_seam Threads::Threads)

target_include_directories(ol_cr_q7_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_q7_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_q7_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_q7_tests PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

add_test(NAME ol_cr_q7_tests COMMAND ol_cr_q7_tests)

add_executable(ol_cr_p3_tests
  test_p3.cpp
)

target_link_libraries(ol_cr_p3_tests PRIVATE ol_cr_noname ol_cr_seam Threads::Threads)

target_include_directories(ol_cr_p3_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_p3_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_p3_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_p3_tests PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

add_test(NAME ol_cr_p3_tests COMMAND ol_cr_p3_tests)
