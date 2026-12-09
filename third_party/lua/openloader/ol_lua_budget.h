/* SPDX-License-Identifier: MIT
 * OpenLoader local patch to Lua 5.4.7 (third_party/lua/README.md): the pattern
 * matcher of lstrlib.c reports its work so the embedder can charge it against a
 * CPU budget. Lua is compiled as C++ here, so this has C++ linkage on both sides.
 *
 * ol_lua_match_charge, when set, is called every OL_LUA_MATCH_SLICE matcher steps
 * (a step is one entry of the matcher loop or one repetition scanned) with the
 * number of steps done. It may raise a Lua error (luaL_error) to stop the match;
 * the matcher holds no resources, so unwinding from it is safe. */
#ifndef OL_LUA_BUDGET_H
#define OL_LUA_BUDGET_H

#include <stddef.h>

struct lua_State;

#define OL_LUA_MATCH_SLICE 256u

extern void (*ol_lua_match_charge)(struct lua_State* L, size_t steps);

#endif
