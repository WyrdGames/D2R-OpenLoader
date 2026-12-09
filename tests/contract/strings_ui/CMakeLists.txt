# Contract suite of the client v1.1 strings UI service (W2-L2): TT-01..05, TT-08, TT-11,
# TT-12, UI-02, UI-12, UI-13, DT-06, WU-09, IT-16, IT-17, IT-24. The host is the fakegame
# strings_ui site (its backend half), compiled into the test. Host-neutral.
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
ol_contract_strict(ol_contract_strings_ui)
ol_contract_cases(ol_contract_strings_ui contract.strings_ui "${ol_strings_ui_test_source}")
