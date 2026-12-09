# SPDX-License-Identifier: MIT
# Sample plugins — each is a self-contained shared library.

include("${CMAKE_SOURCE_DIR}/sdk/cmake/openloader_add_plugin.cmake")

if(NOT TARGET OpenLoader::Headers)
    add_library(OpenLoader::Headers INTERFACE IMPORTED)
    set_target_properties(OpenLoader::Headers PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/sdk/include"
    )
endif()

add_subdirectory(hello_c)
add_subdirectory(hello_oop)
add_subdirectory(chained_hook)
add_subdirectory(worker)
add_subdirectory(console)
add_subdirectory(messaging)
add_subdirectory(overlay)
add_subdirectory(data_table)
add_subdirectory(vfs)
add_subdirectory(gameplay)
