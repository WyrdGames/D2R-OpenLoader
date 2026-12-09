# SPDX-License-Identifier: MIT
# Loads the reference samples as real shared libraries: samples/gameplay into
# server_ref, samples/client into a stub client core. Added by
# tests/conformance/gameplay (POSIX: the libraries are dlopen()ed).

if(TARGET sample_gameplay)
  ol_gameplay_test(ol_contract_runner_server_ref_tests runner_server_ref_test.cpp)
  target_compile_definitions(ol_contract_runner_server_ref_tests PRIVATE
    SAMPLE_GAMEPLAY_PATH="$<TARGET_FILE:sample_gameplay>")
  add_dependencies(ol_contract_runner_server_ref_tests sample_gameplay)
  ol_gameplay_cases(ol_contract_runner_server_ref_tests contract.runner_server_ref
                    "${CMAKE_CURRENT_SOURCE_DIR}/runner_server_ref_test.cpp")
endif()

if(TARGET sample_client_hud)
  add_executable(ol_contract_client_hud_tests client_hud_test.cpp)
  target_link_libraries(ol_contract_client_hud_tests PRIVATE OpenLoader::Headers ${CMAKE_DL_LIBS})
  target_compile_features(ol_contract_client_hud_tests PRIVATE cxx_std_20)
  target_compile_options(ol_contract_client_hud_tests PRIVATE -Wall -Wextra -Wshadow -Werror)
  target_compile_definitions(ol_contract_client_hud_tests PRIVATE
    SAMPLE_CLIENT_HUD_PATH="$<TARGET_FILE:sample_client_hud>")
  add_dependencies(ol_contract_client_hud_tests sample_client_hud)
  ol_gameplay_cases(ol_contract_client_hud_tests contract.client_hud
                    "${CMAKE_CURRENT_SOURCE_DIR}/client_hud_test.cpp")
endif()
