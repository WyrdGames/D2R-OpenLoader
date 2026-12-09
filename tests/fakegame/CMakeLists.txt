if(NOT TARGET OpenLoaderCore AND EXISTS "${CMAKE_SOURCE_DIR}/core/attach/CMakeLists.txt")
  add_subdirectory("${CMAKE_SOURCE_DIR}/core/attach" "${CMAKE_BINARY_DIR}/core/attach")
endif()
if(NOT TARGET ol_inspect AND EXISTS "${CMAKE_SOURCE_DIR}/tools/inspect/CMakeLists.txt")
  add_subdirectory("${CMAKE_SOURCE_DIR}/tools/inspect" "${CMAKE_BINARY_DIR}/tools/inspect")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_executable(fakegame
  core/fakegame.cpp
)
target_compile_definitions(fakegame PRIVATE
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(fakegame PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(fakegame PRIVATE /FIXED:NO /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(fakegame PROPERTIES
  OUTPUT_NAME "fakegame"
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

add_executable(ol_fakehost
  host/fakehost.cpp
)
target_link_libraries(ol_fakehost PRIVATE
  ol_attach_headers
)
target_compile_definitions(ol_fakehost PRIVATE
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(ol_fakehost PRIVATE /W4 /EHsc /Brepro /utf-8)
  target_link_options(ol_fakehost PRIVATE /DYNAMICBASE /INCREMENTAL:NO /OPT:REF /OPT:NOICF /Brepro)
endif()
set_target_properties(ol_fakehost PROPERTIES
  OUTPUT_NAME "ol_fakehost"
  MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

set(OL_FAKEGAME_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/fakegame.toml")
set(OL_FAKEGAME_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/config/OpenLoader.toml")
set(OL_FAKEGAME_WINEPREFIX "${CMAKE_BINARY_DIR}/wineprefix")
set(OL_FAKEGAME_RUNNER "${CMAKE_CURRENT_SOURCE_DIR}/run_test.py")

add_custom_command(
  OUTPUT "${OL_FAKEGAME_MANIFEST}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gen_manifest.py"
    "$<TARGET_FILE:fakegame>"
    "${OL_FAKEGAME_MANIFEST}"
  DEPENDS fakegame "${CMAKE_CURRENT_SOURCE_DIR}/gen_manifest.py"
  COMMENT "Generating fakegame manifest from built fakegame.exe"
  VERBATIM
)
add_custom_target(fakegame_manifest ALL DEPENDS "${OL_FAKEGAME_MANIFEST}")

add_test(
  NAME fakegame.standalone
  COMMAND "${Python3_EXECUTABLE}" "${OL_FAKEGAME_RUNNER}"
    fakegame
    --exe "$<TARGET_FILE:fakegame>"
    --wine-prefix "${OL_FAKEGAME_WINEPREFIX}"
)
set_tests_properties(fakegame.standalone PROPERTIES LABELS "WINE")

add_test(
  NAME fakegame.inspect
  COMMAND "${Python3_EXECUTABLE}" "${OL_FAKEGAME_RUNNER}"
    inspect
    --exe "$<TARGET_FILE:ol_inspect>"
    --target "$<TARGET_FILE:fakegame>"
    --wine-prefix "${OL_FAKEGAME_WINEPREFIX}"
)
set_tests_properties(fakegame.inspect PROPERTIES LABELS "WINE")

function(openloader_add_attach_test test_name mode)
  cmake_parse_arguments(ARG "CORRUPT_MANIFEST" "IMAGE_KEY" "" ${ARGN})
  set(cmd
    "${Python3_EXECUTABLE}" "${OL_FAKEGAME_RUNNER}"
    attach
    --exe "$<TARGET_FILE:ol_fakehost>"
    --fakegame "$<TARGET_FILE:fakegame>"
    --core "$<TARGET_FILE:OpenLoaderCore>"
    --manifest "${OL_FAKEGAME_MANIFEST}"
    --config "${OL_FAKEGAME_CONFIG}"
    --mode "${mode}"
    --wine-prefix "${OL_FAKEGAME_WINEPREFIX}"
  )
  if(ARG_IMAGE_KEY)
    list(APPEND cmd --image-key "${ARG_IMAGE_KEY}")
  endif()
  if(ARG_CORRUPT_MANIFEST)
    list(APPEND cmd --corrupt-manifest)
  endif()
  add_test(NAME "${test_name}" COMMAND ${cmd})
  set_tests_properties("${test_name}" PROPERTIES LABELS "ATTACH")
endfunction()

openloader_add_attach_test(attach.normal normal)
openloader_add_attach_test(attach.bad-hash bad-hash CORRUPT_MANIFEST)
openloader_add_attach_test(attach.bad-key bad-key IMAGE_KEY "unknown-image-key")
openloader_add_attach_test(attach.bad-struct-size bad-struct-size)
openloader_add_attach_test(attach.bad-version bad-version)
openloader_add_attach_test(attach.null-services null-services)
