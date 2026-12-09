# Contract tests for core/guards.  Standalone: no Windows deps, runs natively on Linux.
# guard_settings.cpp is the host-neutral [guards] parser of core/boot, compiled in so the tests need no Windows.
add_executable(ol_contract_guards guards_tests.cpp "${CMAKE_SOURCE_DIR}/core/boot/src/guard_settings.cpp")
target_include_directories(ol_contract_guards PRIVATE
  "${CMAKE_SOURCE_DIR}/core/guards/include"
  "${CMAKE_SOURCE_DIR}/core/boot/include"
  "${CMAKE_SOURCE_DIR}/core/boot/src"
  "${CMAKE_SOURCE_DIR}/sdk/include"
  "${CMAKE_SOURCE_DIR}/core/include"
)
target_link_libraries(ol_contract_guards PRIVATE ol_guards_core tomlplusplus_headers)
target_compile_features(ol_contract_guards PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(ol_contract_guards PRIVATE /W4 /permissive- /EHsc /Brepro /utf-8 /Zc:__cplusplus)
else()
  target_compile_options(ol_contract_guards PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
add_test(NAME contract.guards COMMAND ol_contract_guards)
set_tests_properties(contract.guards PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
