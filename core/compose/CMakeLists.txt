# core/compose: the composition boundary of OpenLoaderCore.dll (compose.h)
# and the Sm-MVP seam checks. M-MERGE adds the composed core here; until then
# this directory only builds checks and never defines OpenLoaderCore.

# The seam headers: public host headers, internal lane headers, compose.h.
# Lanes link this target. While core/attach/include still holds the Wave 0
# draft attach.h, a target must not link both (M-L1 removes the draft).
add_library(ol_seam_headers INTERFACE)
target_include_directories(ol_seam_headers INTERFACE
  "${CMAKE_SOURCE_DIR}/sdk/include"
  "${CMAKE_SOURCE_DIR}/core/include"
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

# HDR: each header compiles on its own, warnings as errors.
add_library(ol_seam_hdr OBJECT
  hdr/hdr_c11.c
  hdr/hdr_attach_cxx.cpp
  hdr/hdr_registry.cpp
  hdr/hdr_attach_contract.cpp
  hdr/hdr_thread_queue.cpp
  hdr/hdr_hook_service.cpp
  hdr/hdr_compat_adapter.cpp
  hdr/hdr_plugin_host.cpp
  hdr/hdr_compose.cpp
)
target_link_libraries(ol_seam_hdr PRIVATE ol_seam_headers)
set_target_properties(ol_seam_hdr PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
if(MSVC)
  target_compile_options(ol_seam_hdr PRIVATE /W4 /WX /permissive- /utf-8 /Brepro
    $<$<COMPILE_LANGUAGE:CXX>:/EHsc /Zc:__cplusplus>)
endif()

if(OPENLOADER_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)

  add_executable(ol_seam_contract_tests seam_tests/seam_contract_tests.cpp)
  target_link_libraries(ol_seam_contract_tests PRIVATE ol_seam_headers)
  set_target_properties(ol_seam_contract_tests PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  if(MSVC)
    target_compile_options(ol_seam_contract_tests PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
  endif()
  add_test(NAME seam.contract COMMAND ol_seam_contract_tests)
  set_tests_properties(seam.contract PROPERTIES LABELS "SEAM")

  add_test(
    NAME manifest.schema.v2
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${CMAKE_SOURCE_DIR}/manifests/schema" -p "test_*.py"
  )
  set_tests_properties(manifest.schema.v2 PROPERTIES LABELS "SEAM")

  if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fakegame/CMakeLists.txt")
    # The reference host built against the frozen v1 header (build-only until
    # M-L1 ships the v1 core; then tests/fakegame builds it this way).
    add_executable(ol_fakehost_v1 "${CMAKE_SOURCE_DIR}/tests/fakegame/host/fakehost.cpp")
    target_include_directories(ol_fakehost_v1 PRIVATE "${CMAKE_SOURCE_DIR}/sdk/include")
    target_compile_definitions(ol_fakehost_v1 PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(ol_fakehost_v1 PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
    if(MSVC)
      target_compile_options(ol_fakehost_v1 PRIVATE /W4 /EHsc /Brepro /utf-8 /Zc:__cplusplus)
    endif()

    # R9: the fakehost refuses every PE that is not the fakegame, before mapping.
    # Registered here because tests/fakegame/CMakeLists.txt is outside Sm-MVP's
    # paths; M-MERGE may move it.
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
endif()
