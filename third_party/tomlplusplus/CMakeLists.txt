add_library(tomlplusplus_headers INTERFACE)
target_include_directories(tomlplusplus_headers SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
# One configuration for every TU: mixed toml++ settings in one binary break its shared inline code.
target_compile_definitions(tomlplusplus_headers INTERFACE TOML_HEADER_ONLY=1 TOML_EXCEPTIONS=1 TOML_ENABLE_UNRELEASED_FEATURES=0)
