# SPDX-License-Identifier: MIT
# The X6 Gameplay conformance suite against server_ref [LH-19], the d2rgs
# emitter tests, and the emitter <-> receiver round trips against
# services/net (JoinSession) and services/replication.

if(NOT TARGET ol_server_ref)
  return()
endif()

# One CTest test per case: lines of the form {"name", test_...} in a source.
function(ol_gameplay_cases target prefix source)
  file(STRINGS "${source}" lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  set(count 0)
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" case "${line}")
    add_test(NAME ${prefix}.${case} COMMAND ${target} ${case})
    set_tests_properties(${prefix}.${case} PROPERTIES LABELS "CONFORMANCE;GAMEPLAY" TIMEOUT 60)
    math(EXPR count "${count} + 1")
  endforeach()
  if(count EQUAL 0)
    message(FATAL_ERROR "ol_gameplay_cases: no test cases found in ${source}")
  endif()
endfunction()

function(ol_gameplay_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE ol_server_ref)
  target_compile_features(${name} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${name} PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endfunction()

ol_gameplay_test(ol_gameplay_core_semantics_tests core_semantics_test.cpp)
ol_gameplay_cases(ol_gameplay_core_semantics_tests gameplay.core "${CMAKE_CURRENT_SOURCE_DIR}/core_semantics_test.cpp")

ol_gameplay_test(ol_gameplay_areas_tests areas_test.cpp)
ol_gameplay_cases(ol_gameplay_areas_tests gameplay.areas "${CMAKE_CURRENT_SOURCE_DIR}/areas_test.cpp")

ol_gameplay_test(ol_gameplay_d2rgs_wire_tests d2rgs_wire_test.cpp)
ol_gameplay_cases(ol_gameplay_d2rgs_wire_tests gameplay.d2rgs "${CMAKE_CURRENT_SOURCE_DIR}/d2rgs_wire_test.cpp")

if(TARGET ol_net_wire AND TARGET ol_replication)
  ol_gameplay_test(ol_gameplay_roundtrip_tests roundtrip_test.cpp)
  target_link_libraries(ol_gameplay_roundtrip_tests PRIVATE ol_net_wire ol_replication)
  ol_gameplay_cases(ol_gameplay_roundtrip_tests gameplay.roundtrip "${CMAKE_CURRENT_SOURCE_DIR}/roundtrip_test.cpp")
endif()

# ---- the samples and their runner -------------------------------------------------
# On a Windows build with samples, samples/CMakeLists.txt adds samples/gameplay
# itself (later); everywhere else this suite builds both samples it runs.
include("${PROJECT_SOURCE_DIR}/sdk/cmake/openloader_add_plugin.cmake")
if(NOT TARGET OpenLoader::Headers)
  add_library(OpenLoader::Headers INTERFACE IMPORTED)
  set_target_properties(OpenLoader::Headers PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/sdk/include")
endif()
if(NOT TARGET sample_client_hud)
  add_subdirectory("${PROJECT_SOURCE_DIR}/samples/client" "${CMAKE_CURRENT_BINARY_DIR}/samples_client")
endif()
if(NOT TARGET sample_gameplay AND NOT (OPENLOADER_WINDOWS_TARGETS AND OPENLOADER_BUILD_SAMPLES))
  add_subdirectory("${PROJECT_SOURCE_DIR}/samples/gameplay" "${CMAKE_CURRENT_BINARY_DIR}/samples_gameplay")
endif()

if(UNIX)
  add_subdirectory("${PROJECT_SOURCE_DIR}/tests/contract/runner_server_ref"
                   "${CMAKE_CURRENT_BINARY_DIR}/runner_server_ref")
endif()
