# Rendering, camera and audio service (client v1.1, W2-L4): ol_render_api and
# ol_audio_api backed by the host's ol_render_audio_backend.
#
# Added by the root build (Windows targets). It also configures on its own
# (cmake -S services/render_audio) so the contract suite builds and runs on any
# platform: the service and the suite need only the SDK headers.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.25)
  project(OpenLoaderRenderAudio LANGUAGES C CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  include(CTest)
  set(OL_RA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  add_library(ol_render_audio_sdk_headers INTERFACE)
  target_include_directories(ol_render_audio_sdk_headers INTERFACE "${OL_RA_ROOT}/sdk/include")
  set(OL_RA_HEADERS ol_render_audio_sdk_headers)
else()
  set(OL_RA_ROOT "${PROJECT_SOURCE_DIR}")
  set(OL_RA_HEADERS ol_sdk_headers)
endif()

find_package(Threads REQUIRED)

add_library(ol_render_audio STATIC src/render_audio_service.cpp)
add_library(openloader::render_audio ALIAS ol_render_audio)
target_include_directories(ol_render_audio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_render_audio PUBLIC ${OL_RA_HEADERS})
target_compile_features(ol_render_audio PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_render_audio PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_render_audio PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

if(BUILD_TESTING)
  set(OL_RA_TEST_SOURCE "${OL_RA_ROOT}/tests/contract/render_audio/render_audio_contract_test.cpp")
  add_executable(ol_contract_render_audio
    "${OL_RA_TEST_SOURCE}"
    "${OL_RA_ROOT}/tests/contract/render_audio/fake_backend.cpp"
    "${OL_RA_ROOT}/tests/fakegame/sites/render_audio/render_audio_site.cpp")
  target_link_libraries(ol_contract_render_audio PRIVATE ol_render_audio Threads::Threads)
  if(MSVC)
    target_compile_options(ol_contract_render_audio PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(ol_contract_render_audio PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(ol_contract_render_audio PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()

  # One CTest test per case of the suite's {"name", test_fn} table.
  file(STRINGS "${OL_RA_TEST_SOURCE}" ol_ra_lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  set(ol_ra_count 0)
  foreach(line IN LISTS ol_ra_lines)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" ol_ra_case "${line}")
    add_test(NAME contract.render_audio.${ol_ra_case} COMMAND ol_contract_render_audio ${ol_ra_case})
    set_tests_properties(contract.render_audio.${ol_ra_case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
    math(EXPR ol_ra_count "${ol_ra_count} + 1")
  endforeach()
  if(ol_ra_count EQUAL 0)
    message(FATAL_ERROR "render_audio: no test cases found in ${OL_RA_TEST_SOURCE}")
  endif()
endif()
