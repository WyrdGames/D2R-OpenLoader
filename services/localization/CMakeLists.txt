# Localization service provider (id 14).
add_library(ol_localization_service STATIC src/localization_service.cpp)
target_include_directories(ol_localization_service PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_localization_service PUBLIC ol_runtime_host ol_core D2RLPlugin::D2RLPlugin)
target_compile_options(ol_localization_service PRIVATE /W4 /permissive- /utf-8)
