# The Boot lane (core/attach + core/boot) behind the host-attach v1 exports. include/openloader/host/attach.h is
# the Wave 0 draft that core/runtime still compiles against; M-MERGE deletes it with core/runtime's kit.
option(OPENLOADER_ATTACH_STANDIN "Link stand-in Runtime/Host/Compat lanes into OpenLoaderCore until M-MERGE" ON)

add_library(ol_attach_core OBJECT
  attach.cpp
  diagnostics.cpp
  dispatcher.cpp
  lane_boot.cpp
  registry_impl.cpp
  session.cpp
)
target_link_libraries(ol_attach_core PUBLIC ol_boot_core ol_seam_headers)
target_compile_definitions(ol_attach_core PRIVATE OPENLOADER_CORE_EXPORTS _CRT_SECURE_NO_WARNINGS)
set_target_properties(ol_attach_core PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
if(MSVC)
  target_compile_options(ol_attach_core PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
endif()

if(OPENLOADER_ATTACH_STANDIN)
  add_library(ol_attach_standin STATIC
    standin/hook_service.cpp
    standin/lanes.cpp
    standin/manifest_store.cpp
    standin/thread_queues.cpp
  )
  target_include_directories(ol_attach_standin PRIVATE
    "${CMAKE_SOURCE_DIR}/core/patching/src"
    "${CMAKE_SOURCE_DIR}/core/runtime"
  )
  target_link_libraries(ol_attach_standin PUBLIC ol_boot_core ol_seam_headers ol_hook_engine ol_sha256 PRIVATE tomlplusplus_headers)
  target_compile_definitions(ol_attach_standin PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  set_target_properties(ol_attach_standin PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  if(MSVC)
    target_compile_options(ol_attach_standin PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
  endif()

  # The patching engine's hook layer, compiled alone so the stand-in needs neither the plugin SDK nor ol_patching.
  add_library(ol_hook_engine STATIC
    "${CMAKE_SOURCE_DIR}/core/patching/src/hook_engine.cpp"
    "${CMAKE_SOURCE_DIR}/core/patching/src/memory.cpp"
    "${CMAKE_SOURCE_DIR}/core/patching/src/x64_decode.cpp"
  )
  target_include_directories(ol_hook_engine PUBLIC "${CMAKE_SOURCE_DIR}/core/patching/src")
  target_compile_definitions(ol_hook_engine PRIVATE _CRT_SECURE_NO_WARNINGS)
  set_target_properties(ol_hook_engine PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  if(MSVC)
    target_compile_options(ol_hook_engine PRIVATE /W3 /permissive- /EHsc /Brepro /utf-8)
  endif()
endif()

add_library(OpenLoaderCore SHARED dllmain.cpp)
target_link_libraries(OpenLoaderCore PRIVATE ol_attach_core)
if(OPENLOADER_ATTACH_STANDIN)
  target_link_libraries(OpenLoaderCore PRIVATE ol_attach_standin)
endif()
target_compile_definitions(OpenLoaderCore PRIVATE OPENLOADER_CORE_EXPORTS _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(OpenLoaderCore PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(OpenLoaderCore PRIVATE /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(OpenLoaderCore PROPERTIES
  OUTPUT_NAME "OpenLoaderCore"
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
