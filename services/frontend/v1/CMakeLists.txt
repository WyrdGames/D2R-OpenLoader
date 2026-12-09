# Open API v1 frontend services: UI, overlay, input, frame listener.
add_library(ol_frontend_v1 STATIC
    src/ui_service.cpp
    src/overlay_service.cpp
    src/input_service.cpp
    src/frame_listener.cpp)
target_include_directories(ol_frontend_v1 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_frontend_v1 PUBLIC ol_sdk_headers)
target_compile_features(ol_frontend_v1 PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ol_frontend_v1 PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ol_frontend_v1 PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
