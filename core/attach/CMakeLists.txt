add_library(ol_attach_headers INTERFACE)
target_include_directories(ol_attach_headers INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

add_library(OpenLoaderCore SHARED
  attach.cpp
  dllmain.cpp
)
target_include_directories(OpenLoaderCore PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(OpenLoaderCore PRIVATE
  ol_boot
  ol_runtime
)
target_compile_definitions(OpenLoaderCore PRIVATE
  OPENLOADER_CORE_EXPORTS
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(OpenLoaderCore PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(OpenLoaderCore PRIVATE /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(OpenLoaderCore PROPERTIES
  OUTPUT_NAME "OpenLoaderCore"
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
