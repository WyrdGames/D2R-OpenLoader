/* SPDX-License-Identifier: MIT
 * OpenLoader local patch to Lua 5.4.7: the budget callback (ol_lua_budget.h). */
#include "ol_lua_budget.h"

void (*ol_lua_charge)(struct lua_State* L, size_t units) = NULL;

thread_local size_t ol_lua_pending = 0;

void ol_lua_drain(struct lua_State* L) {
  size_t units = ol_lua_pending;
  if (units != 0) {
    ol_lua_pending = 0;
    OL_LUA_CHARGE(L, units);
  }
}
