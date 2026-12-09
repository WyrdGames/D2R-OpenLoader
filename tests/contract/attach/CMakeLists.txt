# Contract tests of core/attach and core/boot against doubles of the Runtime, Host and Compat lanes.
# Each executable runs under wine through run_test.py exec (label ATTACH).

add_library(ol_contract_host STATIC support/fake_host.cpp)
add_library(ol_contract_doubles STATIC support/lane_doubles.cpp)
foreach(lib ol_contract_host ol_contract_doubles)
  target_include_directories(${lib} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/support")
  target_link_libraries(${lib} PUBLIC ol_seam_headers)
  target_compile_definitions(${lib} PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    target_compile_options(${lib} PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
  endif()
  set_target_properties(${lib} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
endforeach()
target_include_directories(ol_contract_doubles PUBLIC "${CMAKE_SOURCE_DIR}/core/compose")

function(openloader_add_contract_exe target source)
  set(OL_CONTRACT_RUNNER "${CMAKE_SOURCE_DIR}/tests/fakegame/run_test.py")
  set(OL_CONTRACT_WINEPREFIX "${CMAKE_BINARY_DIR}/wineprefix")
  add_executable(${target} ${source})
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/support" "${CMAKE_SOURCE_DIR}/core/compose")
  target_link_libraries(${target} PRIVATE ol_contract_host ol_contract_doubles ol_attach_core ${ARGN})
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
    target_link_options(${target} PRIVATE /Brepro)
  endif()
  set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  add_test(
    NAME "contract.${target}"
    COMMAND "${Python3_EXECUTABLE}" "${OL_CONTRACT_RUNNER}" exec
      --exe "$<TARGET_FILE:${target}>"
      --wine-prefix "${OL_CONTRACT_WINEPREFIX}"
  )
  set_tests_properties("contract.${target}" PROPERTIES LABELS "ATTACH" TIMEOUT 120)
endfunction()

openloader_add_contract_exe(ol_contract_attach attach_tests.cpp)

# End to end through the stand-in lanes (no doubles): real manifest, real hooks, header-less image.
if(OPENLOADER_ATTACH_STANDIN)
  add_executable(ol_contract_attach_e2e e2e_tests.cpp)
  target_include_directories(ol_contract_attach_e2e PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/support" "${CMAKE_SOURCE_DIR}/core")
  target_link_libraries(ol_contract_attach_e2e PRIVATE ol_contract_host ol_attach_core ol_attach_standin ol_sha256)
  if(MSVC)
    target_compile_options(ol_contract_attach_e2e PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
    target_link_options(ol_contract_attach_e2e PRIVATE /Brepro)
  endif()
  set_target_properties(ol_contract_attach_e2e PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")
  add_test(
    NAME contract.ol_contract_attach_e2e
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/fakegame/run_test.py" exec
      --exe "$<TARGET_FILE:ol_contract_attach_e2e>"
      --wine-prefix "${CMAKE_BINARY_DIR}/wineprefix"
  )
  set_tests_properties(contract.ol_contract_attach_e2e PROPERTIES LABELS "ATTACH" TIMEOUT 120)
endif()
