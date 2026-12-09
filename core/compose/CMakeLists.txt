# core/compose: the composition boundary (compose.h), the composed OpenLoaderCore.dll and the host-neutral seam checks.

# The seam headers: public host headers, internal lane headers, compose.h.
add_library(ol_seam_headers INTERFACE)
target_include_directories(ol_seam_headers INTERFACE
  "${CMAKE_SOURCE_DIR}/sdk/include"
  "${CMAKE_SOURCE_DIR}/core/include"
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
  set(OL_SEAM_STRICT /W4 /WX /permissive- /utf-8 /Brepro $<$<COMPILE_LANGUAGE:CXX>:/EHsc /Zc:__cplusplus>)
else()
  set(OL_SEAM_STRICT -Wall -Wextra -Werror)
endif()

# HDR: each header compiles on its own, warnings as errors.
add_library(ol_seam_hdr OBJECT
  hdr/hdr_c11.c
  hdr/hdr_attach_cxx.cpp
  hdr/hdr_registry.cpp
  hdr/hdr_attach_contract.cpp
  hdr/hdr_thread_queue.cpp
  hdr/hdr_hook_service.cpp
  hdr/hdr_patch_api.cpp
  hdr/hdr_compat_adapter.cpp
  hdr/hdr_plugin_host.cpp
  hdr/hdr_compose.cpp
)
target_link_libraries(ol_seam_hdr PRIVATE ol_seam_headers)
set_target_properties(ol_seam_hdr PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
)
target_compile_options(ol_seam_hdr PRIVATE ${OL_SEAM_STRICT})

if(OPENLOADER_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)

  add_executable(ol_seam_contract_tests seam_tests/seam_contract_tests.cpp)
  target_link_libraries(ol_seam_contract_tests PRIVATE ol_seam_headers)
  target_compile_options(ol_seam_contract_tests PRIVATE ${OL_SEAM_STRICT})
  add_test(NAME seam.contract COMMAND ol_seam_contract_tests)
  set_tests_properties(seam.contract PROPERTIES LABELS "SEAM")

  add_test(
    NAME manifest.schema.v2
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${CMAKE_SOURCE_DIR}/manifests/schema" -p "test_*.py"
  )
  set_tests_properties(manifest.schema.v2 PROPERTIES LABELS "SEAM")
endif()

if(NOT OPENLOADER_WINDOWS_TARGETS)
  return()
endif()

# Runtime (M-L2), Host (M-L3) and Compat (M-L7); each consumer links the ol_attach_core object library next to it.
add_library(ol_core_lanes INTERFACE)
target_link_libraries(ol_core_lanes INTERFACE ol_runtime_core ol_core ol_compat_abi5)

add_library(OpenLoaderCore SHARED "${CMAKE_SOURCE_DIR}/core/attach/dllmain.cpp")
target_link_libraries(OpenLoaderCore PRIVATE ol_attach_core ol_core_lanes)
target_compile_definitions(OpenLoaderCore PRIVATE OPENLOADER_CORE_EXPORTS _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(OpenLoaderCore PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(OpenLoaderCore PRIVATE /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(OpenLoaderCore PROPERTIES OUTPUT_NAME "OpenLoaderCore")

if(OPENLOADER_BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/tests/fakegame/CMakeLists.txt")
  # R9: the fakehost refuses every PE that is not the fakegame, before mapping.
  add_test(
    NAME attach.refuse-foreign-pe
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/fakegame/host/check_refuse_foreign.py"
      --fakehost "$<TARGET_FILE:ol_fakehost>"
      --fakegame "$<TARGET_FILE:fakegame>"
      --core "$<TARGET_FILE:OpenLoaderCore>"
      --wine-prefix "${CMAKE_BINARY_DIR}/wineprefix"
  )
  set_tests_properties(attach.refuse-foreign-pe PROPERTIES LABELS "ATTACH")
endif()
