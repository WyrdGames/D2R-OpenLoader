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
