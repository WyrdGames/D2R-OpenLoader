enable_language(ASM_MASM)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# The fakegame's core hook sites as a standalone image with fixed machine code.
add_library(ol_core_sites SHARED "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/core/core_sites.asm")
set_target_properties(ol_core_sites PROPERTIES LINKER_LANGUAGE CXX OUTPUT_NAME "ol_core_sites")
if(MSVC)
  target_link_options(ol_core_sites PRIVATE /NOENTRY /NODEFAULTLIB /DYNAMICBASE /INCREMENTAL:NO /Brepro
    /EXPORT:site_core_add /EXPORT:site_core_call /EXPORT:site_core_slot,DATA)
endif()

add_executable(ol_contract_core_tests core_contract_tests.cpp)
target_link_libraries(ol_contract_core_tests PRIVATE ol_runtime_core)
target_compile_definitions(ol_contract_core_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(ol_contract_core_tests PRIVATE /W4 /EHsc /permissive- /utf-8)
endif()

foreach(test_name IN ITEMS manifest_masked manifest_fail_closed manifest_directory image_identity thread_queues
    chain_order chain_exclusive chain_slots chain_concurrency unload_in_call compose_and_tables)
  add_test(NAME contract.core.${test_name} COMMAND ol_contract_core_tests ${test_name})
  set_tests_properties(contract.core.${test_name} PROPERTIES LABELS "CONTRACT")
endforeach()

add_test(NAME contract.core.sites_image COMMAND ol_contract_core_tests sites_image
  "$<TARGET_FILE:ol_core_sites>" "${PROJECT_SOURCE_DIR}/manifests/fakegame/core.toml")
add_test(NAME contract.core.manifest_in_sync
  COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/core/gen_core_manifest.py"
    "$<TARGET_FILE:ol_core_sites>" "${PROJECT_SOURCE_DIR}/manifests/fakegame/core.toml" --check)
set_tests_properties(contract.core.sites_image contract.core.manifest_in_sync PROPERTIES LABELS "CONTRACT")
