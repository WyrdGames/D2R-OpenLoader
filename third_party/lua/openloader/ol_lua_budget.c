/* SPDX-License-Identifier: MIT
 * OpenLoader local patch to Lua 5.4.7: the budget callback (ol_lua_budget.h). */
#include "ol_lua_budget.h"

void (*ol_lua_charge)(struct lua_State* L, size_t units) = NULL;
