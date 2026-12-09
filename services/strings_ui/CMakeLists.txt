# Client v1.1 strings UI service (OL_SERVICE_STRINGS_UI, 1200): ol_strings_ui_api over the
# host's ol_strings_ui_backend. Host-neutral: builds on every platform. The root build adds
# this directory on Windows; tests/contract/strings_ui adds it elsewhere. Either way once.
if(TARGET ol_strings_ui)
  return()
endif()

add_library(ol_strings_ui STATIC
    src/strings_ui_service.cpp
    src/register.cpp
)
add_library(openloader::strings_ui ALIAS ol_strings_ui)
target_include_directories(ol_strings_ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/sdk/include")
target_compile_features(ol_strings_ui PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_strings_ui PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_strings_ui PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

# Default resolvers over the Wave 1 units and data services, when both are in the build.
if(TARGET ol_units AND TARGET ol_data_service)
  add_library(ol_strings_ui_bridge STATIC bridge/src/wave1_resolvers.cpp)
  target_link_libraries(ol_strings_ui_bridge PUBLIC ol_strings_ui ol_units ol_data_service)
  if(MSVC)
      target_compile_options(ol_strings_ui_bridge PRIVATE /W4 /permissive- /utf-8)
  else()
      target_compile_options(ol_strings_ui_bridge PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endif()
