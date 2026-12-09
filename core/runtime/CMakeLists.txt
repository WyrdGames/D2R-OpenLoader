add_library(ol_sha256 STATIC
  sha256.cpp
  sha256.hpp
)
target_include_directories(ol_sha256 PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_definitions(ol_sha256 PRIVATE
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(ol_sha256 PRIVATE /W4 /EHsc /Brepro /utf-8)
endif()

# The schema-v2 ManifestStore, ThreadQueues and the Runtime compose lane, on the v1 seam headers.
add_library(ol_runtime_core STATIC
  hooks_api.cpp
  hooks_api.h
  manifest_store.cpp
  manifest_store.h
  runtime_compose.cpp
  runtime_state.h
  thread_queues.cpp
  thread_queues.h
)
target_include_directories(ol_runtime_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/core/compose"
)
target_link_libraries(ol_runtime_core PUBLIC ol_patching_service ol_sha256 PRIVATE ol_boot_core tomlplusplus_headers)
target_compile_definitions(ol_runtime_core PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(ol_runtime_core PRIVATE /W4 /EHsc /Brepro /utf-8)
endif()
