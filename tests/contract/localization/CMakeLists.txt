# Localization contract tests: TT-09, TT-10 rollback.
add_executable(localization_contract_test
    localization_contract_test.cpp
    ${CMAKE_SOURCE_DIR}/services/localization/v1/src/localization_v1.cpp)
target_include_directories(localization_contract_test PRIVATE
    ${CMAKE_SOURCE_DIR}/sdk/include
    ${CMAKE_SOURCE_DIR}/services/localization/v1/include)
target_compile_features(localization_contract_test PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(localization_contract_test PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(localization_contract_test PRIVATE -Wall -Wextra -Wshadow -Werror)
    target_link_options(localization_contract_test PRIVATE -fsanitize=address,undefined)
    target_compile_options(localization_contract_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME localization_contract COMMAND localization_contract_test)
