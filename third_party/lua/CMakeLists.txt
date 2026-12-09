# SPDX-License-Identifier: MIT
# Lua 5.4.7 (MIT, Lua.org, PUC-Rio), vendored with one local patch (budget charging
# in lstrlib.c, lvm.c, ltable.c, ltm.c and ldo.c; README.md). Only the core and the
# base, coroutine, string, table, math and utf8 libraries are compiled: io, os,
# package (loadlib), debug and linit are left out on purpose (README.md).
set(ol_lua_core
  lapi.c lcode.c lctype.c ldebug.c ldo.c ldump.c lfunc.c lgc.c llex.c lmem.c lobject.c
  lopcodes.c lparser.c lstate.c lstring.c ltable.c ltm.c lundump.c lvm.c lzio.c
  lauxlib.c lbaselib.c lcorolib.c lstrlib.c ltablib.c lmathlib.c lutf8lib.c)
list(TRANSFORM ol_lua_core PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/src/")
# OpenLoader local patch: the budget callback (README.md).
list(APPEND ol_lua_core "${CMAKE_CURRENT_SOURCE_DIR}/openloader/ol_lua_budget.c")

# Compiled as C++ (an upstream-supported mode, ldo.c LUAI_THROW): a Lua error
# unwinds as a C++ exception, so destructors of C++ bindings run instead of being
# skipped by longjmp. Consumers include <lua.h> without an extern "C" wrapper.
set_source_files_properties(${ol_lua_core} PROPERTIES LANGUAGE CXX)
add_library(ol_lua STATIC ${ol_lua_core})
add_library(openloader::lua ALIAS ol_lua)
target_include_directories(ol_lua SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
                                                 "${CMAKE_CURRENT_SOURCE_DIR}/openloader")
set_target_properties(ol_lua PROPERTIES LINKER_LANGUAGE CXX POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(ol_lua PRIVATE /W0 /utf-8 /EHsc)
  target_compile_definitions(ol_lua PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  # Vendored upstream code: warnings are the upstream's, not ours.
  target_compile_options(ol_lua PRIVATE -w)
  if(NOT WIN32)
    target_link_libraries(ol_lua PUBLIC m)
  endif()
endif()
