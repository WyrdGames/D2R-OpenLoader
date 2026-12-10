cmake_minimum_required(VERSION 3.25)

# Loader-parity worker and its seam. Off Windows only the JSON lines library, its test and the private runner exist.

function(ol_parity_warnings target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/permissive-;/EHsc;/utf-8;/Zc:__cplusplus>")
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
  endif()
endfunction()

function(ol_parity_add_test name)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES LABELS "PARITY" SKIP_RETURN_CODE 77)
endfunction()

add_library(ol_parity_jsonl STATIC src/jsonl.cpp)
target_include_directories(ol_parity_jsonl PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
ol_parity_warnings(ol_parity_jsonl)

if(OPENLOADER_BUILD_TESTS)
  add_executable(ol_parity_tests_jsonl tests/test_jsonl.cpp)
  target_link_libraries(ol_parity_tests_jsonl PRIVATE ol_parity_jsonl)
  ol_parity_warnings(ol_parity_tests_jsonl)
  ol_parity_add_test(ol_parity_tests_jsonl)

  find_package(Python3 3.11 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME ol_parity_private
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/parity/run_private_tests.py")
    set_tests_properties(ol_parity_private PROPERTIES LABELS "PARITY;PRIVATE" SKIP_RETURN_CODE 77
      ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
  endif()
endif()

if(NOT WIN32)
  return()
endif()
if(NOT MSVC)
  message(FATAL_ERROR "ol_parity_worker needs the MSVC toolchain")
endif()

enable_language(ASM_MASM)

add_library(ol_parity_lib STATIC
  src/snapshot.cpp
  src/memmap.cpp
  src/invoke.cpp
  src/invoke_x64.asm
  src/arena.cpp
  src/output.cpp
)
target_include_directories(ol_parity_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_parity_lib PUBLIC ol_parity_jsonl)
ol_parity_warnings(ol_parity_lib)

add_executable(ol_parity_worker
  src/worker_main.cpp
  src/handoff_driver.cpp
)
target_link_libraries(ol_parity_worker PRIVATE ol_parity_lib ol_mapper_core)
add_dependencies(ol_parity_worker ol_tls_host)
# A fixed base keeps the worker off the mapped image's preferred base and makes worker addresses equal across runs.
target_link_options(ol_parity_worker PRIVATE /BASE:0x200000000 /DYNAMICBASE:NO)
ol_parity_warnings(ol_parity_worker)

if(NOT OPENLOADER_BUILD_TESTS)
  return()
endif()

foreach(name IN ITEMS snapshot invoke)
  add_executable(ol_parity_tests_${name} tests/test_${name}.cpp)
  target_link_libraries(ol_parity_tests_${name} PRIVATE ol_parity_lib)
  ol_parity_warnings(ol_parity_tests_${name})
  ol_parity_add_test(ol_parity_tests_${name})
endforeach()

foreach(name IN ITEMS refcore ourscore)
  add_library(ol_parity_fake_${name} SHARED tests/fixtures/fake_${name}.cpp)
  set_target_properties(ol_parity_fake_${name} PROPERTIES OUTPUT_NAME fake_${name})
  ol_parity_warnings(ol_parity_fake_${name})
endforeach()

add_executable(ol_parity_make_fake_image
  tests/fixtures/make_fake_image.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/../mapper/tests/pe_fixture.cpp"
)
target_include_directories(ol_parity_make_fake_image PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../mapper/tests")
target_link_libraries(ol_parity_make_fake_image PRIVATE ol_mapper_core)
ol_parity_warnings(ol_parity_make_fake_image)

if(Python3_Interpreter_FOUND)
  add_test(NAME ol_parity_e2e
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e_parity.py"
      --worker "$<TARGET_FILE:ol_parity_worker>"
      --tls-host "$<TARGET_FILE:ol_tls_host>"
      --refcore "$<TARGET_FILE:ol_parity_fake_refcore>"
      --ourscore "$<TARGET_FILE:ol_parity_fake_ourscore>"
      --make-image "$<TARGET_FILE:ol_parity_make_fake_image>"
      "--wine=${CMAKE_CROSSCOMPILING_EMULATOR}")
  set_tests_properties(ol_parity_e2e PROPERTIES LABELS "PARITY" SKIP_RETURN_CODE 77
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
endif()
