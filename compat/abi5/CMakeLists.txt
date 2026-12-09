# ABI 5 compatibility: ABI 4 plus ServiceIds 22..24, the ABI 5 plugin probe and
# the Compat lane's compose/link steps. The SDK headers it checks against are
# the vendored v0.4.0 copy under third_party/d2rl_pluginsdk/abi5.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT WIN32)
  message(FATAL_ERROR "ol_compat_abi5 targets Windows x64 only.")
endif()

# Needs ol_compat_abi4 (compat/abi4 is added first).
if(NOT TARGET ol_compat_abi4)
  add_subdirectory("${PROJECT_SOURCE_DIR}/compat/abi4" "${CMAKE_BINARY_DIR}/compat/abi4")
endif()

if(NOT TARGET D2RLPluginAbi5)
  add_library(D2RLPluginAbi5 INTERFACE)
  target_include_directories(D2RLPluginAbi5 INTERFACE
    "${PROJECT_SOURCE_DIR}/third_party/d2rl_pluginsdk/abi5/include")
  target_compile_features(D2RLPluginAbi5 INTERFACE cxx_std_20)
endif()

add_library(ol_compat_abi5 STATIC
  src/abi5_adapter.cpp
  src/compose_compat.cpp
  src/sdk_asserts.cpp
)
add_library(openloader::compat_abi5 ALIAS ol_compat_abi5)
target_include_directories(ol_compat_abi5 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_compat_abi5 PUBLIC ol_compat_abi4 PRIVATE D2RLPluginAbi5)
target_compile_features(ol_compat_abi5 PUBLIC cxx_std_20)
set_target_properties(ol_compat_abi5 PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
if(MSVC)
  target_compile_options(ol_compat_abi5 PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
endif()
