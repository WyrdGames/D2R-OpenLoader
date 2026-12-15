cmake_minimum_required(VERSION 3.25)

if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
endif()

project(OpenLoader VERSION 0.1.0 LANGUAGES C CXX)

if(WIN32)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND (MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"))
    # Reproducible Windows PE output with no local filesystem paths in macros, debug info, or RSDS PDB records.
    add_compile_options(
      $<$<COMPILE_LANGUAGE:C,CXX>:/Brepro>
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-ffile-prefix-map=${CMAKE_BINARY_DIR}=build>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fmacro-prefix-map=${CMAKE_BINARY_DIR}=build>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fmacro-prefix-map=${CMAKE_SOURCE_DIR}=.>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fdebug-prefix-map=${CMAKE_BINARY_DIR}=build>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=.>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-ffile-compilation-dir=.>"
    )
    set(_ol_xwin_prefix_dir "${OPENLOADER_XWIN_DIR}")
    if(NOT _ol_xwin_prefix_dir)
      set(_ol_xwin_prefix_dir "$ENV{OPENLOADER_XWIN_DIR}")
    endif()
    if(_ol_xwin_prefix_dir)
      add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-ffile-prefix-map=${_ol_xwin_prefix_dir}=xwin>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fdebug-prefix-map=${_ol_xwin_prefix_dir}=xwin>"
      )
    endif()
    add_link_options(/Brepro /PDBALTPATH:%_PDB%)
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Reproducible Windows PE output with no local filesystem paths in macros, debug info, or RSDS PDB records.
    add_compile_options(
      $<$<COMPILE_LANGUAGE:C,CXX>:/Brepro>
      $<$<COMPILE_LANGUAGE:C,CXX>:/experimental:deterministic>
      "$<$<COMPILE_LANGUAGE:C,CXX>:/pathmap:${CMAKE_BINARY_DIR}=build>"
      "$<$<COMPILE_LANGUAGE:C,CXX>:/pathmap:${CMAKE_SOURCE_DIR}=.>"
    )
    if(DEFINED ENV{OPENLOADER_MSVC_WINE_ROOT} AND NOT "$ENV{OPENLOADER_MSVC_WINE_ROOT}" STREQUAL "")
      add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/pathmap:$ENV{OPENLOADER_MSVC_WINE_ROOT}=msvc>")
    endif()
    add_link_options(/Brepro /PDBALTPATH:%_PDB%)
  endif()
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# One static CRT for every target: OpenLoaderCore.dll links many lane libraries and mixing /MT and /MD fails (LNK2038).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(CTest)

option(OPENLOADER_BUILD_TESTS "Build OpenLoader test targets" ON)
option(OPENLOADER_BUILD_SAMPLES "Build OpenLoader sample plugins" ON)
option(OPENLOADER_HOST_NEUTRAL_ONLY "Build only host-neutral (X6) targets" OFF)
option(OPENLOADER_BUILD_CR_COMPAT "Build clean-room d2rcore compatibility seam" ON)

if(WIN32 AND NOT OPENLOADER_HOST_NEUTRAL_ONLY)
  set(OPENLOADER_WINDOWS_TARGETS ON)
else()
  set(OPENLOADER_WINDOWS_TARGETS OFF)
endif()

function(openloader_add_subdir_if_exists dir)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
    add_subdirectory("${dir}")
  endif()
endfunction()

foreach(dir IN ITEMS
  third_party/tomlplusplus
  third_party/lua
  third_party/monocypher
  sdk
  backend/server_ref
  tools/scanner
  tools/x6
  tools/manifest_validate
  core/compose
  # Wave 1 Open API v1 lanes that build on every platform (no Windows headers).
  core/guards
  core/api
  core/backup
  services/net/wire
  services/replication
  services/units
  services/gamedata/mpq
  services/gamedata/v1
  services/frontend/v1
  services/localization/v1
  # Wave 2 client v1.1 services and the Lua runtime: host-neutral, every platform.
  services/frontend/panel/ui_ext
  services/stash_ui
  services/strings_ui
  services/chat
  services/websocket
  services/render_audio
  services/controller
  services/world_view
  services/automap
  plugins/openloader-lua
  plugins/openloader-menu
)
  openloader_add_subdir_if_exists("${dir}")
