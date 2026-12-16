# OpenLoader

[![CI](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml/badge.svg)](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml)

**An open-source mod loader and plugin platform for Diablo II: Resurrected.**

OpenLoader runs the copy of D2R you already own, with your mods and plugins, without changing a single file
of your install. Everything here is written from scratch in the open: no Blizzard code, no Blizzard
assets, and no code from any other loader.

- 🧩 **Plugins in C, C++20 or Lua**, through one stable, documented API
- 🔁 **Runs existing ABI 4 / ABI 5 plugins** unchanged
- 🪝 **Hooks that share**: many plugins can hook the same function, in a set order, and unload safely
- 🛡️ **Fails closed**: an unknown game build or a mismatched hook site installs nothing rather than guessing
- 🌐 **Offline first**: single-player, LAN, and TCP/IP Direct Join to community servers (`d2rgs`), with no
  phone-home

---

## How it works

```mermaid
flowchart LR
    You["Your D2R install<br/>(left untouched)"] --> Launcher
    Launcher["ol_mapper_launch<br/>maps the game into memory"] --> Game["Game, running<br/>in memory"]
    Game <--> Compat["Compat core<br/>open replacement for the<br/>game's loader library"]
    Game <--> Core["OpenLoaderCore<br/>hooks, services, plugin host"]
    Core <--> Plugins["Your plugins<br/>C · C++ · Lua · ABI 4/5"]
```

1. **The launcher maps your game into memory.** `ol_mapper_launch` checks your install, reads the
   game executable from it, and lays it out in memory itself, the way Windows would. Nothing on disk is
   patched or copied, so the normal game launches exactly as before.
2. **The compat core stands in for the loader library.** The game expects a companion library to be
   present when it runs. OpenLoader ships an open reimplementation of it (`compat/d2rcore`)
   that does what the game needs and gives plugins a place to plug in.
3. **The core attaches and loads plugins.** `OpenLoaderCore` attaches to the running image through a
   small, frozen C interface (`host/attach.h`). It resolves hook sites from a hash-checked manifest,
   orders and loads plugins, and hands each one the API.
4. **Plugins do the rest.** A plugin can hook game functions, read game data and tables, add UI pages and
   overlays, register console commands, talk to other plugins, or run Lua scripts, all through
   `ol_*` calls. When a plugin is unloaded, the core waits for its in-flight calls before removing its
   hooks.

**Fail closed by design.** Hook sites are described by name plus a SHA-256 of the expected bytes, never
by shipping the bytes themselves. If your game build isn't recognised or a site doesn't match, OpenLoader
installs no hooks and says why in the log.

**Plugin faults are contained.** Outside gameplay, a faulting plugin is stopped and marked failed while
the game carries on. During gameplay the game stops and writes a crash dump to your own disk. Nothing is
ever uploaded.

---

## Writing a plugin

```c
#include <openloader/api.h>

static const ol_plugin_manifest s_manifest = {
    .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
    .apiVersion = OL_API_VERSION,
    .id = "hello", .name = "Hello", .version = "1.0.0",
};

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) { return &s_manifest; }

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* p) {
    p->api->log(p->self, OL_LOG_INFO, "Hello from OpenLoader!");
    return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin self) { (void)self; }
```

Build it with `find_package(OpenLoader)` and `openloader_add_plugin()`. There is a C++20 layer
(`openloader::PluginBase`) too, and working samples in [`samples/`](samples/) for hooks, overlays,
console commands, data tables, messaging, workers and the virtual file system.

**Start here:** [Getting started](docs/user/guide/getting-started.md) ·
[C++ layer](sdk/docs/oop-layer.md) · [CMake package](sdk/docs/cmake-package.md) ·
[Running on your installed game](docs/user/guide/retail-data.md) ·
[Joining a d2rgs server](docs/user/guide/joining-d2rgs.md) ·
[ABI 4/5 compatibility](docs/user/compat/compat-matrix.md)

---

## What's in the box

