cmake_minimum_required(VERSION 3.25)

# ── Seam: binding registry and export table shared by every group ────────────

add_library(ol_cr_seam STATIC
  src/d2rcore_seam.cpp
  src/d2rcore_record.cpp
  src/d2rcore_fallback.cpp
)

target_link_libraries(ol_cr_seam PRIVATE ${CMAKE_DL_LIBS})

target_include_directories(ol_cr_seam PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ol_cr_seam PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_seam PRIVATE /W4 /WX)
else()
  target_compile_options(ol_cr_seam PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

# ── The sixteen export groups ────────────────────────────────────────────────

set(OL_CR_GROUPS
  stash
  handoff
  pluginsdk
  kernel32
  widestats
  saves
  tables
  combat
  items
  frontend
  network
  ui
  console
  world
  other
  noname
)

foreach(group IN LISTS OL_CR_GROUPS)
  add_subdirectory("src/${group}")
endforeach()

add_subdirectory(host)

# ── ol_compat_core: every group plus ol_cr_register_all() ────────────────────

add_library(ol_compat_core STATIC
  src/compose/compose.cpp
)

set_target_properties(ol_compat_core PROPERTIES OUTPUT_NAME "OpenLoaderCompatCore")

target_link_libraries(ol_compat_core PUBLIC ol_cr_seam)
foreach(group IN LISTS OL_CR_GROUPS)
  target_link_libraries(ol_compat_core PUBLIC "ol_cr_${group}")
endforeach()

target_compile_features(ol_compat_core PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_compat_core PRIVATE /W4 /WX)
else()
  target_compile_options(ol_compat_core PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()

# OpenLoader's own placeholder UnitDefinition for shared-stash tab bodies, under the data dir next to the core.
add_custom_command(TARGET ol_compat_core POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/../../data/stash/openloader_stash_tab_body.json"
          "$<TARGET_FILE_DIR:ol_compat_core>/data/stash/openloader_stash_tab_body.json"
)

if(OPENLOADER_BUILD_TESTS)
  add_subdirectory(tests)
endif()

# ── Shared flags for every target under compat/d2rcore ───────────────────────
#
# Sanitizers are applied to every library and executable here, or to none:
# an instrumented static library cannot link into an executable built
# without the sanitizer runtime.

if(NOT MSVC AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(_ol_cr_sanitize_default ON)
else()
  set(_ol_cr_sanitize_default OFF)
endif()
option(OPENLOADER_CR_SANITIZE
  "Build compat/d2rcore with AddressSanitizer and UndefinedBehaviorSanitizer"
  ${_ol_cr_sanitize_default})

function(ol_cr_collect_targets dir out_var)
  get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
  get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(sub IN LISTS subdirs)
    ol_cr_collect_targets("${sub}" sub_targets)
    list(APPEND targets ${sub_targets})
  endforeach()
  set(${out_var} ${targets} PARENT_SCOPE)
endfunction()

ol_cr_collect_targets("${CMAKE_CURRENT_SOURCE_DIR}" _ol_cr_targets)
list(REMOVE_DUPLICATES _ol_cr_targets)

foreach(tgt IN LISTS _ol_cr_targets)
  get_target_property(_type ${tgt} TYPE)
  if(NOT _type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|EXECUTABLE)$")
    continue()
  endif()
  if(MSVC)
    target_compile_options(${tgt} PRIVATE
      /W4 /utf-8
      $<$<COMPILE_LANGUAGE:CXX>:/permissive->
      $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
      $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
    )
    target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS)
  elseif(OPENLOADER_CR_SANITIZE AND NOT _type STREQUAL "SHARED_LIBRARY")
    target_compile_options(${tgt} PRIVATE
      -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
    )
    if(_type STREQUAL "EXECUTABLE")
      target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endforeach()
