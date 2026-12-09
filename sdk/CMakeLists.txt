# SPDX-License-Identifier: MIT
# The public SDK headers (C11 and C++20) as an in-tree INTERFACE target.
# ol_sdk_headers is what the Open API v1 service libraries link; OpenLoader::Headers
# is the same target under the name find_package(OpenLoader) gives out-of-tree plugins.
add_library(ol_sdk_headers INTERFACE)
target_include_directories(ol_sdk_headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_library(OpenLoader::Headers ALIAS ol_sdk_headers)
