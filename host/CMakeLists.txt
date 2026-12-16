cmake_minimum_required(VERSION 3.25)

# PRIVATE. Out-of-tree Windows x64 host for OpenLoader. Links the public static libraries of an
# out-of-tree public build (OL_PUBLIC_BUILD) and reads public headers (OL_PUBLIC_SOURCE); writes nothing there.
project(OpenLoaderPrivateHost LANGUAGES C CXX ASM_MASM)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT MSVC)
  message(FATAL_ERROR "The private host builds for Windows x64 with MSVC only.")
endif()

set(OL_PUBLIC_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "D2R-OpenLoader checkout (read only)")
set(OL_PUBLIC_BUILD "${CMAKE_CURRENT_SOURCE_DIR}/../build/msvc-wine" CACHE PATH "msvc-wine build of D2R-OpenLoader")
foreach(probe IN ITEMS
    "${OL_PUBLIC_SOURCE}/sdk/include/openloader/host/attach.h"
    "${OL_PUBLIC_BUILD}/compat/d2rcore/OpenLoaderCompatCore.lib"
    "${OL_PUBLIC_BUILD}/compat/mapper/ol_mapper_core.lib"
    "${OL_PUBLIC_BUILD}/core/patching/ol_patching.lib"
    "${OL_PUBLIC_BUILD}/core/compose/OpenLoaderCore.dll"
    "${OL_PUBLIC_BUILD}/compat/mapper/ol_tls_host.dll")
  if(NOT EXISTS "${probe}")
    message(FATAL_ERROR "Missing public input ${probe}; run build.sh (public step) first.")
  endif()
endforeach()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Same static CRT as the public libraries (mixing /MT and /MD fails with LNK2038).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_link_options(/PDBALTPATH:%_PDB%)

set(OLP_WINEPREFIX "${CMAKE_BINARY_DIR}/wineprefix" CACHE PATH "Wine prefix for build-time tools and the smoke test")

# ---- public static libraries (imported) ----------------------------------------

function(olp_import target lib)
  add_library(${target} STATIC IMPORTED)
  set_target_properties(${target} PROPERTIES IMPORTED_LOCATION "${OL_PUBLIC_BUILD}/${lib}")
endfunction()

set(OLP_CR_GROUPS handoff pluginsdk kernel32 widestats saves tables combat items frontend network ui console world other noname stash)
olp_import(olp_pub_compat_compose compat/d2rcore/OpenLoaderCompatCore.lib)
olp_import(olp_pub_cr_seam compat/d2rcore/ol_cr_seam.lib)
set(OLP_COMPAT_LIBS olp_pub_compat_compose)
foreach(group IN LISTS OLP_CR_GROUPS)
  olp_import(olp_pub_cr_${group} compat/d2rcore/src/${group}/ol_cr_${group}.lib)
  list(APPEND OLP_COMPAT_LIBS olp_pub_cr_${group})
endforeach()
olp_import(olp_pub_mpq services/gamedata/mpq/ol_mpq.lib)
list(APPEND OLP_COMPAT_LIBS olp_pub_cr_seam olp_pub_mpq)
olp_import(olp_pub_combat_host compat/d2rcore/host/ol_cr_combat_host.lib)
olp_import(olp_pub_mapper_core compat/mapper/ol_mapper_core.lib)
olp_import(olp_pub_patching core/patching/ol_patching.lib)

set(OLP_COMPAT_INCLUDE "${OL_PUBLIC_SOURCE}/compat/d2rcore/include")
set(OLP_SDK_INCLUDE "${OL_PUBLIC_SOURCE}/sdk/include")
set(OLP_MAPPER_INCLUDE "${OL_PUBLIC_SOURCE}/compat/mapper/include")

set(OLP_CXX_FLAGS /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)

# ---- PV-BIND table loader (sources owned by the PV-BIND lane, compiled here) ------

