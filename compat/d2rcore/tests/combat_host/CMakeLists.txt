cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_combat_host_tests
  test_combat_host.cpp
)

target_link_libraries(ol_cr_combat_host_tests PRIVATE ol_cr_combat_host ol_cr_combat ol_cr_seam)

target_include_directories(ol_cr_combat_host_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_combat_host_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_combat_host_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_combat_host_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_combat_host_tests COMMAND ol_cr_combat_host_tests)
set_tests_properties(ol_cr_combat_host_tests PROPERTIES LABELS "CR")

add_executable(ol_cr_settings_host_tests
  test_settings_host.cpp
)

target_link_libraries(ol_cr_settings_host_tests PRIVATE ol_cr_combat_host ol_cr_seam)
target_include_directories(ol_cr_settings_host_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_features(ol_cr_settings_host_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_settings_host_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_settings_host_tests PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

add_test(NAME ol_cr_settings_host_tests COMMAND ol_cr_settings_host_tests)
set_tests_properties(ol_cr_settings_host_tests PROPERTIES LABELS "CR")

add_executable(ol_cr_fault_core_tests
  test_fault_core.cpp
)

target_link_libraries(ol_cr_fault_core_tests PRIVATE ol_cr_combat_host ol_cr_seam)

target_include_directories(ol_cr_fault_core_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_fault_core_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_fault_core_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_fault_core_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME ol_cr_fault_core_tests COMMAND ol_cr_fault_core_tests)
set_tests_properties(ol_cr_fault_core_tests PROPERTIES LABELS "CR")
