# SPDX-License-Identifier: MIT
# find_package(OpenLoader) config file.
#
# Provides:
#   OpenLoader::Headers    - INTERFACE target for the C and C++20 OOP SDK headers
#   openloader_add_plugin  - helper function (see openloader_add_plugin.cmake)

cmake_minimum_required(VERSION 3.25)

get_filename_component(_OL_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

if(NOT TARGET OpenLoader::Headers)
    add_library(OpenLoader::Headers INTERFACE IMPORTED)
    set_target_properties(OpenLoader::Headers PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_OL_SDK_DIR}/include"
    )
endif()

include("${CMAKE_CURRENT_LIST_DIR}/openloader_add_plugin.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/OpenLoaderConfigVersion.cmake" OPTIONAL)

set(OpenLoader_FOUND TRUE)
