# Open API v1 localization service: lookupKey [TT-09], registerStrings [TT-10].
add_library(ol_localization_v1 STATIC
    src/localization_v1.cpp)
target_include_directories(ol_localization_v1 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_localization_v1 PUBLIC ol_sdk_headers)
target_compile_features(ol_localization_v1 PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_localization_v1 PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_localization_v1 PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
