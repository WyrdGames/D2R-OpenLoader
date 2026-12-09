# Frontend services: provider base and aggregate registration. Panel, Widget, Overlay
# and Input are built from their own subdirectories, Network and Http from services/net.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/frontend.cmake")

add_library(ol_frontend_common STATIC src/common.cpp)
target_include_directories(ol_frontend_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_frontend_common PUBLIC ol_core)
target_compile_options(ol_frontend_common PRIVATE ${OPENLOADER_FRONTEND_CXX_OPTIONS})

add_library(ol_frontend_services STATIC src/frontend.cpp)
target_link_libraries(ol_frontend_services PUBLIC ol_frontend_common
    ol_frontend_network ol_frontend_http ol_frontend_input ol_frontend_panel
    ol_frontend_widget ol_frontend_overlay ol_gamedata)
target_compile_options(ol_frontend_services PRIVATE ${OPENLOADER_FRONTEND_CXX_OPTIONS})
target_link_libraries(ol_core PRIVATE ol_frontend_services)
