# SPDX-License-Identifier: MIT
#
# openloader_add_plugin(<target> <sources...>)
#
# Creates a shared-library target for an OpenLoader plugin with the correct
# compile settings and links OpenLoader::Headers.  The plugin must export
# ol_plugin_query, ol_plugin_load and ol_plugin_unload.

function(openloader_add_plugin target)
    add_library(${target} SHARED ${ARGN})
    target_link_libraries(${target} PRIVATE OpenLoader::Headers)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        PREFIX ""
    )
    if(WIN32)
        set_target_properties(${target} PROPERTIES SUFFIX ".dll")
    else()
        set_target_properties(${target} PROPERTIES SUFFIX ".so")
    endif()
endfunction()
