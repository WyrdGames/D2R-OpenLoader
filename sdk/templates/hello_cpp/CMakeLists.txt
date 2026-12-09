# SPDX-License-Identifier: MIT
# Template: minimal C++20 OOP plugin.
# Copy this directory and rename MyPlugin.
cmake_minimum_required(VERSION 3.25)
project(my_plugin LANGUAGES CXX)
find_package(OpenLoader REQUIRED)
openloader_add_plugin(my_plugin main.cpp)
