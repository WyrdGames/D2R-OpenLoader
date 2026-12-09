# Contract suite of the client v1.1 strings UI service (W2-L2): TT-01..05, TT-08, TT-11,
# TT-12, UI-02, UI-12, UI-13, DT-06, WU-09, IT-16, IT-17, IT-24. The host is the fakegame
# strings_ui site (its backend half), compiled into the test. Host-neutral.
if(NOT TARGET ol_strings_ui)
  add_subdirectory("${PROJECT_SOURCE_DIR}/services/strings_ui"
                   "${CMAKE_CURRENT_BINARY_DIR}/strings_ui_service")
endif()

find_package(Threads REQUIRED)

set(ol_strings_ui_test_source "${CMAKE_CURRENT_SOURCE_DIR}/strings_ui_contract_test.cpp")
add_executable(ol_contract_strings_ui
  "${ol_strings_ui_test_source}"
  "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/strings_ui/strings_ui_site.cpp")
target_include_directories(ol_contract_strings_ui PRIVATE "${PROJECT_SOURCE_DIR}/tests/fakegame/sites/strings_ui")
target_link_libraries(ol_contract_strings_ui PRIVATE ol_strings_ui Threads::Threads)
if(TARGET ol_strings_ui_bridge)
  target_link_libraries(ol_contract_strings_ui PRIVATE ol_strings_ui_bridge)
  target_compile_definitions(ol_contract_strings_ui PRIVATE OL_STRINGS_UI_HAVE_BRIDGE=1)
endif()
target_compile_features(ol_contract_strings_ui PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(ol_contract_strings_ui PRIVATE /W4 /permissive- /utf-8)
  target_compile_definitions(ol_contract_strings_ui PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(ol_contract_strings_ui PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

if(COMMAND ol_contract_cases)
  ol_contract_cases(ol_contract_strings_ui contract.strings_ui "${ol_strings_ui_test_source}")
else()
  add_test(NAME contract.strings_ui COMMAND ol_contract_strings_ui)
  set_tests_properties(contract.strings_ui PROPERTIES LABELS "CONTRACT" TIMEOUT 120)
endif()
