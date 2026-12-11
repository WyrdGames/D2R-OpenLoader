cmake_minimum_required(VERSION 3.25)

# The replay forks a checkpoint per batch and calls the core through the host ABI, so it runs on Linux only.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT TARGET ol_compat_core)
  return()
endif()

add_library(ol_oracle_replay_lib STATIC
  json.cpp
  trace.cpp
  protos.cpp
  replay.cpp
  runner.cpp
  fake_game.cpp
  binding_hook.cpp
  value_bindings.cpp
  table_rows.cpp
  statlist_graph.cpp
)
target_include_directories(ol_oracle_replay_lib PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${PROJECT_SOURCE_DIR}/compat/d2rcore/src/kernel32"
)
target_link_libraries(ol_oracle_replay_lib PUBLIC ol_compat_core)
# binding_hook.cpp stands in for unbound game bindings, and records unbound fields and constants, by wrapping the getters the core links against.
target_link_options(ol_oracle_replay_lib INTERFACE
  "LINKER:--wrap=ol_cr_bindings_get_fn,--wrap=ol_cr_bindings_get_var,--wrap=ol_cr_bindings_get,--wrap=ol_cr_bindings_is_bound,--wrap=ol_cr_bindings_get_field,--wrap=ol_cr_bindings_get_const")

add_executable(ol_oracle_replay main.cpp)
target_link_libraries(ol_oracle_replay PRIVATE ol_oracle_replay_lib)

add_executable(ol_oracle_unit test_oracle_unit.cpp)
target_link_libraries(ol_oracle_unit PRIVATE ol_oracle_replay_lib)

foreach(tgt IN ITEMS ol_oracle_replay_lib ol_oracle_replay ol_oracle_unit)
  target_compile_features(${tgt} PRIVATE cxx_std_20)
  target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic
    $<$<CXX_COMPILER_ID:Clang>:-fno-sanitize=function>)
  # Matches compat/d2rcore: an instrumented core links only into instrumented executables.
  if(OPENLOADER_CR_SANITIZE)
    target_compile_options(${tgt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
  endif()
endforeach()

set(_oracle_synth_out "${CMAKE_CURRENT_BINARY_DIR}/synthetic")
set(_oracle_bind_out "${CMAKE_CURRENT_BINARY_DIR}/synthetic-bindings")
set(_oracle_sig_out "${CMAKE_CURRENT_BINARY_DIR}/synthetic-sigtable")
set(_oracle_fix "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

add_test(NAME oracle_replay_unit COMMAND ol_oracle_unit)
add_test(NAME oracle_replay_synthetic
  COMMAND ol_oracle_replay --trace "${_oracle_fix}/synthetic" --out "${_oracle_synth_out}" --batch 4 --no-sigtable)
set_tests_properties(oracle_replay_synthetic PROPERTIES FIXTURES_SETUP oracle_synthetic)
add_test(NAME oracle_replay_synthetic_sigtable
  COMMAND ol_oracle_replay --trace "${_oracle_fix}/synthetic" --out "${_oracle_sig_out}" --batch 4
    --sigtable "${_oracle_fix}/sigtable.json")
set_tests_properties(oracle_replay_synthetic_sigtable PROPERTIES FIXTURES_SETUP oracle_synthetic_sigtable)
add_test(NAME oracle_replay_synthetic_bindings
  COMMAND ol_oracle_replay --trace "${_oracle_fix}/synthetic" --out "${_oracle_bind_out}" --batch 4 --no-sigtable
    --bindings "${_oracle_fix}/bindings.toml")
set_tests_properties(oracle_replay_synthetic_bindings PROPERTIES FIXTURES_SETUP oracle_synthetic_bindings
  PASS_REGULAR_EXPRESSION "private values: 1 constants and 1 fields bound")
add_test(NAME oracle_replay_real COMMAND ol_oracle_replay --from-env ORACLE_TRACE)
set_tests_properties(oracle_replay_real PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 14400)
set_tests_properties(oracle_replay_unit oracle_replay_synthetic oracle_replay_synthetic_sigtable oracle_replay_synthetic_bindings oracle_replay_real
  PROPERTIES LABELS "ORACLE")

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME oracle_replay_synthetic_expect
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_results.py"
      "${_oracle_synth_out}/results.jsonl" "${_oracle_fix}/synthetic/expected.jsonl"
      --called 133 160 1202 1369 1003 1004 1013 1169 1229 1355 2073 2102 --absent 9001)
  add_test(NAME oracle_replay_synthetic_sigtable_expect
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_results.py"
      "${_oracle_sig_out}/results.jsonl" "${_oracle_fix}/synthetic/expected-sigtable.jsonl"
      --called 133 160 1202 1369 1003 1004 1013 1169 1229 1355 2073 2102 --absent 9001)
  set_tests_properties(oracle_replay_synthetic_sigtable_expect PROPERTIES
    FIXTURES_REQUIRED oracle_synthetic_sigtable LABELS "ORACLE")
  add_test(NAME oracle_replay_synthetic_bindings_check
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_bound.py"
      "${_oracle_bind_out}/results.jsonl" "${_oracle_synth_out}/results.jsonl" game.field.console.lines.data)
  set_tests_properties(oracle_replay_synthetic_bindings_check PROPERTIES
    FIXTURES_REQUIRED "oracle_synthetic;oracle_synthetic_bindings" LABELS "ORACLE")
  add_test(NAME oracle_gap_report_synthetic
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/oracle/gap_report.py"
      "${_oracle_synth_out}/results.jsonl" --top 5)
  set_tests_properties(oracle_replay_synthetic_expect oracle_gap_report_synthetic PROPERTIES
    FIXTURES_REQUIRED oracle_synthetic LABELS "ORACLE")
  add_test(NAME oracle_replay_empty_dir_skips
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.py" 77
      "$<TARGET_FILE:ol_oracle_replay>" --trace "{empty_dir}")
  add_test(NAME oracle_docs_no_real_trace_figures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_docs.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/README.md" "${PROJECT_SOURCE_DIR}/tools/oracle/README.md")
  set_tests_properties(oracle_replay_empty_dir_skips oracle_docs_no_real_trace_figures PROPERTIES LABELS "ORACLE")
  add_test(NAME oracle_gap_report_unit
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/oracle/tests" -p "test_*.py")
  set_tests_properties(oracle_gap_report_unit PROPERTIES LABELS "ORACLE")
endif()
