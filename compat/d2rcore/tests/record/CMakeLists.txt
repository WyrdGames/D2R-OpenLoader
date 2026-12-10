cmake_minimum_required(VERSION 3.25)

add_executable(ol_cr_record_tests
  test_record.cpp
)

target_link_libraries(ol_cr_record_tests PRIVATE ol_compat_core)

target_include_directories(ol_cr_record_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

target_compile_features(ol_cr_record_tests PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_record_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_record_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_executable(ol_cr_record_forwarding_tests
  test_record_forwarding.cpp
)
target_link_libraries(ol_cr_record_forwarding_tests PRIVATE ol_compat_core)
target_include_directories(ol_cr_record_forwarding_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_features(ol_cr_record_forwarding_tests PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(ol_cr_record_forwarding_tests PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_record_forwarding_tests PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

add_test(NAME test_record_forwarding COMMAND ol_cr_record_forwarding_tests)
set_tests_properties(test_record_forwarding PROPERTIES LABELS "CR")

add_test(NAME test_record COMMAND ol_cr_record_tests)
set_tests_properties(test_record PROPERTIES LABELS "CR")

add_test(NAME test_record_env COMMAND ol_cr_record_tests env)
set_tests_properties(test_record_env PROPERTIES
  LABELS "CR"
  ENVIRONMENT "OL_COMPAT_RECORD=${CMAKE_CURRENT_BINARY_DIR}/record_env.tsv"
)

add_test(NAME test_record_env_empty COMMAND ol_cr_record_tests env-off)
set_tests_properties(test_record_env_empty PROPERTIES LABELS "CR" ENVIRONMENT "OL_COMPAT_RECORD=")

foreach(value IN ITEMS 0 off FALSE No)
  add_test(NAME test_record_env_off_${value} COMMAND ol_cr_record_tests env-off)
  set_tests_properties(test_record_env_off_${value} PROPERTIES LABELS "CR" ENVIRONMENT "OL_COMPAT_RECORD=${value}")
endforeach()
