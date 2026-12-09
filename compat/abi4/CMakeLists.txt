# ABI 4 compatibility: binding table, routed CompatAdapter, the SDK query entry
# and the plugin probe. Built against the vendored v0.3.0 PluginSDK headers.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT WIN32)
  message(FATAL_ERROR "ol_compat_abi4 targets Windows x64 only.")
endif()
if(CMAKE_VERSION VERSION_LESS 3.29)
  message(FATAL_ERROR "ol_compat_abi4 needs CMake 3.29 or newer (found ${CMAKE_VERSION}).")
endif()

if(NOT TARGET D2RLPlugin::D2RLPlugin)
  set(D2RL_PLUGIN_SDK_DIR "${PROJECT_SOURCE_DIR}/third_party/d2rl_pluginsdk" CACHE PATH "Plugin SDK checkout")
  if(NOT EXISTS "${D2RL_PLUGIN_SDK_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Plugin SDK not found; set D2RL_PLUGIN_SDK_DIR.")
  endif()
  set(D2RLPLUGIN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  block(SCOPE_FOR VARIABLES)
    set(BUILD_TESTING OFF)
    add_subdirectory("${D2RL_PLUGIN_SDK_DIR}" PluginSDK EXCLUDE_FROM_ALL)
  endblock()
endif()

if(NOT TARGET ol_seam_headers)
  add_library(ol_seam_headers INTERFACE)
  target_include_directories(ol_seam_headers INTERFACE
    "${PROJECT_SOURCE_DIR}/sdk/include"
    "${PROJECT_SOURCE_DIR}/core/include"
    "${PROJECT_SOURCE_DIR}/core/compose")
endif()

add_library(ol_compat_abi4 STATIC
  src/abi4_adapter.cpp
  src/binding_table.cpp
  src/plugin_probe.cpp
  src/query_entry.cpp
  src/routed_adapter.cpp
  src/sdk_asserts.cpp
)
add_library(openloader::compat_abi4 ALIAS ol_compat_abi4)
target_include_directories(ol_compat_abi4 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The SDK stays private: ABI 5 consumers compile against their own SDK headers.
target_link_libraries(ol_compat_abi4 PUBLIC ol_seam_headers PRIVATE D2RLPlugin::D2RLPlugin)
target_compile_features(ol_compat_abi4 PUBLIC cxx_std_20)
set_target_properties(ol_compat_abi4 PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
if(MSVC)
  target_compile_options(ol_compat_abi4 PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
endif()