set(OLP_BINDINGS_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../bindings" CACHE PATH "PV-BIND lane folder (read only)")
add_library(olp_pvbind STATIC
  "${OLP_BINDINGS_SOURCE}/src/bindings.cpp"
  "${OLP_BINDINGS_SOURCE}/src/toml_subset.cpp")
target_include_directories(olp_pvbind PUBLIC "${OLP_BINDINGS_SOURCE}/include" "${OLP_COMPAT_INCLUDE}")
target_link_libraries(olp_pvbind PUBLIC olp_pub_cr_seam)
target_compile_options(olp_pvbind PRIVATE ${OLP_CXX_FLAGS})
set(OLP_DEFS _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)

# ---- export generator (host tool, run under Wine) --------------------------------

add_executable(olp_gen_exports tools/gen_exports.cpp)
target_link_options(olp_gen_exports PRIVATE /INCREMENTAL:NO)
target_include_directories(olp_gen_exports PRIVATE "${OLP_COMPAT_INCLUDE}" "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/kernel32")
target_link_libraries(olp_gen_exports PRIVATE ${OLP_COMPAT_LIBS})
target_compile_options(olp_gen_exports PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_gen_exports PRIVATE ${OLP_DEFS})

set(OLP_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
set(OLP_GEN_DEF "${OLP_GEN_DIR}/olp_compat_exports.def")
set(OLP_GEN_ASM "${OLP_GEN_DIR}/olp_compat_thunks.asm")
set(OLP_GEN_CPP "${OLP_GEN_DIR}/olp_compat_table.gen.cpp")
file(MAKE_DIRECTORY "${OLP_GEN_DIR}")
add_custom_command(
  OUTPUT "${OLP_GEN_DEF}" "${OLP_GEN_ASM}" "${OLP_GEN_CPP}"
  COMMAND "${CMAKE_COMMAND}" -E env "WINEPREFIX=${OLP_WINEPREFIX}" WINEDEBUG=-all
          wine "$<TARGET_FILE:olp_gen_exports>" olp_compat_exports.def olp_compat_thunks.asm olp_compat_table.gen.cpp
  WORKING_DIRECTORY "${OLP_GEN_DIR}"
  DEPENDS olp_gen_exports
  COMMENT "Generating D2RCore export .def and thunk table from ol_cr_register_all()"
  VERBATIM)

# ---- pinned SHA-256 of owner manifests and binding tables --------------------------

set(OLP_OWNER_MANIFESTS "" CACHE PATH "Optional external owner manifest root directory (empty = unpinned open-source build)")
set(OLP_PIN_KEY "d2r-91923-clean")
set(OLP_PIN_BINDINGS "")
set(OLP_PIN_MANIFEST_DIR "")

set(OLP_PIN_ARRAYS "")
set(OLP_PIN_SETS "")
set(OLP_PIN_INDEX 0)
if(NOT "${OLP_OWNER_MANIFESTS}" STREQUAL "")
  file(TO_CMAKE_PATH "${OLP_OWNER_MANIFESTS}" _olp_owner_manifests_raw)
  cmake_path(ABSOLUTE_PATH _olp_owner_manifests_raw NORMALIZE OUTPUT_VARIABLE _olp_owner_manifests_abs)
  if(NOT IS_DIRECTORY "${_olp_owner_manifests_abs}")
    message(FATAL_ERROR "OLP_OWNER_MANIFESTS='${OLP_OWNER_MANIFESTS}' does not exist or is not a directory.")
  endif()
  cmake_path(SET _bindings NORMALIZE "${OLP_BINDINGS_SOURCE}/${OLP_PIN_KEY}.toml")
  set(_manifest_dir "${_olp_owner_manifests_abs}/${OLP_PIN_KEY}")
  if(NOT EXISTS "${_bindings}" OR IS_DIRECTORY "${_bindings}")
    message(FATAL_ERROR "OLP_OWNER_MANIFESTS is set, but required binding table ${_bindings} is missing.")
  endif()
  file(SIZE "${_bindings}" _bindings_sz)
  if(_bindings_sz EQUAL 0)
    message(FATAL_ERROR "OLP_OWNER_MANIFESTS is set, but required binding table ${_bindings} is empty.")
  endif()
  if(NOT IS_DIRECTORY "${_manifest_dir}")
    message(FATAL_ERROR "OLP_OWNER_MANIFESTS is set, but required manifest directory ${_manifest_dir} is missing.")
  endif()
  file(GLOB _manifests CONFIGURE_DEPENDS RELATIVE "${_manifest_dir}" "${_manifest_dir}/*.toml")
  list(SORT _manifests)
  if(NOT _manifests)
    message(FATAL_ERROR "OLP_OWNER_MANIFESTS is set, but ${_manifest_dir} contains no *.toml manifest files.")
  endif()
  foreach(_req IN ITEMS automap.toml boot.toml netguard.toml world.toml)
    if(NOT EXISTS "${_manifest_dir}/${_req}" OR IS_DIRECTORY "${_manifest_dir}/${_req}")
      message(FATAL_ERROR "OLP_OWNER_MANIFESTS is incomplete: missing required manifest ${_manifest_dir}/${_req}.")
    endif()
  endforeach()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bindings}")
  file(SHA256 "${_bindings}" _bindings_sha256)
  set(_entries "")
  foreach(name IN LISTS _manifests)
    if(IS_DIRECTORY "${_manifest_dir}/${name}")
      message(FATAL_ERROR "OLP_OWNER_MANIFESTS: ${_manifest_dir}/${name} is a directory, expected a regular .toml file.")
    endif()
    file(SIZE "${_manifest_dir}/${name}" _sz)
    if(_sz EQUAL 0)
      message(FATAL_ERROR "OLP_OWNER_MANIFESTS: ${_manifest_dir}/${name} is empty.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest_dir}/${name}")
    file(SHA256 "${_manifest_dir}/${name}" _sha)
    string(APPEND _entries "    {\"${name}\", \"${_sha}\"},\n")
  endforeach()
  list(LENGTH _manifests _count)
  string(APPEND OLP_PIN_ARRAYS "constexpr PinnedFile kManifestFiles_${OLP_PIN_INDEX}[${_count}] = {\n${_entries}};\n")
  string(APPEND OLP_PIN_SETS "    {\"${OLP_PIN_KEY}\", \"${_bindings_sha256}\", kManifestFiles_${OLP_PIN_INDEX}, ${_count}},\n")
  set(OLP_PIN_BINDINGS "${_bindings}")
  set(OLP_PIN_MANIFEST_DIR "${_manifest_dir}")
  message(STATUS "Pinned ${OLP_PIN_KEY}: bindings ${_bindings_sha256}, ${_count} owner manifest files")
  math(EXPR OLP_PIN_INDEX "${OLP_PIN_INDEX} + 1")
else()
  message(STATUS "OLP_OWNER_MANIFESTS not set; building with unpinned 0-entry pin table")
endif()

file(CONFIGURE OUTPUT "${OLP_GEN_DIR}/olp_pins.gen.cpp" @ONLY CONTENT [=[
// Generated by CMake from optional bindings/*.toml and owner-manifests/*/*.toml; do not edit.
#include "pinned_integrity.hpp"

namespace olp::integrity {
namespace {
@OLP_PIN_ARRAYS@
constexpr PinSet kAllPins[] = {
@OLP_PIN_SETS@    {nullptr, nullptr, nullptr, 0},
};
}  // namespace

const PinSet& builtinPins() noexcept {
    return kAllPins[0];
}

const PinSet* findBuiltinPins(std::string_view imageKey) noexcept {
    for (const PinSet& p : kAllPins) {
        if (p.imageKey && imageKey == p.imageKey) return &p;
    }
    return nullptr;
}

}  // namespace olp::integrity
]=])

add_library(olp_integrity STATIC integrity/pinned_integrity.cpp "${OLP_GEN_DIR}/olp_pins.gen.cpp")
target_include_directories(olp_integrity PUBLIC integrity "${OLP_MAPPER_INCLUDE}")
target_include_directories(olp_integrity SYSTEM PRIVATE "${OL_PUBLIC_SOURCE}/third_party/tomlplusplus/include")
target_link_libraries(olp_integrity PUBLIC olp_pub_mapper_core)
target_compile_options(olp_integrity PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_integrity PRIVATE ${OLP_DEFS} TOML_HEADER_ONLY=1 TOML_EXCEPTIONS=1
  TOML_ENABLE_UNRELEASED_FEATURES=0)

add_executable(olp_pinned_integrity_test tests/pinned_integrity_test.cpp)
target_link_libraries(olp_pinned_integrity_test PRIVATE olp_integrity)
target_compile_options(olp_pinned_integrity_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_pinned_integrity_test PRIVATE ${OLP_DEFS} OLP_PINNED_MANIFEST_DIR="${OLP_PIN_MANIFEST_DIR}"
  OLP_PINNED_BINDINGS="${OLP_PIN_BINDINGS}")
target_link_options(olp_pinned_integrity_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- OpenLoaderCompatCore.dll (serves the image's D2RCore.dll import) -------------

add_library(olp_compat_core SHARED
  compat/compat_dll.cpp
  compat/overrides.cpp
  compat/compat_trap.asm
  compat/stage_stubs.asm
  "${OLP_GEN_CPP}"
  "${OLP_GEN_ASM}"
  "${OLP_GEN_DEF}")
set_target_properties(olp_compat_core PROPERTIES
  OUTPUT_NAME "OpenLoaderCompatCore"
  ARCHIVE_OUTPUT_NAME "OpenLoaderCompatCore_import")
target_include_directories(olp_compat_core PRIVATE include compat "${OLP_COMPAT_INCLUDE}" "${OL_PUBLIC_SOURCE}/core/include")
target_link_libraries(olp_compat_core PRIVATE olp_pvbind olp_integrity ${OLP_COMPAT_LIBS})
target_compile_options(olp_compat_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${OLP_CXX_FLAGS}>)
target_compile_definitions(olp_compat_core PRIVATE ${OLP_DEFS})
target_link_options(olp_compat_core PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- override check (run under Wine by build.sh next to the compat DLL) ------------

add_executable(olp_compat_override_test tests/compat_override_test.cpp)
target_include_directories(olp_compat_override_test PRIVATE include "${OLP_COMPAT_INCLUDE}")
target_link_libraries(olp_compat_override_test PRIVATE ${OLP_COMPAT_LIBS})
target_compile_options(olp_compat_override_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_compat_override_test PRIVATE ${OLP_DEFS})
target_link_options(olp_compat_override_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
add_dependencies(olp_compat_override_test olp_compat_core)

# ---- stand-ins are refused for every image but the fakegame ----------------------

add_executable(olp_stand_in_guard_test tests/stand_in_guard_test.cpp)
target_include_directories(olp_stand_in_guard_test PRIVATE include)
target_compile_options(olp_stand_in_guard_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_stand_in_guard_test PRIVATE ${OLP_DEFS})
target_link_options(olp_stand_in_guard_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
add_dependencies(olp_stand_in_guard_test olp_compat_core)

# ---- 1361 task-container check (public compat core over the host's core.fn.task_*) --

add_executable(olp_task_container_test tests/task_container_test.cpp hostdll/task_container.cpp)
target_include_directories(olp_task_container_test PRIVATE include hostdll)
target_link_libraries(olp_task_container_test PRIVATE olp_pvbind ${OLP_COMPAT_LIBS})
target_compile_options(olp_task_container_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_task_container_test PRIVATE ${OLP_DEFS})
target_link_options(olp_task_container_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- save folder naming check ------------------------------------------------------

add_executable(olp_save_dir_test tests/save_dir_test.cpp)
target_include_directories(olp_save_dir_test PRIVATE hostdll)
target_compile_options(olp_save_dir_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_save_dir_test PRIVATE ${OLP_DEFS})
target_link_options(olp_save_dir_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- launcher argument quoting & temp-file helper check ----------------------------

add_executable(olp_launch_util_test tests/launch_util_test.cpp)
target_include_directories(olp_launch_util_test PRIVATE launch)
target_link_libraries(olp_launch_util_test PRIVATE shell32)
target_compile_options(olp_launch_util_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_launch_util_test PRIVATE ${OLP_DEFS})
target_link_options(olp_launch_util_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- resolveGameSymbol check (run under Wine by build.sh) ------------------------------

add_executable(olp_game_symbols_test tests/game_symbols_test.cpp hostdll/game_symbols.cpp)
target_include_directories(olp_game_symbols_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_game_symbols_test PRIVATE olp_pvbind)
target_compile_options(olp_game_symbols_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_game_symbols_test PRIVATE ${OLP_DEFS})
target_link_options(olp_game_symbols_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
add_dependencies(olp_game_symbols_test olp_compat_core)

# ---- vfsRead check (run under Wine by build.sh) ----------------------------------------

add_executable(olp_vfs_read_test tests/vfs_read_test.cpp hostdll/vfs_read.cpp hostdll/game_symbols.cpp)
target_include_directories(olp_vfs_read_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_vfs_read_test PRIVATE olp_pvbind)
target_compile_options(olp_vfs_read_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_vfs_read_test PRIVATE ${OLP_DEFS})
target_link_options(olp_vfs_read_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- coreCallbacks / checkCoreFns check ------------------------------------------------

add_executable(olp_core_callbacks_test tests/core_callbacks_test.cpp hostdll/core_callbacks.cpp hostdll/game_symbols.cpp hostdll/task_container.cpp)
target_include_directories(olp_core_callbacks_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_core_callbacks_test PRIVATE olp_pvbind)
target_compile_options(olp_core_callbacks_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_core_callbacks_test PRIVATE ${OLP_DEFS})
target_link_options(olp_core_callbacks_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- mod_settings check (run under Wine by build.sh) -----------------------------------

add_executable(olp_mod_settings_test tests/mod_settings_test.cpp hostdll/mod_settings.cpp)
target_include_directories(olp_mod_settings_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/host/include"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/items"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/noname"
  "${OL_PUBLIC_SOURCE}/core/host/include")
target_link_libraries(olp_mod_settings_test PRIVATE olp_pvbind olp_pub_combat_host olp_pub_cr_seam)
target_compile_options(olp_mod_settings_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_mod_settings_test PRIVATE ${OLP_DEFS})
target_link_options(olp_mod_settings_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- inventoryPageBindings check -------------------------------------------------------

add_executable(olp_inventory_page_test tests/inventory_page_test.cpp hostdll/inventory_page.cpp)
target_include_directories(olp_inventory_page_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_inventory_page_test PRIVATE olp_pvbind)
target_compile_options(olp_inventory_page_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_inventory_page_test PRIVATE ${OLP_DEFS})
target_link_options(olp_inventory_page_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- itemGridBindings check ------------------------------------------------------------

add_executable(olp_item_grid_test tests/item_grid_test.cpp hostdll/item_grid.cpp hostdll/game_symbols.cpp)
target_include_directories(olp_item_grid_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_item_grid_test PRIVATE olp_pvbind)
target_compile_options(olp_item_grid_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_item_grid_test PRIVATE ${OLP_DEFS})
target_link_options(olp_item_grid_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- DC-4 socket and process-launch guard check -----------------------------------------------------------

add_executable(olp_image_guard_test tests/image_guard_test.cpp hostdll/image_guard.cpp)
target_include_directories(olp_image_guard_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_image_guard_test PRIVATE olp_pvbind ws2_32 shell32)
target_compile_options(olp_image_guard_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_image_guard_test PRIVATE ${OLP_DEFS})
target_link_options(olp_image_guard_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- RC-03 setAspect backend check --------------------------------------------------

add_executable(olp_render_audio_aspect_test tests/render_audio_aspect_test.cpp hostdll/render_audio_aspect.cpp)
target_include_directories(olp_render_audio_aspect_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}"
  "${OL_PUBLIC_SOURCE}/core/patching/include" "${OL_PUBLIC_SOURCE}/third_party/d2rl_pluginsdk/include")
target_link_libraries(olp_render_audio_aspect_test PRIVATE olp_pvbind olp_pub_patching)
target_compile_options(olp_render_audio_aspect_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_render_audio_aspect_test PRIVATE ${OLP_DEFS})
target_link_options(olp_render_audio_aspect_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- d2r-91923-clean runtime patch engine and .olpatch loader ----------------------

add_library(olp_clean91923 STATIC
  clean91923/clean91923_patches.cpp
  clean91923/clean91923_loader.cpp)
target_include_directories(olp_clean91923 PUBLIC clean91923 PRIVATE "${OLP_MAPPER_INCLUDE}")
target_link_libraries(olp_clean91923 PUBLIC olp_pub_mapper_core)
target_compile_options(olp_clean91923 PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_clean91923 PRIVATE ${OLP_DEFS})

add_executable(olp_clean91923_patches_test tests/clean91923_patches_test.cpp)
target_include_directories(olp_clean91923_patches_test PRIVATE "${OLP_MAPPER_INCLUDE}")
target_link_libraries(olp_clean91923_patches_test PRIVATE olp_clean91923)
target_compile_options(olp_clean91923_patches_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_clean91923_patches_test PRIVATE ${OLP_DEFS})
target_link_options(olp_clean91923_patches_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

add_executable(olp_console_debug_mode_test tests/console_debug_mode_test.cpp hostdll/console_debug_mode.cpp)
target_include_directories(olp_console_debug_mode_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}"
  "${OL_PUBLIC_SOURCE}/core/patching/include" "${OL_PUBLIC_SOURCE}/third_party/d2rl_pluginsdk/include")
target_link_libraries(olp_console_debug_mode_test PRIVATE olp_pvbind olp_pub_patching)
target_compile_options(olp_console_debug_mode_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_console_debug_mode_test PRIVATE ${OLP_DEFS})
target_link_options(olp_console_debug_mode_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

add_executable(olp_cheats_setitems_guard_test tests/cheats_setitems_guard_test.cpp hostdll/cheats_setitems_guard.cpp)
target_include_directories(olp_cheats_setitems_guard_test PRIVATE hostdll)
target_compile_options(olp_cheats_setitems_guard_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_cheats_setitems_guard_test PRIVATE ${OLP_DEFS})
target_link_options(olp_cheats_setitems_guard_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- ol_private_host.dll -----------------------------------------------------------

add_library(olp_private_host_objects OBJECT
  hostdll/host.cpp
  hostdll/core_callbacks.cpp
  hostdll/combat_core.cpp
  hostdll/mod_settings.cpp
  hostdll/game_allocator.cpp
  hostdll/game_symbols.cpp
  hostdll/inventory_page.cpp
  hostdll/item_grid.cpp
  hostdll/task_container.cpp
  hostdll/vfs_read.cpp
  hostdll/manifest_bindings.cpp
  hostdll/drivers.cpp
  hostdll/render_audio_aspect.cpp
  hostdll/console_debug_mode.cpp
  hostdll/cheats_setitems_guard.cpp
  hostdll/ui_ext_backend.cpp
  hostdll/image_guard.cpp
  hostdll/loader_config.cpp
  hostdll/site_stubs.asm)
target_include_directories(olp_private_host_objects PRIVATE include hostdll "${OLP_SDK_INCLUDE}" "${OLP_MAPPER_INCLUDE}"
  "${OL_PUBLIC_SOURCE}/core/patching/include"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/host/include" "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/combat"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/items"
  "${OL_PUBLIC_SOURCE}/compat/d2rcore/src/noname"
  "${OL_PUBLIC_SOURCE}/core/host/include"
  "${OL_PUBLIC_SOURCE}/third_party/d2rl_pluginsdk/include")
target_include_directories(olp_private_host_objects SYSTEM PRIVATE "${OL_PUBLIC_SOURCE}/third_party/tomlplusplus/include")
target_link_libraries(olp_private_host_objects PUBLIC olp_pvbind olp_integrity olp_clean91923 olp_pub_patching olp_pub_mapper_core olp_pub_combat_host olp_pub_cr_seam bcrypt dbghelp ws2_32)
target_compile_options(olp_private_host_objects PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${OLP_CXX_FLAGS}>)
target_compile_definitions(olp_private_host_objects PRIVATE ${OLP_DEFS} TOML_HEADER_ONLY=1 TOML_EXCEPTIONS=1
  TOML_ENABLE_UNRELEASED_FEATURES=0)
add_library(olp_private_host SHARED)
set_target_properties(olp_private_host PROPERTIES OUTPUT_NAME "ol_private_host")
target_link_libraries(olp_private_host PRIVATE olp_private_host_objects)
target_link_options(olp_private_host PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- OpenLoader.toml keys, and [core] crash_dumps at core.fault.end_process (whole host linked in) ----

add_executable(olp_loader_config_test tests/loader_config_test.cpp)
target_include_directories(olp_loader_config_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_loader_config_test PRIVATE olp_private_host_objects)
target_compile_options(olp_loader_config_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_loader_config_test PRIVATE ${OLP_DEFS} OLP_PINNED_MANIFEST_DIR="${OLP_PIN_MANIFEST_DIR}"
  OLP_PINNED_BINDINGS="${OLP_PIN_BINDINGS}")
target_link_options(olp_loader_config_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- pinned d2r-91923-clean inputs: host open and compat olp_set_bindings refuse tampering (whole host linked in) ----

add_executable(olp_host_integrity_test tests/host_integrity_test.cpp)
target_include_directories(olp_host_integrity_test PRIVATE include "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_host_integrity_test PRIVATE olp_private_host_objects)
target_compile_options(olp_host_integrity_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_host_integrity_test PRIVATE ${OLP_DEFS} OLP_PINNED_MANIFEST_DIR="${OLP_PIN_MANIFEST_DIR}"
  OLP_PINNED_BINDINGS="${OLP_PIN_BINDINGS}")
target_link_options(olp_host_integrity_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
add_dependencies(olp_host_integrity_test olp_compat_core)

# ---- host.fn.is_town_level detour on a synthetic predicate (whole host linked in) ----

add_executable(olp_town_level_test tests/town_level_test.cpp)
target_include_directories(olp_town_level_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_town_level_test PRIVATE olp_private_host_objects)
target_compile_options(olp_town_level_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_town_level_test PRIVATE ${OLP_DEFS})
target_link_options(olp_town_level_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- host.uiExt backend check (whole host linked in) ----

add_executable(olp_ui_ext_test tests/ui_ext_test.cpp)
target_include_directories(olp_ui_ext_test PRIVATE include hostdll "${OLP_SDK_INCLUDE}")
target_link_libraries(olp_ui_ext_test PRIVATE olp_private_host_objects)
target_compile_options(olp_ui_ext_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_ui_ext_test PRIVATE ${OLP_DEFS})
target_link_options(olp_ui_ext_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)

# ---- ExitProcess teardown hook check -----------------------------------------------

add_executable(olp_exit_teardown_test tests/exit_teardown_test.cpp)
target_include_directories(olp_exit_teardown_test PRIVATE include "${OLP_SDK_INCLUDE}")
target_compile_options(olp_exit_teardown_test PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_exit_teardown_test PRIVATE ${OLP_DEFS} OLP_PINNED_MANIFEST_DIR="${OLP_PIN_MANIFEST_DIR}"
  OLP_PINNED_BINDINGS="${OLP_PIN_BINDINGS}")
target_link_options(olp_exit_teardown_test PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
add_dependencies(olp_exit_teardown_test olp_private_host)

# ---- ol_private_launch.exe ------------------------------------------------------

add_executable(olp_private_launch
  launch/main.cpp
  "${OL_PUBLIC_SOURCE}/compat/mapper/launch/core_loader.cpp")
set_target_properties(olp_private_launch PROPERTIES OUTPUT_NAME "ol_private_launch")
target_include_directories(olp_private_launch PRIVATE include "${OLP_SDK_INCLUDE}" "${OLP_MAPPER_INCLUDE}"
  "${OL_PUBLIC_SOURCE}/compat/mapper/launch")
target_link_libraries(olp_private_launch PRIVATE olp_integrity olp_pub_mapper_core)
target_compile_options(olp_private_launch PRIVATE ${OLP_CXX_FLAGS})
target_compile_definitions(olp_private_launch PRIVATE ${OLP_DEFS})
# The hosted image (no .reloc) needs 0x140000000; Wine ignores ASLR for an exe, so the preferred base must be elsewhere too.
target_link_options(olp_private_launch PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO /BASE:0x200000000)
add_dependencies(olp_private_launch olp_compat_core olp_private_host)

# ---- bundle: the launcher folder layout ----------------------------------------

add_custom_command(TARGET olp_private_launch POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OL_PUBLIC_BUILD}/core/compose/OpenLoaderCore.dll"
          "$<TARGET_FILE_DIR:olp_private_launch>/OpenLoaderCore.dll"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OL_PUBLIC_BUILD}/compat/mapper/ol_tls_host.dll"
          "$<TARGET_FILE_DIR:olp_private_launch>/ol_tls_host.dll"
  VERBATIM)
if(EXISTS "${OL_PUBLIC_BUILD}/core/host/openloader-dump.exe")
  add_custom_command(TARGET olp_private_launch POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${OL_PUBLIC_BUILD}/core/host/openloader-dump.exe"
            "$<TARGET_FILE_DIR:olp_private_launch>/openloader-dump.exe"
    VERBATIM)
endif()
if(EXISTS "${OL_PUBLIC_SOURCE}/data/stash/openloader_stash_tab_body.json")
  add_custom_command(TARGET olp_private_launch POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:olp_private_launch>/data/stash"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${OL_PUBLIC_SOURCE}/data/stash/openloader_stash_tab_body.json"
            "$<TARGET_FILE_DIR:olp_private_launch>/data/stash/openloader_stash_tab_body.json"
    VERBATIM)
endif()

# ---- olp_parity_driver.dll (loader-parity worker driver; needs the public ol_parity seam) ----

set(OLP_PARITY_INCLUDE "${OL_PUBLIC_SOURCE}/compat/parity/include" CACHE PATH "Public compat/parity/include (ol_parity/protocol.h)")
if(EXISTS "${OLP_PARITY_INCLUDE}/ol_parity/protocol.h")
  add_library(olp_parity_driver SHARED
    parity/olp_parity_driver.cpp
    "${OL_PUBLIC_SOURCE}/compat/mapper/launch/core_loader.cpp")
  set_target_properties(olp_parity_driver PROPERTIES OUTPUT_NAME "olp_parity_driver")
  target_include_directories(olp_parity_driver PRIVATE include "${OLP_PARITY_INCLUDE}" "${OLP_SDK_INCLUDE}"
    "${OLP_MAPPER_INCLUDE}" "${OL_PUBLIC_SOURCE}/compat/mapper/launch")
  target_link_libraries(olp_parity_driver PRIVATE olp_pub_mapper_core)
  target_compile_options(olp_parity_driver PRIVATE ${OLP_CXX_FLAGS})
  target_compile_definitions(olp_parity_driver PRIVATE ${OLP_DEFS})
  target_link_options(olp_parity_driver PRIVATE /WX /DYNAMICBASE /HIGHENTROPYVA /INCREMENTAL:NO)
else()
  message(STATUS "olp_parity_driver not built: ${OLP_PARITY_INCLUDE}/ol_parity/protocol.h missing")
endif()
