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
set_target_properties(ol_sha256 PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

add_library(ol_runtime STATIC
  hook.cpp
  hook.hpp
  manifest.cpp
  manifest.hpp
  runtime.cpp
  runtime.hpp
)
target_include_directories(ol_runtime PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/core/attach/include"
)
target_link_libraries(ol_runtime
  PUBLIC ol_sha256
  PRIVATE ol_boot
)
target_compile_definitions(ol_runtime PRIVATE
  OPENLOADER_CORE_EXPORTS
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(ol_runtime PRIVATE /W4 /EHsc /Brepro /utf-8)
endif()
set_target_properties(ol_runtime PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
