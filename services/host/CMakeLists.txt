# GameHooks (the game-side interface of the runtime services) and the registration
# glue for the Lifecycle, Resource, SharedEvent, Thread, Localization and
# PluginCommunication providers. Linked into ol_core.
add_library(ol_runtime_host STATIC src/runtime_services.cpp src/archives.cpp)
target_include_directories(ol_runtime_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_runtime_host PUBLIC ol_core D2RLPlugin::D2RLPlugin
    ol_runtime_impl ol_localization_service)
target_compile_options(ol_runtime_host PRIVATE /W4 /permissive- /utf-8)

# The two static libraries reference each other; the MSVC linker resolves the cycle.
target_link_libraries(ol_core PUBLIC ol_runtime_host)
add_library(openloader::runtime_services ALIAS ol_runtime_host)
