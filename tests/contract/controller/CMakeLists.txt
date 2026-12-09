# Contract tests for the client v1.1 controller service (W2-L5): IN-01..IN-10, UI-05.
#
# Added by services/controller when the full tree builds it, or configured on
# its own on any platform:
#   cmake -S tests/contract/controller -B <build>
cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(OpenLoaderControllerContract LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  include(CTest)
endif()

set(OL_CONTROLLER_TESTS_INCLUDED ON)
get_filename_component(OL_CONTROLLER_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
if(NOT TARGET ol_controller)
  add_subdirectory("${OL_CONTROLLER_ROOT}/services/controller" "${CMAKE_CURRENT_BINARY_DIR}/ol_controller")
endif()

find_package(Threads REQUIRED)

set(OL_CONTROLLER_TEST_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/controller_contract_test.cpp")
add_executable(ol_contract_controller
  "${OL_CONTROLLER_TEST_SOURCE}"
  # The fakegame site's host half is the backend under test.
  "${OL_CONTROLLER_ROOT}/tests/fakegame/sites/controller/controller_site.cpp")
target_include_directories(ol_contract_controller PRIVATE "${OL_CONTROLLER_ROOT}/sdk/include")
target_link_libraries(ol_contract_controller PRIVATE ol_controller Threads::Threads)
target_compile_features(ol_contract_controller PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(ol_contract_controller PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_contract_controller PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

# One CTest test per case of the {"name", test_fn} table.
file(STRINGS "${OL_CONTROLLER_TEST_SOURCE}" ol_controller_case_lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
set(ol_controller_case_count 0)
foreach(line IN LISTS ol_controller_case_lines)
  string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" case "${line}")
  add_test(NAME contract.controller.${case} COMMAND ol_contract_controller ${case})
  set_tests_properties(contract.controller.${case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
  math(EXPR ol_controller_case_count "${ol_controller_case_count} + 1")
endforeach()
if(ol_controller_case_count EQUAL 0)
  message(FATAL_ERROR "controller contract: no test cases found")
endif()

find_package(Python3 3.11 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME contract.controller.manifest
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/check_manifest.py"
      "${OL_CONTROLLER_ROOT}/manifests/fakegame/controller.toml"
      "${OL_CONTROLLER_ROOT}/tests/fakegame/sites/controller/sites.list")
  set_tests_properties(contract.controller.manifest PROPERTIES LABELS "CONTRACT" TIMEOUT 30)
endif()
