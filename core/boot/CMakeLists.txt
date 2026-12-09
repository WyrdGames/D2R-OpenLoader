# ol_boot (boot.cpp, Wave 0 API on the draft header) stays only until M-MERGE: core/runtime still links it.
add_library(ol_boot STATIC
  boot.cpp
  boot.hpp
)
target_include_directories(ol_boot PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/core/attach/include"
)
target_compile_definitions(ol_boot PRIVATE
  OPENLOADER_CORE_EXPORTS
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(ol_boot PRIVATE /W4 /EHsc /Brepro /utf-8)
endif()
set_target_properties(ol_boot PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

# The boot lane on the frozen v1 seam.
add_library(ol_boot_core STATIC
  src/attach_hooks.cpp
  src/boot_lane.cpp
  src/fs_utf8.cpp
  src/host_services.cpp
  src/log_lines.cpp
  src/settings.cpp
)
target_include_directories(ol_boot_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_boot_core PUBLIC ol_seam_headers PRIVATE tomlplusplus_headers)
target_compile_definitions(ol_boot_core PRIVATE
  _CRT_SECURE_NO_WARNINGS
  NOMINMAX
)
target_compile_definitions(ol_boot_core PUBLIC OPENLOADER_CORE_VERSION="${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(ol_boot_core PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
endif()
set_target_properties(ol_boot_core PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
