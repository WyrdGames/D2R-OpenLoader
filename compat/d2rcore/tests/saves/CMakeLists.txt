cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_saves_tests
  test_saves.cpp
)

if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_saves_tests PRIVATE call_1208.asm call_1210.asm)
endif()

target_link_libraries(ol_cr_saves_tests PRIVATE ol_cr_saves ol_cr_other ol_cr_seam)

target_include_directories(ol_cr_saves_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/saves"
)

target_compile_features(ol_cr_saves_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_saves_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX>")
else()
  target_compile_options(ol_cr_saves_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_saves_tests COMMAND ol_cr_saves_tests)

add_executable(ol_cr_saves_roundtrip_tests test_roundtrip.cpp)

if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_saves_roundtrip_tests PRIVATE call_1208.asm)
endif()

target_link_libraries(ol_cr_saves_roundtrip_tests PRIVATE ol_cr_saves ol_cr_widestats ol_cr_combat_host ol_cr_seam)

target_include_directories(ol_cr_saves_roundtrip_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/saves"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../src/widestats"
)

target_compile_features(ol_cr_saves_roundtrip_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_saves_roundtrip_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX>")
else()
  target_compile_options(ol_cr_saves_roundtrip_tests PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

add_test(NAME ol_cr_saves_roundtrip_tests COMMAND ol_cr_saves_roundtrip_tests)
set_tests_properties(ol_cr_saves_roundtrip_tests PROPERTIES LABELS "CR")
