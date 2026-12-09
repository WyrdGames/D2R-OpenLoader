/* SPDX-License-Identifier: MIT
 * OpenLoader local patch to Lua 5.4.7 (third_party/lua/README.md): the places of
 * the core and the string library that do work proportional to their operands
 * in one step (one VM instruction or one C call) report that work, so the
 * embedder can charge it against a CPU budget. Lua is compiled as C++ here, so
 * this has C++ linkage on both sides.
 *
 * ol_lua_charge, when set, is called with the work done or about to be done, in
 * units of about one VM instruction. It may raise a Lua error (lua_error) to stop
 * the script: every call site is one where an error can already be raised
 * (inside Protect in lvm.c, or where the operation has changed no state yet).
 * NULL (the default) leaves upstream behaviour unchanged. */
#ifndef OL_LUA_BUDGET_H
#define OL_LUA_BUDGET_H

#include <stddef.h>

struct lua_State;

extern void (*ol_lua_charge)(struct lua_State* L, size_t units);

/* Matcher steps are charged in slices of this many. */
#define OL_LUA_MATCH_SLICE 256u
/* Bytes of string work per unit. */
#define OL_LUA_BYTES_PER_UNIT 4u
/* Value moves (varargs, results, list stores) below this count are free. */
#define OL_LUA_FREE_VALUES 32

#define OL_LUA_CHARGE(L, units) \
  ((ol_lua_charge != NULL) ? ol_lua_charge((L), (size_t)(units)) : (void)0)
#define OL_LUA_BYTES(n) ((size_t)(n) / OL_LUA_BYTES_PER_UNIT)

/* Hash-chain walks (ltable.c) run where no lua_State is at hand and where an
 * error must never be raised (a table being resized, the collector looking up
 * __mode). A lookup longer than OL_LUA_FREE_CHAIN steps adds its steps to
 * ol_lua_pending instead; ol_lua_drain charges and clears it, and is called only
 * at safe points (after table-access instructions in lvm.c, and by the embedder
 * in its hook and after C calls). */
#define OL_LUA_FREE_CHAIN 8
extern thread_local size_t ol_lua_pending;
#define OL_LUA_CHAIN(steps) \
  ((void)((steps) > OL_LUA_FREE_CHAIN ? (ol_lua_pending += (size_t)(steps)) : 0))
void ol_lua_drain(struct lua_State* L);

#endif
