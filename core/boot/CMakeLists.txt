# The boot lane on the frozen v1 seam.
add_library(ol_boot_core STATIC
  src/attach_hooks.cpp
  src/boot_lane.cpp
  src/fs_utf8.cpp
  src/guard_settings.cpp
  src/host_services.cpp
  src/log_lines.cpp
  src/settings.cpp
)
target_include_directories(ol_boot_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_boot_core PUBLIC ol_seam_headers ol_guards_core PRIVATE tomlplusplus_headers)
target_compile_definitions(ol_boot_core PRIVATE
  _CRT_SECURE_NO_WARNINGS
  NOMINMAX
)
target_compile_definitions(ol_boot_core PUBLIC OPENLOADER_CORE_VERSION="${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(ol_boot_core PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
endif()
