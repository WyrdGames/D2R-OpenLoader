# D2R-OpenLoader (`OpenLoader`)

[![CI](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml/badge.svg)](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml)

**Repository:** `https://github.com/WyrdGames/D2R-OpenLoader`

`D2R-OpenLoader` is an open-source, clean-room, client-first plugin host, API, and SDK for Diablo II: Resurrected. It targets offline single-player (`-mod`), local LAN, and TCP/IP Direct Join to `d2rgs` (`arcane-protocol`).

---

## Architecture

```mermaid
flowchart TB
    Host["Host Process<br/>(ol_fakehost.exe or compatible host)"]
    Attach["Frozen MIT Host-Attach C ABI<br/>sdk/include/openloader/host/attach.h<br/>(moduleBase/Size, manifestPath, ol_host_services)"]

    subgraph Core["OpenLoaderCore.dll (LGPL-3.0)"]
        Boot["Boot & LifecycleHub<br/>(stage-1, ready, no_dialogs, callbacks)"]
        Manifest["Schema-v2 ManifestStore<br/>(hash-only AND-mask + SHA-256,<br/>fail-closed on mismatch)"]
        Hooks["Chained HookService<br/>(inline / IAT / ptr-table,<br/>before/after/replace, InFlightGate)"]
        PluginHost["Plugin Host & Services<br/>(ordering, fault policy, workers,<br/>VFS, SharedEvent, PluginComm)"]
        Compat["ABI 4 / ABI 5 CompatAdapter<br/>(single queryServiceEntry,<br/>OL-UNSUPPORTED reporting)"]
    end

    subgraph SDK["Public MIT SDK (sdk/include/openloader/)"]
        OpenAPI["Open API v1 (C11 ol_*)<br/>+ C++20 OOP (openloader::)"]
        LegacySDK["Vendored MIT PluginSDK<br/>v0.3.0 (ABI 4) / v0.4.0 (ABI 5)"]
        Lua["openloader-lua + ServerPolicy<br/>(per-script hot-reload whitelist)"]
    end

    subgraph Plugins["Plugins & Mods"]
        NativeP["Native OpenLoader Plugins"]
        LegacyP["Existing ABI 4 / ABI 5 Plugins"]
        LuaP["Lua Script Plugins"]
    end

    D2RGS["d2rgs / arcane-protocol<br/>(TCP/IP Direct Join + 0xd0 handshake)"]

    Host -->|"ol_host_attach / callbacks / ol_host_detach"| Attach
    Attach --> Boot
    Boot --> Manifest
    Manifest --> Hooks
    Boot --> PluginHost
    Hooks --> PluginHost
    PluginHost --> Compat

    PluginHost --> OpenAPI
    Compat --> LegacySDK
    OpenAPI --> Lua

    OpenAPI --> NativeP
    LegacySDK --> LegacyP
    Lua --> LuaP

    PluginHost <-->|"client net + 0xd0"| D2RGS
```

`D2R-OpenLoader` is built as a **host-agnostic plugin host**:

- **`OpenLoaderCore.dll`** is loaded by a host process through the frozen MIT C ABI host-attach interface ([`sdk/include/openloader/host/attach.h`](sdk/include/openloader/host/attach.h)). The host supplies an image base/size, a manifest path, a config path, a plugin directory, and an optional services table (`logSink`, `postToGameThread`, `vfsRead`, and per-area backends). Missing host services degrade cleanly to `Unavailable`.
- **Hash-only manifests (Schema v2):** Hook sites are identified by logical name, RVA, length, AND-mask, and SHA-256 digest — never raw game bytes. Unknown builds or hash mismatches fail closed with zero hooks installed.
- **Chained hook engine (`core/patching/`):** Supports inline, IAT, and pointer-table hooks with multiple plugins per site, priority ordering (`before` / `after` / `replace`, exclusive), per-link ownership, chain queries, and in-flight tracking (`InFlightGate`) so plugin unload waits for active calls. Differential-tested against Zydis.
- **Plugin host & ABI 4/5 compatibility (`core/host/`, `compat/`):** Deterministic plugin discovery and dependency ordering with cycle detection, per-plugin fault isolation, worker-thread registration and shutdown, typed config, host-backed VFS, and ABI 4/5 routing (`compat/abi4/`, `compat/abi5/`) with documented `OL-UNSUPPORTED <id>` reporting for unavailable services.
- **Reference host & `fakegame` (`tests/fakegame/`, `tests/integration/`):** Every open-repo test and CI runner exercises `OpenLoaderCore.dll` against a synthetic `fakegame.exe` mapped by `ol_fakehost.exe` — CI never touches any commercial game binary.

---

## Current Progress

