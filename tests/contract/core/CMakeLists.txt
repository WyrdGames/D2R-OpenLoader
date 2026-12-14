# On Windows core/patching adds this directory; elsewhere tests/contract/CMakeLists.txt does,
# and only the host-neutral hooks API suite below is built.
if(OPENLOADER_WINDOWS_TARGETS)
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

  foreach(test_name IN ITEMS manifest_masked manifest_fail_closed manifest_directory manifest_buffers image_identity thread_queues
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
endif()

# The hooks.h / research.h Open API layer (hooks_api.cpp) against mock services.
# Host-neutral: on Windows it links the Runtime lane, elsewhere it compiles hooks_api.cpp alone.
if(TARGET ol_runtime_core)
  add_executable(ol_contract_core_hooks_api_tests hooks_api_tests.cpp)
  target_link_libraries(ol_contract_core_hooks_api_tests PRIVATE ol_runtime_core)
else()
  add_executable(ol_contract_core_hooks_api_tests hooks_api_tests.cpp "${PROJECT_SOURCE_DIR}/core/runtime/hooks_api.cpp")
  target_include_directories(ol_contract_core_hooks_api_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/runtime")
  target_link_libraries(ol_contract_core_hooks_api_tests PRIVATE ol_seam_headers)
  find_package(Threads REQUIRED)
  target_link_libraries(ol_contract_core_hooks_api_tests PRIVATE Threads::Threads)
endif()
target_compile_definitions(ol_contract_core_hooks_api_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(ol_contract_core_hooks_api_tests PRIVATE /W4 /EHsc /permissive- /utf-8)
else()
  target_compile_options(ol_contract_core_hooks_api_tests PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

foreach(test_name IN ITEMS install_basic install_dnw_denied install_attach_time_flag install_unknown_site
    install_invalid_desc install_unknown_module remove_basic remove_stale get_site_basic get_site_flags
    get_site_not_found enum_sites_basic enum_sites_capacity query_chain_basic query_chain_empty
    get_in_flight_basic get_in_flight_stale wait_idle_immediate enum_modules_basic get_module_hosted
    get_module_not_found enum_replaced_basic enum_do_not_write_basic check_site_ok check_site_denied
    get_module_range resolve_site resolve_site_not_found check_writable_ok check_writable_denied
    check_writable_oob read_memory write_memory write_memory_dnw revert_write install_raw_hook
    install_raw_hook_dnw install_raw_hook_oob table_layout long_chain link_ownership small_struct_size
    out_struct_validation memory_bounds raw_hook_span all)
  add_test(NAME contract.core.hooks_api.${test_name} COMMAND ol_contract_core_hooks_api_tests ${test_name})
  set_tests_properties(contract.core.hooks_api.${test_name} PROPERTIES LABELS "CONTRACT")
endforeach()