endforeach()

if(OPENLOADER_BUILD_TESTS)
  openloader_add_subdir_if_exists("tests/conformance/gameplay")
endif()

if(OPENLOADER_BUILD_CR_COMPAT)
  # The sixteen export groups, ol_compat_core and their suites build on every platform.
  openloader_add_subdir_if_exists("compat/d2rcore")
  # ol_mapper_core and ol_mapper_tests build everywhere; ol_mapper_launch only on Windows.
  openloader_add_subdir_if_exists("compat/mapper")
  openloader_add_subdir_if_exists("compat/parity")
endif()

if(OPENLOADER_WINDOWS_TARGETS)
  foreach(dir IN ITEMS
    core/attach
    core/boot
    core/runtime
    core/patching
    core/host
    launcher
    launcher/fetch
    proxy
    services/host
    services/runtime
    services/net
    services/frontend
    services/frontend/panel
    services/frontend/widget
    services/frontend/overlay
    services/frontend/input
    services/localization
    services/gamedata
    backend/retail/lifecycle
    backend/retail/net
    backend/retail/replication
    backend/retail/ui
    backend/retail/input
    backend/retail/data_items
    backend/retail/units
    backend/retail/stash_ui
    backend/retail/strings_ui
    backend/retail/chat
    backend/retail/websocket
    backend/retail/render_audio
    backend/retail/controller
    backend/retail/automap
    backend/retail/world_view
    compat/abi4
    compat/abi5
    mapper
    tools/inspect
  )
    openloader_add_subdir_if_exists("${dir}")
  endforeach()

  if(OPENLOADER_BUILD_SAMPLES)
    openloader_add_subdir_if_exists("samples")
  endif()

  if(OPENLOADER_BUILD_TESTS)
    foreach(dir IN ITEMS
      compat/tests
      tests/fakegame
      tests/d2rcore
      tests/mapper
      tests/perf
    )
      openloader_add_subdir_if_exists("${dir}")
    endforeach()
  endif()
endif()

if(OPENLOADER_BUILD_TESTS AND NOT OPENLOADER_WINDOWS_TARGETS)
  add_executable(ol_toml_patch_tests core/host/src/toml_patch.cpp core/host/tests/toml_patch_tests.cpp)
  target_include_directories(ol_toml_patch_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/host/include")
  target_link_libraries(ol_toml_patch_tests PRIVATE tomlplusplus_headers)
  add_test(NAME ol_toml_patch_tests COMMAND ol_toml_patch_tests)
  set_tests_properties(ol_toml_patch_tests PROPERTIES TIMEOUT 60)

  add_executable(ol_multiplayer_ui_tests core/host/src/families/multiplayer_ui_layout.cpp core/host/tests/multiplayer_ui_tests.cpp)
  target_include_directories(ol_multiplayer_ui_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/host/include")
  add_test(NAME ol_multiplayer_ui_tests COMMAND ol_multiplayer_ui_tests)
  set_tests_properties(ol_multiplayer_ui_tests PROPERTIES TIMEOUT 60)
endif()

# The contract suites. Portable suites build on every platform; on Windows the lanes that
# own a suite's Windows-only fixtures (core/patching, core/host, tests/fakegame) add it first.
# Host-neutral checks register themselves; the M-FAKE run needs the Windows targets above.
if(OPENLOADER_BUILD_TESTS)
  openloader_add_subdir_if_exists("tests/contract")
  openloader_add_subdir_if_exists("tests/integration")
  openloader_add_subdir_if_exists("tests/oracle")
endif()
