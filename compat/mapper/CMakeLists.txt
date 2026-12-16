cmake_minimum_required(VERSION 3.25)

# When built standalone (not from root), provide a project() and find deps.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(ol_mapper LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(OPENLOADER_BUILD_TESTS ON)

  set(OL_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  if(NOT TARGET tomlplusplus_headers AND EXISTS "${OL_REPO_ROOT}/third_party/tomlplusplus/CMakeLists.txt")
    add_subdirectory("${OL_REPO_ROOT}/third_party/tomlplusplus" "${CMAKE_BINARY_DIR}/tomlplusplus")
  endif()
  set(OL_SDK_INCLUDE "${OL_REPO_ROOT}/sdk/include")
else()
  set(OL_REPO_ROOT "${CMAKE_SOURCE_DIR}")
  set(OL_SDK_INCLUDE "${CMAKE_SOURCE_DIR}/sdk/include")
endif()

include(CTest)

# ── ol_mapper_core: portable PE64 parser/validator/relocation/image-guard ─────

add_library(ol_mapper_core STATIC
  src/pe_validate.cpp
  src/relocations.cpp
  src/tls.cpp
  src/imports.cpp
  src/exit_hook.cpp
  src/cmdline_hook.cpp
  src/image_guard.cpp
  src/sha256.cpp
  src/cli.cpp
  src/game_data.cpp
  src/preflight.cpp
  src/handoff.cpp
  src/log.cpp
)

target_include_directories(ol_mapper_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ol_mapper_core PUBLIC cxx_std_20)

if(TARGET tomlplusplus_headers)
  target_link_libraries(ol_mapper_core PRIVATE tomlplusplus_headers)
endif()

if(MSVC)
  target_compile_options(ol_mapper_core PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)
  target_compile_definitions(ol_mapper_core PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(ol_mapper_core PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()

# Windows-gated mapper implementation (links into the library on Windows).
if(WIN32)
  target_sources(ol_mapper_core PRIVATE
    src/mapper.cpp
    src/image_file.cpp
    src/process_identity.cpp
    src/static_tls.cpp
    src/launch_env.cpp
  )
endif()

# ── ol_tls_host: no-CRT DLL whose static TLS block carries the mapped image's TLS ──

if(WIN32)
  add_library(ol_tls_host SHARED tls_host/ol_tls_host.cpp)
  target_include_directories(ol_tls_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  if(MSVC)
    target_compile_options(ol_tls_host PRIVATE /W4 /WX /permissive- /GS- /Zl /utf-8)
    target_link_options(ol_tls_host PRIVATE /NODEFAULTLIB /ENTRY:ol_tls_host_entry)
    # __try needs __C_specific_handler; with no CRT it comes from ntdll, which the SDK import library lacks.
    set(OL_NTDLL_SEH_LIB "${CMAKE_CURRENT_BINARY_DIR}/ntdll_seh.lib")
    add_custom_command(
      OUTPUT "${OL_NTDLL_SEH_LIB}"
      COMMAND "${CMAKE_AR}" /nologo /machine:x64
              "/def:${CMAKE_CURRENT_SOURCE_DIR}/tls_host/ntdll_seh.def" "/out:${OL_NTDLL_SEH_LIB}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tls_host/ntdll_seh.def"
      VERBATIM)
    add_custom_target(ol_ntdll_seh_lib DEPENDS "${OL_NTDLL_SEH_LIB}")
    add_dependencies(ol_tls_host ol_ntdll_seh_lib)
    target_link_libraries(ol_tls_host PRIVATE "${OL_NTDLL_SEH_LIB}")
  else()
    message(FATAL_ERROR "ol_tls_host needs the MSVC toolchain")
  endif()
endif()

# ── ol_mapper_launch: Windows-gated host launcher ────────────────────────────

if(WIN32)
  add_executable(ol_mapper_launch
    launch/main.cpp
    launch/core_loader.cpp
  )

  target_link_libraries(ol_mapper_launch PRIVATE ol_mapper_core)
  add_dependencies(ol_mapper_launch ol_tls_host)

  target_include_directories(ol_mapper_launch PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/launch"
    "${OL_SDK_INCLUDE}"
  )

  target_compile_features(ol_mapper_launch PRIVATE cxx_std_20)

  if(MSVC)
    target_compile_options(ol_mapper_launch PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)
    target_compile_definitions(ol_mapper_launch PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
endif()

# ── ol_mapper_tests ──────────────────────────────────────────────────────────

if(OPENLOADER_BUILD_TESTS)
  add_executable(ol_mapper_tests
    tests/test_main.cpp
    tests/crash_report.cpp
    tests/pe_fixture.cpp
    tests/test_pe_validate.cpp
    tests/test_relocations.cpp
    tests/test_image_guard.cpp
    tests/test_cli.cpp
    tests/test_core_loader.cpp
    launch/core_loader.cpp
    tests/test_game_data.cpp
    tests/test_preflight.cpp
    tests/test_imports.cpp
    tests/test_mapping.cpp
    tests/test_image_view.cpp
    tests/test_identity.cpp
    tests/test_cmdline_hook.cpp
    tests/test_exceptions.cpp
    tests/test_tls.cpp
    tests/test_integration.cpp
  )

  target_link_libraries(ol_mapper_tests PRIVATE ol_mapper_core)
  if(WIN32)
    add_dependencies(ol_mapper_tests ol_tls_host)
    target_link_libraries(ol_mapper_tests PRIVATE dbghelp shell32)
  endif()

  target_include_directories(ol_mapper_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/launch"
    "${OL_SDK_INCLUDE}"
  )

  target_compile_features(ol_mapper_tests PRIVATE cxx_std_20)

  if(MSVC)
    target_compile_options(ol_mapper_tests PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)
    target_compile_definitions(ol_mapper_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(ol_mapper_tests PRIVATE
      -Wall -Wextra -Wshadow -Werror -pedantic
    )
    target_compile_options(ol_mapper_tests PRIVATE
      -fsanitize=address,undefined
    )
    target_link_options(ol_mapper_tests PRIVATE
      -fsanitize=address,undefined
    )
  endif()

  add_test(NAME ol_mapper_tests COMMAND ol_mapper_tests)
  set_tests_properties(ol_mapper_tests PROPERTIES LABELS "MAPPER")

  add_executable(ol_mapper_exit_hook_tests
    tests/test_exit_hook.cpp
    tests/pe_fixture.cpp
  )

  target_link_libraries(ol_mapper_exit_hook_tests PRIVATE ol_mapper_core)
  target_include_directories(ol_mapper_exit_hook_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
  )
  target_compile_features(ol_mapper_exit_hook_tests PRIVATE cxx_std_20)

  if(MSVC)
    target_compile_options(ol_mapper_exit_hook_tests PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)
    target_compile_definitions(ol_mapper_exit_hook_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(ol_mapper_exit_hook_tests PRIVATE
      -Wall -Wextra -Wshadow -Werror -pedantic
      -fsanitize=address,undefined
    )
    target_link_options(ol_mapper_exit_hook_tests PRIVATE
      -fsanitize=address,undefined
    )
  endif()

  add_test(NAME ol_mapper_exit_hook_tests COMMAND ol_mapper_exit_hook_tests)
  set_tests_properties(ol_mapper_exit_hook_tests PROPERTIES LABELS "MAPPER")

  if(WIN32)
    add_executable(ol_mapper_first_run_e2e_tests
      tests/test_first_run_e2e.cpp
      tests/pe_fixture.cpp
    )

    target_link_libraries(ol_mapper_first_run_e2e_tests PRIVATE ol_mapper_core)
    add_dependencies(ol_mapper_first_run_e2e_tests ol_mapper_launch)
    target_include_directories(ol_mapper_first_run_e2e_tests PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )
    target_compile_features(ol_mapper_first_run_e2e_tests PRIVATE cxx_std_20)

    if(MSVC)
      target_compile_options(ol_mapper_first_run_e2e_tests PRIVATE /W4 /WX /permissive- /EHsc /utf-8 /Zc:__cplusplus)
      target_compile_definitions(ol_mapper_first_run_e2e_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()

    add_test(NAME ol_mapper_first_run_e2e_tests
      COMMAND ol_mapper_first_run_e2e_tests $<TARGET_FILE:ol_mapper_launch> ${OL_REPO_ROOT}/tools/release)
    set_tests_properties(ol_mapper_first_run_e2e_tests PROPERTIES LABELS "MAPPER" TIMEOUT 900)
  endif()
endif()
