# SPDX-License-Identifier: MIT
add_executable(oop_contract_tests oop_contract_tests.cpp)
target_link_libraries(oop_contract_tests PRIVATE OpenLoader::Headers)
set_target_properties(oop_contract_tests PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
add_test(NAME oop_contract_tests COMMAND oop_contract_tests)
