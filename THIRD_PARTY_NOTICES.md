# Third-Party Notices

This repository incorporates or references the following third-party components. Full upstream license texts are preserved alongside every vendored source tree.

## toml++

- **License:** MIT License (SPDX `MIT`)
- **Copyright:** Copyright (c) Mark Gillard
- **Upstream:** https://github.com/marzer/tomlplusplus
- **Version:** v3.4.0 (from `third_party/tomlplusplus/include/toml++/toml.hpp`)
- **Location:** `third_party/tomlplusplus/` (vendored, license at `third_party/tomlplusplus/LICENSE`)

```text
MIT License

Copyright (c) Mark Gillard <mark.gillard@outlook.com.au>

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Lua

- **License:** MIT License (SPDX `MIT`)
- **Copyright:** Copyright (C) 1994-2024 Lua.org, PUC-Rio.
- **Upstream:** https://www.lua.org/ftp/lua-5.4.7.tar.gz (archive SHA-256 `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`)
- **Version:** 5.4.7
- **Scope:** The Lua core and the base, coroutine, string, table, math and utf8 libraries, compiled as C++ into the static library `ol_lua`, which only `plugins/openloader-lua/` links. The `io`, `os`, `package` and `debug` libraries and the stand-alone `lua`/`luac` front ends are not built (`lua.c` and `luac.c` are not vendored).
- **Local modifications:** One documented local patch charges work proportional to an operand to the OpenLoader Lua instruction budget: `src/lstrlib.c`, `src/lvm.c`, `src/ltable.c`, `src/ltm.c` and `src/ldo.c` are changed, every changed line is marked `OpenLoader local patch`, and `openloader/ol_lua_budget.{h,c}` are OpenLoader additions. `third_party/lua/README.md` lists each change and how to re-vendor.
- **Location:** `third_party/lua/` (vendored, license at `third_party/lua/LICENSE`)

```text
Copyright (C) 1994-2024 Lua.org, PUC-Rio.

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Monocypher

- **License:** Dual-licensed, CC0-1.0 or BSD-2-Clause at the user's choice (SPDX `CC0-1.0 OR BSD-2-Clause`). OpenLoader redistributes it under either; the BSD-2-Clause text is reproduced below and the full CC0 1.0 text is at `third_party/monocypher/LICENCE.md`.
- **Copyright:** Copyright (c) 2017-2023, Loup Vaillant; Copyright (c) 2017-2019, Michael Savage; Copyright (c) 2017-2023, Fabio Scotoni (contributors per file in `third_party/monocypher/AUTHORS.md`).
- **Upstream:** https://monocypher.org/download/monocypher-4.0.2.tar.gz (archive SHA-256 `38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c`)
- **Version:** 4.0.2
- **Scope:** `src/monocypher.{c,h}` and `src/optional/monocypher-ed25519.{c,h}`, built as the static library `ol_monocypher`. OpenLoader calls only `crypto_ed25519_check` (pure Ed25519 verification) from `services/net` and `plugins/openloader-lua/`; it never signs and holds no secret key.
- **Local modifications:** `crypto_x25519_dirty_small` and `crypto_x25519_inverse` are removed with their declarations (unused by OpenLoader and by the rest of Monocypher), and four comments spell the curve "Curve 25519". No other code changes. `third_party/monocypher/README.md` documents each change and how to re-vendor.
- **Location:** `third_party/monocypher/` (vendored, licenses at `third_party/monocypher/LICENCE.md`, authors at `third_party/monocypher/AUTHORS.md`)

```text
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## D2RLoader / PluginSDK

- **License:** MIT License (SPDX `MIT`)
- **Copyright:** Copyright (c) 2026 D2RLoader contributors
- **Version:** tag `v0.3.0`
- **Scope:** Public plugin SDK headers, CMake helpers and contract tests, used for the plugin service and API struct layouts and the config embedding helper.
- **Location:** `third_party/d2rl_pluginsdk/` (vendored, license preserved at `third_party/d2rl_pluginsdk/LICENSE`)

```text
MIT License

Copyright (c) 2026 D2RLoader contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## D2RLoader / PluginSDK v0.4.0 (ABI 5 headers)

- **License:** MIT License (SPDX `MIT`)
- **Copyright:** Copyright (c) 2026 D2RLoader contributors
- **Version:** `v0.4.0`, source commit `27491caea045acb3b1715ac13a95508c665163be` (no `v0.4.0` tag upstream)
- **Scope:** The unchanged `include/` tree, used only by the ABI 5 compatibility adapter (`compat/abi5/`) and its tests.
- **Location:** `third_party/d2rl_pluginsdk/abi5/` (vendored, license preserved at `third_party/d2rl_pluginsdk/abi5/LICENSE`)

```text
MIT License

Copyright (c) 2026 D2RLoader contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Zydis

- **License:** MIT License (SPDX `MIT`)
- **Copyright:** Copyright (c) 2014-2024 Florian Bernd; Copyright (c) 2014-2024 Joel Höner
- **Upstream:** https://github.com/zyantific/zydis.git
- **Version:** tag `v4.1.1`, pinned to commit `a2278f1d254e492f6a6b39f6cb5d1f5d515659dc`
- **Scope:** Fetched at test-configure time by `core/patching/CMakeLists.txt` for the decoder differential tests when `OPENLOADER_PATCHING_REFERENCE_TESTS` is `ON`. Not vendored and not linked into any shipped binary.
- **Dependency:** Zydis brings in Zycore (MIT License, Copyright (c) 2018-2024 Florian Bernd; Copyright (c) 2018-2024 Joel Höner; `v1.5.2` at commit `0b2432ced0884fd152b471d97ecf0258ff4d859f`) as its `dependencies/zycore` submodule. Zycore is likewise test-only and never shipped.