| Folder | What it is |
|---|---|
| [`sdk/`](sdk/include/openloader/) | The public plugin API: C11 headers with an optional C++20 layer. MIT licensed. |
| [`core/`](core/) | `OpenLoaderCore`: attach, boot, the chained hook engine and the plugin host. |
| [`services/`](services/) | What plugins can use: UI, overlay, input, chat, game data, units, items, networking and more. |
| [`compat/`](compat/) | The PE64 mapper and launcher, the open compat core, and ABI 4/5 adapters. |
| [`host/`](host/) | Open-source host DLL, launcher, runtime patch-table loader and pinned-integrity plumbing. |
| [`bindings/`](bindings/) | Open-source symbol binding tables, inventory and table-merge tooling. |
| [`plugins/`](plugins/) | `openloader-lua`: sandboxed Lua 5.4 scripting with signed scripts. |
| [`backend/`](backend/) | `server_ref`: a reference server-side shim for `d2rgs`. |
| [`samples/`](samples/) | Small, copyable example plugins. |
| [`tests/`](tests/) | Contract tests, plus a synthetic `fakegame` so CI never needs the real game. |
| [`tools/`](tools/) | Manifest scanner and validator, release and clean-91923 packaging tooling (`tools/clean91923_pack/`), and the provenance scrubber. |

---

## No game code inside

Everything team-written in OpenLoader — including `core/`, `services/`, `compat/`, `host/`, `bindings/`
and `tools/clean91923_pack/` — is open source and runs only against your own installed copy of the game.
Blizzard's executable images (`d2r-91923-clean.exe`), tied real-image manifests (`owner-manifests/`),
runtime binary patch tables (`*.olpatch`, e.g. `clean91923.olpatch`), raw PE or section dumps,
CASC game assets, and any auth, DRM, Battle.net, login or licence bypasses are strictly local and never
shipped in git or public `OpenLoader.zip` (patch tables are auto-discovered locally or passed via
`--patch-table <path>`). Every source file, commit and release is scanned to enforce that boundary.
The behaviour the compat core implements is described in [`docs/specs/d2rcore-compat/`](docs/specs/d2rcore-compat/).

---

## Building

Requires CMake 3.25+ (3.29+ for Windows targets), Ninja, a C++20 compiler and Python 3.11+.

```bash
# Linux (host-neutral build and tests)
cmake --preset linux-x6 && cmake --build --preset linux-x6 && ctest --preset linux-x6

# Windows (MSVC x64)
cmake --preset windows-msvc && cmake --build --preset windows-msvc && ctest --preset windows-msvc

# Windows binaries from Linux (msvc-wine; set OPENLOADER_MSVC_WINE_ROOT)
cmake --preset msvc-wine && cmake --build --preset msvc-wine
```

---

## Contributing

Pull requests target `main` directly on GitHub (`staging` is retired). CI runs one pass per PR
revision against `main` with no duplicate post-merge run, and approved PRs merge straight into
`main`. See [CONTRIBUTING.md](CONTRIBUTING.md) for the full workflow, local pre-push gates, and
public vs. local-only boundary.

---

## Legal

- You need your own legitimate copy of Diablo II: Resurrected.
- Everything team-written in this repository (`core/`, `services/`, `compat/`, `host/`, `bindings/`,
  `plugins/`, `backend/`, `tools/`) is open source; this repository and public `OpenLoader.zip` never ship
  Blizzard executable images, tied real-image manifests (`owner-manifests/`), runtime binary patch
  tables (`*.olpatch`), raw PE/section dumps or CASC assets.
- There is no auth, login, licence, DRM or Battle.net bypass code, and none is supported. OpenLoader
  is for offline play, LAN and community `d2rgs` servers.
- OpenLoader does not connect anywhere on its own. Any future update check will be opt-in.
- Not affiliated with, endorsed by or associated with Blizzard Entertainment.

**License:** the engine, host and bindings (`core/`, `services/`, `compat/`, `host/`, `bindings/`,
`plugins/`, `backend/`, `tools/`) are [LGPL-3.0-or-later](LICENSE), with the GPL text in
[COPYING](COPYING). The plugin SDK, samples and tests are [MIT](sdk/include/openloader/LICENSE), so
any plugin can use them freely. Third-party components are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
