# SPDX-License-Identifier: MIT
# Template: minimal C plugin.
# Copy this directory and rename MY_PLUGIN_NAME.
cmake_minimum_required(VERSION 3.25)
project(my_plugin LANGUAGES C)
find_package(OpenLoader REQUIRED)
openloader_add_plugin(my_plugin main.c)
