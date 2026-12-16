cmake_minimum_required(VERSION 3.25)
project(ol_private_bindings LANGUAGES C CXX)

set(OLP_OPENLOADER_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." CACHE PATH "D2R-OpenLoader repository root")
set(OLP_TABLE "${CMAKE_CURRENT_SOURCE_DIR}/d2r-91923-clean.toml" CACHE FILEPATH "binding table under test")
set(OLP_INVENTORY "${CMAKE_CURRENT_SOURCE_DIR}/inventory.tsv" CACHE FILEPATH "per-group name/kind inventory")
if(PROJECT_IS_TOP_LEVEL)
  set(_olp_default_coverage_out "${CMAKE_CURRENT_SOURCE_DIR}/COVERAGE.md")
else()
  set(_olp_default_coverage_out "${CMAKE_CURRENT_BINARY_DIR}/COVERAGE.md")
endif()
set(OLP_COVERAGE_OUT "${_olp_default_coverage_out}" CACHE FILEPATH "coverage report the self-test writes")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET ol_cr_seam)
  set(OPENLOADER_BUILD_TESTS OFF)
  block()
    # The public subtrees find repo-root sources through PROJECT_SOURCE_DIR.
    set(PROJECT_SOURCE_DIR "${OLP_OPENLOADER_ROOT}")
    foreach(dir IN ITEMS third_party/tomlplusplus services/gamedata/mpq compat/d2rcore)
      add_subdirectory("${OLP_OPENLOADER_ROOT}/${dir}" "${CMAKE_BINARY_DIR}/openloader/${dir}" EXCLUDE_FROM_ALL)
    endforeach()
  endblock()
  # pluginsdk resolves its SDK include against CMAKE_SOURCE_DIR, which CMake resets to this project in every directory.
  target_include_directories(ol_cr_pluginsdk PRIVATE "${OLP_OPENLOADER_ROOT}/third_party/d2rl_pluginsdk/include")
endif()

add_library(ol_private_bindings STATIC
  src/bindings.cpp
  src/toml_subset.cpp
)
target_include_directories(ol_private_bindings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_private_bindings PUBLIC ol_cr_seam)

set(_olp_targets ol_private_bindings)
if(PROJECT_IS_TOP_LEVEL OR OPENLOADER_BUILD_TESTS)
  add_executable(ol_private_bindings_selftest tests/selftest.cpp)
  target_link_libraries(ol_private_bindings_selftest PRIVATE ol_private_bindings ol_compat_core)
  list(APPEND _olp_targets ol_private_bindings_selftest)
endif()

foreach(tgt IN LISTS _olp_targets)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /W4 /WX /utf-8 /permissive- /EHsc /Zc:__cplusplus)
  else()
    target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
    if(OPENLOADER_CR_SANITIZE)
      target_compile_options(${tgt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
      target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endforeach()

if(PROJECT_IS_TOP_LEVEL)
  enable_testing()
endif()
if(TARGET ol_private_bindings_selftest)
  add_test(NAME ol_private_bindings_selftest
    COMMAND ol_private_bindings_selftest --toml "${OLP_TABLE}" --inventory "${OLP_INVENTORY}" --coverage-out "${OLP_COVERAGE_OUT}")
endif()
