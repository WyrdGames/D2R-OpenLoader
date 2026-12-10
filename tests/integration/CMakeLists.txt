# M-FAKE: ol_fakehost.exe attaches the composed OpenLoaderCore.dll to the fakegame with ABI 4 and ABI 5 plugins.
if(NOT OPENLOADER_WINDOWS_TARGETS OR NOT TARGET OpenLoaderCore OR NOT TARGET ol_fakehost OR NOT TARGET ol_compat_plugin_abi4_sweep)
  return()
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_language(RC)

# ol_add_mfake_probe(<name> ID <plugin id> ABI <abi> SDK <target> [DEFINES ...])
function(ol_add_mfake_probe name)
  cmake_parse_arguments(PARSE_ARGV 1 P "" "ID;ABI;SDK" "DEFINES")
  set(target "ol_mfake_probe_${name}")
  set(rc "${CMAKE_CURRENT_BINARY_DIR}/${name}-manifest.rc")
  file(WRITE "${rc}" "1001 RCDATA { ${P_ABI}L }\n")
  add_library(${target} SHARED mfake_probe_plugin.cpp "${rc}")
  target_link_libraries(${target} PRIVATE ${P_SDK})
  target_compile_definitions(${target} PRIVATE MFAKE_ID="${P_ID}" MFAKE_ABI=${P_ABI} ${P_DEFINES})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "mfake_${name}")
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
  endif()
endfunction()

ol_add_mfake_probe(abi4 ID "mfake.abi4" ABI 4 SDK D2RLPlugin::D2RLPlugin DEFINES MFAKE_PATCH)
ol_add_mfake_probe(abi5 ID "mfake.abi5" ABI 5 SDK D2RLPluginAbi5)

set(OL_MFAKE_PLUGINS ol_mfake_probe_abi4 ol_compat_plugin_abi4_sweep ol_compat_plugin_abi5_sweep ol_mfake_probe_abi5)
add_custom_target(ol_mfake_inputs DEPENDS OpenLoaderCore ol_fakehost fakegame ${OL_MFAKE_PLUGINS})
# CI builds fakegame_manifest for the ATTACH runs; the M-FAKE inputs come with it.
add_dependencies(fakegame_manifest ol_mfake_inputs)

set(OL_MFAKE_PLUGIN_ARGS "")
foreach(plugin IN LISTS OL_MFAKE_PLUGINS)
  list(APPEND OL_MFAKE_PLUGIN_ARGS --plugin "$<TARGET_FILE:${plugin}>")
endforeach()

add_test(
  NAME integration.mfake
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run_mfake.py"
    --fakehost "$<TARGET_FILE:ol_fakehost>"
    --fakegame "$<TARGET_FILE:fakegame>"
    --core "$<TARGET_FILE:OpenLoaderCore>"
    --manifest "${CMAKE_BINARY_DIR}/tests/fakegame/manifest"
    --work "${CMAKE_CURRENT_BINARY_DIR}/mfake-work"
    --wine-prefix "${CMAKE_BINARY_DIR}/wineprefix"
    ${OL_MFAKE_PLUGIN_ARGS}
)
set_tests_properties(integration.mfake PROPERTIES LABELS "ATTACH;MFAKE" TIMEOUT 180)

# The shipped Open API plugins load through the composed core next to an ABI 4 plugin.
if(TARGET openloader-lua AND TARGET openloader-menu)
  add_dependencies(ol_mfake_inputs openloader-lua openloader-menu)
  add_test(
    NAME integration.mfake.openapi
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run_openapi.py"
      --fakehost "$<TARGET_FILE:ol_fakehost>"
      --fakegame "$<TARGET_FILE:fakegame>"
      --core "$<TARGET_FILE:OpenLoaderCore>"
      --manifest "${CMAKE_BINARY_DIR}/tests/fakegame/manifest"
      --work "${CMAKE_CURRENT_BINARY_DIR}/mfake-openapi-work"
      --wine-prefix "${CMAKE_BINARY_DIR}/wineprefix"
      --plugin "$<TARGET_FILE:ol_mfake_probe_abi4>"
      --plugin "$<TARGET_FILE:openloader-lua>"
      --plugin "$<TARGET_FILE:openloader-menu>"
  )
  set_tests_properties(integration.mfake.openapi PROPERTIES LABELS "ATTACH;MFAKE" TIMEOUT 180)
endif()
