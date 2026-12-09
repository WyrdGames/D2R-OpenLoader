# SPDX-License-Identifier: MIT
add_executable(oop_contract_tests oop_contract_tests.cpp)
target_link_libraries(oop_contract_tests PRIVATE OpenLoader::Headers)
set_target_properties(oop_contract_tests PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
add_test(NAME oop_contract_tests COMMAND oop_contract_tests)

# OOP v1.1 net wrappers: no exceptions and no RTTI needed.
add_executable(oop_net_v1_1_contract_tests net_v1_1_contract_tests.cpp)
target_link_libraries(oop_net_v1_1_contract_tests PRIVATE OpenLoader::Headers)
set_target_properties(oop_net_v1_1_contract_tests PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
if(MSVC)
  target_compile_options(oop_net_v1_1_contract_tests PRIVATE /W4 /WX /permissive- /utf-8 /GR- /EHs-c-)
  target_compile_definitions(oop_net_v1_1_contract_tests PRIVATE _HAS_EXCEPTIONS=0)
else()
  target_compile_options(oop_net_v1_1_contract_tests PRIVATE -Wall -Wextra -Wshadow -Werror -fno-exceptions -fno-rtti)
endif()
add_test(NAME oop_net_v1_1_contract_tests COMMAND oop_net_v1_1_contract_tests)
