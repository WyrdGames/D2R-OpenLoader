# third_party/lua

Lua 5.4.7, the reference implementation from Lua.org (PUC-Rio), vendored unmodified.

- **License:** MIT (`LICENSE`, the notice from `src/lua.h`). SPDX: `MIT`.
- **Upstream:** https://www.lua.org/ftp/lua-5.4.7.tar.gz
- **Archive SHA-256:** `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`
- **What is here:** every file of the archive's `src/` directory except the stand-alone
  interpreter and compiler front ends (`lua.c`, `luac.c`) and the upstream `Makefile`.
  No file is changed.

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
