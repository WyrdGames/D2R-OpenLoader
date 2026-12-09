# third_party/lua

Lua 5.4.7, the reference implementation from Lua.org (PUC-Rio), vendored with one
local patch to `src/lstrlib.c` (below).

- **License:** MIT (`LICENSE`, the notice from `src/lua.h`). SPDX: `MIT`.
- **Upstream:** https://www.lua.org/ftp/lua-5.4.7.tar.gz
- **Archive SHA-256:** `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`
- **What is here:** every file of the archive's `src/` directory except the stand-alone
  interpreter and compiler front ends (`lua.c`, `luac.c`) and the upstream `Makefile`.
  Only `src/lstrlib.c` is changed; `openloader/ol_lua_budget.h` is ours.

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

## Local patch: pattern matching reports its work

Lua's pattern matcher (`string.find`, `match`, `gmatch`, `gsub`) runs in C, where the
VM's count hook never fires, so a backtracking pattern such as `'a*a*a*b'` on a long
subject could run for minutes outside any instruction budget. The patch to
`src/lstrlib.c` counts matcher steps (each entry of `match` and each repetition
`max_expand` scans) in a new `MatchState` field and, every `OL_LUA_MATCH_SLICE` (256)
steps, calls the function pointer `ol_lua_match_charge` declared in
`openloader/ol_lua_budget.h`. It is NULL by default, which leaves upstream behaviour
unchanged. `openloader-lua` sets it and charges the steps to the running call's
instruction budget, raising the budget error from inside the matcher when it runs out;
the matcher holds no resources, so unwinding from it is safe.

The changed lines are marked `OpenLoader local patch`: one `#include`, the
`ol_steps` field, the pointer and `ol_match_steps` after the `match` forward
declaration, one call at the `init:` label of `match`, one in `max_expand` and the
field's reset in `prepstate`. Re-vendoring: unpack the archive above, copy `src/`
without `lua.c` and `luac.c`, and re-apply those lines.
