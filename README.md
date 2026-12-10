# D2R-OpenLoader (`OpenLoader`)

[![CI](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml/badge.svg)](https://github.com/WyrdGames/D2R-OpenLoader/actions/workflows/ci.yml)

**Repository:** `https://github.com/WyrdGames/D2R-OpenLoader`

`D2R-OpenLoader` is an open-source, clean-room, client-first plugin host, API, and SDK for Diablo II: Resurrected. It targets offline single-player (`-mod`), local LAN, and TCP/IP Direct Join to `d2rgs` (`arcane-protocol`).

---

## Architecture

```mermaid
flowchart TB
    subgraph Plugins["Plugins & Mods"]
        NativeP["Native OpenLoader Plugins"]
        LegacyP["Existing ABI 4 / ABI 5 Plugins"]
        LuaP["Lua Script Plugins"]
    end

    subgraph SDK["Public MIT SDK (sdk/include/openloader/)"]
        OpenAPI["Open API v1 (C11 ol_*)<br/>+ C++20 OOP (openloader::)"]
        LegacySDK["Vendored MIT PluginSDK<br/>v0.3.0 (ABI 4) / v0.4.0 (ABI 5)"]
        Lua["openloader-lua + ServerPolicy<br/>(per-script hot-reload whitelist)"]
    end

    subgraph Core["OpenLoaderCore.dll (LGPL-3.0)"]
        Compat["ABI 4 / ABI 5 CompatAdapter<br/>(single queryServiceEntry,<br/>OL-UNSUPPORTED reporting)"]
        PluginHost["Plugin Host & Services<br/>(ordering, fault policy, workers,<br/>VFS, SharedEvent, PluginComm)"]
        Hooks["Chained HookService<br/>(inline / IAT / ptr-table,<br/>before/after/replace, InFlightGate)"]
        Manifest["Schema-v2 ManifestStore<br/>(hash-only AND-mask + SHA-256,<br/>fail-closed on mismatch)"]
        Boot["Boot & LifecycleHub<br/>(stage-1, ready, no_dialogs, callbacks)"]
    end

    Attach["Frozen MIT Host-Attach C ABI<br/>sdk/include/openloader/host/attach.h<br/>(moduleBase/Size, manifestPath, ol_host_services)"]
    Game["Game"]
    D2RGS["d2rgs / arcane-protocol<br/>(TCP/IP Direct Join + 0xd0 handshake)"]

    NativeP --> OpenAPI
    LegacyP --> LegacySDK
    LuaP --> Lua
    Lua --> OpenAPI

    OpenAPI --> PluginHost
    LegacySDK --> Compat
    Compat --> PluginHost

    PluginHost --> Hooks
    PluginHost --> Boot
    Hooks --> Manifest
    Manifest --> Boot
    Boot --> Attach
    Attach -->|"ol_host_attach / callbacks / ol_host_detach"| Game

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
| **Wave 0 — Foundation & CI** | **Complete on `main`** | Public repo live; 3 GitHub Actions runners (`windows-msvc`, `ubuntu-linux-x6`, `ubuntu-attach`); automated scrubber (`310` tests), hash-only scanner (`41` tests), and lane ownership gate (`7` tests). |
| **Wave 1 · Phase 1-MVP (Open Host)** | **Complete on `main`** | Frozen MIT `host/attach.h` v1; real composed `OpenLoaderCore.dll` (attach + boot + schema-v2 `ManifestStore` + `ThreadQueues` + chained `HookService` + plugin host + ABI 4/5 `CompatAdapter` + 7 MVP ServiceIds); `M-FAKE` end-to-end test passing with real ABI 4 & ABI 5 SDK plugins. |
| **Wave 1 · Phase 1-API (Open API v1 + `d2rgs`)** | **Complete on `main`** | All 3 seams (`S1A`, `S1B`, `S1G`) + all 8 implementation lanes (`W1-L1`..`W1-L8`) + `W1-MERGE` live on `main`: 7 Open API v1 headers + 12 X6 Gameplay MIT SDK headers + 8 host backend headers + `ol_core_api` dispatch + `d2rgs` `0xd0` handshake/D2EM/ServerPolicy/replication + full ABI 4/5 ServiceId `1..24` + 22 named `ol_*` core-export twins + guards & boot hardening + UI/Overlay/Input/Localization + GameData/Items/Units + C++20 OOP SDK + 10 samples + CMake package. |
| **Clean-Room Core-Compat & Open PE64 Mapper** | **Complete on `main`** | All 17 clean-room specifications (Groups 01–15 + Excel compiler formats + Open PE64 Mapper) + all 17 Team B clean-room implementations + `CR-COMPOSE` live on `main`: `OpenLoaderCompatCore` composing all **763** exports (`269` KERNEL32 forwarders + `494` implemented exports, zero ordinal collisions / zero duplicate names) + portable `ol_mapper_core` + Windows `ol_mapper_launch.exe`; all 20 clean-room CTest suites green across Linux, Wine, and Windows MSVC. |
| **Wave 2 — `openloader-lua`, Client v1.1 & `server_ref`** | **Complete on `main`** | All 10 components (`S2A`, `W2-INFRA`, `W2-L1`..`W2-L8`) + `W2C-MERGE` live on `main`: 8 additive Client v1.1 MIT headers + 7 host backend headers + 8 host-neutral services (`ui_ext`, `stash_ui`, `strings_ui`, `chat`, `websocket` DC-1, `render_audio`, `controller`, `world_view`, `automap`), `openloader-lua` (Lua 5.4.7 + Monocypher 4.0.2 Ed25519 + CPU/ReDoS/hash-collision hardened Type 18 sandbox + C++20 OOP v1.1), Linux-native `server_ref` X6 gameplay shim + 87 conformance/sample tests + `d2rgs` integration guide, and Manifest Validator + Scanner v2 `--diff` (`manifest.yml`). |
| **Wave 3 — Packaging & Release** | **In Progress (`REL-PKG`)** | Reproducible builds, release packaging (`OpenLoader.zip`, `OpenLoader-SDK.zip`, `SHA256SUMS.txt`), `release.yml`, license & provenance release gate. |
---

## Repository Layout

| Path | Contents |
|---|---|
| `sdk/include/openloader/` | Public **MIT-licensed** C11 / C++20 SDK headers (`host/attach.h`, Open API v1, X6 `gameplay/`, Client v1.1 `client/`, `host/backend/`, and `oop/`). |
| `core/` | `OpenLoaderCore.dll` internals: `attach/`, `boot/`, `runtime/`, `patching/`, `host/`, `api/`, `guards/`, `compose/`, `include/openloader_internal/`. |
| `services/` | Core service providers (`host/`, `runtime/`, `frontend/`, `stash_ui/`, `strings_ui/`, `chat/`, `websocket/`, `render_audio/`, `controller/`, `world_view/`, `automap/`, `gamedata/`, `units/`, `net/`, `replication/`). |
| `plugins/` | `openloader-lua` (Lua 5.4.7 + Monocypher 4.0.2 Ed25519 + Type 18 UI push sandbox). |
| `backend/` | `server_ref/` (Linux-native X6 Gameplay reference shim + `d2rgs` wire emitters). |
| `compat/` | ABI 4/5 compatibility adapters (`abi4/`, `abi5/`), clean-room `OpenLoaderCompatCore` (`d2rcore/`, 15 groups / 763 exports), and Open PE64 Mapper (`mapper/`). |
| `manifests/` | Schema v2 definition & validator (`schema/`) and synthetic `fakegame/` manifests. |
| `tests/` | Synthetic `fakegame` + `ol_fakehost.exe`, contract suites (`contract/`), X6 gameplay conformance (`conformance/gameplay/`), and `M-FAKE` integration test (`integration/`). |
| `tools/` | `scrub/` (provenance & policy scrubber), `scanner/` (hash-only PE64 manifest scanner + `--diff`), `manifest_validate/` (manifest linter), `ownership/` (lane ownership checker). |
| `docs/` | Architecture, integration guides (`d2rgs/`, `manifests/`, `integration/`), specs (`specs/d2rcore-compat/`), and compatibility matrices. |

### Key Documentation

- **Host-attach ABI design:** [docs/design/host-attach.md](docs/design/host-attach.md)
- **Host integration guide:** [docs/integration/host-attach.md](docs/integration/host-attach.md)
- **Stable log-line contract (`[SP-06]`):** [docs/integration/log-lines.md](docs/integration/log-lines.md)
- **Compat record mode (list every compat-core gap in one run):** [docs/integration/compat-record-mode.md](docs/integration/compat-record-mode.md)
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
python3 -m unittest discover -s tools/parity -v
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

Each source file carries an `SPDX-License-Identifier` tag that matches its directory:

| Directory | License |
| --- | --- |
| `core/` | LGPL-3.0-or-later |
| `services/` | LGPL-3.0-or-later |
| `compat/` | LGPL-3.0-or-later |
| `plugins/openloader-lua/` | LGPL-3.0-or-later |
| `backend/server_ref/` | LGPL-3.0-or-later |
| `tools/` | LGPL-3.0-or-later |
| `sdk/include/openloader/` | MIT |
| `samples/` | MIT |
| `tests/` | MIT |
| `third_party/` | Upstream licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) |

- **LGPL-3.0-or-later:** The GNU Lesser General Public License v3.0 is in [LICENSE](LICENSE). It adds permissions to the GNU General Public License v3.0, whose text is in [COPYING](COPYING); both files ship together.
- **MIT:** The public SDK headers are MIT so any plugin can include them, and `samples/` and `tests/` are MIT so plugin authors can copy them freely. The MIT text is in [sdk/include/openloader/LICENSE](sdk/include/openloader/LICENSE).
- **Third-party notices:** See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
