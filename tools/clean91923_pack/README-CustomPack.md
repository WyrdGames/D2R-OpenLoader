# OpenLoader Clean-91923 Custom Pack (`d2r-91923-clean`)

> **Open-Source Script Template (LGPL-3.0-or-later).**
> These installer, launcher, and uninstaller scripts and this README are open-source (`LGPL-3.0-or-later`). They do not ship any game executable, runtime binary patch table (`clean91923.olpatch`), or manifest payload (`owner-manifests/`)—you must supply your own legally owned `d2r-91923-clean.exe`, `clean91923.olpatch`, and local manifest pack. None of those local-only files are ever shipped in git or public `OpenLoader.zip`; do not redistribute them publicly.

## Prerequisites & Installation

Every Custom Pack file lives strictly inside `<D2R>/OpenLoader/`. Nothing is written to `<D2R>/` root, and existing `OpenLoader.toml`, retail D2R files (`D2R.exe`, `Data/`, `.build.info`), saves, mods, and third-party folders are never modified.

### Step 1 — Install Public `OpenLoader.zip` First

Install the public `OpenLoader.zip` release into your Diablo II Resurrected folder (`<D2R>`) so that `<D2R>/OpenLoader/OpenLoaderCore.dll` and `<D2R>/OpenLoader/OpenLoader.toml` exist.

### Step 2 — Install the Clean-91923 Custom Pack Overlay

Extract this Custom Pack archive into its own folder and run the installer for your platform:

- **Windows:**
  ```bat
  OpenLoader\install_custom_pack.bat
  ```
  Or pass `<D2R>` explicitly:
  ```bat
  OpenLoader\install_custom_pack.bat "C:\Program Files (x86)\Diablo II Resurrected"
  ```
- **Linux / Steam Deck / Proton:**
  ```bash
  ./OpenLoader/install_custom_pack.sh
  ```
  Or pass `<D2R>` explicitly:
  ```bash
  ./OpenLoader/install_custom_pack.sh "$HOME/Games/diablo-ii-resurrected/drive_c/Program Files (x86)/Diablo II Resurrected"
  ```

If you extracted the archive directly into `<D2R>` (over `<D2R>/OpenLoader/`), running the installer verifies all payload files in place without copying onto itself.

## Launching on Windows

### DC-3 Offline Firewall Requirement (One-Time Setup)

Before `--stop-before-entry` or live launch on Windows, outbound network egress must be blocked:

1. In **Windows Defender Firewall** (Outbound Rules), create Block rules for:
   - `<D2R>\OpenLoader\ol_private_launch.exe`
   - `<D2R>\BlizzardError.exe`
2. Create `<D2R>\OpenLoader\dc3-verified.marker` with `DC-3 block verified` on line 1 (or pass `--dc3-marker FILE`).

### Windows Commands

Dry-run verification (no DC-3 marker required):
```bat
OpenLoader\launch_custom_pack.bat --dry-run --mod mymod -txt
```

Launch a mod (example: `mymod`):
```bat
OpenLoader\launch_custom_pack.bat --mod mymod -txt
```

## Launching on Linux / Proton / `umu-run`

`launch_custom_pack.sh` automatically detects:
- `WINEPREFIX` from `<D2R>` whenever it resides inside `<prefix>/drive_c/...` (override with `WINEPREFIX=...`).
- Runner order: `OL_RUNNER` -> `PROTON_BIN` -> `umu-run` (with auto-discovered Steam Proton Experimental / GE-Proton) -> direct Steam/GE-Proton -> `wine`.
- **Automatic DC-3 isolation:** live launches enter a loopback-only `unshare` network+mount namespace with isolated Wine socket directories and drop capabilities before launching. Pass `--no-netns` (or `OL_NO_NETNS=1`) only if unprivileged user namespaces are disabled and you have manually verified firewall isolation + created `OpenLoader/dc3-verified.marker`.

Dry-run verification:
```bash
./OpenLoader/launch_custom_pack.sh --dry-run --mod mymod -txt
```

Launch a mod (example: `mymod`):
```bash
./OpenLoader/launch_custom_pack.sh --mod mymod -txt
```

## Local-Only Runtime Patch Table (`clean91923.olpatch`)

`clean91923.olpatch` is the local-only runtime binary patch table paired with `d2r-91923-clean.exe` and `owner-manifests/` (installed under `manifests/d2r-91923-clean/`). Like `d2r-91923-clean.exe` and `owner-manifests/`, it is **never** shipped in git or public `OpenLoader.zip`:

- `install_custom_pack.{bat,sh}` validates and copies `clean91923.olpatch` into `<D2R>/OpenLoader/clean91923.olpatch`.
- `launch_custom_pack.{bat,sh}` verifies the patch table exists before launching and passes `--patch-table <path>` to `ol_private_launch.exe` (defaulting to `<D2R>/OpenLoader/clean91923.olpatch`). Pass `--patch-table <path>` to override the patch table location.
- `uninstall_custom_pack.{bat,sh}` removes `<D2R>/OpenLoader/clean91923.olpatch` cleanly alongside `image/d2r-91923-clean.exe` and the installed manifest files.

## Runtime `OL-GAME-DATA` Pairing & Cache

`OpenLoader/data-builds.toml` defines the `OL-GAME-DATA` compatibility policy used at launch. It pairs the clean `d2r-91923-clean` image with compatible retail `Data/` builds (`3.2.91923`, `3.4.95032`, and compatible future `Data/` updates) without modifying retail `D2R.exe` or `Data/`. On live launch, OpenLoader materializes its extended BSS image cache inside `<D2R>/OpenLoader/cache/`.

## Uninstalling the Custom Pack

Removing the Custom Pack deletes **only** the Clean-91923 overlay files and `<D2R>/OpenLoader/cache/` under `<D2R>/OpenLoader/`. Public `OpenLoader.zip` files (`OpenLoaderCore.dll`, `OpenLoader.toml`, `plugins/`, `data/`, `docs/`, etc.), retail D2R, mods, saves, and third-party folders are left untouched.

- **Windows:**
  ```bat
  OpenLoader\uninstall_custom_pack.bat
  ```
- **Linux / Proton:**
  ```bash
  ./OpenLoader/uninstall_custom_pack.sh
  ```
