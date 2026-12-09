# third_party/lua

Lua 5.4.7, the reference implementation from Lua.org (PUC-Rio), vendored with one
local patch, budget charging in five core and library files (below).

- **License:** MIT (`LICENSE`, the notice from `src/lua.h`). SPDX: `MIT`.
- **Upstream:** https://www.lua.org/ftp/lua-5.4.7.tar.gz
- **Archive SHA-256:** `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`
- **What is here:** every file of the archive's `src/` directory except the stand-alone
  interpreter and compiler front ends (`lua.c`, `luac.c`) and the upstream `Makefile`.
  Only `src/lstrlib.c`, `src/lvm.c`, `src/ltable.c`, `src/ltm.c` and `src/ldo.c` are
  changed; `openloader/ol_lua_budget.h` and `openloader/ol_lua_budget.c` are ours.

## What is built

`CMakeLists.txt` builds the static library `ol_lua` (alias `openloader::lua`) from the
core and these standard libraries only: base, coroutine, string, table, math, utf8.
`liolib.c`, `loslib.c`, `loadlib.c`, `ldblib.c` and `linit.c` stay in the tree for an
exact upstream comparison but are **not compiled**: no `io`, `os`, `package` (and so no
`package.loadlib`) or `debug` library exists in any OpenLoader Lua state. The
`openloader-lua` plugin opens the libraries it wants one by one; the pushed-UI sandbox
removes further functions (docs/design/lua-ui-push.md section 5).

The library is compiled **as C++** (Lua's own supported mode: `LUAI_THROW` in `ldo.c`
uses `throw`/`catch`), so a Lua error unwinds C++ frames of the bindings properly.
Code that uses it includes `<lua.h>`, `<lauxlib.h>` and `<lualib.h>` directly, without
an `extern "C"` wrapper (not `lua.hpp`).

Only `openloader-lua` (`plugins/openloader-lua/`) links it.

## Local patch: work proportional to an operand is charged

Several parts of Lua do work that grows with an operand inside one VM instruction or
one C call, where the count hook never fires: the pattern matcher, plain `find`,
string comparison and concatenation, varargs, multiple results, list stores,
metatable chains, table iteration, hash-chain walks and rehashing. A script could
repeat such a step
and run far beyond any instruction budget. The patch reports that work through the
function pointer `ol_lua_charge` (`openloader/ol_lua_budget.h`, defined in
`openloader/ol_lua_budget.c`, which CMake compiles with the core), in units of about
one VM instruction. It is NULL by default, which leaves upstream behaviour unchanged
(apart from the linear `reinsert` below, which produces the same table).
`openloader-lua` sets it and charges the running call's budget, raising the budget
error when it runs out. Every call site is a point where an error can already be
raised (inside `Protect` in `lvm.c`, or before the operation has changed any state).

Hash-chain walks are the exception: table lookups take no `lua_State` and also run
where no error may be raised (a table being resized, the collector reading
`__mode`). A lookup that walks more than `OL_LUA_FREE_CHAIN` (8) steps adds them to
the thread-local `ol_lua_pending` and never raises; `ol_lua_drain` charges it at safe
points: after every table-access instruction, in each step of a metatable chain,
and (in `openloader-lua`) in the count hook, in every charge and after every
wrapped C call.

Every changed line is marked `OpenLoader local patch`:

| File | Function | What is charged |
|---|---|---|
| `src/lstrlib.c` | top | `#include "ol_lua_budget.h"` |
| `src/lstrlib.c` | `MatchState` | new field `ol_steps`, steps not yet charged |
| `src/lstrlib.c` | `ol_match_steps` (new, after the `match` declaration) | charges `ol_steps` every 256 steps |
| `src/lstrlib.c` | `match`, at `init:` | one step per matcher entry |
| `src/lstrlib.c` | `singlematch`, case `'['` | the class length, per character tested |
| `src/lstrlib.c` | `matchbalance` (`%b`) | the bytes scanned |
| `src/lstrlib.c` | `max_expand` | the repetitions scanned |
| `src/lstrlib.c` | `match_capture` (`%1`) | the capture length |
| `src/lstrlib.c` | `prepstate` | resets `ol_steps` |
| `src/lstrlib.c` | `lmemfind` (gains a `lua_State *` parameter) and its call in `str_find_aux` | bytes scanned and compared by plain `find` |
| `src/lstrlib.c` | `tonum` (string arithmetic) | the string converted |
| `src/lvm.c` | top | the include and the `ol_strcost` macro |
| `src/lvm.c` | `forprep` | string loop bounds converted |
| `src/lvm.c` | `lessthanothers`, `lessequalothers` | both strings compared |
| `src/lvm.c` | `luaV_equalobj`, case `LUA_VLNGSTR` | equal-length long strings compared |
| `src/lvm.c` | `luaV_concat`, long result of 256 bytes or more | the result length |
| `src/lvm.c` | `luaV_finishget`, `luaV_finishset` | each further step of an `__index`/`__newindex` chain; drains `ol_lua_pending` |
| `src/lvm.c` | `ol_vmdrain` macro; `OP_GETTABUP`, `OP_GETTABLE`, `OP_GETI`, `OP_GETFIELD`, `OP_SETTABUP`, `OP_SETTABLE`, `OP_SETI`, `OP_SETFIELD`, `OP_SELF` | drains `ol_lua_pending` (inside `Protect`) |
| `src/lvm.c` | `OP_GETTABLE`, `OP_SETTABLE`, `OP_SELF` | a long-string key (hashed and compared) |
| `src/lvm.c` | `OP_EQK` | a long-string constant compared |
| `src/lvm.c` | `OP_SETLIST` | more than 32 values stored (`savepc` only: `L->top` stays above the values) |
| `src/ltm.c` | top, `luaT_getvarargs` | more than 32 extra arguments copied |
| `src/ldo.c` | top, `luaD_poscall` | more than 32 results moved |
| `src/ltable.c` | top, `luaH_next` | a long-string key; the empty slots scanned |
| `src/ltable.c` | top, `rehash` | every slot counted and reinserted |
| `src/ltable.c` | `getgeneric`, `luaH_getint` (hash part), `luaH_getshortstr` | chain steps past 8, into `ol_lua_pending` |
| `src/ltable.c` | `luaH_newkey`, the walk to the colliding node's predecessor | chain steps past 8, into `ol_lua_pending` |
| `src/ltable.c` | `reinsert`, and a forward declaration of `luaH_newkey` before it | inserts keys the new array part does not take with `luaH_newkey` directly: they are distinct, so the lookup `luaH_set` did first (quadratic for colliding keys, inside one resize) is skipped |

Work in the C libraries that depends on arguments rather than on these core paths
(`string.rep`, `table.move`, `table.insert`, `utf8.len` and the like) is charged by
wrappers in `plugins/openloader-lua/src/lua_vm.cpp`, not here.

Re-vendoring: unpack the archive above, copy `src/` without `lua.c` and `luac.c`, and
re-apply the marked lines (a diff of `src/` against the archive shows exactly them).
