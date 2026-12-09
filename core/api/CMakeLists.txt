# Open API v1 dispatch: ol_core_api table, detail store, events, service leases.
add_library(ol_api STATIC
    src/detail_store.cpp
    src/event_dispatch.cpp
    src/service_lease.cpp
    src/ol_dispatch.cpp
)
add_library(openloader::api ALIAS ol_api)
target_include_directories(ol_api PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/sdk/include"
)
target_compile_definitions(ol_api PRIVATE $<$<BOOL:${MSVC}>:_CRT_SECURE_NO_WARNINGS>)
if(MSVC)
    target_compile_options(ol_api PRIVATE /W4 /permissive- /utf-8)
endif()
