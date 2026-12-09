if(NOT WIN32 OR OPENLOADER_HOST_NEUTRAL_ONLY)
  return()
endif()

add_executable(ol_inspect
  inspect.cpp
)
target_link_libraries(ol_inspect PRIVATE
  ol_sha256
)
target_compile_definitions(ol_inspect PRIVATE
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(ol_inspect PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(ol_inspect PRIVATE /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(ol_inspect PROPERTIES
  OUTPUT_NAME "ol_inspect"
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
