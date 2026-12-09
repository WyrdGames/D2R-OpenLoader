# The boot contract tests share the doubles and the runner of tests/contract/attach.
if(NOT TARGET ol_contract_host)
  add_subdirectory("${CMAKE_SOURCE_DIR}/tests/contract/attach" "${CMAKE_BINARY_DIR}/tests/contract/attach")
endif()
openloader_add_contract_exe(ol_contract_boot "${CMAKE_CURRENT_SOURCE_DIR}/boot_tests.cpp")
target_include_directories(ol_contract_boot PRIVATE "${CMAKE_SOURCE_DIR}/tests/contract/attach")