| Stage | Status | Highlights |
|---|---|---|
| **Wave 0 — Foundation & CI** | **Complete** | Public repo live; 3 GitHub Actions runners (`windows-msvc`, `ubuntu-linux-x6`, `ubuntu-attach`); automated scrubber (`310` tests), hash-only scanner (`41` tests), and lane ownership gate (`7` tests). |
| **Wave 1 · Phase 1-MVP (Open Host)** | **Complete on `main`** | Frozen MIT `host/attach.h` v1; real composed `OpenLoaderCore.dll` (attach + boot + schema-v2 `ManifestStore` + `ThreadQueues` + chained `HookService` + plugin host + ABI 4/5 `CompatAdapter` + 7 MVP ServiceIds: Lifecycle `1`, Resource `2`, SharedEvent `9`, Diagnostics `10`, Thread `13`, Mutation `19`, PluginCommunication `21`); `M-FAKE` end-to-end test passing with real ABI 4 & ABI 5 SDK plugins. |
| **Wave 1 · Phase 1-API (Open API v1 + `d2rgs`)** | **In Progress (`S1A`)** | Freezing public Open API v1 headers (`api.h`, `hooks.h`, `presentation.h`, `client_world.h`, `net.h`, `gameplay.h`, `research.h`), host backend headers (`S1B`), X6 gameplay contract (`S1G`), 8 implementation lanes (`d2rgs` TCP/IP Direct Join + `0xd0` handshake + vitals profiles, UI/overlay/input/localization, data/units/items, remaining ABI 4/5 services, C++20 OOP SDK + samples). |
| **Wave 2 — Scripting & Extended Client** | **Planned** | `openloader-lua` + `ServerPolicy` (per-script hot-reload whitelist, Ed25519 verification, `d2rgs` admin unlock, zero external key server), WebSockets, chat tabs, item links, extended UI. |
| **Clean-Room Core-Compat & Open Mapper** | **In Progress (Specs)** | Strict two-team clean-room specifications for open core-compat groups and a generic PE64 mapper/launcher. |
| **Wave 3 — Packaging & Release** | **Planned** | Reproducible builds (`/PDBALTPATH`), signed Windows release artifacts, `release.yml`. |

---

## Repository Layout

| Path | Contents |
|---|---|
| `sdk/include/openloader/` | Public **MIT-licensed** C11 / C++20 SDK headers (`host/attach.h`, `host/diagnostics.h`, and Open API v1 headers). |
| `core/` | `OpenLoaderCore.dll` internals: `attach/`, `boot/`, `runtime/`, `patching/`, `host/`, `compose/`, `include/openloader_internal/`. |
| `services/` | Core service providers (`host/`, `runtime/`, `frontend/`, `gamedata/`, `net/`). |
| `compat/` | ABI 4 & ABI 5 compatibility adapters (`abi4/`, `abi5/`) and SDK example plugin suites (`tests/`). |
| `manifests/` | Schema v2 definition & validator (`schema/`) and synthetic `fakegame/` manifests. |
| `tests/` | Synthetic `fakegame` + `ol_fakehost.exe`, contract suites (`contract/{attach,boot,core,host}`), and `M-FAKE` end-to-end integration test (`integration/`). |
| `tools/` | `scrub/` (provenance & policy scrubber), `scanner/` (hash-only PE64 manifest scanner), `ownership/` (lane ownership checker). |
| `docs/` | Architecture, integration guides, and compatibility matrices (see below). |

### Key Documentation

- **Host-attach ABI design:** [docs/design/host-attach.md](docs/design/host-attach.md)
- **Host integration guide:** [docs/integration/host-attach.md](docs/integration/host-attach.md)
- **Stable log-line contract (`[SP-06]`):** [docs/integration/log-lines.md](docs/integration/log-lines.md)
- **Manifest schema v2:** [docs/design/manifest-schema.md](docs/design/manifest-schema.md)
- **MVP scope & constraints:** [docs/design/mvp-scope.md](docs/design/mvp-scope.md)
- **ABI 4/5 compatibility matrix:** [docs/user/compat/compat-matrix.md](docs/user/compat/compat-matrix.md)

---

## Building & Testing

**Requirements:**
- **Linux (`linux-x6`):** CMake `>= 3.25`, Ninja, GCC or Clang with C++20, Python `>= 3.11`.
- **Windows (`windows-msvc` / `msvc-wine`):** CMake `>= 3.29` (required by the vendored MIT PluginSDK), Ninja, MSVC (or `msvc-wine` / `clang-cl` + `xwin`), Python `>= 3.11`.

```bash
# Host-neutral Linux build (seam contract tests + manifest schema tests)
cmake --preset linux-x6
cmake --build --preset linux-x6
ctest --preset linux-x6 --output-on-failure

# Windows native (MSVC x64)
cmake --preset windows-msvc
cmake --build --preset windows-msvc
ctest --preset windows-msvc -L WINE --output-on-failure
ctest --preset windows-msvc -L ATTACH --output-on-failure
ctest --preset windows-msvc -LE "WINE|ATTACH" --output-on-failure

# Linux cross-compile (msvc-wine toolchain; set OPENLOADER_MSVC_WINE_ROOT)
cmake --preset msvc-wine
cmake --build --preset msvc-wine
ctest --preset msvc-wine -L "WINE|ATTACH|MFAKE" --output-on-failure

# Repository tooling & hygiene gates
python3 -m unittest discover -s tools/ownership -v
python3 -m unittest discover -s tools/scrub -v
python3 -m unittest discover -s tools/scanner -v
python3 tools/scrub/scrub.py --repo . --history --history-content
python3 tools/scrub/scrub.py --repo . --img-free --history-content
```

---

## Legal & Clean-Room Boundaries

- **Legitimate copy required:** You must own a legitimate copy of Diablo II: Resurrected.
- **Zero proprietary bytes:** This repository and its releases contain no Blizzard Entertainment game assets, binaries, memory dumps, addresses, or proprietary bytes.
- **Offline / `d2rgs` only:** No login, licence, DRM, auth-token, or Battle.net code is included or supported. All binaries are plain, unpacked, unobfuscated builds from public source.
- **Opt-in networking & privacy:** `D2R-OpenLoader` does not phone home on startup; any future game browser or update check is opt-in and documented field-by-field.
- **No affiliation:** This project is not affiliated with, endorsed by, or associated with Blizzard Entertainment.

## Licensing

- **Loader core, launcher, services, and `openloader-lua`:** GNU Lesser General Public License v3.0 ([LICENSE](LICENSE)).
- **Public SDK headers (`sdk/include/openloader/`):** MIT License ([sdk/include/openloader/LICENSE](sdk/include/openloader/LICENSE)).
- **Third-party notices:** See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
