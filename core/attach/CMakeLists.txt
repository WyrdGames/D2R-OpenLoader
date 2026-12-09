# The Boot lane (core/attach + core/boot) behind the host-attach v1 exports; core/compose links it into OpenLoaderCore.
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
if(MSVC)
  target_compile_options(ol_attach_core PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
endif()
