# SPDX-License-Identifier: LGPL-3.0-or-later
# X6 contract validator: compile-time check that every gameplay area header
# compiles cleanly in both C11 and C++20, and that struct layouts match.
add_executable(x6_validate x6_validate.cpp)
target_include_directories(x6_validate PRIVATE "${CMAKE_SOURCE_DIR}/sdk/include")
set_target_properties(x6_validate PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
add_test(NAME x6_validate COMMAND x6_validate)
