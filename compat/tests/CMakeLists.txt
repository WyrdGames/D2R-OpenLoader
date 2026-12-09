# ABI 4/5 compat tests: example plugins built against the vendored PluginSDK and
# two suites (ABI 4 adapter on the v0.3.0 SDK, ABI 5 adapter on the v0.4.0 SDK).
# ctest label COMPAT.
if(NOT TARGET ol_compat_abi4 OR NOT TARGET ol_compat_abi5)
  return()
endif()

enable_language(RC)

# The ABI 4 fixture plugins (core/host builds them too; add them only once).
if(NOT TARGET d2rl_fixture_good)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/abi4/fixtures" "${CMAKE_CURRENT_BINARY_DIR}/abi4_fixtures")
endif()

set(OL_COMPAT_PLUGIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/plugins")

# d2rl_compat_add_plugin(<name> SOURCE <file> MANIFEST <abi> SDK <target>)
function(ol_compat_add_plugin name)
  cmake_parse_arguments(PARSE_ARGV 1 P "" "SOURCE;MANIFEST;SDK" "")
  set(target "ol_compat_plugin_${name}")
  set(rc "${CMAKE_CURRENT_BINARY_DIR}/${name}-manifest.rc")
  file(WRITE "${rc}" "1001 RCDATA { ${P_MANIFEST}L }\n")
  add_library(${target} SHARED "${P_SOURCE}" "${rc}")
  target_link_libraries(${target} PRIVATE ${P_SDK})
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/plugins")
  set_target_properties(${target} PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
    OUTPUT_NAME "${name}"
    RUNTIME_OUTPUT_DIRECTORY "${OL_COMPAT_PLUGIN_DIR}")
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
  endif()
  set(OL_COMPAT_PLUGINS ${OL_COMPAT_PLUGINS} ${name} PARENT_SCOPE)
endfunction()

set(OL_COMPAT_PLUGINS "")
ol_compat_add_plugin(abi4_sweep SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/abi4/examples/abi4_sweep_plugin.cpp" MANIFEST 4 SDK D2RLPlugin::D2RLPlugin)
ol_compat_add_plugin(abi4_typed SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/abi4/examples/abi4_typed_plugin.cpp" MANIFEST 4 SDK D2RLPlugin::D2RLPlugin)
ol_compat_add_plugin(abi4_denied SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/abi4/examples/abi4_denied_plugin.cpp" MANIFEST 4 SDK D2RLPlugin::D2RLPlugin)
ol_compat_add_plugin(abi5_sweep SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/abi5/examples/abi5_sweep_plugin.cpp" MANIFEST 5 SDK D2RLPluginAbi5)
# A manifest from the future: the probe must refuse it before running anything.
ol_compat_add_plugin(abi4_sweep_manifest6 SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/abi4/examples/abi4_sweep_plugin.cpp" MANIFEST 6 SDK D2RLPlugin::D2RLPlugin)

set(OL_COMPAT_FIXTURES good abi2 abi_old abi_new no_manifest missing_load info_abi_old info_abi_new)

set(paths_header "${CMAKE_CURRENT_BINARY_DIR}/compat_paths.h")
set(paths_content "#pragma once\n")
foreach(name IN LISTS OL_COMPAT_PLUGINS)
  string(APPEND paths_content "#define COMPAT_DLL_${name} L\"$<TARGET_FILE:ol_compat_plugin_${name}>\"\n")
endforeach()
foreach(name IN LISTS OL_COMPAT_FIXTURES)
  string(APPEND paths_content "#define FIXTURE_DLL_${name} L\"$<TARGET_FILE:d2rl_fixture_${name}>\"\n")
endforeach()
file(GENERATE OUTPUT "${paths_header}" CONTENT "${paths_content}")

set(OL_COMPAT_CASES
  abi4_sweep
  log_once_per_plugin_and_id
  session_reset
  typed_queries
  bind_contract
  query_entry_edges
  probe_matrix
  abi_scope
  concurrent_queries)

# ol_compat_add_suite(<abi> <adapter lib> <sdk target> CASES ...)
function(ol_compat_add_suite abi adapter_lib sdk)
  cmake_parse_arguments(PARSE_ARGV 3 S "" "" "CASES")
  set(exe "ol_compat_abi${abi}_tests")
  add_executable(${exe} "${CMAKE_CURRENT_SOURCE_DIR}/suites/compat_suite.cpp")
  target_include_directories(${exe} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/harness" "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(${exe} PRIVATE ${adapter_lib} ${sdk})
  target_compile_definitions(${exe} PRIVATE COMPAT_TEST_ABI=${abi} "COMPAT_PATHS_HEADER=\"${paths_header}\"")
  set_target_properties(${exe} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  if(MSVC)
    target_compile_options(${exe} PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Brepro /Zc:__cplusplus)
  endif()
  foreach(plugin IN LISTS OL_COMPAT_PLUGINS)
    add_dependencies(${exe} ol_compat_plugin_${plugin})
  endforeach()
  foreach(fixture IN LISTS OL_COMPAT_FIXTURES)
    add_dependencies(${exe} d2rl_fixture_${fixture})
  endforeach()
  foreach(case IN LISTS S_CASES)
    add_test(NAME compat.abi${abi}.${case} COMMAND ${exe} ${case})
    set_tests_properties(compat.abi${abi}.${case} PROPERTIES
      LABELS "COMPAT"
      TIMEOUT 120
      ENVIRONMENT "WINEPREFIX=${CMAKE_BINARY_DIR}/wineprefix;WINEDEBUG=-all")
  endforeach()
endfunction()

ol_compat_add_suite(4 ol_compat_abi4 D2RLPlugin::D2RLPlugin CASES ${OL_COMPAT_CASES})
ol_compat_add_suite(5 ol_compat_abi5 D2RLPluginAbi5 CASES ${OL_COMPAT_CASES} abi5_sweep compose_lifecycle)
